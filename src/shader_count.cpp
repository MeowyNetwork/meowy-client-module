#include "shader_count.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <vector>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace shader_count
{
	namespace
	{
		constexpr size_t kMaxWords = 1u << 18;      // 1 MB of code: far past any real shader
		constexpr size_t kMaxDistinct = 100000;
		constexpr size_t kMaxObjects = 400000;

		// One shader object the game made: what its code is, and whether anything was drawn with it.
		struct Entry
		{
			uint64_t hash = 0;
			uint32_t bytes = 0;
			bool pixel = false;
			// Drawn with: bit 0 without a user clip plane on, bit 1 with one. The
			// driver compiles the two apart (shader_warm_experiment mode 10).
			std::atomic<uint8_t> drawn{ 0 };
		};

		std::mutex g_lock;   // the sets, the objects
		std::unordered_set<uint64_t> g_seen, g_drawnSeen;
		std::deque<Entry> g_entries;                           // never shrinks: an entry's address is good for the session
		std::unordered_map<const void*, Entry*> g_objects;     // the newest object at each address
		// What the device is set to draw with. Set and read where the device is called from.
		std::atomic<Entry*> g_boundVertex{ nullptr }, g_boundPixel{ nullptr };
		std::atomic<uint64_t> g_drawn{ 0 }, g_drawnVertex{ 0 }, g_drawnPixel{ 0 }, g_drawnBytes{ 0 };
		std::unordered_set<uint64_t> g_warmHashes;   // under g_lock: the shaders the warming file has
		std::atomic<uint64_t> g_drawnWarmed{ 0 };     // first draws of a shader the file had
		std::atomic<long long> g_firstDrawTicks{ 0 };

		// Warming (shader_count.h, "Warming"). The code of every distinct shader
		// made this start (kept only while recording), and each first draw as the
		// pair of shaders it was made with: what a later start draws once.
		std::atomic<bool> g_recording{ false };
		std::unordered_map<uint64_t, std::vector<uint32_t>> g_code;   // under g_lock
		size_t g_codeBytes = 0;
		struct FirstPair
		{
			uint64_t vertex, pixel;   // 0: none
			uint32_t clip;            // the clip planes on (D3DRS_CLIPPLANEENABLE)
		};
		std::vector<FirstPair> g_firstPairs;   // under g_lock
		std::atomic<uint64_t> g_clipFirstDraws{ 0 };   // first draws with a clip plane on
		constexpr size_t kMaxCodeBytes = 32u << 20;
		constexpr size_t kMaxPairs = 20000;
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

		bool Note(const uint32_t* code, size_t words, bool pixel, const void* object)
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
				if (g_recording.load(std::memory_order_relaxed) && g_codeBytes + words * 4 <= kMaxCodeBytes && g_code.find(hash) == g_code.end())
				{
					g_code.emplace(hash, std::vector<uint32_t>(code, code + words));
					g_codeBytes += words * 4;
				}
				if (object && g_entries.size() < kMaxObjects)
				{
					// An address can be used again once its shader is released: the newest one counts.
					Entry& e = g_entries.emplace_back();
					e.hash = hash;
					e.bytes = static_cast<uint32_t>(words * 4);
					e.pixel = pixel;
					g_objects[object] = &e;
				}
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

		void Bind(const void* object, bool pixel)
		{
			Entry* entry = nullptr;
			if (object)
			{
				try
				{
					std::lock_guard<std::mutex> lock(g_lock);
					const auto it = g_objects.find(object);
					if (it != g_objects.end() && it->second->pixel == pixel)
						entry = it->second;
				}
				catch (...)
				{
				}
			}
			(pixel ? g_boundPixel : g_boundVertex).store(entry, std::memory_order_relaxed);
		}

		bool AnyBound()
		{
			return g_boundVertex.load(std::memory_order_relaxed) || g_boundPixel.load(std::memory_order_relaxed);
		}

		bool DrawIsFirst(bool clip)
		{
			const uint8_t bit = clip ? 2 : 1;
			const Entry* v = g_boundVertex.load(std::memory_order_relaxed);
			const Entry* p = g_boundPixel.load(std::memory_order_relaxed);
			return (v && !(v->drawn.load(std::memory_order_relaxed) & bit)) || (p && !(p->drawn.load(std::memory_order_relaxed) & bit));
		}

		void MarkDrawn(long long ticks, uint32_t clip)
		{
			const uint8_t bit = clip ? 2 : 1;
			g_firstDrawTicks.fetch_add(ticks, std::memory_order_relaxed);
			if (clip)
				g_clipFirstDraws.fetch_add(1, std::memory_order_relaxed);
			if (g_recording.load(std::memory_order_relaxed))
			{
				const Entry* v = g_boundVertex.load(std::memory_order_relaxed);
				const Entry* p = g_boundPixel.load(std::memory_order_relaxed);
				try
				{
					std::lock_guard<std::mutex> lock(g_lock);
					if (g_firstPairs.size() < kMaxPairs)
						g_firstPairs.push_back({ v ? v->hash : 0, p ? p->hash : 0, clip });
				}
				catch (...)
				{
				}
			}
			for (Entry* e : { g_boundVertex.load(std::memory_order_relaxed), g_boundPixel.load(std::memory_order_relaxed) })
			{
				// Counted once per shader, at its first draw of either kind.
				if (!e)
					continue;
				const uint8_t was = e->drawn.fetch_or(bit, std::memory_order_relaxed);
				if (was != 0)
					continue;
				bool fresh = false;
				try
				{
					std::lock_guard<std::mutex> lock(g_lock);
					fresh = g_drawnSeen.insert(e->hash).second;
				}
				catch (...)
				{
				}
				if (fresh)
				{
					bool warmed = false;
					try
					{
						std::lock_guard<std::mutex> lock(g_lock);
						warmed = g_warmHashes.count(e->hash) != 0;
					}
					catch (...)
					{
					}
					if (warmed)
						g_drawnWarmed.fetch_add(1, std::memory_order_relaxed);
					g_drawn.fetch_add(1, std::memory_order_relaxed);
					(e->pixel ? g_drawnPixel : g_drawnVertex).fetch_add(1, std::memory_order_relaxed);
					g_drawnBytes.fetch_add(e->bytes, std::memory_order_relaxed);
				}
			}
		}

		void Reset()
		{
			g_boundVertex = nullptr;
			g_boundPixel = nullptr;
			std::lock_guard<std::mutex> lock(g_lock);
			g_seen.clear();
			g_drawnSeen.clear();
			g_objects.clear();
			g_entries.clear();
			g_drawn = 0;
			g_drawnVertex = 0;
			g_drawnPixel = 0;
			g_drawnBytes = 0;
			g_drawnWarmed = 0;
			g_clipFirstDraws = 0;
			g_firstDrawTicks = 0;
			g_code.clear();
			g_codeBytes = 0;
			g_firstPairs.clear();
			g_made = 0;
			g_distinct = 0;
			g_vertex = 0;
			g_pixel = 0;
			g_bytes = 0;
			g_makeTicks = 0;
		}
	}
}


namespace shader_count
{
	// ---- The warming file ------------------------------------------------------
	namespace
	{
		constexpr uint32_t kMagic = 0x3257534D;   // "MSW2" (1 had no clip planes: read as nothing, started again)
		constexpr size_t kMaxFileBytes = 24u << 20;

		void Put32(std::string& out, uint32_t v)
		{
			out.append(reinterpret_cast<const char*>(&v), 4);
		}

		bool Get32(const std::string& in, size_t& at, uint32_t& v)
		{
			if (at + 4 > in.size())
				return false;
			std::memcpy(&v, in.data() + at, 4);
			at += 4;
			return true;
		}

		uint64_t HashOf(const WarmShader& s)
		{
			return Fnv(s.code.data(), s.code.size()) ^ (s.pixel ? 0x9E3779B97F4A7C15ULL : 0);
		}
	}

	namespace detail
	{
		std::string Serialize(const WarmSet& set)
		{
			std::string out;
			Put32(out, kMagic);
			Put32(out, static_cast<uint32_t>(set.shaders.size()));
			for (const WarmShader& sh : set.shaders)
			{
				Put32(out, sh.pixel ? 1 : 0);
				Put32(out, static_cast<uint32_t>(sh.code.size()));
				out.append(reinterpret_cast<const char*>(sh.code.data()), sh.code.size() * 4);
			}
			Put32(out, static_cast<uint32_t>(set.pairs.size()));
			for (const WarmPair& pr : set.pairs)
			{
				Put32(out, static_cast<uint32_t>(pr.vertex));
				Put32(out, static_cast<uint32_t>(pr.pixel));
				Put32(out, pr.clip);
			}
			return out;
		}

