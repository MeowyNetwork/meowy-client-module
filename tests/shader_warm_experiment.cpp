// shaderwarm: does the Direct3D 9 driver reuse a compiled shader for a second
// shader object made from the same code?
//   shader_warm_experiment [pairs] [seed] [mode]
// (An experiment, not a test: it needs a GPU, makes a window it never shows,
// and prints times. Use a seed not used before on a PC whose driver keeps
// shaders on disk. Modes 1 and 2 are described where they are run.)
// For each of N distinct vertex/pixel shader pairs: make the objects (A) and
// draw with them, waiting for the GPU to finish; make a second set of objects
// (B) from the very same bytecode and draw with those; draw with A once more.
// If the driver compiles per object, B costs what A did. If it keeps compiled
// shaders by their code, B costs what the warm draw does.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static double Ms(LARGE_INTEGER a, LARGE_INTEGER b)
{
	LARGE_INTEGER f;
	QueryPerformanceFrequency(&f);
	return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}

static const char* kVs = R"(
float4x4 m : register(c0);
float4 k : register(c4);
struct I { float4 p : POSITION; float2 t : TEXCOORD0; float3 n : NORMAL; };
struct O { float4 p : POSITION; float2 t : TEXCOORD0; float4 c : COLOR0; float3 w : TEXCOORD1; };
O main(I i)
{
	O o;
	float4 p = i.p;
	float3 acc = i.n;
	for (int j = 0; j < 6; ++j)
	{
		acc = normalize(acc * (K + j) + sin(p.xyz * (j + 1) * 0.37 + K)) + cross(acc, float3(0.3, K * 0.01, 0.9));
		p.xyz += acc * 0.0001 * k.x;
	}
	o.p = mul(p, m);
	o.t = i.t * (1.0 + K * 0.001);
	o.c = float4(acc * 0.5 + 0.5, 1);
	o.w = acc;
	return o;
}
)";

static const char* kPs = R"(
sampler2D s0 : register(s0);
sampler2D s1 : register(s1);
sampler2D s2 : register(s2);
samplerCUBE s3 : register(s3);
float4 k : register(c0);
float4 lights[4] : register(c1);
struct I { float2 t : TEXCOORD0; float4 c : COLOR0; float3 w : TEXCOORD1; };
float4 main(I i) : COLOR0
{
	float4 base = tex2D(s0, i.t);
	float3 n = normalize(tex2D(s1, i.t * (2.0 + K * 0.01)).xyz * 2 - 1 + i.w);
	float3 acc = 0;
	for (int j = 0; j < 4; ++j)
	{
		float3 l = normalize(lights[j].xyz - i.w * (K * 0.1 + j));
		float d = saturate(dot(n, l));
		float3 h = normalize(l + float3(0, 0, 1));
		acc += d * base.rgb * lights[j].w + pow(saturate(dot(n, h)), 8.0 + K) * tex2D(s2, i.t + j * 0.1).rgb;
	}
	float3 r = texCUBE(s3, reflect(float3(0, 0, 1), n)).rgb;
	return float4(acc + r * k.x * (K * 0.001) + i.c.rgb * 0.1, base.a);
}
)";

// The same shaders with a branch on a boolean and a loop on an integer constant
// (registers b0, b1, i0): what mode 9 changes between warming and the real draw.
static const char* kPsBranch = R"(
sampler2D s0 : register(s0);
bool useA : register(b0);
bool useB : register(b1);
int4 loops : register(i0);
float4 k : register(c0);
struct I { float2 t : TEXCOORD0; float4 c : COLOR0; float3 w : TEXCOORD1; };
float4 main(I i) : COLOR0
{
	float4 base = tex2D(s0, i.t);
	float3 acc = base.rgb;
	if (useA)
		acc = acc * normalize(i.w + K) + sin(i.w * K);
	if (useB)
		acc = pow(saturate(acc), 2.2 + K * 0.01);
	for (int j = 0; j < loops.x; ++j)
		acc += tex2D(s0, i.t + j * 0.01).rgb * (K * 0.001);
	return float4(acc + i.c.rgb * 0.1, base.a);
}
)";

struct Blob
{
	std::vector<DWORD> vs, ps;
};

