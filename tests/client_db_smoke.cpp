// client_db_smoke: cl.db switched to WAL mode and back (src/client_db.h), on
// real databases made with the same SQLite, in a scratch folder:
//   client_db_smoke <scratch folder>
// Including the state the game leaves behind: a database in WAL mode whose
// cl.db-wal still holds changes, because the connection was never closed.
#include "../src/client_db.h"

#include "sqlite3.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

using namespace client_db;

static int g_failed = 0;
static void Check(bool ok, const char* what)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		++g_failed;
}

static std::string Narrow(const std::wstring& w)
{
	std::string s;
	for (wchar_t c : w)
		s += static_cast<char>(c);
	return s;
}

static bool Exists(const std::wstring& p)
{
	return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static long long SizeOf(const std::wstring& p)
{
	WIN32_FILE_ATTRIBUTE_DATA a;
	if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a))
		return -1;
	return (static_cast<long long>(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
}

static void Exec(sqlite3* db, const char* sql)
{
	sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
}

static long long Count(const std::wstring& path)
{
	sqlite3* db = nullptr;
	if (sqlite3_open_v2(Narrow(path).c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK)
	{
		sqlite3_close(db);
		return -1;
	}
	sqlite3_stmt* st = nullptr;
	long long n = -1;
	if (sqlite3_prepare_v2(db, "SELECT count(*) FROM modelinfo", -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
		n = sqlite3_column_int64(st, 0);
	sqlite3_finalize(st);
	sqlite3_close(db);
	return n;
}

// A database like the game's: rollback journal, a modelinfo table with `rows` rows.
static void Make(const std::wstring& path, int rows)
{
	DeleteFileW(path.c_str());
	DeleteFileW((path + L"-wal").c_str());
	DeleteFileW((path + L"-shm").c_str());
	sqlite3* db = nullptr;
	sqlite3_open(Narrow(path).c_str(), &db);
	Exec(db, "CREATE TABLE modelinfo (name TEXT PRIMARY KEY, info TEXT)");
	Exec(db, "BEGIN");
	for (int i = 0; i < rows; ++i)
	{
		const std::string q = "INSERT INTO modelinfo VALUES ('models/m" + std::to_string(i) + ".mdl', '" + std::string(200, 'x') + "')";
		Exec(db, q.c_str());
	}
	Exec(db, "COMMIT");
	sqlite3_close(db);
}

static void Copy(const std::wstring& from, const std::wstring& to)
{
	CopyFileW(from.c_str(), to.c_str(), FALSE);
}

int wmain(int argc, wchar_t** argv)
{
	if (argc < 2)
	{
		std::printf("usage: client_db_smoke <scratch folder>\n");
		return 2;
	}
	sqlite3_initialize();
	wchar_t full[MAX_PATH];
	GetFullPathNameW(argv[1], MAX_PATH, full, nullptr);
	const std::wstring dir = full;
	CreateDirectoryW(dir.c_str(), nullptr);
	const std::wstring db = dir + L"\\cl.db", marker = dir + L"\\client_db_wal.txt";
	DeleteFileW(marker.c_str());

	// What to do.
	Check(Decide(true, "delete", false) == Action::ToWal && Decide(true, "DELETE", true) == Action::ToWal, "decide: on, the default becomes WAL");
	Check(Decide(true, "wal", false) == Action::None && Decide(true, "truncate", false) == Action::None
		&& Decide(true, "memory", false) == Action::None && Decide(true, "", false) == Action::None, "decide: on, WAL or another mode, nothing");
	Check(Decide(false, "wal", true) == Action::ToDelete && Decide(false, "WAL", true) == Action::ToDelete, "decide: off, WAL the pack set goes back");
	Check(Decide(false, "wal", false) == Action::None && Decide(false, "delete", true) == Action::None
		&& Decide(false, "truncate", true) == Action::None, "decide: off, WAL it didn't set, or another mode, nothing");
	const std::string text = "meowy_hitch_sampler=0\r\nmeowy_fast_client_db=1\r\nmeowy_fast_client_db_x=0\n";
	Check(SettingOn(text, "meowy_fast_client_db") && !SettingOn(text, "meowy_hitch_sampler") && !SettingOn(text, "meowy_fast_client"),
		"setting: on, off, and not a longer name's prefix");
	Check(!SettingOn("meowy_fast_client_db=yes", "meowy_fast_client_db") && !SettingOn("", "meowy_fast_client_db") && !SettingOn(text, nullptr),
		"setting: anything but a number, or missing, is off");

	// On.
	Make(db, 500);
	Check(Mode(db) == "delete" && Apply(db, marker, false) == "default", "start: the game's default, nothing done while off");
	Check(Apply(db, marker, true) == "wal" && Mode(db) == "wal" && Exists(marker), "on: WAL, and the marker");
	Check(!Exists(db + L"-wal") && Count(db) == 500, "on: closed cleanly, every row there");
	Check(Apply(db, marker, true) == "wal", "on again: nothing more to do");

	// What a game leaves: changes in cl.db-wal, the connection never closed.
	const std::wstring left = dir + L"\\left";
	CreateDirectoryW(left.c_str(), nullptr);
	{
		sqlite3* game = nullptr;
		sqlite3_open(Narrow(db).c_str(), &game);
		Exec(game, "PRAGMA wal_autocheckpoint = 0");   // as if the game had written less than a checkpoint's worth
		for (int i = 500; i < 800; ++i)
		{
			const std::string q = "INSERT INTO modelinfo VALUES ('models/m" + std::to_string(i) + ".mdl', 'y')";
			Exec(game, q.c_str());
		}
		// While the game has it open: nothing is done.
		Check(Apply(db, marker, false) == "in use", "in use: the game has it open, nothing done");
		// The files as they are at this moment, as if the game had been closed now.
		Copy(db, left + L"\\cl.db");
		Copy(db + L"-wal", left + L"\\cl.db-wal");
		Copy(db + L"-shm", left + L"\\cl.db-shm");
		sqlite3_close(game);
	}
	const std::wstring ldb = left + L"\\cl.db", lmarker = left + L"\\client_db_wal.txt";
	Copy(marker, lmarker);
	Check(SizeOf(ldb + L"-wal") > 0, "left: cl.db-wal holds the game's changes");
	Check(Apply(ldb, lmarker, false) == "default", "off: back to the default mode");
	Check(Mode(ldb) == "delete" && !Exists(lmarker), "off: the mode, and the marker gone");
	Check(Count(ldb) == 800 && !Exists(ldb + L"-wal"), "off: the changes cl.db-wal held are in cl.db, and it's gone");

	// Left alone.
	{
		sqlite3* other = nullptr;
		sqlite3_open(Narrow(ldb).c_str(), &other);
		Exec(other, "PRAGMA journal_mode = WAL");   // someone else's WAL: no marker
		sqlite3_close(other);
		Check(Apply(ldb, lmarker, false) == "wal" && Mode(ldb) == "wal", "left alone: WAL the pack didn't set");
		sqlite3_open(Narrow(ldb).c_str(), &other);
		Exec(other, "PRAGMA journal_mode = DELETE");
		sqlite3_close(other);
	}
	Check(Apply(dir + L"\\missing.db", marker, true) == "not found" && !Exists(dir + L"\\missing.db"), "not there: nothing made");
	{
		const std::wstring junk = dir + L"\\junk.db";
		std::ofstream(Narrow(junk), std::ios::binary) << std::string(4096, 'j');
		const std::string r = Apply(junk, marker, true);
		Check(r != "wal" && r.find("left alone") == 0 || r.find("couldn't") == 0, "not a database: left alone");
		std::ifstream in(Narrow(junk), std::ios::binary);
		const std::string after((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		Check(after == std::string(4096, 'j'), "not a database: not a byte changed");
	}
	{
		// A damaged database: its check fails, so it isn't switched.
		const std::wstring bad = dir + L"\\bad.db";
		Make(bad, 500);
		std::fstream f(Narrow(bad), std::ios::binary | std::ios::in | std::ios::out);
		f.seekp(4096);   // the second page's own header: not a page SQLite can read
		const std::string garbage(2000, '\x7f');
		f.write(garbage.data(), static_cast<std::streamsize>(garbage.size()));
		f.close();
		const std::string r = Apply(bad, dir + L"\\bad_marker.txt", true);
		Check(r != "wal" && Mode(bad) == "delete" && r.find("left alone: SQLite's check") == 0 && r.find('\n') == std::string::npos,
			"damaged: left alone, and said in one line");
	}

	std::printf("%s (%d failed)\n", g_failed ? "FAILED" : "all passed", g_failed);
	return g_failed ? 1 : 0;
}