		bool ParseInto(const std::string& in, WarmSet& set)
		{
			if (in.size() > kMaxFileBytes)
				return false;
			size_t at = 0;
			uint32_t magic = 0, shaders = 0, pairs = 0;
			if (!Get32(in, at, magic) || magic != kMagic || !Get32(in, at, shaders) || shaders > kMaxWarmShaders)
				return false;
			for (uint32_t i = 0; i < shaders; ++i)
			{
				uint32_t pixel = 0, words = 0;
				if (!Get32(in, at, pixel) || pixel > 1 || !Get32(in, at, words) || words < 2 || words > (1u << 18) || at + words * 4ull > in.size())
					return false;
				WarmShader sh;
				sh.pixel = pixel == 1;
				sh.code.resize(words);
				std::memcpy(sh.code.data(), in.data() + at, words * 4ull);
				at += words * 4ull;
				// Only what reads as a whole shader of the kind it says: the version token and the end where it should be.
				const uint32_t kind = sh.code[0] >> 16;
				if ((sh.pixel ? kind != 0xFFFF : kind != 0xFFFE) || ShaderWords(sh.code.data(), words) != words)
					return false;
				set.shaders.push_back(std::move(sh));
			}
			if (!Get32(in, at, pairs) || pairs > kMaxWarmPairs)
				return false;
			for (uint32_t i = 0; i < pairs; ++i)
			{
				uint32_t v = 0, px = 0, clip = 0;
				if (!Get32(in, at, v) || !Get32(in, at, px) || !Get32(in, at, clip) || clip > 0x3F)
					return false;
				WarmPair pr;
				pr.vertex = static_cast<int32_t>(v);
				pr.pixel = static_cast<int32_t>(px);
				pr.clip = clip;
				const auto ok = [&](int32_t index, bool pixel) {
					return index == -1 || (index >= 0 && static_cast<uint32_t>(index) < shaders && set.shaders[static_cast<size_t>(index)].pixel == pixel);
				};
				if (!ok(pr.vertex, false) || !ok(pr.pixel, true) || (pr.vertex == -1 && pr.pixel == -1))
					return false;
				set.pairs.push_back(pr);
			}
			return at == in.size();
		}

		bool Parse(const std::string& in, WarmSet& set)
		{
			// All or nothing: what was read before a fault is not handed back.
			WarmSet read;
			const bool ok = ParseInto(in, read);
			set = ok ? std::move(read) : WarmSet();
			return ok;
		}

		WarmSet Merge(const WarmSet& newer, const WarmSet& older)
		{
			// Newest first; a pair already there isn't added again, and nothing past the limits is kept.
			WarmSet out;
			std::unordered_map<uint64_t, int32_t> index;
			std::unordered_set<uint64_t> seenPairs;
			auto take = [&](const WarmSet& from) {
				for (const WarmPair& pr : from.pairs)
				{
					int32_t ids[2] = { -1, -1 };
					uint64_t hashes[2] = { 0, 0 };
					const int32_t sides[2] = { pr.vertex, pr.pixel };
					for (int k = 0; k < 2; ++k)
						if (sides[k] >= 0)
							hashes[k] = HashOf(from.shaders[static_cast<size_t>(sides[k])]);
					const uint64_t key = (hashes[0] * 31 + hashes[1]) * 131 + pr.clip;
					if (seenPairs.count(key))
						continue;
					size_t adding = 0;
					for (int k = 0; k < 2; ++k)
						if (sides[k] >= 0 && !index.count(hashes[k]))
							++adding;
					if (out.shaders.size() + adding > kMaxWarmShaders || out.pairs.size() >= kMaxWarmPairs)
						return;
					for (int k = 0; k < 2; ++k)
					{
						if (sides[k] < 0)
							continue;
						const auto it = index.find(hashes[k]);
						if (it != index.end())
						{
							ids[k] = it->second;
							continue;
						}
						ids[k] = static_cast<int32_t>(out.shaders.size());
						index.emplace(hashes[k], ids[k]);
						out.shaders.push_back(from.shaders[static_cast<size_t>(sides[k])]);
					}
					seenPairs.insert(key);
					out.pairs.push_back({ ids[0], ids[1], pr.clip });
				}
			};
			take(newer);
			take(older);
			return out;
		}

		void SetRecording(bool on)
		{
			g_recording = on;
		}

		void NoteWarmSet(const WarmSet& set)
		{
			std::lock_guard<std::mutex> lock(g_lock);
			g_warmHashes.clear();
			for (const WarmShader& sh : set.shaders)
				g_warmHashes.insert(HashOf(sh));
		}

