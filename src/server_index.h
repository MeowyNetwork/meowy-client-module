#pragma once

// Meowy's server index (roadmap MR3, docs/server-index-and-parties.md): every
// Garry's Mod server Steam lists, refreshed each minute by the backend, so
// Find servers fills in about a second instead of waiting ~20 s for Steam's
// pings. One HTTPS GET of https://meowynetwork.com/api/pack/index on a worker
// thread (net_http's shared session): gzip, If-None-Match (a 304 when nothing
// changed), no redirects, a 4 MB cap on the unpacked body, 20 s at most. Only a
// body that arrived whole is "ok" and has its ETag kept. menu_page.lua decodes
// and checks every row; nothing here trusts the body beyond its size.
//
// Ping hints are kept here too, because garrysmod/data and the game's cookies
// can be read by any server's Lua: the pings this PC measured, per server
// network, live in %LOCALAPPDATA%\MeowyClientPack\pings.json.

#include <string>

namespace server_index
{
	// Starts a fetch unless one is running. False when one is (or no thread
	// could be started: the next call tries again).
	bool Fetch();

	struct Result
	{
		bool ready = false;      // a fetch finished since the last Take
		std::string status;      // "ok", "same" (304: the last body still holds) or "error: ..."
		std::string body;        // the JSON for "ok"
		std::string geo;         // X-Meowy-Geo: "lat,lon" of this PC's address, or ""
		double seconds = 0;      // how long the fetch took
	};
	// The finished fetch, once; ready = false while one runs or none was started.
	Result Take();

	// One line for a status command.
	std::string Describe();

	// Player-count history: https://meowynetwork.com/api/pack/history, the
	// busiest count per hour over two days for every server that had anyone on
	// it, as one text body ("meowy-history 1 <from> 3600 48", then a line a
	// server). Always the whole body: which server the player looks at never
	// leaves this PC. The same rules as the index (worker thread, gzip,
	// If-None-Match, no redirects, 2 MB at most, only a whole body is "ok").
	// Result::geo is unused. menu_page.lua checks every line.
	bool FetchHistory();
	Result TakeHistory();

	// Map search: https://meowynetwork.com/api/pack/map?name=<map>, the Workshop
	// items whose title names a map (best first), for a join that ended in
	// "Missing map" or a server whose map isn't installed. Unlike the index and
	// the history this sends something about the player's choice (a map's
	// name), so Lua only asks when a map is missing and the index is allowed.
	// The name must be 1-64 of A-Z a-z 0-9 _ . - (false otherwise, or while a
	// search runs). JSON body, 64 KB at most, 10 s. Result::geo is unused.
	bool ValidMapName(const std::string& name);
	bool FetchMap(const std::string& name);
	Result TakeMap();

	// A server's shared Workshop list: https://meowynetwork.com/api/pack/content?address=
	// (the items players who opted in saw it use, once enough agree). Sends the
	// server's address, so Lua only asks for a server without an advert or a
	// join record, with the index allowed. Same rules as the map search.
	bool FetchShared(const std::string& address);
	Result TakeShared();

	// The ping memory: the whole file (JSON), "" when there is none.
	std::string LoadPings(const std::wstring& dataDir);
	// Replaces it. False for anything but a JSON object of at most 256 KB.
	bool SavePings(const std::wstring& dataDir, const std::string& json);

	namespace detail
	{
		// Tests: fetch from host:port (plain HTTP unless `secure`) instead of
		// https://meowynetwork.com. Before any Fetch.
		void SetEndpoint(const std::wstring& host, unsigned short port, bool secure);
	}
}
