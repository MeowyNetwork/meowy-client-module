#include "client_db.h"

#include <cstdlib>
#include <cstring>

#include "sqlite3.h"

namespace client_db
{
	namespace
	{
		std::string Lower(const std::string& s)
		{
			std::string out = s;
			for (char& c : out)
				if (c >= 'A' && c <= 'Z')
					c = static_cast<char>(c - 'A' + 'a');
			return out;
		}

		// The first column of the first row of `sql`, or "" (and `ok` false) on an error.
		std::string One(sqlite3* db, const char* sql, bool& ok)
		{
			ok = false;
			sqlite3_stmt* st = nullptr;
			if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK || !st)
				return std::string();
			std::string out;
			const int rc = sqlite3_step(st);
			if (rc == SQLITE_ROW)
			{
				const unsigned char* text = sqlite3_column_text(st, 0);
				if (text)
					out = reinterpret_cast<const char*>(text);
				ok = true;
			}
			else if (rc == SQLITE_DONE)
			{
				ok = true;
			}
			sqlite3_finalize(st);
			return out;
		}
	}

	Action Decide(bool want, const std::string& mode, bool marker)
	{
		const std::string m = Lower(mode);
		if (want && m == "delete")
			return Action::ToWal;
		if (!want && m == "wal" && marker)
			return Action::ToDelete;
		return Action::None;
	}

	bool SettingOn(const std::string& text, const char* name)
	{
		if (!name || !*name)
			return false;
		const std::string key = std::string(name) + "=";
		size_t at = 0;
		while (at < text.size())
		{
			size_t end = text.find('\n', at);
			if (end == std::string::npos)
				end = text.size();
			std::string line = text.substr(at, end - at);
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			at = end + 1;
			if (line.compare(0, key.size(), key) != 0)
				continue;
			const std::string value = line.substr(key.size());
			if (value.empty())
				return false;
			char* stop = nullptr;
			const double v = std::strtod(value.c_str(), &stop);
			return stop && *stop == '\0' && v != 0;
		}
		return false;
	}
}

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "file_util.h"

namespace client_db
{
	namespace
	{
		std::string Utf8(const std::wstring& w)
		{
			const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
			std::string out(n > 0 ? n - 1 : 0, '\0');
			if (n > 1)
				WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &out[0], n, nullptr, nullptr);
			return out;
		}

		// Whether anything has the file open: opened with no sharing, closed at once.
		// "" when nothing has, else what to say.
		std::string Busy(const std::wstring& path)
		{
			const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (h != INVALID_HANDLE_VALUE)
			{
				CloseHandle(h);
				return std::string();
			}
			const DWORD e = GetLastError();
			if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
				return "not found";
			return e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION ? "in use" : "couldn't be opened";
		}

		// Opens `path` with the pack's SQLite: never creating it, waiting for no lock.
		sqlite3* Open(const std::wstring& path, std::string& why)
		{
			sqlite3_initialize();
			sqlite3* db = nullptr;
			const int rc = sqlite3_open_v2(Utf8(path).c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOMUTEX, nullptr);
			if (rc != SQLITE_OK)
			{
				why = std::string("couldn't be opened: ") + (db ? sqlite3_errmsg(db) : sqlite3_errstr(rc));
				if (db)
					sqlite3_close(db);
				return nullptr;
			}
			sqlite3_busy_timeout(db, 0);
			return db;
		}
	}

	std::string Mode(const std::wstring& path)
	{
		if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
			return "not found";
		std::string why;
		sqlite3* db = Open(path, why);
		if (!db)
			return why;
		bool ok = false;
		const std::string mode = Lower(One(db, "PRAGMA journal_mode", ok));
		const std::string error = ok ? std::string() : std::string(sqlite3_errmsg(db));
		sqlite3_close(db);
		return ok ? mode : "couldn't be read: " + error;
	}

	std::string Apply(const std::wstring& path, const std::wstring& marker, bool want)
	{
		const std::string busy = Busy(path);
		if (!busy.empty())
			return busy;
		std::string why;
		sqlite3* db = Open(path, why);
		if (!db)
			return why;
		bool ok = false;
		const std::string mode = Lower(One(db, "PRAGMA journal_mode", ok));
		if (!ok)
		{
			const std::string e = sqlite3_errmsg(db);
			sqlite3_close(db);
			return e.find("locked") != std::string::npos || e.find("busy") != std::string::npos ? "in use" : "left alone: " + e;
		}
		const Action action = Decide(want, mode, GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES);
		if (action == Action::None)
		{
			sqlite3_close(db);
			return mode == "delete" ? "default" : mode;
		}
		// Only a database SQLite finds whole is changed.
		const std::string check = One(db, "PRAGMA quick_check", ok);
		if (!ok || check != "ok")
		{
			std::string e = ok ? check : std::string(sqlite3_errmsg(db));
			sqlite3_close(db);
			const size_t line = e.find('\n');
			if (line != std::string::npos)
				e = e.substr(0, line) + " ...";
			return "left alone: SQLite's check of it says " + e.substr(0, 200);
		}
		const std::string now = Lower(One(db, action == Action::ToWal ? "PRAGMA journal_mode = WAL" : "PRAGMA journal_mode = DELETE", ok));
		const std::string error = ok ? std::string() : std::string(sqlite3_errmsg(db));
		// Closing the last connection writes in what a WAL holds and removes it.
		const bool closed = sqlite3_close(db) == SQLITE_OK;
		if (!ok)
			return error.find("locked") != std::string::npos || error.find("busy") != std::string::npos ? "in use" : "left alone: " + error;
		if (action == Action::ToWal && now == "wal")
		{
			file_util::WriteAtomic(marker, "cl.db was switched to WAL by the pack (meowy_fast_client_db)\n", file_util::Durability::Relaxed);
			return "wal";
		}
		if (action == Action::ToDelete && now == "delete")
		{
			DeleteFileW(marker.c_str());
			return closed ? "default" : "default (not closed cleanly)";
		}
		return "left alone: SQLite answered " + now;
	}
}

#else

namespace client_db
{
	std::string Apply(const std::wstring&, const std::wstring&, bool) { return "unsupported"; }
	std::string Mode(const std::wstring&) { return "unsupported"; }
}

#endif
