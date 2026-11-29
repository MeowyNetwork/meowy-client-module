#include "storage.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "thread_util.h"
#endif

#include <mutex>

namespace
{
	std::mutex g_mutex;
	storage::Result g_result;
	bool g_scanning = false;
	unsigned long long g_finishedTick = 0;   // GetTickCount64 of the last finished scan (0: none)
}

namespace storage
{
#ifdef _WIN32
	namespace detail
	{
		bool Measure(const std::wstring& dir, unsigned long long& bytes, unsigned long long& files, bool& capped,
			unsigned long long maxFiles)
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
						if (!dots && !(f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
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

		Result Scan(const std::wstring& gameDir, const std::wstring& packDir)
		{
			Result r;
			const ULONGLONG began = GetTickCount64();
			struct Folder { const char* id; std::vector<std::wstring> dirs; };
			const std::vector<Folder> folders = {
				{ "cache", { gameDir + L"\\cache" } },
				{ "downloads", { gameDir + L"\\download", gameDir + L"\\downloads" } },
				{ "workshop", { WorkshopDirOf(gameDir) } },
				{ "addons", { gameDir + L"\\addons" } },
				{ "data", { gameDir + L"\\data" } },
				{ "crashes", { gameDir + L"\\crashes" } },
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
					if (!Measure(dir, bytes, files, capped))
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

	bool Start(const std::wstring& gameDir, const std::wstring& packDir)
	{
		if (gameDir.empty())
			return false;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			if (g_scanning)
				return false;
			if (g_finishedTick != 0 && GetTickCount64() - g_finishedTick < static_cast<ULONGLONG>(kFreshSeconds) * 1000)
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
	}
	bool Start(const std::wstring&, const std::wstring&) { return false; }
#endif

	Result State()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		Result r = g_result;
		r.scanning = g_scanning;
		return r;
	}
}
