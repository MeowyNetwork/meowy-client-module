#include "steam_trace.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

#if defined(_WIN64)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace steam_trace
{
#if defined(_WIN64)
	namespace
	{
		constexpr size_t kMaxSlots = 160;
		constexpr size_t kRing = 1 << 14;   // calls kept per join
		struct Call
		{
			long long at;
			uint32_t slot;
			uint32_t phase;
			uint32_t thread;
		};
		std::atomic<uint32_t> g_mainThread{ 0 };
		Call g_ring[kRing];
		std::atomic<size_t> g_count{ 0 };
		std::atomic<bool> g_on{ false };
		std::atomic<uint32_t> g_phase{ 0 };
		std::vector<std::string> g_labels;   // main thread
		long long g_start = 0, g_freq = 1;

		void* g_iface = nullptr;              // ISteamUGC
		void** g_copy = nullptr;              // our table (stubs)
		void* g_original[kMaxSlots] = {};
		size_t g_slots = 0;
		bool g_tried = false;
		std::string g_why;

		long long Now()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return t.QuadPart;
		}

		// Called by every stub before it jumps on: one atomic add and a store.
		void Note(uint32_t slot)
		{
			if (!g_on.load(std::memory_order_relaxed))
				return;
			const size_t i = g_count.fetch_add(1, std::memory_order_relaxed);
			if (i >= kRing)
				return;
			g_ring[i] = { Now(), slot, g_phase.load(std::memory_order_relaxed), static_cast<uint32_t>(GetCurrentThreadId()) };
		}

		// The stub for one slot: saves the argument registers (rcx, rdx, r8, r9,
		// xmm0-3), calls Note(slot) with the stack aligned, puts them back and
		// jumps to Steam's own entry, so the call goes on as it came.
		size_t WriteStub(unsigned char* p, uint32_t slot, void* target)
		{
			const unsigned char head[] = {
				0x51,                               // push rcx
				0x52,                               // push rdx
				0x41, 0x50,                         // push r8
				0x41, 0x51,                         // push r9
				0x48, 0x83, 0xEC, 0x68,             // sub rsp, 0x68
				0x0F, 0x11, 0x44, 0x24, 0x20,       // movups [rsp+0x20], xmm0
				0x0F, 0x11, 0x4C, 0x24, 0x30,       // movups [rsp+0x30], xmm1
				0x0F, 0x11, 0x54, 0x24, 0x40,       // movups [rsp+0x40], xmm2
				0x0F, 0x11, 0x5C, 0x24, 0x50,       // movups [rsp+0x50], xmm3
				0xB9,                               // mov ecx, imm32 (slot)
			};
			size_t n = 0;
			std::memcpy(p + n, head, sizeof(head));
			n += sizeof(head);
			std::memcpy(p + n, &slot, 4);
			n += 4;
			p[n++] = 0x48;                          // mov rax, imm64 (Note)
			p[n++] = 0xB8;
			const void* note = reinterpret_cast<const void*>(&Note);
			std::memcpy(p + n, &note, 8);
			n += 8;
			p[n++] = 0xFF;                          // call rax
			p[n++] = 0xD0;
			const unsigned char tail[] = {
				0x0F, 0x10, 0x44, 0x24, 0x20,       // movups xmm0, [rsp+0x20]
				0x0F, 0x10, 0x4C, 0x24, 0x30,       // movups xmm1, [rsp+0x30]
				0x0F, 0x10, 0x54, 0x24, 0x40,       // movups xmm2, [rsp+0x40]
				0x0F, 0x10, 0x5C, 0x24, 0x50,       // movups xmm3, [rsp+0x50]
				0x48, 0x83, 0xC4, 0x68,             // add rsp, 0x68
				0x41, 0x59,                         // pop r9
				0x41, 0x58,                         // pop r8
				0x5A,                               // pop rdx
				0x59,                               // pop rcx
				0x48, 0xB8,                         // mov rax, imm64 (target)
			};
			std::memcpy(p + n, tail, sizeof(tail));
			n += sizeof(tail);
			std::memcpy(p + n, &target, 8);
			n += 8;
			p[n++] = 0xFF;                          // jmp rax
			p[n++] = 0xE0;
			return n;
		}

		bool InModule(void* p, HMODULE module)
		{
			HMODULE owner = nullptr;
			return p && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				static_cast<LPCWSTR>(p), &owner) && owner == module;
		}

		bool Put()
		{
			if (g_tried)
				return g_copy != nullptr;
			g_tried = true;
			const HMODULE api = GetModuleHandleW(L"steam_api64.dll");
			using UserFn = int (*)();
			using FindFn = void* (*)(int, const char*);
			const auto user = api ? reinterpret_cast<UserFn>(GetProcAddress(api, "SteamAPI_GetHSteamUser")) : nullptr;
			const auto find = api ? reinterpret_cast<FindFn>(GetProcAddress(api, "SteamInternal_FindOrCreateUserInterface")) : nullptr;
			if (!user || !find)
			{
				g_why = "steam_api64.dll's exports aren't there";
				return false;
			}
			g_iface = find(user(), "STEAMUGC_INTERFACE_VERSION021");
			if (!g_iface)
			{
				g_why = "no ISteamUGC (STEAMUGC_INTERFACE_VERSION021)";
				return false;
			}
			void** table = *static_cast<void***>(g_iface);
			HMODULE owner = nullptr;
			if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				static_cast<LPCWSTR>(table[0]), &owner))
			{
				g_why = "its first entry isn't in a module";
				return false;
			}
			// The table: entries that point into the same module as the first.
			while (g_slots < kMaxSlots && InModule(table[g_slots], owner))
			{
				g_original[g_slots] = table[g_slots];
				++g_slots;
			}
			constexpr size_t kStub = 96;
			auto* code = static_cast<unsigned char*>(VirtualAlloc(nullptr, g_slots * kStub, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
			auto* copy = static_cast<void**>(VirtualAlloc(nullptr, g_slots * sizeof(void*), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
			if (!code || !copy)
			{
				g_why = "no memory for the stubs";
				return false;
			}
			for (size_t i = 0; i < g_slots; ++i)
			{
				WriteStub(code + i * kStub, static_cast<uint32_t>(i), g_original[i]);
				copy[i] = code + i * kStub;
			}
			DWORD old = 0;
			VirtualProtect(code, g_slots * kStub, PAGE_EXECUTE_READ, &old);
			FlushInstructionCache(GetCurrentProcess(), code, g_slots * kStub);
			VirtualProtect(copy, g_slots * sizeof(void*), PAGE_READONLY, &old);
			g_copy = copy;
			// The object now uses the copy; a call already under way finishes in Steam's own.
			InterlockedExchangePointer(static_cast<PVOID*>(g_iface), copy);
			return true;
		}
	}

	void Begin()
	{
		g_on = false;
		g_count = 0;
		g_labels.assign(1, "Connecting");
		g_phase = 0;
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		g_freq = f.QuadPart;
		g_start = Now();
		g_mainThread = GetCurrentThreadId();
		if (Put())
			g_on = true;
	}

	void Phase(const std::string& label)
	{
		if (!g_on.load() || g_labels.empty() || g_labels.back() == label)
			return;
		g_labels.push_back(label);
		g_phase = static_cast<uint32_t>(g_labels.size() - 1);
	}

	std::string End()
	{
		if (!g_on.exchange(false))
			return g_why.empty() ? std::string() : "\nSteam Workshop calls: not traced (" + g_why + ")\n";
		const size_t n = g_count.load() < kRing ? g_count.load() : kRing;
		std::string out = "\nSteam Workshop calls (ISteamUGC slots, " + std::to_string(g_slots) + " in its table; tests/steam_slots.py names them)\n";
		char line[400];
		const double perMs = static_cast<double>(g_freq) / 1000.0;
		for (uint32_t p = 0; p < g_labels.size(); ++p)
		{
			std::map<uint32_t, uint32_t> counts;
			long long first = 0;
			std::vector<const Call*> calls;
			for (size_t i = 0; i < n; ++i)
			{
				if (g_ring[i].phase != p)
					continue;
				++counts[g_ring[i].slot];
				if (!first)
					first = g_ring[i].at;
				calls.push_back(&g_ring[i]);
			}
			if (counts.empty())
				continue;
			out += "  " + g_labels[p] + ":";
			for (const auto& c : counts)
			{
				std::snprintf(line, sizeof(line), " slot %u x%u", c.first, c.second);
				out += line;
			}
			out += "\n";
			// The first 80 calls in order, ms from the phase's first call.
			std::string seq;
			for (size_t i = 0; i < calls.size() && i < 80; ++i)
			{
				// A call from another thread than the main one is marked "t" and its thread id.
				if (calls[i]->thread == g_mainThread.load())
					std::snprintf(line, sizeof(line), "%s%u@%.1f", i ? " " : "", calls[i]->slot, static_cast<double>(calls[i]->at - first) / perMs);
				else
					std::snprintf(line, sizeof(line), "%s%u@%.1ft%u", i ? " " : "", calls[i]->slot, static_cast<double>(calls[i]->at - first) / perMs, calls[i]->thread);
				seq += line;
			}
			out += "      " + seq + "\n";
		}
		if (g_count.load() > kRing)
			out += "  (more calls than kept: " + std::to_string(g_count.load()) + ")\n";
		return out;
	}
#else
	void Begin() {}
	void Phase(const std::string&) {}
	std::string End() { return std::string(); }
#endif
}
