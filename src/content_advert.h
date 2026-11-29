#pragma once

// Content platform (docs/CONTENT_PLATFORM.md): a server's content advert, read
// before a join. A server that publishes one has a `meowy_content` convar with
// FCVAR_NOTIFY, so it's in the server's A2S_RULES answer:
//   "1;ws=<id>,<id>,~<id>"   (the Workshop items its join will ask for)
// This side only reads that one rule's value, on a worker thread, from public
// IPv4 servers (server_rep::IsPublicAddress); the menu Lua parses and checks it
// (content_logic.lua) and decides what to download.

#include <string>
#include <utility>
#include <vector>

namespace content_advert
{
	constexpr const char* kRule = "meowy_content";
	constexpr size_t kMaxValue = 4096;   // bytes of the value kept; longer is no advert
	constexpr int kMaxInFlight = 4;

	// Asks "a.b.c.d:port". False when not asked: not a public address, already
	// being asked, or too many in flight.
	bool Ask(const std::string& address);

	struct Answer
	{
		std::string address;
		bool answered = false;   // the server replied to the rules query at all
		bool found = false;      // ... and had a usable `meowy_content`
		std::string value;
	};
	// The answers that arrived since the last call.
	std::vector<Answer> Take();

	// One line for a status command.
	std::string Describe();

	// Every rule of a server's A2S_RULES answer (its FCVAR_NOTIFY convars:
	// sbox_noclip, sv_allowcslua, ...), for Find servers' details. The same
	// query on its own worker thread and its own queue, so an advert's Take
	// never takes a rules answer. Public IPv4 servers only, as above.
	constexpr size_t kMaxRules = 256, kMaxRuleName = 64, kMaxRuleValue = 256;
	constexpr int kMaxRulesInFlight = 2;
	using RuleList = std::vector<std::pair<std::string, std::string>>;
	struct RulesAnswer
	{
		std::string address;
		bool answered = false;
		RuleList rules;
	};
	bool AskRules(const std::string& address);
	std::vector<RulesAnswer> TakeRules();

	namespace detail
	{
		// The name and value pairs of an A2S_RULES reply, in its order: at most
		// kMaxRules; a rule with an empty or too long name, a too long value, or
		// anything but printable ASCII in either is left out. A reply cut short
		// gives the pairs before the cut; anything else malformed gives none.
		RuleList Rules(const std::string& reply);

		// `rule`'s value in an A2S_RULES reply ("\xFF\xFF\xFF\xFF" 'E', a 16-bit
		// count, then name\0value\0 pairs). Only printable ASCII of at most
		// kMaxValue bytes counts. False when absent, malformed or unusable.
		bool RuleValue(const std::string& reply, const char* rule, std::string& value);
	}
}
