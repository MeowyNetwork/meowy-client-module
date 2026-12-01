#include "file_probes.h"
#include "fs_cache.h"
#include "lua_profile.h"
#include "read_ahead.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "pe_image.h"
#endif

namespace file_probes
{
	namespace
	{
		std::atomic<bool> g_answering{ false };
		std::atomic<unsigned long long> g_allCalls{ 0 }, g_allAnswered{ 0 };
	}

	namespace detail
	{
		bool ReadsExisting(unsigned long access, unsigned long disposition)
		{
#ifdef _WIN32
			// Anything that can create, change or delete: not ours to answer.
			const unsigned long writes = GENERIC_WRITE | GENERIC_ALL | DELETE | WRITE_DAC | WRITE_OWNER
				| FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES;
			return disposition == OPEN_EXISTING && (access & writes) == 0;
#else
			(void)access; (void)disposition;
			return false;
#endif
		}

		bool Narrow(const wchar_t* path, char* out, size_t size)
		{
			if (!path || !out || size == 0)
				return false;
			size_t i = 0;
			for (; path[i]; ++i)
			{
				if (i + 1 >= size || path[i] >= 0x80)
					return false;
				out[i] = static_cast<char>(path[i]);
			}
			out[i] = '\0';
			return i > 0;
		}

		bool AnswerAbsent(const char* path, unsigned long access, unsigned long disposition, bool* writes, bool* noFolder)
		{
			if (writes)
				*writes = false;
			if (noFolder)
				*noFolder = false;
			if (!path)
				return false;
			if (!ReadsExisting(access, disposition))
			{
				fs_cache::detail::InvalidatePath(path);
				if (writes)
					*writes = true;
				return false;
			}
			return fs_cache::detail::LookupPath(path, noFolder) == fs_cache::detail::Answer::Absent;
		}

		void SetAnsweringForTest(bool on)
		{
			g_answering = on;
		}

		std::string ShortPath(const char* path)
		{
			if (!path)
				return std::string();
			std::string p(path);
			for (char& c : p)
			{
				if (c == '\\')
					c = '/';
				else if (c >= 'A' && c <= 'Z')
					c = static_cast<char>(c - 'A' + 'a');
			}
			// A Workshop item's own folder: ".../workshop/content/4000/<id>/rest" -> "workshop/rest".
			const std::string ws = "/workshop/content/4000/";
			size_t at = p.rfind(ws);
			if (at != std::string::npos)
			{
				const size_t slash = p.find('/', at + ws.size());
				return slash == std::string::npos ? std::string("workshop") : "workshop/" + p.substr(slash + 1);
			}
			const std::string game = "garrysmod/";
			at = p.rfind(game);
			if (at != std::string::npos)
				return p.substr(at + game.size());
			// Anything else (Steam, Windows): its last 80 characters.
			return p.size() > 80 ? p.substr(p.size() - 80) : p;
		}

		std::string FolderKey(const char* path)
		{
			const std::string p = ShortPath(path);
			const size_t last = p.rfind('/');
			const std::string name = last == std::string::npos ? p : p.substr(last + 1);
			const size_t dot = name.rfind('.');
			const std::string ext = dot == std::string::npos ? std::string("(no extension)") : "*" + name.substr(dot);
			if (last == std::string::npos)
				return "(top) " + ext;
			const std::string dirs = p.substr(0, last);
			size_t second = dirs.find('/');
			if (second != std::string::npos)
				second = dirs.find('/', second + 1);
			return (second == std::string::npos ? dirs : dirs.substr(0, second)) + " " + ext;
		}
	}

#ifdef _WIN32
	namespace
	{
		using CreateWFn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
		using CreateAFn = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
		using AttrWFn = BOOL(WINAPI*)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
		using AttrAFn = BOOL(WINAPI*)(LPCSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
		using ReadFn = BOOL(WINAPI*)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
		using SeekFn = DWORD(WINAPI*)(HANDLE, LONG, PLONG, DWORD);
		using SeekExFn = BOOL(WINAPI*)(HANDLE, LARGE_INTEGER, PLARGE_INTEGER, DWORD);
		using DiskFn = BOOL(WINAPI*)(LPCSTR, LPDWORD, LPDWORD, LPDWORD, LPDWORD);

		struct Slot
		{
			const char* name;
			void* hook;
			void** at = nullptr;
			void* original = nullptr;
		};
		CreateWFn g_createW = nullptr;
		CreateAFn g_createA = nullptr;
		AttrWFn g_attrW = nullptr;
		AttrAFn g_attrA = nullptr;
		// Counted only (never answered). Optional: a build that doesn't import one goes without.
		ReadFn g_read = nullptr;
		SeekFn g_seek = nullptr;
		SeekExFn g_seekEx = nullptr;
		DiskFn g_disk = nullptr;
		bool g_installed = false;

		// The watch: one thread's, read from that thread.
		std::atomic<bool> g_watch{ false };
		std::atomic<DWORD> g_watchThread{ 0 };
		Totals g_totals;
		long long g_qpcFrequency = 0;

		constexpr size_t kRecent = 96;
		Recent g_recent[kRecent];
		size_t g_recentNext = 0, g_recentCount = 0;

		// The watched thread only (it is the one that reads them back).
		void Note(char how, const char* path)
		{
			if (!path)
				return;
			Recent& r = g_recent[g_recentNext];
			g_recentNext = (g_recentNext + 1) % kRecent;
			if (g_recentCount < kRecent)
				++g_recentCount;
			r.how = how;
			const size_t n = std::strlen(path);
			const char* from = n >= sizeof(r.path) ? path + (n - (sizeof(r.path) - 1)) : path;
			size_t k = 0;
			for (; from[k] && k + 1 < sizeof(r.path); ++k)
				r.path[k] = from[k];
			r.path[k] = '\0';
		}

		long long Qpc()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return t.QuadPart;
		}

