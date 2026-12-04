#include "workshop_fast.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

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
		// CServerAddons' table is found by its RTTI name, so a rebuilt client.dll that
		// moved it still works (its rva was 0x63e6c8 on 2026-11-30, 0x63e728 on 12.03).
		// Its Think must still read the fields below, or it's left alone.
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

	namespace
	{
		struct Section
		{
			unsigned char* begin = nullptr;
			size_t size = 0;
			bool Has(const void* p, size_t n) const
			{
				auto* c = static_cast<const unsigned char*>(p);
				return c >= begin && c + n <= begin + size;
			}
		};

		Section FindSection(unsigned char* base, const char* name)
		{
			auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
			auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
			IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
			for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s)
				if (std::strncmp(reinterpret_cast<const char*>(s->Name), name, IMAGE_SIZEOF_SHORT_NAME) == 0)
					return Section{ base + s->VirtualAddress, s->Misc.VirtualSize };
			return Section{};
		}

		// A class's table slot through MSVC RTTI: the type's name in .data, its
		// complete object locator in .rdata (signature 1, offset 0, type and self
		// rva), and the table right after the pointer to that locator.
		void** FindSlot(unsigned char* base, const char* typeName, int slot)
		{
			const Section data = FindSection(base, ".data"), rdata = FindSection(base, ".rdata");
			if (!data.begin || !rdata.begin)
				return nullptr;
			const size_t len = std::strlen(typeName) + 1;
			unsigned char* name = nullptr;
			for (unsigned char* p = data.begin; p + len <= data.begin + data.size; ++p)
				if (std::memcmp(p, typeName, len) == 0)
				{
					name = p;
					break;
				}
			if (!name)
				return nullptr;
			const uint32_t type = static_cast<uint32_t>(name - 16 - base);
			void** found = nullptr;
			for (unsigned char* p = rdata.begin; p + 24 <= rdata.begin + rdata.size; p += 4)
			{
				const auto* col = reinterpret_cast<const uint32_t*>(p);
				const uint32_t self = static_cast<uint32_t>(p - base);
				if (col[0] != 1 || col[1] != 0 || col[3] != type || col[5] != self)
					continue;
				const uint64_t ref = reinterpret_cast<uint64_t>(p);
				for (unsigned char* q = rdata.begin; q + 8 * (slot + 2) <= rdata.begin + rdata.size; q += 8)
					if (*reinterpret_cast<const uint64_t*>(q) == ref)
					{
						if (found)
							return nullptr;   // more than one table: don't guess
						found = reinterpret_cast<void**>(q + 8) + slot;
					}
			}
			return found;
		}

		// The code reads [rcx+disp] for each field Think must still use.
		bool ReadsFields(const unsigned char* fn)
		{
			bool d28 = false, d5c = false, d88 = false;
			for (int i = 0; i < 0x80; ++i)
			{
				const unsigned char m = fn[i];
				if ((m & 0xC7) == 0x41)
				{
					d28 |= fn[i + 1] == kPendingDetails;
					d5c |= fn[i + 1] == kRemaining;
				}
				else if ((m & 0xC7) == 0x81 && *reinterpret_cast<const uint32_t*>(fn + i + 1) == kRequest)
					d88 = true;
			}
			return d28 && d5c && d88;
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
		const Section text = FindSection(base, ".text");
		void** think = FindSlot(base, ".?AVCServerAddons@@", 1);
		if (!think)
		{
			why = "CServerAddons' table wasn't found";
			return false;
		}
		if (!text.Has(*think, 0x90) || !ReadsFields(static_cast<const unsigned char*>(*think)))
		{
			why = "CServerAddons::Think isn't as expected (a different client.dll build)";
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
