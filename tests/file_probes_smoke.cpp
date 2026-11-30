// file_probes_smoke: the game's file checks answered from folder listings
// (src/file_probes.h), against real folders in a scratch directory.
//   file_probes_smoke <scratch folder>
// The decision each hook makes before Windows is asked: what is a plain read
// of something that must exist, which paths can be answered, that a name a
// folder doesn't have is "not there" and one it has is not, that anything
// that may write drops the listing first, and that the folders the cache never
// lists are never answered. The hooks themselves need the game's
// filesystem_stdio.dll, which isn't here: Install must say so and change nothing.
#include "../src/file_probes.h"
#include "../src/fs_cache.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <string>

using namespace file_probes;

static int g_failed = 0;
static void Check(bool ok, const char* what)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		++g_failed;
}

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

static void WriteFileOf(const std::wstring& path)
{
	HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h != INVALID_HANDLE_VALUE)
	{
		DWORD n = 0;
		WriteFile(h, "x", 1, &n, nullptr);
		CloseHandle(h);
	}
}

int wmain(int argc, wchar_t** argv)
{
	if (argc < 2)
	{
		std::printf("usage: file_probes_smoke <scratch folder>\n");
		return 2;
	}
	wchar_t full[MAX_PATH];
	GetFullPathNameW(argv[1], MAX_PATH, full, nullptr);
	const std::wstring root = full;
	const std::wstring game = root + L"\\common\\GarrysMod\\garrysmod";
	MakeDirs(game + L"\\materials\\models");
	MakeDirs(game + L"\\data\\stuff");
	WriteFileOf(game + L"\\materials\\models\\there.vmt");
	const std::string mats = Narrowed(game) + "\\materials\\models\\";

	// What counts as only reading something that exists.
	Check(detail::ReadsExisting(GENERIC_READ, OPEN_EXISTING), "reads: a plain read");
	Check(detail::ReadsExisting(0, OPEN_EXISTING) && detail::ReadsExisting(FILE_READ_ATTRIBUTES, OPEN_EXISTING), "reads: asking about a file");
	Check(!detail::ReadsExisting(GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING) && !detail::ReadsExisting(GENERIC_WRITE, OPEN_EXISTING), "reads: not with write access");
	Check(!detail::ReadsExisting(GENERIC_ALL, OPEN_EXISTING) && !detail::ReadsExisting(DELETE, OPEN_EXISTING)
		&& !detail::ReadsExisting(FILE_APPEND_DATA, OPEN_EXISTING) && !detail::ReadsExisting(FILE_WRITE_ATTRIBUTES, OPEN_EXISTING), "reads: nor anything else that changes it");
	Check(!detail::ReadsExisting(GENERIC_READ, CREATE_ALWAYS) && !detail::ReadsExisting(GENERIC_READ, OPEN_ALWAYS)
		&& !detail::ReadsExisting(GENERIC_READ, CREATE_NEW) && !detail::ReadsExisting(GENERIC_READ, TRUNCATE_EXISTING), "reads: nor an open that may create it");

	// Wide paths: ASCII only, and only if they fit.
	char buf[32];
	Check(detail::Narrow(L"C:\\a\\b.txt", buf, sizeof(buf)) && std::string(buf) == "C:\\a\\b.txt", "narrow: an ASCII path");
	Check(!detail::Narrow(L"C:\\a\\\x00e9.txt", buf, sizeof(buf)), "narrow: not a path with other letters");
	Check(!detail::Narrow(L"C:\\a\\this_name_is_much_too_long_for_it.txt", buf, sizeof(buf)), "narrow: not one that doesn't fit");
	Check(!detail::Narrow(L"", buf, sizeof(buf)) && !detail::Narrow(nullptr, buf, sizeof(buf)), "narrow: not nothing");

	// A join's file work is grouped by folder and extension, below the game's folder.
	Check(detail::ShortPath("D:\\SteamLibrary\\steamapps\\common\\GarrysMod\\garrysmod\\materials\\Models\\Car.VTF") == "materials/models/car.vtf",
		"join keys: the path below the game's folder, lower case");
	Check(detail::FolderKey("D:\\SteamLibrary\\steamapps\\common\\GarrysMod\\garrysmod\\materials\\models\\props\\car.vtf") == "materials/models *.vtf",
		"join keys: two folders and the extension");
	Check(detail::FolderKey("C:/x/GarrysMod/garrysmod/cfg/config.cfg") == "cfg *.cfg" && detail::FolderKey("C:/x/garrysmod/sv.db") == "(top) *.db",
		"join keys: one folder, or none");
	Check(detail::FolderKey("D:/s/steamapps/workshop/content/4000/123456/models/a/b/x.mdl") == "workshop/models *.mdl"
		&& detail::ShortPath("D:/s/steamapps/workshop/content/4000/123456/x.gma") == "workshop/x.gma",
		"join keys: a Workshop item's folder");
	Check(detail::FolderKey("C:/garrysmod/maps/README") == "maps (no extension)" && detail::FolderKey(nullptr) == "(top) (no extension)",
		"join keys: no extension, no path");
	Check(detail::ShortPath(("C:/" + std::string(200, 'a') + "/b.txt").c_str()).size() == 80, "join keys: elsewhere, the end of the path");

	// The answer.
	bool writes = true;
	Check(detail::AnswerAbsent((mats + "missing.vmt").c_str(), GENERIC_READ, OPEN_EXISTING, &writes) && !writes, "answer: a name the folder doesn't have is not there");
	Check(!detail::AnswerAbsent((mats + "there.vmt").c_str(), GENERIC_READ, OPEN_EXISTING, &writes), "answer: a name it has goes to Windows");
	Check(!detail::AnswerAbsent((mats + "THERE.VMT").c_str(), GENERIC_READ, OPEN_EXISTING, &writes), "answer: whatever its case");
	Check(detail::AnswerAbsent((mats + "nofolder\\x.vmt").c_str(), 0, OPEN_EXISTING, &writes), "answer: a folder that isn't there has nothing");
	// Which of the two Windows would have said: the game stops asking about a folder it is told isn't there.
	bool noFolder = false;
	Check(detail::AnswerAbsent((mats + "nofolder\\x.vmt").c_str(), 0, OPEN_EXISTING, &writes, &noFolder) && noFolder, "answer: a missing folder is \"path not found\"");
	Check(detail::AnswerAbsent((mats + "nofolder\\deeper\\x.vmt").c_str(), 0, OPEN_EXISTING, &writes, &noFolder) && noFolder, "answer: so is anything below it");
	Check(detail::AnswerAbsent((mats + "missing.vmt").c_str(), 0, OPEN_EXISTING, &writes, &noFolder) && !noFolder, "answer: a missing file in a folder that is there is \"file not found\"");
	{
		// And it is what Windows says for the same two.
		SetLastError(0);
		const bool a1 = GetFileAttributesA((mats + "nofolder\\x.vmt").c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_PATH_NOT_FOUND;
		SetLastError(0);
		const bool a2 = GetFileAttributesA((mats + "missing.vmt").c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND;
		Check(a1 && a2, "answer: the same two errors Windows gives");
	}
	Check(!detail::AnswerAbsent((Narrowed(game) + "\\data\\stuff\\missing.txt").c_str(), GENERIC_READ, OPEN_EXISTING, &writes),
		"answer: never for a folder the game writes to while you play");
	Check(!detail::AnswerAbsent("materials\\models\\missing.vmt", GENERIC_READ, OPEN_EXISTING, &writes), "answer: never for a path that isn't a full one");
	Check(!detail::AnswerAbsent(nullptr, GENERIC_READ, OPEN_EXISTING, &writes), "answer: never for no path");

	// A write: never answered, and what the folder had is forgotten, so the new file is seen.
	const std::string fresh = mats + "fresh.vmt";
	Check(detail::AnswerAbsent(fresh.c_str(), GENERIC_READ, OPEN_EXISTING, &writes), "write: not there yet");
	writes = false;
	Check(!detail::AnswerAbsent(fresh.c_str(), GENERIC_WRITE, CREATE_ALWAYS, &writes) && writes, "write: an open that may create it is never answered, and says it writes");
	WriteFileOf(game + L"\\materials\\models\\fresh.vmt");
	fs_cache::detail::InvalidatePath(fresh.c_str());   // what the hook does after the call
	Check(!detail::AnswerAbsent(fresh.c_str(), GENERIC_READ, OPEN_EXISTING, &writes), "write: the file it made is there afterwards");
	Check(detail::AnswerAbsent((mats + "missing.vmt").c_str(), GENERIC_READ, OPEN_EXISTING, &writes), "write: and what isn't there still isn't");

	// The same answer Windows gives, for every name tried.
	bool same = true;
	for (const char* name : { "there.vmt", "missing.vmt", "fresh.vmt", "there.vm", "there.vmt.bak", "nofolder\\a.vmt" })
	{
		const std::string path = mats + name;
		const bool real = GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
		const bool absent = detail::AnswerAbsent(path.c_str(), GENERIC_READ, OPEN_EXISTING, &writes);
		same = same && !(real && absent);       // never "not there" for something that is
		same = same && (real || absent);        // and every miss here is answered
	}
	Check(same, "answer: agrees with Windows for every name tried");

	// Without the game's filesystem DLL nothing is hooked.
	std::string why;
	Check(!Install(why) && !why.empty() && !Installed(), "install: refuses without filesystem_stdio.dll, and says why");
	Check(Uninstall(), "uninstall: nothing to take out");
	const Totals t = Read();
	Check(t.calls == 0 && t.answered == 0, "counts: nothing counted without the hooks");
	Check(Describe() == "not in place", "describe: says it isn't in place");

	std::printf("%s (%d failed)\n", g_failed ? "FAILED" : "all passed", g_failed);
	return g_failed ? 1 : 0;
}