		double Since(long long began)
		{
			return g_qpcFrequency > 0 && began ? static_cast<double>(Qpc() - began) * 1000.0 / static_cast<double>(g_qpcFrequency) : 0;
		}

		bool Watched()
		{
			return g_watch.load(std::memory_order_relaxed) && GetCurrentThreadId() == g_watchThread.load(std::memory_order_relaxed);
		}

		// --- A join's file work (JoinBegin): the joining thread only ---------------
		struct JoinSide
		{
			uint64_t opens = 0, missed = 0, answered = 0, reads = 0, readBytes = 0, smallReads = 0;
			// Reads with an OVERLAPPED (their offset given), and reads that began
			// where the last read of the same file ended (no seek in between).
			uint64_t overlapped = 0, followOn = 0;
			double openMs = 0, readMs = 0;
		};
		struct JoinBucket
		{
			std::string label;
			JoinSide fs, engine;
			std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> folders;   // key -> asked, not there
			std::unordered_map<std::string, std::pair<uint32_t, uint64_t>> files;     // short path -> reads, bytes
		};
		constexpr size_t kJoinKeys = 4000, kJoinHandles = 20000;
		constexpr DWORD kSmallRead = 4096;
		std::atomic<bool> g_join{ false };
		std::atomic<DWORD> g_joinThread{ 0 };
		std::vector<JoinBucket> g_joinBuckets;
		uint64_t g_joinRaServed = 0, g_joinRaFills = 0;   // the read-ahead's counts when the join began
		std::unordered_map<HANDLE, std::string> g_joinHandles;

		bool Joining()
		{
			return g_join.load(std::memory_order_relaxed) && GetCurrentThreadId() == g_joinThread.load(std::memory_order_relaxed);
		}

		// Nothing may leave a hook: a failed allocation just isn't counted.
		void JoinOpen(bool engine, const char* path, bool answered, bool notThere, double ms, HANDLE h)
		{
			if (g_joinBuckets.empty())
				return;
			try
			{
				JoinBucket& b = g_joinBuckets.back();
				JoinSide& side = engine ? b.engine : b.fs;
				++side.opens;
				if (notThere)
					++side.missed;
				if (answered)
					++side.answered;
				side.openMs += ms;
				if (!path)
					return;
				const std::string key = (engine ? "[engine] " : "") + detail::FolderKey(path);
				auto it = b.folders.find(key);
				if (it == b.folders.end() && b.folders.size() < kJoinKeys)
					it = b.folders.emplace(key, std::make_pair(0u, 0u)).first;
				if (it != b.folders.end())
				{
					++it->second.first;
					if (notThere)
						++it->second.second;
				}
				if (h != nullptr && h != INVALID_HANDLE_VALUE && (g_joinHandles.size() < kJoinHandles || g_joinHandles.count(h)))
					g_joinHandles[h] = detail::ShortPath(path);
			}
			catch (...)
			{
			}
		}

		// Per handle: where its last read ended (an overlapped read's offset plus
		// its length), or UINT64_MAX once something else moved its file pointer.
		std::unordered_map<HANDLE, uint64_t> g_joinReadEnd;
		constexpr uint64_t kUnknownEnd = ~0ull;

		void JoinSeeked(HANDLE h)
		{
			try
			{
				const auto it = g_joinReadEnd.find(h);
				if (it != g_joinReadEnd.end())
					it->second = kUnknownEnd;
			}
			catch (...)
			{
			}
		}

		void JoinRead(bool engine, HANDLE h, DWORD length, double ms, const OVERLAPPED* ov)
		{
			if (g_joinBuckets.empty())
				return;
			try
			{
				JoinBucket& b = g_joinBuckets.back();
				JoinSide& side = engine ? b.engine : b.fs;
				++side.reads;
				side.readBytes += length;
				if (length <= kSmallRead)
					++side.smallReads;
				side.readMs += ms;
				// Sequential? An overlapped read says where; a plain one follows on
				// unless the file pointer was moved since the last read.
				const uint64_t at = ov ? (static_cast<uint64_t>(ov->OffsetHigh) << 32 | ov->Offset) : kUnknownEnd;
				if (ov)
					++side.overlapped;
				const auto last = g_joinReadEnd.find(h);
				if (last != g_joinReadEnd.end() && last->second != kUnknownEnd && (ov ? at == last->second : true))
					++side.followOn;
				if (last != g_joinReadEnd.end() || g_joinReadEnd.size() < kJoinHandles)
					g_joinReadEnd[h] = ov ? at + length : 0;   // plain: "known", the pointer is where the read left it
				const auto known = g_joinHandles.find(h);
				const std::string key = (engine ? "[engine] " : "") + (known == g_joinHandles.end() ? std::string("(opened before the join)") : known->second);
				auto it = b.files.find(key);
				if (it == b.files.end() && b.files.size() < kJoinKeys)
					it = b.files.emplace(key, std::make_pair(0u, 0ull)).first;
				if (it != b.files.end())
				{
					++it->second.first;
					it->second.second += length;
				}
			}
			catch (...)
			{
			}
		}

		// Files a server never delivers (SetPresent): their download check says "there".
		std::atomic<bool> g_presentOn{ false };
		std::mutex g_presentLock;
		std::unordered_set<std::string> g_present;
		std::atomic<unsigned> g_presentAnswered{ 0 };

		// Diagnostic: which hooked call saw a path ending in one of them, and the last such path.
		std::atomic<unsigned> g_presentSeen[6] = {};
		char g_presentLastSeen[300] = {};
		void SeenPresent(int kind, const char* path)
		{
			if (!g_presentOn.load(std::memory_order_relaxed) || !path)
				return;
			try
			{
				std::string s(path);
				for (char& c : s)
				{
					if (c == '/')
						c = '\\';
					else if (c >= 'A' && c <= 'Z')
						c = static_cast<char>(c - 'A' + 'a');
				}
				std::lock_guard<std::mutex> lock(g_presentLock);
				for (const std::string& p : g_present)
				{
					if (s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0)
					{
						g_presentSeen[kind].fetch_add(1);
						strncpy_s(g_presentLastSeen, path, _TRUNCATE);
						return;
					}
				}
			}
			catch (...)
			{
			}
		}

