// shader_count_smoke: the opt-in shader counter (src/shader_count.h).
// The parts that need no game: how long a shader's code is, what counts as
// the same shader, and that Install refuses without the game's DLLs. Then, on
// a PC with a Direct3D 9 GPU (skipped where there is none, as on a build
// server): a device of this test's own is found from this program's data the
// way the game's is found from shaderapidx9.dll's, hooked, and the shaders
// made through it are counted while still being made exactly as asked.
#include "../src/shader_count.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace shader_count;

static int g_failed = 0;
static void Check(bool ok, const char* what)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		++g_failed;
}

// Where FindDeviceIn looks: this program's own writable data.
static IDirect3DDevice9* g_heldDevice = nullptr;
struct Holder
{
	void* other[5];
	IDirect3DDevice9* device;
};
static Holder* g_holder = nullptr;

// vs_2_0 and ps_2_0 by hand: the smallest programs the runtime takes.
static const DWORD kVs[] = {
	0xFFFE0200,                                           // vs_2_0
	0x0200001F, 0x80000000, 0x900F0000,                   // dcl_position v0
	0x02000001, 0xC00F0000, 0x90E40000,                   // mov oPos, v0
	0x0000FFFF };
static const DWORD kPs[] = {
	0xFFFF0200,                                           // ps_2_0
	0x05000051, 0xA00F0000, 0x3F800000, 0x00000000, 0x3F000000, 0x3F800000,   // def c0, 1, 0, 0.5, 1
	0x02000001, 0x800F0000, 0xA0E40000,                   // mov r0, c0
	0x02000001, 0x800F0800, 0x80E40000,                   // mov oC0, r0
	0x0000FFFF };
static const DWORD kPs2[] = {
	0xFFFF0200,
	0x05000051, 0xA00F0000, 0x00000000, 0x3F800000, 0x3F000000, 0x3F800000,   // def c0, 0, 1, 0.5, 1
	0x02000001, 0x800F0000, 0xA0E40000,
	0x02000001, 0x800F0800, 0x80E40000,
	0x0000FFFF };

