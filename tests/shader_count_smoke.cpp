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

int main()
{
	setvbuf(stdout, nullptr, _IONBF, 0);   // a crash must not take the lines before it along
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
		Check(!detail::DrawIsFirst(), "drawn: nothing bound, nothing to mark");
		detail::Bind(&objA, true);
		Check(detail::DrawIsFirst(), "drawn: a bound shader not drawn with yet makes the next draw a first");
		detail::MarkDrawn(0);
		Check(!detail::DrawIsFirst() && Read().drawn == 1 && Read().drawnPixel == 1 && Read().drawnBytes == 20, "drawn: one draw, one shader drawn with");
		detail::MarkDrawn(0);
		Check(Read().drawn == 1, "drawn: drawing again counts nothing more");
		detail::Bind(&objA2, true);
		Check(detail::DrawIsFirst(), "drawn: another object is a first draw for that object");
		detail::MarkDrawn(0);
		Check(Read().drawn == 1, "drawn: but the same code is still one shader");
		detail::Bind(&objV, false);
		detail::Bind(&objB, true);
		detail::MarkDrawn(0);
		Check(Read().drawn == 3 && Read().drawnVertex == 1 && Read().drawnPixel == 2, "drawn: a vertex and a pixel shader in one draw");
		detail::Bind(&unknown, true);
		detail::Bind(nullptr, false);
		Check(!detail::DrawIsFirst(), "drawn: an object not seen being made, and no shader, are not followed");
		detail::Bind(&objV, true);
		Check(!detail::DrawIsFirst(), "drawn: a vertex shader's object bound as a pixel shader is not followed");
		Check(Read().distinct == 3 && Read().drawn == 3, "drawn: of three made, three drawn with");
		detail::Reset();
		Check(Read().drawn == 0 && !detail::DrawIsFirst(), "drawn: reset");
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

	Check(detail::FindDeviceIn(GetModuleHandleA(nullptr)) == nullptr, "find: nothing while this program holds no device");
	// One step from the module's data: an object of its own that holds the device.
	g_holder = new Holder();
	g_holder->device = device;
	Check(detail::FindDeviceIn(GetModuleHandleA(nullptr)) == device, "find: a device held by an object the module points to");
	g_holder->device = nullptr;
	// In the module's data itself.
	g_heldDevice = device;
	Check(detail::FindDeviceIn(GetModuleHandleA(nullptr)) == device, "find: a device the module points to");
	// Another Direct3D object is not a device.
	{
		IDirect3DTexture9* texture = nullptr;
		device->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr);
		g_heldDevice = nullptr;
		g_holder->other[0] = texture;
		Check(texture && detail::FindDeviceIn(GetModuleHandleA(nullptr)) == nullptr, "find: a texture is not taken for a device");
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

	for (IUnknown* u : { static_cast<IUnknown*>(vs), static_cast<IUnknown*>(vsAgain), static_cast<IUnknown*>(ps), static_cast<IUnknown*>(ps2) })
		if (u)
			u->Release();
	g_heldDevice = nullptr;
	device->Release();
	d3d->Release();
	std::printf("%s (%d failed)\n", g_failed ? "FAILED" : "all passed", g_failed);
	return g_failed ? 1 : 0;
}
