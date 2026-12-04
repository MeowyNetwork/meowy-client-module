#include "hitch_sampler.h"

#include <algorithm>
#include <cstring>

namespace hitch_sampler
{
	bool AfterCall(const uint8_t* code, size_t size, const uint8_t* address)
	{
		if (!code || address < code || address > code + size)
			return false;
		const size_t at = static_cast<size_t>(address - code);
		auto b = [&](size_t back) { return code[at - back]; };
		// call rel32
		if (at >= 5 && b(5) == 0xE8)
			return true;
		// call [rip+disp32] / call [disp32]
		if (at >= 6 && b(6) == 0xFF && b(5) == 0x15)
			return true;
		// call reg, call [reg]
		if (at >= 2 && b(2) == 0xFF && ((b(1) & 0xF8) == 0xD0 || ((b(1) & 0xF8) == 0x10 && (b(1) & 0x07) != 0x04 && (b(1) & 0x07) != 0x05)))
			return true;
		// call r8..r15 (REX.B)
		if (at >= 3 && b(3) == 0x41 && b(2) == 0xFF && (b(1) & 0xF8) == 0xD0)
			return true;
		// call [reg+disp8], call [reg+disp32]
		if (at >= 3 && b(3) == 0xFF && (b(2) & 0xF8) == 0x50 && (b(2) & 0x07) != 0x04)
			return true;
		if (at >= 6 && b(6) == 0xFF && (b(5) & 0xF8) == 0x90 && (b(5) & 0x07) != 0x04)
			return true;
		// the same with a SIB byte: call [base+index*scale+disp8/32]
		if (at >= 4 && b(4) == 0xFF && b(3) == 0x54)
			return true;
		if (at >= 7 && b(7) == 0xFF && b(6) == 0x94)
			return true;
		return false;
	}

	int ModuleOf(const std::vector<Module>& modules, uintptr_t address)
	{
		// Few enough (a hundred or two) that a plain pass is fine.
		for (size_t i = 0; i < modules.size(); ++i)
			if (address >= modules[i].textStart && address < modules[i].textEnd)
				return static_cast<int>(i);
		return -1;
	}

	size_t Scan(const uintptr_t* words, size_t count, const std::vector<Module>& modules, uintptr_t* out, size_t max)
	{
		size_t n = 0;
		if (!words || !out)
			return 0;
		for (size_t i = 0; i < count && n < max; ++i)
		{
			const uintptr_t w = words[i];
			const int m = ModuleOf(modules, w);
			if (m < 0)
				continue;
			const Module& mod = modules[static_cast<size_t>(m)];
			if (!AfterCall(reinterpret_cast<const uint8_t*>(mod.textStart), mod.textEnd - mod.textStart, reinterpret_cast<const uint8_t*>(w)))
				continue;
			if (n > 0 && out[n - 1] == w)
				continue;   // the same slot saved twice
			out[n++] = w;
		}
		return n;
	}

	namespace
	{
		struct KindOf { const char* module; const char* kind; };
		// By the DLL the code is in. Anything else is "other".
		const KindOf kKinds[] = {
			{ "lua_shared.dll", "lua" },
			{ "filesystem_stdio.dll", "files" },
			{ "datacache.dll", "models" },
			{ "studiorender.dll", "models" },
			{ "materialsystem.dll", "materials" },
			{ "shaderapidx9.dll", "materials" },
			{ "stdshader_dx9.dll", "materials" },
			{ "game_shader_generic_garrysmod.dll", "materials" },
			{ "vtex_dll.dll", "materials" },
			{ "d3d9.dll", "graphics driver" },
			{ "d3d11.dll", "graphics driver" },
			{ "dxgi.dll", "graphics driver" },
			{ "d3dcompiler_47.dll", "graphics driver" },
			{ "d3dx9_43.dll", "graphics driver" },
			{ "vphysics.dll", "physics" },
			{ "soundemittersystem.dll", "sound" },
			{ "vaudio_miles.dll", "sound" },
			{ "vaudio_speex.dll", "sound" },
			{ "vaudio_celt.dll", "sound" },
			{ "mss32.dll", "sound" },
			{ "mss64.dll", "sound" },
			{ "vgui2.dll", "interface" },
			{ "vguimatsurface.dll", "interface" },
			{ "html_chromium.dll", "interface" },
			{ "libcef.dll", "interface" },
			{ "steamnetworkingsockets.dll", "network" },
			{ "steamclient.dll", "network" },
			{ "steamclient64.dll", "network" },
			{ "steam_api.dll", "network" },
			{ "steam_api64.dll", "network" },
			{ "ws2_32.dll", "network" },
			{ "mswsock.dll", "network" },
			{ "engine.dll", "game" },
			{ "client.dll", "game" },
			{ "server.dll", "game" },
			{ "tier0.dll", "game" },
			{ "vstdlib.dll", "game" },
			{ "gmod.exe", "game" },
			{ "hl2.exe", "game" },
			{ "menusystem.dll", "game" },
			{ "launcher.dll", "game" },
			{ "inputsystem.dll", "game" },
			{ "gmcl_meowy_win64.dll", "this pack" },
			{ "gmcl_meowy_win32.dll", "this pack" },
			{ "gmsv_meowy_boot_win64.dll", "this pack" },
			{ "gmsv_meowy_boot_win32.dll", "this pack" },
		};
		const char* const kSystem[] = {
			"ntdll.dll", "kernel32.dll", "kernelbase.dll", "win32u.dll", "user32.dll", "gdi32.dll", "gdi32full.dll",
			"ucrtbase.dll", "msvcrt.dll", "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll", "msvcp_win.dll",
			"combase.dll", "rpcrt4.dll", "sechost.dll", "advapi32.dll", "bcrypt.dll", "bcryptprimitives.dll", "wow64.dll",
			"wow64cpu.dll", "wow64win.dll", "apphelp.dll", "imm32.dll", "ole32.dll", "oleaut32.dll", "shlwapi.dll",
		};

