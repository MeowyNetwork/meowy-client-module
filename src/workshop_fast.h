#pragma once

// workshop_fast: the join's "Workshop items" step without one frame per item
// (opt-in: meowy_fast_workshop, off by default).
//
// Found with the join profile's Steam trace (2026-11-30): with every item
// installed, "Workshop items" takes ~26-35 ms per item on every join (31 items:
// ~1-1.5 s on the dev server; a server with 200 items: 5+ s). The Steam calls
// per item take under a millisecond. The time is client.dll's CServerAddons
// manager doing at most one item per call of its per-frame method (table slot
// 1): it takes the next CWorkshopDownloader from its queue, steps it, and when
// the step says the item is done (installed and up to date, mounted), lowers its
// remaining count, clears the current item and returns; the next item waits for
// the next frame.
//
// With this on, that table entry goes through here: after the game's own call,
// while the call just finished an item (the remaining count went down and no item
// is current), the queue still has items, no details request is in flight, and
// less than 8 ms have passed this frame, the manager's method is called again.
// An item that isn't done in one step (a download, an update, an error) is left
// to the next frame exactly as before. Nothing else changes.
//
// The fields read (remaining count, current item, queue size, request handle)
// and the two table entries are those of the client.dll build this was read
// from: it only goes in when both entries are exactly the expected functions
// (CServerAddons slot 1 and CWorkshopDownloader slot 1 at their known places).
// Another build: Install says so and changes nothing.

#include <string>

namespace workshop_fast
{
	// Main thread. Puts the entry in (it stays for the session: on/off only
	// changes whether the extra calls happen). False and why if this isn't the
	// expected build.
	bool Install(std::string& why);
	void SetOn(bool on);
	std::string Describe();
}
