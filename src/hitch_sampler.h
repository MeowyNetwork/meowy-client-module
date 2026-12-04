#pragma once
// What the game was doing during a long frame (opt-in: meowy_hitch_sampler).
//
// The frame recorder (frames.lua) knows that a frame took 300 ms, and which
// files were opened in it, but not what the rest of the time went on: a model
// loading, a shader compiling, Lua, the garbage collector, the driver. This
// finds out without knowing the cause in advance.
//
// A watchdog thread of ours sleeps while frames are on time. The game's main
// thread says "a frame ended" once a frame (Beat, from the menu state's Think).
// When the current frame is older than kStartMs, the watchdog samples the main
// thread every kEveryMs until the frame ends:
//
//   1. SuspendThread, GetThreadContext, copy the top of its stack into a
//      buffer of ours, ResumeThread. Nothing else happens while it is
//      suspended: no allocation, no lock, no loader call, so the game can't be
//      left waiting on something the suspended thread holds.
//   2. After it runs again, the copy is read for return addresses: every word
//      that points into a loaded module's code just after a CALL instruction.
//      That is a scan, not an unwind: it needs no unwind tables (32-bit has
//      none) and takes no lock, at the price of an occasional stale address
//      from an earlier call. Counted over many samples, the real callers win.
//
// When the frame ends, the samples are the frame's: Last() gives, for the frame
// that just ended, how many samples each kind of work got (by the module the
// innermost game frame was in) and the code sites seen most.
//
// Frames on time cost nothing but the watchdog's timer. It is off unless the
// player turns it on: suspending a thread from outside is what debuggers and
// some cheats do, and although nothing is changed in the game, an anti-cheat
// could take exception to it.
//
// The scan, the call check, the categories and the tally are plain functions
// (no Windows calls), so tests/hitch_sampler_smoke.cpp covers them, and then
// runs the real thing against a thread of its own.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hitch_sampler
{
	constexpr unsigned kStartMs = 16;      // a frame this old is sampled
	constexpr unsigned kEveryMs = 2;       // ... this often
	constexpr size_t kMaxSamples = 600;    // per frame (1.2 s of it; the rest is counted, not kept)
	constexpr size_t kStackBytes = 24 * 1024;
	constexpr size_t kMaxFrames = 40;      // return addresses kept per sample
	constexpr size_t kTopSites = 10;
	constexpr size_t kTopSpots = 12;

	struct Module
	{
		uintptr_t base = 0, size = 0;
		uintptr_t textStart = 0, textEnd = 0;   // its code
		std::string name;                        // file name, lower case ("engine.dll")
	};

	// Whether the bytes before `address` are a CALL instruction (so `address`
	// is where a call returns to). `code`..`code + size` is readable memory
	// holding `address`.
	bool AfterCall(const uint8_t* code, size_t size, const uint8_t* address);

	// The index of the module whose code holds `address`, or -1.
	int ModuleOf(const std::vector<Module>& modules, uintptr_t address);

	// The return addresses in a copied stack, innermost first: at most `max`
	// are written to `out`. Returns how many.
	size_t Scan(const uintptr_t* words, size_t count, const std::vector<Module>& modules, uintptr_t* out, size_t max);

	// What kind of work a module is: "lua", "files", "models", "materials",
	// "graphics driver", "physics", "sound", "interface", "network", "game",
	// "this pack", "windows" or "other".
	const char* Category(const std::string& module);
	// Windows' own DLLs (ntdll, kernel32, ...): a frame in one says nothing
	// about who asked, so the tally looks further out.
	bool IsSystem(const std::string& module);

	struct Sample
	{
		uintptr_t frames[kMaxFrames];   // [0] is where it was running
		size_t count = 0;
	};

	struct Site
	{
		std::string module;
		uintptr_t rva = 0;
		std::string label;   // nearest export and offset, when the module has one near ("lua_pcall+0x1c")
		unsigned samples = 0;
	};
	struct Kind
	{
		std::string name;
		unsigned samples = 0;
	};
	struct Report
	{
		unsigned samples = 0;        // taken in the frame
		unsigned missed = 0;         // not kept (over kMaxSamples) or not read
		std::vector<Kind> kinds;     // most samples first
		std::vector<Site> sites;     // most samples first, at most kTopSites
		// Which of Windows' own calls it was inside, by export name ("NtReadFile",
		// "NtQueryAttributesFile", "NtWaitForSingleObject"), most first, at most 6:
		// reading, asking whether a file exists, and waiting look alike otherwise.
		std::vector<Kind> leaves;
		// Samples with one of the pack's hooks on the stack but running somewhere
		// else (the game's call going through to Windows, mostly). They are counted
		// under whoever called the hook, not under "this pack", which is only for
		// samples running the pack's own code.
		unsigned throughPack = 0;
		// Where the thread itself was running (the sample's instruction, not a
		// return address found on its stack, so nothing stale is counted): by
		// module, most first, at most 8 ("?" for none known); and the busiest
		// 64-byte stretches of code, at most kTopSpots.
		std::vector<Kind> running;
		std::vector<Site> spots;
		// What the process's other threads were running, for a frame the watched
		// thread may have spent waiting on one of them. Looked at every 10 ms
		// once a frame is 50 ms old: `otherRounds` looks, and per module (or the
		// Windows call a thread was in) how many times a thread that had used the
		// processor since the look before was found there. Most first, at most 8.
		unsigned otherRounds = 0;
		std::vector<Kind> others;
	};

	// The tally of a frame's samples. `label`: optional, the export nearest a
	// module's RVA ("" for none).
	Report Tally(const std::vector<Sample>& samples, const std::vector<Module>& modules,
		std::string (*label)(const Module&, uintptr_t rva) = nullptr);

	// The other threads' part of a report: `ips` are where threads that had been
	// running were found. One in a Windows wait (it ran, then went to sleep) is
	// not counted; one in another Windows call is named by the call.
	std::vector<Kind> TallyOthers(const std::vector<uintptr_t>& ips, const std::vector<Module>& modules,
		std::string (*label)(const Module&, uintptr_t rva) = nullptr);

	// --- Joins: where the loading time goes ---------------------------------
	// While a join loads, the main thread is in one long "frame" for seconds at
	// a time. With the sampler running, JoinBegin has the watchdog sample it every
	// 2 ms for the whole join (at most kMaxJoinSamples), each sample filed under
	// the join's phase at the time (JoinPhase: the loading screen's status, in
	// general words). JoinEnd stops and gives, per phase, its time and what the
	// main thread was running and doing, as text ("" when nothing was sampled).
	constexpr size_t kMaxJoinSamples = 20000;   // 40 s
	// The phase a loading-screen status belongs to: Workshop item lines in one.
	std::string JoinPhaseOf(const std::string& status);
	// How a phase was paced, for the profile: the loading frames it took (the
	// menu's Think runs once per loading frame) and, for a phase of many lines
	// (the Workshop items), the time and frames between one line and the next.
	// "" when there is nothing to say.
	std::string JoinPacing(unsigned frames, double ms, const std::vector<float>& lineGapMs, const std::vector<unsigned>& lineFrames);

	// --- The running sampler (Windows) -------------------------------------
	// Start: from the thread to be watched (the game's main thread). False if
	// the watchdog couldn't be started. Stop ends it and waits for it.
	bool Start();
	void Stop();
	bool Running();
	// The watched thread, once a frame: the frame under way ends here.
	void Beat();
	// No frame is being timed (the menu, a server loading): the watchdog only
	// samples for a join (JoinBegin) until the next Beat.
	void Idle();
	void JoinBegin();
	// frames: the loading frames since the last call (they belong to the phase
	// before this status). A status in the same phase is one more line of it.
	void JoinPhase(const std::string& label, unsigned frames = 0);
	std::string JoinEnd();
	// A join is being profiled (JoinBegin with the sampler running, until JoinEnd).
	bool Joining();

	// --- Play profile: what the slow frames do (the 1% lows) ----------------
	// A frame is only sampled once it is kStartMs old, so the frames behind the
	// 1% low (~8 ms at 120 fps) are never seen. PlayBegin has the watchdog sample
	// the main thread every kEveryMs in every frame (at most kMaxPlaySamples), each
	// sample tagged with its frame; Beat notes each frame's length. PlayEnd splits
	// the frames into slow ones (the slowest 1%: the 1% low's own threshold; twice
	// the median if those are no slower than the median) and the rest, and gives both tallies (what the main
	// thread was doing, running in, waiting in, the busiest code) side by side,
	// with the frame times, as text. Hitches aren't sampled the usual way while it
	// runs. Main thread.
	constexpr size_t kMaxPlaySamples = 60000;   // 120 s
	bool PlayBegin();
	std::string PlayEnd();
	bool Playing();
	// The frame-time summary PlayEnd starts with (for tests): count, average,
	// median, the 1% low threshold (99th percentile), and the slow-frame threshold.
	struct FrameStats
	{
		size_t frames = 0;
		double averageMs = 0, medianMs = 0, p99Ms = 0, slowMs = 0;
	};
	FrameStats Stats(const std::vector<float>& frameMs);
	// The frame that ended at the last Beat: empty when it wasn't sampled.
	Report Last();
	// How many times the watched thread was suspended since Start.
	unsigned long long Suspensions();
}
