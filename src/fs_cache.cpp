#include "fs_cache.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <iterator>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace
{
	// 64-bit FNV-1a: the keys for folders and the names in them.
	constexpr uint64_t kFnvBasis = 14695981039346656037ULL;
	constexpr uint64_t kFnvPrime = 1099511628211ULL;

	inline uint64_t Fnv(uint64_t h, char c)
	{
		return (h ^ static_cast<unsigned char>(c)) * kFnvPrime;
	}

	uint64_t Fnv(const char* s, size_t n)
	{
		uint64_t h = kFnvBasis;
		for (size_t i = 0; i < n; ++i)
			h = Fnv(h, s[i]);
		return h;
	}

	inline char Lower(char c)
	{
		return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
	}

	inline bool IsSep(char c)
	{
		return c == '\\' || c == '/';
	}

	// A path split for the cache, on the stack: buf holds the lowercase folder,
	// a '\' and the name ("x:\a\b\name"), NUL-terminated.
	struct Parts
	{
		char buf[260];
		uint32_t dirLen = 0;     // "x:\a\b" (2, "x:", for a file in a drive's root)
		uint32_t nameOff = 0;    // dirLen + 1
		uint32_t nameLen = 0;
		uint64_t dirHash = 0;    // Fnv of the folder's bytes
		uint64_t nameHash = 0;   // Fnv of the name's bytes
	};

	// detail::Split's rules in one pass, with no allocation: the same paths are
	// refused (too short or long, not "X:\", ".", "..", a trailing dot or
	// space, the characters below, anything but ASCII, a trailing separator),
	// doubled separators are skipped, and the rest is written out lowercase with
	// '\' between the parts. The output is never longer than the path (each part
	// comes after at least one separator), so it fits.
	bool SplitFast(const char* path, Parts& p)
	{
		if (!path)
			return false;
		size_t n = 0;
		while (n < sizeof(p.buf) && path[n])
			++n;
		if (n < 4 || n >= sizeof(p.buf))
			return false;
		const char d = path[0];
		if (!((d >= 'A' && d <= 'Z') || (d >= 'a' && d <= 'z')) || path[1] != ':' || !IsSep(path[2]))
			return false;
		char* out = p.buf;
		size_t len = 0;
		uint64_t h = kFnvBasis;
		out[len++] = Lower(d);
		h = Fnv(h, Lower(d));
		out[len++] = ':';
		h = Fnv(h, ':');
		bool open = false, any = false;
		size_t sep = 0, lastSep = 0;   // where the part's '\' is in buf
		uint64_t before = 0, lastBefore = 0, part = 0, lastPart = 0;   // hashes of buf up to that '\', of the part
		for (size_t i = 3; i <= n; ++i)
		{
			const char c = i < n ? path[i] : '\\';
			if (IsSep(c))
			{
				if (!open)
					continue;   // a doubled separator
				const char back = out[len - 1];
				if (back == '.' || back == ' ')
					return false;   // ".", "..", or a trailing dot or space
				open = false;
				any = true;
				lastSep = sep;
				lastBefore = before;
				lastPart = part;
				continue;
			}
			// wildcards, streams, short names, line breaks: not for the cache
			if (c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || c == ':' || c == '~' ||
				c == '\r' || c == '\n' || static_cast<unsigned char>(c) < 0x20)
				return false;
			if (static_cast<unsigned char>(c) >= 0x80)
				return false;   // anything but ASCII
			if (!open)
			{
				sep = len;
				before = h;
				out[len++] = '\\';
				h = Fnv(h, '\\');
				part = kFnvBasis;
				open = true;
			}
			const char lc = Lower(c);
			out[len++] = lc;
			h = Fnv(h, lc);
			part = Fnv(part, lc);
		}
		if (!any || IsSep(path[n - 1]))
			return false;
		out[len] = '\0';
		p.dirLen = static_cast<uint32_t>(lastSep);
		p.nameOff = static_cast<uint32_t>(lastSep + 1);
		p.nameLen = static_cast<uint32_t>(len - lastSep - 1);
		p.dirHash = lastBefore;
		p.nameHash = lastPart;
		return true;
	}

	// detail::Excluded with no allocation.
	bool ExcludedFast(const char* dir, size_t len)
	{
		static constexpr std::string_view kWritten[] = {
			"\\garrysmod\\data", "\\garrysmod\\download", "\\garrysmod\\cache", "\\garrysmod\\downloadlists",
			"\\garrysmod\\screenshots", "\\garrysmod\\cfg", "\\garrysmod\\settings", "\\steamapps\\workshop",
		};
		const std::string_view d(dir, len);
		for (const std::string_view w : kWritten)
		{
			const size_t at = d.find(w);
			if (at == std::string_view::npos)
				continue;
			const size_t end = at + w.size();
			if (end == len || dir[end] == '\\')
				return true;
		}
		return false;
	}
}

#ifdef _WIN32
#include "pe_image.h"
#include "prewarm.h"

namespace
{
	using fs_cache::detail::Answer;
	using fs_cache::detail::TestPoint;

	// --- The folder listings -----------------------------------------------------
	// Everything but `join` is set before a listing is kept, and never changes.
	struct Listing
	{
		std::string dir;                   // lowercase, as Split gives it
		bool exists = false;
		bool reusable = false;             // a plain folder that had settled before it was listed: its write time tells when names change
		bool link = false;                 // a reparse point: its own write time doesn't follow its target's names
		bool unknown = false;              // couldn't be read: "can't tell", for this join only
		bool excluded = false;             // something else writes to it: never listed
		bool watched = false;              // in the download folder, listed under its change watch (see WatchCheck)
		uint64_t watchGen = 0;             // the watch's count when it was listed: good only while that hasn't moved
		FILETIME written = {};             // the folder's last-write time, read after the listing
		std::vector<uint64_t> names;       // Fnv of each lowercase ASCII name, sorted
		std::atomic<unsigned> join{ 0 };   // the join it was last listed or checked in
	};

