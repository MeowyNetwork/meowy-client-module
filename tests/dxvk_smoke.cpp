// dxvk_smoke: the Vulkan renderer switch (src/dxvk.h) in a throwaway game folder:
//   dxvk_smoke <scratch folder>
// The crash guard's rules, the packed DLL unpacking to the pinned file (64-bit
// builds, which carry it), and the files: put in, left alone when they aren't
// ours, taken out, and set aside while the DLL is loaded.
#include "../src/dxvk.h"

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
	Check(PathsFor(L"d:\\x\\BIN\\WIN64\\GMOD.EXE").dll == L"d:\\x\\BIN\\WIN64\\d3d9.dll", "any case");
#else
	Check(p.dll.empty(), "32-bit: not offered");
#endif
	Check(none.dll.empty() && none.conf.empty(), "32-bit gmod.exe in the game's folder: not offered");
	Check(Install(none, "x").find("64-bit") != std::string::npos, "Install without paths says why");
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
	p.conf = root + L"\\dxvk.conf";
	p.aside = bin + L"\\d3d9.meowy-off";

	Check(Install(p, "MZ not dxvk").find("checksum") != std::string::npos && !Exists(p.dll) && !Exists(p.conf),
		"bytes that aren't the pinned DLL: nothing written");
	Check(Remove(p) == "nothing", "nothing there: nothing to remove");

	// Someone's own d3d9.dll and dxvk.conf are never touched.
	Put(p.dll, "someone's own wrapper");
	Put(p.conf, "dxvk.enableAsync = True\n");
	Check(DllOwner(p.dll) == Owner::Other && ConfOwner(p.conf) == Owner::Other, "their files are theirs");
	Check(Install(p, dll).find("left alone") != std::string::npos, "Install with another d3d9.dll there: refused");
	Check(Remove(p).find("left alone") != std::string::npos, "Remove leaves another d3d9.dll");
	Check(Get(p.dll) == "someone's own wrapper" && Get(p.conf) == "dxvk.enableAsync = True\n", "both untouched");
	DeleteFileW(p.dll.c_str());

	if (dll.empty())
	{
		DeleteFileW(p.conf.c_str());
		return;
	}

	Check(Install(p, dll) == "installed" && DllOwner(p.dll) == Owner::Ours, "the pinned DLL put in");
	Check(Get(p.conf) == "dxvk.enableAsync = True\n", "their own dxvk.conf kept");
	Check(Remove(p) == "removed" && !Exists(p.dll) && Exists(p.conf), "off: our DLL out, their conf stays");
	DeleteFileW(p.conf.c_str());

	Check(Install(p, dll) == "installed" && ConfOwner(p.conf) == Owner::Ours, "with no conf of theirs, ours goes in");
	Check(Get(p.conf) == ConfText() && ConfText().find("d3d9.maxFrameLatency = 1") != std::string::npos
		&& ConfText().find("dxvk.hideIntegratedGraphics = True") != std::string::npos, "our conf's two lines");
	Check(Install(p, dll) == "already", "again: already");

	// The running game's renderer: loaded, so it can't be deleted; set aside instead.
	HMODULE loaded = LoadLibraryExW(p.dll.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
	Check(loaded != nullptr, "the DLL loads as an image");
	Check(Remove(p) == "set aside" && !Exists(p.dll) && DllOwner(p.aside) == Owner::Ours && !Exists(p.conf),
		"loaded: renamed aside, the conf removed");
	Check(Install(p, dll) == "installed" && DllOwner(p.dll) == Owner::Ours, "on again in the same session: a fresh copy");
	Check(Remove(p) == "removed", "and off again: that copy wasn't loaded");
	Check(!Sweep(p) && Exists(p.aside), "the set-aside copy stays while it's loaded");
	if (loaded)
		FreeLibrary(loaded);
	Check(Sweep(p) && !Exists(p.aside), "the next start's sweep deletes it");

	// A set-aside name that isn't ours is never replaced.
	Check(Install(p, dll) == "installed", "in again");
	loaded = LoadLibraryExW(p.dll.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
	Put(p.aside, "not ours");
	Check(Remove(p).find("isn't ours") != std::string::npos && DllOwner(p.dll) == Owner::Ours && Get(p.aside) == "not ours",
		"a d3d9.meowy-off of someone else's: ours stays in place, theirs untouched");
	Check(!Sweep(p) && Get(p.aside) == "not ours", "and the sweep leaves it");
	if (loaded)
		FreeLibrary(loaded);
	DeleteFileW(p.aside.c_str());
	Check(Remove(p) == "removed" && !Exists(p.dll) && !Exists(p.conf), "all out");
}

int wmain(int argc, wchar_t** argv)
{
	if (argc < 2)
	{
		std::printf("usage: dxvk_smoke <scratch folder>\n");
		return 2;
	}
	Guards();
	PathsCheck();
	InstallerCopy();
	Files(argv[1], PackedDll());
	std::string what;
	const bool vk = VulkanReady(what);
	std::printf("info Vulkan 1.3 here: %s (%s)\n", vk ? "yes" : "no", what.c_str());
	std::printf("info this process's d3d9: %s\n", Describe(LoadedD3d9()));
	std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
	return g_failed ? 1 : 0;
}
