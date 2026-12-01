#pragma once

// dxvk: the Vulkan renderer switch (opt-in: meowy_dxvk, off by default;
// 64-bit Garry's Mod only).
//
// Why: DXVK turns the game's Direct3D 9 calls into Vulkan. Measured on the dev
// server (rp_downtown_meowy, one PC: Ryzen 7 6800H, RTX 3070 Ti Laptop, 2026-12-01):
// at the spawn about +13% average fps and +10% 1% low; in a 10-minute camera
// flythrough 269 vs 214 fps average, 1% low 82 vs 73, 0.1% low 46 vs 35, and
// 0 frames over 50 ms against 5. A singleplayer bench on the same PC (2026-11-02)
// had it slower, so it stays a choice the player makes, not a default.
//
// How: the game loads d3d9.dll from gmod.exe's own folder before Windows' own,
// so the switch is files next to gmod.exe (GarrysMod\bin\win64): DXVK 3.1.1's
// x64 d3d9.dll (the pinned file of dxvk-3.1.1.tar.gz, SHA-256 kDllSha256),
// carried inside this DLL compressed (CMakeLists.txt checks it at build time;
// Install checks it again before writing), as dxvk_d3d9.dll; and as d3d9.dll
// the pack's own small shim (src/dxvk_shim), which loads DXVK or, after starts
// that never reached the menu, Windows' d3d9.dll (dxvk_boot.h). DXVK reads
// dxvk.conf from the game's working folder (GarrysMod\): the pack's has
// d3d9.maxFrameLatency = 1 and dxvk.hideIntegratedGraphics = True (a laptop
// with a graphics card and integrated graphics uses the card). Both take
// effect the next time the game starts: d3d9.dll is loaded long before the
// pack is.
//
// Only files that are byte for byte the pack's are ever removed or replaced:
// someone's own d3d9.dll (ReShade, a DXVK of their own) or dxvk.conf is left
// alone. While the game runs with DXVK, its d3d9.dll can't be deleted; turning
// it off renames it to d3d9.meowy-off, deleted at the next start (Sweep).
//
// The crash guard, two halves: Garry's Mod's crash handler writing a report
// during two starts in a row that ran on DXVK (after the menu), or two starts
// in a row on DXVK that never reached the menu (the shim's count, dxvk_boot.h:
// the third start runs on Windows' d3d9.dll), turns it off (the guard's own
// "off", not the player's setting), its files come out and the player is told;
// turning the switch on again starts it over. Turning it on also needs a
// Vulkan 1.3 device (DXVK 3's minimum).

#include <cstddef>
#include <string>

namespace dxvk
{
	constexpr const char* kVersion = "3.1.1";
	// SHA-256 of x64/d3d9.dll in dxvk-3.1.1.tar.gz (github.com/doitsujin/dxvk, release v3.1.1).
	constexpr const char* kDllSha256 = "c126316f7478eaff1ad8087702eda5930f2400187b9c8b3592219c34f6632780";
	constexpr int kCrashesBeforeOff = 2;

	// The pack's dxvk.conf, byte for byte.
	const std::string& ConfText();

	// Whether a d3d9.dll's bytes are DXVK's: it carries DXVK's own config file
	// names (no export of DXVK's tells it apart from Windows' d3d9.dll).
	bool LooksLikeDxvk(const void* bytes, size_t len);

	// SHA-256 of bytes, lowercase hex.
	std::string Sha256(const void* data, size_t len);

	// The Compression API (LZMS, buffer mode) the build packed the DLL with;
	// "" if it doesn't unpack.
	std::string Unpack(const void* data, size_t len);

	// The shim's own mark (src/dxvk_shim/shim.cpp): a file that carries it is the pack's shim, any version.
	constexpr const char* kShimMarker = "Meowy Client Pack DXVK shim 1";
	bool LooksLikeShim(const void* bytes, size_t len);