	// The folder hash is already well mixed.
	struct KeyHash
	{
		size_t operator()(uint64_t h) const noexcept { return static_cast<size_t>(h ^ (h >> 32)); }
	};

	// By folder hash; the few folders that share one are told apart by `dir`.
	SRWLOCK g_lock = SRWLOCK_INIT;
	std::unordered_map<uint64_t, std::vector<std::shared_ptr<Listing>>, KeyHash> g_folders;

	std::atomic<bool> g_active{ false };
	std::atomic<bool> g_play{ false };    // answers in game too (SetPlayAnswers)
	std::atomic<unsigned> g_join{ 1 };
	std::atomic<uint64_t> g_epoch{ 0 };   // counts up at every drop: a listing made meanwhile isn't kept
	std::atomic<long long> g_opens{ 0 }, g_absent{ 0 }, g_listed{ 0 }, g_reused{ 0 }, g_passed{ 0 }, g_inferred{ 0 };
	std::atomic<long long> g_faults{ 0 };
	std::atomic<long long> g_watchedAnswers{ 0 }, g_watchChanges{ 0 };
	std::atomic<void (*)(TestPoint)> g_testHook{ nullptr };

	// The frame recorder's watch: the watched thread's id (0: off), and its
	// last opens. Written and read on that thread only.
	std::atomic<DWORD> g_watchThread{ 0 };
	constexpr size_t kWatchKept = 32;
	fs_cache::Opened g_watched[kWatchKept];
	uint64_t g_watchSeq = 0;
	uint64_t g_watchAnswered = 0;
	double g_qpcMs = 0;   // milliseconds per performance-counter tick

	// One open on the watched thread: its name's tail and its time. No
	// allocation, nothing that can throw.
	void NoteWatched(const char* name, LONGLONG ticks) noexcept
	{
		fs_cache::Opened& o = g_watched[g_watchSeq % kWatchKept];
		o.seq = ++g_watchSeq;
		o.ms = static_cast<double>(ticks) * g_qpcMs;
		size_t len = name ? std::strlen(name) : 0;
		const char* from = len >= sizeof(o.name) ? name + (len - (sizeof(o.name) - 1)) : (name ? name : "");
		size_t i = 0;
		for (; from[i] && i + 1 < sizeof(o.name); ++i)
			o.name[i] = from[i];
		o.name[i] = 0;
	}

	// Something threw inside the game's own file open (out of memory, mostly on
	// 32-bit): nothing may unwind into filesystem_stdio. The cache answers
	// nothing more this join, so the game opens every file as it always did, and
	// the next join starts it again (checking each kept listing before reuse).
	void Fault() noexcept
	{
		++g_faults;
		g_active.store(false, std::memory_order_relaxed);
		g_play.store(false, std::memory_order_relaxed);
	}

	constexpr unsigned kKeepJoins = 3;    // a listing not used in this many joins is dropped
	constexpr size_t kMaxAncestors = 8;   // how far up a folder's answer may come from
	constexpr size_t kKnowAbove = 3;      // how many folders above an unknown one may be listed to answer for it
	constexpr size_t kMaxSeps = 260;      // a path in a 260-byte buffer has fewer separators

	void AtTestPoint(TestPoint at)
	{
		if (auto hook = g_testHook.load(std::memory_order_acquire))
			hook(at);
	}

	// Under g_lock, either mode: the folder's entry, or null.
	std::shared_ptr<Listing>* FindLocked(uint64_t hash, const char* dir, size_t len)
	{
		auto it = g_folders.find(hash);
		if (it == g_folders.end())
			return nullptr;
		for (std::shared_ptr<Listing>& l : it->second)
			if (l->dir.size() == len && std::memcmp(l->dir.data(), dir, len) == 0)
				return &l;
		return nullptr;
	}

	// Under g_lock, exclusive: takes the folder's entry out into `dropped`, to be
	// freed after the lock.
	void DropLocked(uint64_t hash, const char* dir, size_t len, std::vector<std::shared_ptr<Listing>>& dropped)
	{
		auto it = g_folders.find(hash);
		if (it == g_folders.end())
			return;
		std::vector<std::shared_ptr<Listing>>& v = it->second;
		for (size_t i = 0; i < v.size(); ++i)
		{
			if (v[i]->dir.size() == len && std::memcmp(v[i]->dir.data(), dir, len) == 0)
			{
				dropped.push_back(std::move(v[i]));
				v[i] = std::move(v.back());
				v.pop_back();
				break;
			}
		}
		if (v.empty())
			g_folders.erase(it);
	}

	// The '\' positions in a folder's path ("x:\a\b": 2, 4), with the hash of
	// the path before each, which is the hash of the folder above. Returns how many.
	size_t Seps(const char* dir, size_t len, uint32_t (&at)[kMaxSeps], uint64_t (&before)[kMaxSeps])
	{
		size_t k = 0;
		uint64_t h = kFnvBasis;
		for (size_t i = 0; i < len; ++i)
		{
			if (dir[i] == '\\' && k < kMaxSeps)
			{
				at[k] = static_cast<uint32_t>(i);
				before[k] = h;
				++k;
			}
			h = Fnv(h, dir[i]);
		}
		return k;
	}

