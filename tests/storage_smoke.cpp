// storage_smoke: folder sizes (src/storage.h) against real folders in a scratch folder.
//   storage_smoke <empty scratch folder>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "../src/storage.h"

static int g_count = 0, g_failures = 0;

static void Check(const char* name, bool ok)
{
	++g_count;
	if (!ok)
	{
		++g_failures;
		std::printf("FAIL %s\n", name);
	}
}

static std::wstring Widen(const char* s)
{
	const int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
	std::wstring w(n > 0 ? n - 1 : 0, L'\0');
	if (n > 1)
		MultiByteToWideChar(CP_ACP, 0, s, -1, &w[0], n);
	return w;
}

static void MakeDirs(const std::wstring& path)
{
	for (size_t i = 3; i <= path.size(); ++i)
		if (i == path.size() || path[i] == L'\\')
			CreateDirectoryW(path.substr(0, i).c_str(), nullptr);
}

static void WriteFileOf(const std::wstring& path, size_t bytes)
{
	HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE)
		return;
	const std::string data(bytes, 'x');
	DWORD written = 0;
	WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
	CloseHandle(h);
}

static const storage::Item* Find(const storage::Result& r, const char* id)
{
	for (const storage::Item& item : r.items)
		if (item.id == id)
			return &item;
	return nullptr;
}

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::printf("usage: storage_smoke <empty scratch folder>\n       storage_smoke --real <...\\GarrysMod\\garrysmod>\n");
		return 2;
	}
	// By hand: measure a real game folder (read-only) and print what the doctor tab would get.
	if (argc >= 3 && std::string(argv[1]) == "--real")
	{
		const storage::Result real = storage::detail::Scan(Widen(argv[2]), L"");
		for (const storage::Item& item : real.items)
			std::printf("%-10s %s %llu bytes, %llu files%s\n", item.id.c_str(), item.present ? "there," : "absent,", item.bytes, item.files,
				item.capped ? " (capped)" : "");
		std::printf("drive: %llu free of %llu bytes; %.1f s\n", real.freeBytes, real.totalBytes, real.seconds);
		return 0;
	}
	// A folder of its own per bitness and run: both runs can share one scratch folder.
	const std::wstring root = Widen(argv[1]) + (sizeof(void*) == 8 ? L"\\storage_smoke64_" : L"\\storage_smoke32_")
		+ std::to_wstring(GetTickCount64());
	const std::wstring game = root + L"\\lib\\steamapps\\common\\GarrysMod\\garrysmod";
	const std::wstring workshop = root + L"\\lib\\steamapps\\workshop\\content\\4000";
	const std::wstring pack = root + L"\\pack";
	for (const std::wstring& d : { game + L"\\cache\\workshop", game + L"\\cache\\lua", game + L"\\cache\\old", game + L"\\download\\maps", game + L"\\downloads\\server",
		game + L"\\addons", game + L"\\data\\some_addon", workshop + L"\\123", workshop + L"\\456", pack })
		MakeDirs(d);
	WriteFileOf(game + L"\\cache\\workshop\\1.gma", 1000);
	WriteFileOf(game + L"\\cache\\lua\\a.lua", 24);
	WriteFileOf(game + L"\\cache\\top.bin", 1);
	WriteFileOf(game + L"\\cache\\old\\x.bin", 4);
	WriteFileOf(game + L"\\download\\maps\\x.bsp", 500);
	WriteFileOf(game + L"\\downloads\\server\\y.dat", 70);
	WriteFileOf(game + L"\\data\\some_addon\\save.txt", 9);
	WriteFileOf(workshop + L"\\123\\a.gma", 3000);
	WriteFileOf(workshop + L"\\456\\b.gma", 4000);
	WriteFileOf(pack + L"\\settings.txt", 11);

	using namespace storage;
	unsigned long long bytes = 0, files = 0;
	bool capped = false;
	Check("measure: a folder's files, through its subfolders", detail::Measure(game + L"\\cache", bytes, files, capped)
		&& bytes == 1029 && files == 4 && !capped);
	Check("measure: a skipped subfolder isn't counted (any case)", detail::Measure(game + L"\\cache", bytes, files, capped, kMaxFiles, L"WorkShop")
		&& bytes == 29 && files == 3 && !capped);
	Check("measure: an empty folder", detail::Measure(game + L"\\addons", bytes, files, capped) && bytes == 0 && files == 0);
	Check("measure: not a folder", !detail::Measure(game + L"\\nothing_here", bytes, files, capped) && bytes == 0 && files == 0);
	Check("measure: a file isn't a folder", !detail::Measure(game + L"\\cache\\top.bin", bytes, files, capped));
	Check("measure: stops at the cap, and says so", detail::Measure(game + L"\\cache", bytes, files, capped, 2) && files == 2 && capped);

	Check("workshop folder: three up from the game folder", detail::WorkshopDirOf(game) == workshop);
	Check("workshop folder: a trailing slash", detail::WorkshopDirOf(game + L"\\") == workshop);
	Check("workshop folder: forward slashes", detail::WorkshopDirOf(L"D:/lib/steamapps/common/GarrysMod/garrysmod") == L"D:/lib/steamapps\\workshop\\content\\4000");
	Check("workshop folder: too short a path", detail::WorkshopDirOf(L"garrysmod").empty() && detail::WorkshopDirOf(L"").empty());

	const Result r = detail::Scan(game, pack);
	Check("scan: done, seven lines", r.done && r.items.size() == 7);
	const Item* cache = Find(r, "cache");
	const Item* downloads = Find(r, "downloads");
	const Item* ws = Find(r, "workshop");
	const Item* addons = Find(r, "addons");
	const Item* crashes = Find(r, "crashes");
	const Item* data = Find(r, "data");
	const Item* ours = Find(r, "pack");
	Check("scan: the cache, without its unpacked Workshop items", cache && cache->present && cache->bytes == 29 && cache->files == 3);
	Check("scan: download and downloads together", downloads && downloads->bytes == 570 && downloads->files == 2);
	Check("scan: Steam's Workshop folder", ws && ws->present && ws->bytes == 7000 && ws->files == 2);
	Check("scan: an empty folder is there, with nothing", addons && addons->present && addons->files == 0);
	Check("scan: a missing folder isn't there", crashes && !crashes->present && crashes->bytes == 0);
	Check("scan: addon data", data && data->bytes == 9 && data->files == 1);
	Check("scan: the pack's folder", ours && ours->present && ours->bytes == 11);
	Check("scan: the drive's space", r.totalBytes > 0 && r.freeBytes <= r.totalBytes);
	const Result none = detail::Scan(game, L"");
	const Item* noPack = Find(none, "pack");
	Check("scan: no pack folder given", noPack && !noPack->present);

	Check("state: nothing before a scan", !State().done && !State().scanning);
	Check("start: no game folder, no scan", !Start(L"", pack));
	Check("start: a scan starts", Start(game, pack));
	Check("start: not twice at once or right after", !Start(game, pack));
	Result got;
	for (int i = 0; i < 100; ++i)
	{
		got = State();
		if (got.done && !got.scanning)
			break;
		Sleep(50);
	}
	const Item* scanned = Find(got, "workshop");
	Check("start: the worker's result", got.done && !got.scanning && scanned && scanned->bytes == 7000);
	Check("start: a fresh scan isn't repeated", !Start(game, pack));

	// Clearing: only inside the three folders of a real game folder, never through a link.
	Check("game folder: the usual layout", detail::IsGameDir(game) && detail::IsGameDir(game + L"\\"));
	Check("game folder: any case, forward slashes", detail::IsGameDir(L"D:/Lib/SteamApps/Common/GarrysMod/GarrysMod"));
	Check("game folder: not a garrysmod folder", !detail::IsGameDir(root + L"\\lib\\steamapps\\common\\GarrysMod"));
	Check("game folder: not under steamapps\\common", !detail::IsGameDir(root + L"\\elsewhere\\garrysmod") && !detail::IsGameDir(L"garrysmod")
		&& !detail::IsGameDir(L"C:\\garrysmod") && !detail::IsGameDir(L""));

	// A folder outside the game with a file, and a junction to it from inside the cache.
	const std::wstring outside = root + L"\\outside";
	MakeDirs(outside);
	WriteFileOf(outside + L"\\precious.txt", 77);
	const std::wstring link = game + L"\\cache\\link_out";
	const std::wstring mk = L"cmd /c mklink /J \"" + link + L"\" \"" + outside + L"\" >nul 2>nul";
	_wsystem(mk.c_str());
	const bool linked = GetFileAttributesW(link.c_str()) != INVALID_FILE_ATTRIBUTES;
	// A file the "game" has open: it can't be deleted and has to be counted as kept.
	HANDLE held = CreateFileW((game + L"\\cache\\lua\\a.lua").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);

	MakeDirs(root + L"\\elsewhere\\garrysmod\\cache");
	WriteFileOf(root + L"\\elsewhere\\garrysmod\\cache\\keep.bin", 5);
	CleanResult wrong = detail::Clean(root + L"\\elsewhere\\garrysmod", "cache");
	Check("clean: a folder that isn't the game's is left alone", wrong.done && wrong.files == 0
		&& GetFileAttributesW((root + L"\\elsewhere\\garrysmod\\cache\\keep.bin").c_str()) != INVALID_FILE_ATTRIBUTES);
	CleanResult unknown = detail::Clean(game, "data");
	Check("clean: an id that isn't one of the three deletes nothing", unknown.done && unknown.files == 0
		&& GetFileAttributesW((game + L"\\data\\some_addon\\save.txt").c_str()) != INVALID_FILE_ATTRIBUTES);

	CleanResult cleared = detail::Clean(game, "cache");
	Check("clean: the cache's free files go, counted", cleared.done && cleared.id == "cache" && cleared.files == 2 && cleared.bytes == 5);
	Check("clean: the unpacked Workshop items stay", GetFileAttributesW((game + L"\\cache\\workshop\\1.gma").c_str()) != INVALID_FILE_ATTRIBUTES);
	Check("clean: a file in use stays, and is counted", held != INVALID_HANDLE_VALUE && cleared.kept >= 1
		&& GetFileAttributesW((game + L"\\cache\\lua\\a.lua").c_str()) != INVALID_FILE_ATTRIBUTES);
	Check("clean: an emptied subfolder goes, the cache folder stays", GetFileAttributesW((game + L"\\cache\\old").c_str()) == INVALID_FILE_ATTRIBUTES
		&& GetFileAttributesW((game + L"\\cache").c_str()) != INVALID_FILE_ATTRIBUTES);
	if (linked)
	{
		Check("clean: a junction is not followed (the file outside is still there)",
			GetFileAttributesW((outside + L"\\precious.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
		Check("clean: the junction itself stays", GetFileAttributesW(link.c_str()) != INVALID_FILE_ATTRIBUTES);
	}
	else
	{
		std::printf("note: no junction could be made here; the link checks were skipped\n");
	}
	if (held != INVALID_HANDLE_VALUE)
		CloseHandle(held);
	Check("clean: nothing else was touched", GetFileAttributesW((game + L"\\download\\maps\\x.bsp").c_str()) != INVALID_FILE_ATTRIBUTES
		&& GetFileAttributesW((game + L"\\data\\some_addon\\save.txt").c_str()) != INVALID_FILE_ATTRIBUTES
		&& GetFileAttributesW((workshop + L"\\123\\a.gma").c_str()) != INVALID_FILE_ATTRIBUTES
		&& GetFileAttributesW((pack + L"\\settings.txt").c_str()) != INVALID_FILE_ATTRIBUTES);

	CleanResult dl = detail::Clean(game, "downloads");
	Check("clean: both download folders", dl.files == 2 && dl.bytes == 570 && dl.kept == 0
		&& GetFileAttributesW((game + L"\\download").c_str()) != INVALID_FILE_ATTRIBUTES
		&& GetFileAttributesW((game + L"\\download\\maps").c_str()) == INVALID_FILE_ATTRIBUTES);

	// Crash dumps: the three newest stay.
	MakeDirs(game + L"\\crashes\\sub");
	WriteFileOf(game + L"\\crashes\\sub\\inner.mdmp", 3);
	for (int i = 1; i <= 5; ++i)
	{
		const std::wstring dump = game + L"\\crashes\\crash" + std::to_wstring(i) + L".mdmp";
		WriteFileOf(dump, 100 * i);
		HANDLE d = CreateFileW(dump.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		if (d != INVALID_HANDLE_VALUE)
		{
			// crash1 the oldest, crash5 the newest.
			ULARGE_INTEGER t;
			t.QuadPart = 132000000000000000ULL + static_cast<unsigned long long>(i) * 600000000ULL;
			FILETIME ft{ t.LowPart, t.HighPart };
			SetFileTime(d, nullptr, nullptr, &ft);
			CloseHandle(d);
		}
	}
	CleanResult dumps = detail::Clean(game, "crashes");
	Check("clean: the two oldest crash dumps go", dumps.files == 2 && dumps.bytes == 300 && dumps.kept == 3
		&& GetFileAttributesW((game + L"\\crashes\\crash1.mdmp").c_str()) == INVALID_FILE_ATTRIBUTES
		&& GetFileAttributesW((game + L"\\crashes\\crash2.mdmp").c_str()) == INVALID_FILE_ATTRIBUTES
		&& GetFileAttributesW((game + L"\\crashes\\crash3.mdmp").c_str()) != INVALID_FILE_ATTRIBUTES
		&& GetFileAttributesW((game + L"\\crashes\\crash5.mdmp").c_str()) != INVALID_FILE_ATTRIBUTES);
	Check("clean: a subfolder of crashes is left alone", GetFileAttributesW((game + L"\\crashes\\sub\\inner.mdmp").c_str()) != INVALID_FILE_ATTRIBUTES);

	// Where the game really writes them: crashes\ next to garrysmod\, a dump and a
	// report per crash. They're found there, and the three newest crashes stay whole.
	{
		const std::wstring top = game.substr(0, game.find_last_of(L'\\')) + L"\\crashes";
		MakeDirs(top);
		for (int i = 1; i <= 5; ++i)
		{
			for (const wchar_t* ext : { L".dmp", L".txt" })
			{
				const std::wstring file = top + L"\\gmod_" + std::to_wstring(i) + ext;
				WriteFileOf(file, 10 * i);
				HANDLE d = CreateFileW(file.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
				if (d != INVALID_HANDLE_VALUE)
				{
					// The report a moment after its dump; crash 1 the oldest.
					ULARGE_INTEGER t;
					t.QuadPart = 132000000000000000ULL + static_cast<unsigned long long>(i) * 600000000ULL + (ext[1] == L't' ? 10000000ULL : 0ULL);
					FILETIME ft{ t.LowPart, t.HighPart };
					SetFileTime(d, nullptr, nullptr, &ft);
					CloseHandle(d);
				}
			}
		}
		const Result found = detail::Scan(game, pack);
		const Item* c = Find(found, "crashes");
		Check("scan: crash dumps next to garrysmod are found", c && c->present && c->files >= 10);
		const CleanResult top5 = detail::Clean(game, "crashes");
		auto there = [&](int i, const wchar_t* ext) { return GetFileAttributesW((top + L"\\gmod_" + std::to_wstring(i) + ext).c_str()) != INVALID_FILE_ATTRIBUTES; };
		Check("clean: the two oldest crashes go, dump and report", top5.files == 4 && top5.bytes == 60 && !there(1, L".dmp") && !there(1, L".txt") && !there(2, L".dmp") && !there(2, L".txt"));
		Check("clean: the three newest crashes stay whole", there(3, L".dmp") && there(3, L".txt") && there(4, L".dmp") && there(5, L".dmp") && there(5, L".txt"));
	}

	Check("clean state: nothing before one is started", !CleanState().done && !CleanState().running);
	Check("start clean: an unknown id is refused", !StartClean(game, "data") && !StartClean(game, ""));
	Check("start clean: not the game's folder is refused", !StartClean(root + L"\\elsewhere\\garrysmod", "cache"));
	WriteFileOf(game + L"\\cache\\again.bin", 42);
	Check("start clean: a clean-up starts", StartClean(game, "cache"));
	CleanResult got2;
	for (int i = 0; i < 100; ++i)
	{
		got2 = CleanState();
		if (got2.done && !got2.running)
			break;
		Sleep(50);
	}
	Check("start clean: the worker's result", got2.done && !got2.running && got2.id == "cache" && got2.files >= 1
		&& GetFileAttributesW((game + L"\\cache\\again.bin").c_str()) == INVALID_FILE_ATTRIBUTES);
	Check("start: a forced scan runs right after a fresh one", Start(game, pack, true));
	for (int i = 0; i < 100 && State().scanning; ++i)
		Sleep(50);

	std::printf("%d checks, %d failed\n", g_count, g_failures);
	return g_failures == 0 ? 0 : 1;
}