	struct Paths
	{
		std::wstring dll;          // <gmod.exe's folder>\d3d9.dll (the pack's shim)
		std::wstring dxvk;         // <gmod.exe's folder>\dxvk_d3d9.dll (DXVK)
		std::wstring conf;         // <the game's folder>\dxvk.conf
		std::wstring aside;        // <gmod.exe's folder>\d3d9.meowy-off (the shim, set aside while loaded)
		std::wstring dxvkAside;    // <gmod.exe's folder>\dxvk_d3d9.meowy-off (DXVK, the same)
	};

	enum class Owner
	{
		None,    // no file
		Ours,    // the pack's
		Other,   // someone else's
	};
	// d3d9.dll (or its set-aside name): the pack's shim, any version, or the
	// pinned DXVK itself (how a build before the shim put it there).
	Owner DllOwner(const std::wstring& path);
	// dxvk_d3d9.dll: the pinned DXVK, byte for byte.
	Owner DxvkOwner(const std::wstring& path);
	Owner ConfOwner(const std::wstring& path);

	// Puts the pack's files in place: `shim` as d3d9.dll (a shim of an older
	// pack is replaced, unless it's loaded), `dll` (DXVK's bytes, checked
	// against kDllSha256) as dxvk_d3d9.dll, and dxvk.conf. "installed",
	// "already" (all there), or why not (another d3d9.dll there, the bytes
	// don't match, a write failed).
	std::string Install(const Paths& p, const std::string& shim, const std::string& dll);
	// Takes the pack's files out: "removed", "set aside" (a DLL is the running
	// game's: renamed, deleted at the next start), "nothing", or why something
	// stayed. Never touches a file that isn't ours.
	std::string Remove(const Paths& p);
	// Whether all of the pack's files are in place (the switch is on on disk).
	bool Installed(const Paths& p);
	// At start: deletes set-aside copies of ours that are no longer loaded. True
	// if one went.
	bool Sweep(const Paths& p);

	// --- The crash guard (dxvk_guard.txt, "name=value" lines) ---------------
	struct Guard
	{
		long long started = 0;   // the last start (unix time)
		bool active = false;     // it ran on DXVK
		int crashes = 0;         // starts in a row on DXVK that crashed
		bool off = false;        // the guard turned it off
	};
	Guard DecodeGuard(const std::string& text);
	std::string EncodeGuard(const Guard& g);
	// At start. last: as read back. crashed: the game's crash handler wrote a
	// report after last.started and before this start. active: this start
	// runs on DXVK. Sets *tripped when this start turned it off.
	Guard GuardStart(const Guard& last, bool crashed, bool active, long long now, bool* tripped);
	// The player turned the switch on (or off) themselves: a fresh count, and
	// the guard's own "off" goes.
	Guard PlayerChose(const Guard& g);

	// --- This process --------------------------------------------------------
	enum class Loaded
	{
		NotYet,      // no d3d9.dll loaded
		Windows,     // Windows' own (System32 / SysWOW64)
		Ours,        // DXVK, the pack's file
		OtherDxvk,   // DXVK, someone else's copy
		Other,       // some other d3d9.dll (a wrapper such as ReShade)
	};
	// What the game's Direct3D 9 is: through the pack's shim, the DLL it chose.
	// Read once (the file, on the first call after it loaded).
	Loaded LoadedD3d9();
	// Whether the game's d3d9.dll is the pack's shim.
	bool ShimLoaded();
	inline bool Active(Loaded l) { return l == Loaded::Ours || l == Loaded::OtherDxvk; }
	const char* Describe(Loaded l);

	// Whether this PC has a Vulkan 1.3 device for DXVK to use: a Vulkan
	// instance made and destroyed again. `what`: the device it would use, or why not.
	bool VulkanReady(std::string& what);

	// Where the files go for gmod.exe at `exePath`: <...>\GarrysMod\bin\win64\gmod.exe
	// gives d3d9.dll beside it and dxvk.conf in GarrysMod\ (Steam starts the game
	// there). Empty paths for anything else (32-bit Garry's Mod: not offered).
	Paths PathsFor(const std::wstring& exePath);
}
