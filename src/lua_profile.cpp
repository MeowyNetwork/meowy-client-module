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
		};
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
			}
			catch (...)
			{
			}
		}

		void StopLocked()
		{
			if (g_state && g_stop)
				g_stop(g_state);
			g_state = nullptr;
			g_iface = nullptr;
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

	void Begin()
	{
		StopLocked();
		g_phases.clear();
		g_phase = "Connecting";
		if (!Resolve() || !WrapClose())
			return;
		g_armed = true;
	}

	void Phase(const std::string& label)
	{
		g_phase = label;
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
		g_start(state, "fi1", &OnSample, nullptr);
	}

	std::string End()
	{
		g_armed = false;
		const bool ran = g_state != nullptr || !g_phases.empty();
		StopLocked();
		if (!ran)
			return std::string();
		std::string out;
		char line[600];
		std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> files, owners;
		uint32_t total = 0, vm[5] = {};
		out += "\nclient Lua by file (LuaJIT's profiler, one sample per ms; \"Lua\" is Lua work: interpreted, compiled, GC, JIT;\n"
			"\"C\" is a C function the file called or the game outside Lua, charged to the next Lua to run)\n";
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
#else
	void Begin() {}
	void Phase(const std::string&) {}
	std::string End() { return std::string(); }
	void Poke() {}
#endif
}
