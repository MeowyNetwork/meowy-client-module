#pragma once

// What a player has allowed a server other than Meowy Network's to do with the
// pack (the open server SDK, docs/SERVERS.md).
//
// A grant belongs to a server's "a.b.c.d:port" as the engine reports it
// (server_gate.h), which a server's Lua can't change, and to one capability:
// "discord", "notify" or "timeline". Restart-rejoin (meowy.ExpectRestart)
// needs none and isn't here.
//
// A server's Lua asks with meowy.Request; nothing is allowed by that. The
// player answers in the pack's own UI (the menu state), and the answer is
// kept in server_grants.txt in the pack's own folder: not a convar, because
// any server's Lua can read convars and the list names other servers the
// player trusts.
//
// A grant not used for kUnusedDays is dropped: an address can change hands.
// "Never" (denied) is kept for as long: the next owner may ask once more.
//
// This file is the rules and the text format only (no game, no globals), so
// tests/server_grants_smoke.cpp covers all of it. module.cpp holds the one
// store and the requests of this game start.

#include <string>
#include <vector>

namespace server_grants
{
	enum class Cap { Discord = 0, Notify = 1, Timeline = 2 };
	constexpr int kCaps = 3;
	enum class State { None = 0, Granted = 1, Denied = 2 };

	constexpr int kUnusedDays = 90;
	constexpr size_t kMaxServers = 200;
	constexpr size_t kMaxText = 64 * 1024;

	// "discord" | "notify" | "timeline"; nullptr for anything else.
	const char* Name(Cap cap);
	bool CapOf(const std::string& name, Cap* out);
	// "none" | "granted" | "denied".
	const char* Name(State state);
	bool StateOf(const std::string& name, State* out);

	struct Entry
	{
		std::string address;          // "a.b.c.d:port"
		State caps[kCaps] = { State::None, State::None, State::None };
		long long used = 0;           // unix seconds: set or last used
	};

	struct Store
	{
		std::vector<Entry> entries;   // newest first
	};

	// "a.b.c.d:port" with each part in range and nothing else.
	bool ValidAddress(const std::string& address);

	// The file's text -> a store. Lines that aren't an entry are skipped, an
	// address counts once (its first line), at most kMaxServers are taken, and
	// text over kMaxText is refused whole (an empty store).
	Store Parse(const std::string& text);
	// A store -> the file's text. Entries with nothing set are left out.
	std::string Serialize(const Store& store);

	// What `address` may do, as of `now`: a grant or a "never" older than
	// kUnusedDays counts as None.
	State Get(const Store& store, const std::string& address, Cap cap, long long now);

	// Sets one answer (None forgets it). False for a bad address. A new server
	// when the store is full pushes out the one used longest ago.
	bool Set(Store& store, const std::string& address, Cap cap, State state, long long now);

	// A grant was used: its "last used" moves to `now`. Returns whether the
	// store changed enough to be worth writing (at most once a day per server).
	bool Touch(Store& store, const std::string& address, long long now);

	// Drops entries with nothing set or unused for kUnusedDays. Returns whether any went.
	bool Prune(Store& store, long long now);
}
