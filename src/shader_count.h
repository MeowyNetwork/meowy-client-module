#pragma once

// shader_count: how many shaders the game makes, and when (opt-in:
// meowy_shader_count, off by default).
//
// Why: the frame after new models first appear is the graphics driver
// compiling shaders (docs/HOW-IT-WORKS.md, "What the other threads were
// doing"), and the driver reuses a compiled shader for any later one with
// the same code (tests/shader_warm_experiment.cpp). Whether warming shaders
// ahead of time is worth building depends on how many distinct ones a
// session makes, how big they are and when they are made. This counts that
// and changes nothing.
//
// How: the game's Direct3D 9 device is found from shaderapidx9.dll's own
// data: a pointer (or a pointer one object away) to an object whose first
// nine calls are the device class's own. Which those are is learned from a
// throwaway device of the pack's own on a window that is never shown, and
// nothing is called on an object before it is known to be a device. Then
// CreateVertexShader and CreatePixelShader are made to go through here first,
// and so are SetVertexShader, SetPixelShader and the four draw calls: a
// shader is followed from the object it became to the first draw with it.
// On current Windows each device has its own table of calls in its own
// memory (Direct3D rewrites it as the device's state changes), and the two
// entries are replaced there. On older Windows, where all devices share
// d3d9.dll's table, that is left alone and this device is pointed at a copy.
// Either way no code bytes and no DLL data change, and the two calls reach
// the driver exactly as the game made them. Each shader's code is hashed, so
// the same shader made twice is seen as one. If the device can't be found or
// isn't what is expected, nothing is changed and Install says why.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace shader_count
{
	// Main thread, at the menu.
	bool Install(std::string& why);

	// --- A join's Direct3D work, phase by phase (with the join profile) --------
	// While the hooks are in place and a profiled join loads, the device's calls
	// are counted per phase of the join (any thread: the render thread makes most
	// of them): frames (EndScene), draws, first draws with a new shader (the
	// driver compiling, timed), shaders made, and, timed, the textures, cube
	// textures, vertex and index buffers created (CreateTexture, CreateCubeTexture,
	// CreateVertexBuffer, CreateIndexBuffer go through here too, counted only).
	// Main thread: JoinBegin, JoinPhase (the same labels as hitch_sampler's),
	// JoinEnd (the text for join_profile.txt, "" when the hooks aren't in place).
	void JoinBegin();
	void JoinPhase(const std::string& label);
	std::string JoinEnd();

	// --- Vertex buffer recycling (meowy_vb_recycle, off by default) ----------
	// Every join of a map makes the same small vertex buffers again and frees
	// them when the player leaves (dev server: 1,409 in "Fully connected!", ~0.3
	// ms each, ~0.43 s a join). With this on, a small static vertex buffer made
	// on the hooked device (D3DUSAGE_WRITEONLY, D3DPOOL_DEFAULT, no FVF, 64 KB or
	// less, not shared) gets its own copy of the vertex buffer call table with
	// Release replaced. When the game drops its last reference, the buffer is
	// kept in a pool instead of destroyed (at most 8,192 buffers, 32 MB); a later
	// request for exactly that size gets a kept one back, already a valid buffer
	// the game then fills as it would a new one. Only that object's table pointer
	// changes, never d3d9.dll's data. Off (or Uninstall): the pool is emptied.
	// Needs Install. Main thread.
	bool Recycle(bool on);
	std::string DescribeRecycle();
	bool Uninstall();
	bool Installed();

	struct Totals
	{
		uint64_t made = 0;        // CreateVertexShader + CreatePixelShader calls that worked
		uint64_t distinct = 0;    // by their code
		uint64_t vertex = 0;      // of the distinct ones
		uint64_t pixel = 0;
		uint64_t bytes = 0;       // the distinct ones' code, in all
		double makeMs = 0;        // inside the game's own calls
		// Of the distinct ones: those something was drawn with (the driver
		// compiles a shader at its first draw, not when it is made).
		uint64_t drawn = 0;
		uint64_t drawnVertex = 0;
		uint64_t drawnPixel = 0;
		uint64_t drawnBytes = 0;
		double firstDrawMs = 0;   // inside the draw calls that were a shader's first
		uint64_t drawnWarmed = 0; // of `drawn`: shaders the warming file had
	};
	Totals Read();
	std::string Describe();

	// --- Warming (meowy_shader_warm, off by default) --------------------------
	// The driver compiles a shader at its first draw, per device, and keeps it
	// for as long as the device lives (tests/shader_warm_experiment.cpp). With
	// warming on, the pack keeps the code of the shaders the game draws with,
	// and each first draw as the pair it was made with, in shader_warm.bin. On
	// the next start, while the game isn't in a server, it draws each saved
	// pair once on the game's own device, inside the game's frame, writing
	// nothing (colour off, depth off, an empty scissor rectangle; every state
	// captured before and put back after). The game's own first draws with
	// those shaders then compile nothing.
	struct WarmShader
	{
		bool pixel = false;
		std::vector<uint32_t> code;
	};
	struct WarmPair
	{
		int32_t vertex = -1;   // index into shaders, -1 for none
		int32_t pixel = -1;
		uint32_t clip = 0;     // the user clip planes on at the draw (D3DRS_CLIPPLANEENABLE)
	};
	struct WarmSet
	{
		std::vector<WarmShader> shaders;
		std::vector<WarmPair> pairs;
	};
	constexpr size_t kMaxWarmShaders = 1500;
	constexpr size_t kMaxWarmPairs = 3000;

	// On: keep what is drawn (from now) and warm what `file` has, at most
	// kWarmPerFrame pairs a frame while warming is allowed. Off: stop both.
	// Needs Install. Main thread.
	bool Warm(bool on, const std::wstring& file, std::string& why);
	// Whether warming may draw now (the menu, and while a server loads; never in game).
	void WarmAllowed(bool allowed);
	// Writes what this start drew first, newest first, ahead of what the file
	// had. Main thread, outside a server.
	bool WarmSave(std::string& why);
	struct WarmState
	{
		size_t filePairs = 0, fileShaders = 0;
		size_t warmedPairs = 0, warmedShaders = 0;
		double warmMs = 0;           // inside the pack's warming, on the render thread
		size_t recordedPairs = 0;    // this start's first draws so far
		bool on = false, stopped = false;
	};
	WarmState ReadWarm();
	constexpr size_t kWarmPerFrame = 2;

	namespace detail
	{
		// The window of a C++ object's table of calls the pack copies when it
		// points an object at a table of its own (the device on a Direct3D whose
		// table can't be written, such as DXVK's; recycled vertex buffers). The
		// COM interface is only the table's first slots: the runtime's own class
		// has more virtual calls after them (DXVK deletes its device and its
		// buffers through one) and type information before them (MinGW's offset
		// and typeinfo, MSVC's locator), and it uses them on its own objects.
		// kTableBefore words before `table` and up to `after` from it are copied
		// into out (kTableBefore + after words; what can't be read stays null).
		// Returns how many words from `table` on were copied (0: nothing could be read).
		constexpr size_t kTableBefore = 2;
		constexpr size_t kTableExtra = 64;   // words copied past the COM interface's last slot
		size_t CopyTable(const void* const* table, void** out, size_t after);
		// How many 32-bit words a Direct3D 9 shader's code is, its end token
		// included, or 0 if no end is found within `max` words. Comments are
		// skipped by their own length, so an end token inside one isn't the end.
		size_t ShaderWords(const uint32_t* code, size_t max);
		// One made shader. True if its code was not seen before. `object`: the
		// shader object it became (null: not followed to its draws).
		bool Note(const uint32_t* code, size_t words, bool pixel, const void* object = nullptr);
		// The device was told to draw with this object (null, or one not seen
		// being made: nothing to follow).
		void Bind(const void* object, bool pixel);
		// Whether a shader is bound at all (the cheap test, before the clip state is read).
		bool AnyBound();
		// Whether a draw now would be the first with either bound shader, with
		// or without a clip plane on (the driver compiles the two apart).
		bool DrawIsFirst(bool clip);
		// A draw happened: the bound shaders are drawn with. `ticks`: how long
		// the draw call took, in performance-counter ticks. `clip`: the clip planes on.
		void MarkDrawn(long long ticks, uint32_t clip);
		void Reset();
		// The Direct3D 9 device a loaded module keeps a pointer to, in its
		// own data or one step from it: null if none is found.
		void* FindDeviceIn(void* module);
		// Where the last FindDeviceIn found what it returned ("" for nothing).
		std::string LastFind();
		// The swap itself, on a device found some other way (the smoke test's own).
		bool Hook(void* device, std::string& why);

		// The warming file, as bytes; Parse refuses anything that isn't whole.
		std::string Serialize(const WarmSet& set);
		bool Parse(const std::string& bytes, WarmSet& set);
		// `newer` ahead of `older`, each pair once, within the limits.
		WarmSet Merge(const WarmSet& newer, const WarmSet& older);
		void SetRecording(bool on);
		// The shaders `set` has, for counting first draws of warmed shaders.
		void NoteWarmSet(const WarmSet& set);
		// This start's first draws whose shaders' code was kept.
		WarmSet Recorded();
		// One round of warming on the hooked device, now (the smoke test calls
		// it inside a scene; the game's frame does it at EndScene).
		size_t WarmRound();
	}
}