		WarmSet Recorded()
		{
			WarmSet out;
			std::lock_guard<std::mutex> lock(g_lock);
			std::unordered_map<uint64_t, int32_t> index;
			for (const auto& pr : g_firstPairs)
			{
				int32_t ids[2] = { -1, -1 };
				const uint64_t hashes[2] = { pr.vertex, pr.pixel };
				bool whole = true;
				for (int k = 0; k < 2; ++k)
				{
					if (!hashes[k])
						continue;
					const auto have = index.find(hashes[k]);
					if (have != index.end())
					{
						ids[k] = have->second;
						continue;
					}
					const auto code = g_code.find(hashes[k]);
					if (code == g_code.end())
					{
						whole = false;   // made before recording began: its code isn't known
						break;
					}
					WarmShader sh;
					sh.pixel = k == 1;
					sh.code = code->second;
					ids[k] = static_cast<int32_t>(out.shaders.size());
					index.emplace(hashes[k], ids[k]);
					out.shaders.push_back(std::move(sh));
				}
				if (whole && (ids[0] >= 0 || ids[1] >= 0))
					out.pairs.push_back({ ids[0], ids[1], pr.clip });
			}
			return out;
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
#include "file_util.h"
#include "dxvk.h"

namespace shader_count
{
	namespace
	{
		using CreateVsFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, IDirect3DVertexShader9**);
		using CreatePsFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
		using SetVsFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DVertexShader9*);
		using SetPsFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DPixelShader9*);
		using DrawFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
		using DrawIndexedFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
		using DrawUpFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
		using DrawIndexedUpFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
		using EndSceneFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
		using CreateTexFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
		using CreateCubeFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture9**, HANDLE*);
		using CreateVbFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
		using CreateIbFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);
		using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

		constexpr size_t kSlots = sizeof(IDirect3DDevice9ExVtbl) / sizeof(void*);   // the longer of the two interfaces
		constexpr size_t kPlainSlots = sizeof(IDirect3DDevice9Vtbl) / sizeof(void*);

		// The calls that go through here: where each is in the device's table, what
		// stands in for it, and the device's own (read again whenever Direct3D has
		// put its own back: see Rearm).
		enum Which { kCreateVs, kCreatePs, kSetVs, kSetPs, kDraw, kDrawIndexed, kDrawUp, kDrawIndexedUp, kEndScene, kReset,
			kCreateTex, kCreateCube, kCreateVb, kCreateIb, kHooks };
		struct HookSlot
		{
			size_t slot;
			void* hook;
			std::atomic<void*> original{ nullptr };
		};
		extern HookSlot g_hooks[kHooks];

		template <typename Fn>
		Fn Original(Which which)
		{
			return reinterpret_cast<Fn>(g_hooks[which].original.load(std::memory_order_relaxed));
		}

		void* g_device = nullptr;             // the device that is hooked
		void** g_vtable = nullptr;            // its own table of calls
		bool g_inPlace = false;               // entries of that table were replaced (else: the object points at g_copy)
		void** g_copy = nullptr;              // detail::kTableBefore words before the vtable, then its slots and the class's calls after them
		std::atomic<unsigned> g_rearmed{ 0 };
		std::atomic<unsigned> g_resets{ 0 };   // the device was Reset: the driver dropped what it had compiled
		long long g_ticksPerSecond = 1;

		long long Ticks()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return t.QuadPart;
		}

		// --- A join's Direct3D work (JoinBegin): counted from any thread ----------
		enum JoinKind { kJFrame, kJDraw, kJFirstDraw, kJShader, kJTex, kJCube, kJVb, kJIb, kJVbReused, kJKinds };
		constexpr int kJoinPhases = 48;
		std::atomic<int> g_joinPhase{ -1 };   // the bucket now, -1: not counting
		std::atomic<uint64_t> g_jCount[kJoinPhases][kJKinds];
		std::atomic<uint64_t> g_jTicks[kJoinPhases][kJKinds];
		std::atomic<uint64_t> g_jSize[kJoinPhases][kJKinds];   // textures: pixels of the top level (cube: x6); buffers: bytes
		std::vector<std::string> g_joinLabels;                    // main thread

		// The join's vertex buffers by how they were asked for (usage, pool, FVF):
		// count, time, smallest and largest. At most kVbKinds kinds; more go uncounted.
		struct VbKind
		{
			DWORD usage = 0, fvf = 0;
			D3DPOOL pool = D3DPOOL_DEFAULT;
			uint32_t count = 0, minLength = 0, maxLength = 0;
			long long ticks = 0;
			std::string phase;   // where the first of them was made
		};
		constexpr size_t kVbKinds = 8;
		std::mutex g_vbLock;
		std::vector<VbKind> g_vbKinds;

		void NoteVbKind(DWORD usage, DWORD fvf, D3DPOOL pool, UINT length, long long ticks)
		{
			std::lock_guard<std::mutex> lock(g_vbLock);
			for (VbKind& k : g_vbKinds)
			{
				if (k.usage == usage && k.fvf == fvf && k.pool == pool)
				{
					++k.count;
					k.ticks += ticks;
					k.minLength = length < k.minLength ? length : k.minLength;
					k.maxLength = length > k.maxLength ? length : k.maxLength;
					return;
				}
			}
			if (g_vbKinds.size() >= kVbKinds)
				return;
			VbKind k;
			k.usage = usage;
			k.fvf = fvf;
			k.pool = pool;
			k.count = 1;
			k.ticks = ticks;
			k.minLength = k.maxLength = length;
			const int p = g_joinPhase.load();
			k.phase = p >= 0 && p < static_cast<int>(g_joinLabels.size()) ? g_joinLabels[p] : std::string("?");
			g_vbKinds.push_back(k);
		}

		inline bool JoinOn()
		{
			return g_joinPhase.load(std::memory_order_relaxed) >= 0;
		}

		void JoinNote(JoinKind kind, long long ticks, uint64_t size)
		{
			const int p = g_joinPhase.load(std::memory_order_relaxed);
			if (p < 0 || p >= kJoinPhases)
				return;
			g_jCount[p][kind].fetch_add(1, std::memory_order_relaxed);
			if (ticks > 0)
				g_jTicks[p][kind].fetch_add(static_cast<uint64_t>(ticks), std::memory_order_relaxed);
			if (size)
				g_jSize[p][kind].fetch_add(size, std::memory_order_relaxed);
		}

		// Nothing may leave a hook into the game's code: the count is the only thing at stake.
		void NoteGuarded(const DWORD* code, bool pixel, const void* object)
		{
			__try
			{
				const size_t words = detail::ShaderWords(reinterpret_cast<const uint32_t*>(code), kMaxWords);
				detail::Note(reinterpret_cast<const uint32_t*>(code), words, pixel, object);
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
			}
		}

		HRESULT STDMETHODCALLTYPE HookCreateVs(IDirect3DDevice9* self, const DWORD* code, IDirect3DVertexShader9** out)
		{
			const long long began = Ticks();
			const HRESULT hr = Original<CreateVsFn>(kCreateVs)(self, code, out);
			const long long took = Ticks() - began;
			g_makeTicks.fetch_add(took, std::memory_order_relaxed);
			JoinNote(kJShader, took, 0);
			if (SUCCEEDED(hr))
				NoteGuarded(code, false, out ? *out : nullptr);
			return hr;
		}

		HRESULT STDMETHODCALLTYPE HookCreatePs(IDirect3DDevice9* self, const DWORD* code, IDirect3DPixelShader9** out)
		{
			const long long began = Ticks();
			const HRESULT hr = Original<CreatePsFn>(kCreatePs)(self, code, out);
			const long long took = Ticks() - began;
			g_makeTicks.fetch_add(took, std::memory_order_relaxed);
			JoinNote(kJShader, took, 0);
			if (SUCCEEDED(hr))
				NoteGuarded(code, true, out ? *out : nullptr);
			return hr;
		}

		HRESULT STDMETHODCALLTYPE HookSetVs(IDirect3DDevice9* self, IDirect3DVertexShader9* shader)
		{
			detail::Bind(shader, false);
			return Original<SetVsFn>(kSetVs)(self, shader);
		}

		HRESULT STDMETHODCALLTYPE HookSetPs(IDirect3DDevice9* self, IDirect3DPixelShader9* shader)
		{
			detail::Bind(shader, true);
			return Original<SetPsFn>(kSetPs)(self, shader);
		}

		// A draw with a shader nothing was drawn with before: that is when the driver
		// compiles it. The call is timed (it may or may not wait for the compile).
		// The clip planes on now: read only while a bound shader may be new.
		uint32_t ClipNow(IDirect3DDevice9* self)
		{
			DWORD clip = 0;
			return SUCCEEDED(self->lpVtbl->GetRenderState(self, D3DRS_CLIPPLANEENABLE, &clip)) ? static_cast<uint32_t>(clip) : 0;
		}

		// A draw with a shader nothing was drawn with before (in this clip state):
		// that is when the driver compiles it. The call is timed.
#define MEOWY_FIRST_DRAW(call)                                   \
		if (JoinOn())                                            \
			JoinNote(kJDraw, 0, 0);                              \
		if (!detail::AnyBound())                                 \
			return call;                                         \
		const uint32_t clip = ClipNow(self);                     \
		if (!detail::DrawIsFirst(clip != 0))                     \
			return call;                                         \
		const long long began = Ticks();                         \
		const HRESULT hr = call;                                 \
		const long long took = Ticks() - began;                  \
		detail::MarkDrawn(took, clip);                           \
		JoinNote(kJFirstDraw, took, 0);                          \
		return hr;

		HRESULT STDMETHODCALLTYPE HookDraw(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, UINT start, UINT count)
		{
			MEOWY_FIRST_DRAW(Original<DrawFn>(kDraw)(self, type, start, count))
		}

		HRESULT STDMETHODCALLTYPE HookDrawIndexed(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, INT base, UINT minIndex, UINT vertices, UINT start, UINT count)
		{
			MEOWY_FIRST_DRAW(Original<DrawIndexedFn>(kDrawIndexed)(self, type, base, minIndex, vertices, start, count))
		}

		HRESULT STDMETHODCALLTYPE HookDrawUp(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, UINT count, const void* data, UINT stride)
		{
			MEOWY_FIRST_DRAW(Original<DrawUpFn>(kDrawUp)(self, type, count, data, stride))
		}

		HRESULT STDMETHODCALLTYPE HookDrawIndexedUp(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, UINT minIndex, UINT vertices, UINT count,
			const void* indices, D3DFORMAT format, const void* data, UINT stride)
		{
			MEOWY_FIRST_DRAW(Original<DrawIndexedUpFn>(kDrawIndexedUp)(self, type, minIndex, vertices, count, indices, format, data, stride))
		}