int main(int argc, char** argv)
{
	setvbuf(stdout, nullptr, _IONBF, 0);   // a crash must not take the lines before it along
	// The call table window the pack copies when it points an object at a table of
	// its own (DXVK deletes its device and buffers through calls past the COM
	// interface's slots, and reads type information before them).
	{
		constexpr size_t kAfter = 14 + detail::kTableExtra;   // a vertex buffer's
		void* words[200];
		for (size_t i = 0; i < 200; ++i)
			words[i] = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1000 + i));
		void* out[detail::kTableBefore + kAfter];
		const void* const* table = const_cast<const void* const*>(words + 10);
		const size_t n = detail::CopyTable(table, out, kAfter);
		Check(n == kAfter, "table copy: the whole window after the table");
		Check(out[detail::kTableBefore] == words[10] && out[detail::kTableBefore + 13] == words[23]
			&& out[detail::kTableBefore + 20] == words[30] && out[detail::kTableBefore + kAfter - 1] == words[10 + kAfter - 1],
			"table copy: the interface's slots and the class's calls past them");
		Check(out[detail::kTableBefore - 1] == words[9] && out[0] == words[8], "table copy: the type information before it");
		// A table at the end of what can be read: copied up to there, the rest null, nothing read past it.
		SYSTEM_INFO si = {};
		GetSystemInfo(&si);
		char* pages = static_cast<char*>(VirtualAlloc(nullptr, si.dwPageSize * 2, MEM_RESERVE, PAGE_NOACCESS));
		bool edge = pages && VirtualAlloc(pages, si.dwPageSize, MEM_COMMIT, PAGE_READWRITE);
		if (edge)
		{
			void** last = reinterpret_cast<void**>(pages + si.dwPageSize) - 20;
			for (size_t i = 0; i < 20; ++i)
				last[i] = reinterpret_cast<void*>(static_cast<uintptr_t>(0x5000 + i));
			const size_t m = detail::CopyTable(const_cast<const void* const*>(last), out, kAfter);
			edge = m == 20 && out[detail::kTableBefore + 19] == last[19] && out[detail::kTableBefore + 20] == nullptr;
			void** first = reinterpret_cast<void**>(pages);
			const size_t f = detail::CopyTable(const_cast<const void* const*>(first), out, kAfter);
			edge = edge && f == kAfter && out[0] == nullptr && out[1] == nullptr;
		}
		Check(edge, "table copy: stops where readable memory ends, on both sides");
		if (pages)
			VirtualFree(pages, 0, MEM_RELEASE);
		Check(detail::CopyTable(nullptr, out, kAfter) == 0 && out[0] == nullptr, "table copy: no table, nothing");
	}
	// How long a shader's code is.
	{
		const uint32_t plain[] = { 0xFFFF0200, 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF, 0xDEADBEEF };
		Check(detail::ShaderWords(plain, 64) == 5, "length: up to and with the end token");
		// A comment of three words that holds an end token: skipped by its length.
		const uint32_t comment[] = { 0xFFFF0200, 0x0003FFFE, 0x0000FFFF, 0x11111111, 0x22222222, 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF };
		Check(detail::ShaderWords(comment, 64) == 9, "length: an end token inside a comment isn't the end");
		const uint32_t open[] = { 0xFFFF0200, 0x02000001, 0x800F0800, 0xA0E40000 };
		Check(detail::ShaderWords(open, 4) == 0, "length: no end within the limit, no length");
		Check(detail::ShaderWords(nullptr, 64) == 0 && detail::ShaderWords(plain, 1) == 0, "length: nothing from nothing");
		const uint32_t runaway[] = { 0xFFFF0200, 0x7FFFFFFE, 0x0000FFFF };
		Check(detail::ShaderWords(runaway, 3) == 0, "length: a comment that runs past the limit ends it");
	}

	// What counts as the same shader.
	{
		detail::Reset();
		const uint32_t a[] = { 0xFFFF0200, 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF };
		const uint32_t b[] = { 0xFFFF0200, 0x02000001, 0x800F0800, 0xA0E40001, 0x0000FFFF };
		Check(detail::Note(a, 5, true), "count: a shader not seen before is new");
		Check(!detail::Note(a, 5, true), "count: the same code again is not");
		Check(detail::Note(b, 5, true), "count: one word different is another shader");
		Check(detail::Note(a, 5, false), "count: the same words as a vertex shader are another");
		Check(!detail::Note(nullptr, 0, true), "count: code that couldn't be read is made, not new");
		const Totals t = Read();
		Check(t.made == 5 && t.distinct == 3 && t.pixel == 2 && t.vertex == 1 && t.bytes == 60, "count: made, distinct, of each kind, and their size");
		detail::Reset();
		Check(Read().made == 0 && Read().distinct == 0, "count: reset");
	}

	// Which shaders are drawn with.
	{
		detail::Reset();
		const uint32_t a[] = { 0xFFFF0200, 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF };
		const uint32_t b[] = { 0xFFFF0200, 0x02000001, 0x800F0800, 0xA0E40001, 0x0000FFFF };
		int objA = 0, objA2 = 0, objB = 0, objV = 0, unknown = 0;   // stand-ins for shader objects: only their addresses matter
		detail::Note(a, 5, true, &objA);
		detail::Note(a, 5, true, &objA2);   // the same code, another object
		detail::Note(b, 5, true, &objB);
		detail::Note(a, 5, false, &objV);
		Check(!detail::DrawIsFirst(false), "drawn: nothing bound, nothing to mark");
		detail::Bind(&objA, true);
		Check(detail::DrawIsFirst(false), "drawn: a bound shader not drawn with yet makes the next draw a first");
		detail::MarkDrawn(0, 0);
		Check(!detail::DrawIsFirst(false) && Read().drawn == 1 && Read().drawnPixel == 1 && Read().drawnBytes == 20, "drawn: one draw, one shader drawn with");
		detail::MarkDrawn(0, 0);
		Check(Read().drawn == 1, "drawn: drawing again counts nothing more");
		detail::Bind(&objA2, true);
		Check(detail::DrawIsFirst(false), "drawn: another object is a first draw for that object");
		detail::MarkDrawn(0, 0);
		Check(Read().drawn == 1, "drawn: but the same code is still one shader");
		detail::Bind(&objV, false);
		detail::Bind(&objB, true);
		detail::MarkDrawn(0, 0);
		Check(Read().drawn == 3 && Read().drawnVertex == 1 && Read().drawnPixel == 2, "drawn: a vertex and a pixel shader in one draw");
		detail::Bind(&unknown, true);
		detail::Bind(nullptr, false);
		Check(!detail::DrawIsFirst(false), "drawn: an object not seen being made, and no shader, are not followed");
		detail::Bind(&objV, true);
		Check(!detail::DrawIsFirst(false), "drawn: a vertex shader's object bound as a pixel shader is not followed");
		Check(Read().distinct == 3 && Read().drawn == 3, "drawn: of three made, three drawn with");
		detail::Reset();
		Check(Read().drawn == 0 && !detail::DrawIsFirst(false), "drawn: reset");
		// With a clip plane on, a shader already drawn with is a first draw again; it is counted once.
		int objC = 0;
		detail::Note(a, 5, true, &objC);
		detail::Bind(&objC, true);
		detail::MarkDrawn(0, 0);
		Check(!detail::DrawIsFirst(false) && detail::DrawIsFirst(true), "drawn: drawn without a clip plane, still new with one");
		detail::MarkDrawn(0, 1);
		Check(!detail::DrawIsFirst(true) && Read().drawn == 1, "drawn: and once with one, counted once");
		detail::Reset();
	}


	// The warming file.
	{
		WarmSet set;
		WarmShader v1, p1, p2;
		v1.pixel = false;
		v1.code.assign(kVs, kVs + sizeof(kVs) / 4);
		p1.pixel = true;
		p1.code.assign(kPs, kPs + sizeof(kPs) / 4);
		p2.pixel = true;
		p2.code.assign(kPs2, kPs2 + sizeof(kPs2) / 4);
		set.shaders = { v1, p1, p2 };
		set.pairs = { { 0, 1 }, { -1, 2, 3 } };
		const std::string bytes = detail::Serialize(set);
		WarmSet back;
		Check(detail::Parse(bytes, back) && back.shaders.size() == 3 && back.pairs.size() == 2 && back.pairs[1].vertex == -1 && back.pairs[1].pixel == 2 && back.pairs[1].clip == 3
			&& back.shaders[2].code == p2.code && back.shaders[0].pixel == false, "file: written and read back the same");
		Check(!detail::Parse(bytes.substr(0, bytes.size() - 1), back) && back.pairs.empty(), "file: cut short, refused whole");
		Check(!detail::Parse(bytes + "x", back), "file: anything after the end, refused");
		std::string wrongMagic = bytes;
		wrongMagic[0] ^= 1;
		Check(!detail::Parse(wrongMagic, back) && !detail::Parse(std::string(), back), "file: not one of ours, or empty, refused");
		WarmSet bad = set;
		bad.pairs = { { 1, 1 } };   // a pixel shader where the vertex shader goes
		Check(!detail::Parse(detail::Serialize(bad), back), "file: a pair with the wrong kind of shader, refused");
		bad.pairs = { { 0, 7 } };
		Check(!detail::Parse(detail::Serialize(bad), back), "file: a pair past the shaders, refused");
		bad.pairs = { { -1, -1 } };
		Check(!detail::Parse(detail::Serialize(bad), back), "file: a pair of nothing, refused");
		bad = set;
		bad.shaders[1].pixel = false;   // pixel code saved as a vertex shader
		bad.pairs = { { 1, -1 } };
		Check(!detail::Parse(detail::Serialize(bad), back), "file: code that isn't the kind it says, refused");
		bad = set;
		bad.shaders[0].code.pop_back();   // no end token
		Check(!detail::Parse(detail::Serialize(bad), back), "file: a shader without its end, refused");

		// Merging: newer first, each pair once, the same shader shared.
		WarmSet newer;
		newer.shaders = { v1, p2 };
		newer.pairs = { { 0, 1 } };
		const WarmSet merged = detail::Merge(newer, set);
		Check(merged.pairs.size() == 3 && merged.shaders.size() == 3, "merge: three pairs, three shaders");
		Check(merged.shaders[merged.pairs[0].pixel].code == p2.code && merged.pairs[0].vertex == 0, "merge: the newer pair first");
		{
			WarmSet clipped = set;
			clipped.pairs = { { 0, 1, 1 } };
			Check(detail::Merge(clipped, set).pairs.size() == 3, "merge: the same pair with a clip plane on is another");
			clipped.pairs = { { 0, 1, 64 } };
			Check(!detail::Parse(detail::Serialize(clipped), back), "file: a clip plane that doesn't exist, refused");
		}
		const WarmSet twice = detail::Merge(set, set);
		Check(twice.pairs.size() == 2 && twice.shaders.size() == 3, "merge: a pair already there isn't added again");
		WarmSet many;
		for (size_t i = 0; i < kMaxWarmShaders + 20; ++i)
		{
			WarmShader sh = p1;
			sh.code[3] = static_cast<uint32_t>(i);   // def c0's first value: another shader each time
			many.shaders.push_back(sh);
			many.pairs.push_back({ -1, static_cast<int32_t>(i) });
		}
		const WarmSet capped = detail::Merge(many, set);
		Check(capped.shaders.size() == kMaxWarmShaders && capped.pairs.size() == kMaxWarmShaders, "merge: no more than the limit is kept");
	}

	// Recording first draws, with their code.
	{
		detail::Reset();
		detail::SetRecording(true);
		int oV = 0, oP = 0, oP2 = 0, oLate = 0;
		detail::Note(reinterpret_cast<const uint32_t*>(kVs), sizeof(kVs) / 4, false, &oV);
		detail::Note(reinterpret_cast<const uint32_t*>(kPs), sizeof(kPs) / 4, true, &oP);
		detail::Note(reinterpret_cast<const uint32_t*>(kPs2), sizeof(kPs2) / 4, true, &oP2);
		detail::Bind(&oV, false);
		detail::Bind(&oP, true);
		detail::MarkDrawn(0, 0);
		detail::MarkDrawn(0, 0);   // not a first draw: nothing more
		detail::Bind(nullptr, false);
		detail::Bind(&oP2, true);
		if (detail::DrawIsFirst(false))
			detail::MarkDrawn(0, 0);
		const WarmSet rec = detail::Recorded();
		Check(rec.pairs.size() == 3 && rec.shaders.size() == 3, "record: each first draw, with the shaders' code");
		Check(rec.pairs[0].vertex >= 0 && rec.pairs[0].pixel >= 0 && rec.pairs[2].vertex == -1, "record: a pair, and a pixel shader with none");
		// A shader made before recording began: its code isn't known, so its draws aren't kept.
		detail::SetRecording(false);
		const uint32_t late[] = { 0xFFFF0200, 0x02000001, 0x800F0800, 0xA0E40002, 0x0000FFFF };
		detail::Note(late, 5, true, &oLate);
		detail::SetRecording(true);
		detail::Bind(&oLate, true);
		detail::MarkDrawn(0, 0);
		Check(detail::Recorded().pairs.size() == 3, "record: not a shader whose code wasn't kept");
		detail::SetRecording(false);
		detail::Reset();
	}

	// Without the game.
	{
		std::string why;
		Check(!Install(why) && !why.empty() && !Installed(), "install: refuses without the game's shaderapidx9.dll, and says why");
		Check(Uninstall(), "uninstall: nothing to take out");
		Check(Describe() == "not in place", "describe: says it isn't in place");
	}

	// With a device of our own.
	WNDCLASSA wc = {};
	wc.lpfnWndProc = DefWindowProcA;
	wc.hInstance = GetModuleHandleA(nullptr);
	wc.lpszClassName = "shader_count_smoke";
	RegisterClassA(&wc);
	const HWND wnd = CreateWindowA("shader_count_smoke", "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);   // never shown
	IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
	IDirect3DDevice9* device = nullptr;
	if (wnd && d3d)
	{
		D3DPRESENT_PARAMETERS pp = {};
		pp.Windowed = TRUE;
		pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
		pp.BackBufferFormat = D3DFMT_UNKNOWN;
		pp.BackBufferWidth = 16;
		pp.BackBufferHeight = 16;
		pp.hDeviceWindow = wnd;
		if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp, &device)))
			device = nullptr;
	}
	if (!device)
	{
		std::printf("SKIP the device (no Direct3D 9 GPU here)\n");
		std::printf("%s (%d failed)\n", g_failed ? "FAILED" : "all passed", g_failed);
		return g_failed ? 1 : 0;
	}

	{
		// Nothing this program keeps points at the device. The one-step search reads
		// whole 32-word stretches, and on some PCs (a build server) the heap next to
		// an object holds the live device's pointer: that is found, but never
		// anything else.
		void* const none = detail::FindDeviceIn(GetModuleHandleA(nullptr));
		if (none && none != device)
			std::printf("     (%s; the device is %p)\n", detail::LastFind().c_str(), static_cast<void*>(device));
		Check(none == nullptr || none == device, "find: nothing but the live device while this program keeps no pointer to it");
	}
	// One step from the module's data: an object of its own that holds the device.
	g_holder = new Holder();
	g_holder->device = device;
	Check(detail::FindDeviceIn(GetModuleHandleA(nullptr)) == device, "find: a device held by an object the module points to");
	g_holder->device = nullptr;
	// In the module's data itself.
	g_heldDevice = device;
	Check(detail::FindDeviceIn(GetModuleHandleA(nullptr)) == device && detail::LastFind().find("step -1") != std::string::npos,
		"find: a device the module points to, by that pointer itself");
	// Another Direct3D object is not a device.
	{
		IDirect3DTexture9* texture = nullptr;
		device->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr);
		g_heldDevice = nullptr;
		g_holder->other[0] = texture;
		void* const notTexture = detail::FindDeviceIn(GetModuleHandleA(nullptr));
		if (notTexture && notTexture != device)
			std::printf("     (%s; the texture is %p)\n", detail::LastFind().c_str(), static_cast<void*>(texture));
		Check(texture && notTexture != texture && (notTexture == nullptr || notTexture == device), "find: a texture is not taken for a device");
		g_holder->other[0] = nullptr;
		if (texture)
			texture->Release();
		g_heldDevice = device;
	}

	detail::Reset();
	void** const vtableBefore = *reinterpret_cast<void***>(device);
	void* const vsBefore = vtableBefore[91];
	void* const psBefore = vtableBefore[106];
	std::string why;
	const bool hooked = detail::Hook(device, why);
	if (!hooked)
		std::printf("     (%s)\n", why.c_str());
	Check(hooked && Installed(), "hook: goes in on the device");
	{
		// Either the device's own table has two new entries, or the device points at a copy that has.
		void** now = *reinterpret_cast<void***>(device);
		Check(now[91] != vsBefore && now[106] != psBefore && now[0] == vtableBefore[0] && now[17] == vtableBefore[17],
			"hook: the shader calls are replaced, and not the rest");
	}
	IDirect3DVertexShader9 *vs = nullptr, *vsAgain = nullptr;
	IDirect3DPixelShader9 *ps = nullptr, *ps2 = nullptr;
	Check(SUCCEEDED(device->CreateVertexShader(kVs, &vs)) && vs, "hook: a vertex shader is still made");
	Check(SUCCEEDED(device->CreatePixelShader(kPs, &ps)) && ps, "hook: a pixel shader is still made");
	Check(SUCCEEDED(device->CreateVertexShader(kVs, &vsAgain)) && vsAgain && vsAgain != vs, "hook: the same code again makes another object");
	Check(SUCCEEDED(device->CreatePixelShader(kPs2, &ps2)) && ps2, "hook: another pixel shader");
	{
		// What was made is what was asked for: the code reads back the same.
		UINT size = 0;
		ps->GetFunction(nullptr, &size);
		std::vector<DWORD> back(size / 4 + 1);
		ps->GetFunction(back.data(), &size);
		Check(size == sizeof(kPs) && std::memcmp(back.data(), kPs, sizeof(kPs)) == 0, "hook: the shader made has the code that was passed");
	}
	{
		IDirect3DPixelShader9* bad = nullptr;
		const DWORD junk[] = { 0x12345678, 0x0000FFFF };
		const HRESULT hr = device->CreatePixelShader(junk, &bad);
		Check(FAILED(hr) && !bad, "hook: code the runtime refuses is still refused");
	}
	{
		const Totals t = Read();
		Check(t.made == 4 && t.distinct == 3 && t.vertex == 1 && t.pixel == 2, "hook: four made, three distinct, one vertex and two pixel");
		Check(t.bytes == sizeof(kVs) + sizeof(kPs) + sizeof(kPs2), "hook: the distinct ones' code, in bytes");
		Check(Describe().find("4 shaders made, 3 distinct") != std::string::npos, "describe: says what it counted");
	}
	// Drawing: a shader is drawn with at the first draw while it is set.
	{
		struct V { float x, y, z, w; };
		const V tri[3] = { { 1, 1, 0.5f, 1 }, { 9, 1, 0.5f, 1 }, { 1, 9, 0.5f, 1 } };
		const WORD idx[3] = { 0, 1, 2 };
		device->BeginScene();
		device->SetFVF(D3DFVF_XYZRHW);
		Check(Read().drawn == 0, "draw: nothing drawn with yet");
		device->SetVertexShader(nullptr);
		device->SetPixelShader(ps);
		device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(V));
		Check(Read().drawn == 1 && Read().drawnPixel == 1, "draw: DrawPrimitiveUP with a pixel shader set");
		device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(V));
		Check(Read().drawn == 1, "draw: again, nothing more");
		device->SetPixelShader(ps2);
		device->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, 3, 1, idx, D3DFMT_INDEX16, tri, sizeof(V));
		Check(Read().drawn == 2, "draw: DrawIndexedPrimitiveUP with another");
		// A vertex buffer, for the two calls that draw from one.
		IDirect3DVertexBuffer9* vb = nullptr;
		IDirect3DIndexBuffer9* ib = nullptr;
		device->CreateVertexBuffer(sizeof(tri), 0, D3DFVF_XYZRHW, D3DPOOL_MANAGED, &vb, nullptr);
		device->CreateIndexBuffer(sizeof(idx), 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, nullptr);
		void* into = nullptr;
		if (vb && SUCCEEDED(vb->Lock(0, 0, &into, 0)))
		{
			std::memcpy(into, tri, sizeof(tri));
			vb->Unlock();
		}
		if (ib && SUCCEEDED(ib->Lock(0, 0, &into, 0)))
		{
			std::memcpy(into, idx, sizeof(idx));
			ib->Unlock();
		}
		detail::Reset();
		IDirect3DPixelShader9 *p3 = nullptr, *p4 = nullptr;
		device->CreatePixelShader(kPs, &p3);
		device->CreatePixelShader(kPs2, &p4);
		device->SetStreamSource(0, vb, 0, sizeof(V));
		device->SetIndices(ib);
		device->SetPixelShader(p3);
		device->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 1);
		Check(Read().drawn == 1, "draw: DrawPrimitive");
		device->SetPixelShader(p4);
		device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, 3, 0, 1);
		Check(Read().drawn == 2 && Read().made == 2 && Read().distinct == 2, "draw: DrawIndexedPrimitive");
		device->SetPixelShader(nullptr);
		device->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 1);
		Check(Read().drawn == 2, "draw: with no shader set, nothing is counted");
		// Direct3D may put its own calls back into the table when the device's
		// state changes kind (recording a state block is one such change). Whether
		// or not it did here, a shader set afterwards is still followed.
		{
			IDirect3DPixelShader9* p5 = nullptr;
			const DWORD third[] = { 0xFFFF0200, 0x05000051, 0xA00F0000, 0x3F000000, 0x3F000000, 0x3F000000, 0x3F800000,
				0x02000001, 0x800F0000, 0xA0E40000, 0x02000001, 0x800F0800, 0x80E40000, 0x0000FFFF };
			device->CreatePixelShader(third, &p5);
			IDirect3DStateBlock9* block = nullptr;
			device->BeginStateBlock();
			device->SetPixelShader(p5);
			device->EndStateBlock(&block);
			Read();   // reading puts back any hook Direct3D took out
			device->SetPixelShader(p5);
			device->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 1);
			Check(Read().drawn == 3, "draw: still followed after Direct3D recorded a state block");
			if (block)
				block->Release();
			if (p5)
				p5->Release();
		}
		device->SetPixelShader(nullptr);
		device->EndScene();
		for (IUnknown* u : { static_cast<IUnknown*>(vb), static_cast<IUnknown*>(ib), static_cast<IUnknown*>(p3), static_cast<IUnknown*>(p4) })
			if (u)
				u->Release();
		Check(Describe().find("drawn with") != std::string::npos, "describe: says how many were drawn with");
	}
	const uint64_t madeSoFar = Read().made;
	// The rest of the device works through the copied vtable.
	Check(SUCCEEDED(device->BeginScene()) && SUCCEEDED(device->SetVertexShader(vs)) && SUCCEEDED(device->SetPixelShader(ps)) && SUCCEEDED(device->EndScene()),
		"hook: the device's other calls work as before");
	Check(Uninstall() && !Installed() && *reinterpret_cast<void***>(device) == vtableBefore && vtableBefore[91] == vsBefore && vtableBefore[106] == psBefore,
		"uninstall: the device's table is as it was");
	{
		IDirect3DPixelShader9* after = nullptr;
		device->CreatePixelShader(kPs, &after);
		Check(after && Read().made == madeSoFar, "uninstall: shaders made afterwards aren't counted");
		if (after)
			after->Release();
	}
	Check(detail::Hook(device, why) && Uninstall(), "hook: in and out again");

	// Warming, on the device: drawn with, nothing written, every state as it was.
	{
		char tempDir[MAX_PATH] = {};
		if (argc > 1)
			std::snprintf(tempDir, sizeof(tempDir), "%s", argv[1]);
		else
			GetTempPathA(MAX_PATH, tempDir);
		const std::string fileA = std::string(tempDir) + "\\shader_warm_test.bin";
		std::wstring file(fileA.begin(), fileA.end());
		DeleteFileA(fileA.c_str());
		{
			WarmSet set;
			WarmShader v1, p1, p2;
			v1.code.assign(kVs, kVs + sizeof(kVs) / 4);
			p1.pixel = true;
			p1.code.assign(kPs, kPs + sizeof(kPs) / 4);
			p2.pixel = true;
			p2.code.assign(kPs2, kPs2 + sizeof(kPs2) / 4);
			set.shaders = { v1, p1, p2 };
			set.pairs = { { 0, 1 }, { -1, 2 }, { 0, 2 } };
			const std::string bytes = detail::Serialize(set);
			std::ofstream(fileA, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
		}
		detail::Reset();
		why.clear();
		Check(detail::Hook(device, why), "warm: the hooks go in");
		Check(Warm(true, file, why) && ReadWarm().filePairs == 3 && ReadWarm().fileShaders == 3, "warm: the saved pairs are read");
		// What the game had set: none of it may change.
		IDirect3DPixelShader9* gamePs = nullptr;
		device->CreatePixelShader(kPs2, &gamePs);
		device->SetPixelShader(gamePs);
		device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
		device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
		device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
		device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW);
		D3DVIEWPORT9 vpBefore = {};
		device->GetViewport(&vpBefore);
		const uint64_t drawnBefore = Read().drawn;
		// The back buffer, cleared to one colour: still that colour after warming.
		device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(10, 20, 30), 1.0f, 0);
		device->BeginScene();
		const size_t first = detail::WarmRound();
		const size_t second = detail::WarmRound();
		const size_t third = detail::WarmRound();
		device->EndScene();
		Check(first == 2 && second == 1 && third == 0 && ReadWarm().warmedPairs == 3 && ReadWarm().warmedShaders == 3,
			"warm: two pairs a round, then the last, then nothing");
		DWORD v = 0;
		device->GetRenderState(D3DRS_COLORWRITEENABLE, &v);
		bool same = v == 0xF;
		device->GetRenderState(D3DRS_ZENABLE, &v);
		same = same && v == D3DZB_TRUE;
		device->GetRenderState(D3DRS_SCISSORTESTENABLE, &v);
		same = same && v == FALSE;
		device->GetRenderState(D3DRS_CULLMODE, &v);
		same = same && v == D3DCULL_CW;
		IDirect3DPixelShader9* nowPs = nullptr;
		device->GetPixelShader(&nowPs);
		same = same && nowPs == gamePs;
		if (nowPs)
			nowPs->Release();
		D3DVIEWPORT9 vpAfter = {};
		device->GetViewport(&vpAfter);
		same = same && std::memcmp(&vpBefore, &vpAfter, sizeof(vpAfter)) == 0;
		Check(same, "warm: the device's state is as the game left it");
		Check(Read().drawn == drawnBefore, "warm: the pack's own draws aren't counted as the game's");
		{
			IDirect3DSurface9* back = nullptr;
			IDirect3DSurface9* copy = nullptr;
			device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back);
			D3DSURFACE_DESC desc = {};
			if (back)
				back->GetDesc(&desc);
			device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &copy, nullptr);
			bool untouched = back && copy && SUCCEEDED(device->GetRenderTargetData(back, copy));
			D3DLOCKED_RECT locked = {};
			if (untouched && SUCCEEDED(copy->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
			{
				for (UINT y = 0; y < desc.Height && untouched; ++y)
				{
					const DWORD* row = reinterpret_cast<const DWORD*>(static_cast<const char*>(locked.pBits) + y * locked.Pitch);
					for (UINT x = 0; x < desc.Width && untouched; ++x)
						untouched = (row[x] & 0xFFFFFF) == 0x0A141E;
				}
				copy->UnlockRect();
			}
			else
			{
				untouched = false;
			}
			Check(untouched, "warm: not a pixel written");
			if (copy)
				copy->Release();
			if (back)
				back->Release();
		}
		// Through the game's own frame: a round at EndScene, only while allowed.
		Warm(false, file, why);
		Check(Warm(true, file, why) && ReadWarm().warmedPairs == 3, "warm: once a start; turned on again, nothing is warmed twice");
		// Recording: a first draw with a shader made from now on is kept, and saved ahead of what was there.
		const DWORD fresh[] = {
			0xFFFF0200, 0x05000051, 0xA00F0000, 0x3E800000, 0x3E800000, 0x3E800000, 0x3F800000,
			0x02000001, 0x800F0000, 0xA0E40000, 0x02000001, 0x800F0800, 0x80E40000, 0x0000FFFF };
		IDirect3DPixelShader9* freshPs = nullptr;
		device->CreatePixelShader(fresh, &freshPs);
		struct V { float x, y, z, w; };
		const V tri[3] = { { 1, 1, 0.5f, 1 }, { 9, 1, 0.5f, 1 }, { 1, 9, 0.5f, 1 } };
		device->BeginScene();
		device->SetFVF(D3DFVF_XYZRHW);
		device->SetVertexShader(nullptr);
		device->SetPixelShader(freshPs);
		device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(V));
		WarmAllowed(true);
		device->EndScene();
		WarmAllowed(false);
		Check(ReadWarm().recordedPairs >= 1, "record: the game's first draw is kept");
		Check(WarmSave(why), "save: written");
		{
			std::ifstream in(fileA, std::ios::binary);
			const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			WarmSet saved;
			const bool read = detail::Parse(bytes, saved);
			bool newestFirst = read && !saved.pairs.empty() && saved.pairs[0].pixel >= 0
				&& saved.shaders[static_cast<size_t>(saved.pairs[0].pixel)].code == std::vector<uint32_t>(fresh, fresh + sizeof(fresh) / 4);
			Check(read && saved.pairs.size() == 4 && newestFirst, "save: this start's first draw ahead of the three that were there");
		}
		Check(Uninstall() && !Installed() && ReadWarm().on == false, "warm: taken out with the hooks");
		if (freshPs)
			freshPs->Release();
		if (gamePs)
			gamePs->Release();
		DeleteFileA(fileA.c_str());
	}

	for (IUnknown* u : { static_cast<IUnknown*>(vs), static_cast<IUnknown*>(vsAgain), static_cast<IUnknown*>(ps), static_cast<IUnknown*>(ps2) })
		if (u)
			u->Release();
	g_heldDevice = nullptr;
	device->Release();
	d3d->Release();
	std::printf("%s (%d failed)\n", g_failed ? "FAILED" : "all passed", g_failed);
	return g_failed ? 1 : 0;
}
