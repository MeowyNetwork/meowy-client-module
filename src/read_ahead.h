#pragma once

// Read-ahead for small sequential reads (roadmap: the join's map check).
//
// Found with the join profile (2026-11-30): "Workshop Complete!" reads the
// map's .gma (70 MB) in 68,638 reads of 1 KB, 226-232 ms of it inside
// ReadFile, on every join, cold or warm. One read of 1 MB costs about the same
// as one of 1 KB once the data is in memory, so the game's small sequential
// reads of a file can be answered from one bigger read.
//
// This is the part with no Windows in it: per file, a window of bytes read
// ahead, starting where a small read asked. A small read that lies inside the
// window is copied from it. A small read just past it, or the second small read
// in a row right after the last one, refills it from there. Anything else (a
// big read, a jump elsewhere) goes to Windows as it was. A window is only ever
// filled from the file itself, and a file that is written to is never served
// (the caller only uses this for handles opened read-only).

#include <cstddef>
#include <cstdint>
#include <vector>

namespace read_ahead
{
	constexpr uint32_t kSmall = 4096;          // reads this size or smaller are served
	constexpr uint32_t kWindow = 1u << 20;     // read ahead 1 MB at a time

	class Window
	{
	public:
		// What to do with a read of `length` bytes at `offset`.
		enum class Plan
		{
			Pass,     // not ours: let Windows do it (and forget the window if it jumped)
			Serve,    // copy it from the window (Copy)
			Fill,     // fill the window from `offset` first (Filled), then copy
		};
		Plan Consider(uint64_t offset, uint32_t length);

		// After Fill: `got` bytes now read from `offset` into Buffer().
		void Filled(uint64_t offset, size_t got);
		// The window's storage, kWindow bytes, for the fill to read into.
		char* Buffer();

		// Copies what the window holds of [offset, offset + length) to `out`;
		// returns the bytes copied (fewer at the end of the file).
		uint32_t Copy(uint64_t offset, uint32_t length, char* out) const;

		// Statistics, for the join profile.
		uint64_t served = 0, fills = 0, passed = 0;

	private:
		std::vector<char> m_data;
		uint64_t m_start = 0;
		size_t m_size = 0;              // bytes held (less than kWindow at the end of the file)
		bool m_atEnd = false;           // the last fill hit the end of the file
		uint64_t m_lastEnd = ~0ull;     // where the last small read ended
		bool m_sequential = false;      // the last small read followed the one before it
	};
}