#undef MEOWY_FIRST_DRAW

		// Resources made while a join loads: timed and counted, nothing else.
		HRESULT STDMETHODCALLTYPE HookCreateTex(IDirect3DDevice9* self, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT format,
			D3DPOOL pool, IDirect3DTexture9** out, HANDLE* shared)
		{
			if (!JoinOn())
				return Original<CreateTexFn>(kCreateTex)(self, w, h, levels, usage, format, pool, out, shared);
			const long long began = Ticks();
			const HRESULT hr = Original<CreateTexFn>(kCreateTex)(self, w, h, levels, usage, format, pool, out, shared);
			JoinNote(kJTex, Ticks() - began, static_cast<uint64_t>(w) * h);
			return hr;
		}

		HRESULT STDMETHODCALLTYPE HookCreateCube(IDirect3DDevice9* self, UINT edge, UINT levels, DWORD usage, D3DFORMAT format,
			D3DPOOL pool, IDirect3DCubeTexture9** out, HANDLE* shared)
		{
			if (!JoinOn())
				return Original<CreateCubeFn>(kCreateCube)(self, edge, levels, usage, format, pool, out, shared);
			const long long began = Ticks();
			const HRESULT hr = Original<CreateCubeFn>(kCreateCube)(self, edge, levels, usage, format, pool, out, shared);
			JoinNote(kJCube, Ticks() - began, static_cast<uint64_t>(edge) * edge * 6);
			return hr;
		}

		// --- Vertex buffer recycling (meowy_vb_recycle, off by default) ------------
		// Every join of a map makes the same small vertex buffers again (on the dev
		// server 1,409 in "Fully connected!", ~0.3 ms each: one per static prop),
		// and frees them when the player leaves. With this on, a small static one
		// (write-only, default pool, no FVF, 64 KB or less, not shared) made through
		// the device gets its own copy of the vertex buffer call table with Release
		// replaced: when the game lets go of its last reference, the buffer is kept
		// in a pool (it's still a whole, valid buffer, owned by the pool) instead of
		// being destroyed. A later request for exactly that size gets a kept one
		// back. Only the buffer object's own table pointer changes; d3d9.dll's data
		// doesn't. Turned off, the pool is emptied (each buffer released for real),
		// and buffers still in the game's hands release as normal.
		constexpr UINT kRecycleMaxLength = 64 * 1024;
		constexpr size_t kPoolMaxCount = 8192;
		constexpr uint64_t kPoolMaxBytes = 32ull << 20;
		std::atomic<bool> g_recycle{ false };
		std::mutex g_poolLock;
		const IDirect3DVertexBuffer9Vtbl* g_vbVtbl = nullptr;   // the runtime's table (the first eligible buffer's)
		// That table with our Release, and the words around it the runtime's own
		// class uses (detail::CopyTable: DXVK deletes a buffer through a call past
		// the COM interface's 14); never freed. g_vbCopy points into it.
		constexpr size_t kVbAfter = sizeof(IDirect3DVertexBuffer9Vtbl) / sizeof(void*) + detail::kTableExtra;
		void* g_vbCopyWindow[detail::kTableBefore + kVbAfter] = {};
		IDirect3DVertexBuffer9Vtbl* g_vbCopy = nullptr;
		std::unordered_multimap<UINT, IDirect3DVertexBuffer9*> g_pool;
		uint64_t g_poolBytes = 0;
		std::atomic<uint64_t> g_recycleReused{ 0 }, g_recycleKept{ 0 }, g_recycleMade{ 0 };

		bool Recyclable(UINT length, DWORD usage, DWORD fvf, D3DPOOL pool, HANDLE* shared)
		{
			return usage == D3DUSAGE_WRITEONLY && fvf == 0 && pool == D3DPOOL_DEFAULT && !shared && length > 0 && length <= kRecycleMaxLength;
		}

		ULONG STDMETHODCALLTYPE RecycleRelease(IDirect3DVertexBuffer9* self)
		{
			const IDirect3DVertexBuffer9Vtbl* vt = g_vbVtbl;
			if (!g_recycle.load(std::memory_order_relaxed))
				return vt->Release(self);
			// One more reference of our own: if that makes two, the caller's was the last.
			if (vt->AddRef(self) == 2)
			{
				D3DVERTEXBUFFER_DESC desc = {};
				if (SUCCEEDED(vt->GetDesc(self, &desc)))
				{
					std::lock_guard<std::mutex> lock(g_poolLock);
					if (g_recycle.load() && g_pool.size() < kPoolMaxCount && g_poolBytes + desc.Size <= kPoolMaxBytes)
					{
						try
						{
							g_pool.emplace(desc.Size, self);
							g_poolBytes += desc.Size;
							vt->Release(self);   // back to one: the pool's
							g_recycleKept.fetch_add(1, std::memory_order_relaxed);
							return 0;            // what the caller sees: its reference is gone
						}
						catch (...)
						{
						}
					}
				}
				vt->Release(self);   // our extra reference
				return vt->Release(self);
			}
			vt->Release(self);   // the extra reference taken above (not the last one)
			return vt->Release(self);
		}

		// Empties the pool: every kept buffer released for real.
		void DrainPool()
		{
			std::lock_guard<std::mutex> lock(g_poolLock);
			for (auto& kept : g_pool)
				g_vbVtbl->Release(kept.second);
			g_pool.clear();
			g_poolBytes = 0;
		}

		HRESULT STDMETHODCALLTYPE HookCreateVb(IDirect3DDevice9* self, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool,
			IDirect3DVertexBuffer9** out, HANDLE* shared)
		{
			const bool recycle = g_recycle.load(std::memory_order_relaxed) && out && static_cast<void*>(self) == g_device
				&& Recyclable(length, usage, fvf, pool, shared);
			if (recycle)
			{
				std::lock_guard<std::mutex> lock(g_poolLock);
				const auto kept = g_pool.find(length);
				if (kept != g_pool.end())
				{
					*out = kept->second;   // its one reference passes to the caller
					g_pool.erase(kept);
					g_poolBytes -= length;
					g_recycleReused.fetch_add(1, std::memory_order_relaxed);
					if (JoinOn())
						JoinNote(kJVbReused, 0, length);
					return D3D_OK;
				}
			}
			if (!JoinOn() && !recycle)
				return Original<CreateVbFn>(kCreateVb)(self, length, usage, fvf, pool, out, shared);
			const long long began = Ticks();
			const HRESULT hr = Original<CreateVbFn>(kCreateVb)(self, length, usage, fvf, pool, out, shared);
			if (recycle && SUCCEEDED(hr) && *out)
			{
				std::lock_guard<std::mutex> lock(g_poolLock);
				IDirect3DVertexBuffer9* vb = *out;
				if (!g_vbVtbl && detail::CopyTable(reinterpret_cast<const void* const*>(vb->lpVtbl), g_vbCopyWindow, kVbAfter)
						>= sizeof(IDirect3DVertexBuffer9Vtbl) / sizeof(void*))
				{
					g_vbVtbl = vb->lpVtbl;
					g_vbCopy = reinterpret_cast<IDirect3DVertexBuffer9Vtbl*>(g_vbCopyWindow + detail::kTableBefore);
					g_vbCopy->Release = &RecycleRelease;
				}
				if (g_vbVtbl && vb->lpVtbl == g_vbVtbl)
				{
					vb->lpVtbl = g_vbCopy;
					g_recycleMade.fetch_add(1, std::memory_order_relaxed);
				}
			}
			if (!JoinOn())
				return hr;
			const long long took = Ticks() - began;
			JoinNote(kJVb, took, length);
			try
			{
				NoteVbKind(usage, fvf, pool, length, took);
			}
			catch (...)
			{
			}
			return hr;
		}

		HRESULT STDMETHODCALLTYPE HookCreateIb(IDirect3DDevice9* self, UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool,
			IDirect3DIndexBuffer9** out, HANDLE* shared)
		{
			if (!JoinOn())
				return Original<CreateIbFn>(kCreateIb)(self, length, usage, format, pool, out, shared);
			const long long began = Ticks();
			const HRESULT hr = Original<CreateIbFn>(kCreateIb)(self, length, usage, format, pool, out, shared);
			JoinNote(kJIb, Ticks() - began, length);
			return hr;
		}

		// --- Warming, on the game's device --------------------------------------
		// Built on the main thread before g_warmReady, read on the thread that
		// draws (the material system's render thread, when it has one).
		std::atomic<bool> g_warmReady{ false }, g_warmAllowed{ false }, g_warmInRound{ false }, g_warmStopped{ false };
		std::atomic<bool> g_warmOn{ false };
		WarmSet g_warmSet;
		std::wstring g_warmFile;
		std::vector<IDirect3DVertexShader9*> g_warmVs;   // by shader index: made on the game's device, kept for the session
		std::vector<IDirect3DPixelShader9*> g_warmPs;
		std::vector<uint8_t> g_warmTried;               // by shader index: 1 made (or tried)
		std::atomic<size_t> g_warmNext{ 0 }, g_warmedShaders{ 0 };
		std::atomic<long long> g_warmTicks{ 0 }, g_warmLast{ 0 };
		IDirect3DVertexDeclaration9* g_warmDecl = nullptr;

		// Every input a shader may read, one after another in one stream: a
		// shader the game draws with another layout is mostly paid for this way
		// too (half a millisecond a pair, against 20 cold: shader_warm_experiment mode 2).
		const D3DVERTEXELEMENT9 kWarmElements[] = {
			{ 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
			{ 0, 16, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0 },
			{ 0, 32, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
			{ 0, 48, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1 },
			{ 0, 64, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 2 },
			{ 0, 80, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 3 },
			{ 0, 96, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 4 },
			{ 0, 112, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 5 },
			{ 0, 128, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 6 },
			{ 0, 144, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 7 },
			{ 0, 160, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0 },
			{ 0, 164, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 1 },
			{ 0, 168, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0 },
			{ 0, 184, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BINORMAL, 0 },
			{ 0, 200, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BLENDWEIGHT, 0 },
			{ 0, 216, D3DDECLTYPE_UBYTE4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BLENDINDICES, 0 },
			{ 0, 220, D3DDECLTYPE_FLOAT1, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_PSIZE, 0 },
			D3DDECL_END()
		};
		constexpr UINT kWarmStride = 224;
		alignas(16) float g_warmVerts[3 * kWarmStride / sizeof(float)] = {};

		// One round: up to `most` saved pairs drawn once each, with nothing
		// written, every state put back. No C++ objects here: it runs under __try.
		size_t WarmRoundOn(IDirect3DDevice9* dev, size_t most)
		{
			const size_t total = g_warmSet.pairs.size();
			size_t next = g_warmNext.load(std::memory_order_relaxed);
			if (next >= total)
				return 0;
			IDirect3DStateBlock9* saved = nullptr;
			if (FAILED(dev->lpVtbl->CreateStateBlock(dev, D3DSBT_ALL, &saved)) || !saved)
				return 0;
			if (!g_warmDecl && FAILED(dev->lpVtbl->CreateVertexDeclaration(dev, kWarmElements, &g_warmDecl)))
				g_warmDecl = nullptr;
			if (g_warmVerts[3] == 0)
			{
				// A small triangle, w = 1: inside the screen, though the scissor lets nothing through.
				const float pos[3][4] = { { -0.5f, -0.5f, 0.5f, 1 }, { 0, 0.5f, 0.5f, 1 }, { 0.5f, -0.5f, 0.5f, 1 } };
				for (int v = 0; v < 3; ++v)
					std::memcpy(&g_warmVerts[v * kWarmStride / sizeof(float)], pos[v], sizeof(pos[v]));
			}
			const RECT none = { 0, 0, 0, 0 };
			dev->lpVtbl->SetRenderState(dev, D3DRS_COLORWRITEENABLE, 0);
			dev->lpVtbl->SetRenderState(dev, D3DRS_COLORWRITEENABLE1, 0);
			dev->lpVtbl->SetRenderState(dev, D3DRS_COLORWRITEENABLE2, 0);
			dev->lpVtbl->SetRenderState(dev, D3DRS_COLORWRITEENABLE3, 0);
			dev->lpVtbl->SetRenderState(dev, D3DRS_ZENABLE, D3DZB_FALSE);
			dev->lpVtbl->SetRenderState(dev, D3DRS_ZWRITEENABLE, FALSE);
			dev->lpVtbl->SetRenderState(dev, D3DRS_STENCILENABLE, FALSE);
			dev->lpVtbl->SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
			dev->lpVtbl->SetScissorRect(dev, &none);
			dev->lpVtbl->SetRenderState(dev, D3DRS_SCISSORTESTENABLE, TRUE);
			if (g_warmDecl)
				dev->lpVtbl->SetVertexDeclaration(dev, g_warmDecl);
			size_t done = 0;
			for (; done < most && next < total; ++done, ++next)
			{
				const WarmPair& pr = g_warmSet.pairs[next];
				const int32_t sides[2] = { pr.vertex, pr.pixel };
				for (int k = 0; k < 2; ++k)
				{
					const int32_t i = sides[k];
					if (i < 0 || g_warmTried[static_cast<size_t>(i)])
						continue;
					g_warmTried[static_cast<size_t>(i)] = 1;
					const DWORD* code = reinterpret_cast<const DWORD*>(g_warmSet.shaders[static_cast<size_t>(i)].code.data());
					if (k == 0)
						Original<CreateVsFn>(kCreateVs)(dev, code, &g_warmVs[static_cast<size_t>(i)]);
					else
						Original<CreatePsFn>(kCreatePs)(dev, code, &g_warmPs[static_cast<size_t>(i)]);
					if (k == 0 ? g_warmVs[static_cast<size_t>(i)] != nullptr : g_warmPs[static_cast<size_t>(i)] != nullptr)
						g_warmedShaders.fetch_add(1, std::memory_order_relaxed);
				}
				IDirect3DVertexShader9* vs = pr.vertex >= 0 ? g_warmVs[static_cast<size_t>(pr.vertex)] : nullptr;
				IDirect3DPixelShader9* ps = pr.pixel >= 0 ? g_warmPs[static_cast<size_t>(pr.pixel)] : nullptr;
				if ((pr.vertex >= 0 && !vs) || (pr.pixel >= 0 && !ps))
					continue;   // the driver here doesn't take one of them: nothing to warm
				Original<SetVsFn>(kSetVs)(dev, vs);
				Original<SetPsFn>(kSetPs)(dev, ps);
				if (pr.clip)
				{
					// The planes themselves don't matter to the compile, only which are on.
					const float keepAll[4] = { 0, 0, 0, 1 };
					for (DWORD plane = 0; plane < 6; ++plane)
						if (pr.clip & (1u << plane))
							dev->lpVtbl->SetClipPlane(dev, plane, keepAll);
				}
				dev->lpVtbl->SetRenderState(dev, D3DRS_CLIPPLANEENABLE, pr.clip);
				Original<DrawUpFn>(kDrawUp)(dev, D3DPT_TRIANGLELIST, 1, g_warmVerts, kWarmStride);
			}
			g_warmNext.store(next, std::memory_order_relaxed);
			saved->lpVtbl->Apply(saved);
			saved->lpVtbl->Release(saved);
			return done;
		}

		size_t WarmRoundGuarded(IDirect3DDevice9* dev, size_t most)
		{
			__try
			{
				return WarmRoundOn(dev, most);
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				g_warmStopped = true;   // something in there went wrong: not tried again this start
				return 0;
			}
		}

		// A Reset throws away every shader the driver compiled for the device
		// (shader_warm_experiment mode 10): what was warmed is warmed again.
		HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9* self, D3DPRESENT_PARAMETERS* params)
		{
			const HRESULT hr = Original<ResetFn>(kReset)(self, params);
			if (SUCCEEDED(hr) && static_cast<void*>(self) == g_device)
			{
				g_resets.fetch_add(1, std::memory_order_relaxed);
				if (!g_warmInRound.exchange(true))
				{
					for (uint8_t& t : g_warmTried)
						t = 0;
					g_warmNext.store(0, std::memory_order_relaxed);
					g_warmInRound.store(false);
				}
			}
			return hr;
		}

		// Before the game's EndScene: still inside its frame, after its own drawing.
		HRESULT STDMETHODCALLTYPE HookEndScene(IDirect3DDevice9* self)
		{
			if (JoinOn())
				JoinNote(kJFrame, 0, 0);
			if (g_warmReady.load(std::memory_order_acquire) && g_warmAllowed.load(std::memory_order_relaxed) && !g_warmStopped.load(std::memory_order_relaxed)
				&& static_cast<void*>(self) == g_device && g_warmNext.load(std::memory_order_relaxed) < g_warmSet.pairs.size())
			{
				// At most one round every 33 ms: each pair is a compile of about 20 ms on the driver's thread.
				const long long now = Ticks();
				if (now - g_warmLast.load(std::memory_order_relaxed) >= g_ticksPerSecond / 30 && !g_warmInRound.exchange(true))
				{
					if (g_warmReady.load(std::memory_order_acquire))
						WarmRoundGuarded(self, kWarmPerFrame);
					const long long after = Ticks();
					g_warmTicks.fetch_add(after - now, std::memory_order_relaxed);
					g_warmLast.store(after, std::memory_order_relaxed);
					g_warmInRound.store(false);
				}
			}
			return Original<EndSceneFn>(kEndScene)(self);
		}

#define MEOWY_SLOT(name) (offsetof(IDirect3DDevice9Vtbl, name) / sizeof(void*))
		HookSlot g_hooks[kHooks] = {
			{ MEOWY_SLOT(CreateVertexShader), reinterpret_cast<void*>(&HookCreateVs) },
			{ MEOWY_SLOT(CreatePixelShader), reinterpret_cast<void*>(&HookCreatePs) },
			{ MEOWY_SLOT(SetVertexShader), reinterpret_cast<void*>(&HookSetVs) },
			{ MEOWY_SLOT(SetPixelShader), reinterpret_cast<void*>(&HookSetPs) },
			{ MEOWY_SLOT(DrawPrimitive), reinterpret_cast<void*>(&HookDraw) },
			{ MEOWY_SLOT(DrawIndexedPrimitive), reinterpret_cast<void*>(&HookDrawIndexed) },
			{ MEOWY_SLOT(DrawPrimitiveUP), reinterpret_cast<void*>(&HookDrawUp) },
			{ MEOWY_SLOT(DrawIndexedPrimitiveUP), reinterpret_cast<void*>(&HookDrawIndexedUp) },
			{ MEOWY_SLOT(EndScene), reinterpret_cast<void*>(&HookEndScene) },
			{ MEOWY_SLOT(Reset), reinterpret_cast<void*>(&HookReset) },
			{ MEOWY_SLOT(CreateTexture), reinterpret_cast<void*>(&HookCreateTex) },
			{ MEOWY_SLOT(CreateCubeTexture), reinterpret_cast<void*>(&HookCreateCube) },
			{ MEOWY_SLOT(CreateVertexBuffer), reinterpret_cast<void*>(&HookCreateVb) },
			{ MEOWY_SLOT(CreateIndexBuffer), reinterpret_cast<void*>(&HookCreateIb) },
		};
#undef MEOWY_SLOT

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

		// What tells a Direct3D 9 device from every other object: its first nine
		// calls are the device class's own. The first three (QueryInterface,
		// AddRef, Release) are not enough: some Direct3D builds share them between
		// all their objects (a texture matched on a build server's 32-bit Windows),
		// and the next six (TestCooperativeLevel to GetDisplayMode) only a device
		// has. Learned from throwaway devices of our own (one made the plain way,
		// one the Ex way) on a window that is never shown; nothing is ever called
		// on an object that isn't known to be a device. Windows gives each device
		// a table of calls of its own, so the table's address says nothing: what
		// it holds does. FPU_PRESERVE: making a device must not change how this
		// thread does its arithmetic.
		constexpr size_t kSignatureSlots = 9;
		struct Signature
		{
			void* first[kSignatureSlots];
		};

		// The throwaway devices' own addresses, and what the last search found
		// (for a test's report when a search finds something it shouldn't).
		void* g_probeObjects[2] = {};
		std::string g_findNote;

		size_t DeviceSignatures(Signature* out, size_t max)
		{
			size_t n = 0;
			g_probeObjects[0] = g_probeObjects[1] = nullptr;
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
				Signature sig = {};
				for (size_t k = 0; k < kSignatureSlots; ++k)
				{
					sig.first[k] = vtable[k];
					if (!InImage(sig.first[k], 1))
						return;
				}
				for (size_t i = 0; i < n; ++i)
					if (std::memcmp(&out[i], &sig, sizeof(sig)) == 0)
						return;
				if (n < max)
					out[n++] = sig;
			};
			// Under DXVK (the Vulkan renderer, dxvk.h) every device is one C++ class,
			// made the plain way or the Ex way, and each throwaway device is a whole
			// Vulkan device: only the Ex one is made (the game's is Ex too).
			const bool underDxvk = dxvk::Active(dxvk::LoadedD3d9());
			if (IDirect3D9* d3d = create9 && !underDxvk ? create9(D3D_SDK_VERSION) : nullptr)
			{
				IDirect3DDevice9* device = nullptr;
				D3DPRESENT_PARAMETERS mine = pp;
				if (SUCCEEDED(d3d->lpVtbl->CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, flags, &mine, &device)) && device)
				{
					add(device);
					g_probeObjects[0] = device;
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
					g_probeObjects[1] = device;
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
				// The first entry of a few thousand candidates decides; only a match is read further.
				seen.first[0] = vtable[0];
				bool any = false;
				for (size_t i = 0; i < count; ++i)
					any = any || sigs[i].first[0] == seen.first[0];
				if (!any)
					return false;
				if (!Readable(vtable, kPlainSlots * sizeof(void*)))
					return false;
				for (size_t k = 1; k < kSignatureSlots; ++k)
					seen.first[k] = vtable[k];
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

		// Whether every entry replaced in the device's own table is still ours.
		bool StillOurs()
		{
			__try
			{
				if (!g_vtable)
					return false;
				for (const HookSlot& h : g_hooks)
					if (g_vtable[h.slot] != h.hook)
						return false;
				return true;
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				return false;
			}
		}

		// Direct3D rewrites entries of a device's table as the device's state
		// changes (other ways to draw, recording a state block), which takes a hook
		// out. Each entry that is no longer ours is read again (what is there now
		// is the device's own call for the state it is in) and replaced again.
		void Rearm()
		{
			if (!g_device || !g_inPlace)
				return;
			for (HookSlot& h : g_hooks)
			{
				void* now = nullptr;
				__try
				{
					now = g_vtable[h.slot];
				}
				__except (EXCEPTION_EXECUTE_HANDLER)
				{
					return;
				}
				if (now == h.hook || !InImage(now, 1))
					continue;
				h.original.store(now, std::memory_order_relaxed);
				if (SwapEntry(&g_vtable[h.slot], now, h.hook))
					g_rearmed.fetch_add(1, std::memory_order_relaxed);
			}
		}
	}

	namespace
	{
		void NoteFound(void* found, int section, size_t word, int step)
		{
			char buf[256];
			void** vt = *static_cast<void***>(found);
			MEMORY_BASIC_INFORMATION a = {}, b = {};
			VirtualQuery(found, &a, sizeof(a));
			VirtualQuery(vt, &b, sizeof(b));
			std::snprintf(buf, sizeof(buf), "found %p (section %d word %zu step %d; a throwaway device: %s; object %s, its table %s at %p)", found, section,
				word, step, found == g_probeObjects[0] || found == g_probeObjects[1] ? "yes" : "no",
				a.Type == MEM_PRIVATE ? "private" : a.Type == MEM_IMAGE ? "image" : "mapped", b.Type == MEM_PRIVATE ? "private" : b.Type == MEM_IMAGE ? "image" : "mapped",
				static_cast<void*>(vt));
			g_findNote = buf;
		}
	}

	namespace detail
	{
		size_t CopyTable(const void* const* table, void** out, size_t afterMax)
		{
			for (size_t i = 0; i < kTableBefore + afterMax; ++i)
				out[i] = nullptr;
			if (!table)
				return 0;
			// Only what lies in committed, readable memory is read: the region
			// that holds `table` and, past its end, the ones after it.
			auto readable = [](const void* p) -> uintptr_t {
				MEMORY_BASIC_INFORMATION info = {};
				if (VirtualQuery(p, &info, sizeof(info)) != sizeof(info) || info.State != MEM_COMMIT)
					return static_cast<uintptr_t>(0);
				const DWORD protect = info.Protect & 0xFF;
				if ((info.Protect & PAGE_GUARD) || protect == PAGE_NOACCESS || protect == 0)
					return static_cast<uintptr_t>(0);
				return reinterpret_cast<uintptr_t>(info.BaseAddress) + static_cast<uintptr_t>(info.RegionSize);   // the end of what can be read here
			};
			uintptr_t end = readable(table);
			if (!end)
				return 0;
			size_t after = 0;
			for (; after < afterMax; ++after)
			{
				const uintptr_t at = reinterpret_cast<uintptr_t>(table + after);
				if (at + sizeof(void*) > end)
				{
					end = readable(reinterpret_cast<const void*>(at));
					if (!end || at + sizeof(void*) > end)
						break;
				}
				out[kTableBefore + after] = const_cast<void*>(table[after]);
			}
			for (size_t b = 1; b <= kTableBefore; ++b)
			{
				const void* const* at = table - b;
				if (readable(at) >= reinterpret_cast<uintptr_t>(at) + sizeof(void*))
					out[kTableBefore - b] = const_cast<void*>(*at);
			}
			return after;
		}

		std::string LastFind()
		{
			return g_findNote;
		}

		void* FindDeviceIn(void* module)
		{
			g_findNote.clear();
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
			// First every pointer the module keeps itself, then (only if none is a
			// device) one step through the objects they point to. A module that
			// keeps the device's own pointer (shaderapidx9 does) is answered with
			// that pointer, never with one found by reading past an object's end
			// into whatever the heap has next to it.
			for (int pass = 0; pass < 2; ++pass)
			{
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
						if (pass == 0)
						{
							if (IsDevice(p, sigs, known, cache))
							{
								NoteFound(p, s, i, -1);
								return p;
							}
							continue;
						}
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
							{
								NoteFound(q, s, i, static_cast<int>(k));
								return q;
							}
						}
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
			// Each call must be a DLL's own code (d3d9.dll's, or a wrapper's): not
			// something another tool wrote into memory.
			for (HookSlot& h : g_hooks)
			{
				void* const own = vtable[h.slot];
				if (!InImage(own, 1))
				{
					why = "the device's calls aren't in a DLL (another program hooks them)";
					return false;
				}
				h.original.store(own, std::memory_order_relaxed);
			}
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			g_ticksPerSecond = f.QuadPart > 0 ? f.QuadPart : 1;
			MEMORY_BASIC_INFORMATION info = {};
			VirtualQuery(vtable, &info, sizeof(info));
			if (info.Type == MEM_PRIVATE && (info.Protect & 0xFF) == PAGE_READWRITE)
			{
				// Current Windows: the device has a table of its own, in its own
				// memory, which Direct3D itself rewrites as the device's state
				// changes. Pointing the device at a copy would hide those rewrites,
				// so the entries are replaced where they are. No other device
				// shares this table, and no code or DLL data changes.
				size_t done = 0;
				for (; done < kHooks; ++done)
					if (!SwapEntry(&vtable[g_hooks[done].slot], g_hooks[done].original.load(), g_hooks[done].hook))
						break;
				if (done < kHooks)
				{
					for (size_t i = 0; i < done; ++i)
						SwapEntry(&vtable[g_hooks[i].slot], g_hooks[i].hook, g_hooks[i].original.load());
					why = "the device changed while the hooks went in";
					return false;
				}
				g_inPlace = true;
			}
			else if (info.Type == MEM_IMAGE)
			{
				// Older Windows: every device shares d3d9.dll's one table. That is not
				// touched: this device is pointed at a copy with the entries replaced.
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
				// The class's own table goes on past the interface (DXVK's device is a
				// C++ object: it deletes itself through a call after the Ex slots, and
				// has type information before the table), so the copy carries those too
				// (detail::CopyTable). With only the interface copied, DXVK crashed at
				// quit calling an empty slot.
				const size_t after = slots + detail::kTableExtra;
				const size_t words = detail::kTableBefore + kSlots + detail::kTableExtra;
				void** copy = static_cast<void**>(VirtualAlloc(nullptr, words * sizeof(void*), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
				if (!copy)
				{
					why = "out of memory";
					return false;
				}
				if (detail::CopyTable(const_cast<const void* const*>(vtable), copy, after) < slots)
				{
					VirtualFree(copy, 0, MEM_RELEASE);
					why = "the device's table of calls couldn't be read";
					return false;
				}
				for (const HookSlot& h : g_hooks)
					copy[detail::kTableBefore + h.slot] = h.hook;
				DWORD old = 0;
				VirtualProtect(copy, words * sizeof(void*), PAGE_READONLY, &old);
				if (InterlockedCompareExchangePointer(static_cast<PVOID*>(device), copy + detail::kTableBefore, vtable) != vtable)
				{
					VirtualFree(copy, 0, MEM_RELEASE);
					why = "the device changed while the hooks went in";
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
		g_warmReady = false;
		for (int i = 0; i < 2000 && g_warmInRound.load(); ++i)
			Sleep(1);
		detail::SetRecording(false);
		g_warmOn = false;
		if (g_inPlace)
		{
			// Each entry goes back only if it is still ours: Direct3D may have
			// rewritten its table since, and then there is nothing to take out.
			for (HookSlot& h : g_hooks)
				SwapEntry(&g_vtable[h.slot], h.hook, h.original.load());
		}
		else
		{
			// The copy is left allocated: a call already under way may still be reading it.
			__try
			{
				if (InterlockedCompareExchangePointer(static_cast<PVOID*>(g_device), g_vtable, g_copy + detail::kTableBefore) != g_copy + detail::kTableBefore)
					return false;   // someone else swapped it since: leave theirs
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
			}
		}
		// Kept buffers go with the device's hooks (they belong to that device).
		g_recycle = false;
		DrainPool();
		g_device = nullptr;
		g_vtable = nullptr;
		detail::Bind(nullptr, false);
		detail::Bind(nullptr, true);
		return true;
	}

	bool Recycle(bool on)
	{
		if (on && !g_device)
			return false;
		g_recycle = on;
		if (!on)
			DrainPool();
		return true;
	}

	std::string DescribeRecycle()
	{
		size_t kept = 0;
		uint64_t bytes = 0;
		{
			std::lock_guard<std::mutex> lock(g_poolLock);
			kept = g_pool.size();
			bytes = g_poolBytes;
		}
		char line[300];
		std::snprintf(line, sizeof(line), "%s: %llu made recyclable, %llu kept when freed, %llu reused; %zu waiting (%.1f MB)",
			g_recycle.load() ? "on" : "off", static_cast<unsigned long long>(g_recycleMade.load()), static_cast<unsigned long long>(g_recycleKept.load()),
			static_cast<unsigned long long>(g_recycleReused.load()), kept, static_cast<double>(bytes) / 1e6);
		return line;
	}

	bool Installed()
	{
		return g_device != nullptr;
	}

	void JoinBegin()
	{
		g_joinPhase = -1;
		for (int p = 0; p < kJoinPhases; ++p)
			for (int k = 0; k < kJKinds; ++k)
			{
				g_jCount[p][k] = 0;
				g_jTicks[p][k] = 0;
				g_jSize[p][k] = 0;
			}
		g_joinLabels.assign(1, "Connecting");
		{
			std::lock_guard<std::mutex> lock(g_vbLock);
			g_vbKinds.clear();
		}
		if (g_device)
			g_joinPhase = 0;
	}

	void JoinPhase(const std::string& label)
	{
		if (g_joinPhase.load() < 0 || g_joinLabels.empty() || g_joinLabels.back() == label)
			return;
		if (static_cast<int>(g_joinLabels.size()) >= kJoinPhases)
			return;   // the rest stays under the last phase
		g_joinLabels.push_back(label);
		g_joinPhase = static_cast<int>(g_joinLabels.size()) - 1;
	}

	std::string JoinEnd()
	{
		const int last = g_joinPhase.exchange(-1);
		if (last < 0)
			return std::string();
		const double perMs = static_cast<double>(g_ticksPerSecond) / 1000.0;
		auto ms = [&](int p, int k) { return static_cast<double>(g_jTicks[p][k].load()) / perMs; };
		std::string out = "\nDirect3D by phase (the game's device; any thread)\n";
		char line[600];
		for (int p = 0; p <= last && p < static_cast<int>(g_joinLabels.size()); ++p)
		{
			bool any = false;
			for (int k = 0; k < kJKinds; ++k)
				any = any || g_jCount[p][k].load() != 0;
			if (!any)
				continue;
			std::snprintf(line, sizeof(line),
				"  %s: %llu frames, %llu draws (%llu first with a new shader, %.0f ms), %llu shaders made %.0f ms; "
				"%llu textures (%.1f Mpx) %.0f ms, %llu cube %.0f ms, %llu vertex buffers (%.1f MB) %.0f ms (+%llu reused), %llu index buffers (%.1f MB) %.0f ms\n",
				g_joinLabels[p].c_str(),
				static_cast<unsigned long long>(g_jCount[p][kJFrame].load()), static_cast<unsigned long long>(g_jCount[p][kJDraw].load()),
				static_cast<unsigned long long>(g_jCount[p][kJFirstDraw].load()), ms(p, kJFirstDraw),
				static_cast<unsigned long long>(g_jCount[p][kJShader].load()), ms(p, kJShader),
				static_cast<unsigned long long>(g_jCount[p][kJTex].load()), static_cast<double>(g_jSize[p][kJTex].load()) / 1e6, ms(p, kJTex),
				static_cast<unsigned long long>(g_jCount[p][kJCube].load()), ms(p, kJCube),
				static_cast<unsigned long long>(g_jCount[p][kJVb].load()), static_cast<double>(g_jSize[p][kJVb].load()) / 1e6, ms(p, kJVb),
				static_cast<unsigned long long>(g_jCount[p][kJVbReused].load()),
				static_cast<unsigned long long>(g_jCount[p][kJIb].load()), static_cast<double>(g_jSize[p][kJIb].load()) / 1e6, ms(p, kJIb));
			out += line;
		}
		std::lock_guard<std::mutex> lock(g_vbLock);
		for (const VbKind& k : g_vbKinds)
		{
			std::snprintf(line, sizeof(line), "  vertex buffers usage 0x%lx pool %d fvf 0x%lx: %u, %u-%u bytes, %.0f ms (first in %s)\n",
				static_cast<unsigned long>(k.usage), static_cast<int>(k.pool), static_cast<unsigned long>(k.fvf), k.count, k.minLength, k.maxLength,
				static_cast<double>(k.ticks) / perMs, k.phase.c_str());
			out += line;
		}
		return out;
	}

	namespace detail
	{
		size_t WarmRound()
		{
			if (!g_device || !g_warmReady.load(std::memory_order_acquire))
				return 0;
			return WarmRoundGuarded(static_cast<IDirect3DDevice9*>(g_device), kWarmPerFrame);
		}
	}

	bool Warm(bool on, const std::wstring& file, std::string& why)
	{
		if (!on)
		{
			g_warmReady = false;
			detail::SetRecording(false);
			g_warmOn = false;
			return true;
		}
		if (!g_device)
		{
			why = "the shader hooks aren't in place";
			return false;
		}
		// DXVK (dxvk.h) turns each shader into Vulkan's when the game makes it, not
		// at its first draw, and the driver keeps compiled pipelines on disk
		// between starts: there's nothing for warming's draws to do.
		if (dxvk::Active(dxvk::LoadedD3d9()))
		{
			why = "not needed under the Vulkan renderer (DXVK compiles shaders when the game makes them)";
			return false;
		}
		if (g_warmOn.load())
			return true;
		// What is saved: read once per start, warmed once per start.
		g_warmReady = false;
		for (int i = 0; i < 2000 && g_warmInRound.load(); ++i)
			Sleep(1);
		if (g_warmSet.pairs.empty() && g_warmNext.load() == 0)
		{
			WarmSet saved;
			const std::string bytes = file_util::ReadSmall(file, 24u << 20);
			if (!bytes.empty() && !detail::Parse(bytes, saved))
				saved = WarmSet();   // not a whole file: started again
			try
			{
				g_warmVs.assign(saved.shaders.size(), nullptr);
				g_warmPs.assign(saved.shaders.size(), nullptr);
				g_warmTried.assign(saved.shaders.size(), 0);
				detail::NoteWarmSet(saved);
				g_warmSet = std::move(saved);
			}
			catch (...)
			{
				why = "out of memory";
				return false;
			}
		}
		g_warmFile = file;
		detail::SetRecording(true);
		g_warmOn = true;
		g_warmReady = true;
		return true;
	}

	void WarmAllowed(bool allowed)
	{
		g_warmAllowed = allowed;
	}

	bool WarmSave(std::string& why)
	{
		if (!g_warmOn.load() || g_warmFile.empty())
		{
			why = "warming is off";
			return false;
		}
		try
		{
			const WarmSet recorded = detail::Recorded();
			if (recorded.pairs.empty())
				return true;   // nothing new to keep
			WarmSet older;
			const std::string bytes = file_util::ReadSmall(g_warmFile, 24u << 20);
			if (!bytes.empty() && !detail::Parse(bytes, older))
				older = WarmSet();
			const WarmSet merged = detail::Merge(recorded, older);
			if (!file_util::WriteAtomic(g_warmFile, detail::Serialize(merged), file_util::Durability::Relaxed))
			{
				why = "couldn't write the file";
				return false;
			}
			return true;
		}
		catch (...)
		{
			why = "out of memory";
			return false;
		}
	}

	WarmState ReadWarm()
	{
		WarmState w;
		w.on = g_warmOn.load();
		w.stopped = g_warmStopped.load();
		if (g_warmReady.load(std::memory_order_acquire) || w.on)
		{
			w.filePairs = g_warmSet.pairs.size();
			w.fileShaders = g_warmSet.shaders.size();
		}
		w.warmedPairs = g_warmNext.load();
		w.warmedShaders = g_warmedShaders.load();
		w.warmMs = static_cast<double>(g_warmTicks.load()) * 1000.0 / static_cast<double>(g_ticksPerSecond);
		{
			std::lock_guard<std::mutex> lock(g_lock);
			w.recordedPairs = g_firstPairs.size();
		}
		return w;
	}

	Totals Read()
	{
		Rearm();
		Totals t;
		t.drawn = g_drawn.load();
		t.drawnVertex = g_drawnVertex.load();
		t.drawnPixel = g_drawnPixel.load();
		t.drawnBytes = g_drawnBytes.load();
		t.drawnWarmed = g_drawnWarmed.load();
		t.firstDrawMs = static_cast<double>(g_firstDrawTicks.load()) * 1000.0 / static_cast<double>(g_ticksPerSecond);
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
		Rearm();
		const bool still = !g_inPlace || StillOurs();
		const Totals t = Read();
		char buf[480];
		wsprintfA(buf, "%s: %u shaders made, %u distinct (%u vertex, %u pixel), %u KB of code, %u ms making them; "
			"%u of the distinct ones drawn with (%u vertex, %u pixel), %u KB, %u ms in their first draws; hooks put back %u times",
			still ? "in place" : "no longer in place (Direct3D rewrote its table)",
			static_cast<unsigned>(t.made), static_cast<unsigned>(t.distinct), static_cast<unsigned>(t.vertex), static_cast<unsigned>(t.pixel),
			static_cast<unsigned>(t.bytes / 1024), static_cast<unsigned>(t.makeMs),
			static_cast<unsigned>(t.drawn), static_cast<unsigned>(t.drawnVertex), static_cast<unsigned>(t.drawnPixel),
			static_cast<unsigned>(t.drawnBytes / 1024), static_cast<unsigned>(t.firstDrawMs), g_rearmed.load());
		if (g_warmOn.load())
		{
			const WarmState w = ReadWarm();
			char more[256];
			wsprintfA(more, "; warming: %u of %u saved pairs (%u shaders made), %u ms in the pack's rounds, %u first draws kept this start, "
				"%u of the game's first draws were of a warmed shader, %u with a clip plane on; the device was reset %u times%s",
				static_cast<unsigned>(w.warmedPairs), static_cast<unsigned>(w.filePairs), static_cast<unsigned>(w.warmedShaders),
				static_cast<unsigned>(w.warmMs), static_cast<unsigned>(w.recordedPairs), static_cast<unsigned>(t.drawnWarmed), g_clipFirstDraws.load(), g_resets.load(),
				w.stopped ? " (stopped after an error)" : "");
			return std::string(buf) + more;
		}
		return buf;
	}
}

#else

namespace shader_count
{
	namespace detail
	{
		size_t CopyTable(const void* const*, void** out, size_t after)
		{
			for (size_t i = 0; i < kTableBefore + after; ++i)
				out[i] = nullptr;
			return 0;
		}
		void* FindDeviceIn(void*) { return nullptr; }
		std::string LastFind() { return std::string(); }
		bool Hook(void*, std::string& why) { why = "unsupported"; return false; }
	}
	namespace detail
	{
		size_t WarmRound() { return 0; }
	}
	bool Warm(bool, const std::wstring&, std::string& why) { why = "unsupported"; return false; }
	void WarmAllowed(bool) {}
	bool WarmSave(std::string& why) { why = "unsupported"; return false; }
	WarmState ReadWarm() { return WarmState(); }
	bool Install(std::string& why) { why = "unsupported"; return false; }
	bool Uninstall() { return true; }
	bool Installed() { return false; }
	bool Recycle(bool on) { return !on; }
	std::string DescribeRecycle() { return "unsupported"; }
	void JoinBegin() {}
	void JoinPhase(const std::string&) {}
	std::string JoinEnd() { return std::string(); }
	Totals Read() { return Totals(); }
	std::string Describe() { return "unsupported"; }
}

#endif
