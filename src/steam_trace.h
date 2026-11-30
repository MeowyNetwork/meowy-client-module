#pragma once

// steam_trace: which Steam Workshop calls a join makes, and when (with the join
// profile: the hitch sampler on). Diagnostic only.
//
// Why: the join profile shows "Workshop items" taking ~25-35 ms per item on
// every join with every item already installed, whatever the frame rate, and
// Steam's own workshop log shows only one request leaving the PC (one batch of
// details for all items). Something per item waits on the Steam client; this
// says what.
//
// How (64-bit only): the game's ISteamUGC (SteamInternal_FindOrCreateUserInterface,
// STEAMUGC_INTERFACE_VERSION021, the object client.dll uses too) is pointed at a
// copy of its call table, each entry a small stub that notes the call's slot and
// time in a ring, then jumps to Steam's own entry with every argument as it
// came. Only that object's table pointer changes; nothing in steamclient64.dll
// does. It's put in at the first profiled join and stays for the game's run, but
// notes only while a join is profiled. Slots are numbers; tests/steam_slots.py
// maps them to names from steam_api64.dll's flat exports.

#include <string>

namespace steam_trace
{
	// Main thread. Begin (with the join profile) puts the copy in if it isn't yet
	// and starts noting; Phase files later calls under that phase; End stops and
	// gives the text for join_profile.txt ("" when nothing was traced).
	void Begin();
	void Phase(const std::string& label);
	std::string End();
}
