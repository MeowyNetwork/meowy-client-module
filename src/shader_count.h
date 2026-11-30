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
// three calls are the device class's own. Which those are is learned from a
// throwaway device of the pack's own on a window that is never shown, and
// nothing is called on an object before it is known to be a device. Then
// CreateVertexShader and CreatePixelShader are made to go through here first.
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

namespace shader_count
{
	// Main thread, at the menu.
	bool Install(std::string& why);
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
	};
	Totals Read();
	std::string Describe();

	namespace detail
	{
		// How many 32-bit words a Direct3D 9 shader's code is, its end token
		// included, or 0 if no end is found within `max` words. Comments are
		// skipped by their own length, so an end token inside one isn't the end.
		size_t ShaderWords(const uint32_t* code, size_t max);
		// One made shader. True if its code was not seen before.
		bool Note(const uint32_t* code, size_t words, bool pixel);
		void Reset();
		// The Direct3D 9 device a loaded module keeps a pointer to, in its
		// own data or one step from it: null if none is found.
		void* FindDeviceIn(void* module);
		// The swap itself, on a device found some other way (the smoke test's own).
		bool Hook(void* device, std::string& why);
	}
}