static bool Compile(const char* src, const char* target, int k, std::vector<DWORD>& out)
{
	const std::string ks = std::to_string(k) + ".0";
	const D3D_SHADER_MACRO macros[] = { { "K", ks.c_str() }, { nullptr, nullptr } };
	ID3DBlob* code = nullptr;
	ID3DBlob* errors = nullptr;
	const HRESULT hr = D3DCompile(src, std::strlen(src), nullptr, macros, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
	if (FAILED(hr))
	{
		std::printf("compile %s failed: %s\n", target, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
		return false;
	}
	const DWORD* p = static_cast<const DWORD*>(code->GetBufferPointer());
	out.assign(p, p + code->GetBufferSize() / 4);
	code->Release();
	return true;
}

struct Vertex
{
	float x, y, z;
	float nx, ny, nz;
	float u, v;
};

static IDirect3DDevice9* g_dev = nullptr;
static IDirect3DQuery9* g_query = nullptr;
static IDirect3DVertexDeclaration9* g_decl = nullptr;

// Draws one triangle with the shaders and waits until the GPU has done it.
static IDirect3DVertexDeclaration9* g_decl2 = nullptr;   // another layout: position as 4 floats, no normal
static int g_hidden = 0;
// The real draw's state, for mode 7 (warmed with none of it): 0 none; 1 textures
// at s0..s3; 2 those with sRGB reads; 3 sRGB writes; 4 alpha test; 5 fog;
// 6 DXT1 textures; 7 a depth texture at s0; 8 another sampler filter;
// 9 textures, warmed with the same textures too.
static int g_variant = 0;
static IDirect3DTexture9* g_tex[4] = {};
static IDirect3DTexture9* g_dxt[4] = {};
static IDirect3DTexture9* g_depthTex = nullptr;
static IDirect3DCubeTexture9* g_cube = nullptr;
static void ApplyVariant(int v)
{
	for (DWORD i = 0; i < 4; ++i)
	{
		IDirect3DBaseTexture9* t = nullptr;
		if (v == 1 || v == 2 || v == 8 || v == 9)
			t = i == 3 ? static_cast<IDirect3DBaseTexture9*>(g_cube) : g_tex[i];
		else if (v == 6)
			t = i == 3 ? static_cast<IDirect3DBaseTexture9*>(g_cube) : g_dxt[i];
		else if (v == 7)
			t = i == 0 ? static_cast<IDirect3DBaseTexture9*>(g_depthTex) : (i == 3 ? static_cast<IDirect3DBaseTexture9*>(g_cube) : g_tex[i]);
		g_dev->SetTexture(i, t);
		g_dev->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, v == 2 ? TRUE : FALSE);
		g_dev->SetSamplerState(i, D3DSAMP_MINFILTER, v == 8 ? D3DTEXF_ANISOTROPIC : D3DTEXF_POINT);
		g_dev->SetSamplerState(i, D3DSAMP_MAGFILTER, v == 8 ? D3DTEXF_LINEAR : D3DTEXF_POINT);
	}
	g_dev->SetRenderState(D3DRS_SRGBWRITEENABLE, v == 3 ? TRUE : FALSE);
	g_dev->SetRenderState(D3DRS_ALPHATESTENABLE, v == 4 ? TRUE : FALSE);
	g_dev->SetRenderState(D3DRS_ALPHAREF, 128);
	g_dev->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
	g_dev->SetRenderState(D3DRS_FOGENABLE, v == 5 ? TRUE : FALSE);
	g_dev->SetRenderState(D3DRS_FOGCOLOR, 0xFF808080);
}   // 1: nothing written (colour write off, depth off); 2: also an empty scissor rectangle
static bool g_useDecl2 = false;
static double Draw(IDirect3DVertexShader9* vs, IDirect3DPixelShader9* ps, bool blend)
{
	static const Vertex tri[3] = { { -0.5f, -0.5f, 0.5f, 0, 0, 1, 0, 1 }, { 0, 0.5f, 0.5f, 0, 0, 1, 0.5f, 0 }, { 0.5f, -0.5f, 0.5f, 0, 0, 1, 1, 1 } };
	static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
	LARGE_INTEGER a, b;
	QueryPerformanceCounter(&a);
	g_dev->BeginScene();
	g_dev->SetVertexDeclaration(g_useDecl2 ? g_decl2 : g_decl);
	g_dev->SetVertexShader(vs);
	g_dev->SetPixelShader(ps);
	g_dev->SetVertexShaderConstantF(0, identity, 4);
	g_dev->SetRenderState(D3DRS_ALPHABLENDENABLE, blend ? TRUE : FALSE);
	g_dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	g_dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	g_dev->SetRenderState(D3DRS_ZENABLE, blend ? FALSE : TRUE);
	if (g_hidden)
	{
		g_dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
		g_dev->SetRenderState(D3DRS_ZENABLE, FALSE);
		g_dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		g_dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		if (g_hidden == 2)
		{
			const RECT none = { 0, 0, 0, 0 };
			g_dev->SetScissorRect(&none);
			g_dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
		}
	}
	g_dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(Vertex));
	g_dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
	g_dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
	g_dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	g_dev->EndScene();
	g_query->Issue(D3DISSUE_END);
	while (g_query->GetData(nullptr, 0, D3DGETDATA_FLUSH) == S_FALSE)
		SwitchToThread();
	QueryPerformanceCounter(&b);
	return Ms(a, b);
}