	// The folder as it is now: absent, or present with its write time and
	// whether it's a link (a link's own time doesn't follow its target's names).
	bool Probe(const char* dir, bool& exists, FILETIME& written, bool& link)
	{
		WIN32_FILE_ATTRIBUTE_DATA a;
		if (!GetFileAttributesExA(dir, GetFileExInfoStandard, &a))
		{
			const DWORD e = GetLastError();
			exists = false;
			return e == ERROR_PATH_NOT_FOUND || e == ERROR_FILE_NOT_FOUND || e == ERROR_INVALID_NAME;
		}
		exists = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
		written = a.ftLastWriteTime;
		link = (a.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
		return true;
	}

	// A present listing from an earlier join still holds if the folder is a
	// plain folder whose write time (it changes whenever a name is added,
	// removed or renamed) hasn't moved. Never one that couldn't be read.
	bool StillHolds(const Listing& l)
	{
		if (l.unknown || !l.exists || !l.reusable)
			return false;
		bool exists = false, link = false;
		FILETIME written = {};
		if (!Probe(l.dir.c_str(), exists, written, link))
			return false;
		return exists && !link && CompareFileTime(&written, &l.written) == 0;
	}

	unsigned long long Ticks(const FILETIME& f)
	{
		return (static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime;
	}

	// Reads one folder: absent, present with its names, or "can't tell"
	// (access denied, say). The listing first, its write time after (fs_cache.h
	// has why): a folder that isn't there costs one call.
	std::shared_ptr<Listing> List(const char* dir, size_t len, unsigned join)
	{
		auto listing = std::make_shared<Listing>();
		listing->dir.assign(dir, len);
		listing->join = join;
		char pattern[sizeof(Parts::buf) + 4];
		if (len + 3 > sizeof(pattern))
		{
			listing->exists = true;
			listing->unknown = true;
			return listing;
		}
		std::memcpy(pattern, dir, len);
		pattern[len] = '\\';
		pattern[len + 1] = '*';
		pattern[len + 2] = '\0';
		FILETIME start;
		GetSystemTimeAsFileTime(&start);
		WIN32_FIND_DATAA fd;
		HANDLE h = FindFirstFileExA(pattern, FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
		if (h == INVALID_HANDLE_VALUE)
		{
			const DWORD e = GetLastError();
			if (e == ERROR_PATH_NOT_FOUND || e == ERROR_FILE_NOT_FOUND || e == ERROR_DIRECTORY || e == ERROR_INVALID_NAME)
				return listing;   // no such folder: nothing in it can be opened
			listing->exists = true;
			listing->unknown = true;
			return listing;
		}
		listing->exists = true;
		do
		{
			uint64_t hash = kFnvBasis;
			bool ascii = true;
			for (const char* s = fd.cFileName; *s; ++s)
			{
				if (static_cast<unsigned char>(*s) >= 0x80)
				{
					ascii = false;
					break;
				}
				hash = Fnv(hash, Lower(*s));
			}
			// A name with other characters can't match a query (queries are
			// ASCII), so leaving it out never answers "absent" for a real file.
			if (ascii)
				listing->names.push_back(hash);
		} while (FindNextFileA(h, &fd));
		FindClose(h);
		AtTestPoint(TestPoint::Listed);
		std::sort(listing->names.begin(), listing->names.end());
		listing->names.erase(std::unique(listing->names.begin(), listing->names.end()), listing->names.end());
		listing->names.shrink_to_fit();
		// Reusable in a later join only if nothing changed in the 2 s before the
		// listing started, nor since. A changed folder is listed again next join.
		bool exists = false, link = false;
		pattern[len] = '\0';
		if (Probe(pattern, exists, listing->written, link) && exists)
		{
			const unsigned long long kSettled = 2ULL * 10000000ULL;   // 2 s in 100 ns units
			listing->link = link;
			listing->reusable = !link && Ticks(listing->written) + kSettled <= Ticks(start);
		}
		return listing;
	}

	// A folder this join doesn't know yet, from the nearest folder above it that
	// this join does know: absent if that one is absent, or was listed without
	// the next name on the way down. Never from a link, a folder that couldn't
	// be read or one not checked this join. No system call.
	bool InferAbsent(const Parts& p, unsigned join)
	{
		uint32_t at[kMaxSeps];
		uint64_t before[kMaxSeps];
		const size_t k = Seps(p.buf, p.dirLen, at, before);
		const size_t stop = k > kMaxAncestors ? k - kMaxAncestors : 0;
		bool absent = false;
		AcquireSRWLockShared(&g_lock);
		for (size_t i = k; i-- > stop;)
		{
			const std::shared_ptr<Listing>* found = FindLocked(before[i], p.buf, at[i]);
			if (!found)
				continue;
			const Listing& above = **found;
			if (!above.excluded && !above.link && !above.unknown && above.join.load() == join)
			{
				if (!above.exists)
				{
					absent = true;
				}
				else
				{
					const size_t from = at[i] + 1;
					const size_t to = i + 1 < k ? at[i + 1] : p.dirLen;
					absent = !std::binary_search(above.names.begin(), above.names.end(), Fnv(p.buf + from, to - from));
				}
			}
			break;   // the nearest folder known above decides
		}
		ReleaseSRWLockShared(&g_lock);
		return absent;
	}

	// Keeps a new listing for this join unless a write dropped anything since
	// `epoch` was read (then null: it may have missed what the write made).
	// Another thread's listing for this join, kept meanwhile, wins.
	std::shared_ptr<Listing> Keep(std::shared_ptr<Listing> fresh, uint64_t hash, uint64_t epoch, unsigned join, bool replace = false)
	{
		AtTestPoint(TestPoint::BeforeInsert);
		std::shared_ptr<Listing> kept, displaced;   // displaced is freed after the lock
		AcquireSRWLockExclusive(&g_lock);
		if (g_epoch.load(std::memory_order_acquire) == epoch)
		{
			std::shared_ptr<Listing>* slot = FindLocked(hash, fresh->dir.data(), fresh->dir.size());
			if (slot && (*slot)->join.load() == join && !replace)
			{
				kept = *slot;
			}
			else
			{
				kept = fresh;
				if (slot)
				{
					displaced = std::move(*slot);
					*slot = std::move(fresh);
				}
				else
				{
					// The one allocation under the lock: it must not leave it held.
					try
					{
						g_folders[hash].push_back(std::move(fresh));
					}
					catch (...)
					{
						ReleaseSRWLockExclusive(&g_lock);
						throw;
					}
				}
			}
		}
		ReleaseSRWLockExclusive(&g_lock);
		return kept;
	}

	// After a folder turned out not to be there: makes the folders above it
	// known, from the nearest known one down (or from kKnowAbove up, never a
	// bare drive), stopping at the first that isn't there, can't answer, or
	// doesn't have the next name. InferAbsent then answers for every other
	// missing folder beside it with no system call. Without this each missing
	// folder costs a call of its own (the game asks for the same texture in a
	// dozen search folders, each in a model folder that search folder lacks).
	// Only folders that are there get listed here, bar the topmost.
	void KnowAbove(const Parts& p, unsigned join, uint64_t epoch)
	{
		uint32_t at[kMaxSeps];
		uint64_t before[kMaxSeps];
		const size_t k = Seps(p.buf, p.dirLen, at, before);
		const size_t stop = k > kKnowAbove ? k - kKnowAbove : 1;   // at[0] is the bare drive
		if (k <= stop)
			return;
		size_t from = stop;
		std::shared_ptr<Listing> listing;
		AcquireSRWLockShared(&g_lock);
		for (size_t i = k; i-- > stop;)
		{
			const std::shared_ptr<Listing>* found = FindLocked(before[i], p.buf, at[i]);
			if (found && (*found)->join.load() == join)
			{
				listing = *found;
				from = i;
				break;
			}
		}
		ReleaseSRWLockShared(&g_lock);
		for (size_t i = from; i < k; ++i)
		{
			if (!listing)
			{
				// One kept from an earlier join is used again if the folder is as it was.
				AcquireSRWLockShared(&g_lock);
				if (const std::shared_ptr<Listing>* found = FindLocked(before[i], p.buf, at[i]))
					listing = *found;
				ReleaseSRWLockShared(&g_lock);
				if (listing && !listing->excluded && StillHolds(*listing))
				{
					listing->join = join;
					++g_reused;
				}
				else
				{
					listing = Keep(List(p.buf, at[i], join), before[i], epoch, join);
					++g_listed;
				}
			}
			if (!listing || listing->excluded || listing->link || listing->unknown || !listing->exists)
				return;
			const size_t nameFrom = at[i] + 1;
			const size_t nameTo = i + 1 < k ? at[i + 1] : p.dirLen;
			if (!std::binary_search(listing->names.begin(), listing->names.end(), Fnv(p.buf + nameFrom, nameTo - nameFrom)))
				return;   // the next folder down isn't there
			listing = nullptr;
		}
	}

	// --- The download folder's change watch ------------------------------------
	// garrysmod\download is excluded because the game's downloads write to it
	// without passing the hooks. While a server is played (g_play) it is answered
	// for all the same, under a change watch on the whole tree: Windows signals
	// the watch when any name in it is added, removed or renamed, and the watch is
	// asked (one call that doesn't wait) before every answer. A listing made
	// under the watch is good only while the watch's count hasn't moved; any
	// signal, a failed re-arm or a write seen by the hooks moves it. Never while
	// a join loads: that is when downloads land.
	SRWLOCK g_treeLock = SRWLOCK_INIT;
	HANDLE g_treeWatch = nullptr;
	std::string g_treeRoot;                  // "x:\...\garrysmod\download", lowercase
	ULONGLONG g_treeFailedAt = 0;            // when it last couldn't be watched (tried again after 5 s)
	std::atomic<uint64_t> g_treeGen{ 1 };

	// The download folder a (lowercase, split) folder path is in: its length, or 0.
	size_t DownloadRoot(const char* dir, size_t len)
	{
		static constexpr std::string_view kDownload = "\\garrysmod\\download";
		const std::string_view d(dir, len);
		const size_t at = d.find(kDownload);
		if (at == std::string_view::npos)
			return 0;
		const size_t end = at + kDownload.size();
		return (end == len || dir[end] == '\\') ? end : 0;
	}

	void CloseTreeWatch()
	{
		AcquireSRWLockExclusive(&g_treeLock);
		if (g_treeWatch)
			FindCloseChangeNotification(g_treeWatch);
		g_treeWatch = nullptr;
		g_treeRoot.clear();
		g_treeFailedAt = 0;
		g_treeGen.fetch_add(1, std::memory_order_acq_rel);
		ReleaseSRWLockExclusive(&g_treeLock);
	}

	// Whether the tree is watched and nothing has changed in it unseen; `gen` is
	// then the count a listing made now may carry. A signal is re-armed first and
	// counted after, so a change between the two signals again.
	bool WatchCheck(const char* root, size_t rootLen, uint64_t& gen)
	{
		bool ok = false;
		AcquireSRWLockExclusive(&g_treeLock);
		if (!g_treeWatch)
		{
			const ULONGLONG now = GetTickCount64();
			if (g_treeFailedAt == 0 || now - g_treeFailedAt >= 5000)
			{
				char path[sizeof(Parts::buf)];
				if (rootLen < sizeof(path))
				{
					std::memcpy(path, root, rootLen);
					path[rootLen] = '\0';
					const HANDLE h = FindFirstChangeNotificationA(path, TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME);
					if (h && h != INVALID_HANDLE_VALUE)
					{
						bool kept = true;
						try
						{
							g_treeRoot.assign(root, rootLen);
						}
						catch (...)
						{
							kept = false;
						}
						if (kept)
						{
							g_treeWatch = h;
							g_treeFailedAt = 0;
							g_treeGen.fetch_add(1, std::memory_order_acq_rel);   // nothing listed before the watch is trusted
						}
						else
						{
							FindCloseChangeNotification(h);
							g_treeFailedAt = now ? now : 1;
						}
					}
					else
					{
						g_treeFailedAt = now ? now : 1;
					}
				}
			}
		}
		if (g_treeWatch && g_treeRoot.size() == rootLen && std::memcmp(g_treeRoot.data(), root, rootLen) == 0)
		{
			const DWORD w = WaitForSingleObject(g_treeWatch, 0);
			if (w == WAIT_TIMEOUT)
			{
				ok = true;
			}
			else if (w == WAIT_OBJECT_0 && FindNextChangeNotification(g_treeWatch))
			{
				g_treeGen.fetch_add(1, std::memory_order_acq_rel);
				++g_watchChanges;
				ok = true;
			}
			else
			{
				// The watch is gone (the folder was removed, say): not answered until it can be watched again.
				FindCloseChangeNotification(g_treeWatch);
				g_treeWatch = nullptr;
				g_treeRoot.clear();
				g_treeFailedAt = GetTickCount64();
				g_treeGen.fetch_add(1, std::memory_order_acq_rel);
			}
		}
		gen = g_treeGen.load(std::memory_order_acquire);
		ReleaseSRWLockExclusive(&g_treeLock);
		return ok;
	}

	// Whether a folder may be answered for under the watch right now.
	bool WatchedNow(const Parts& p, uint64_t& gen)
	{
		if (!g_play.load(std::memory_order_relaxed))
			return false;
		const size_t root = DownloadRoot(p.buf, p.dirLen);
		return root != 0 && WatchCheck(p.buf, root, gen);
	}

	// A folder this join doesn't know yet: excluded, absent from the folder
	// above, or listed. Null if a write got in the way.
	std::shared_ptr<Listing> Fill(const Parts& p, unsigned join)
	{
		const uint64_t epoch = g_epoch.load(std::memory_order_acquire);
		std::shared_ptr<Listing> fresh;
		if (ExcludedFast(p.buf, p.dirLen))
		{
			uint64_t gen = 0;
			if (WatchedNow(p, gen))
			{
				// Listed itself, always: nothing is taken from the folder above here.
				fresh = List(p.buf, p.dirLen, join);
				fresh->reusable = false;
				fresh->watched = true;
				fresh->watchGen = gen;
				++g_listed;
			}
			else
			{
				fresh = std::make_shared<Listing>();
				fresh->dir.assign(p.buf, p.dirLen);
				fresh->exists = true;
				fresh->excluded = true;
				fresh->join = join;
			}
			// Whatever is kept for this folder is replaced: a marker by a listing, or the other way.
			return Keep(std::move(fresh), p.dirHash, epoch, join, true);
		}
		else if (InferAbsent(p, join))
		{
			fresh = std::make_shared<Listing>();
			fresh->dir.assign(p.buf, p.dirLen);
			fresh->join = join;   // not reusable: a later join checks it again
			++g_inferred;
		}
		else
		{
			fresh = List(p.buf, p.dirLen, join);
			++g_listed;
			// Not there: the next one asked for is likely beside it. Know the folders
			// above, so those are answered without a call each.
			if (!fresh->exists)
				KnowAbove(p, join, epoch);
		}
		return Keep(std::move(fresh), p.dirHash, epoch, join);
	}

	// noFolder (optional): set when the answer is Absent because the folder itself isn't there.
	Answer LookupParts(const Parts& p, bool* noFolder = nullptr)
	{
		if (noFolder)
			*noFolder = false;
		const unsigned join = g_join.load();
		std::shared_ptr<Listing> listing;
		AcquireSRWLockShared(&g_lock);
		if (std::shared_ptr<Listing>* found = FindLocked(p.dirHash, p.buf, p.dirLen))
			listing = *found;
		ReleaseSRWLockShared(&g_lock);
		if (listing && (listing->excluded || listing->watched))
		{
			// The download folder: its listing only under the watch, in game, and
			// while the watch hasn't moved since; otherwise as any excluded folder.
			uint64_t gen = 0;
			const bool can = (listing->watched || DownloadRoot(p.buf, p.dirLen) != 0) && WatchedNow(p, gen);
			if (listing->watched && can && listing->watchGen == gen)
			{
				listing->join = join;
			}
			else if (listing->excluded && !can)
			{
				listing->join = join;   // still in use: not dropped
				return Answer::Unknown;
			}
			else
			{
				listing = nullptr;   // Fill decides again
			}
		}
		else if (listing && listing->join.load() != join)
		{
			// From an earlier join: used again only if the folder is as it was.
			// An absent one is looked at again (from the folder above, or one call).
			if (listing->excluded)
			{
				listing->join = join;   // still in use: not dropped
			}
			else if (StillHolds(*listing))
			{
				listing->join = join;
				++g_reused;
			}
			else
			{
				listing = nullptr;
			}
		}
		if (!listing)
		{
			listing = Fill(p, join);
			if (!listing)
				return Answer::Unknown;
		}
		if (listing->excluded || listing->unknown)
			return Answer::Unknown;
		if (!listing->exists)
		{
			if (noFolder)
				*noFolder = true;
			if (listing->watched)
				++g_watchedAnswers;
			return Answer::Absent;
		}
		if (std::binary_search(listing->names.begin(), listing->names.end(), p.nameHash))
			return Answer::Present;
		if (listing->watched)
			++g_watchedAnswers;
		return Answer::Absent;
	}

	// What a write does: drops the folder and every folder above it, so none of
	// them can answer for a name the write makes. Counts the epoch up first, so
	// a listing that's under way isn't kept.
	void InvalidateDir(const char* dir, size_t len)
	{
		uint32_t at[kMaxSeps];
		uint64_t before[kMaxSeps];
		const size_t k = Seps(dir, len, at, before);
		const uint64_t whole = Fnv(dir, len);
		std::vector<std::shared_ptr<Listing>> dropped;   // freed after the lock
		dropped.reserve(k + 1);
		// A write into the download folder that the hooks did see: nothing listed under the watch stands.
		if (DownloadRoot(dir, len) != 0)
			g_treeGen.fetch_add(1, std::memory_order_acq_rel);
		AcquireSRWLockExclusive(&g_lock);
		g_epoch.fetch_add(1, std::memory_order_acq_rel);
		DropLocked(whole, dir, len, dropped);
		for (size_t i = 0; i < k; ++i)
			DropLocked(before[i], dir, at[i], dropped);
		ReleaseSRWLockExclusive(&g_lock);
	}

	// --- The hook ------------------------------------------------------------------
#ifdef _WIN64
	using FopenFn = void* (*)(void*, const char*, const char*, uintptr_t, int64_t*);
	const uint8_t kRbCheck[] = { 0x80, 0x3B, 0x72, 0x75 };   // cmp byte [rbx],'r'; jne
	const uint8_t kRbCheck2[] = { 0x80, 0x7B, 0x01, 0x62 };  // cmp byte [rbx+1],'b'
	constexpr size_t kRbAt = 0x9F;
#else
	using FopenFn = void*(__thiscall*)(void*, const char*, const char*, uintptr_t, int64_t*);
	const uint8_t kRbCheck[] = { 0x80, 0x3E, 0x72, 0x75 };   // cmp byte [esi],'r'; jne
	const uint8_t kRbCheck2[] = { 0x80, 0x7E, 0x01, 0x62 };  // cmp byte [esi+1],'b'
	constexpr size_t kRbAt = 0x7C;
#endif
	constexpr int kFopenSlot = 129;

	FopenFn g_fopen = nullptr;
	void* g_object = nullptr;
	void** g_originalVtable = nullptr;
	void** g_copy = nullptr;            // [0] = the complete-object locator, then the slots

	bool ReadsOnly(const char* options)
	{
		if (!options || !*options)
			return false;
		for (const char* p = options; *p; ++p)
			if (*p == 'w' || *p == 'a' || *p == '+')
				return false;
		return options[0] == 'r';
	}

	void* Fopen(void* self, const char* name, const char* options, uintptr_t flags, int64_t* size)
	{
		const bool active = g_active.load(std::memory_order_relaxed) || g_play.load(std::memory_order_relaxed);
		Parts parts;
		bool wrote = false, wroteWatched = false;
		if (active)
		{
			++g_opens;
			// A folder not known yet is listed here, which allocates: see Fault.
			try
			{
				if (SplitFast(name, parts))
				{
					if (ReadsOnly(options))
					{
						if (LookupParts(parts) == Answer::Absent)
						{
							++g_absent;
							if (const DWORD w = g_watchThread.load(std::memory_order_relaxed); w != 0 && w == GetCurrentThreadId())
								++g_watchAnswered;
							SetLastError(ERROR_FILE_NOT_FOUND);
							return nullptr;   // what FS_fopen returns for a file that isn't there
						}
					}
					else if (!ExcludedFast(parts.buf, parts.dirLen))
					{
						InvalidateDir(parts.buf, parts.dirLen);   // a write: the listings may be stale
						wrote = true;
					}
					else if (DownloadRoot(parts.buf, parts.dirLen) != 0)
					{
						g_treeGen.fetch_add(1, std::memory_order_acq_rel);   // a write into the watched folder
						wroteWatched = true;
					}
				}
			}
			catch (...)
			{
				wrote = false;
				Fault();
			}
			++g_passed;
		}
		// The frame recorder's watch: this thread's opens, timed.
		const DWORD watched = g_watchThread.load(std::memory_order_relaxed);
		const bool watch = watched != 0 && watched == GetCurrentThreadId();
		LARGE_INTEGER t0{}, t1{};
		if (watch)
			QueryPerformanceCounter(&t0);
		void* file = g_fopen(self, name, options, flags, size);
		if (watch)
		{
			QueryPerformanceCounter(&t1);
			NoteWatched(name, t1.QuadPart - t0.QuadPart);
		}
		try
		{
			// Again now the file exists: a listing made since the first drop may
			// have missed it, and the epoch keeps one still under way from being kept.
			if (wrote)
				InvalidateDir(parts.buf, parts.dirLen);
			if (wroteWatched)
				g_treeGen.fetch_add(1, std::memory_order_acq_rel);   // again now the file exists
			// The join's big files, for warming them before the next join to this
			// server, and its Workshop items (prewarm.h). FS_fopen gives back the
			// file's size; prewarm keeps only what it needs.
			if (active && file && ReadsOnly(options))
				prewarm::Opened(name, size ? *size : -1);
		}
		catch (...)
		{
			Fault();   // the file is open all the same
		}
		return file;
	}

#ifdef _WIN64
	void* HookFopen(void* self, const char* name, const char* options, uintptr_t flags, int64_t* size)
	{
		return Fopen(self, name, options, flags, size);
	}
#else
	// thiscall: `this` in ecx, the rest on the stack, callee cleans; fastcall
	// with an unused edx has the same shape.
	void* __fastcall HookFopen(void* self, void*, const char* name, const char* options, uintptr_t flags, int64_t* size)
	{
		return Fopen(self, name, options, flags, size);
	}
#endif

	bool InModule(HMODULE mod, const void* p, size_t len)
	{
		uintptr_t base = 0;
		size_t size = 0;
		if (!pe_image::ImageRange(mod, base, size))
			return false;
		const auto a = reinterpret_cast<uintptr_t>(p);
		return a >= base && a + len <= base + size;
	}

	// The object's class from MSVC RTTI (the locator before the vtable).
	bool IsFileSystemStdio(HMODULE mod, void** vtable)
	{
		if (!InModule(mod, vtable - 1, sizeof(void*)))
			return false;
		auto* col = static_cast<const uint32_t*>(vtable[-1]);
		if (!InModule(mod, col, 6 * sizeof(uint32_t)) || col[1] != 0)   // offset 0: the primary vtable
			return false;
#ifdef _WIN64
		if (col[0] != 1)
			return false;
		const uintptr_t image = reinterpret_cast<uintptr_t>(col) - col[5];
		auto* name = reinterpret_cast<const char*>(image + col[3] + 16);
#else
		if (col[0] != 0)
			return false;
		auto* name = reinterpret_cast<const char*>(static_cast<uintptr_t>(col[3]) + 8);
#endif
		static const char kName[] = ".?AVCFileSystem_Stdio@@";
		return InModule(mod, name, sizeof(kName)) && std::memcmp(name, kName, sizeof(kName)) == 0;
	}
}
#endif

namespace fs_cache
{
	namespace detail
	{
		bool Split(const char* path, std::string& dir, std::string& name)
		{
			Parts p;
			if (!SplitFast(path, p))
				return false;
			dir.assign(p.buf, p.dirLen);
			name.assign(p.buf + p.nameOff, p.nameLen);
			return true;
		}

		bool Excluded(const std::string& dir)
		{
			return ExcludedFast(dir.data(), dir.size());
		}

		Answer Lookup(const std::string& dir, const std::string& name)
		{
#ifdef _WIN32
			Parts p;
			if (dir.size() + 1 + name.size() >= sizeof(p.buf))
				return Answer::Unknown;
			std::memcpy(p.buf, dir.data(), dir.size());
			p.buf[dir.size()] = '\\';
			std::memcpy(p.buf + dir.size() + 1, name.data(), name.size());
			p.buf[dir.size() + 1 + name.size()] = '\0';
			p.dirLen = static_cast<uint32_t>(dir.size());
			p.nameOff = p.dirLen + 1;
			p.nameLen = static_cast<uint32_t>(name.size());
			p.dirHash = Fnv(dir.data(), dir.size());
			p.nameHash = Fnv(name.data(), name.size());
			return LookupParts(p);
#else
			(void)dir; (void)name;
			return Answer::Unknown;
#endif
		}

		Answer LookupPath(const char* path, bool* noFolder)
		{
			if (noFolder)
				*noFolder = false;
#ifdef _WIN32
			Parts p;
			if (!path || !SplitFast(path, p))
				return Answer::Unknown;
			return LookupParts(p, noFolder);
#else
			(void)path;
			return Answer::Unknown;
#endif
		}

		void InvalidatePath(const char* path)
		{
#ifdef _WIN32
			Parts p;
			if (path && SplitFast(path, p))
				InvalidateDir(p.buf, p.dirLen);
#else
			(void)path;
#endif
		}

		void Invalidate(const std::string& dir)
		{
#ifdef _WIN32
			InvalidateDir(dir.data(), dir.size());
#else
			(void)dir;
#endif
		}

		void Clear()
		{
#ifdef _WIN32
			CloseTreeWatch();
			decltype(g_folders) dropped;   // freed after the lock
			AcquireSRWLockExclusive(&g_lock);
			g_folders.swap(dropped);
			g_epoch.fetch_add(1, std::memory_order_acq_rel);
			ReleaseSRWLockExclusive(&g_lock);
#endif
		}

		void NewJoin()
		{
#ifdef _WIN32
			// Drops what no join used lately: folders differ from server to
			// server, and on 32-bit the address space is worth having back.
			const unsigned join = ++g_join;
			std::vector<std::shared_ptr<Listing>> dropped;   // freed after the lock
			AcquireSRWLockExclusive(&g_lock);
			for (auto it = g_folders.begin(); it != g_folders.end();)
			{
				std::vector<std::shared_ptr<Listing>>& v = it->second;
				for (size_t i = 0; i < v.size();)
				{
					if (v[i]->join.load() + kKeepJoins < join)
					{
						dropped.push_back(std::move(v[i]));
						v[i] = std::move(v.back());
						v.pop_back();
					}
					else
					{
						++i;
					}
				}
				it = v.empty() ? g_folders.erase(it) : std::next(it);
			}
			ReleaseSRWLockExclusive(&g_lock);
#endif
		}

		size_t Folders()
		{
#ifdef _WIN32
			size_t n = 0;
			AcquireSRWLockShared(&g_lock);
			for (const auto& bucket : g_folders)
				n += bucket.second.size();
			ReleaseSRWLockShared(&g_lock);
			return n;
#else
			return 0;
#endif
		}

		void SetTestHook(void (*hook)(TestPoint))
		{
#ifdef _WIN32
			g_testHook.store(hook, std::memory_order_release);
#else
			(void)hook;
#endif
		}

		long long Faults()
		{
#ifdef _WIN32
			return g_faults.load();
#else
			return 0;
#endif
		}

#ifdef _WIN32
		namespace
		{
			void* (*g_testOpen)(const char*) = nullptr;
#ifdef _WIN64
			void* TestOpen(void*, const char* name, const char*, uintptr_t, int64_t*) { return g_testOpen(name); }
#else
			void* __fastcall TestOpen(void*, void*, const char* name, const char*, uintptr_t, int64_t*) { return g_testOpen(name); }
#endif
		}
#endif

		void* OpenForTest(const char* path, const char* options, void* (*real)(const char*))
		{
#ifdef _WIN32
			const FopenFn was = g_fopen;
			g_testOpen = real;
			g_fopen = reinterpret_cast<FopenFn>(&TestOpen);
			void* file = Fopen(nullptr, path, options, 0, nullptr);
			g_fopen = was;
			return file;
#else
			(void)path; (void)options; (void)real;
			return nullptr;
#endif
		}

		void SetActiveForTest(bool on)
		{
#ifdef _WIN32
			g_active = on;
#else
			(void)on;
#endif
		}

		void SetPlayAnswersForTest(bool on)
		{
#ifdef _WIN32
			g_play = on;
#else
			(void)on;
#endif
		}

		bool SwapIn(void** slot, void* original, void* ours)
		{
#ifdef _WIN32
			if (*slot == ours)
				return true;
			return InterlockedCompareExchangePointer(reinterpret_cast<PVOID volatile*>(slot), ours, original) == original;
#else
			(void)slot; (void)original; (void)ours;
			return false;
#endif
		}
	}

	bool Install(std::string& why)
	{
#ifdef _WIN32
		if (g_object)
			return true;
		HMODULE fs = GetModuleHandleW(L"filesystem_stdio.dll");
		if (!fs)
		{
			why = "filesystem_stdio.dll not loaded";
			return false;
		}
		using CreateInterfaceFn = void* (*)(const char*, int*);
		auto create = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(fs, "CreateInterface"));
		void* object = create ? create("VFileSystem022", nullptr) : nullptr;
		if (!object)
		{
			why = "no VFileSystem022";
			return false;
		}
		if (g_copy)
		{
			// Taken out earlier this session (Uninstall keeps the copy: another
			// thread may still be reading through it). The same copy goes back,
			// over the game's own vtable only. Before 1.7.1 this returned at once,
			// and the hook stayed out for the rest of the session.
			if (!detail::SwapIn(static_cast<void**>(object), g_originalVtable, g_copy + 1))
			{
				why = "the file system's vtable was replaced by something else since";
				return false;
			}
			g_object = object;
			return true;
		}
		void** vtable = *static_cast<void***>(object);
		if (!IsFileSystemStdio(fs, vtable))
		{
			why = "the file system isn't CFileSystem_Stdio";
			return false;
		}
		uint8_t* text = nullptr;
		size_t textSize = 0;
		if (!pe_image::TextSection(fs, text, textSize))
		{
			why = "filesystem_stdio has no code section";
			return false;
		}
		auto inText = [&](const void* p) { return p >= text && p < text + textSize; };
		size_t slots = 0;
		while (slots < 512 && inText(vtable[slots]))
			++slots;
		if (slots <= kFopenSlot)
		{
			why = "the file system's vtable is too short";
			return false;
		}
		auto* fopen = static_cast<const uint8_t*>(vtable[kFopenSlot]);
		if (!InModule(fs, fopen + kRbAt, 9) || std::memcmp(fopen + kRbAt, kRbCheck, 4) != 0 ||
			std::memcmp(fopen + kRbAt + 5, kRbCheck2, 4) != 0)
		{
			why = "slot 129 isn't FS_fopen (different GMod build)";
			return false;
		}

		// The copy: the locator, then every slot, FS_fopen's replaced. Never
		// freed: another thread may still be reading through it.
		g_copy = static_cast<void**>(VirtualAlloc(nullptr, (slots + 1) * sizeof(void*), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		if (!g_copy)
		{
			why = "couldn't allocate the vtable copy";
			return false;
		}
		g_copy[0] = vtable[-1];
		std::memcpy(g_copy + 1, vtable, slots * sizeof(void*));
		g_fopen = reinterpret_cast<FopenFn>(vtable[kFopenSlot]);
		g_copy[1 + kFopenSlot] = reinterpret_cast<void*>(&HookFopen);
		DWORD old;
		VirtualProtect(g_copy, (slots + 1) * sizeof(void*), PAGE_READONLY, &old);
		g_object = object;
		g_originalVtable = vtable;
		InterlockedExchangePointer(static_cast<PVOID*>(object), g_copy + 1);
		return true;
#else
		why = "Windows only";
		return false;
#endif
	}

	bool Uninstall()
	{
#ifdef _WIN32
		if (!g_object)
			return false;
		SetActive(false);
		SetPlayAnswers(false);
		detail::Clear();
		if (InterlockedCompareExchangePointer(static_cast<PVOID*>(g_object), g_originalVtable, g_copy + 1) != g_copy + 1)
			return false;   // someone else swapped it since: leave theirs
		g_object = nullptr;
		return true;
#else
		return false;
#endif
	}

	void SetActive(bool on)
	{
#ifdef _WIN32
		// Listings stay between joins; each new join checks a folder's write
		// time before it trusts the listing from an earlier one, and drops the
		// ones no recent join used.
		if (on)
			detail::NewJoin();
		g_active = on && g_object;
#else
		(void)on;
#endif
	}

	void SetPlayAnswers(bool on)
	{
#ifdef _WIN32
		g_play = on && g_object;
#else
		(void)on;
#endif
	}

	void Watch(bool on)
	{
		if (on && g_qpcMs == 0)
		{
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			g_qpcMs = f.QuadPart > 0 ? 1000.0 / static_cast<double>(f.QuadPart) : 0;
		}
		g_watchThread.store(on ? GetCurrentThreadId() : 0, std::memory_order_relaxed);
	}

	uint64_t WatchCount()
	{
		return g_watchSeq;
	}

	uint64_t WatchAnswered()
	{
		return g_watchAnswered;
	}

	size_t WatchRecent(uint64_t afterSeq, Opened* out, size_t max)
	{
		const uint64_t newest = g_watchSeq;
		uint64_t first = afterSeq + 1;
		if (newest >= kWatchKept && first < newest - kWatchKept + 1)
			first = newest - kWatchKept + 1;
		if (max < newest - first + 1 && newest >= first)
			first = newest - max + 1;
		size_t n = 0;
		for (uint64_t seq = first; seq <= newest && n < max; ++seq)
		{
			const Opened& o = g_watched[(seq - 1) % kWatchKept];
			if (o.seq == seq)
				out[n++] = o;
		}
		return n;
	}

	std::string Describe()
	{
#ifdef _WIN32
		return std::string(g_object ? (g_active ? "on, active" : g_play ? "on, answering in game" : "on, idle") : "off") + ": " +
			std::to_string(g_absent.load()) + " of " + std::to_string(g_opens.load()) +
			" opens answered \"not there\" from " + std::to_string(g_listed.load()) + " folder listings (" +
			std::to_string(g_reused.load()) + " reused from earlier joins), " +
			std::to_string(g_inferred.load()) + " folders known absent from the folder above, " +
			std::to_string(g_passed.load()) + " opened as before" +
			(g_watchedAnswers.load() ? ", " + std::to_string(g_watchedAnswers.load()) + " answered in the download folder under its change watch (" +
				std::to_string(g_watchChanges.load()) + " changes seen)" : "") +
			(g_faults.load() ? ", stopped " + std::to_string(g_faults.load()) + " time(s) for the rest of a join (out of memory)" : "");
#else
		return "unsupported";
#endif
	}
}
