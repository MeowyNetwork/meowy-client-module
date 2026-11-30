#include "lua_profile.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <unordered_map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "GarrysMod/Lua/Interface.h"
#endif

namespace lua_profile
{
	namespace detail
	{
		std::string FileOf(const std::string& frame)
		{
			std::string f = frame;
			if (!f.empty() && (f[0] == '@' || f[0] == '='))
				f.erase(0, 1);
			// Drop ":line" at the end (a path itself may have a drive colon only at index 1).
			const size_t colon = f.rfind(':');
			if (colon != std::string::npos && colon > 1 && colon + 1 < f.size()
				&& f.find_first_not_of("0123456789", colon + 1) == std::string::npos)
				f.erase(colon);
			for (char& c : f)
				if (c == '\\')
					c = '/';
			return f;
		}

		std::string OwnerOf(const std::string& file)
		{
			auto firstTwo = [&](size_t from) {
				const size_t a = file.find('/', from);
				return a == std::string::npos ? file : file.substr(0, a);
			};
			if (file.compare(0, 7, "addons/") == 0)
				return firstTwo(7);
			if (file.compare(0, 10, "gamemodes/") == 0)
				return firstTwo(10);
			if (file.compare(0, 4, "lua/") == 0)
				return "lua";
			return file;
		}

		std::vector<Count> Top(const std::vector<Count>& all, size_t most)
		{
			std::vector<Count> out = all;
			std::sort(out.begin(), out.end(), [](const Count& a, const Count& b) {
				return a.samples != b.samples ? a.samples > b.samples : a.name < b.name;
			});
			if (out.size() > most)
				out.resize(most);
			return out;
		}
	}

#ifdef _WIN32
	namespace
	{
		using ProfileCb = void (*)(void* data, lua_State* L, int samples, int vmstate);
		using StartFn = void (*)(lua_State*, const char*, ProfileCb, void*);
		using StopFn = void (*)(lua_State*);
		using DumpFn = const char* (*)(lua_State*, const char*, int, size_t*);
#if defined(_WIN64)
		using GetFn = void* (*)(void*, unsigned char);
		using CloseFn = void (*)(void*, void*);
#else
		using GetFn = void* (__thiscall*)(void*, unsigned char);
		using CloseFn = void (__thiscall*)(void*, void*);
#endif

		StartFn g_start = nullptr;
		StopFn g_stop = nullptr;
		DumpFn g_dump = nullptr;
		using GcFn = int (*)(lua_State*, int, int);
		using LoadStringFn = int (*)(lua_State*, const char*);
		using PcallFn = int (*)(lua_State*, int, int, int);
		using TopFn = int (*)(lua_State*);
		using SetTopFn = void (*)(lua_State*, int);
		GcFn g_gc = nullptr;
		LoadStringFn g_loadString = nullptr;
		PcallFn g_pcall = nullptr;
		TopFn g_getTop = nullptr;
		SetTopFn g_setTop = nullptr;
		int g_tune = 0;                // SetTune's bits
		int g_tuned = 0;               // what was applied to g_state
		int g_oldPause = -1;
		constexpr int kGcSetPause = 6;  // LUA_GCSETPAUSE

		// Runs `code` in the state with its stack left as it was found.
		bool RunChunk(lua_State* L, const char* code)
		{
			if (!g_loadString || !g_pcall || !g_getTop || !g_setTop)
				return false;
			const int top = g_getTop(L);
			const bool ok = g_loadString(L, code) == 0 && g_pcall(L, 0, 0, 0) == 0;
			g_setTop(L, top);
			return ok;
		}
		void* g_shared = nullptr;      // ILuaShared (LUASHARED003)
		CloseFn g_closeOriginal = nullptr;
		bool g_closeWrapped = false;

		std::atomic<bool> g_armed{ false };
		lua_State* g_state = nullptr;  // the state being profiled (main thread)
		void* g_iface = nullptr;

		struct PhaseCounts
		{
			std::string label;
			uint32_t samples = 0;
			uint32_t vm[5] = {};       // interpreted, compiled, C, GC, JIT compiler
			// Per file at the top of the Lua stack: samples of Lua work (interpreted,
			// compiled, GC, JIT compiler), and samples in C. "In C" is ambiguous:
			// a C function the file called, or the game outside Lua altogether
			// (LuaJIT charges that to the next Lua function to run, typically the
			// hook dispatcher the engine calls each frame). So files are ranked by
			// their Lua work, with the C beside it.
			std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> files;
			// In game only (PlayBegin): the same, per function ("file:name", or
			// "file:line" where it was defined, for one without a name).
			std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> funcs;
		};
		bool g_play = false;               // PlayBegin's profile is running
		unsigned long long g_playStart = 0;
		std::vector<PhaseCounts> g_phases;
		std::string g_phase = "Connecting";
		constexpr size_t kMaxFiles = 5000;

