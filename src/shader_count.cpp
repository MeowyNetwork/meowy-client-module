#include "shader_count.h"

#include <atomic>
#include <mutex>
#include <unordered_set>

namespace shader_count
{
	namespace
	{
		constexpr size_t kMaxWords = 1u << 18;      // 1 MB of code: far past any real shader
		constexpr size_t kMaxDistinct = 100000;

		std::mutex g_lock;   // the set
		std::unordered_set<uint64_t> g_seen;
		std::atomic<uint64_t> g_made{ 0 }, g_distinct{ 0 }, g_vertex{ 0 }, g_pixel{ 0 }, g_bytes{ 0 };
		std::atomic<long long> g_makeTicks{ 0 };

		uint64_t Fnv(const uint32_t* code, size_t words)
		{
			uint64_t h = 1469598103934665603ULL;
			const auto* bytes = reinterpret_cast<const unsigned char*>(code);
			for (size_t i = 0; i < words * 4; ++i)
			{
				h ^= bytes[i];
				h *= 1099511628211ULL;
			}
			return h;
		}
	}

	namespace detail
	{
		size_t ShaderWords(const uint32_t* code, size_t max)
		{
			if (!code || max < 2)
				return 0;
			// [0] is the version token; then instructions until the end token.
			size_t i = 1;
			while (i < max)
			{
				const uint32_t token = code[i];
				if (token == 0x0000FFFF)
					return i + 1;
				if ((token & 0xFFFF) == 0xFFFE)
				{
					// A comment: its length in words is in bits 16 to 30.
					i += 1 + ((token >> 16) & 0x7FFF);
					continue;
				}
				++i;
			}
			return 0;
		}

		bool Note(const uint32_t* code, size_t words, bool pixel)
		{
			g_made.fetch_add(1, std::memory_order_relaxed);
			if (!code || words == 0)
				return false;
			const uint64_t hash = Fnv(code, words) ^ (pixel ? 0x9E3779B97F4A7C15ULL : 0);
			bool fresh = false;
			try
			{
				std::lock_guard<std::mutex> lock(g_lock);
				if (g_seen.size() < kMaxDistinct)
					fresh = g_seen.insert(hash).second;
			}
			catch (...)
			{
				return false;   // out of memory: counted as made, not as new
			}
			if (fresh)
			{
				g_distinct.fetch_add(1, std::memory_order_relaxed);
				(pixel ? g_pixel : g_vertex).fetch_add(1, std::memory_order_relaxed);
				g_bytes.fetch_add(words * 4, std::memory_order_relaxed);
			}
			return fresh;
		}

		void Reset()
		{
			std::lock_guard<std::mutex> lock(g_lock);
			g_seen.clear();
			g_made = 0;
			g_distinct = 0;
			g_vertex = 0;
			g_pixel = 0;
			g_bytes = 0;
			g_makeTicks = 0;
		}
	}
}

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define CINTERFACE   // the vtable as a struct: the slots by name, not by number
#define COBJMACROS
#include <windows.h>
#include <initguid.h>   // the two interface ids are defined here, not linked in
#include <d3d9.h>

#include "pe_image.h"

