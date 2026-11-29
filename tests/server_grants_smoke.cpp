// server_grants_smoke: the rules behind a player's per-server grants
// (src/server_grants.h), without the game.
//   server_grants_smoke
#include "../src/server_grants.h"

#include <cstdio>
#include <string>

using namespace server_grants;

static int g_failed = 0;
static void Check(bool ok, const char* what)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		++g_failed;
}

int main()
{
	const long long day = 24 * 60 * 60;
	const long long now = 1800000000;
	const std::string a = "45.10.1.7:27015", b = "45.10.1.7:27016";

	// Addresses: only "a.b.c.d:port".
	Check(ValidAddress(a), "address: plain");
	Check(ValidAddress("1.2.3.4:1") && ValidAddress("255.255.255.255:65535"), "address: the edges");
	Check(!ValidAddress("45.10.1.7"), "address: no port");
	Check(!ValidAddress("45.10.1.256:27015") && !ValidAddress("45.10.1.7:65536") && !ValidAddress("45.10.1.7:0"), "address: out of range");
	Check(!ValidAddress("45.10.01.7:27015") && !ValidAddress("45.10.1.7:027015"), "address: leading zeros");
	Check(!ValidAddress("45.10.1.7:27015 ") && !ValidAddress("45.10.1.7:27015\t") && !ValidAddress("a.b.c.d:1"), "address: nothing else in it");
	Check(!ValidAddress("loopback") && !ValidAddress("") && !ValidAddress("45.10.1.7:27015:1"), "address: not one");

	// Names.
	Cap cap;
	State state;
	Check(CapOf("discord", &cap) && cap == Cap::Discord && CapOf("notify", &cap) && cap == Cap::Notify
		&& CapOf("timeline", &cap) && cap == Cap::Timeline, "caps: the three names");
	Check(!CapOf("restart", &cap) && !CapOf("hardware", &cap) && !CapOf("Discord", &cap) && !CapOf("", &cap), "caps: nothing else");
	Check(StateOf("granted", &state) && state == State::Granted && StateOf("denied", &state) && state == State::Denied, "states: names");
	Check(std::string(Name(Cap::Notify)) == "notify" && std::string(Name(State::Denied)) == "denied", "names: back to text");

	// Nothing is allowed until the player says so.
	Store s;
	Check(Get(s, a, Cap::Discord, now) == State::None, "empty: none");
	Check(Set(s, a, Cap::Discord, State::Granted, now), "set: a grant");
	Check(Get(s, a, Cap::Discord, now) == State::Granted, "get: granted");
	Check(Get(s, a, Cap::Notify, now) == State::None, "get: one capability doesn't grant another");
	Check(Get(s, b, Cap::Discord, now) == State::None, "get: another port is another server");
	Check(!Set(s, "not an address", Cap::Discord, State::Granted, now) && s.entries.size() == 1, "set: a bad address is refused");
	Check(Set(s, a, Cap::Notify, State::Denied, now) && Get(s, a, Cap::Notify, now) == State::Denied, "set: never");
	Check(Get(s, a, Cap::Discord, now) == State::Granted, "set: the other answer stays");

	// The file's text, and back.
	std::string text = Serialize(s);
	Check(text == "45.10.1.7:27015\t1800000000\tdiscord=granted,notify=denied\n", "serialize: one line");
	Store back = Parse(text);
	Check(back.entries.size() == 1 && Get(back, a, Cap::Discord, now) == State::Granted && Get(back, a, Cap::Notify, now) == State::Denied
		&& Get(back, a, Cap::Timeline, now) == State::None, "parse: the same answers");
	Check(Serialize(back) == text, "parse: round trip");

	// Hostile or damaged text never grants anything it doesn't say.
	Check(Parse("").entries.empty() && Parse("\n\n").entries.empty(), "parse: empty");
	Check(Parse("45.10.1.7:27015\t1800000000\thardware=granted,discord=maybe\n").entries.empty(), "parse: unknown capability or state: nothing");
	Check(Parse("45.10.1.7:27015\tsoon\tdiscord=granted\n").entries.empty(), "parse: a time that isn't a number");
	Check(Parse("45.10.1.7:27015 \t1\tdiscord=granted\n").entries.empty(), "parse: an address with more in it");
	Check(Parse("45.10.1.7:27015\t1800000000\n").entries.empty() && Parse("discord=granted\n").entries.empty(), "parse: missing fields");
	Store twice = Parse("45.10.1.7:27015\t1800000000\tdiscord=denied\n45.10.1.7:27015\t1800000000\tdiscord=granted\n");
	Check(twice.entries.size() == 1 && Get(twice, a, Cap::Discord, now) == State::Denied, "parse: an address counts once, its first line");
	Store crlf = Parse("45.10.1.7:27015\t1800000000\ttimeline=granted\r\n");
	Check(Get(crlf, a, Cap::Timeline, now) == State::Granted, "parse: CRLF");
	std::string big;
	for (size_t i = 0; i < 300; ++i)
		big += "10.0." + std::to_string(i / 250) + "." + std::to_string(i % 250 + 1) + ":27015\t1800000000\tdiscord=granted\n";
	Check(Parse(big).entries.size() == kMaxServers, "parse: at most kMaxServers");
	Check(Parse(std::string(kMaxText + 1, 'x')).entries.empty(), "parse: over the size limit: nothing");

	// Unused for 90 days: gone. Used within a day: not rewritten.
	Check(Get(s, a, Cap::Discord, now + 90 * day) == State::Granted, "age: still there at 90 days");
	Check(Get(s, a, Cap::Discord, now + 90 * day + 1) == State::None, "age: gone after");
	Check(Get(s, a, Cap::Notify, now + 91 * day) == State::None, "age: a 'never' runs out too");
	Check(!Touch(s, a, now + day - 1), "touch: not within a day");
	Check(Touch(s, a, now + 30 * day), "touch: a day or more later");
	Check(Get(s, a, Cap::Discord, now + 119 * day) == State::Granted, "touch: counted from the last use");
	Check(!Touch(s, b, now) && !Touch(s, a, now + 400 * day), "touch: not for an unknown or run-out server");

	// An answer given after the old ones ran out starts clean.
	Store old;
	Set(old, a, Cap::Discord, State::Granted, now);
	Set(old, a, Cap::Timeline, State::Granted, now);
	Set(old, a, Cap::Notify, State::Granted, now + 200 * day);
	Check(Get(old, a, Cap::Notify, now + 200 * day) == State::Granted && Get(old, a, Cap::Discord, now + 200 * day) == State::None
		&& Get(old, a, Cap::Timeline, now + 200 * day) == State::None, "set: run-out grants don't come back with a new answer");

	// Forgetting, and pruning.
	Check(Set(s, a, Cap::Discord, State::None, now + 30 * day) && Get(s, a, Cap::Discord, now + 30 * day) == State::None, "forget: one capability");
	Check(s.entries.size() == 1, "forget: the server stays while it has another answer");
	Check(Set(s, a, Cap::Notify, State::None, now + 30 * day) && s.entries.empty(), "forget: the last answer removes the server");
	Check(Set(s, b, Cap::Timeline, State::None, now) && s.entries.empty(), "forget: an unknown server adds nothing");
	Store p;
	Set(p, a, Cap::Discord, State::Granted, now);
	Set(p, b, Cap::Discord, State::Granted, now + 80 * day);
	Check(!Prune(p, now + 85 * day) && p.entries.size() == 2, "prune: nothing run out");
	Check(Prune(p, now + 100 * day) && p.entries.size() == 1 && p.entries[0].address == b, "prune: the run-out one goes");

	// Full: the server used longest ago makes room.
	Store full;
	for (size_t i = 0; i < kMaxServers; ++i)
		Set(full, "10.0." + std::to_string(i / 250) + "." + std::to_string(i % 250 + 1) + ":27015", Cap::Discord, State::Granted, now + static_cast<long long>(i));
	Check(full.entries.size() == kMaxServers, "full: at the limit");
	Check(Set(full, a, Cap::Discord, State::Granted, now + 1000) && full.entries.size() == kMaxServers, "full: a new one still fits");
	Check(Get(full, "10.0.0.1:27015", Cap::Discord, now + 1000) == State::None && Get(full, "10.0.0.2:27015", Cap::Discord, now + 1000) == State::Granted,
		"full: the one used longest ago went");
	Check(Get(full, a, Cap::Discord, now + 1000) == State::Granted, "full: the new one is there");

	std::printf(g_failed == 0 ? "server_grants_smoke: all passed\n" : "server_grants_smoke: %d FAILED\n", g_failed);
	return g_failed == 0 ? 0 : 1;
}
