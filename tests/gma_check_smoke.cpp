// gma_check_smoke: is a .gma whole (src/gma_check.h), on files made here.
//   gma_check_smoke <empty scratch folder>
//   gma_check_smoke --real <a .gma, or a folder of them>   (read-only: prints each verdict)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../src/gma_check.h"

static int g_count = 0, g_failures = 0;

static void Check(const char* name, bool ok)
{
	++g_count;
	if (!ok)
	{
		++g_failures;
		std::printf("FAIL %s\n", name);
	}
}

static std::wstring Widen(const char* s)
{
	const int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
	std::wstring w(n > 0 ? n - 1 : 0, L'\0');
	if (n > 1)
		MultiByteToWideChar(CP_ACP, 0, s, -1, &w[0], n);
	return w;
}

static void Le(std::vector<uint8_t>& b, uint64_t v, int n)
{
	for (int i = 0; i < n; ++i)
		b.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
static void Str(std::vector<uint8_t>& b, const std::string& s)
{
	b.insert(b.end(), s.begin(), s.end());
	b.push_back(0);
}

// A version 3 gma with `files` files of `each` bytes; `index` gets where the data starts.
static std::vector<uint8_t> Gma(int files, uint64_t each, size_t* index = nullptr, const std::string& desc = "a test addon")
{
	std::vector<uint8_t> b = { 'G', 'M', 'A', 'D', 3 };
	Le(b, 76561198000000000ull, 8);
	Le(b, 1700000000, 8);
	Str(b, "");   // no required content
	Str(b, "Test addon");
	Str(b, desc);
	Str(b, "Author");
	Le(b, 1, 4);
	for (int i = 1; i <= files; ++i)
	{
		Le(b, static_cast<uint64_t>(i), 4);
		Str(b, "lua/autorun/file" + std::to_string(i) + ".lua");
		Le(b, each, 8);
		Le(b, 0x12345678, 4);
	}
	Le(b, 0, 4);
	if (index)
		*index = b.size();
	b.resize(b.size() + static_cast<size_t>(each) * files, 'x');
	Le(b, 0xDEADBEEF, 4);   // the trailing CRC the game writes
	return b;
}

static void Write(const std::wstring& path, const std::vector<uint8_t>& b, size_t len)
{
	HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	DWORD w = 0;
	if (len)
		WriteFile(h, b.data(), static_cast<DWORD>(len), &w, nullptr);
	CloseHandle(h);
}

static bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

int main(int argc, char** argv)
{
	using namespace gma_check;
	if (argc < 2)
	{
		std::printf("usage: gma_check_smoke <empty scratch folder>\n       gma_check_smoke --real <a .gma, or a folder of them>\n");
		return 2;
	}
	if (argc >= 3 && std::string(argv[1]) == "--real")
	{
		const std::wstring at = Widen(argv[2]);
		std::vector<std::wstring> paths;
		if (GetFileAttributesW(at.c_str()) & FILE_ATTRIBUTE_DIRECTORY)
		{
			WIN32_FIND_DATAW f;
			HANDLE h = FindFirstFileW((at + L"\\*.gma").c_str(), &f);
			if (h != INVALID_HANDLE_VALUE)
			{
				do paths.push_back(at + L"\\" + f.cFileName); while (FindNextFileW(h, &f));
				FindClose(h);
			}
		}
		else
			paths.push_back(at);
		const ULONGLONG t0 = GetTickCount64();
		int bad = 0;
		for (const std::wstring& p : paths)
		{
			const Result r = gma_check::Check(p);
			if (r.verdict != Verdict::Whole)
			{
				++bad;
				std::printf("%-10s %ls (%llu of %llu bytes)\n", Describe(r.verdict), p.c_str(), r.size, r.needed);
			}
		}
		std::printf("%zu checked, %d not whole, %llu ms\n", paths.size(), bad, GetTickCount64() - t0);
		return 0;
	}
	const std::wstring dir = Widen(argv[1]);

	size_t index = 0;
	const std::vector<uint8_t> good = Gma(3, 1000, &index);
	Result r;
	Check("parse: a whole gma", Parse(good.data(), good.size(), good.size(), r) && r.verdict == Verdict::Whole && r.files == 3
		&& r.needed == index + 3000);
	Check("parse: only its index is needed", Parse(good.data(), index, good.size(), r) && r.verdict == Verdict::Whole);
	Check("parse: more is asked for mid-index", !Parse(good.data(), index - 5, good.size(), r));
	Check("parse: cut in its data", Parse(good.data(), index, index + 2999, r) && r.verdict == Verdict::Short && r.needed == index + 3000);
	Check("parse: cut in its index", Parse(good.data(), index - 5, index - 5, r) && r.verdict == Verdict::Short);
	Check("parse: no trailing CRC is fine", Parse(good.data(), index, index + 3000, r) && r.verdict == Verdict::Whole);
	const std::vector<uint8_t> junk = { 'P', 'K', 3, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	Check("parse: not a gma", Parse(junk.data(), junk.size(), junk.size(), r) && r.verdict == Verdict::NotGma);
	const std::vector<uint8_t> tiny = { 'G', 'M' };
	Check("parse: two bytes", Parse(tiny.data(), tiny.size(), tiny.size(), r) && r.verdict == Verdict::Short);
	std::vector<uint8_t> huge = Gma(1, 10, &index);
	for (int i = 0; i < 8; ++i)
		huge[index - 4 - 12 + i] = 0xFF;   // the one file's size: absurd
	Check("parse: an absurd file size", Parse(huge.data(), huge.size(), huge.size(), r) && r.verdict == Verdict::NotGma);
	const std::vector<uint8_t> v1 = [] {
		std::vector<uint8_t> b = { 'G', 'M', 'A', 'D', 1 };
		Le(b, 0, 8); Le(b, 0, 8);
		Str(b, "n"); Str(b, "d"); Str(b, "a"); Le(b, 1, 4);
		Le(b, 1, 4); Str(b, "x.lua"); Le(b, 4, 8); Le(b, 0, 4); Le(b, 0, 4);
		b.insert(b.end(), { 'a', 'b', 'c', 'd' });
		return b;
	}();
	Check("parse: version 1 (no required content list)", Parse(v1.data(), v1.size(), v1.size(), r) && r.verdict == Verdict::Whole && r.files == 1);

	// Files: a big index read in more than one go, a short one, a missing one.
	const std::vector<uint8_t> many = Gma(5000, 1, &index, std::string(1000, 'd'));
	Write(dir + L"\\many.gma", many, many.size());
	r = gma_check::Check(dir + L"\\many.gma");
	Check("check: a 5000-file index, read in several goes", r.verdict == Verdict::Whole && r.files == 5000 && r.size == many.size());
	Write(dir + L"\\short.gma", good, good.size() - 600);
	Check("check: cut short", gma_check::Check(dir + L"\\short.gma").verdict == Verdict::Short);
	Write(dir + L"\\empty.gma", good, 0);
	Check("check: empty", gma_check::Check(dir + L"\\empty.gma").verdict == Verdict::Short);
	Check("check: missing", gma_check::Check(dir + L"\\nothing.gma").verdict == Verdict::Unreadable);

	// The batch: a damaged legacy copy is deleted, a damaged Steam copy only reported.
	Write(dir + L"\\legacy_short.gma", good, good.size() - 600);
	Write(dir + L"\\steam_short.gma", good, good.size() - 600);
	Write(dir + L"\\fine.gma", good, good.size());
	Check("batch: starts", Start({ { "1", dir + L"\\legacy_short.gma", true }, { "2", dir + L"\\steam_short.gma", false },
		{ "3", dir + L"\\fine.gma", true } }));
	std::vector<Outcome> all;
	bool done = false;
	for (int i = 0; i < 200 && !done; ++i)
	{
		Sleep(10);
		for (Outcome& o : Take(done))
			all.push_back(o);
	}
	Check("batch: three outcomes", done && all.size() == 3);
	if (all.size() == 3)
	{
		Check("batch: the legacy copy cut short is deleted", all[0].id == "1" && all[0].result.verdict == Verdict::Short && all[0].deleted
			&& !Exists(dir + L"\\legacy_short.gma"));
		Check("batch: Steam's copy is left where it is", all[1].result.verdict == Verdict::Short && !all[1].deleted
			&& Exists(dir + L"\\steam_short.gma"));
		Check("batch: a whole legacy copy stays", all[2].result.verdict == Verdict::Whole && !all[2].deleted && Exists(dir + L"\\fine.gma"));
	}

	std::printf("%d checks, %d failed\n", g_count, g_failures);
	return g_failures ? 1 : 0;
}
