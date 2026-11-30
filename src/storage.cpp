#include "storage.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "thread_util.h"
#endif

#include <algorithm>
#include <mutex>

namespace
{
	std::mutex g_mutex;
	storage::Result g_result;
	bool g_scanning = false;
	unsigned long long g_finishedTick = 0;   // GetTickCount64 of the last finished scan (0: none)
	storage::CleanResult g_clean;
	bool g_cleaning = false;
}

namespace storage
{
#ifdef _WIN32
	namespace detail
	{
		bool Measure(const std::wstring& dir, unsigned long long& bytes, unsigned long long& files, bool& capped,
			unsigned long long maxFiles, const wchar_t* skip)
		{
			bytes = 0;
			files = 0;
			capped = false;
			const DWORD attrs = GetFileAttributesW(dir.c_str());
			if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY))
				return false;
			std::vector<std::wstring> todo{ dir };
			while (!todo.empty())
			{
				const std::wstring at = std::move(todo.back());
				todo.pop_back();
				WIN32_FIND_DATAW f;
				HANDLE h = FindFirstFileExW((at + L"\\*").c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr,
					FIND_FIRST_EX_LARGE_FETCH);
				if (h == INVALID_HANDLE_VALUE)
					continue;   // unreadable: counted as nothing
				do
				{
					if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
					{
						const bool dots = f.cFileName[0] == L'.' && (f.cFileName[1] == 0 || (f.cFileName[1] == L'.' && f.cFileName[2] == 0));
						// A link or junction leads somewhere else: not this folder's bytes.
						const bool skipped = skip && at == dir && _wcsicmp(f.cFileName, skip) == 0;
						if (!dots && !skipped && !(f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
							todo.push_back(at + L"\\" + f.cFileName);
						continue;
					}
					bytes += (static_cast<unsigned long long>(f.nFileSizeHigh) << 32) | f.nFileSizeLow;
					if (++files >= maxFiles)
					{
						capped = true;
						FindClose(h);
						return true;
					}
				} while (FindNextFileW(h, &f));
				FindClose(h);
			}
			return true;
		}

		std::wstring WorkshopDirOf(const std::wstring& gameDir)
		{
			// ...\steamapps\common\<game>\garrysmod: three folders up is steamapps.
			std::wstring s = gameDir;
			while (!s.empty() && (s.back() == L'\\' || s.back() == L'/'))
				s.pop_back();
			for (int up = 0; up < 3; ++up)
			{
				const size_t slash = s.find_last_of(L"\\/");
				if (slash == std::wstring::npos)
					return L"";
				s.resize(slash);
			}
			if (s.empty())
				return L"";
			return s + L"\\workshop\\content\\4000";
		}

		// Where the game writes its crash dumps: "crashes" next to garrysmod\ (the
		// game's root folder), which is where they have always been; and inside
		// garrysmod\ too, in case a build puts them there.
		std::vector<std::wstring> CrashDirsOf(const std::wstring& gameDir)
		{
			std::wstring s = gameDir;
			while (!s.empty() && (s.back() == L'\\' || s.back() == L'/'))
				s.pop_back();
			std::vector<std::wstring> out;
			const size_t slash = s.find_last_of(L"\\/");
			if (slash != std::wstring::npos && slash > 0)
				out.push_back(s.substr(0, slash) + L"\\crashes");
			out.push_back(s + L"\\crashes");
			return out;
		}

		Result Scan(const std::wstring& gameDir, const std::wstring& packDir)
		{
			Result r;
			const ULONGLONG began = GetTickCount64();
			struct Folder { const char* id; std::vector<std::wstring> dirs; const wchar_t* skip = nullptr; };
			const std::vector<Folder> folders = {
				{ "cache", { gameDir + L"\\cache" }, kCacheKept },
				{ "downloads", { gameDir + L"\\download", gameDir + L"\\downloads" } },
				{ "workshop", { WorkshopDirOf(gameDir) } },
				{ "addons", { gameDir + L"\\addons" } },
				{ "data", { gameDir + L"\\data" } },
				{ "crashes", CrashDirsOf(gameDir) },
				{ "pack", { packDir } },
			};
			for (const Folder& f : folders)
			{
				Item item;
				item.id = f.id;
				for (const std::wstring& dir : f.dirs)
				{
					if (dir.empty())
						continue;
					unsigned long long bytes = 0, files = 0;
					bool capped = false;
					if (!Measure(dir, bytes, files, capped, kMaxFiles, f.skip))
						continue;
					item.present = true;
					item.bytes += bytes;
					item.files += files;
					item.capped = item.capped || capped;
				}
				r.items.push_back(std::move(item));
			}
			ULARGE_INTEGER freeToCaller{}, total{};
			if (GetDiskFreeSpaceExW(gameDir.c_str(), &freeToCaller, &total, nullptr))
			{
				r.freeBytes = freeToCaller.QuadPart;
				r.totalBytes = total.QuadPart;
			}
			r.seconds = static_cast<double>(GetTickCount64() - began) / 1000.0;
			r.done = true;
			return r;
		}
	}

