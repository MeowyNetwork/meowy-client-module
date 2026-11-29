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
	};
	Totals Read();

	// Every thread's, since Install: for the status line.
	std::string Describe();

	namespace detail
	{
		// An open that only reads something that must already exist.
		bool ReadsExisting(unsigned long access, unsigned long disposition);
		// A wide path as ASCII, when it is ASCII and fits.
		bool Narrow(const wchar_t* path, char* out, size_t size);
		// What a call for `path` does before Windows is asked: true to answer
		// "not found" at once. For anything that may write, the folder's
		// listings are dropped and *writes is set (drop them again afterwards).
		bool AnswerAbsent(const char* path, unsigned long access, unsigned long disposition, bool* writes);
		void SetAnsweringForTest(bool on);
	}
}
