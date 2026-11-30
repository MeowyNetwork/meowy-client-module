// hitch_sampler_smoke: what a long frame was doing (src/hitch_sampler.h).
//   hitch_sampler_smoke
// The call check, the stack scan, the categories and the tally on made-up
// input, then the real sampler against a thread of this program that is made
// to run a "frame" of 200 ms inside a known function.
#include "../src/hitch_sampler.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

using namespace hitch_sampler;

static int g_failed = 0;
static void Check(bool ok, const char* what)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		++g_failed;
}

// A real return address inside this program: where Here() returns to.
__declspec(noinline) static uintptr_t Here()
{
	return reinterpret_cast<uintptr_t>(_ReturnAddress());
}

static volatile unsigned long long g_sink = 0;
__declspec(noinline) static void Inner(unsigned n)
{
	for (unsigned i = 0; i < n; ++i)
		g_sink += i * 2654435761u;
}
// Burns `ms` of this thread's time, always inside Inner called from here.
__declspec(noinline) static void Spin(unsigned ms)
{
	const ULONGLONG until = GetTickCount64() + ms;
	while (GetTickCount64() < until)
		Inner(20000);
}

static Module ThisProgram()
{
	Module m;
	HMODULE self = GetModuleHandleW(nullptr);
	const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(self);
	const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(self) + dos->e_lfanew);
	m.base = reinterpret_cast<uintptr_t>(self);
	m.size = nt->OptionalHeader.SizeOfImage;
	const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
	for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i)
		if (std::memcmp(sec[i].Name, ".text", 5) == 0)
		{
			m.textStart = m.base + sec[i].VirtualAddress;
			m.textEnd = m.textStart + sec[i].Misc.VirtualSize;
		}
	m.name = "this_test.exe";
	return m;
}

