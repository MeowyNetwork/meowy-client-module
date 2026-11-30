#pragma once

// workshop_fast: the join's "Workshop items" step without one frame per item
// (opt-in: meowy_fast_workshop, off by default).
//
// Found with the join profile's Steam trace (2026-11-30): with every item
// installed, "Workshop items" takes ~26-35 ms per item on every join (31 items:
// ~1-1.5 s on the dev server; a server with 200 items: 5+ s). The Steam calls
// per item take under a millisecond. The time is client.dll's CServerAddons
// manager doing at most one item per call of its per-frame method (table slot
// 1): once the batch details request is back, all items are in its queue; each
// call takes the next CWorkshopDownloader, steps it, and when the step says the
// item is done (installed and up to date), lowers its remaining count, clears
// the current item and returns. An item is ~2.7 ms of the main thread's own
// work; the rest of its ~30 ms is waiting for the next frame.
//
// With this on, that table entry goes through here: after the game's own call,
// while items are waiting in the queue (or one is current), no details request
// is pending or in flight, the remaining count keeps going down (at most two
// calls in a row may finish nothing: a new item can take two steps), and less
// than 30 ms have passed this frame, the manager's method is called again. An
// item that isn't done in a step or two (a download, an update, an error) is
// left to later frames exactly as before. Nothing else changes.
//
// Measured on the dev server (31 items, 4 + 8 pairs of joins alternating):
// "Workshop items" 364 ms instead of 1,063 ms on average, every time; in game
// ~0.5 s sooner (11.25 s vs 11.78 s over the 8 pairs; whole joins are noisy).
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
	// Diagnostic: the manager's state before > after each of the game's calls
	// that had something going on (the last 600 calls), one per line.
	std::string Log();
}