		bool StartsWith(const std::string& s, const char* prefix)
		{
			return s.compare(0, std::strlen(prefix), prefix) == 0;
		}
	}

	bool IsSystem(const std::string& module)
	{
		for (const char* s : kSystem)
			if (module == s)
				return true;
		return StartsWith(module, "api-ms-") || StartsWith(module, "ext-ms-");
	}

	const char* Category(const std::string& module)
	{
		for (const KindOf& k : kKinds)
			if (module == k.module)
				return k.kind;
		// The GPU vendors' user-mode drivers: nvd3dum.dll, nvwgf2um.dll, nvoglv64.dll,
		// atidxx64.dll, aticfx64.dll, amdxx64.dll, igd*.dll, ig9icd64.dll, ...
		if (StartsWith(module, "nvd3d") || StartsWith(module, "nvwgf") || StartsWith(module, "nvogl") || StartsWith(module, "nvldumd")
			|| StartsWith(module, "nvgpucomp") || StartsWith(module, "atidx") || StartsWith(module, "aticfx") || StartsWith(module, "amdxx")
			|| StartsWith(module, "amdxc") || StartsWith(module, "atiumd") || StartsWith(module, "igd") || StartsWith(module, "ig9")
			|| StartsWith(module, "ig1") || StartsWith(module, "igc"))
			return "graphics driver";
		// Another binary module in garrysmod/lua/bin.
		if (StartsWith(module, "gmcl_") || StartsWith(module, "gmsv_") || StartsWith(module, "gm_"))
			return "lua";
		if (IsSystem(module))
			return "windows";
		return "other";
	}

	Report Tally(const std::vector<Sample>& samples, const std::vector<Module>& modules,
		std::string (*label)(const Module&, uintptr_t rva))
	{
		Report r;
		r.samples = static_cast<unsigned>(samples.size());
		struct Count { int module; uintptr_t address; unsigned n; };
		std::vector<Count> sites;
		std::vector<Kind> kinds, leaves, running;
		std::vector<Count> spots;
		std::vector<uintptr_t> spotFirst;   // the first address seen in each: what it is named by
		auto bumpIn = [](std::vector<Kind>& list, const std::string& name) {
			for (Kind& k : list)
				if (k.name == name)
				{
					++k.samples;
					return;
				}
			list.push_back({ name, 1 });
		};
		auto bump = [&](const std::string& name) { bumpIn(kinds, name); };
		for (const Sample& s : samples)
		{
			if (s.count > 0)
			{
				const int at = ModuleOf(modules, s.frames[0]);
				bumpIn(running, at >= 0 ? modules[static_cast<size_t>(at)].name : std::string("?"));
				if (at >= 0)
				{
					const uintptr_t stretch = s.frames[0] & ~static_cast<uintptr_t>(63);
					bool found = false;
					for (Count& c : spots)
						if (c.module == at && c.address == stretch)
						{
							++c.n;
							found = true;
							break;
						}
					if (!found)
					{
						spots.push_back({ at, stretch, 1 });
						spotFirst.push_back(s.frames[0]);
					}
				}
			}
			// The innermost frames that aren't Windows' own: who was working.
			// The outer ones (the main loop) are in every sample and say nothing.
			std::string kind, fallback;
			int taken = 0;
			bool any = false, through = false;
			// Blocked, not working: it was inside one of Windows' waits.
			bool waiting = false;
			if (label && s.count > 0)
			{
				const int m0 = ModuleOf(modules, s.frames[0]);
				if (m0 >= 0 && IsSystem(modules[static_cast<size_t>(m0)].name))
				{
					const std::string where = label(modules[static_cast<size_t>(m0)], s.frames[0] - modules[static_cast<size_t>(m0)].base);
					waiting = where.find("Wait") != std::string::npos || where.find("Delay") != std::string::npos;
					const std::string call = where.substr(0, where.find('+'));
					if (!call.empty())
						bumpIn(leaves, call);
				}
			}
			for (size_t i = 0; i < s.count && i < kMaxFrames; ++i)
			{
				const int m = ModuleOf(modules, s.frames[i]);
				if (m < 0)
					continue;
				any = true;
				const Module& mod = modules[static_cast<size_t>(m)];
				if (IsSystem(mod.name))
					continue;
				if (kind.empty())
				{
					// The game's own helpers (threads, memory, strings) say no more
					// than Windows does about who asked: the next one out decides.
					if (mod.name == "tier0.dll" || mod.name == "vstdlib.dll")
					{
						if (fallback.empty())
							fallback = "game";
					}
					else
					{
						const char* c = Category(mod.name);
						// The pack further out than where it was running is one of its hooks
						// with the game's call on its way through (to Windows, or back into
						// the game): whoever called the hook was working, not the pack.
						if (i > 0 && std::strcmp(c, "this pack") == 0)
							through = true;
						else
							// A DLL the pack doesn't know (an overlay, another tool): by its name.
							kind = std::strcmp(c, "other") == 0 ? mod.name : std::string(c);
					}
				}
				if (taken >= 4)
					break;
				++taken;
				bool found = false;
				for (Count& c : sites)
					if (c.module == m && c.address == s.frames[i])
					{
						++c.n;
						found = true;
						break;
					}
				if (!found)
					sites.push_back({ m, s.frames[i], 1 });
			}
			if (kind.empty() && through)
				kind = "this pack";   // nobody else was there to ask
			else if (through)
				++r.throughPack;
			if (kind.empty())
				kind = !fallback.empty() ? fallback : (any ? "windows" : "other");
			bump(waiting ? "waiting in " + kind : kind);
		}
		std::stable_sort(kinds.begin(), kinds.end(), [](const Kind& a, const Kind& b) { return a.samples > b.samples; });
		std::stable_sort(sites.begin(), sites.end(), [](const Count& a, const Count& b) { return a.n > b.n; });
		r.kinds = kinds;
		std::stable_sort(leaves.begin(), leaves.end(), [](const Kind& a, const Kind& b) { return a.samples > b.samples; });
		if (leaves.size() > 6)
			leaves.resize(6);
		r.leaves = leaves;
		std::stable_sort(running.begin(), running.end(), [](const Kind& a, const Kind& b) { return a.samples > b.samples; });
		if (running.size() > 8)
			running.resize(8);
		r.running = running;
		std::vector<size_t> order(spots.size());
		for (size_t i = 0; i < order.size(); ++i)
			order[i] = i;
		std::stable_sort(order.begin(), order.end(), [&spots](size_t a, size_t b) { return spots[a].n > spots[b].n; });
		for (size_t k = 0; k < order.size() && r.spots.size() < kTopSpots; ++k)
		{
			const size_t i = order[k];
			const Module& mod = modules[static_cast<size_t>(spots[i].module)];
			Site spot;
			spot.module = mod.name;
			// Named by an address that was really seen: Windows' system-call stubs are
			// closer together than a stretch, and its start can be the stub before.
			spot.rva = spotFirst[i] - mod.base;
			spot.samples = spots[i].n;
			if (label)
				spot.label = label(mod, spot.rva);
			r.spots.push_back(spot);
		}
		for (size_t i = 0; i < sites.size() && r.sites.size() < kTopSites; ++i)
		{
			const Module& mod = modules[static_cast<size_t>(sites[i].module)];
			Site site;
			site.module = mod.name;
			site.rva = sites[i].address - mod.base;
			site.samples = sites[i].n;
			if (label)
				site.label = label(mod, site.rva);
			r.sites.push_back(site);
		}
		return r;
	}
}