int main()
{
	// The call check, on bytes.
	{
		const uint8_t rel[] = { 0x90, 0xE8, 0x11, 0x22, 0x33, 0x44, 0x90 };
		Check(AfterCall(rel, sizeof(rel), rel + 6), "call: rel32");
		Check(!AfterCall(rel, sizeof(rel), rel + 5), "call: not in the middle of one");
		const uint8_t ind[] = { 0xFF, 0x15, 0x11, 0x22, 0x33, 0x44, 0x90 };
		Check(AfterCall(ind, sizeof(ind), ind + 6), "call: through a pointer");
		const uint8_t reg[] = { 0x90, 0xFF, 0xD0, 0x90 };
		Check(AfterCall(reg, sizeof(reg), reg + 3), "call: a register");
		const uint8_t r8[] = { 0x41, 0xFF, 0xD2, 0x90 };
		Check(AfterCall(r8, sizeof(r8), r8 + 3), "call: r8 to r15");
		const uint8_t d8[] = { 0xFF, 0x50, 0x18, 0x90 };
		Check(AfterCall(d8, sizeof(d8), d8 + 3), "call: a vtable slot (disp8)");
		const uint8_t d32[] = { 0xFF, 0x90, 0x18, 0x01, 0x00, 0x00, 0x90 };
		Check(AfterCall(d32, sizeof(d32), d32 + 6), "call: a vtable slot (disp32)");
		const uint8_t none[] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83 };
		Check(!AfterCall(none, sizeof(none), none + 7), "call: ordinary code isn't one");
		Check(!AfterCall(rel, sizeof(rel), rel), "call: nothing before the start");
		Check(!AfterCall(rel, sizeof(rel), rel + 40) && !AfterCall(nullptr, 0, rel), "call: outside the code");
	}

	// The scan: real return addresses among junk.
	const Module self = ThisProgram();
	std::vector<Module> modules{ self };
	Check(self.textEnd > self.textStart, "this program's code was found");
	const uintptr_t a = Here();
	const uintptr_t b = Here();
	Check(a != b && ModuleOf(modules, a) == 0 && ModuleOf(modules, 0x10) == -1, "module: an address in the code, and one that isn't");
	{
		const uintptr_t words[] = { 0, 0x1234, a, a, self.textStart + 1, b, reinterpret_cast<uintptr_t>(&g_failed), self.textEnd + 64 };
		uintptr_t out[8] = {};
		const size_t n = Scan(words, sizeof(words) / sizeof(words[0]), modules, out, 8);
		Check(n == 2 && out[0] == a && out[1] == b, "scan: the two return addresses, in order, a repeat once");
		Check(Scan(words, sizeof(words) / sizeof(words[0]), modules, out, 1) == 1, "scan: no more than asked");
		Check(Scan(words, 0, modules, out, 8) == 0 && Scan(nullptr, 4, modules, out, 8) == 0, "scan: nothing from nothing");
	}

	// Categories.
	Check(std::strcmp(Category("lua_shared.dll"), "lua") == 0 && std::strcmp(Category("filesystem_stdio.dll"), "files") == 0, "kind: lua, files");
	Check(std::strcmp(Category("datacache.dll"), "models") == 0 && std::strcmp(Category("shaderapidx9.dll"), "materials") == 0, "kind: models, materials");
	Check(std::strcmp(Category("nvd3dumx.dll"), "graphics driver") == 0 && std::strcmp(Category("atidxx64.dll"), "graphics driver") == 0
		&& std::strcmp(Category("d3d9.dll"), "graphics driver") == 0, "kind: the graphics drivers");
	Check(std::strcmp(Category("gmcl_meowy_win64.dll"), "this pack") == 0 && std::strcmp(Category("gmcl_other_win64.dll"), "lua") == 0, "kind: this pack, and another binary module");
	Check(std::strcmp(Category("engine.dll"), "game") == 0 && std::strcmp(Category("ntdll.dll"), "windows") == 0
		&& std::strcmp(Category("something.dll"), "other") == 0, "kind: game, windows, other");
	Check(IsSystem("kernelbase.dll") && IsSystem("api-ms-win-core-file-l1-1-0.dll") && !IsSystem("engine.dll"), "system: Windows' own, not the game's");

	// The tally: the innermost frame that isn't Windows' decides the kind.
	{
		std::vector<Module> mods;
		auto add = [&mods](const char* name, uintptr_t at) {
			Module m;
			m.base = at;
			m.size = 0x1000;
			m.textStart = at;
			m.textEnd = at + 0x1000;
			m.name = name;
			mods.push_back(m);
		};
		add("ntdll.dll", 0x10000);
		add("lua_shared.dll", 0x20000);
		add("engine.dll", 0x30000);
		add("filesystem_stdio.dll", 0x40000);
		std::vector<Sample> samples;
		auto sample = [&samples](std::initializer_list<uintptr_t> frames) {
			Sample s;
			for (uintptr_t f : frames)
				s.frames[s.count++] = f;
			samples.push_back(s);
		};
		sample({ 0x10010, 0x20100, 0x30200 });           // in Windows, called from Lua
		sample({ 0x20100, 0x30200 });                    // in Lua
		sample({ 0x20104, 0x30200 });
		sample({ 0x10010, 0x40300, 0x30200 });           // in Windows, called from the filesystem
		sample({ 0x10010 });                             // only Windows
		sample({ 0x999999 });                            // nowhere known
		const Report r = Tally(samples, mods);
		Check(r.samples == 6, "tally: every sample counted");
		Check(r.kinds.size() == 4 && r.kinds[0].name == "lua" && r.kinds[0].samples == 3, "tally: Lua first, with three");
		bool files = false, windows = false, other = false;
		for (const Kind& k : r.kinds)
		{
			files = files || (k.name == "files" && k.samples == 1);
			windows = windows || (k.name == "windows" && k.samples == 1);
			other = other || (k.name == "other" && k.samples == 1);
		}
		Check(files && windows && other, "tally: files, Windows alone, and nowhere known, once each");
		Check(!r.sites.empty() && r.sites[0].module == "engine.dll" && r.sites[0].rva == 0x200 && r.sites[0].samples == 4,
			"tally: the site seen most, as module and offset");
		bool noSystem = true;
		for (const Site& s : r.sites)
			noSystem = noSystem && s.module != "ntdll.dll";
		Check(noSystem && r.sites.size() <= kTopSites, "tally: Windows' own frames aren't listed");
		Check(Tally({}, mods).samples == 0 && Tally({}, mods).kinds.empty(), "tally: nothing from nothing");
		Check(r.throughPack == 0, "tally: nothing went through the pack");
		// A join's phases, from the loading screen's statuses.
		Check(JoinPhaseOf("3/31 (1.3 GB total) - Checking for updates\n'SH Safe Zones Content'") == "Workshop items"
			&& JoinPhaseOf("1/31 (0 B total) - Fetching info about workshop addons...") == "Workshop items"
			&& JoinPhaseOf("12/31 (1.3 GB total) - Downloaded!\n'Brick's Server Framework'") == "Workshop items", "join: Workshop item lines are one phase");
		Check(JoinPhaseOf("Loading the map...") == "Loading the map" && JoinPhaseOf("Sending client info...") == "Sending client info"
			&& JoinPhaseOf("Lua Started!") == "Lua Started!", "join: other statuses are their own phase, without the trailing dots");
		Check(JoinPhaseOf(std::string(200, 'x')).size() == 60 && JoinPhaseOf("") == "", "join: a long status is cut, an empty one stays empty");
		// How a phase was paced.
		Check(JoinPacing(0, 100, {}, {}).empty(), "pacing: nothing without frames or lines");
		Check(JoinPacing(10, 300, {}, {}) == "           frames: 10 (one every 30 ms)\n", "pacing: frames");
		{
			const std::string p = JoinPacing(30, 900, { 30, 10, 50 }, { 1, 1, 2 });
			Check(p.find("lines: 3 more, one every 30 ms (median; longest 50 ms), 1 frames each (median; most 2)") != std::string::npos, "pacing: lines, median and most");
		}
		Check(JoinPacing(0, 100, { 30 }, { 1 }).empty() && JoinPacing(0, 100, { 30, 40 }, { 1 }).empty(), "pacing: one line, or lines that don't match, say nothing");
		// Frame statistics for the play profile.
		{
			std::vector<float> frames(1000, 4.0f);
			for (int i = 0; i < 10; ++i)
				frames[i * 97] = 9.0f;   // 1%: the 1% low
			frames[500] = 30.0f;
			const FrameStats s = Stats(frames);
			Check(s.frames == 1000 && s.medianMs == 4.0 && s.p99Ms == 9.0, "frames: median and the 99th percentile");
			Check(s.slowMs == 9.0, "frames: slow is the longer of twice the median and the 1% low");
			Check(s.averageMs > 4.0 && s.averageMs < 4.1, "frames: average");
			std::vector<float> even(200, 5.0f);
			Check(Stats(even).slowMs == 10.0, "frames: twice the median when the 1% low is the median");
			Check(Stats({}).frames == 0 && Stats({}).slowMs == 0, "frames: nothing from nothing");
		}
		{
			// The other threads: by module, a Windows call by its name, a wait not at all.
			auto named = [](const Module& m, uintptr_t rva) -> std::string {
				if (m.name != "ntdll.dll")
					return std::string();
				return rva < 0x100 ? "ZwWaitForSingleObject+0x14" : rva < 0x200 ? "NtRemoveIoCompletion+0x14" : "ZwReadFile+0x14";
			};
			const std::vector<uintptr_t> ips = { 0x30200, 0x30300, 0x20100, 0x10010, 0x10110, 0x10210, 0x999999 };
			const std::vector<Kind> others = TallyOthers(ips, mods, named);
			unsigned engine = 0, lua = 0, read = 0, unknown = 0, waits = 0;
			for (const Kind& k : others)
			{
				if (k.name == "engine.dll")
					engine = k.samples;
				if (k.name == "lua_shared.dll")
					lua = k.samples;
				if (k.name == "ZwReadFile")
					read = k.samples;
				if (k.name == "?")
					unknown = k.samples;
				if (k.name.find("Wait") != std::string::npos || k.name.find("RemoveIo") != std::string::npos || k.name == "ntdll.dll")
					++waits;
			}
			Check(engine == 2 && lua == 1 && !others.empty() && others[0].name == "engine.dll", "others: by module, most first");
			Check(read == 1 && unknown == 1, "others: a Windows call by its name, and nowhere known");
			Check(waits == 0, "others: a thread that went to sleep is not counted");
			Check(TallyOthers({}, mods, named).empty(), "others: nothing from nothing");
		}
		{
			// Where it was running: the sample's own address only, by module and by stretch of code.
			unsigned ntdll = 0, lua = 0, unknown = 0;
			for (const Kind& k : r.running)
			{
				if (k.name == "ntdll.dll")
					ntdll = k.samples;
				if (k.name == "lua_shared.dll")
					lua = k.samples;
				if (k.name == "?")
					unknown = k.samples;
			}
			Check(ntdll == 3 && lua == 2 && unknown == 1 && r.running[0].name == "ntdll.dll", "running: by the module it was in, most first");
			Check(!r.spots.empty() && r.spots[0].module == "ntdll.dll" && r.spots[0].rva == 0x10 && r.spots[0].samples == 3,
				"running: the busiest stretch, named by an address seen in it");
			bool together = false;
			for (const Site& s : r.spots)
				together = together || (s.module == "lua_shared.dll" && s.rva == 0x100 && s.samples == 2);
			Check(together && r.spots.size() <= kTopSpots, "running: two addresses in one stretch count together");
		}
		{
			// The pack's hooks: a call on its way through one is the caller's work.
			std::vector<Module> withPack = mods;
			Module pack;
			pack.base = pack.textStart = 0x50000;
			pack.size = 0x1000;
			pack.textEnd = 0x51000;
			pack.name = "gmcl_meowy_win64.dll";
			withPack.push_back(pack);
			std::vector<Sample> hooked;
			auto hook = [&hooked](std::initializer_list<uintptr_t> frames) {
				Sample s;
				for (uintptr_t f : frames)
					s.frames[s.count++] = f;
				hooked.push_back(s);
			};
			hook({ 0x10010, 0x50100, 0x40300, 0x30200 });   // in Windows, through the pack's hook, asked by the filesystem
			hook({ 0x10010, 0x50100, 0x40300, 0x30200 });
			hook({ 0x50200, 0x40300, 0x30200 });            // running the pack's own code
			hook({ 0x10010, 0x50100 });                     // the pack asking Windows, nobody else there
			const Report rp = Tally(hooked, withPack);
			unsigned filesN = 0, packN = 0;
			for (const Kind& k : rp.kinds)
			{
				if (k.name == "files")
					filesN = k.samples;
				if (k.name == "this pack")
					packN = k.samples;
			}
			Check(filesN == 2 && rp.throughPack == 2, "tally: a call going through the pack's hook is the caller's, and counted as through");
			Check(packN == 2, "tally: the pack's own code, and the pack with nobody else there, are the pack's");
		}

		// The game's own helpers don't decide the kind, an unknown DLL is named, and a
		// thread inside one of Windows' waits is "waiting in" whoever asked.
		add("tier0.dll", 0x50000);
		add("overlay64.dll", 0x60000);
		std::vector<Sample> more;
		auto another = [&more](std::initializer_list<uintptr_t> frames) {
			Sample s;
			for (uintptr_t f : frames)
				s.frames[s.count++] = f;
			more.push_back(s);
		};
		another({ 0x50010, 0x40300, 0x30200 });          // a helper, called from the filesystem
		another({ 0x50010 });                            // a helper alone
		another({ 0x60010, 0x30200 });                   // a DLL the pack doesn't know
		another({ 0x10020, 0x50010, 0x40300 });          // inside a wait, for the filesystem
		auto label = [](const Module& m, uintptr_t rva) -> std::string {
			return m.name == "ntdll.dll" && rva == 0x20 ? "NtWaitForSingleObject+0x14" : std::string();
		};
		const Report r2 = Tally(more, mods, label);
		auto has = [&r2](const char* name) {
			for (const Kind& k : r2.kinds)
				if (k.name == name && k.samples == 1)
					return true;
			return false;
		};
		Check(has("files"), "tally: a helper's caller decides the kind");
		Check(has("game"), "tally: a helper alone is the game");
		Check(has("overlay64.dll"), "tally: an unknown DLL is named");
		Check(has("waiting in files"), "tally: blocked in a wait, and for whom");
		Check(r2.leaves.size() == 1 && r2.leaves[0].name == "NtWaitForSingleObject" && r2.leaves[0].samples == 1,
			"tally: the Windows call it was inside, by name");
	}

	// The real thing: a thread of ours plays the game's main thread.
	{
		std::atomic<int> stage{ 0 };
		Report quick, slow;
		unsigned long long suspensions = 0;
		bool started = false;
		std::thread worker([&] {
			started = Start();
			if (!started)
				return;
			Check(Running(), "live: running once started");
			// Frames on time: never sampled.
			for (int i = 0; i < 20; ++i)
			{
				Beat();
				Spin(3);
			}
			Beat();
			quick = Last();
			const unsigned long long before = Suspensions();
			// One long frame, all of it in Spin and Inner.
			Spin(220);
			Beat();
			slow = Last();
			suspensions = Suspensions() - before;
			// And the next frame starts clean.
			Spin(2);
			Beat();
			stage = Last().samples == 0 ? 1 : 2;
			Stop();
		});
		worker.join();
		Check(started, "live: the sampler starts");
		Check(quick.samples == 0, "live: frames on time aren't sampled");
		Check(slow.samples >= 20, "live: a 220 ms frame is sampled many times");
		Check(suspensions >= slow.samples, "live: one suspension per sample");
		bool inSpin = false;
		HMODULE self2 = GetModuleHandleW(nullptr);
		wchar_t path[MAX_PATH];
		GetModuleFileNameW(self2, path, MAX_PATH);
		std::wstring wide(path);
		std::string exe;
		for (wchar_t c : wide.substr(wide.find_last_of(L"\\/") + 1))
			exe += static_cast<char>(c >= L'A' && c <= L'Z' ? c - L'A' + L'a' : c);
		for (const Site& s : slow.sites)
			inSpin = inSpin || (s.module == exe && s.samples * 2 >= slow.samples);
		Check(inSpin, "live: most samples are in this program's own code");
		Check(!slow.kinds.empty() && slow.kinds[0].samples * 2 >= slow.samples, "live: one kind of work has most of the frame");
		Check(stage.load() == 1, "live: the next frame starts with nothing");
		Check(!Running(), "live: stopped");
		std::printf("     (220 ms frame: %u samples, %u missed, top site %s+0x%llx x%u)\n", slow.samples, slow.missed,
			slow.sites.empty() ? "-" : slow.sites[0].module.c_str(),
			slow.sites.empty() ? 0ULL : static_cast<unsigned long long>(slow.sites[0].rva), slow.sites.empty() ? 0u : slow.sites[0].samples);
	}

	std::printf("%s (%d failed)\n", g_failed ? "FAILED" : "all passed", g_failed);
	return g_failed ? 1 : 0;
}
