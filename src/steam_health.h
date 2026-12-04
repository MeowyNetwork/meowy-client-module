#pragma once

// Is the player's Steam downloading Garry's Mod's Workshop items? Sometimes
// Steam loses the game's Workshop depot info and, until Steam is restarted,
// skips every item that isn't a legacy one: each request fails at once with
// "Generic failure", servers' maps never arrive and joins end in "Missing
// map". GMod can't tell; Steam's own log can: workshop_log.txt in Steam's
// logs folder says, per item,
//   [2026-12-04 07:32:01] [AppID 4000] No workshop depot defined, skipping non-legacy item 3848152011
// and each start of Steam writes "Client version: ...". A skip after the
// latest start means this Steam is in that state now; a restart of Steam
// fixes it. Read-only, the last 512 KB of the file.

#include <string>

namespace steam_health
{
	struct WorkshopLog
	{
		bool found = false;    // the log was there and read
		bool broken = false;   // since Steam last started, it skipped GMod's non-legacy items
		int skipped = 0;       // how many skip lines since then
		std::string last;      // "2026-12-04 07:32:01": the last skip, or ""
	};

	// The verdict for some text from the end of the log (whole lines; a cut first
	// line is the caller's to drop).
	WorkshopLog ParseWorkshopLog(const std::string& text);

	// Steam's folder from HKCU\Software\Valve\Steam\SteamPath, then the log's
	// last 512 KB. found = false when either isn't there.
	WorkshopLog ReadWorkshopLog();
}