		// A one-byte file of the pack's own (SetPresentStandIn): what an open of
		// one of them gets, read-only, so the engine's Size() of it isn't 0.
		std::wstring g_standIn;

		// Whether `path` (as the game asked) is one of them.
		bool MatchPresent(const char* path)
		{
			if (!g_presentOn.load(std::memory_order_relaxed) || !path)
				return false;
			try
			{
				std::string s(path);
				for (char& c : s)
				{
					if (c == '/')
						c = '\\';
					else if (c >= 'A' && c <= 'Z')
						c = static_cast<char>(c - 'A' + 'a');
				}
				static const std::string kDownload = "\\garrysmod\\download\\";
				const size_t at = s.find(kDownload);
				if (at == std::string::npos)
					return false;
				const std::string rel = s.substr(at + kDownload.size());
				std::lock_guard<std::mutex> lock(g_presentLock);
				return g_present.count(rel) != 0;
			}
			catch (...)
			{
				return false;
			}
		}

		// An open of one of them for reading: the stand-in's handle, or
		// INVALID_HANDLE_VALUE when it isn't one (or the open would write).
		HANDLE OpenPresent(const char* path, DWORD access, DWORD disposition, DWORD share)
		{
			if ((access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE)) || disposition != OPEN_EXISTING)
				return INVALID_HANDLE_VALUE;
			if (g_standIn.empty() || !MatchPresent(path))
				return INVALID_HANDLE_VALUE;
			const HANDLE h = ::CreateFileW(g_standIn.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			(void)share;
			if (h != INVALID_HANDLE_VALUE)
				g_presentAnswered.fetch_add(1, std::memory_order_relaxed);
			return h;
		}

		// Fills `out` as a one-byte file when `path` is one of them. Nothing may
		// leave a hook into the game's code.
		bool FakePresent(const char* path, GET_FILEEX_INFO_LEVELS level, LPVOID out)
		{
			if (!g_presentOn.load(std::memory_order_relaxed) || !path || level != GetFileExInfoStandard || !out)
				return false;
			try
			{
				if (!MatchPresent(path))
					return false;
				WIN32_FILE_ATTRIBUTE_DATA d = {};
				d.dwFileAttributes = FILE_ATTRIBUTE_ARCHIVE;
				d.nFileSizeLow = 1;
				FILETIME now;
				GetSystemTimeAsFileTime(&now);
				d.ftCreationTime = d.ftLastAccessTime = d.ftLastWriteTime = now;
				*static_cast<WIN32_FILE_ATTRIBUTE_DATA*>(out) = d;
				g_presentAnswered.fetch_add(1, std::memory_order_relaxed);
				return true;
			}
			catch (...)
			{
				return false;
			}
		}

		// Before Windows is asked: true when the listing says the name isn't
		// there. Nothing may leave a hook into the game's code.
		// *error: what Windows would have said (2 for a missing file, 3 for a missing folder).
		bool Skip(const char* path, DWORD access, DWORD disposition, bool* writes, DWORD* error)
		{
			*writes = false;
			*error = ERROR_FILE_NOT_FOUND;
			if (!g_answering.load(std::memory_order_relaxed) || !path)
				return false;
			try
			{
				bool noFolder = false;
				const bool absent = detail::AnswerAbsent(path, access, disposition, writes, &noFolder);
				if (absent && noFolder)
					*error = ERROR_PATH_NOT_FOUND;
				return absent;
			}
			catch (...)
			{
				return false;
			}
		}

		void After(const char* path, bool writes)
		{
			if (!writes || !path)
				return;
			try
			{
				fs_cache::detail::InvalidatePath(path);
			}
			catch (...)
			{
			}
		}

		void CountAnswered(bool watched)
		{
			g_allCalls.fetch_add(1, std::memory_order_relaxed);
			g_allAnswered.fetch_add(1, std::memory_order_relaxed);
			if (watched)
			{
				++g_totals.calls;
				++g_totals.answered;
			}
		}

		void CountAsked(bool watched, long long began, bool notFound)
		{
			g_allCalls.fetch_add(1, std::memory_order_relaxed);
			if (!watched)
				return;
			++g_totals.calls;
			if (notFound)
				++g_totals.missed;
			if (g_qpcFrequency > 0)
				g_totals.ms += static_cast<double>(Qpc() - began) * 1000.0 / static_cast<double>(g_qpcFrequency);
		}

		bool NotFound(DWORD error)
		{
			return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
		}

		HANDLE WINAPI HookCreateFileA(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE tmpl)
		{
			// The client state's first file once it's set up: its profiler and tuning (lua_profile.h).
			lua_profile::Poke();
			SeenPresent(0, path);
			{
				const HANDLE fake = OpenPresent(path, access, disposition, share);
				if (fake != INVALID_HANDLE_VALUE)
				{
					SetLastError(ERROR_SUCCESS);
					return fake;
				}
			}
			const bool watched = Watched();
			const bool joining = Joining();
			bool writes = false;
			DWORD says = ERROR_FILE_NOT_FOUND;
			if (Skip(path, access, disposition, &writes, &says))
			{
				CountAnswered(watched);
				if (watched)
					Note(says == ERROR_PATH_NOT_FOUND ? 'P' : 'A', path);
				if (joining)
					JoinOpen(false, path, true, true, 0, nullptr);
				SetLastError(says);
				return INVALID_HANDLE_VALUE;
			}
			const long long began = watched || joining ? Qpc() : 0;
			const HANDLE h = g_createA(path, access, share, sa, disposition, flags, tmpl);
			const DWORD error = GetLastError();
			if (watched)
				Note(h == INVALID_HANDLE_VALUE ? 'M' : 'O', path);
			if (joining)
				JoinOpen(false, path, false, h == INVALID_HANDLE_VALUE && NotFound(error), Since(began), h);
			After(path, writes);
			CountAsked(watched, began, h == INVALID_HANDLE_VALUE && NotFound(error));
			SetLastError(error);
			return h;
		}

