#include "server_grants.h"

#include <algorithm>
#include <cstdlib>

namespace server_grants
{
	namespace
	{
		const char* const kCapNames[kCaps] = { "discord", "notify", "timeline" };
		const char* const kStateNames[3] = { "none", "granted", "denied" };
		constexpr long long kDay = 24 * 60 * 60;

		bool Empty(const Entry& e)
		{
			for (State s : e.caps)
				if (s != State::None)
					return false;
			return true;
		}

		bool Stale(const Entry& e, long long now)
		{
			return now - e.used > static_cast<long long>(kUnusedDays) * kDay;
		}

		Entry* Find(Store& store, const std::string& address)
		{
			for (Entry& e : store.entries)
				if (e.address == address)
					return &e;
			return nullptr;
		}

		// Decimal digits only, at most `maxDigits`; false for anything else.
		bool Number(const std::string& s, size_t maxDigits, long long* out)
		{
			if (s.empty() || s.size() > maxDigits)
				return false;
			long long v = 0;
			for (char c : s)
			{
				if (c < '0' || c > '9')
					return false;
				v = v * 10 + (c - '0');
			}
			*out = v;
			return true;
		}

		std::vector<std::string> Split(const std::string& s, char by)
		{
			std::vector<std::string> out;
			size_t from = 0;
			for (;;)
			{
				size_t at = s.find(by, from);
				if (at == std::string::npos)
				{
					out.push_back(s.substr(from));
					return out;
				}
				out.push_back(s.substr(from, at - from));
				from = at + 1;
			}
		}
	}

	const char* Name(Cap cap)
	{
		int i = static_cast<int>(cap);
		return i >= 0 && i < kCaps ? kCapNames[i] : nullptr;
	}

	bool CapOf(const std::string& name, Cap* out)
	{
		for (int i = 0; i < kCaps; ++i)
			if (name == kCapNames[i])
			{
				*out = static_cast<Cap>(i);
				return true;
			}
		return false;
	}

	const char* Name(State state)
	{
		int i = static_cast<int>(state);
		return i >= 0 && i < 3 ? kStateNames[i] : "none";
	}

	bool StateOf(const std::string& name, State* out)
	{
		for (int i = 0; i < 3; ++i)
			if (name == kStateNames[i])
			{
				*out = static_cast<State>(i);
				return true;
			}
		return false;
	}

	bool ValidAddress(const std::string& address)
	{
		if (address.size() < 9 || address.size() > 21)
			return false;
		size_t colon = address.find(':');
		if (colon == std::string::npos || address.find(':', colon + 1) != std::string::npos)
			return false;
		std::vector<std::string> parts = Split(address.substr(0, colon), '.');
		if (parts.size() != 4)
			return false;
		for (const std::string& p : parts)
		{
			long long v = 0;
			if (!Number(p, 3, &v) || v > 255 || (p.size() > 1 && p[0] == '0'))
				return false;
		}
		std::string port = address.substr(colon + 1);
		long long v = 0;
		return Number(port, 5, &v) && v >= 1 && v <= 65535 && port[0] != '0';
	}

	Store Parse(const std::string& text)
	{
		Store store;
		if (text.size() > kMaxText)
			return store;
		for (std::string& line : Split(text, '\n'))
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			// <address> TAB <unix seconds> TAB <cap>=<state>,...
			std::vector<std::string> fields = Split(line, '\t');
			if (fields.size() != 3 || !ValidAddress(fields[0]))
				continue;
			Entry e;
			e.address = fields[0];
			if (!Number(fields[1], 12, &e.used))
				continue;
			for (const std::string& pair : Split(fields[2], ','))
			{
				size_t eq = pair.find('=');
				Cap cap = Cap::Discord;
				State state = State::None;
				if (eq == std::string::npos || !CapOf(pair.substr(0, eq), &cap) || !StateOf(pair.substr(eq + 1), &state))
					continue;   // a capability or state of another version
				e.caps[static_cast<int>(cap)] = state;
			}
			if (Empty(e) || Find(store, e.address))
				continue;
			store.entries.push_back(e);
			if (store.entries.size() >= kMaxServers)
				break;
		}
		return store;
	}

	std::string Serialize(const Store& store)
	{
		std::string out;
		for (const Entry& e : store.entries)
		{
			if (Empty(e) || !ValidAddress(e.address))
				continue;
			out += e.address;
			out += '\t';
			out += std::to_string(e.used < 0 ? 0 : e.used);
			out += '\t';
			bool first = true;
			for (int i = 0; i < kCaps; ++i)
			{
				if (e.caps[i] == State::None)
					continue;
				if (!first)
					out += ',';
				first = false;
				out += kCapNames[i];
				out += '=';
				out += Name(e.caps[i]);
			}
			out += '\n';
		}
		return out;
	}

	State Get(const Store& store, const std::string& address, Cap cap, long long now)
	{
		int i = static_cast<int>(cap);
		if (i < 0 || i >= kCaps)
			return State::None;
		for (const Entry& e : store.entries)
			if (e.address == address)
				return Stale(e, now) ? State::None : e.caps[i];
		return State::None;
	}

	bool Set(Store& store, const std::string& address, Cap cap, State state, long long now)
	{
		int i = static_cast<int>(cap);
		if (i < 0 || i >= kCaps || !ValidAddress(address))
			return false;
		Entry* e = Find(store, address);
		if (!e)
		{
			if (state == State::None)
				return true;
			if (store.entries.size() >= kMaxServers)
			{
				auto oldest = std::min_element(store.entries.begin(), store.entries.end(),
					[](const Entry& a, const Entry& b) { return a.used < b.used; });
				store.entries.erase(oldest);
			}
			Entry fresh;
			fresh.address = address;
			store.entries.insert(store.entries.begin(), fresh);
			e = &store.entries.front();
		}
		else if (Stale(*e, now))
		{
			// What was there has run out: only this answer counts from here.
			for (State& s : e->caps)
				s = State::None;
		}
		e->caps[i] = state;
		e->used = now;
		if (Empty(*e))
			store.entries.erase(store.entries.begin() + (e - store.entries.data()));
		return true;
	}

	bool Touch(Store& store, const std::string& address, long long now)
	{
		Entry* e = Find(store, address);
		if (!e || Stale(*e, now) || now - e->used < kDay)
			return false;
		e->used = now;
		return true;
	}

	bool Prune(Store& store, long long now)
	{
		size_t before = store.entries.size();
		store.entries.erase(std::remove_if(store.entries.begin(), store.entries.end(),
			[now](const Entry& e) { return Empty(e) || Stale(e, now); }), store.entries.end());
		return store.entries.size() != before;
	}
}
