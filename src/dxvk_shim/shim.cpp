// The pack's d3d9.dll (64-bit only): what the Vulkan renderer switch puts next
// to gmod.exe (src/dxvk.h). The game loads it as Direct3D 9, long before any
// of the pack. At the first call into it, once, it decides (dxvk_boot.h) whether
// this start runs on DXVK (dxvk_d3d9.dll beside it) or on Windows' own d3d9.dll,
// and from then on hands every call to that one. It never draws or changes
// anything itself: Direct3DCreate9 and the rest are the chosen DLL's own.
//
// The in-game browser's helper processes (gmod.exe --type=...) load it too:
// they never touch the count and always get Windows' d3d9.dll (dxvk_boot.h).
//
// The game imports Direct3DCreate9 and D3DPERF_SetOptions (shaderapidx9.dll)
// and Direct3DCreate9Ex (libcef.dll); the rest of d3d9.dll's public calls are
// here too, for anything that asks for them by name.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../dxvk_boot.h"

#include <string>

extern "C" __declspec(dllexport) const char MeowyDxvkShimMarker[] = "Meowy Client Pack DXVK shim 1";

namespace
{
	INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
	HMODULE g_backend = nullptr;

	std::wstring OwnFolder()
	{
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&OwnFolder), &self);
		wchar_t path[MAX_PATH * 2];
		const DWORD n = GetModuleFileNameW(self, path, MAX_PATH * 2);
		if (n == 0 || n >= MAX_PATH * 2)
			return std::wstring();
		std::wstring s(path, n);
		const size_t slash = s.find_last_of(L"\\/");
		return slash == std::wstring::npos ? std::wstring() : s.substr(0, slash + 1);
	}

	std::wstring StatePath()
	{
		wchar_t base[MAX_PATH];
		const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
		if (n == 0 || n >= MAX_PATH)
			return std::wstring();
		const std::wstring dir = std::wstring(base, n) + L"\\MeowyClientPack";
		CreateDirectoryW(dir.c_str(), nullptr);
		return dir + L"\\dxvk_boot.txt";
	}

	std::string Read(const std::wstring& path)
	{
		HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
		if (h == INVALID_HANDLE_VALUE)
			return std::string();
		char buf[256];
		DWORD got = 0;
		const BOOL ok = ReadFile(h, buf, sizeof buf, &got, nullptr);
		CloseHandle(h);
		return ok ? std::string(buf, got) : std::string();
	}

	void Write(const std::wstring& path, const std::string& text)
	{
		const std::wstring temp = path + L".tmp";
		HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h == INVALID_HANDLE_VALUE)
			return;
		DWORD wrote = 0;
		const BOOL ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr);
		// Flushed: the start this is about may be one that crashes in the next second.
		FlushFileBuffers(h);
		CloseHandle(h);
		if (!ok || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
			DeleteFileW(temp.c_str());
	}

	HMODULE WindowsD3d9()
	{
		wchar_t sys[MAX_PATH];
		const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
		if (n == 0 || n >= MAX_PATH)
			return nullptr;
		return LoadLibraryW((std::wstring(sys, n) + L"\\d3d9.dll").c_str());
	}

	BOOL CALLBACK Choose(PINIT_ONCE, PVOID, PVOID*)
	{
		// A browser helper (gmod.exe --type=...) touches nothing and uses Windows' (dxvk_boot.h).
		const LPCWSTR cmd = GetCommandLineW();
		const bool helper = dxvk_boot::IsHelperProcess(cmd ? std::wstring(cmd) : std::wstring());
		const std::wstring state = helper ? std::wstring() : StatePath();
		dxvk_boot::State s = dxvk_boot::Decode(state.empty() ? std::string() : Read(state));
		bool write = false;
		const bool dxvk = dxvk_boot::ChooseFor(s, helper, &write) == dxvk_boot::Load::Dxvk;
		if (write && !state.empty())
			Write(state, dxvk_boot::Encode(s));
		if (dxvk)
			g_backend = LoadLibraryW((OwnFolder() + L"dxvk_d3d9.dll").c_str());
		if (!g_backend)
			g_backend = WindowsD3d9();
		return TRUE;
	}

	HMODULE Backend()
	{
		InitOnceExecuteOnce(&g_once, Choose, nullptr, nullptr);
		return g_backend;
	}

	template <typename Fn>
	Fn Get(const char* name)
	{
		const HMODULE m = Backend();
		return m ? reinterpret_cast<Fn>(GetProcAddress(m, name)) : nullptr;
	}
}