	namespace
	{
		std::wstring Lower(std::wstring s)
		{
			for (wchar_t& c : s)
			{
				if (c >= L'A' && c <= L'Z')
					c = static_cast<wchar_t>(c - L'A' + L'a');
				else if (c == L'/')
					c = L'\\';
			}
			return s;
		}

		// Deletes the files under `dir` (not `dir` itself), emptied subfolders
		// after them. Links and junctions are left alone, whole, and so is the
		// subfolder of `dir` named `skip` (if any).
		void ClearTree(const std::wstring& dir, storage::CleanResult& r, const wchar_t* skip = nullptr)
		{
			const DWORD attrs = GetFileAttributesW(dir.c_str());
			if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
				return;
			std::vector<std::wstring> subdirs;
			WIN32_FIND_DATAW f;
			HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
			if (h == INVALID_HANDLE_VALUE)
				return;
			do
			{
				const std::wstring path = dir + L"\\" + f.cFileName;
				if (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
				{
					++r.kept;   // a link: neither followed nor removed
					continue;
				}
				if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				{
					const bool dots = f.cFileName[0] == L'.' && (f.cFileName[1] == 0 || (f.cFileName[1] == L'.' && f.cFileName[2] == 0));
					if (!dots && !(skip && _wcsicmp(f.cFileName, skip) == 0))
						subdirs.push_back(path);
					continue;
				}
				const unsigned long long size = (static_cast<unsigned long long>(f.nFileSizeHigh) << 32) | f.nFileSizeLow;
				if (f.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
					SetFileAttributesW(path.c_str(), f.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
				if (DeleteFileW(path.c_str()))
				{
					r.bytes += size;
					++r.files;
				}
				else
				{
					++r.kept;   // in use (a mounted addon, the game's own cache) or refused
				}
			} while (FindNextFileW(h, &f));
			FindClose(h);
			for (const std::wstring& sub : subdirs)
			{
				ClearTree(sub, r);
				RemoveDirectoryW(sub.c_str());   // only goes when it's empty
			}
		}

		// The files right in `dir`, all but the `keep` newest crashes. A crash is
		// its dump and its report (the same name, .dmp and .txt): they stay or go together.
		void ClearOldFiles(const std::wstring& dir, size_t keep, storage::CleanResult& r)
		{
			const DWORD attrs = GetFileAttributesW(dir.c_str());
			if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
				return;
			struct Entry { std::wstring path; unsigned long long time, size; };
			std::vector<Entry> files;
			WIN32_FIND_DATAW f;
			HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
			if (h == INVALID_HANDLE_VALUE)
				return;
			do
			{
				if (f.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
					continue;
				files.push_back({ dir + L"\\" + f.cFileName,
					(static_cast<unsigned long long>(f.ftLastWriteTime.dwHighDateTime) << 32) | f.ftLastWriteTime.dwLowDateTime,
					(static_cast<unsigned long long>(f.nFileSizeHigh) << 32) | f.nFileSizeLow });
			} while (FindNextFileW(h, &f));
			FindClose(h);
			std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) { return a.time != b.time ? a.time > b.time : a.path < b.path; });
			auto stem = [](const std::wstring& path) {
				const size_t slash = path.find_last_of(L"\\/");
				const size_t dot = path.find_last_of(L'.');
				return dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash) ? path.substr(0, dot) : path;
			};
			std::vector<std::wstring> kept;   // the newest `keep` names
			for (size_t i = 0; i < files.size(); ++i)
			{
				const std::wstring name = stem(files[i].path);
				const bool known = std::find(kept.begin(), kept.end(), name) != kept.end();
				if (!known && kept.size() < keep)
					kept.push_back(name);
				if (known || std::find(kept.begin(), kept.end(), name) != kept.end())
				{
					++r.kept;
					continue;
				}
				if (DeleteFileW(files[i].path.c_str()))
				{
					r.bytes += files[i].size;
					++r.files;
				}
				else
				{
					++r.kept;
				}
			}
		}
	}