		int VmIndex(int vmstate)
		{
			switch (vmstate)
			{
			case 'N': return 1;
			case 'C': return 2;
			case 'G': return 3;
			case 'J': return 4;
			default: return 0;   // 'I'
			}
		}

		// On the main thread, from inside the VM (LuaJIT calls it at a safe point).
		void OnSample(void*, lua_State* L, int samples, int vmstate)
		{
			try
			{
				if (g_phases.empty() || g_phases.back().label != g_phase)
				{
					g_phases.emplace_back();
					g_phases.back().label = g_phase;
				}
				PhaseCounts& p = g_phases.back();
				// A burst of ticks the VM wasn't there for (seen once: 431,035 at a
				// state's first sample, the time since the game started) isn't Lua.
				if (samples > 1000)
					return;
				const uint32_t n = samples > 0 ? static_cast<uint32_t>(samples) : 1;
				p.samples += n;
				p.vm[VmIndex(vmstate)] += n;
				size_t len = 0;
				const char* top = g_dump ? g_dump(L, "pl", 1, &len) : nullptr;
				const std::string file = top && len ? detail::FileOf(std::string(top, len)) : std::string("(no Lua frame)");
				auto it = p.files.find(file);
				if (it == p.files.end() && p.files.size() < kMaxFiles)
					it = p.files.emplace(file, std::make_pair(0u, 0u)).first;
				if (it != p.files.end())
					(vmstate == 'C' ? it->second.second : it->second.first) += n;
				if (g_play)
				{
					len = 0;
					const char* fn = g_dump ? g_dump(L, "pF", 1, &len) : nullptr;
					const std::string name = fn && len ? std::string(fn, len) : std::string("(no Lua frame)");
					auto f = p.funcs.find(name);
					if (f == p.funcs.end() && p.funcs.size() < kMaxFiles)
						f = p.funcs.emplace(name, std::make_pair(0u, 0u)).first;
					if (f != p.funcs.end())
						(vmstate == 'C' ? f->second.second : f->second.first) += n;
				}
			}
			catch (...)
			{
			}
		}

		bool g_profiling = false;      // this join is profiled (the profiler runs on g_state)

		void StopLocked()
		{
			if (g_state && g_stop && g_profiling)
				g_stop(g_state);
			g_state = nullptr;
			g_iface = nullptr;
			g_tuned = 0;   // a state that's gone takes its settings with it
		}

		// lua_shared's CloseLuaInterface: the profiler stops before the state it samples goes.
#if defined(_WIN64)
		void CloseHook(void* self, void* iface)
#else
		void __fastcall CloseHook(void* self, void*, void* iface)
#endif
		{
			if (iface && iface == g_iface)
				StopLocked();
			g_closeOriginal(self, iface);
		}

		bool Resolve()
		{
			if (g_shared)
				return true;
			const HMODULE shared = GetModuleHandleW(L"lua_shared.dll");
			if (!shared)
				return false;
			g_start = reinterpret_cast<StartFn>(GetProcAddress(shared, "luaJIT_profile_start"));
			g_stop = reinterpret_cast<StopFn>(GetProcAddress(shared, "luaJIT_profile_stop"));
			g_dump = reinterpret_cast<DumpFn>(GetProcAddress(shared, "luaJIT_profile_dumpstack"));
			g_gc = reinterpret_cast<GcFn>(GetProcAddress(shared, "lua_gc"));
			g_loadString = reinterpret_cast<LoadStringFn>(GetProcAddress(shared, "luaL_loadstring"));
			g_pcall = reinterpret_cast<PcallFn>(GetProcAddress(shared, "lua_pcall"));
			g_getTop = reinterpret_cast<TopFn>(GetProcAddress(shared, "lua_gettop"));
			g_setTop = reinterpret_cast<SetTopFn>(GetProcAddress(shared, "lua_settop"));
			using CreateFn = void* (*)(const char*, int*);
			const auto create = reinterpret_cast<CreateFn>(GetProcAddress(shared, "CreateInterface"));
			if (!g_start || !g_stop || !g_dump || !create)
				return false;
			g_shared = create("LUASHARED003", nullptr);
			return g_shared != nullptr;
		}

