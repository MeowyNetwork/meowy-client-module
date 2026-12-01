#pragma once

// The game's own checks for files that aren't there, while you play.
//
// Found with the hitch sampler (hitch_sampler.h), 2026-11-29: 160 materials
// used for the first time in one frame took 983 ms, and 38% of it was inside
// NtCreateFile, though the fast file checks' hook (fs_cache.h) saw 32 opens
// taking 2 ms. The rest never reaches FS_fopen: the filesystem asks whether a
// file exists (its C runtime's stat opens the file to look) and opens files
// through its own CreateFile calls, once per search folder, and every folder
// that doesn't have the file costs a failed system call.
//
// This is the same idea as fs_cache one level down: the four file calls
// filesystem_stdio.dll imports from Windows (CreateFileW, CreateFileA,
// GetFileAttributesExW, GetFileAttributesExA) go through here, by its import
// table (no code is changed). For a read of an existing file, the folder's
// listing (fs_cache's, read once) is asked first: a name the folder doesn't
// have is answered "not found" without the system call, exactly what Windows
// would have said. Anything that can create or change a file drops the
// listings of its folder and the folders above it, before and after the call,
// as an FS_fopen for writing does. The folders fs_cache never lists (data,
// download, cache, cfg, Steam's workshop folder) are never answered.
//
// Answering is on only while a server is loading or being played, and only
// when the player turned it on. Counting (how many calls, how many Windows
// said weren't there, how many were answered, how long they took) is for the
// frame recorder, on the thread that asks for it.

#include <cstdint>
#include <string>
#include <vector>

namespace file_probes
{
	// Puts the four hooks in place (answering off). Main thread, at the menu.
	bool Install(std::string& why);
	bool Uninstall();
	bool Installed();

	// Whether misses are answered from the listings.
	void SetAnswering(bool on);

	// Counting, for the calling thread (the game's main thread) from here on.
	void Watch(bool on);
	struct Totals
	{
		uint64_t calls = 0;      // made by the watched thread, answered ones included
		uint64_t missed = 0;     // Windows said "not found"
		uint64_t answered = 0;   // the listing said so, and Windows wasn't asked
		double ms = 0;           // spent in Windows for the ones that were asked
		// The watched thread's reads and seeks through filesystem_stdio (counted
		// only, never changed): how many, how many bytes, how long in Windows.
		uint64_t reads = 0, readBytes = 0, seeks = 0, sizeAsks = 0;
		double readMs = 0, seekMs = 0, sizeAskMs = 0;
	};
	Totals Read();
	// Every thread's checks since Install (the watched thread's included).
	uint64_t AllCalls();

	// The watched thread's most recent checks, oldest first (at most 96 are kept):
	// what was asked and how it ended. For finding out what a burst of them is.
	struct Recent
	{
		char how = 0;          // 'A' answered "file not found", 'P' answered "path not found",
		                       // 'M' Windows said not found, 'O' Windows found it
		char path[200] = {};   // the end of the path
	};
	size_t ReadRecent(Recent* out, size_t max);

	// Every thread's, since Install: for the status line.
	std::string Describe();

	// --- Files a server never delivers (fastdl_misses.h) -----------------------
	// While set, GetFileAttributesEx for one of these paths under
	// garrysmod\download\ (relative, lowercase, '\\' separators) says the file
	// is there (an empty file), so the game doesn't ask the server's download
	// host for it. Empty: off. PresentAnswered: how many checks were answered
	// since the last SetPresent.
	void SetPresent(const std::vector<std::string>& relPaths);
	unsigned PresentAnswered();
	// A one-byte file of the pack's own: a read-only open of one of those paths
	// gets a handle to it (the engine also asks the file's size, and 0 counts as
	// missing). Set once at start-up.
	void SetPresentStandIn(const std::wstring& path);
	// Diagnostic: which hooked calls saw those paths, and the last one seen.
	std::string PresentSeen();

	// --- Read-ahead (opt-in, meowy_read_ahead) --------------------------------
	// The join profile (2026-11-30): the map check reads the map's .gma (70 MB)
	// in 68,638 reads of 1 KB, all overlapped and in order, 226-389 ms in
	// ReadFile on every join. With this on, the calling thread's (the game's main
	// thread) small overlapped reads (4 KB or less) that run in order are
	// answered from a 1 MB window of the same file, read ahead with one real read
	// of the same handle (read_ahead.h). Answered reads are completed as Windows
	// completes a read from its cache at once: the OVERLAPPED says done with the
	// count, and its event is set. Up to 4 files' windows; a handle's window is
	// dropped when filesystem_stdio closes it (its CloseHandle import is hooked
	// for that), and nothing is served without that hook. Anything else, and
	// anything that fails, goes to Windows as before.
	// True when it's now as asked (on needs Install's hooks, CloseHandle's too).
	bool SetReadAhead(bool on);
	void ReadAheadCounts(uint64_t& served, uint64_t& fills);

	// --- A join's file work, phase by phase (with the join profile) ----------
	// From JoinBegin until JoinEnd, the calling thread's (the game's main thread)
	// file checks, opens and reads are counted per phase of the join (JoinPhase:
	// the same labels as hitch_sampler's): through filesystem_stdio.dll (the four
	// hooks above and the ReadFile counter, when they're in place) and through
	// engine.dll's own imports of CreateFileA/W and ReadFile (counted only; put
	// in at the first JoinBegin, never changed and never taken out: the module
	// stays loaded). Per phase: how many, how many weren't there or were
	// answered, time in Windows, how many reads were small, which folders were
	// asked about most and which files were read most. Nothing is changed.
	void JoinBegin();
	void JoinPhase(const std::string& label);
	// The text for join_profile.txt (empty if no join was being counted).
	std::string JoinEnd();

	namespace detail
	{
		// An open that only reads something that must already exist.
		bool ReadsExisting(unsigned long access, unsigned long disposition);
		// A wide path as ASCII, when it is ASCII and fits.
		bool Narrow(const wchar_t* path, char* out, size_t size);
		// What a call for `path` does before Windows is asked: true to answer
		// "not found" at once. For anything that may write, the folder's
		// listings are dropped and *writes is set (drop them again afterwards).
		// noFolder (optional): set when it is the folder that isn't there. Windows
		// answers "path not found" then, and the game stops asking about that
		// folder; answered as "file not found" it asks about every file in it.
		bool AnswerAbsent(const char* path, unsigned long access, unsigned long disposition, bool* writes, bool* noFolder = nullptr);
		void SetAnsweringForTest(bool on);
		// How a path is grouped in the join's counts: below the game's folder
		// (garrysmod\ or a Workshop item's folder), its first two folders and its
		// extension, lower case, forward slashes: "materials/models *.vtf".
		std::string FolderKey(const char* path);
		// The path below the game's folder, lower case, forward slashes (for "read most").
		std::string ShortPath(const char* path);
	}
}
