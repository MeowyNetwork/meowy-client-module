#pragma once

// A join's client Lua, by file (with the join profile: the hitch sampler on).
//
// The join profile (2026-11-30) puts 2.2-3.2 s in "Starting Lua" and 2-3 s in
// "Lua Started!" on every join, mostly in lua_shared: the server's client
// Lua running. Which files is a question only the Lua VM can answer, so this
// uses LuaJIT's own sampling profiler (luaJIT_profile_start, exported by
// lua_shared.dll) on the client state, every 1 ms, function by function. Each
// sample notes the file at the top of the Lua stack and what the VM was doing
// (interpreting, running compiled code, in C, collecting garbage, compiling).
//
// The client state is created and set up inside one long frame, so it can't be
// found from the menu in time. During a profiled join, the file hooks
// (file_probes) call Poke on each open on the main thread: the first time the
// client state exists and is set up (lua_shared's GetLuaInterface(CLIENT),
// checked as everywhere else: its lua_State points back at it), the profiler
// starts on it. It stops when the join ends (End), and before lua_shared closes
// that state (its CloseLuaInterface is wrapped, from the first JoinBegin on),
// so it never outlives the state it samples. Nothing in the game is changed.

#include <cstdint>
#include <string>
#include <vector>

namespace lua_profile
{
	// Main thread. Begin arms it for the join (`profile`: the profiler runs,
	// else only the tuning below, if it's on); Phase files later samples under
	// that phase; End stops it, puts the tuning back, and gives the text for
	// join_profile.txt ("" when it wasn't profiled).
	void Begin(bool profile);
	void Phase(const std::string& label);
	std::string End();
	// From the file hooks on the main thread while a join loads: starts the
	// profiler the first time the client state is there. Cheap when not armed.
	void Poke();

	// Join tuning (meowy_join_lua_tune, off by default): while the server's
	// start-up Lua runs, bit 1 raises the client state's GC pause (lua_gc
	// SETPAUSE 400, from the default 200: fewer collection cycles while the heap
	// grows; 64-bit only), bit 2 raises LuaJIT's hot thresholds (jit.opt
	// hotloop=300, hotexit=60, from 56 and 10: fewer traces compiled for code
	// that runs once). Applied at the client state's first file (Poke), whether
	// or not the join is profiled; put back in game (End), if the state is still
	// there. Measured on the dev server (6 pairs of joins, 2026-11-30): in game
	// after 14.8 s instead of 17.0 s on average, "Lua Started!" 2.0 s instead of
	// 3.5 s every time. Main thread.
	void SetTune(int bits);

	// In game (meowy_play_profile): the same profiler on the client state while a
	// server is played, so the Lua share of every frame can be put on an addon, a
	// file and a function (the function at the top of the Lua stack: a hook's own
	// function, mostly, since hooks are where a frame's Lua starts). PlayBegin:
	// false when there is no client state or a join is being profiled. PlayEnd:
	// the text for play_profile.txt ("" when it didn't run). Main thread.
	bool PlayBegin();
	std::string PlayEnd();

	namespace detail
	{
		// "@addons/x/lua/a.lua:12" -> "addons/x/lua/a.lua" (the chunk name, without
		// the leading @ and the line). "[C]" and other non-files stay as they are.
		std::string FileOf(const std::string& frame);
		// What a file belongs to: "addons/x", "gamemodes/darkrp", "lua" (base game
		// or a Workshop item's lua folder), or the file itself when it's none of those.
		std::string OwnerOf(const std::string& file);
		struct Count
		{
			std::string name;
			uint32_t samples = 0;   // Lua work
			uint32_t c = 0;         // in C (not ranked on)
		};
		// The `most` with the most Lua work, biggest first, then by name.
		std::vector<Count> Top(const std::vector<Count>& all, size_t most);
	}
}
