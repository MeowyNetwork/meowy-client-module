#pragma once
// Is a Workshop item's .gma whole? (Windows; menu state.)
//
// A .gma that was cut short (a download that stopped, a full disk, a crash
// while the game unpacked a legacy item) mounts with files missing or not at
// all, and the join fails later with errors that don't say why. Its header and
// file index say how long it has to be, so a short one shows without reading
// the files themselves: "GMAD", a version, the addon's name and details, then
// one entry per file (number, name, size, CRC) and, after the index, the
// files' bytes back to back. Whole when the bytes after the index are at least
// the sizes added up.
//
// Checked for a server's installed items when the menu gets its content ready
// (home.lua), on a worker thread, reading only the header and index. A damaged
// unpacked copy of a legacy item (garrysmod\cache\workshop\<id>.gma, which the
// game makes again from Steam's copy) is deleted so the next join unpacks it
// again; a damaged copy in Steam's own Workshop folder is only reported: the
// pack never deletes anything there.

#include <cstdint>
#include <string>
#include <vector>

namespace gma_check
{
	enum class Verdict
	{
		Whole,       // header and index read, and the file is long enough
		Short,       // the index needs more bytes than the file has
		NotGma,      // no "GMAD" at the start, or an index that makes no sense
		Unreadable,  // couldn't be opened or read (in use, missing)
	};
	struct Result
	{
		Verdict verdict = Verdict::Unreadable;
		uint64_t size = 0;       // the file's size
		uint64_t needed = 0;     // what the index says it needs (Short, Whole)
		uint32_t files = 0;      // index entries
	};

	// Parses a header and index from the start of a file (`data`, `len` bytes of
	// a file `fileSize` long). False when `len` ended before the index did (read
	// more and ask again); `out` is set otherwise.
	bool Parse(const uint8_t* data, size_t len, uint64_t fileSize, Result& out);

	// Reads as much of `path` as its index needs (at most kMaxIndex bytes) and
	// checks it. Read-only.
	constexpr size_t kMaxIndex = 32 * 1024 * 1024;
	Result Check(const std::wstring& path);
	const char* Describe(Verdict v);   // "whole", "cut short", "not a gma", "unreadable"

	// The menu's batch: items to check on a worker thread, one batch at a time.
	struct Item
	{
		std::string id;
		std::wstring path;
		bool legacy = false;     // the game's unpacked copy (deleted when cut short or not a gma)
	};
	struct Outcome
	{
		std::string id;
		Result result;
		bool legacy = false;
		bool deleted = false;    // a damaged legacy copy was removed
	};
	// False while a batch runs (or the worker couldn't start).
	bool Start(std::vector<Item> items);
	// The outcomes so far (each once), and whether the batch is done.
	std::vector<Outcome> Take(bool& done);
}
