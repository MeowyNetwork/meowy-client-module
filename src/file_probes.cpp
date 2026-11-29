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

		bool AnswerAbsent(const char* path, unsigned long access, unsigned long disposition, bool* writes)
		{
			if (writes)
				*writes = false;
			if (!path)
				return false;
			if (!ReadsExisting(access, disposition))
			{
				fs_cache::detail::InvalidatePath(path);
				if (writes)
					*writes = true;
				return false;
			}
			return fs_cache::detail::LookupPath(path) == fs_cache::detail::Answer::Absent;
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
		bool g_installed = false;

		// The watch: one thread's, read from that thread.
		std::atomic<bool> g_watch{ false };
		std::atomic<DWORD> g_watchThread{ 0 };
		Totals g_totals;
		long long g_qpcFrequency = 0;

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
		bool Skip(const char* path, DWORD access, DWORD disposition, bool* writes)
		{
			*writes = false;
			if (!g_answering.load(std::memory_order_relaxed) || !path)
				return false;
			try
			{
				return detail::AnswerAbsent(path, access, disposition, writes);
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
			if (Skip(path, access, disposition, &writes))
			{
				CountAnswered(watched);
				SetLastError(ERROR_FILE_NOT_FOUND);
				return INVALID_HANDLE_VALUE;
			}
			const long long began = watched ? Qpc() : 0;
			const HANDLE h = g_createA(path, access, share, sa, disposition, flags, tmpl);
			const DWORD error = GetLastError();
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
			if (Skip(p, access, disposition, &writes))
			{
				CountAnswered(watched);
				SetLastError(ERROR_FILE_NOT_FOUND);
				return INVALID_HANDLE_VALUE;
			}
			const long long began = watched ? Qpc() : 0;
			const HANDLE h = g_createW(path, access, share, sa, disposition, flags, tmpl);
			const DWORD error = GetLastError();
			After(p, writes);
			CountAsked(watched, began, h == INVALID_HANDLE_VALUE && NotFound(error));
			SetLastError(error);
			return h;
		}

		BOOL WINAPI HookAttrA(LPCSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID out)
		{
			const bool watched = Watched();
			bool writes = false;
			if (Skip(path, 0, OPEN_EXISTING, &writes))
			{
				CountAnswered(watched);
				SetLastError(ERROR_FILE_NOT_FOUND);
				return FALSE;
			}
			const long long began = watched ? Qpc() : 0;
			const BOOL ok = g_attrA(path, level, out);
			const DWORD error = GetLastError();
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
			if (Skip(p, 0, OPEN_EXISTING, &writes))
			{
				CountAnswered(watched);
				SetLastError(ERROR_FILE_NOT_FOUND);
				return FALSE;
			}
			const long long began = watched ? Qpc() : 0;
			const BOOL ok = g_attrW(path, level, out);
			const DWORD error = GetLastError();
			CountAsked(watched, began, !ok && NotFound(error));
			SetLastError(error);
			return ok;
		}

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
	std::string Describe() { return "unsupported"; }
#endif

	void SetAnswering(bool on)
	{
		g_answering = on;
	}
}
