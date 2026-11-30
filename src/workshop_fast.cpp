#include "workshop_fast.h"

#include <atomic>
#include <cstdint>
#include <cstdio>

#if defined(_WIN64)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace workshop_fast
{
#if defined(_WIN64)
	namespace
	{
		// client.dll (x64) as read on 2026-11-30: table entries (rva) and what they hold.
		constexpr uintptr_t kAddonsThinkEntry = 0x63e6c8;   // CServerAddons table slot 1
		constexpr uintptr_t kAddonsThink = 0x59ff0;
		constexpr uintptr_t kItemStepEntry = 0x63e110;      // CWorkshopDownloader table slot 1
		constexpr uintptr_t kItemStep = 0x591a0;
		// CServerAddons fields (byte offsets).
		constexpr size_t kPendingDetails = 0x28;   // items still waiting for their details request
		constexpr size_t kQueueSize = 0x50;        // CWorkshopDownloaders waiting for their turn
		constexpr size_t kRemaining = 0x5c;        // int: items not done yet (the "N/M" status)
		constexpr size_t kCurrent = 0x60;          // the CWorkshopDownloader being stepped
		constexpr size_t kRequest = 0x88;          // the details request in flight, or -1
		// Each item is ~2.5-3 ms of the main thread's own work (measured on the dev
		// server); a loading frame is already ~26-35 ms. 30 ms of extra items a frame
		// keeps the loading screen at ~15+ frames a second while it goes.
		constexpr long long kBudgetMs = 30;

		using ThinkFn = uint8_t (*)(void*);
		ThinkFn g_think = nullptr;
		std::atomic<bool> g_on{ false };
		bool g_installed = false;
		std::atomic<uint64_t> g_extraCalls{ 0 }, g_frames{ 0 }, g_extraTicks{ 0 };
		// Why the extra calls stopped: no item finished, an item current, queue empty, details pending, request in flight.
		std::atomic<uint64_t> g_stops[5];
		long long g_freq = 1;

		template <typename T>
		T Field(void* self, size_t offset)
		{
			return *reinterpret_cast<T*>(static_cast<unsigned char*>(self) + offset);
		}

		long long Now()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return t.QuadPart;
		}

		// Diagnostic: the manager's state around each of the game's own calls (Log).
		struct Snap
		{
			long long at;
			int remaining[2];
			uint32_t queue[2], pending[2];
			bool current[2], request[2];
			uint32_t thread;
		};
		constexpr size_t kSnaps = 600;
		Snap g_snaps[kSnaps];
		std::atomic<size_t> g_snapNext{ 0 };

		void Take(void* self, Snap& s, int i)
		{
			s.remaining[i] = Field<int>(self, kRemaining);
			s.queue[i] = static_cast<uint32_t>(Field<uint64_t>(self, kQueueSize));
			s.pending[i] = static_cast<uint32_t>(Field<uint64_t>(self, kPendingDetails));
			s.current[i] = Field<void*>(self, kCurrent) != nullptr;
			s.request[i] = Field<int64_t>(self, kRequest) != -1;
		}

		uint8_t HookThink(void* self)
		{
			const int before = Field<int>(self, kRemaining);
			Snap snap = {};
			snap.at = Now();
			snap.thread = GetCurrentThreadId();
			Take(self, snap, 0);
			uint8_t result = g_think(self);
			Take(self, snap, 1);
			g_snaps[g_snapNext.fetch_add(1) % kSnaps] = snap;
			if (!g_on.load(std::memory_order_relaxed))
				return result;
			const long long start = Now(), budget = g_freq * kBudgetMs / 1000;
			int last = before;
			bool extra = false;
			__try
			{
				// A new item can take two steps (taken from the queue, then checked):
				// up to kStalls calls in a row may finish nothing before it stops.
				constexpr int kStalls = 2;
				int stalls = 0;
				while (Now() - start < budget)
				{
					const int remaining = Field<int>(self, kRemaining);
					if (remaining < last)
						stalls = 0;
					else if (++stalls > kStalls)
					{
						// kStalls calls in a row finished nothing: an item that needs time (a download).
						g_stops[0].fetch_add(1, std::memory_order_relaxed);
						break;
					}
					// The next item waiting, nothing pending: another step this frame.
					const int why = Field<uint64_t>(self, kQueueSize) == 0 && Field<void*>(self, kCurrent) == nullptr ? 2
						: Field<uint64_t>(self, kPendingDetails) != 0 ? 3 : Field<int64_t>(self, kRequest) != -1 ? 4 : -1;
					if (why >= 0)
					{
						g_stops[why].fetch_add(1, std::memory_order_relaxed);
						break;
					}
					last = remaining;
					const long long callStart = Now();
					result = g_think(self);
					g_extraTicks.fetch_add(static_cast<uint64_t>(Now() - callStart), std::memory_order_relaxed);
					g_extraCalls.fetch_add(1, std::memory_order_relaxed);
					extra = true;
				}
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				g_on = false;   // something isn't as read: never again this session
			}
			if (extra)
				g_frames.fetch_add(1, std::memory_order_relaxed);
			return result;
		}
	}

	bool Install(std::string& why)
	{
		if (g_installed)
			return true;
		const HMODULE client = GetModuleHandleW(L"client.dll");
		if (!client)
		{
			why = "client.dll isn't loaded";
			return false;
		}
		auto* base = reinterpret_cast<unsigned char*>(client);
		auto** think = reinterpret_cast<void**>(base + kAddonsThinkEntry);
		auto** step = reinterpret_cast<void**>(base + kItemStepEntry);
		MEMORY_BASIC_INFORMATION a = {}, b = {};
		if (!VirtualQuery(think, &a, sizeof(a)) || a.State != MEM_COMMIT || !VirtualQuery(step, &b, sizeof(b)) || b.State != MEM_COMMIT
			|| *think != base + kAddonsThink || *step != base + kItemStep)
		{
			why = "not the client.dll build this was made for";
			return false;
		}
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		g_freq = f.QuadPart;
		g_think = reinterpret_cast<ThinkFn>(*think);
		DWORD old = 0;
		if (!VirtualProtect(think, sizeof(void*), PAGE_READWRITE, &old))
		{
			why = "its table couldn't be written";
			return false;
		}
		*think = reinterpret_cast<void*>(&HookThink);
		VirtualProtect(think, sizeof(void*), old, &old);
		g_installed = true;
		return true;
	}

	void SetOn(bool on)
	{
		g_on = on && g_installed;
	}

	std::string Log()
	{
		std::string out;
		const size_t n = g_snapNext.load(), first = n > kSnaps ? n - kSnaps : 0;
		long long prev = 0;
		char line[200];
		for (size_t i = first; i < n; ++i)
		{
			const Snap& s = g_snaps[i % kSnaps];
			// Only calls where something is going on.
			if (!s.queue[0] && !s.queue[1] && !s.current[0] && !s.current[1] && !s.pending[0] && !s.pending[1] && !s.request[0] && !s.request[1]
				&& s.remaining[0] == s.remaining[1])
				continue;
			std::snprintf(line, sizeof(line), "+%5.1f ms t%u: rem %d>%d queue %u>%u cur %d>%d pend %u>%u req %d>%d\n",
				prev ? static_cast<double>(s.at - prev) * 1000.0 / static_cast<double>(g_freq) : 0.0, s.thread, s.remaining[0], s.remaining[1],
				s.queue[0], s.queue[1], s.current[0], s.current[1], s.pending[0], s.pending[1], s.request[0], s.request[1]);
			prev = s.at;
			out += line;
		}
		return out;
	}

	std::string Describe()
	{
		if (!g_installed)
			return "not in place";
		char line[400];
		std::snprintf(line, sizeof(line), "%s: %llu items done early (%.1f ms each), in %llu frames; stopped: %llu no item finished, %llu an item current, "
			"%llu queue empty, %llu details pending, %llu request in flight",
			g_on.load() ? "on" : "off", static_cast<unsigned long long>(g_extraCalls.load()),
			g_extraCalls.load() ? static_cast<double>(g_extraTicks.load()) * 1000.0 / static_cast<double>(g_freq) / static_cast<double>(g_extraCalls.load()) : 0.0,
			static_cast<unsigned long long>(g_frames.load()),
			static_cast<unsigned long long>(g_stops[0].load()), static_cast<unsigned long long>(g_stops[1].load()),
			static_cast<unsigned long long>(g_stops[2].load()), static_cast<unsigned long long>(g_stops[3].load()),
			static_cast<unsigned long long>(g_stops[4].load()));
		return line;
	}
#else
	bool Install(std::string& why)
	{
		why = "64-bit only";
		return false;
	}
	void SetOn(bool) {}
	std::string Log() { return std::string(); }
	std::string Describe() { return "64-bit only"; }
#endif
}