namespace hitch_sampler
{
	FrameStats Stats(const std::vector<float>& frameMs)
	{
		FrameStats s;
		s.frames = frameMs.size();
		if (frameMs.empty())
			return s;
		std::vector<float> sorted = frameMs;
		std::sort(sorted.begin(), sorted.end());
		double total = 0;
		for (float f : sorted)
			total += f;
		s.averageMs = total / static_cast<double>(sorted.size());
		s.medianMs = sorted[sorted.size() / 2];
		s.p99Ms = sorted[std::min(sorted.size() - 1, sorted.size() * 99 / 100)];
		// Slow: the frames behind the 1% low (its own threshold), or twice the
		// median when the slowest 1% are no slower than the median.
		s.slowMs = s.p99Ms > s.medianMs ? s.p99Ms : 2.0 * s.medianMs;
		return s;
	}

	std::string JoinPacing(unsigned frames, double ms, const std::vector<float>& lineGapMs, const std::vector<unsigned>& lineFrames)
	{
		std::string out;
		char line[300];
		if (frames > 0)
		{
			std::snprintf(line, sizeof(line), "           frames: %u (one every %.0f ms)\n", frames, ms / frames);
			out += line;
		}
		if (lineGapMs.size() >= 2 && lineGapMs.size() == lineFrames.size())
		{
			std::vector<float> gaps = lineGapMs;
			std::vector<unsigned> fr = lineFrames;
			std::sort(gaps.begin(), gaps.end());
			std::sort(fr.begin(), fr.end());
			std::snprintf(line, sizeof(line), "           lines: %zu more, one every %.0f ms (median; longest %.0f ms), %u frames each (median; most %u)\n",
				gaps.size(), gaps[gaps.size() / 2], gaps.back(), fr[fr.size() / 2], fr.back());
			out += line;
		}
		return out;
	}

	std::string JoinPhaseOf(const std::string& status)
	{
		std::string s = status;
		for (char& c : s)
			if (c == '\r' || c == '\n')
				c = ' ';
		if (s.find("Downloaded!") != std::string::npos || s.find("Checking for updates") != std::string::npos
			|| s.find("Fetching info about workshop") != std::string::npos || s.find("Downloading") != std::string::npos
			|| s.find("Extracting") != std::string::npos)
			return "Workshop items";
		while (!s.empty() && (s.back() == ' ' || s.back() == '.'))
			s.pop_back();
		return s.substr(0, 60);
	}

	std::vector<Kind> TallyOthers(const std::vector<uintptr_t>& ips, const std::vector<Module>& modules,
		std::string (*label)(const Module&, uintptr_t rva))
	{
		std::vector<Kind> out;
		for (const uintptr_t ip : ips)
		{
			const int m = ModuleOf(modules, ip);
			std::string name = "?";
			if (m >= 0)
			{
				const Module& mod = modules[static_cast<size_t>(m)];
				name = mod.name;
				if (IsSystem(mod.name))
				{
					std::string call = label ? label(mod, ip - mod.base) : std::string();
					call = call.substr(0, call.find('+'));
					// It ran and then went to sleep: not what it was busy with.
					if (call.find("Wait") != std::string::npos || call.find("Delay") != std::string::npos
						|| call.find("RemoveIoCompletion") != std::string::npos || call.find("GetMessage") != std::string::npos
						|| call.find("Yield") != std::string::npos)
						continue;
					if (!call.empty())
						name = call;
				}
			}
			bool found = false;
			for (Kind& k : out)
				if (k.name == name)
				{
					++k.samples;
					found = true;
					break;
				}
			if (!found)
				out.push_back({ name, 1 });
		}
		std::stable_sort(out.begin(), out.end(), [](const Kind& a, const Kind& b) { return a.samples > b.samples; });
		if (out.size() > 8)
			out.resize(8);
		return out;
	}
}

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef PSAPI_VERSION
#define PSAPI_VERSION 2   // K32EnumProcessModules, in kernel32: no psapi.dll import
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "pe_image.h"
#include "thread_util.h"

#include <atomic>
#include <map>
#include <mutex>

namespace hitch_sampler
{
	namespace
	{
		struct ExportRaw
		{
			uint32_t rva;
			char name[56];
		};
		constexpr size_t kMaxExports = 6000;
		constexpr size_t kStackWords = kStackBytes / sizeof(uintptr_t);

