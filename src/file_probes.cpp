#include "file_probes.h"
#include "fs_cache.h"

#include <atomic>
#include <cstring>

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

		bool Watched()
		{
			return g_watch.load(std::memory_order_relaxed) && GetCurrentThreadId() == g_watchThread.load(std::memory_order_relaxed);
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
			const bool watched = Watched();
			bool writes = false;
			DWORD says = ERROR_FILE_NOT_FOUND;
			if (Skip(path, access, disposition, &writes, &says))
			{
				CountAnswered(watched);
				if (watched)
					Note(says == ERROR_PATH_NOT_FOUND ? 'P' : 'A', path);
				SetLastError(says);
				return INVALID_HANDLE_VALUE;
			}
			const long long began = watched ? Qpc() : 0;
			const HANDLE h = g_createA(path, access, share, sa, disposition, flags, tmpl);
			const DWORD error = GetLastError();
			if (watched)
				Note(h == INVALID_HANDLE_VALUE ? 'M' : 'O', path);
			After(path, writes);
			CountAsked(watched, began, h == INVALID_HANDLE_VALUE && NotFound(error));
			SetLastError(error);
			return h;
		}

		HANDLE WINAPI HookCreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE tmpl)
		{
			const bool watched = Watched();
			char narrow[600];
			const char* p = detail::Narrow(path, narrow, sizeof(narrow)) ? narrow : nullptr;
			bool writes = false;
			DWORD says = ERROR_FILE_NOT_FOUND;
			if (Skip(p, access, disposition, &writes, &says))
			{
				CountAnswered(watched);
				if (watched)
					Note(says == ERROR_PATH_NOT_FOUND ? 'P' : 'A', p);
				SetLastError(says);
				return INVALID_HANDLE_VALUE;
			}
			const long long began = watched ? Qpc() : 0;
			const HANDLE h = g_createW(path, access, share, sa, disposition, flags, tmpl);
			const DWORD error = GetLastError();
			if (watched)
				Note(h == INVALID_HANDLE_VALUE ? 'M' : 'O', p);
			After(p, writes);
			CountAsked(watched, began, h == INVALID_HANDLE_VALUE && NotFound(error));
			SetLastError(error);
			return h;
		}

		BOOL WINAPI HookAttrA(LPCSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID out)
		{
			const bool watched = Watched();
			bool writes = false;
			DWORD says = ERROR_FILE_NOT_FOUND;
			if (Skip(path, 0, OPEN_EXISTING, &writes, &says))
			{
				CountAnswered(watched);
				if (watched)
					Note(says == ERROR_PATH_NOT_FOUND ? 'P' : 'A', path);
				SetLastError(says);
				return FALSE;
			}
			const long long began = watched ? Qpc() : 0;
			const BOOL ok = g_attrA(path, level, out);
			const DWORD error = GetLastError();
			if (watched)
				Note(ok ? 'O' : 'M', path);
			CountAsked(watched, began, !ok && NotFound(error));
			SetLastError(error);
			return ok;
		}

		BOOL WINAPI HookAttrW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID out)
		{
			const bool watched = Watched();
			char narrow[600];
			const char* p = detail::Narrow(path, narrow, sizeof(narrow)) ? narrow : nullptr;
			bool writes = false;
			DWORD says = ERROR_FILE_NOT_FOUND;
			if (Skip(p, 0, OPEN_EXISTING, &writes, &says))
			{
				CountAnswered(watched);
				if (watched)
					Note(says == ERROR_PATH_NOT_FOUND ? 'P' : 'A', p);
				SetLastError(says);
				return FALSE;
			}
			const long long began = watched ? Qpc() : 0;
			const BOOL ok = g_attrW(path, level, out);
			const DWORD error = GetLastError();
			if (watched)
				Note(ok ? 'O' : 'M', p);
			CountAsked(watched, began, !ok && NotFound(error));
			SetLastError(error);
			return ok;
		}

		double Since(long long began)
		{
			return g_qpcFrequency > 0 ? static_cast<double>(Qpc() - began) * 1000.0 / static_cast<double>(g_qpcFrequency) : 0;
		}

		BOOL WINAPI HookRead(HANDLE h, LPVOID buffer, DWORD length, LPDWORD read, LPOVERLAPPED ov)
		{
			if (!Watched())
				return g_read(h, buffer, length, read, ov);
			const long long began = Qpc();
			const BOOL ok = g_read(h, buffer, length, read, ov);
			const DWORD error = GetLastError();
			++g_totals.reads;
			g_totals.readBytes += length;
			g_totals.readMs += Since(began);
			SetLastError(error);
			return ok;
		}

		DWORD WINAPI HookSeek(HANDLE h, LONG distance, PLONG high, DWORD method)
		{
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
			else
				g_disk = reinterpret_cast<DiskFn>(s.original);
			if (!WriteSlot(s.at, s.hook))
				s.at = nullptr;
		}
		g_installed = true;
		return true;
	}

	bool Uninstall()
	{
		if (!g_installed)
			return true;
		g_answering = false;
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

	std::string Describe()
	{
		if (!g_installed)
			return "not in place";
		const unsigned long long calls = g_allCalls.load(), answered = g_allAnswered.load();
		std::string text = g_answering.load() ? "answering" : "counting only";
		text += ": " + std::to_string(calls) + " file checks and opens seen, " + std::to_string(answered) + " answered \"not there\" from folder listings";
		return text;
	}
#else
	bool Install(std::string& why) { why = "Windows only"; return false; }
	bool Uninstall() { return true; }
	bool Installed() { return false; }
	void Watch(bool) {}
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
