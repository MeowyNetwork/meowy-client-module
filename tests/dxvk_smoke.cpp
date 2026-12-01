// dxvk_smoke: the Vulkan renderer switch (src/dxvk.h) in a throwaway game folder:
//   dxvk_smoke <scratch folder>
// The crash guard's rules (after the menu, and the start-up count's), the packed
// DLL unpacking to the pinned file and the shim (64-bit builds, which carry
// them), the files: put in, left alone when they aren't ours, taken out, set
// aside while loaded; and the shim itself choosing DXVK or Windows' d3d9.dll.
#include "../src/dxvk.h"
#include "../src/dxvk_boot.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

using namespace dxvk;

static int g_failed = 0;
static void Check(bool ok, const char* what)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		++g_failed;
}

static bool Exists(const std::wstring& p)
{
	return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static void Put(const std::wstring& p, const std::string& text)
{
	std::ofstream f(p, std::ios::binary | std::ios::trunc);
	f << text;
}

static std::string Get(const std::wstring& p)
{
	std::ifstream f(p, std::ios::binary);
	return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static void Guards()
{
	const std::string bytes = std::string("....DXVK_CONFIG_FILE....") + '\0' + "dxvk.conf..";
	Check(LooksLikeDxvk(bytes.data(), bytes.size()), "DXVK's config names: DXVK");
	Check(!LooksLikeDxvk("Direct3DCreate9 d3d9.dll", 24), "Windows' names only: not DXVK");
	Check(!LooksLikeDxvk(nullptr, 0), "nothing: not DXVK");

	Guard g;
	g.started = 1700000000;
	g.active = true;
	g.crashes = 1;
	g.off = true;
	const Guard back = DecodeGuard(EncodeGuard(g));
	Check(back.started == g.started && back.active && back.crashes == 1 && back.off, "the guard's file reads back");
	const Guard junk = DecodeGuard("started=-5\r\nactive=yes\ncrashes=99999999\noff=1\r\nnoise");
	Check(junk.started == 0 && !junk.active && junk.crashes == 1000 && junk.off, "a damaged file reads as numbers it can trust");
	Check(EncodeGuard(DecodeGuard("")) == "started=0\nactive=0\ncrashes=0\noff=0\n", "an empty file is a fresh guard");

	bool tripped = true;
	Guard s;
	s = GuardStart(s, false, true, 10, &tripped);
	Check(!tripped && s.active && s.started == 10 && s.crashes == 0, "first start on DXVK: counted from here");
	s = GuardStart(s, true, true, 20, &tripped);
	Check(!tripped && s.crashes == 1, "one crash on DXVK: still on");
	s = GuardStart(s, true, true, 30, &tripped);
	Check(tripped && s.off && s.crashes == 0, "two in a row on DXVK: off");

	s = Guard();
	s = GuardStart(s, false, true, 10, &tripped);
	s = GuardStart(s, true, true, 20, &tripped);
	s = GuardStart(s, false, true, 30, &tripped);
	s = GuardStart(s, true, true, 40, &tripped);
	Check(!tripped && s.crashes == 1, "crash, clean, crash: not in a row");

	s = Guard();
	s = GuardStart(s, false, true, 10, &tripped);
	s = GuardStart(s, true, false, 20, &tripped);   // crashed on DXVK; this start without it
	Check(!tripped && s.crashes == 1 && !s.active, "a start without DXVK: no turning off");
	s = GuardStart(s, true, false, 30, &tripped);   // a crash without DXVK says nothing about it
	Check(!tripped && s.crashes == 1, "a crash without DXVK isn't counted");
	s = GuardStart(s, false, true, 40, &tripped);   // back on DXVK
	s = GuardStart(s, true, true, 50, &tripped);
	Check(tripped && s.off, "the count kept across starts without DXVK");

	const Guard chose = PlayerChose(s);
	Check(!chose.off && chose.crashes == 0 && chose.started == s.started, "the player's own switch starts the guard over");
}

static void PathsCheck()
{
	const Paths p = PathsFor(L"D:\\Steam\\steamapps\\common\\GarrysMod\\bin\\win64\\gmod.exe");
	const Paths none = PathsFor(L"D:\\Steam\\steamapps\\common\\GarrysMod\\gmod.exe");
#ifdef _WIN64
	Check(p.dll == L"D:\\Steam\\steamapps\\common\\GarrysMod\\bin\\win64\\d3d9.dll", "d3d9.dll beside 64-bit gmod.exe");
	Check(p.conf == L"D:\\Steam\\steamapps\\common\\GarrysMod\\dxvk.conf", "dxvk.conf in the game's folder (its working folder)");
	Check(p.aside == L"D:\\Steam\\steamapps\\common\\GarrysMod\\bin\\win64\\d3d9.meowy-off", "the set-aside name beside it");
	Check(p.dxvk == L"D:\\Steam\\steamapps\\common\\GarrysMod\\bin\\win64\\dxvk_d3d9.dll"
		&& p.dxvkAside == L"D:\\Steam\\steamapps\\common\\GarrysMod\\bin\\win64\\dxvk_d3d9.meowy-off", "DXVK beside it as dxvk_d3d9.dll");
	Check(PathsFor(L"d:\\x\\BIN\\WIN64\\GMOD.EXE").dll == L"d:\\x\\BIN\\WIN64\\d3d9.dll", "any case");
#else
	Check(p.dll.empty(), "32-bit: not offered");
#endif
	Check(none.dll.empty() && none.conf.empty(), "32-bit gmod.exe in the game's folder: not offered");
	Check(Install(none, "x", "y").find("64-bit") != std::string::npos, "Install without paths says why");
	Check(Remove(none) == "nothing", "Remove without paths: nothing");
}

// The installer removes the same files at uninstall (installer/Installer.cs,
// RemoveDxvk): its copy of the hash and of each line of the conf must match.
static void InstallerCopy()
{
#ifdef MEOWY_SOURCE_DIR
	const std::string cs = Get(L"" MEOWY_SOURCE_DIR L"/installer/Installer.cs");
	Check(!cs.empty(), "installer/Installer.cs read");
	Check(cs.find(std::string("DxvkDllSha256 = \"") + kDllSha256 + "\"") != std::string::npos, "the installer's DLL hash is dxvk.h's");
	Check(cs.find(std::string("DxvkShimMarker = \"") + kShimMarker + "\"") != std::string::npos, "the installer's shim mark is dxvk.h's");
	const std::string shimSrc = Get(L"" MEOWY_SOURCE_DIR L"/src/dxvk_shim/shim.cpp");
	Check(shimSrc.find(std::string("MeowyDxvkShimMarker[] = \"") + kShimMarker + "\"") != std::string::npos, "the shim's mark is dxvk.h's");
	std::string expected = "public const string DxvkConf =";
	const std::string& conf = ConfText();
	size_t at = 0;
	bool first = true;
	while (at < conf.size())
	{
		const size_t nl = conf.find('\n', at);
		expected += std::string(first ? "\r\n\t\t\t\"" : " +\r\n\t\t\t\"") + conf.substr(at, nl - at) + "\\n\"";
		first = false;
		at = nl + 1;
	}
	expected += ";";
	std::string flat = cs;   // a checkout with LF line ends reads the same
	if (flat.find("\r\n") == std::string::npos)
	{
		size_t p = 0;
		while ((p = expected.find("\r\n", p)) != std::string::npos)
			expected.replace(p, 2, "\n");
	}
	Check(flat.find(expected) != std::string::npos, "the installer's dxvk.conf is ConfText(), line for line");
#endif
}

static std::string PackedDll()
{
#ifdef MEOWY_DXVK_BLOB_PATH
	const std::string blob = Get(L"" MEOWY_DXVK_BLOB_PATH);
	Check(!blob.empty() && blob.size() < 4u * 1024 * 1024, "the packed DLL is there and under 4 MB");
	const std::string dll = Unpack(blob.data(), blob.size());
	Check(Sha256(dll.data(), dll.size()) == kDllSha256, "it unpacks to the pinned d3d9.dll");
	Check(LooksLikeDxvk(dll.data(), dll.size()), "and that is DXVK by its own names");
	return dll;
#else
	std::printf("skip the packed DLL (32-bit build: not carried)\n");
	return std::string();
#endif
}

// The pack's d3d9.dll shim as built (64-bit builds).
static std::string Shim()
{
#ifdef MEOWY_DXVK_SHIM_PATH
	return Get(L"" MEOWY_DXVK_SHIM_PATH);
#else
	return std::string();
#endif
}

static void Files(const std::wstring& scratch, const std::string& dll)
{
	Check(Unpack("not packed", 10).empty(), "bytes that aren't packed: nothing");
	const std::wstring root = scratch + L"\\GarrysMod";
	const std::wstring bin = root + L"\\bin\\win64";
	CreateDirectoryW(root.c_str(), nullptr);
	CreateDirectoryW((root + L"\\bin").c_str(), nullptr);
	CreateDirectoryW(bin.c_str(), nullptr);
	Paths p;
	p.dll = bin + L"\\d3d9.dll";
	p.dxvk = bin + L"\\dxvk_d3d9.dll";
	p.conf = root + L"\\dxvk.conf";
	p.aside = bin + L"\\d3d9.meowy-off";
	p.dxvkAside = bin + L"\\dxvk_d3d9.meowy-off";

	Check(Install(p, "MZ shim", "MZ not dxvk").find("checksum") != std::string::npos && !Exists(p.dll) && !Exists(p.dxvk) && !Exists(p.conf),
		"bytes that aren't the pinned DLL: nothing written");
	Check(Remove(p) == "nothing", "nothing there: nothing to remove");

	// Someone's own d3d9.dll and dxvk.conf are never touched.
	Put(p.dll, "someone's own wrapper");
	Put(p.conf, "dxvk.enableAsync = True\n");
	Check(DllOwner(p.dll) == Owner::Other && ConfOwner(p.conf) == Owner::Other, "their files are theirs");
	Check(Install(p, Shim(), dll).find("left alone") != std::string::npos && !Exists(p.dxvk), "Install with another d3d9.dll there: refused, nothing written");
	Check(Remove(p).find("left alone") != std::string::npos, "Remove leaves another d3d9.dll");
	Check(Get(p.dll) == "someone's own wrapper" && Get(p.conf) == "dxvk.enableAsync = True\n", "both untouched");
	DeleteFileW(p.dll.c_str());

	const std::string shim = Shim();
	if (dll.empty() || shim.empty())
	{
		DeleteFileW(p.conf.c_str());
		return;
	}
	Check(LooksLikeShim(shim.data(), shim.size()) && !LooksLikeShim(dll.data(), dll.size()), "the shim carries its mark; DXVK doesn't");

	Check(Install(p, shim, dll) == "installed" && DllOwner(p.dll) == Owner::Ours && DxvkOwner(p.dxvk) == Owner::Ours
		&& Get(p.dll) == shim && Installed(p), "the shim as d3d9.dll, DXVK as dxvk_d3d9.dll");
	Check(Get(p.conf) == "dxvk.enableAsync = True\n", "their own dxvk.conf kept");
	Check(Remove(p) == "removed" && !Exists(p.dll) && !Exists(p.dxvk) && Exists(p.conf) && !Installed(p), "off: our DLLs out, their conf stays");
	DeleteFileW(p.conf.c_str());

	Check(Install(p, shim, dll) == "installed" && ConfOwner(p.conf) == Owner::Ours, "with no conf of theirs, ours goes in");
	Check(Get(p.conf) == ConfText() && ConfText().find("d3d9.maxFrameLatency = 1") != std::string::npos
		&& ConfText().find("dxvk.hideIntegratedGraphics = True") != std::string::npos, "our conf's two lines");
	Check(Install(p, shim, "") == "already", "again: already (DXVK's bytes not even needed)");

	// An older pack's shim (the same mark, other bytes) is replaced; DXVK as
	// d3d9.dll (a build before the shim) too.
	Put(p.dll, std::string("MZ old ") + kShimMarker);
	Check(DllOwner(p.dll) == Owner::Ours && Install(p, shim, "") == "installed" && Get(p.dll) == shim, "an older shim: replaced");
	Put(p.dll, dll);
	Check(DllOwner(p.dll) == Owner::Ours && Install(p, shim, "") == "installed" && Get(p.dll) == shim, "DXVK as d3d9.dll: replaced by the shim");
	Put(p.dxvk, "not dxvk");
	Check(Install(p, shim, dll).find("left alone") != std::string::npos && Get(p.dxvk) == "not dxvk", "a dxvk_d3d9.dll that isn't ours: refused");
	Check(Remove(p) == "removed" && Get(p.dxvk) == "not dxvk", "and Remove leaves it");
	DeleteFileW(p.dxvk.c_str());
	Check(Install(p, shim, dll) == "installed", "in again");

	// The running game's DLLs: loaded, so they can't be deleted; set aside instead.
	HMODULE loadedShim = LoadLibraryExW(p.dll.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
	HMODULE loadedDxvk = LoadLibraryExW(p.dxvk.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
	Check(loadedShim && loadedDxvk, "both load as images");
	Check(Remove(p) == "set aside" && !Exists(p.dll) && !Exists(p.dxvk) && DllOwner(p.aside) == Owner::Ours
		&& DxvkOwner(p.dxvkAside) == Owner::Ours && !Exists(p.conf), "loaded: both renamed aside, the conf removed");
	Check(Install(p, shim, dll) == "installed" && Installed(p), "on again in the same session: fresh copies");
	Check(Remove(p) == "removed", "and off again: those copies weren't loaded");
	Check(!Sweep(p) && Exists(p.aside) && Exists(p.dxvkAside), "the set-aside copies stay while they're loaded");
	if (loadedShim)
		FreeLibrary(loadedShim);
	if (loadedDxvk)
		FreeLibrary(loadedDxvk);
	Check(Sweep(p) && !Exists(p.aside) && !Exists(p.dxvkAside), "the next start's sweep deletes them");

	// A set-aside name that isn't ours is never replaced.
	Check(Install(p, shim, dll) == "installed", "in again");
	loadedShim = LoadLibraryExW(p.dll.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
	Put(p.aside, "not ours");
	Check(Remove(p).find("isn't free") != std::string::npos && DllOwner(p.dll) == Owner::Ours && Get(p.aside) == "not ours",
		"a d3d9.meowy-off of someone else's: ours stays in place, theirs untouched");
	Check(!Sweep(p) && Get(p.aside) == "not ours", "and the sweep leaves it");
	if (loadedShim)
		FreeLibrary(loadedShim);
	DeleteFileW(p.aside.c_str());
	Check(Install(p, shim, dll) == "installed" && Remove(p) == "removed" && !Exists(p.dll) && !Exists(p.dxvk) && !Exists(p.conf), "all out");
}

// The start-up count's rules (dxvk_boot.h), as the shim and the pack use them.
static void Boot()
{
	using namespace dxvk_boot;
	State s = Decode("");
	Check(s.pending == 0 && !s.fellBack, "boot: no file, nothing counted");
	Check(Choose(s) && s.pending == 1, "boot: first start on DXVK counted");
	Check(Choose(s) && s.pending == 2, "boot: a second without the menu between");
	Check(!Choose(s) && s.fellBack && s.pending == 2, "boot: the third start runs on Windows' d3d9.dll");
	const State back = Decode(Encode(s));
	Check(back.pending == 2 && back.fellBack, "boot: the file reads back");
	State m = back;
	Check(ReachedMenu(m) && m.pending == 0 && !m.fellBack, "boot: the menu after a fallback: off, and counted from zero");
	State ok = Decode("pending=1\r\nfellback=0\r\n");
	Check(!ReachedMenu(ok) && ok.pending == 0, "boot: the menu reached on DXVK: nothing to do, counted from zero");
	State again = ok;
	Check(Choose(again) && Choose(again) && again.pending == 2, "boot: a menu between starts resets the run");
	const State junk = Decode("pending=99999999\nfellback=yes\nnoise");
	Check(junk.pending == 0 && !junk.fellBack, "boot: numbers too long or not numbers are ignored");
	Check(Decode("pending=7\n").pending == 7 && Decode("pending=5000\n").pending == 1000, "boot: kept small");

	// Browser helpers (as this PC's game starts them) never count and use Windows' d3d9.dll.
	const wchar_t* helpers[] = {
		L"\"D:\\SteamLibrary\\steamapps\\common\\GarrysMod\\bin\\win64\\gmod.exe\" --type=renderer --autoplay-policy=no-user-gesture-required",
		L"\"D:\\Steam\\GarrysMod\\bin\\win64\\gmod.exe\" --type=utility --utility-sub-type=network.mojom.NetworkService",
		L"\"C:\\G\\bin\\win64\\gmod.exe\" --type=gpu-process --gpu-preferences=UAAAAAAAAADgAAAEAAAAAAAAAAAAAAAAAABgAAEAAAA",
		L"gmod.exe\t--type=crashpad-handler",
		L"--type=renderer",
	};
	bool allHelpers = true;
	for (const wchar_t* h : helpers)
		allHelpers = allHelpers && IsHelperProcess(h);
	Check(allHelpers, "boot: Chromium's helper processes are helpers");
	const wchar_t* games[] = {
		L"\"D:\\SteamLibrary\\steamapps\\common\\GarrysMod\\bin\\win64\\gmod.exe\" -steam -condebug +con_timestamp 1 -meowy_local -windowed -w 1600 -h 900",
		L"\"D:\\Steam\\GarrysMod\\bin\\win64\\gmod.exe\" -steam",
		L"\"C:\\games--type=x\\bin\\win64\\gmod.exe\" -steam +connect 1.2.3.4:27015",
		L"",
	};
	bool noGames = true;
	for (const wchar_t* g : games)
		noGames = noGames && !IsHelperProcess(g);
	Check(noGames, "boot: the game itself never is (a --type= inside a path isn't a switch)");
	State h = Decode("pending=1\nfellback=0\n");
	bool write = true;
	Check(ChooseFor(h, true, &write) == Load::Windows && !write && h.pending == 1 && !h.fellBack,
		"boot: a helper loads Windows' d3d9.dll and neither counts nor writes");
	State h2 = Decode("pending=1\nfellback=0\n");
	for (int i = 0; i < 5; ++i)
		ChooseFor(h2, true, &write);
	Check(h2.pending == 1, "boot: five helpers after the menu: still one start counted");
	State g = Decode("pending=1\nfellback=0\n");
	Check(ChooseFor(g, false, &write) == Load::Dxvk && write && g.pending == 2, "boot: the game itself counts and writes");
	Check(ChooseFor(g, false, &write) == Load::Windows && write && g.fellBack, "boot: and falls back after two");
}

// The shim itself, live: loaded from a throwaway gmod.exe folder with DXVK beside
// it, it counts the start and loads DXVK; a copy after two uncounted starts
// loads Windows' d3d9.dll and says so. DXVK only gets loaded (no device made).
static void ShimLive(const std::wstring& scratch, const std::string& dll)
{
	const std::string shim = Shim();
	if (dll.empty() || shim.empty())
		return;
	SetEnvironmentVariableW(L"DXVK_LOG_LEVEL", L"none");
	SetEnvironmentVariableW(L"DXVK_LOG_PATH", L"none");
	const std::wstring appdata = scratch + L"\\appdata";
	CreateDirectoryW(appdata.c_str(), nullptr);
	SetEnvironmentVariableW(L"LOCALAPPDATA", appdata.c_str());
	const std::wstring state = appdata + L"\\MeowyClientPack\\dxvk_boot.txt";
	using BackendFn = HMODULE(WINAPI*)();
	auto folderWith = [&](const wchar_t* name) {
		const std::wstring dir = scratch + L"\\" + name;
		CreateDirectoryW(dir.c_str(), nullptr);
		Put(dir + L"\\d3d9.dll", shim);
		Put(dir + L"\\dxvk_d3d9.dll", dll);
		return dir;
	};
	auto moduleDir = [](HMODULE m) {
		wchar_t buf[MAX_PATH * 2];
		const DWORD n = m ? GetModuleFileNameW(m, buf, MAX_PATH * 2) : 0;
		std::wstring s(buf, n);
		for (wchar_t& c : s)
			c = static_cast<wchar_t>(towlower(c));
		return s;
	};

	const std::wstring a = folderWith(L"shim_a");
	HMODULE m = LoadLibraryW((a + L"\\d3d9.dll").c_str());
	const auto backendA = m ? reinterpret_cast<BackendFn>(GetProcAddress(m, "MeowyDxvkBackend")) : nullptr;
	Check(backendA != nullptr && GetProcAddress(m, "Direct3DCreate9") && GetProcAddress(m, "Direct3DCreate9Ex")
		&& GetProcAddress(m, "D3DPERF_SetOptions"), "shim: loads, with the calls the game imports");
	const HMODULE chose = backendA ? backendA() : nullptr;
	Check(moduleDir(chose).find(L"shim_a\\dxvk_d3d9.dll") != std::wstring::npos, "shim: no count yet: DXVK beside it");
	Check(Get(state) == "pending=1\nfellback=0\n", "shim: this start counted (written before DXVK loads)");

	Put(state, "pending=2\nfellback=0\n");
	const std::wstring b = folderWith(L"shim_b");
	HMODULE mb = LoadLibraryW((b + L"\\d3d9.dll").c_str());
	const auto backendB = mb && mb != m ? reinterpret_cast<BackendFn>(GetProcAddress(mb, "MeowyDxvkBackend")) : nullptr;
	const HMODULE fell = backendB ? backendB() : nullptr;
	wchar_t sys[MAX_PATH];
	const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
	std::wstring want(sys, n);
	for (wchar_t& c : want)
		c = static_cast<wchar_t>(towlower(c));
	Check(fell != nullptr && moduleDir(fell) == want + L"\\d3d9.dll", "shim: two starts that never reached the menu: Windows' d3d9.dll");
	Check(Get(state) == "pending=2\nfellback=1\n", "shim: and it says so for the pack");
	Check(fell && reinterpret_cast<void*>(GetProcAddress(mb, "Direct3DCreate9")) != nullptr, "shim: its calls still there");
}

int wmain(int argc, wchar_t** argv)
{
	if (argc < 2)
	{
		std::printf("usage: dxvk_smoke <scratch folder>\n");
		return 2;
	}
	Guards();
	Boot();
	PathsCheck();
	InstallerCopy();
	const std::string dll = PackedDll();
	Files(argv[1], dll);
	ShimLive(argv[1], dll);
	std::string what;
	const bool vk = VulkanReady(what);
	std::printf("info Vulkan 1.3 here: %s (%s)\n", vk ? "yes" : "no", what.c_str());
	std::printf("info this process's d3d9: %s\n", Describe(LoadedD3d9()));
	std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
	return g_failed ? 1 : 0;
}