		std::atomic<bool> g_run{ false };
		HANDLE g_watchdog = nullptr;
		HANDLE g_target = nullptr;                 // the watched thread
		uintptr_t g_stackLow = 0, g_stackHigh = 0; // its stack
		std::atomic<long long> g_beat{ 0 };        // QPC at the last Beat
		std::atomic<unsigned long long> g_suspensions{ 0 };
		long long g_qpcPerMs = 1;

		std::mutex g_lock;   // everything below. Never taken while the target is suspended.
		std::vector<Sample> g_current, g_last;
		unsigned g_currentMissed = 0, g_lastMissed = 0;
		std::vector<Module> g_modules;
		// The other threads: where the ones that had been running were found, and how many looks.
		// The join's profile (JoinBegin): every sample with its phase, and the phases.
		struct JoinSample
		{
			int phase;
			Sample s;
		};
		struct JoinPhaseAt
		{
			std::string label;
			long long at = 0;
			unsigned frames = 0;            // loading frames in it
			long long lastLine = 0;         // its last line's time
			std::vector<float> lineGapMs;   // from one line to the next
			std::vector<unsigned> lineFrames;
		};
		std::atomic<bool> g_joinOn{ false };
		std::vector<JoinSample> g_joinSamples;
		std::vector<JoinPhaseAt> g_joinPhases;
		long long g_joinStart = 0;
		// The play profile (PlayBegin): every sample with its frame, and each frame's length.
		struct PlaySample
		{
			uint32_t frame;
			Sample s;
		};
		constexpr size_t kMaxPlayFrames = 200000;
		std::atomic<bool> g_playOn{ false };
		std::atomic<uint32_t> g_playFrame{ 0 };   // frames ended since PlayBegin (the current one's index)
		std::vector<PlaySample> g_playSamples;    // under g_lock
		std::vector<float> g_playFrameMs;         // frame i's length (under g_lock: Beat holds it)
		long long g_playLastBeat = 0, g_playStart = 0;
		std::vector<uintptr_t> g_currentOthers, g_lastOthers;
		unsigned g_currentRounds = 0, g_lastRounds = 0;
		DWORD g_targetId = 0;
		constexpr size_t kMaxOthers = 256;         // threads looked at
		constexpr size_t kMaxOtherSamples = 8000;  // kept per frame
		constexpr int kOthersStartMs = 50;         // only in a frame this old
		constexpr int kOthersEvery = 5;            // every this many samples of the watched thread (10 ms)
		struct Other
		{
			DWORD id = 0;
			HANDLE h = nullptr;
			ULONG64 cycles = 0;
			bool known = false;   // cycles is from an earlier look
		};
		std::map<uintptr_t, std::vector<ExportRaw>> g_exports;   // by module base, sorted by rva

		long long Now()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return t.QuadPart;
		}

		// The target's stack top and where it is running, copied while it is
		// suspended. No allocation, no lock, nothing but these calls and a copy
		// in there. Returns the words copied (0: not read).
		size_t Capture(HANDLE thread, uintptr_t low, uintptr_t high, uintptr_t* words, size_t maxWords, uintptr_t* ip)
		{
			if (SuspendThread(thread) == static_cast<DWORD>(-1))
				return 0;
			size_t n = 0;
			CONTEXT ctx;
			ctx.ContextFlags = CONTEXT_CONTROL;
			if (GetThreadContext(thread, &ctx))
			{
#ifdef _WIN64
				const uintptr_t sp = static_cast<uintptr_t>(ctx.Rsp);
				*ip = static_cast<uintptr_t>(ctx.Rip);
#else
				const uintptr_t sp = static_cast<uintptr_t>(ctx.Esp);
				*ip = static_cast<uintptr_t>(ctx.Eip);
#endif
				if (sp >= low && sp < high && (sp % sizeof(uintptr_t)) == 0)
				{
					n = (high - sp) / sizeof(uintptr_t);
					if (n > maxWords)
						n = maxWords;
					__try
					{
						std::memcpy(words, reinterpret_cast<const void*>(sp), n * sizeof(uintptr_t));
					}
					__except (EXCEPTION_EXECUTE_HANDLER)
					{
						n = 0;
					}
				}
			}
			ResumeThread(thread);
			return n;
		}

		// Scan, with a module that was unloaded since the list was made in mind:
		// its code is gone, and reading it must not take the game down.
		size_t ScanGuarded(const uintptr_t* words, size_t count, const std::vector<Module>* modules, uintptr_t* out, size_t max)
		{
			__try
			{
				return Scan(words, count, *modules, out, max);
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return 0;
			}
		}

		// A module's exports by name, into `out`. Guarded for the same reason.
		size_t ReadExports(uintptr_t base, size_t imageSize, ExportRaw* out, size_t max)
		{
			size_t n = 0;
			__try
			{
				const IMAGE_NT_HEADERS* nt = pe_image::Headers(reinterpret_cast<HMODULE>(base));
				if (!nt)
					return 0;
				const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
				if (!dir.VirtualAddress || dir.VirtualAddress + sizeof(IMAGE_EXPORT_DIRECTORY) > imageSize)
					return 0;
				const IMAGE_EXPORT_DIRECTORY* ex = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
				if (ex->AddressOfNames >= imageSize || ex->AddressOfNameOrdinals >= imageSize || ex->AddressOfFunctions >= imageSize)
					return 0;
				const DWORD* names = reinterpret_cast<const DWORD*>(base + ex->AddressOfNames);
				const WORD* ordinals = reinterpret_cast<const WORD*>(base + ex->AddressOfNameOrdinals);
				const DWORD* functions = reinterpret_cast<const DWORD*>(base + ex->AddressOfFunctions);
				for (DWORD i = 0; i < ex->NumberOfNames && n < max; ++i)
				{
					if (names[i] >= imageSize || ordinals[i] >= ex->NumberOfFunctions)
						continue;
					const DWORD rva = functions[ordinals[i]];
					// A forwarder points into the export directory itself: not code.
					if (!rva || rva >= imageSize || (rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size))
						continue;
					const char* name = reinterpret_cast<const char*>(base + names[i]);
					out[n].rva = rva;
					size_t k = 0;
					for (; k + 1 < sizeof(out[n].name) && name[k]; ++k)
						out[n].name[k] = name[k];
					out[n].name[k] = '\0';
					++n;
				}
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return 0;
			}
			return n;
		}