	namespace detail
	{
		bool IsGameDir(const std::wstring& gameDir)
		{
			std::wstring s = Lower(gameDir);
			while (!s.empty() && s.back() == L'\\')
				s.pop_back();
			const std::wstring tail = L"\\garrysmod";
			if (s.size() <= tail.size() || s.compare(s.size() - tail.size(), tail.size(), tail) != 0)
				return false;
			s.resize(s.size() - tail.size());
			const size_t game = s.find_last_of(L'\\');
			if (game == std::wstring::npos || game + 1 >= s.size())
				return false;
			s.resize(game);
			const std::wstring common = L"\\steamapps\\common";
			return s.size() > common.size() && s.compare(s.size() - common.size(), common.size(), common) == 0;
		}

		CleanResult Clean(const std::wstring& gameDir, const std::string& id)
		{
			CleanResult r;
			r.id = id;
			r.done = true;
			if (!IsGameDir(gameDir))
				return r;
			std::wstring dir = gameDir;
			while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/'))
				dir.pop_back();
			if (id == "cache")
				ClearTree(dir + L"\\cache", r, kCacheKept);
			else if (id == "downloads")
			{
				ClearTree(dir + L"\\download", r);
				ClearTree(dir + L"\\downloads", r);
			}
			else if (id == "crashes")
			{
				for (const std::wstring& crashes : CrashDirsOf(dir))
					ClearOldFiles(crashes, kCrashesKept, r);
			}
			return r;
		}
	}

	bool StartClean(const std::wstring& gameDir, const std::string& id)
	{
		if (id != "cache" && id != "downloads" && id != "crashes")
			return false;
		if (!detail::IsGameDir(gameDir))
			return false;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			if (g_cleaning)
				return false;
			g_cleaning = true;
			g_clean = CleanResult();
			g_clean.id = id;
		}
		const bool started = thread_util::Spawn(L"Meowy storage clean-up", [gameDir, id] {
			thread_util::OnExit done([] {
				std::lock_guard<std::mutex> lock(g_mutex);
				g_cleaning = false;
			});
			CleanResult r = detail::Clean(gameDir, id);
			std::lock_guard<std::mutex> lock(g_mutex);
			g_clean = std::move(r);
		}, thread_util::Priority::BelowNormal);
		if (!started)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			g_cleaning = false;
		}
		return started;
	}

	bool Start(const std::wstring& gameDir, const std::wstring& packDir, bool force)
	{
		if (gameDir.empty())
			return false;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			if (g_scanning)
				return false;
			if (!force && g_finishedTick != 0 && GetTickCount64() - g_finishedTick < static_cast<ULONGLONG>(kFreshSeconds) * 1000)
				return false;
			g_scanning = true;
		}
		const bool started = thread_util::Spawn(L"Meowy storage", [gameDir, packDir] {
			// However the walk ends (an exception too), a scan is no longer running.
			thread_util::OnExit done([] {
				std::lock_guard<std::mutex> lock(g_mutex);
				g_scanning = false;
			});
			Result r = detail::Scan(gameDir, packDir);
			std::lock_guard<std::mutex> lock(g_mutex);
			g_result = std::move(r);
			g_finishedTick = GetTickCount64();
		}, thread_util::Priority::BelowNormal);
		if (!started)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			g_scanning = false;
		}
		return started;
	}
#else
	namespace detail
	{
		bool Measure(const std::wstring&, unsigned long long& bytes, unsigned long long& files, bool& capped, unsigned long long)
		{
			bytes = files = 0;
			capped = false;
			return false;
		}
		std::wstring WorkshopDirOf(const std::wstring&) { return L""; }
		Result Scan(const std::wstring&, const std::wstring&) { return Result(); }
		bool IsGameDir(const std::wstring&) { return false; }
		CleanResult Clean(const std::wstring&, const std::string& id) { CleanResult r; r.id = id; r.done = true; return r; }
	}
	bool Start(const std::wstring&, const std::wstring&, bool) { return false; }
	bool StartClean(const std::wstring&, const std::string&) { return false; }
#endif

	CleanResult CleanState()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		CleanResult r = g_clean;
		r.running = g_cleaning;
		return r;
	}

	Result State()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		Result r = g_result;
		r.scanning = g_scanning;
		return r;
	}
}