namespace shader_count
{
	namespace
	{
		using CreateVsFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, IDirect3DVertexShader9**);
		using CreatePsFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);

		constexpr size_t kSlots = sizeof(IDirect3DDevice9ExVtbl) / sizeof(void*);   // the longer of the two interfaces
		constexpr size_t kPlainSlots = sizeof(IDirect3DDevice9Vtbl) / sizeof(void*);

		void* g_device = nullptr;             // the device that is hooked
		void** g_vtable = nullptr;            // its own table of calls
		bool g_inPlace = false;               // two entries of that table were replaced (else: the object points at g_copy)
		void** g_copy = nullptr;              // [0] is the slot before the vtable, then the slots
		CreateVsFn g_createVs = nullptr;
		CreatePsFn g_createPs = nullptr;
		long long g_ticksPerSecond = 1;

		long long Ticks()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return t.QuadPart;
		}

		// Nothing may leave a hook into the game's code: the count is the only thing at stake.
		void NoteGuarded(const DWORD* code, bool pixel)
		{
			__try
			{
				const size_t words = detail::ShaderWords(reinterpret_cast<const uint32_t*>(code), kMaxWords);
				detail::Note(reinterpret_cast<const uint32_t*>(code), words, pixel);
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
			}
		}

		HRESULT STDMETHODCALLTYPE HookCreateVs(IDirect3DDevice9* self, const DWORD* code, IDirect3DVertexShader9** out)
		{
			const long long began = Ticks();
			const HRESULT hr = g_createVs(self, code, out);
			g_makeTicks.fetch_add(Ticks() - began, std::memory_order_relaxed);
			if (SUCCEEDED(hr))
				NoteGuarded(code, false);
			return hr;
		}

		HRESULT STDMETHODCALLTYPE HookCreatePs(IDirect3DDevice9* self, const DWORD* code, IDirect3DPixelShader9** out)
		{
			const long long began = Ticks();
			const HRESULT hr = g_createPs(self, code, out);
			g_makeTicks.fetch_add(Ticks() - began, std::memory_order_relaxed);
			if (SUCCEEDED(hr))
				NoteGuarded(code, true);
			return hr;
		}

		// Committed memory of a loaded module's image at p for len bytes.
		bool InImage(const void* p, size_t len)
		{
			MEMORY_BASIC_INFORMATION info = {};
			if (!p || VirtualQuery(p, &info, sizeof(info)) != sizeof(info))
				return false;
			const auto a = reinterpret_cast<uintptr_t>(p);
			const auto base = reinterpret_cast<uintptr_t>(info.BaseAddress);
			return info.State == MEM_COMMIT && info.Type == MEM_IMAGE && a + len <= base + info.RegionSize;
		}

		// Readable, committed, private memory at p for len bytes (a heap object, not code or a mapped file).
		bool HeapLike(const void* p, size_t len, MEMORY_BASIC_INFORMATION& cache)
		{
			const auto a = reinterpret_cast<uintptr_t>(p);
			const auto lo = reinterpret_cast<uintptr_t>(cache.BaseAddress);
			if (!(cache.RegionSize != 0 && a >= lo && a + len <= lo + cache.RegionSize))
			{
				if (VirtualQuery(p, &cache, sizeof(cache)) != sizeof(cache))
				{
					cache.RegionSize = 0;
					return false;
				}
				const auto base = reinterpret_cast<uintptr_t>(cache.BaseAddress);
				if (a + len > base + cache.RegionSize)
					return false;
			}
			const DWORD protect = cache.Protect & 0xFF;
			return cache.State == MEM_COMMIT && cache.Type == MEM_PRIVATE && (protect == PAGE_READWRITE || protect == PAGE_EXECUTE_READWRITE);
		}

		// What tells a Direct3D 9 device from every other object: its first three
		// calls (QueryInterface, AddRef, Release) are the device class's own.
		// Learned from throwaway devices of our own (one made the plain way, one
		// the Ex way) on a window that is never shown; nothing is ever called on
		// an object that isn't known to be a device. Windows gives each device a
		// table of calls of its own, so the table's address says nothing: what it
		// starts with does. FPU_PRESERVE: making a device must not change how
		// this thread does its arithmetic.
		struct Signature
		{
			void* first[3];
		};

		size_t DeviceSignatures(Signature* out, size_t max)
		{
			size_t n = 0;
			// From the d3d9.dll the game already has, by name: the pack doesn't
			// import Direct3D, and never loads it somewhere it isn't.
			const HMODULE d3dDll = GetModuleHandleW(L"d3d9.dll");
			if (!d3dDll)
				return 0;
			using Create9Fn = IDirect3D9*(WINAPI*)(UINT);
			using Create9ExFn = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
			const auto create9 = reinterpret_cast<Create9Fn>(GetProcAddress(d3dDll, "Direct3DCreate9"));
			const auto create9Ex = reinterpret_cast<Create9ExFn>(GetProcAddress(d3dDll, "Direct3DCreate9Ex"));
			WNDCLASSW wc = {};
			wc.lpfnWndProc = DefWindowProcW;
			wc.hInstance = GetModuleHandleW(nullptr);
			wc.lpszClassName = L"MeowyShaderCountProbe";
			RegisterClassW(&wc);
			const HWND wnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
			if (!wnd)
			{
				UnregisterClassW(wc.lpszClassName, wc.hInstance);
				return 0;
			}
			D3DPRESENT_PARAMETERS pp = {};
			pp.Windowed = TRUE;
			pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
			pp.BackBufferFormat = D3DFMT_UNKNOWN;
			pp.BackBufferWidth = 1;
			pp.BackBufferHeight = 1;
			pp.hDeviceWindow = wnd;
			const DWORD flags = D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE | D3DCREATE_NOWINDOWCHANGES | D3DCREATE_MULTITHREADED;
			auto add = [&](void* device) {
				void** vtable = *static_cast<void***>(device);
				Signature sig = { { vtable[0], vtable[1], vtable[2] } };
				if (!InImage(sig.first[0], 1) || !InImage(sig.first[1], 1) || !InImage(sig.first[2], 1))
					return;
				for (size_t i = 0; i < n; ++i)
					if (std::memcmp(&out[i], &sig, sizeof(sig)) == 0)
						return;
				if (n < max)
					out[n++] = sig;
			};
			if (IDirect3D9* d3d = create9 ? create9(D3D_SDK_VERSION) : nullptr)
			{
				IDirect3DDevice9* device = nullptr;
				D3DPRESENT_PARAMETERS mine = pp;
				if (SUCCEEDED(d3d->lpVtbl->CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, flags, &mine, &device)) && device)
				{
					add(device);
					device->lpVtbl->Release(device);
				}
				d3d->lpVtbl->Release(d3d);
			}
			IDirect3D9Ex* d3dEx = nullptr;
			if (create9Ex && SUCCEEDED(create9Ex(D3D_SDK_VERSION, &d3dEx)) && d3dEx)
			{
				IDirect3DDevice9Ex* device = nullptr;
				D3DPRESENT_PARAMETERS mine = pp;
				if (SUCCEEDED(d3dEx->lpVtbl->CreateDeviceEx(d3dEx, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, flags, &mine, nullptr, &device)) && device)
				{
					add(device);
					device->lpVtbl->Release(device);
				}
				d3dEx->lpVtbl->Release(d3dEx);
			}
			DestroyWindow(wnd);
			UnregisterClassW(wc.lpszClassName, wc.hInstance);
			return n;
		}

		// Committed memory that can be read, at p for len bytes.
		bool Readable(const void* p, size_t len)
		{
			MEMORY_BASIC_INFORMATION info = {};
			if (!p || VirtualQuery(p, &info, sizeof(info)) != sizeof(info))
				return false;
			const auto a = reinterpret_cast<uintptr_t>(p);
			const auto base = reinterpret_cast<uintptr_t>(info.BaseAddress);
			const DWORD protect = info.Protect & 0xFF;
			return info.State == MEM_COMMIT && !(info.Protect & PAGE_GUARD) && protect != PAGE_NOACCESS && protect != 0 && a + len <= base + info.RegionSize;
		}

		bool IsDevice(void* p, const Signature* sigs, size_t count, MEMORY_BASIC_INFORMATION& cache)
		{
			if (!p || (reinterpret_cast<uintptr_t>(p) % sizeof(void*)) != 0 || !HeapLike(p, sizeof(void*), cache))
				return false;
			Signature seen = {};
			__try
			{
				void** vtable = *static_cast<void***>(p);
				if (reinterpret_cast<uintptr_t>(vtable) < 0x10000 || (reinterpret_cast<uintptr_t>(vtable) % sizeof(void*)) != 0)
					return false;
				// The first three of a few thousand candidates decide; only a match is checked further.
				seen.first[0] = vtable[0];
				bool any = false;
				for (size_t i = 0; i < count; ++i)
					any = any || sigs[i].first[0] == seen.first[0];
				if (!any)
					return false;
				seen.first[1] = vtable[1];
				seen.first[2] = vtable[2];
				if (!Readable(vtable, kPlainSlots * sizeof(void*)))
					return false;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
			for (size_t i = 0; i < count; ++i)
				if (std::memcmp(&sigs[i], &seen, sizeof(seen)) == 0)
					return true;
			return false;
		}

		// One entry of a table of calls, replaced only if it is still what was seen.
		bool SwapEntry(void** slot, void* expected, void* with)
		{
			__try
			{
				return InterlockedCompareExchangePointer(slot, with, expected) == expected;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}

		const size_t kVsSlot = offsetof(IDirect3DDevice9Vtbl, CreateVertexShader) / sizeof(void*);
		const size_t kPsSlot = offsetof(IDirect3DDevice9Vtbl, CreatePixelShader) / sizeof(void*);

		// Whether the two entries replaced in the device's own table are still ours.
		bool StillOurs()
		{
			__try
			{
				return g_vtable && g_vtable[kVsSlot] == reinterpret_cast<void*>(&HookCreateVs) && g_vtable[kPsSlot] == reinterpret_cast<void*>(&HookCreatePs);
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}
	}

	namespace detail
	{
		void* FindDeviceIn(void* module)
		{
			const HMODULE holder = static_cast<HMODULE>(module);
			const IMAGE_NT_HEADERS* nt = pe_image::Headers(holder);
			if (!nt)
				return nullptr;
			Signature sigs[4];
			const size_t known = DeviceSignatures(sigs, 4);
			if (known == 0)
				return nullptr;
			MEMORY_BASIC_INFORMATION cache = {};
			MEMORY_BASIC_INFORMATION inner = {};
			const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
			for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++sec)
			{
				if (!(sec->Characteristics & IMAGE_SCN_MEM_WRITE))
					continue;
				auto* words = reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(holder) + sec->VirtualAddress);
				const size_t count = sec->Misc.VirtualSize / sizeof(void*);
				for (size_t i = 0; i < count; ++i)
				{
					void* p = words[i];
					if (reinterpret_cast<uintptr_t>(p) < 0x10000)
						continue;
					if (IsDevice(p, sigs, known, cache))
						return p;
					// One step on: an object of the module's own that holds the device.
					if ((reinterpret_cast<uintptr_t>(p) % sizeof(void*)) != 0 || !HeapLike(p, 32 * sizeof(void*), cache))
						continue;
					void** object = static_cast<void**>(p);
					for (size_t k = 0; k < 32; ++k)
					{
						void* q = nullptr;
						__try
						{
							q = object[k];
						}
						__except (EXCEPTION_EXECUTE_HANDLER)
						{
							break;
						}
						if (reinterpret_cast<uintptr_t>(q) >= 0x10000 && IsDevice(q, sigs, known, inner))
							return q;
					}
				}
			}
			return nullptr;
		}

		bool Hook(void* device, std::string& why)
		{
			if (g_device)
			{
				why = "already in place";
				return true;
			}
			if (!device)
			{
				why = "no Direct3D 9 device";
				return false;
			}
			void** vtable = *static_cast<void***>(device);
			if (!Readable(vtable, kPlainSlots * sizeof(void*)))
			{
				why = "the device's table of calls can't be read";
				return false;
			}
			void* const vs = vtable[kVsSlot];
			void* const ps = vtable[kPsSlot];
			// The two calls must be a DLL's own code (d3d9.dll's, or a wrapper's): not
			// something another tool wrote into memory.
			if (!InImage(vs, 1) || !InImage(ps, 1))
			{
				why = "the device's shader calls aren't in a DLL (another program hooks them)";
				return false;
			}
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			g_ticksPerSecond = f.QuadPart > 0 ? f.QuadPart : 1;
			g_createVs = reinterpret_cast<CreateVsFn>(vs);
			g_createPs = reinterpret_cast<CreatePsFn>(ps);
			MEMORY_BASIC_INFORMATION info = {};
			VirtualQuery(vtable, &info, sizeof(info));
			if (info.Type == MEM_PRIVATE && (info.Protect & 0xFF) == PAGE_READWRITE)
			{
				// Current Windows: the device has a table of its own, in its own
				// memory, which Direct3D itself rewrites as the device's state
				// changes. Pointing the device at a copy would hide those rewrites,
				// so the two entries are replaced where they are. No other device
				// shares this table, and no code or DLL data changes.
				if (!SwapEntry(&vtable[kVsSlot], vs, reinterpret_cast<void*>(&HookCreateVs)))
				{
					why = "the device changed while the hook went in";
					return false;
				}
				if (!SwapEntry(&vtable[kPsSlot], ps, reinterpret_cast<void*>(&HookCreatePs)))
				{
					SwapEntry(&vtable[kVsSlot], reinterpret_cast<void*>(&HookCreateVs), vs);
					why = "the device changed while the hook went in";
					return false;
				}
				g_inPlace = true;
			}
			else if (info.Type == MEM_IMAGE)
			{
				// Older Windows: every device shares d3d9.dll's one table. That is not
				// touched: this device is pointed at a copy with the two entries replaced.
				// The Ex interface is 15 slots longer: copied only if the object has it.
				size_t slots = kPlainSlots;
				{
					auto* unknown = static_cast<IUnknown*>(device);
					IDirect3DDevice9Ex* ex = nullptr;
					if (SUCCEEDED(unknown->lpVtbl->QueryInterface(unknown, IID_IDirect3DDevice9Ex, reinterpret_cast<void**>(&ex))) && ex)
					{
						if (static_cast<void*>(ex) == device)
							slots = kSlots;
						ex->lpVtbl->Release(ex);
					}
				}
				if (!InImage(vtable - 1, (slots + 1) * sizeof(void*)))
				{
					why = "the device's table of calls is shorter than expected";
					return false;
				}
				void** copy = static_cast<void**>(VirtualAlloc(nullptr, (kSlots + 1) * sizeof(void*), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
				if (!copy)
				{
					why = "out of memory";
					return false;
				}
				std::memcpy(copy, vtable - 1, (slots + 1) * sizeof(void*));
				copy[1 + kVsSlot] = reinterpret_cast<void*>(&HookCreateVs);
				copy[1 + kPsSlot] = reinterpret_cast<void*>(&HookCreatePs);
				DWORD old = 0;
				VirtualProtect(copy, (kSlots + 1) * sizeof(void*), PAGE_READONLY, &old);
				if (InterlockedCompareExchangePointer(static_cast<PVOID*>(device), copy + 1, vtable) != vtable)
				{
					VirtualFree(copy, 0, MEM_RELEASE);
					why = "the device changed while the hook went in";
					return false;
				}
				g_copy = copy;
				g_inPlace = false;
			}
			else
			{
				why = "the device's table of calls is somewhere unexpected";
				return false;
			}
			g_device = device;
			g_vtable = vtable;
			return true;
		}
	}

	bool Install(std::string& why)
	{
		if (g_device)
			return true;
		const HMODULE shaderApi = GetModuleHandleW(L"shaderapidx9.dll");
		if (!shaderApi)
		{
			why = "shaderapidx9.dll isn't loaded";
			return false;
		}
		if (!GetModuleHandleW(L"d3d9.dll"))
		{
			why = "d3d9.dll isn't loaded";
			return false;
		}
		void* device = detail::FindDeviceIn(shaderApi);
		if (!device)
		{
			why = "the game's Direct3D 9 device wasn't found";
			return false;
		}
		return detail::Hook(device, why);
	}

	bool Uninstall()
	{
		if (!g_device)
			return true;
		if (g_inPlace)
		{
			// Each entry goes back only if it is still ours: Direct3D may have
			// rewritten its table since, and then there is nothing to take out.
			SwapEntry(&g_vtable[kVsSlot], reinterpret_cast<void*>(&HookCreateVs), reinterpret_cast<void*>(g_createVs));
			SwapEntry(&g_vtable[kPsSlot], reinterpret_cast<void*>(&HookCreatePs), reinterpret_cast<void*>(g_createPs));
		}
		else
		{
			// The copy is left allocated: a call already under way may still be reading it.
			__try
			{
				if (InterlockedCompareExchangePointer(static_cast<PVOID*>(g_device), g_vtable, g_copy + 1) != g_copy + 1)
					return false;   // someone else swapped it since: leave theirs
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
			}
		}
		g_device = nullptr;
		g_vtable = nullptr;
		return true;
	}

	bool Installed()
	{
		return g_device != nullptr;
	}

	Totals Read()
	{
		Totals t;
		t.made = g_made.load();
		t.distinct = g_distinct.load();
		t.vertex = g_vertex.load();
		t.pixel = g_pixel.load();
		t.bytes = g_bytes.load();
		t.makeMs = static_cast<double>(g_makeTicks.load()) * 1000.0 / static_cast<double>(g_ticksPerSecond);
		return t;
	}

	std::string Describe()
	{
		if (!g_device)
			return "not in place";
		// Direct3D rewrites a device's table when its state changes kind: the two entries may be its own again.
		const bool still = !g_inPlace || StillOurs();
		const Totals t = Read();
		char buf[320];
		wsprintfA(buf, "%s: %u shaders made, %u distinct (%u vertex, %u pixel), %u KB of code, %u ms making them",
			still ? "in place" : "no longer in place (Direct3D rewrote its table)",
			static_cast<unsigned>(t.made), static_cast<unsigned>(t.distinct), static_cast<unsigned>(t.vertex), static_cast<unsigned>(t.pixel),
			static_cast<unsigned>(t.bytes / 1024), static_cast<unsigned>(t.makeMs));
		return buf;
	}
}

#else

namespace shader_count
{
	namespace detail
	{
		void* FindDeviceIn(void*) { return nullptr; }
		bool Hook(void*, std::string& why) { why = "unsupported"; return false; }
	}
	bool Install(std::string& why) { why = "unsupported"; return false; }
	bool Uninstall() { return true; }
	bool Installed() { return false; }
	Totals Read() { return Totals(); }
	std::string Describe() { return "unsupported"; }
}

#endif