		HANDLE WINAPI HookCreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE tmpl)
		{
			lua_profile::Poke();
			const bool watched = Watched();
			const bool joining = Joining();
			char narrow[600];
			const char* p = detail::Narrow(path, narrow, sizeof(narrow)) ? narrow : nullptr;
			SeenPresent(1, p);
			{
				const HANDLE fake = OpenPresent(p, access, disposition, share);
				if (fake != INVALID_HANDLE_VALUE)
				{
					SetLastError(ERROR_SUCCESS);
					return fake;
				}
			}
			bool writes = false;
			DWORD says = ERROR_FILE_NOT_FOUND;
			if (Skip(p, access, disposition, &writes, &says))
			{
				CountAnswered(watched);
				if (watched)
					Note(says == ERROR_PATH_NOT_FOUND ? 'P' : 'A', p);
				if (joining)
					JoinOpen(false, p, true, true, 0, nullptr);
				SetLastError(says);
				return INVALID_HANDLE_VALUE;
			}
			const long long began = watched || joining ? Qpc() : 0;
			const HANDLE h = g_createW(path, access, share, sa, disposition, flags, tmpl);
			const DWORD error = GetLastError();
			if (watched)
				Note(h == INVALID_HANDLE_VALUE ? 'M' : 'O', p);
			if (joining)
				JoinOpen(false, p, false, h == INVALID_HANDLE_VALUE && NotFound(error), Since(began), h);
			After(p, writes);
			CountAsked(watched, began, h == INVALID_HANDLE_VALUE && NotFound(error));
			SetLastError(error);
			return h;
		}

		BOOL WINAPI HookAttrA(LPCSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID out)
		{
			SeenPresent(2, path);
			if (FakePresent(path, level, out))
			{
				SetLastError(ERROR_SUCCESS);
				return TRUE;
			}
			const bool watched = Watched();
			const bool joining = Joining();
			bool writes = false;
			DWORD says = ERROR_FILE_NOT_FOUND;
			if (Skip(path, 0, OPEN_EXISTING, &writes, &says))
			{
				CountAnswered(watched);
				if (watched)
					Note(says == ERROR_PATH_NOT_FOUND ? 'P' : 'A', path);
				if (joining)
					JoinOpen(false, path, true, true, 0, nullptr);
				SetLastError(says);
				return FALSE;
			}
			const long long began = watched || joining ? Qpc() : 0;
			const BOOL ok = g_attrA(path, level, out);
			const DWORD error = GetLastError();
			if (watched)
				Note(ok ? 'O' : 'M', path);
			if (joining)
				JoinOpen(false, path, false, !ok && NotFound(error), Since(began), nullptr);
			CountAsked(watched, began, !ok && NotFound(error));
			SetLastError(error);
			return ok;
		}

