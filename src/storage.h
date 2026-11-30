#pragma once
// Storage: how much disk the game's rebuildable and downloaded content takes,
// for the settings window's PC doctor tab and meowy_storage (menu state only).
// Measuring is read-only (file sizes summed, nothing opened or changed), and
// nothing leaves the PC. Clearing (below) is the one thing here that deletes,
// only when the player asks, and only in three folders the game refills.
//
// Measured, each on its own line:
//   cache      garrysmod\cache      (Lua and other caches; rebuilt when needed), without
//              cache\workshop: the unpacked Workshop items are neither counted nor cleared
//              (kCacheKept), since unpacking them again takes 1.5-7 s on the next join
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
	// `force`: also when the last scan is fresh (after a clean-up).
	bool Start(const std::wstring& gameDir, const std::wstring& packDir, bool force = false);
	Result State();

	// Clearing, on the player's click only. Three folders, each refilled by the
	// game or its servers when needed:
	//   "cache"      every file under garrysmod\cache, except under cache\workshop
	//   "downloads"  every file under garrysmod\download and garrysmod\downloads
	//   "crashes"    the game's crash dumps (crashes\ next to garrysmod\), except the
	//                kCrashesKept newest crashes, each a .dmp with its .txt
	// Files are deleted one by one (not to the recycle bin); a file in use, or
	// one that can't be deleted, stays and is counted. Links and junctions are
	// never followed or removed. Emptied subfolders are removed; the three
	// folders themselves stay. Nothing outside them is touched: gameDir has to
	// be a "garrysmod" folder under "steamapps\common", or nothing happens.
	constexpr size_t kCrashesKept = 3;
	constexpr const wchar_t* kCacheKept = L"workshop";   // the subfolder of garrysmod\cache left alone
	struct CleanResult
	{
		bool running = false;
		bool done = false;       // a finished clean-up is held
		std::string id;
		unsigned long long bytes = 0, files = 0;   // deleted
		unsigned long long kept = 0;               // files that stayed (in use, refused, or kept on purpose)
	};
	// Starts clearing `id` on a worker thread. False for an unknown id, a folder
	// that isn't the game's, or while another clean-up runs.
	bool StartClean(const std::wstring& gameDir, const std::string& id);
	CleanResult CleanState();

	namespace detail
	{
		// The bytes and files under `dir` (links and junctions not followed).
		// False when `dir` isn't a folder. `capped` when kMaxFiles was reached.
		// `skip`: a subfolder of `dir` itself that isn't counted (nullptr: none).
		bool Measure(const std::wstring& dir, unsigned long long& bytes, unsigned long long& files, bool& capped,
			unsigned long long maxFiles = kMaxFiles, const wchar_t* skip = nullptr);
		// "D:\lib\steamapps\common\GarrysMod\garrysmod" -> "D:\lib\steamapps\workshop\content\4000", or "".
		std::wstring WorkshopDirOf(const std::wstring& gameDir);
		// The scan itself, on the calling thread (what the worker runs).
		Result Scan(const std::wstring& gameDir, const std::wstring& packDir);
		// Whether `gameDir` is a game's "garrysmod" folder: ...\steamapps\common\<game>\garrysmod.
		bool IsGameDir(const std::wstring& gameDir);
		// The clean-up itself, on the calling thread. An unknown id or a folder
		// that isn't the game's deletes nothing (done, zero counts).
		CleanResult Clean(const std::wstring& gameDir, const std::string& id);
	}
}
