#pragma once
// Storage: how much disk the game's rebuildable and downloaded content takes,
// for the settings window's PC doctor tab and meowy_storage (menu state only).
// Read-only: folders are measured (file sizes summed), nothing is opened,
// changed or deleted, and nothing leaves the PC.
//
// Measured, each on its own line:
//   cache      garrysmod\cache      (unpacked Workshop items, Lua and other caches; rebuilt when needed)
//   downloads  garrysmod\download and garrysmod\downloads (what servers sent: maps, models, sounds)
//   addons     garrysmod\addons     (addons put there by hand)
//   data       garrysmod\data       (addons' saved data: not rebuildable)
//   crashes    garrysmod\crashes    (crash dumps)
//   workshop   <library>\steamapps\workshop\content\4000 (Steam's Workshop items for the game)
//   pack       the pack's own folder (%LOCALAPPDATA%\MeowyClientPack)
// and the free and total space of the drive the game is on.
//
// The walk runs on one worker thread at below-normal priority (tens of
// thousands of files take seconds). Links and junctions are not followed.

#include <atomic>
#include <string>
#include <vector>

namespace storage
{
	struct Item
	{
		std::string id;
		unsigned long long bytes = 0, files = 0;
		bool present = false;    // the folder exists
		bool capped = false;     // the walk stopped at kMaxFiles: at least this much
	};
	struct Result
	{
		bool scanning = false;
		bool done = false;       // a finished scan is held (the last one while a new one runs)
		std::vector<Item> items;
		unsigned long long freeBytes = 0, totalBytes = 0;
		double seconds = 0;      // how long the last scan took
	};

	constexpr unsigned long long kMaxFiles = 2000000;   // per folder
	constexpr int kFreshSeconds = 60;                   // a scan this recent isn't repeated

	// Starts measuring. False when one is running, when the last one finished
	// less than kFreshSeconds ago, or when the worker can't start.
	// gameDir: ...\GarrysMod\garrysmod; packDir: the pack's own folder ("" for none).
	bool Start(const std::wstring& gameDir, const std::wstring& packDir);
	Result State();

	namespace detail
	{
		// The bytes and files under `dir` (links and junctions not followed).
		// False when `dir` isn't a folder. `capped` when kMaxFiles was reached.
		bool Measure(const std::wstring& dir, unsigned long long& bytes, unsigned long long& files, bool& capped,
			unsigned long long maxFiles = kMaxFiles);
		// "D:\lib\steamapps\common\GarrysMod\garrysmod" -> "D:\lib\steamapps\workshop\content\4000", or "".
		std::wstring WorkshopDirOf(const std::wstring& gameDir);
		// The scan itself, on the calling thread (what the worker runs).
		Result Scan(const std::wstring& gameDir, const std::wstring& packDir);
	}
}
