// pack_blob <in> <out>: compresses a file with Windows' Compression API (LZMS,
// buffer mode), as dxvk::Unpack (src/dxvk.h) reads it back. A build step only
// (CMakeLists.txt): the DXVK d3d9.dll the pack carries, 7.3 MB as a file, is
// about a third of that inside gmcl_meowy_win64.dll.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <compressapi.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#pragma comment(lib, "cabinet.lib")

int wmain(int argc, wchar_t** argv)
{
	if (argc != 3)
	{
		std::fprintf(stderr, "usage: pack_blob <in> <out>\n");
		return 2;
	}
	std::ifstream in(argv[1], std::ios::binary);
	const std::vector<char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (data.empty())
	{
		std::fprintf(stderr, "pack_blob: can't read the input\n");
		return 1;
	}
	COMPRESSOR_HANDLE c = nullptr;
	if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &c))
	{
		std::fprintf(stderr, "pack_blob: no LZMS compressor (%lu)\n", GetLastError());
		return 1;
	}
	SIZE_T need = 0;
	Compress(c, data.data(), data.size(), nullptr, 0, &need);
	std::vector<char> out(need);
	SIZE_T got = 0;
	const bool ok = need > 0 && Compress(c, data.data(), data.size(), out.data(), out.size(), &got);
	CloseCompressor(c);
	if (!ok)
	{
		std::fprintf(stderr, "pack_blob: compression failed (%lu)\n", GetLastError());
		return 1;
	}
	std::ofstream o(argv[2], std::ios::binary | std::ios::trunc);
	o.write(out.data(), static_cast<std::streamsize>(got));
	if (!o.good())
	{
		std::fprintf(stderr, "pack_blob: can't write the output\n");
		return 1;
	}
	std::printf("pack_blob: %zu -> %zu bytes\n", data.size(), static_cast<size_t>(got));
	return 0;
}