		std::string LowerName(const wchar_t* path)
		{
			const wchar_t* file = path;
			for (const wchar_t* p = path; *p; ++p)
				if (*p == L'\\' || *p == L'/')
					file = p + 1;
			std::string out;
			for (const wchar_t* p = file; *p && out.size() < 80; ++p)
			{
				wchar_t c = *p;
				if (c >= L'A' && c <= L'Z')
					c = static_cast<wchar_t>(c - L'A' + L'a');
				out += c < 0x80 ? static_cast<char>(c) : '?';
			}
			return out;
		}

		// The modules loaded now, and the exports of the ones new since last time.
		void RefreshModules(std::vector<Module>& mine)
		{
			std::vector<HMODULE> handles(512);
			DWORD needed = 0;
			if (!K32EnumProcessModules(GetCurrentProcess(), handles.data(), static_cast<DWORD>(handles.size() * sizeof(HMODULE)), &needed))
				return;
			handles.resize(std::min<size_t>(handles.size(), needed / sizeof(HMODULE)));
			std::vector<Module> next;
			next.reserve(handles.size());
			for (HMODULE h : handles)
			{
				Module m;
				size_t imageSize = 0;
				uint8_t* text = nullptr;
				size_t textSize = 0;
				if (!pe_image::ImageRange(h, m.base, imageSize) || !pe_image::TextSection(h, text, textSize))
					continue;
				m.size = imageSize;
				m.textStart = reinterpret_cast<uintptr_t>(text);
				m.textEnd = m.textStart + textSize;
				wchar_t path[MAX_PATH];
				const DWORD len = GetModuleFileNameW(h, path, MAX_PATH);
				if (len == 0 || len >= MAX_PATH)
					continue;
				m.name = LowerName(path);
				next.push_back(m);
			}
			std::map<uintptr_t, std::vector<ExportRaw>> fresh;
			{
				std::lock_guard<std::mutex> lock(g_lock);
				for (const Module& m : next)
				{
					auto have = g_exports.find(m.base);
					if (have != g_exports.end())
						fresh[m.base] = std::move(have->second);
				}
			}
			for (const Module& m : next)
			{
				if (fresh.count(m.base))
					continue;
				std::vector<ExportRaw> raw(kMaxExports);
				raw.resize(ReadExports(m.base, m.size, raw.data(), raw.size()));
				std::sort(raw.begin(), raw.end(), [](const ExportRaw& a, const ExportRaw& b) { return a.rva < b.rva; });
				raw.shrink_to_fit();
				fresh[m.base] = std::move(raw);
			}
			mine = next;
			std::lock_guard<std::mutex> lock(g_lock);
			g_modules = std::move(next);
			g_exports = std::move(fresh);
		}

		// "lua_pcall+0x1c": the export at or before `rva`, when one is near. g_lock held.
		std::string LabelLocked(const Module& m, uintptr_t rva)
		{
			auto it = g_exports.find(m.base);
			if (it == g_exports.end() || it->second.empty())
				return std::string();
			const std::vector<ExportRaw>& list = it->second;
			size_t lo = 0, hi = list.size();
			while (lo < hi)
			{
				const size_t mid = (lo + hi) / 2;
				if (list[mid].rva <= rva)
					lo = mid + 1;
				else
					hi = mid;
			}
			if (lo == 0)
				return std::string();
			const ExportRaw& e = list[lo - 1];
			const uintptr_t off = rva - e.rva;
			if (off > 0x4000)   // further than any one function: someone else's code
				return std::string();
			char buf[96];
			wsprintfA(buf, "%s+0x%x", e.name, static_cast<unsigned>(off));
			return buf;
		}