static double Sum(const std::vector<double>& v)
{
	double s = 0;
	for (double x : v)
		s += x;
	return s;
}

static double Median(std::vector<double> v)
{
	if (v.empty())
		return 0;
	std::sort(v.begin(), v.end());
	return v[v.size() / 2];
}

int main(int argc, char** argv)
{
	const int pairs = argc > 1 ? std::atoi(argv[1]) : 40;
	const int seed = argc > 2 ? std::atoi(argv[2]) : 1000;

	std::vector<Blob> blobs(static_cast<size_t>(pairs));
	for (int i = 0; i < pairs; ++i)
		if (!Compile(kVs, "vs_3_0", seed + i, blobs[static_cast<size_t>(i)].vs) || !Compile(kPs, "ps_3_0", seed + i, blobs[static_cast<size_t>(i)].ps))
			return 1;

	WNDCLASSA wc = {};
	wc.lpfnWndProc = DefWindowProcA;
	wc.hInstance = GetModuleHandleA(nullptr);
	wc.lpszClassName = "shaderwarm";
	RegisterClassA(&wc);
	const HWND wnd = CreateWindowA("shaderwarm", "shaderwarm", WS_OVERLAPPEDWINDOW, 0, 0, 128, 128, nullptr, nullptr, wc.hInstance, nullptr);   // never shown
	IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
	if (!wnd || !d3d)
	{
		std::printf("no window or no Direct3D 9\n");
		return 1;
	}
	D3DADAPTER_IDENTIFIER9 id = {};
	d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &id);
	D3DPRESENT_PARAMETERS pp = {};
	pp.Windowed = TRUE;
	pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
	pp.BackBufferFormat = D3DFMT_UNKNOWN;
	pp.BackBufferWidth = 64;
	pp.BackBufferHeight = 64;
	pp.EnableAutoDepthStencil = TRUE;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.hDeviceWindow = wnd;
	if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp, &g_dev)))
	{
		std::printf("no device\n");
		return 1;
	}
	static const D3DVERTEXELEMENT9 elements[] = {
		{ 0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
		{ 0, 12, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0 },
		{ 0, 24, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
		D3DDECL_END()
	};
	g_dev->CreateVertexDeclaration(elements, &g_decl);
	g_dev->CreateQuery(D3DQUERYTYPE_EVENT, &g_query);
	if (!g_decl || !g_query)
	{
		std::printf("no declaration or query\n");
		return 1;
	}
	// The device itself, warmed with a pair that isn't one of the measured ones.
	{
		Blob w;
		Compile(kVs, "vs_3_0", seed - 1, w.vs);
		Compile(kPs, "ps_3_0", seed - 1, w.ps);
		IDirect3DVertexShader9* vs = nullptr;
		IDirect3DPixelShader9* ps = nullptr;
		g_dev->CreateVertexShader(w.vs.data(), &vs);
		g_dev->CreatePixelShader(w.ps.data(), &ps);
		Draw(vs, ps, false);
		Draw(vs, ps, true);
	}

	static const D3DVERTEXELEMENT9 elements2[] = {
		{ 0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
		{ 0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
		{ 0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0 },
		D3DDECL_END()
	};
	g_dev->CreateVertexDeclaration(elements2, &g_decl2);
	const int mode = argc > 3 ? std::atoi(argv[3]) : 0;
	if (mode == 10)
	{
		// mode 10: warmed as in mode 1, then, before the real draw:
		//   argv[4] = 0: the device is Reset (as a game does to change its video mode)
		//             1: drawn into a 16-bit floating-point render target
		//             2: drawn into a 4x multisampled render target
		//             3: with a user clip plane on
		//             4: nothing (the control)
		const int what = argc > 4 ? std::atoi(argv[4]) : 0;
		Blob common;
		Compile(kVs, "vs_3_0", seed - 2, common.vs);
		Compile(kPs, "ps_3_0", seed - 2, common.ps);
		IDirect3DVertexShader9* cvs = nullptr;
		IDirect3DPixelShader9* cps = nullptr;
		g_dev->CreateVertexShader(common.vs.data(), &cvs);
		g_dev->CreatePixelShader(common.ps.data(), &cps);
		Draw(cvs, cps, false);
		std::vector<double> warm, real, again;
		std::vector<IDirect3DVertexShader9*> vsW(static_cast<size_t>(pairs));
		std::vector<IDirect3DPixelShader9*> psW(static_cast<size_t>(pairs));
		for (int i = 0; i < pairs; ++i)
		{
			const Blob& blob = blobs[static_cast<size_t>(i)];
			g_dev->CreateVertexShader(blob.vs.data(), &vsW[static_cast<size_t>(i)]);
			g_dev->CreatePixelShader(blob.ps.data(), &psW[static_cast<size_t>(i)]);
			warm.push_back(Draw(vsW[static_cast<size_t>(i)], cps, false) + Draw(cvs, psW[static_cast<size_t>(i)], false));
		}
		IDirect3DSurface9* target = nullptr;
		IDirect3DSurface9* depth = nullptr;
		if (what == 0)
		{
			g_query->Release();
			g_query = nullptr;
			D3DPRESENT_PARAMETERS again2 = pp;
			const HRESULT hr = g_dev->Reset(&again2);
			g_dev->CreateQuery(D3DQUERYTYPE_EVENT, &g_query);
			if (FAILED(hr) || !g_query)
			{
				std::printf("reset failed (0x%08lx)\n", hr);
				return 1;
			}
		}
		else if (what == 1 || what == 2)
		{
			const D3DFORMAT format = what == 1 ? D3DFMT_A16B16G16R16F : D3DFMT_A8R8G8B8;
			const D3DMULTISAMPLE_TYPE ms = what == 2 ? D3DMULTISAMPLE_4_SAMPLES : D3DMULTISAMPLE_NONE;
			g_dev->CreateRenderTarget(64, 64, format, ms, 0, FALSE, &target, nullptr);
			g_dev->CreateDepthStencilSurface(64, 64, D3DFMT_D24S8, ms, 0, TRUE, &depth, nullptr);
			if (!target || !depth)
			{
				std::printf("no render target of that kind here\n");
				return 1;
			}
			g_dev->SetRenderTarget(0, target);
			g_dev->SetDepthStencilSurface(depth);
		}
		else if (what == 3)
		{
			const float plane[4] = { 0, 1, 0, 0.25f };
			g_dev->SetClipPlane(0, plane);
			g_dev->SetRenderState(D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE0);
		}
		for (int i = 0; i < pairs; ++i)
		{
			const Blob& blob = blobs[static_cast<size_t>(i)];
			IDirect3DVertexShader9* vsR = nullptr;
			IDirect3DPixelShader9* psR = nullptr;
			g_dev->CreateVertexShader(blob.vs.data(), &vsR);
			g_dev->CreatePixelShader(blob.ps.data(), &psR);
			real.push_back(Draw(vsR, psR, false));
			again.push_back(Draw(vsR, psR, false));
		}
		static const char* const kWhat[] = { "after a Reset", "into a 16-bit float target", "into a 4x multisampled target", "with a clip plane", "the control" };
		std::printf("mode 10, the real pair %s, %d pairs, seed %d\n", kWhat[what < 0 || what > 4 ? 4 : what], pairs, seed);
		std::printf("  warming: %8.1f (%.3f)   the real pair, new objects: %8.1f (%.3f)   again: %8.1f (%.3f)\n", Sum(warm), Median(warm), Sum(real), Median(real), Sum(again), Median(again));
		return 0;
	}
	if (mode == 9)
	{
		// mode 9: pixel shaders that branch on b0, b1 and loop i0.x times; warmed
		//         with b0 = b1 = false and i0 = 1 (argv[4] = 0) or with the real
		//         draw's values (1), then drawn with b0 = b1 = true and i0 = 4.
		const bool same = argc > 4 && std::atoi(argv[4]) == 1;
		std::vector<std::vector<DWORD>> branching(static_cast<size_t>(pairs));
		for (int i = 0; i < pairs; ++i)
			if (!Compile(kPsBranch, "ps_3_0", seed + i, branching[static_cast<size_t>(i)]))
				return 1;
		Blob common;
		Compile(kVs, "vs_3_0", seed - 2, common.vs);
		IDirect3DVertexShader9* cvs = nullptr;
		g_dev->CreateVertexShader(common.vs.data(), &cvs);
		auto set = [&](bool on) {
			const BOOL b[2] = { on, on };
			const int loopCount[4] = { on ? 4 : 1, 0, 0, 0 };
			g_dev->SetPixelShaderConstantB(0, b, 2);
			g_dev->SetPixelShaderConstantI(0, loopCount, 1);
		};
		std::vector<double> warm, real, again;
		for (int i = 0; i < pairs; ++i)
		{
			IDirect3DPixelShader9 *psW = nullptr, *psR = nullptr;
			g_dev->CreatePixelShader(branching[static_cast<size_t>(i)].data(), &psW);
			set(same);
			warm.push_back(Draw(cvs, psW, false));
			g_dev->CreatePixelShader(branching[static_cast<size_t>(i)].data(), &psR);
			set(true);
			real.push_back(Draw(cvs, psR, false));
			again.push_back(Draw(cvs, psR, false));
		}
		std::printf("mode 9, pixel shaders drawn with b0 = b1 = true, i0 = 4 (warmed with %s), %d shaders, seed %d\n", same ? "the same" : "false, false, 1", pairs, seed);
		std::printf("  warming: %8.1f (%.3f)   the real draw, new objects: %8.1f (%.3f)   again: %8.1f (%.3f)\n", Sum(warm), Median(warm), Sum(real), Median(real), Sum(again), Median(again));
		return 0;
	}
	if (mode == 8)
	{
		// mode 8: warmed with plain float inputs in one stream (stream 0), then the
		//         real pair under a packed layout over two streams, as models use:
		//         short positions, packed normals, half-float texture coordinates,
		//         and colour and weights in a second stream. argv[4] = 1: warmed
		//         under that same layout instead.
		const bool same = argc > 4 && std::atoi(argv[4]) == 1;
		static const D3DVERTEXELEMENT9 packed[] = {
			{ 0, 0, D3DDECLTYPE_SHORT4N, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
			{ 0, 8, D3DDECLTYPE_UBYTE4N, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0 },
			{ 0, 12, D3DDECLTYPE_FLOAT16_2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0 },
			{ 1, 0, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0 },
			{ 1, 4, D3DDECLTYPE_UBYTE4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BLENDINDICES, 0 },
			D3DDECL_END()
		};
		IDirect3DVertexDeclaration9* packedDecl = nullptr;
		g_dev->CreateVertexDeclaration(packed, &packedDecl);
		IDirect3DVertexBuffer9* vb0 = nullptr;
		IDirect3DVertexBuffer9* vb1 = nullptr;
		g_dev->CreateVertexBuffer(256, 0, 0, D3DPOOL_MANAGED, &vb0, nullptr);
		g_dev->CreateVertexBuffer(256, 0, 0, D3DPOOL_MANAGED, &vb1, nullptr);
		void* into = nullptr;
		if (vb0 && SUCCEEDED(vb0->Lock(0, 0, &into, 0)))
		{
			std::memset(into, 0, 256);
			vb0->Unlock();
		}
		if (vb1 && SUCCEEDED(vb1->Lock(0, 0, &into, 0)))
		{
			std::memset(into, 0, 256);
			vb1->Unlock();
		}
		auto drawPacked = [&](IDirect3DVertexShader9* vs, IDirect3DPixelShader9* ps) {
			LARGE_INTEGER a, b;
			QueryPerformanceCounter(&a);
			g_dev->BeginScene();
			g_dev->SetVertexDeclaration(packedDecl);
			g_dev->SetStreamSource(0, vb0, 0, 16);
			g_dev->SetStreamSource(1, vb1, 0, 8);
			g_dev->SetVertexShader(vs);
			g_dev->SetPixelShader(ps);
			g_dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0, 1);
			g_dev->EndScene();
			g_query->Issue(D3DISSUE_END);
			while (g_query->GetData(nullptr, 0, D3DGETDATA_FLUSH) == S_FALSE)
				SwitchToThread();
			QueryPerformanceCounter(&b);
			return Ms(a, b);
		};
		Blob common;
		Compile(kVs, "vs_3_0", seed - 2, common.vs);
		Compile(kPs, "ps_3_0", seed - 2, common.ps);
		IDirect3DVertexShader9* cvs = nullptr;
		IDirect3DPixelShader9* cps = nullptr;
		g_dev->CreateVertexShader(common.vs.data(), &cvs);
		g_dev->CreatePixelShader(common.ps.data(), &cps);
		Draw(cvs, cps, false);
		drawPacked(cvs, cps);
		std::vector<double> warm, real, again;
		for (int i = 0; i < pairs; ++i)
		{
			const Blob& blob = blobs[static_cast<size_t>(i)];
			IDirect3DVertexShader9 *vsW = nullptr, *vsR = nullptr;
			IDirect3DPixelShader9 *psW = nullptr, *psR = nullptr;
			g_dev->CreateVertexShader(blob.vs.data(), &vsW);
			g_dev->CreatePixelShader(blob.ps.data(), &psW);
			if (same)
				warm.push_back(drawPacked(vsW, cps) + drawPacked(cvs, psW));
			else
				warm.push_back(Draw(vsW, cps, false) + Draw(cvs, psW, false));
			g_dev->CreateVertexShader(blob.vs.data(), &vsR);
			g_dev->CreatePixelShader(blob.ps.data(), &psR);
			real.push_back(drawPacked(vsR, psR));
			again.push_back(drawPacked(vsR, psR));
		}
		std::printf("mode 8, real draw under a packed two-stream layout (warmed under %s), %d pairs, seed %d\n", same ? "the same layout" : "plain floats in one stream", pairs, seed);
		std::printf("  warming: %8.1f (%.3f)   the real pair, new objects: %8.1f (%.3f)   again: %8.1f (%.3f)\n", Sum(warm), Median(warm), Sum(real), Median(real), Sum(again), Median(again));
		return 0;
	}
	if (mode == 7)
	{
		const int variant = argc > 4 ? std::atoi(argv[4]) : 1;
		for (int i = 0; i < 4; ++i)
		{
			g_dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_tex[i], nullptr);
			g_dev->CreateTexture(4, 4, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &g_dxt[i], nullptr);
		}
		g_dev->CreateTexture(4, 4, 1, D3DUSAGE_DEPTHSTENCIL, D3DFMT_D24S8, D3DPOOL_DEFAULT, &g_depthTex, nullptr);
		g_dev->CreateCubeTexture(4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_cube, nullptr);
		Blob common;
		Compile(kVs, "vs_3_0", seed - 2, common.vs);
		Compile(kPs, "ps_3_0", seed - 2, common.ps);
		IDirect3DVertexShader9* cvs = nullptr;
		IDirect3DPixelShader9* cps = nullptr;
		g_dev->CreateVertexShader(common.vs.data(), &cvs);
		g_dev->CreatePixelShader(common.ps.data(), &cps);
		ApplyVariant(0);
		Draw(cvs, cps, false);
		ApplyVariant(variant);
		Draw(cvs, cps, false);
		std::vector<double> warm, real, again;
		for (int i = 0; i < pairs; ++i)
		{
			const Blob& blob = blobs[static_cast<size_t>(i)];
			IDirect3DVertexShader9 *vsW = nullptr, *vsR = nullptr;
			IDirect3DPixelShader9 *psW = nullptr, *psR = nullptr;
			g_dev->CreateVertexShader(blob.vs.data(), &vsW);
			g_dev->CreatePixelShader(blob.ps.data(), &psW);
			ApplyVariant(variant == 9 ? 1 : 0);
			warm.push_back(Draw(vsW, cps, false) + Draw(cvs, psW, false));
			g_dev->CreateVertexShader(blob.vs.data(), &vsR);
			g_dev->CreatePixelShader(blob.ps.data(), &psR);
			ApplyVariant(variant == 9 ? 1 : variant);
			real.push_back(Draw(vsR, psR, false));
			again.push_back(Draw(vsR, psR, false));
		}
		std::printf("mode 7, real draw with variant %d (warmed with %s), %d pairs, seed %d\n", variant, variant == 9 ? "the same textures" : "none of it", pairs, seed);
		std::printf("  warming: %8.1f (%.3f)   the real pair, new objects: %8.1f (%.3f)   again: %8.1f (%.3f)\n", Sum(warm), Median(warm), Sum(real), Median(real), Sum(again), Median(again));
		return 0;
	}
	if (mode == 3 || mode == 4)
	{
		// mode 4: the same, on this thread, with the second device kept alive.
		// mode 3: each shader is warmed on a second device of the program's own,
		//         made and used on another thread (its own window, never shown),
		//         with stand-in partners; then the real pair is drawn on the first
		//         device. Does a compile carry from one device to another?
		IDirect3DDevice9* const mainDev = g_dev;
		IDirect3DQuery9* const mainQuery = g_query;
		IDirect3DVertexDeclaration9* const mainDecl = g_decl;
		std::vector<double> warm;
		bool made = false;
		auto warmOnSecond = [&] {
			WNDCLASSA wc2 = {};
			wc2.lpfnWndProc = DefWindowProcA;
			wc2.hInstance = GetModuleHandleA(nullptr);
			wc2.lpszClassName = "shaderwarm2";
			RegisterClassA(&wc2);
			const HWND wnd2 = CreateWindowA("shaderwarm2", "", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc2.hInstance, nullptr);
			D3DPRESENT_PARAMETERS pp2 = {};
			pp2.Windowed = TRUE;
			pp2.SwapEffect = D3DSWAPEFFECT_DISCARD;
			pp2.BackBufferFormat = D3DFMT_UNKNOWN;
			pp2.BackBufferWidth = 1;
			pp2.BackBufferHeight = 1;
			pp2.hDeviceWindow = wnd2;
			IDirect3DDevice9* dev2 = nullptr;
			if (!wnd2 || FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd2,
				D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED | D3DCREATE_FPU_PRESERVE, &pp2, &dev2)))
				return;
			g_dev = dev2;
			g_query = nullptr;
			g_decl = nullptr;
			dev2->CreateQuery(D3DQUERYTYPE_EVENT, &g_query);
			dev2->CreateVertexDeclaration(elements, &g_decl);
			Blob common;
			Compile(kVs, "vs_3_0", seed - 2, common.vs);
			Compile(kPs, "ps_3_0", seed - 2, common.ps);
			IDirect3DVertexShader9* cvs = nullptr;
			IDirect3DPixelShader9* cps = nullptr;
			dev2->CreateVertexShader(common.vs.data(), &cvs);
			dev2->CreatePixelShader(common.ps.data(), &cps);
			Draw(cvs, cps, false);
			for (int i = 0; i < pairs; ++i)
			{
				const Blob& blob = blobs[static_cast<size_t>(i)];
				IDirect3DVertexShader9* vsW = nullptr;
				IDirect3DPixelShader9* psW = nullptr;
				dev2->CreateVertexShader(blob.vs.data(), &vsW);
				dev2->CreatePixelShader(blob.ps.data(), &psW);
				warm.push_back(Draw(vsW, cps, false) + Draw(cvs, psW, false));
				if (mode == 3)
				{
					vsW->Release();
					psW->Release();
				}
			}
			if (mode == 3)
			{
				cvs->Release();
				cps->Release();
				g_query->Release();
				g_decl->Release();
				dev2->Release();
				DestroyWindow(wnd2);
			}
			made = true;
		};
		if (mode == 3)
		{
			std::thread worker(warmOnSecond);
			worker.join();
		}
		else
		{
			warmOnSecond();
		}
		g_dev = mainDev;
		g_query = mainQuery;
		g_decl = mainDecl;
		if (!made)
		{
			std::printf("no second device\n");
			return 1;
		}
		std::vector<double> real, again;
		for (int i = 0; i < pairs; ++i)
		{
			const Blob& blob = blobs[static_cast<size_t>(i)];
			IDirect3DVertexShader9* vsR = nullptr;
			IDirect3DPixelShader9* psR = nullptr;
			g_dev->CreateVertexShader(blob.vs.data(), &vsR);
			g_dev->CreatePixelShader(blob.ps.data(), &psR);
			real.push_back(Draw(vsR, psR, false));
			again.push_back(Draw(vsR, psR, false));
		}
		std::printf("mode %d (warmed on another device, %s), %d pairs, seed %d\n", mode, mode == 3 ? "on another thread, released" : "on this thread, kept", pairs, seed);
		std::printf("  warming: %8.1f (%.3f)   the real pair on the first device: %8.1f (%.3f)   again: %8.1f (%.3f)\n", Sum(warm), Median(warm), Sum(real), Median(real), Sum(again), Median(again));
		return 0;
	}
	if (mode == 5 || mode == 6)
		g_hidden = mode == 5 ? 1 : 2;
	if (mode != 0)
	{
		// modes 5 and 6: mode 1 with nothing written by the warming draws (5: colour
		//         write and depth off; 6: also an empty scissor rectangle).
		// mode 1: each shader is first drawn with a stand-in partner (the vertex
		//         shader with one common pixel shader, the pixel shader with one
		//         common vertex shader); then the real pair, as new objects.
		// mode 2: the real pair is first drawn under another vertex layout; then
		//         as new objects under the real one.
		Blob common;
		Compile(kVs, "vs_3_0", seed - 2, common.vs);
		Compile(kPs, "ps_3_0", seed - 2, common.ps);
		IDirect3DVertexShader9* cvs = nullptr;
		IDirect3DPixelShader9* cps = nullptr;
		g_dev->CreateVertexShader(common.vs.data(), &cvs);
		g_dev->CreatePixelShader(common.ps.data(), &cps);
		Draw(cvs, cps, false);
		std::vector<double> warm, real, again;
		for (int i = 0; i < pairs; ++i)
		{
			const Blob& blob = blobs[static_cast<size_t>(i)];
			IDirect3DVertexShader9 *vsW = nullptr, *vsR = nullptr;
			IDirect3DPixelShader9 *psW = nullptr, *psR = nullptr;
			g_dev->CreateVertexShader(blob.vs.data(), &vsW);
			g_dev->CreatePixelShader(blob.ps.data(), &psW);
			if (mode == 1 || mode == 5 || mode == 6)
			{
				warm.push_back(Draw(vsW, cps, false) + Draw(cvs, psW, false));
				g_hidden = 0;
			}
			else
			{
				g_useDecl2 = true;
				warm.push_back(Draw(vsW, psW, false));
				g_useDecl2 = false;
			}
			g_dev->CreateVertexShader(blob.vs.data(), &vsR);
			g_dev->CreatePixelShader(blob.ps.data(), &psR);
			real.push_back(Draw(vsR, psR, false));
			again.push_back(Draw(vsR, psR, false));
			if (mode == 5 || mode == 6)
				g_hidden = mode == 5 ? 1 : 2;
		}
		std::printf("mode %d (%s), %d pairs, seed %d\n", mode, mode == 1 ? "each shader warmed with a stand-in partner" : mode == 5 ? "stand-in partner, nothing written" : mode == 6 ? "stand-in partner, nothing written, empty scissor" : "warmed under another vertex layout", pairs, seed);
		std::printf("  warming: %8.1f (%.3f)   the real pair, new objects: %8.1f (%.3f)   again: %8.1f (%.3f)\n", Sum(warm), Median(warm), Sum(real), Median(real), Sum(again), Median(again));
		return 0;
	}
	std::vector<double> createA, drawA, createB, drawB, drawA2, drawBlend, drawBlend2;
	std::vector<IDirect3DVertexShader9*> keepV;
	std::vector<IDirect3DPixelShader9*> keepP;
	for (int i = 0; i < pairs; ++i)
	{
		const Blob& blob = blobs[static_cast<size_t>(i)];
		LARGE_INTEGER a, b;
		IDirect3DVertexShader9 *vsA = nullptr, *vsB = nullptr;
		IDirect3DPixelShader9 *psA = nullptr, *psB = nullptr;
		QueryPerformanceCounter(&a);
		g_dev->CreateVertexShader(blob.vs.data(), &vsA);
		g_dev->CreatePixelShader(blob.ps.data(), &psA);
		QueryPerformanceCounter(&b);
		createA.push_back(Ms(a, b));
		if (!vsA || !psA)
		{
			std::printf("shader objects not made\n");
			return 1;
		}
		drawA.push_back(Draw(vsA, psA, false));
		QueryPerformanceCounter(&a);
		g_dev->CreateVertexShader(blob.vs.data(), &vsB);
		g_dev->CreatePixelShader(blob.ps.data(), &psB);
		QueryPerformanceCounter(&b);
		createB.push_back(Ms(a, b));
		drawB.push_back(Draw(vsB, psB, false));
		drawA2.push_back(Draw(vsA, psA, false));
		// The same shaders under another render state: is the compile per state?
		drawBlend.push_back(Draw(vsA, psA, true));
		drawBlend2.push_back(Draw(vsA, psA, true));
		keepV.push_back(vsA);
		keepV.push_back(vsB);
		keepP.push_back(psA);
		keepP.push_back(psB);
	}
	std::printf("adapter: %s, driver %u.%u.%u.%u\n", id.Description, HIWORD(id.DriverVersion.HighPart), LOWORD(id.DriverVersion.HighPart),
		HIWORD(id.DriverVersion.LowPart), LOWORD(id.DriverVersion.LowPart));
	std::printf("%d pairs, seed %d (totals in ms; median per pair)\n", pairs, seed);
	std::printf("  first objects:   make %8.1f (%.3f)   first draw %8.1f (%.3f)\n", Sum(createA), Median(createA), Sum(drawA), Median(drawA));
	std::printf("  same code again: make %8.1f (%.3f)   first draw %8.1f (%.3f)\n", Sum(createB), Median(createB), Sum(drawB), Median(drawB));
	std::printf("  first objects, drawn again:              %8.1f (%.3f)\n", Sum(drawA2), Median(drawA2));
	std::printf("  first objects, another render state:     %8.1f (%.3f)   again %8.1f (%.3f)\n", Sum(drawBlend), Median(drawBlend), Sum(drawBlend2), Median(drawBlend2));
	return 0;
}
