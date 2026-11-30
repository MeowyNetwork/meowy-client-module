#pragma once

// client_db: the client's SQLite database (garrysmod\cl.db) in WAL mode
// (opt-in: meowy_fast_client_db, off by default).
//
// Why: every time a model is loaded, the game writes a row about it to its
// own `modelinfo` table in cl.db, one transaction each. In SQLite's default
// "delete" journal mode each transaction creates a journal file, writes it,
// locks the database and deletes the journal again. In WAL mode a transaction
// is one append to cl.db-wal. Measured (one PC, 300 of the game's own models
// loaded at once, the files already in Windows' cache): 1,038 and 1,307 ms in
// the default mode, 624 and 632 ms in WAL; 18 models in one frame: 297 ms and
// 262 ms.
//
// How: SQLite keeps the WAL mode in the database file itself, so once set,
// the game opens cl.db that way from then on. The game's own SQLite can't be
// asked from the menu (the menu's database is a different one, and its SQLite
// has no ATTACH), so the pack carries SQLite itself (CMakeLists.txt, pinned by
// hash) and does it at the main menu, where at a fresh start nothing has
// cl.db open: first a check that nothing has the file open at all (opened with
// no sharing, closed again), then SQLite opens it (never creates it), checks it
// (PRAGMA quick_check), and sets the journal mode with PRAGMA journal_mode;
// going back, SQLite first writes in whatever cl.db-wal still holds (the game
// never closes cl.db, so a WAL is always left after a game). Then it's closed.
// After a game the game keeps cl.db open, and it is done at the next start. A
// marker file records that the pack switched it, and only then is it switched
// back; any other mode is left alone.

#include <string>

namespace client_db
{
	enum class Action
	{
		None,
		ToWal,       // PRAGMA journal_mode = WAL, then write the marker
		ToDelete,    // PRAGMA journal_mode = DELETE, then remove the marker
	};

	// What to do, given the switch, the mode the database reports (as SQLite
	// prints it, any case) and whether the pack's marker is there.
	Action Decide(bool want, const std::string& mode, bool marker);

	// The saved menu setting `name` in menu_settings.txt's text: true only for
	// a line "name=<a non-zero number>".
	bool SettingOn(const std::string& settingsText, const char* name);

	// Brings `db` to the switch's state (see above). The outcome, for the
	// status line: "wal", "default", "in use" (tried again next start), "not
	// found", or why it was left alone.
	std::string Apply(const std::wstring& db, const std::wstring& marker, bool want);
	// The mode `db` is in, read through SQLite without changing anything
	// ("wal", "delete", ...), or why it couldn't be read.
	std::string Mode(const std::wstring& db);
}