		BOOL WINAPI HookAttrW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID out)
		{
			const bool watched = Watched();
			const bool joining = Joining();
			char narrow[600];
			const char* p = detail::Narrow(path, narrow, sizeof(narrow)) ? narrow : nullptr;
			SeenPresent(3, p);
			if (FakePresent(p, level, out))
			{
				SetLastError(ERROR_SUCCESS);
				return TRUE;
			}
			bool writes = false;
			DWORD says = ERROR_FILE_NOT_FOUND;
			if (Skip(p, 0, OPEN_EXISTING, &writes, &says))
			{
				CountAnswered(watched);
				if (watched)
					Note(says == ERROR_PATH_NOT_FOUND ? 'P' : 'A', p);
				if (joining)
					JoinOpen(false, p, true, true, 0, nullptr);
				SetLastError(says);
				return FALSE;
			}
			const long long began = watched || joining ? Qpc() : 0;
			const BOOL ok = g_attrW(path, level, out);
			const DWORD error = GetLastError();
			if (watched)
				Note(ok ? 'O' : 'M', p);
			if (joining)
				JoinOpen(false, p, false, !ok && NotFound(error), Since(began), nullptr);
			CountAsked(watched, began, !ok && NotFound(error));
			SetLastError(error);
			return ok;
		}

		// --- Read-ahead (SetReadAhead): small sequential overlapped reads ------------
		// Only the thread that turned it on (the game's main thread), only reads
		// with an OVERLAPPED (their offset given, no file pointer to keep right),
		// only while filesystem_stdio's CloseHandle is hooked too (a handle's
		// window is dropped when it closes, so a reused handle value can't be
		// answered from another file's bytes). At most kRaFiles windows.
		using CloseFn = BOOL(WINAPI*)(HANDLE);
		CloseFn g_close = nullptr;
		std::atomic<bool> g_raOn{ false };
		std::atomic<DWORD> g_raThread{ 0 };
		struct RaFile
		{
			HANDLE h = nullptr;
			uint64_t used = 0;
			read_ahead::Window w;
		};
		constexpr size_t kRaFiles = 4;
		RaFile g_ra[kRaFiles];
		uint64_t g_raTick = 0;
		std::atomic<uint64_t> g_raServed{ 0 }, g_raFills{ 0 };
		HANDLE g_raEvent = nullptr;
		// The windows are the main thread's, but a handle can be closed on any thread.
		std::mutex g_raLock;

		RaFile* RaFor(HANDLE h)
		{
			RaFile* oldest = &g_ra[0];
			for (RaFile& f : g_ra)
			{
				if (f.h == h)
				{
					f.used = ++g_raTick;
					return &f;
				}
				if (f.used < oldest->used)
					oldest = &f;
			}
			oldest->h = h;
			oldest->used = ++g_raTick;
			oldest->w = read_ahead::Window();
			return oldest;
		}

		// A read as Windows would have finished it at once: the OVERLAPPED says
		// done (GetOverlappedResult returns straight away with the count) and its
		// event is set, as for a read Windows completes from its cache.
		BOOL Completed(LPOVERLAPPED ov, LPDWORD read, DWORD n)
		{
			ov->Internal = 0;   // STATUS_SUCCESS
			ov->InternalHigh = n;
			if (ov->hEvent)
				SetEvent(reinterpret_cast<HANDLE>(reinterpret_cast<ULONG_PTR>(ov->hEvent) & ~static_cast<ULONG_PTR>(1)));
			if (read)
				*read = n;
			SetLastError(ERROR_SUCCESS);
			return TRUE;
		}

		// The window refilled from `offset` with one real read of the same handle.
		bool RaFill(HANDLE h, read_ahead::Window& w, uint64_t offset)
		{
			if (!g_raEvent)
				g_raEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			if (!g_raEvent)
				return false;
			OVERLAPPED mine = {};
			mine.Offset = static_cast<DWORD>(offset);
			mine.OffsetHigh = static_cast<DWORD>(offset >> 32);
			ResetEvent(g_raEvent);
			mine.hEvent = g_raEvent;
			DWORD got = 0;
			if (!g_read(h, w.Buffer(), read_ahead::kWindow, &got, &mine))
			{
				const DWORD e = GetLastError();
				if (e == ERROR_HANDLE_EOF)
					got = 0;
				else if (e != ERROR_IO_PENDING || !GetOverlappedResult(h, &mine, &got, TRUE))
				{
					if (GetLastError() != ERROR_HANDLE_EOF)
						return false;
					got = 0;
				}
			}
			else if (!GetOverlappedResult(h, &mine, &got, FALSE))
			{
				return false;
			}
			w.Filled(offset, got);
			g_raFills.fetch_add(1, std::memory_order_relaxed);
			return true;
		}

		// True when the read was answered (from the window); false to let Windows do it.
		bool RaServe(HANDLE h, LPVOID buffer, DWORD length, LPDWORD read, LPOVERLAPPED ov, BOOL* result)
		{
			if (!ov || !buffer || !g_raOn.load(std::memory_order_relaxed) || !g_close || length > read_ahead::kSmall
				|| GetCurrentThreadId() != g_raThread.load(std::memory_order_relaxed))
				return false;
			const uint64_t offset = static_cast<uint64_t>(ov->OffsetHigh) << 32 | ov->Offset;
			std::lock_guard<std::mutex> lock(g_raLock);
			RaFile* f = RaFor(h);
			const read_ahead::Window::Plan plan = f->w.Consider(offset, length);
			if (plan == read_ahead::Window::Plan::Pass)
				return false;
			if (plan == read_ahead::Window::Plan::Fill && !RaFill(h, f->w, offset))
			{
				f->w = read_ahead::Window();   // something went wrong: Windows answers, as before
				return false;
			}
			const uint32_t n = f->w.Copy(offset, length, static_cast<char*>(buffer));
			if (n == 0)
				return false;   // at the end of the file: Windows says so in its own words
			g_raServed.fetch_add(1, std::memory_order_relaxed);
			*result = Completed(ov, read, n);
			return true;
		}

		BOOL WINAPI HookClose(HANDLE h)
		{
			if (!g_raOn.load(std::memory_order_relaxed))   // off: no windows (SetReadAhead dropped them)
				return g_close(h);
			std::lock_guard<std::mutex> lock(g_raLock);
			for (RaFile& f : g_ra)
			{
				if (f.h == h && h)
				{
					f.h = nullptr;
					f.used = 0;
					f.w = read_ahead::Window();
				}
			}
			return g_close(h);
		}

		BOOL WINAPI HookRead(HANDLE h, LPVOID buffer, DWORD length, LPDWORD read, LPOVERLAPPED ov)
		{
			const bool watched = Watched(), joining = Joining();
			BOOL served = FALSE;
			if (!watched && !joining)
				return RaServe(h, buffer, length, read, ov, &served) ? served : g_read(h, buffer, length, read, ov);
			const long long began = Qpc();
			const BOOL ok = RaServe(h, buffer, length, read, ov, &served) ? served : g_read(h, buffer, length, read, ov);
			const DWORD error = GetLastError();
			const double ms = Since(began);
			if (watched)
			{
				++g_totals.reads;
				g_totals.readBytes += length;
				g_totals.readMs += ms;
			}
			if (joining)
				JoinRead(false, h, length, ms, ov);
			SetLastError(error);
			return ok;
		}

		// engine.dll's own file calls (JoinBegin): counted for the join, never answered.
		CreateWFn g_engCreateW = nullptr;
		CreateAFn g_engCreateA = nullptr;
		ReadFn g_engRead = nullptr;
		bool g_engineTried = false;

		HANDLE WINAPI EngineCreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE tmpl)
		{
			if (g_presentOn.load(std::memory_order_relaxed))
			{
				char n[600];
				SeenPresent(4, detail::Narrow(path, n, sizeof(n)) ? n : nullptr);
			}
			if (!Joining())
				return g_engCreateW(path, access, share, sa, disposition, flags, tmpl);
			const long long began = Qpc();
			const HANDLE h = g_engCreateW(path, access, share, sa, disposition, flags, tmpl);
			const DWORD error = GetLastError();
			char narrow[600];
			JoinOpen(true, detail::Narrow(path, narrow, sizeof(narrow)) ? narrow : nullptr, false, h == INVALID_HANDLE_VALUE && NotFound(error), Since(began), h);
			SetLastError(error);
			return h;
		}

		HANDLE WINAPI EngineCreateFileA(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE tmpl)
		{
			SeenPresent(5, path);
			if (!Joining())
				return g_engCreateA(path, access, share, sa, disposition, flags, tmpl);
			const long long began = Qpc();
			const HANDLE h = g_engCreateA(path, access, share, sa, disposition, flags, tmpl);
			const DWORD error = GetLastError();
			JoinOpen(true, path, false, h == INVALID_HANDLE_VALUE && NotFound(error), Since(began), h);
			SetLastError(error);
			return h;
		}

		BOOL WINAPI EngineRead(HANDLE h, LPVOID buffer, DWORD length, LPDWORD read, LPOVERLAPPED ov)
		{
			if (!Joining())
				return g_engRead(h, buffer, length, read, ov);
			const long long began = Qpc();
			const BOOL ok = g_engRead(h, buffer, length, read, ov);
			const DWORD error = GetLastError();
			JoinRead(true, h, length, Since(began), ov);
			SetLastError(error);
			return ok;
		}

		DWORD WINAPI HookSeek(HANDLE h, LONG distance, PLONG high, DWORD method)
		{
			if (Joining())
				JoinSeeked(h);
			if (!Watched())
				return g_seek(h, distance, high, method);
			const long long began = Qpc();
			const DWORD at = g_seek(h, distance, high, method);
			const DWORD error = GetLastError();
			++g_totals.seeks;
			g_totals.seekMs += Since(began);
			SetLastError(error);
			return at;
		}

		BOOL WINAPI HookSeekEx(HANDLE h, LARGE_INTEGER distance, PLARGE_INTEGER out, DWORD method)
		{
			if (Joining())
				JoinSeeked(h);
			if (!Watched())
				return g_seekEx(h, distance, out, method);
			const long long began = Qpc();
			const BOOL ok = g_seekEx(h, distance, out, method);
			const DWORD error = GetLastError();
			++g_totals.seeks;
			g_totals.seekMs += Since(began);
			SetLastError(error);
			return ok;
		}

		BOOL WINAPI HookDisk(LPCSTR root, LPDWORD a, LPDWORD b, LPDWORD c, LPDWORD d)
		{
			if (!Watched())
				return g_disk(root, a, b, c, d);
			const long long began = Qpc();
			const BOOL ok = g_disk(root, a, b, c, d);
			const DWORD error = GetLastError();
			++g_totals.sizeAsks;
			g_totals.sizeAskMs += Since(began);
			SetLastError(error);
			return ok;
		}

		// Counting hooks: each is put in on its own, and a slot that isn't there is skipped.
		Slot g_counted[] = {
			{ "ReadFile", reinterpret_cast<void*>(&HookRead) },
			{ "SetFilePointer", reinterpret_cast<void*>(&HookSeek) },
			{ "SetFilePointerEx", reinterpret_cast<void*>(&HookSeekEx) },
			{ "GetDiskFreeSpaceA", reinterpret_cast<void*>(&HookDisk) },
			{ "CloseHandle", reinterpret_cast<void*>(&HookClose) },
		};

		Slot g_slots[] = {
			{ "CreateFileW", reinterpret_cast<void*>(&HookCreateFileW) },
			{ "CreateFileA", reinterpret_cast<void*>(&HookCreateFileA) },
			{ "GetFileAttributesExW", reinterpret_cast<void*>(&HookAttrW) },
			{ "GetFileAttributesExA", reinterpret_cast<void*>(&HookAttrA) },
		};

		bool WriteSlot(void** at, void* value)
		{
			DWORD old;
			if (!VirtualProtect(at, sizeof(void*), PAGE_READWRITE, &old))
				return false;
			*at = value;
			DWORD unused;
			VirtualProtect(at, sizeof(void*), old, &unused);
			return true;
		}

		// A module's import table entry for `name`, imported by name from
		// kernel32 (or a core API set), or nullptr.
		void** ImportSlot(HMODULE module, const char* name)
		{
			const IMAGE_NT_HEADERS* nt = pe_image::Headers(module);
			if (!nt)
				return nullptr;
			auto* base = reinterpret_cast<uint8_t*>(module);
			const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
			if (!dir.VirtualAddress)
				return nullptr;
			for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d)
			{
				const char* dll = reinterpret_cast<const char*>(base + d->Name);
				if (_stricmp(dll, "kernel32.dll") != 0 && _strnicmp(dll, "api-ms-win-core-", 16) != 0)
					continue;
				if (!d->OriginalFirstThunk)
					continue;
				auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->OriginalFirstThunk);
				auto* iat = reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->FirstThunk);
				for (; names->u1.AddressOfData; ++names, ++iat)
				{
					if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
						continue;
					auto* byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
					if (std::strcmp(reinterpret_cast<const char*>(byName->Name), name) == 0)
						return reinterpret_cast<void**>(&iat->u1.Function);
				}
			}
			return nullptr;
		}
	}

	bool Install(std::string& why)
	{
		if (g_installed)
			return true;
		HMODULE fs = GetModuleHandleW(L"filesystem_stdio.dll");
		if (!fs)
		{
			why = "filesystem_stdio.dll isn't loaded";
			return false;
		}
		// All four or none. Whatever each slot holds now (Windows' own function,
		// or another tool's hook) is what ours calls on, and what goes back.
		for (Slot& s : g_slots)
		{
			s.at = ImportSlot(fs, s.name);
			if (!s.at || !*s.at)
			{
				why = std::string(s.name) + " isn't imported by name";
				return false;
			}
			s.original = *s.at;
		}
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		g_qpcFrequency = f.QuadPart;
		g_createW = reinterpret_cast<CreateWFn>(g_slots[0].original);
		g_createA = reinterpret_cast<CreateAFn>(g_slots[1].original);
		g_attrW = reinterpret_cast<AttrWFn>(g_slots[2].original);
		g_attrA = reinterpret_cast<AttrAFn>(g_slots[3].original);
		for (size_t i = 0; i < sizeof(g_slots) / sizeof(g_slots[0]); ++i)
		{
			if (!WriteSlot(g_slots[i].at, g_slots[i].hook))
			{
				for (size_t k = 0; k < i; ++k)
					WriteSlot(g_slots[k].at, g_slots[k].original);
				why = "the import table couldn't be written";
				return false;
			}
		}
		// The counting ones: best effort. The pointer each calls on is set before
		// the slot is written, so a call can never find it empty.
		for (Slot& s : g_counted)
		{
			s.at = ImportSlot(fs, s.name);
			if (!s.at || !*s.at)
			{
				s.at = nullptr;
				continue;
			}
			s.original = *s.at;
			if (std::strcmp(s.name, "ReadFile") == 0)
				g_read = reinterpret_cast<ReadFn>(s.original);
			else if (std::strcmp(s.name, "SetFilePointer") == 0)
				g_seek = reinterpret_cast<SeekFn>(s.original);
			else if (std::strcmp(s.name, "SetFilePointerEx") == 0)
				g_seekEx = reinterpret_cast<SeekExFn>(s.original);
			else if (std::strcmp(s.name, "CloseHandle") == 0)
				g_close = reinterpret_cast<CloseFn>(s.original);
			else
				g_disk = reinterpret_cast<DiskFn>(s.original);
			if (!WriteSlot(s.at, s.hook))
			{
				s.at = nullptr;
				if (std::strcmp(s.name, "CloseHandle") == 0)
					g_close = nullptr;   // no window without it
			}
		}
		g_installed = true;
		return true;
	}

	bool Uninstall()
	{
		if (!g_installed)
			return true;
		g_answering = false;
		g_raOn = false;   // read-ahead needs both hooks: off before either goes
		bool all = true;
		for (Slot& s : g_slots)
		{
			// Only if it's still ours: something that hooked after us keeps its own.
			if (*s.at == s.hook)
				all = WriteSlot(s.at, s.original) && all;
			else
				all = false;
		}
		for (Slot& s : g_counted)
		{
			if (!s.at)
				continue;
			if (*s.at == s.hook)
				all = WriteSlot(s.at, s.original) && all;
			else
				all = false;   // something hooked after us (join pre-warm's ReadFile): ours stays under it
		}
		// The originals stay set: a call already inside a hook finishes through them.
		g_installed = !all;
		return all;
	}

	bool Installed()
	{
		return g_installed;
	}

	void Watch(bool on)
	{
		if (on)
		{
			g_watchThread = GetCurrentThreadId();
			g_watch = true;
		}
		else
		{
			g_watch = false;
		}
	}

	Totals Read()
	{
		return g_totals;
	}

	size_t ReadRecent(Recent* out, size_t max)
	{
		const size_t n = g_recentCount < max ? g_recentCount : max;
		for (size_t i = 0; i < n; ++i)
			out[i] = g_recent[(g_recentNext + kRecent - n + i) % kRecent];
		return n;
	}

	void JoinBegin()
	{
		if (!g_qpcFrequency)
		{
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			g_qpcFrequency = f.QuadPart;
		}
		// engine.dll's three imports, once: the original each calls on is set
		// before its slot is written.
		if (!g_engineTried)
		{
			g_engineTried = true;
			if (HMODULE engine = GetModuleHandleW(L"engine.dll"))
			{
				struct { const char* name; void* hook; void** original; } slots[] = {
					{ "CreateFileW", reinterpret_cast<void*>(&EngineCreateFileW), reinterpret_cast<void**>(&g_engCreateW) },
					{ "CreateFileA", reinterpret_cast<void*>(&EngineCreateFileA), reinterpret_cast<void**>(&g_engCreateA) },
					{ "ReadFile", reinterpret_cast<void*>(&EngineRead), reinterpret_cast<void**>(&g_engRead) },
				};
				for (auto& s : slots)
				{
					void** at = ImportSlot(engine, s.name);
					if (!at || !*at)
						continue;
					*s.original = *at;
					WriteSlot(at, s.hook);
				}
			}
		}
		g_join = false;
		try
		{
			g_joinBuckets.clear();
			g_joinHandles.clear();
			g_joinReadEnd.clear();
			g_joinBuckets.emplace_back();
			g_joinBuckets.back().label = "Connecting";
		}
		catch (...)
		{
			return;
		}
		g_joinRaServed = g_raServed.load();
		g_joinRaFills = g_raFills.load();
		g_joinThread = GetCurrentThreadId();
		g_join = true;
	}

	void JoinPhase(const std::string& label)
	{
		if (!Joining() || g_joinBuckets.empty() || g_joinBuckets.back().label == label)
			return;
		try
		{
			g_joinBuckets.emplace_back();
			g_joinBuckets.back().label = label;
		}
		catch (...)
		{
		}
	}

	std::string JoinEnd()
	{
		if (!g_join.exchange(false))
			return std::string();
		std::string out;
		char line[600];
		std::snprintf(line, sizeof(line), "\nfile work by phase (the main thread's checks, opens and reads; filesystem: %s; engine.dll: %s)\n",
			g_installed ? "counted" : "not counted (its hooks aren't in place)", g_engRead || g_engCreateW || g_engCreateA ? "counted" : "not counted");
		out += line;
		if (g_raOn.load() || g_raServed.load() != g_joinRaServed)
		{
			std::snprintf(line, sizeof(line), "read-ahead: %llu small reads answered from %llu reads of 1 MB\n",
				static_cast<unsigned long long>(g_raServed.load() - g_joinRaServed), static_cast<unsigned long long>(g_raFills.load() - g_joinRaFills));
			out += line;
		}
		auto side = [&](const char* name, const JoinSide& s) {
			if (!s.opens && !s.reads)
				return;
			std::snprintf(line, sizeof(line), "           %s: %llu checks/opens (%llu not there, %llu answered from listings) %.0f ms; %llu reads (%llu of 4 KB or less, %llu overlapped, %llu right after the file's last) %.1f MB %.0f ms\n",
				name, static_cast<unsigned long long>(s.opens), static_cast<unsigned long long>(s.missed), static_cast<unsigned long long>(s.answered), s.openMs,
				static_cast<unsigned long long>(s.reads), static_cast<unsigned long long>(s.smallReads), static_cast<unsigned long long>(s.overlapped),
				static_cast<unsigned long long>(s.followOn), static_cast<double>(s.readBytes) / 1e6, s.readMs);
			out += line;
		};
		for (const JoinBucket& b : g_joinBuckets)
		{
			if (!b.fs.opens && !b.fs.reads && !b.engine.opens && !b.engine.reads)
				continue;
			out += "  " + b.label + "\n";
			side("filesystem", b.fs);
			side("engine.dll", b.engine);
			std::vector<std::pair<std::string, std::pair<uint32_t, uint32_t>>> folders(b.folders.begin(), b.folders.end());
			std::sort(folders.begin(), folders.end(), [](const auto& a, const auto& c) { return a.second.first != c.second.first ? a.second.first > c.second.first : a.first < c.first; });
			std::string text;
			for (size_t i = 0; i < folders.size() && i < 6; ++i)
			{
				std::snprintf(line, sizeof(line), "%s%s %u (%u not there)", i ? ", " : "", folders[i].first.c_str(), folders[i].second.first, folders[i].second.second);
				text += line;
			}
			if (!text.empty())
				out += "           asked most: " + text + "\n";
			std::vector<std::pair<std::string, std::pair<uint32_t, uint64_t>>> files(b.files.begin(), b.files.end());
			std::sort(files.begin(), files.end(), [](const auto& a, const auto& c) { return a.second.first != c.second.first ? a.second.first > c.second.first : a.first < c.first; });
			text.clear();
			for (size_t i = 0; i < files.size() && i < 4; ++i)
			{
				std::snprintf(line, sizeof(line), "%s%s %u reads %.1f MB", i ? ", " : "", files[i].first.c_str(), files[i].second.first,
					static_cast<double>(files[i].second.second) / 1e6);
				text += line;
			}
			if (!text.empty())
				out += "           read most: " + text + "\n";
		}
		g_joinBuckets.clear();
		g_joinBuckets.shrink_to_fit();
		g_joinHandles.clear();
		g_joinReadEnd.clear();
		return out;
	}

	bool SetReadAhead(bool on)
	{
		std::lock_guard<std::mutex> lock(g_raLock);
		if (!on || !g_installed || !g_close || !g_read)
		{
			g_raOn = false;
			for (RaFile& f : g_ra)
				f = RaFile();
			return !on;
		}
		g_raThread = GetCurrentThreadId();
		g_raOn = true;
		return true;
	}

	void ReadAheadCounts(uint64_t& served, uint64_t& fills)
	{
		served = g_raServed.load();
		fills = g_raFills.load();
	}

	std::string Describe()
	{
		if (!g_installed)
			return "not in place";
		const unsigned long long calls = g_allCalls.load(), answered = g_allAnswered.load();
		std::string text = g_answering.load() ? "answering" : "counting only";
		text += ": " + std::to_string(calls) + " file checks and opens seen, " + std::to_string(answered) + " answered \"not there\" from folder listings";
		return text;
	}

	void SetPresent(const std::vector<std::string>& relPaths)
	{
		{
			std::lock_guard<std::mutex> lock(g_presentLock);
			g_present.clear();
			for (const std::string& p : relPaths)
				g_present.insert(p);
		}
		if (!relPaths.empty())
		{
			g_presentAnswered = 0;
			for (auto& n : g_presentSeen)
				n = 0;
		}
		g_presentOn = !relPaths.empty();
	}

	unsigned PresentAnswered()
	{
		return g_presentAnswered.load();
	}

	void SetPresentStandIn(const std::wstring& path)
	{
		g_standIn = path;   // set once at start-up, before any SetPresent
	}

	std::string PresentSeen()
	{
		static const char* kinds[] = { "CreateFileA", "CreateFileW", "AttrA", "AttrW", "engine CreateFileW", "engine CreateFileA" };
		std::string out;
		for (int i = 0; i < 6; ++i)
			out += std::string(i ? ", " : "") + kinds[i] + " " + std::to_string(g_presentSeen[i].load());
		std::lock_guard<std::mutex> lock(g_presentLock);
		return out + "; last: " + g_presentLastSeen;
	}
#else
	void SetPresent(const std::vector<std::string>&) {}
	unsigned PresentAnswered() { return 0; }
	void SetPresentStandIn(const std::wstring&) {}
	std::string PresentSeen() { return std::string(); }
	bool Install(std::string& why) { why = "Windows only"; return false; }
	bool Uninstall() { return true; }
	bool Installed() { return false; }
	void Watch(bool) {}
	bool SetReadAhead(bool on) { return !on; }
	void ReadAheadCounts(uint64_t& served, uint64_t& fills) { served = fills = 0; }
	void JoinBegin() {}
	void JoinPhase(const std::string&) {}
	std::string JoinEnd() { return std::string(); }
	Totals Read() { return Totals(); }
	size_t ReadRecent(Recent*, size_t) { return 0; }
	std::string Describe() { return "unsupported"; }
#endif

	void SetAnswering(bool on)
	{
		g_answering = on;
	}

	uint64_t AllCalls()
	{
		return g_allCalls.load();
	}
}