		// ILuaShared: destructor, Init, Shutdown, DumpStats, CreateLuaInterface, CloseLuaInterface, GetLuaInterface.
		bool WrapClose()
		{
			if (g_closeWrapped)
				return true;
			void** vtable = *static_cast<void***>(g_shared);
			DWORD old = 0;
			if (!VirtualProtect(&vtable[5], sizeof(void*), PAGE_READWRITE, &old))
				return false;
			g_closeOriginal = reinterpret_cast<CloseFn>(vtable[5]);
			vtable[5] = reinterpret_cast<void*>(&CloseHook);
			VirtualProtect(&vtable[5], sizeof(void*), old, &old);
			g_closeWrapped = true;
			return true;
		}
	}

	void Begin(bool profile)
	{
		StopLocked();
		g_play = false;   // a play profile still running ends with the server
		g_phases.clear();
		g_phase = "Connecting";
		g_profiling = profile;
		if (!profile && !g_tune)
			return;
		if (!Resolve() || !WrapClose())
			return;
		g_armed = true;
	}

	void Phase(const std::string& label)
	{
		g_phase = label;
	}

	void SetTune(int bits)
	{
		g_tune = bits & 3;
	}

	void Poke()
	{
		if (!g_armed.load(std::memory_order_relaxed))
			return;
		void** vtable = *static_cast<void***>(g_shared);
		void* iface = reinterpret_cast<GetFn>(vtable[6])(g_shared, 0);
		if (!iface)
			return;
		lua_State* state = *reinterpret_cast<lua_State**>(static_cast<char*>(iface) + sizeof(void*));
		// Set up yet? Every GMod state's luabase points back at its interface
		// once it is (as module.cpp checks it too).
		if (!state || reinterpret_cast<void*>(state->luabase) != iface)
			return;
		g_armed = false;
		g_iface = iface;
		g_state = state;
		if (g_profiling)
			g_start(state, "fi1", &OnSample, nullptr);
		g_tuned = 0;
#if defined(_WIN64)
		// 64-bit only: the longer pause lets the heap grow to ~4x what's live
		// before a cycle, and a 32-bit client has far less room for that.
		if ((g_tune & 1) && g_gc)
#else
		if (false)
#endif
		{
			g_oldPause = g_gc(state, kGcSetPause, 400);
			g_tuned |= 1;
		}
		if ((g_tune & 2) && RunChunk(state, "jit.opt.start('hotloop=300', 'hotexit=60')"))
			g_tuned |= 2;
	}

	std::string End()
	{
		g_armed = false;
		const bool ran = g_profiling && (g_state != nullptr || !g_phases.empty());
		// The tuning back to the defaults, while the state is still there.
		std::string tuneLine;
		if (g_tuned)
		{
			if (g_state && (g_tuned & 1) && g_gc && g_oldPause > 0)
				g_gc(g_state, kGcSetPause, g_oldPause);
			if (g_state && (g_tuned & 2))
				RunChunk(g_state, "jit.opt.start('hotloop=56', 'hotexit=10')");
			char t[200];
			std::snprintf(t, sizeof(t), "  tuned for the join:%s%s\n", (g_tuned & 1) ? " GC pause 400" : "", (g_tuned & 2) ? " JIT hotloop=300 hotexit=60" : "");
			tuneLine = t;
			g_tuned = 0;
		}
		g_profiling = ran;   // StopLocked stops the profiler only if it ran
		StopLocked();
		if (!ran)
			return std::string();
		std::string out;
		char line[600];
		std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> files, owners;
		uint32_t total = 0, vm[5] = {};
		out += "\nclient Lua by file (LuaJIT's profiler, one sample per ms; \"Lua\" is Lua work: interpreted, compiled, GC, JIT;\n"
			"\"C\" is a C function the file called or the game outside Lua, charged to the next Lua to run)\n";
		out += tuneLine;
		auto row = [&](const detail::Count& c) {
			std::snprintf(line, sizeof(line), "      %5u ms Lua  %5u ms C  %s\n", c.samples, c.c, c.name.c_str());
			out += line;
		};
		for (const PhaseCounts& p : g_phases)
		{
			total += p.samples;
			for (int i = 0; i < 5; ++i)
				vm[i] += p.vm[i];
			std::vector<detail::Count> all;
			for (const auto& f : p.files)
			{
				all.push_back({ f.first, f.second.first, f.second.second });
				auto& a = files[f.first];
				a.first += f.second.first;
				a.second += f.second.second;
				auto& o = owners[detail::OwnerOf(f.first)];
				o.first += f.second.first;
				o.second += f.second.second;
			}
			const uint32_t lua = p.samples - p.vm[2];
			std::snprintf(line, sizeof(line), "  %s: %u ms of Lua work (interpreted %u, compiled %u, GC %u, JIT compiler %u) and %u ms in C\n",
				p.label.c_str(), lua, p.vm[0], p.vm[1], p.vm[3], p.vm[4], p.vm[2]);
			out += line;
			for (const detail::Count& c : detail::Top(all, 8))
				row(c);
		}
		std::vector<detail::Count> byOwner, byFile;
		for (const auto& o : owners)
			byOwner.push_back({ o.first, o.second.first, o.second.second });
		for (const auto& f : files)
			byFile.push_back({ f.first, f.second.first, f.second.second });
		std::snprintf(line, sizeof(line), "  whole join: %u ms of Lua work (GC %u, JIT compiler %u) and %u ms in C; by addon or gamemode:\n",
			total - vm[2], vm[3], vm[4], vm[2]);
		out += line;
		for (const detail::Count& c : detail::Top(byOwner, 15))
			row(c);
		out += "  the files with the most Lua work:\n";
		for (const detail::Count& c : detail::Top(byFile, 20))
			row(c);
		g_phases.clear();
		return out;
	}

