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
	g_dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(Vertex));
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
	if (mode != 0)
	{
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
			if (mode == 1)
			{
				warm.push_back(Draw(vsW, cps, false) + Draw(cvs, psW, false));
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
		}
		std::printf("mode %d (%s), %d pairs, seed %d\n", mode, mode == 1 ? "each shader warmed with a stand-in partner" : "warmed under another vertex layout", pairs, seed);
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