// The module the calls go to (choosing it first if no call has yet), for the pack (dxvk.h LoadedD3d9).
extern "C" __declspec(dllexport) HMODULE WINAPI MeowyDxvkBackend()
{
	return Backend();
}

extern "C" __declspec(dllexport) void* WINAPI Direct3DCreate9(UINT sdk)
{
	auto f = Get<void*(WINAPI*)(UINT)>("Direct3DCreate9");
	return f ? f(sdk) : nullptr;
}

extern "C" __declspec(dllexport) HRESULT WINAPI Direct3DCreate9Ex(UINT sdk, void** out)
{
	auto f = Get<HRESULT(WINAPI*)(UINT, void**)>("Direct3DCreate9Ex");
	if (f)
		return f(sdk, out);
	if (out)
		*out = nullptr;
	return E_NOTIMPL;
}

extern "C" __declspec(dllexport) int WINAPI D3DPERF_BeginEvent(DWORD color, LPCWSTR name)
{
	auto f = Get<int(WINAPI*)(DWORD, LPCWSTR)>("D3DPERF_BeginEvent");
	return f ? f(color, name) : 0;
}

extern "C" __declspec(dllexport) int WINAPI D3DPERF_EndEvent()
{
	auto f = Get<int(WINAPI*)()>("D3DPERF_EndEvent");
	return f ? f() : 0;
}

extern "C" __declspec(dllexport) void WINAPI D3DPERF_SetMarker(DWORD color, LPCWSTR name)
{
	if (auto f = Get<void(WINAPI*)(DWORD, LPCWSTR)>("D3DPERF_SetMarker"))
		f(color, name);
}

extern "C" __declspec(dllexport) void WINAPI D3DPERF_SetRegion(DWORD color, LPCWSTR name)
{
	if (auto f = Get<void(WINAPI*)(DWORD, LPCWSTR)>("D3DPERF_SetRegion"))
		f(color, name);
}

extern "C" __declspec(dllexport) BOOL WINAPI D3DPERF_QueryRepeatFrame()
{
	auto f = Get<BOOL(WINAPI*)()>("D3DPERF_QueryRepeatFrame");
	return f ? f() : FALSE;
}

extern "C" __declspec(dllexport) void WINAPI D3DPERF_SetOptions(DWORD options)
{
	if (auto f = Get<void(WINAPI*)(DWORD)>("D3DPERF_SetOptions"))
		f(options);
}

extern "C" __declspec(dllexport) DWORD WINAPI D3DPERF_GetStatus()
{
	auto f = Get<DWORD(WINAPI*)()>("D3DPERF_GetStatus");
	return f ? f() : 0;
}

extern "C" __declspec(dllexport) void* WINAPI Direct3DShaderValidatorCreate9()
{
	auto f = Get<void*(WINAPI*)()>("Direct3DShaderValidatorCreate9");
	return f ? f() : nullptr;
}

extern "C" __declspec(dllexport) int WINAPI Direct3D9EnableMaximizedWindowedModeShim(UINT value)
{
	auto f = Get<int(WINAPI*)(UINT)>("Direct3D9EnableMaximizedWindowedModeShim");
	return f ? f(value) : 0;
}

extern "C" __declspec(dllexport) void WINAPI DebugSetMute()
{
	if (auto f = Get<void(WINAPI*)()>("DebugSetMute"))
		f();
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(self);
	return TRUE;
}