		// The process's threads but the watched one and this one. Not while anything is suspended.
		void RefreshOthers(std::vector<Other>& others)
		{
			for (Other& o : others)
				if (o.h)
					CloseHandle(o.h);
			others.clear();
			const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
			if (snap == INVALID_HANDLE_VALUE)
				return;
			const DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
			THREADENTRY32 te;
			te.dwSize = sizeof(te);
			if (Thread32First(snap, &te))
			{
				do
				{
					if (te.th32OwnerProcessID != pid || te.th32ThreadID == self || te.th32ThreadID == g_targetId)
						continue;
					Other o;
					o.id = te.th32ThreadID;
					o.h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, o.id);
					if (o.h)
						others.push_back(o);
				} while (others.size() < kMaxOthers && Thread32Next(snap, &te));
			}
			CloseHandle(snap);
		}

		// One look: where each thread that used the processor since the look
		// before is now. Suspended only for the one call that reads where it is.
		size_t LookAtOthers(std::vector<Other>& others, uintptr_t* ips, size_t max)
		{
			size_t n = 0;
			for (Other& o : others)
			{
				ULONG64 cycles = 0;
				if (!QueryThreadCycleTime(o.h, &cycles))
					continue;
				const bool ran = o.known && cycles != o.cycles;
				o.cycles = cycles;
				o.known = true;
				if (!ran || n >= max)
					continue;
				if (SuspendThread(o.h) == static_cast<DWORD>(-1))
					continue;
				CONTEXT ctx;
				ctx.ContextFlags = CONTEXT_CONTROL;
				uintptr_t ip = 0;
				if (GetThreadContext(o.h, &ctx))
				{
#ifdef _WIN64
					ip = static_cast<uintptr_t>(ctx.Rip);
#else
					ip = static_cast<uintptr_t>(ctx.Eip);
#endif
				}
				ResumeThread(o.h);
				g_suspensions.fetch_add(1);
				if (ip)
					ips[n++] = ip;
			}
			return n;
		}

		void Watch()
		{
			std::vector<uintptr_t> words(kStackWords);
			std::vector<Other> others;
			others.reserve(kMaxOthers);
			std::vector<uintptr_t> otherIps(kMaxOthers);
			long long othersAt = 0, othersBeat = 0;
			int sinceOthers = 0;
			std::vector<Module> modules;
			long long modulesAt = 0;
			// Sleep's steps are as coarse as the system timer (15.6 ms unless a
			// program asked for finer): a high-resolution timer waits kEveryMs
			// whatever that is (Windows 10 1803 and later; older: Sleep).
			HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
			while (g_run.load())
			{
				LARGE_INTEGER due;
				due.QuadPart = -static_cast<long long>(kEveryMs) * 10000;
				if (!timer || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) || WaitForSingleObject(timer, 100) == WAIT_FAILED)
					Sleep(kEveryMs);
				const long long now = Now();
				if (modulesAt == 0 || now - modulesAt > 5000 * g_qpcPerMs)
				{
					RefreshModules(modules);
					modulesAt = Now();
				}
				// A join loading: every tick, filed under the join's phase.
				if (g_joinOn.load(std::memory_order_acquire))
				{
					Sample js;
					uintptr_t jip = 0;
					const size_t jgot = Capture(g_target, g_stackLow, g_stackHigh, words.data(), words.size(), &jip);
					g_suspensions.fetch_add(1);
					if (jgot > 0)
					{
						js.frames[0] = jip;
						js.count = 1 + ScanGuarded(words.data(), jgot, &modules, js.frames + 1, kMaxFrames - 1);
						std::lock_guard<std::mutex> lock(g_lock);
						if (g_joinOn.load() && g_joinSamples.size() < kMaxJoinSamples)
						{
							try
							{
								g_joinSamples.push_back({ static_cast<int>(g_joinPhases.size()) - 1, js });
							}
							catch (...)
							{
							}
						}
					}
					continue;
				}
				// A play profile: every tick, filed under the frame under way.
				if (g_playOn.load(std::memory_order_acquire))
				{
					Sample ps;
					uintptr_t pip = 0;
					const uint32_t frame = g_playFrame.load(std::memory_order_relaxed);
					const size_t pgot = Capture(g_target, g_stackLow, g_stackHigh, words.data(), words.size(), &pip);
					g_suspensions.fetch_add(1);
					if (pgot > 0)
					{
						ps.frames[0] = pip;
						ps.count = 1 + ScanGuarded(words.data(), pgot, &modules, ps.frames + 1, kMaxFrames - 1);
						std::lock_guard<std::mutex> lock(g_lock);
						// A frame that ended while we looked: the sample is the next one's start, not this one's.
						if (g_playOn.load() && g_playSamples.size() < kMaxPlaySamples && g_playFrame.load() == frame)
						{
							try
							{
								g_playSamples.push_back({ frame, ps });
							}
							catch (...)
							{
							}
						}
					}
					continue;
				}
				// The thread list ahead of time, between hitches: listing every thread on
				// the PC takes tens of milliseconds, and a hitch is when samples count.
				const long long beatNow = g_beat.load();
				if ((othersAt == 0 || now - othersAt > 10000 * g_qpcPerMs) && (beatNow == 0 || now - beatNow < static_cast<long long>(kStartMs) * g_qpcPerMs))
				{
					RefreshOthers(others);
					othersAt = Now();
					othersBeat = 0;
					continue;
				}
				const long long beat = g_beat.load();
				if (beat == 0 || now - beat < static_cast<long long>(kStartMs) * g_qpcPerMs)
					continue;
				// A frame this old: what are the other threads doing? (The watched one may be waiting for one.)
				size_t otherGot = 0;
				bool looked = false;
				if (now - beat >= static_cast<long long>(kOthersStartMs) * g_qpcPerMs && ++sinceOthers >= kOthersEvery)
				{
					sinceOthers = 0;
					if (othersBeat != beat)
					{
						// The first look of a frame only notes how much each has run so far.
						for (Other& o : others)
							o.known = false;
						othersBeat = beat;
						LookAtOthers(others, otherIps.data(), otherIps.size());
					}
					else
					{
						otherGot = LookAtOthers(others, otherIps.data(), otherIps.size());
						looked = true;
					}
				}
				Sample s;
				uintptr_t ip = 0;
				const size_t got = Capture(g_target, g_stackLow, g_stackHigh, words.data(), words.size(), &ip);
				g_suspensions.fetch_add(1);
				// The thread runs again from here on.
				if (got > 0)
				{
					s.frames[0] = ip;
					s.count = 1 + ScanGuarded(words.data(), got, &modules, s.frames + 1, kMaxFrames - 1);
				}
				std::lock_guard<std::mutex> lock(g_lock);
				if (g_beat.load() != beat)
					continue;   // the frame ended while we looked: not this frame's
				if (got == 0 || g_current.size() >= kMaxSamples)
					++g_currentMissed;
				else
					g_current.push_back(s);
				if (looked)
				{
					++g_currentRounds;
					for (size_t i = 0; i < otherGot && g_currentOthers.size() < kMaxOtherSamples; ++i)
						g_currentOthers.push_back(otherIps[i]);
				}
			}
			if (timer)
				CloseHandle(timer);
			for (Other& o : others)
				if (o.h)
					CloseHandle(o.h);
		}
	}

	bool Start()
	{
		if (g_run.load())
			return true;
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		g_qpcPerMs = f.QuadPart / 1000 > 0 ? f.QuadPart / 1000 : 1;
		ULONG_PTR low = 0, high = 0;
		GetCurrentThreadStackLimits(&low, &high);
		if (!low || high <= low)
			return false;
		HANDLE self = nullptr;
		if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self,
			THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0))
			return false;
		{
			std::lock_guard<std::mutex> lock(g_lock);
			g_current.clear();
			g_last.clear();
			g_current.reserve(kMaxSamples);
			g_last.reserve(kMaxSamples);
			g_currentMissed = g_lastMissed = 0;
			g_currentOthers.clear();
			g_lastOthers.clear();
			g_currentOthers.reserve(kMaxOtherSamples);
			g_lastOthers.reserve(kMaxOtherSamples);
			g_currentRounds = g_lastRounds = 0;
		}
		g_target = self;
		g_targetId = GetCurrentThreadId();
		g_stackLow = low;
		g_stackHigh = high;
		g_beat = 0;
		g_suspensions = 0;
		g_run = true;
		g_watchdog = thread_util::SpawnHandle(L"Meowy hitch sampler", [] { Watch(); });
		if (!g_watchdog)
		{
			g_run = false;
			CloseHandle(g_target);
			g_target = nullptr;
			return false;
		}
		return true;
	}

	void Stop()
	{
		if (!g_run.exchange(false))
			return;
		if (g_watchdog)
		{
			// It sleeps kEveryMs at a time and never holds the watched thread:
			// this is a few milliseconds.
			WaitForSingleObject(g_watchdog, 2000);
			CloseHandle(g_watchdog);
			g_watchdog = nullptr;
		}
		if (g_target)
		{
			CloseHandle(g_target);
			g_target = nullptr;
		}
		g_beat = 0;
	}

	bool Running()
	{
		return g_run.load();
	}

	void Beat()
	{
		if (!g_run.load())
			return;
		std::lock_guard<std::mutex> lock(g_lock);
		g_last.swap(g_current);
		g_current.clear();
		g_lastMissed = g_currentMissed;
		g_currentMissed = 0;
		g_lastOthers.swap(g_currentOthers);
		g_currentOthers.clear();
		g_lastRounds = g_currentRounds;
		g_currentRounds = 0;
		const long long now = Now();
		if (g_playOn.load(std::memory_order_relaxed))
		{
			if (g_playLastBeat && g_playFrameMs.size() < kMaxPlayFrames)
				g_playFrameMs.push_back(static_cast<float>(static_cast<double>(now - g_playLastBeat) / static_cast<double>(g_qpcPerMs)));
			g_playLastBeat = now;
			g_playFrame.fetch_add(1, std::memory_order_relaxed);
		}
		g_beat = now;
	}

	void Idle()
	{
		if (!g_run.load())
			return;
		std::lock_guard<std::mutex> lock(g_lock);
		g_current.clear();
		g_currentMissed = 0;
		g_beat = 0;
	}

	void JoinBegin()
	{
		if (!g_run.load())
			return;
		std::lock_guard<std::mutex> lock(g_lock);
		try
		{
			g_joinSamples.clear();
			g_joinSamples.reserve(4096);
			g_joinPhases.clear();
			JoinPhaseAt first;
			first.label = "Connecting";
			first.at = first.lastLine = Now();
			g_joinPhases.push_back(first);
		}
		catch (...)
		{
			return;
		}
		g_joinStart = Now();
		g_joinOn = true;
	}

	void JoinPhase(const std::string& label, unsigned frames)
	{
		if (!g_joinOn.load())
			return;
		std::lock_guard<std::mutex> lock(g_lock);
		const long long now = Now();
		try
		{
			if (!g_joinPhases.empty())
			{
				JoinPhaseAt& last = g_joinPhases.back();
				last.frames += frames;
				if (last.label == label)
				{
					// One more line of the same phase (the next Workshop item).
					last.lineGapMs.push_back(static_cast<float>(static_cast<double>(now - last.lastLine) / static_cast<double>(g_qpcPerMs)));
					last.lineFrames.push_back(frames);
					last.lastLine = now;
					return;
				}
			}
			JoinPhaseAt next;
			next.label = label;
			next.at = next.lastLine = now;
			g_joinPhases.push_back(next);
		}
		catch (...)
		{
		}
	}

	bool Joining()
	{
		return g_joinOn.load();
	}

	bool PlayBegin()
	{
		if (!g_run.load() || g_joinOn.load())
			return false;
		std::lock_guard<std::mutex> lock(g_lock);
		try
		{
			g_playSamples.clear();
			g_playSamples.reserve(16384);
			g_playFrameMs.clear();
			g_playFrameMs.reserve(16384);
		}
		catch (...)
		{
			return false;
		}
		g_playFrame = 0;
		g_playLastBeat = 0;
		g_playStart = Now();
		g_playOn = true;
		return true;
	}

	bool Playing()
	{
		return g_playOn.load();
	}

	std::string PlayEnd()
	{
		if (!g_playOn.exchange(false))
			return std::string();
		std::lock_guard<std::mutex> lock(g_lock);
		const FrameStats st = Stats(g_playFrameMs);
		std::string out;
		char line[512];
		std::snprintf(line, sizeof(line), "play profile: %zu frames over %.1f s, %zu samples of the main thread (one every %u ms)\n",
			st.frames, static_cast<double>(Now() - g_playStart) / static_cast<double>(g_qpcPerMs) / 1000.0, g_playSamples.size(), kEveryMs);
		out += line;
		std::snprintf(line, sizeof(line), "frames: average %.2f ms (%.0f fps), median %.2f ms, 1%% low %.2f ms (%.0f fps); slow = %.2f ms or longer\n",
			st.averageMs, st.averageMs > 0 ? 1000.0 / st.averageMs : 0.0, st.medianMs, st.p99Ms, st.p99Ms > 0 ? 1000.0 / st.p99Ms : 0.0, st.slowMs);
		out += line;
		// Frame f (from 1) lasted g_playFrameMs[f - 1]; frame 0 and the frame under way have no length.
		std::vector<Sample> slow, normal;
		size_t slowFrames = 0;
		double slowTotal = 0;
		for (size_t f = 1; f <= g_playFrameMs.size(); ++f)
		{
			if (g_playFrameMs[f - 1] >= st.slowMs)
			{
				++slowFrames;
				slowTotal += g_playFrameMs[f - 1];
			}
		}
		for (const PlaySample& ps : g_playSamples)
		{
			if (ps.frame == 0 || ps.frame > g_playFrameMs.size())
				continue;
			(g_playFrameMs[ps.frame - 1] >= st.slowMs ? slow : normal).push_back(ps.s);
		}
		std::snprintf(line, sizeof(line), "slow frames: %zu (%.1f%%), %.0f ms in all, %zu samples; normal frames: %zu samples\n",
			slowFrames, st.frames ? 100.0 * static_cast<double>(slowFrames) / static_cast<double>(st.frames) : 0.0, slowTotal, slow.size(), normal.size());
		out += line;
		auto section = [&](const char* title, const std::vector<Sample>& samples) {
			if (samples.size() < 5)
				return;
			const Report r = Tally(samples, g_modules, LabelLocked);
			out += std::string(title) + "\n";
			auto list = [&](const char* head, const std::vector<Kind>& kinds, size_t most) {
				std::string text;
				for (size_t i = 0; i < kinds.size() && i < most; ++i)
				{
					std::snprintf(line, sizeof(line), "%s%s %u%%", i ? ", " : "", kinds[i].name.c_str(),
						static_cast<unsigned>(kinds[i].samples * 100 / (r.samples ? r.samples : 1)));
					text += line;
				}
				if (!text.empty())
					out += std::string("           ") + head + text + "\n";
			};
			list("doing: ", r.kinds, 8);
			list("running in: ", r.running, 8);
			list("in Windows: ", r.leaves, 5);
			std::string sites;
			for (size_t i = 0; i < r.spots.size() && i < 8; ++i)
			{
				std::snprintf(line, sizeof(line), "%s%s+0x%llx%s%s %u%%", i ? ", " : "", r.spots[i].module.c_str(),
					static_cast<unsigned long long>(r.spots[i].rva), r.spots[i].label.empty() ? "" : " ", r.spots[i].label.c_str(),
					static_cast<unsigned>(r.spots[i].samples * 100 / (r.samples ? r.samples : 1)));
				sites += line;
			}
			if (!sites.empty())
				out += "           at: " + sites + "\n";
		};
		section("  in the slow frames:", slow);
		section("  in the normal frames:", normal);
		g_playSamples.clear();
		g_playSamples.shrink_to_fit();
		g_playFrameMs.clear();
		g_playFrameMs.shrink_to_fit();
		return out;
	}

	std::string JoinEnd()
	{
		if (!g_joinOn.exchange(false))
			return std::string();
		std::lock_guard<std::mutex> lock(g_lock);
		const long long end = Now();
		std::string out;
		char line[512];
		std::snprintf(line, sizeof(line), "join profile: %zu samples of the main thread over %.1f s (one every %u ms)\n", g_joinSamples.size(),
			static_cast<double>(end - g_joinStart) / static_cast<double>(g_qpcPerMs) / 1000.0, kEveryMs);
		out += line;
		for (size_t p = 0; p < g_joinPhases.size(); ++p)
		{
			const long long from = g_joinPhases[p].at;
			const long long to = p + 1 < g_joinPhases.size() ? g_joinPhases[p + 1].at : end;
			std::vector<Sample> mine;
			for (const JoinSample& js : g_joinSamples)
				if (js.phase == static_cast<int>(p))
					mine.push_back(js.s);
			const double ms = static_cast<double>(to - from) / static_cast<double>(g_qpcPerMs);
			std::snprintf(line, sizeof(line), "%7.0f ms  %s  (%zu samples)\n", ms, g_joinPhases[p].label.c_str(), mine.size());
			out += line;
			out += JoinPacing(g_joinPhases[p].frames, ms, g_joinPhases[p].lineGapMs, g_joinPhases[p].lineFrames);
			if (mine.size() < 5)
				continue;
			const Report r = Tally(mine, g_modules, LabelLocked);
			auto list = [&](const char* head, const std::vector<Kind>& kinds, size_t most) {
				std::string text;
				for (size_t i = 0; i < kinds.size() && i < most; ++i)
				{
					std::snprintf(line, sizeof(line), "%s%s %u%%", i ? ", " : "", kinds[i].name.c_str(),
						static_cast<unsigned>(kinds[i].samples * 100 / (r.samples ? r.samples : 1)));
					text += line;
				}
				if (!text.empty())
					out += std::string("           ") + head + text + "\n";
			};
			list("doing: ", r.kinds, 6);
			list("running in: ", r.running, 6);
			list("in Windows: ", r.leaves, 4);
			std::string sites;
			for (size_t i = 0; i < r.spots.size() && i < 4; ++i)
			{
				std::snprintf(line, sizeof(line), "%s%s+0x%llx%s%s %u%%", i ? ", " : "", r.spots[i].module.c_str(),
					static_cast<unsigned long long>(r.spots[i].rva), r.spots[i].label.empty() ? "" : " ", r.spots[i].label.c_str(),
					static_cast<unsigned>(r.spots[i].samples * 100 / (r.samples ? r.samples : 1)));
				sites += line;
			}
			if (!sites.empty())
				out += "           at: " + sites + "\n";
		}
		g_joinSamples.clear();
		g_joinSamples.shrink_to_fit();
		g_joinPhases.clear();
		return out;
	}

	Report Last()
	{
		std::lock_guard<std::mutex> lock(g_lock);
		if (g_last.empty() && g_lastMissed == 0)
			return Report();
		Report r = Tally(g_last, g_modules, LabelLocked);
		r.missed = g_lastMissed;
		r.otherRounds = g_lastRounds;
		if (g_lastRounds > 0)
			r.others = TallyOthers(g_lastOthers, g_modules, LabelLocked);
		return r;
	}

	unsigned long long Suspensions()
	{
		return g_suspensions.load();
	}
}

#else

namespace hitch_sampler
{
	bool Start() { return false; }
	void Stop() {}
	bool Running() { return false; }
	void Beat() {}
	void Idle() {}
	void JoinBegin() {}
	void JoinPhase(const std::string&, unsigned) {}
	std::string JoinEnd() { return std::string(); }
	bool Joining() { return false; }
	bool PlayBegin() { return false; }
	std::string PlayEnd() { return std::string(); }
	bool Playing() { return false; }
	Report Last() { return Report(); }
	unsigned long long Suspensions() { return 0; }
}

#endif