	bool PlayBegin()
	{
		if (g_armed || g_play || (g_profiling && g_state))
			return false;   // a join is being profiled
		if (!Resolve() || !WrapClose())
			return false;
		void** vtable = *static_cast<void***>(g_shared);
		void* iface = reinterpret_cast<GetFn>(vtable[6])(g_shared, 0);
		if (!iface)
			return false;
		lua_State* state = *reinterpret_cast<lua_State**>(static_cast<char*>(iface) + sizeof(void*));
		if (!state || reinterpret_cast<void*>(state->luabase) != iface)
			return false;
		g_phases.clear();
		g_phase = "In game";
		g_iface = iface;
		g_state = state;
		g_profiling = true;
		g_play = true;
		g_playStart = GetTickCount64();
		g_start(state, "fi1", &OnSample, nullptr);
		return true;
	}

	std::string PlayEnd()
	{
		if (!g_play)
			return std::string();
		g_play = false;
		const double seconds = (GetTickCount64() - g_playStart) / 1000.0;
		StopLocked();   // stops the profiler if the state is still there
		g_profiling = false;
		std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> files, owners, funcs;
		uint32_t total = 0, vm[5] = {};
		for (const PhaseCounts& p : g_phases)
		{
			total += p.samples;
			for (int i = 0; i < 5; ++i)
				vm[i] += p.vm[i];
			for (const auto& f : p.files)
			{
				auto& a = files[f.first];
				a.first += f.second.first;
				a.second += f.second.second;
				auto& o = owners[detail::OwnerOf(f.first)];
				o.first += f.second.first;
				o.second += f.second.second;
			}
			for (const auto& f : p.funcs)
			{
				auto& a = funcs[f.first];
				a.first += f.second.first;
				a.second += f.second.second;
			}
		}
		g_phases.clear();
		std::string out;
		char line[700];
		const double perSecond = seconds > 0 ? (total - vm[2]) / seconds : 0;
		std::snprintf(line, sizeof(line),
			"\nclient Lua in game (LuaJIT's profiler, one sample per ms, %.0f s): %u ms of Lua work (%.0f ms a second;\n"
			"  interpreted %u, compiled %u, GC %u, JIT compiler %u) and %u ms in C (a C function Lua called, or the game\n"
			"  outside Lua, charged to the next Lua to run)\n",
			seconds, total - vm[2], perSecond, vm[0], vm[1], vm[3], vm[4], vm[2]);
		out += line;
		auto rows = [&](const char* title, const std::unordered_map<std::string, std::pair<uint32_t, uint32_t>>& m, size_t most) {
			std::vector<detail::Count> all;
			for (const auto& f : m)
				all.push_back({ f.first, f.second.first, f.second.second });
			out += title;
			for (const detail::Count& c : detail::Top(all, most))
			{
				std::snprintf(line, sizeof(line), "      %5u ms Lua  %5u ms C  %s\n", c.samples, c.c, c.name.c_str());
				out += line;
			}
		};
		rows("  by addon or gamemode:\n", owners, 15);
		rows("  the files with the most Lua work:\n", files, 20);
		rows("  the functions with the most Lua work (where the sample was running):\n", funcs, 25);
		return out;
	}
#else
	void Begin(bool) {}
	void SetTune(int) {}
	void Phase(const std::string&) {}
	std::string End() { return std::string(); }
	void Poke() {}
	bool PlayBegin() { return false; }
	std::string PlayEnd() { return std::string(); }
#endif
}
