// file_probes_bench: what one answered file check costs (src/file_probes.h).
//   file_probes_bench <scratch folder>
// The shape measured in the game when models are first shown: the same
// texture asked for in a dozen search folders, twice each, almost every one
// in a folder that doesn't exist. Prints nanoseconds per check for the first
// time through (folders not known yet) and for a second time.
#include "../src/file_probes.h"
#include "../src/fs_cache.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

static std::string Narrowed(const std::wstring& w)
{
	std::string s;
	for (wchar_t c : w)
		s += static_cast<char>(c);
	return s;
}

static void MakeDirs(const std::wstring& path)
{
	for (size_t i = 3; i <= path.size(); ++i)
		if (i == path.size() || path[i] == L'\\')
			CreateDirectoryW(path.substr(0, i).c_str(), nullptr);
}

static double Ms(LARGE_INTEGER a, LARGE_INTEGER b)
{
	LARGE_INTEGER f;
	QueryPerformanceFrequency(&f);
	return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}

int wmain(int argc, wchar_t** argv)
{
	if (argc < 2)
	{
		std::printf("usage: file_probes_bench <scratch folder>\n");
		return 2;
	}
	wchar_t full[MAX_PATH];
	GetFullPathNameW(argv[1], MAX_PATH, full, nullptr);
	const std::wstring game = std::wstring(full) + L"\\steamapps\\common\\GarrysMod\\garrysmod";
	// A dozen search folders: each exists, none has the models' folders.
	std::vector<std::string> roots;
	for (int i = 0; i < 12; ++i)
	{
		const std::wstring root = game + L"\\addons\\addon_number_" + std::to_wstring(i);
		MakeDirs(root + L"\\materials\\models");
		roots.push_back(Narrowed(root));
	}
	// 190 model folders with 10 textures each: 1,900 names, 12 roots, asked twice = 45,600 checks.
	std::vector<std::string> paths;
	for (int m = 0; m < 190; ++m)
		for (int t = 0; t < 10; ++t)
			for (const std::string& root : roots)
				for (int twice = 0; twice < 2; ++twice)
					paths.push_back(root + "\\materials\\models\\props_folder_" + std::to_string(m) + "\\texture_name_" + std::to_string(t) + ".vtf");

	for (int pass = 0; pass < 3; ++pass)
	{
		size_t answered = 0, noFolders = 0;
		LARGE_INTEGER a, b;
		QueryPerformanceCounter(&a);
		for (const std::string& p : paths)
		{
			bool writes = false, noFolder = false;
			if (file_probes::detail::AnswerAbsent(p.c_str(), GENERIC_READ, OPEN_EXISTING, &writes, &noFolder))
				++answered;
			if (noFolder)
				++noFolders;
		}
		QueryPerformanceCounter(&b);
		const double ms = Ms(a, b);
		std::printf("pass %d: %zu checks, %zu answered (%zu no folder), %.1f ms, %.0f ns each, %zu folders known\n", pass + 1, paths.size(), answered,
			noFolders, ms, ms * 1e6 / static_cast<double>(paths.size()), fs_cache::detail::Folders());
	}
	return 0;
}
