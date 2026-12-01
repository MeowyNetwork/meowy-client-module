#pragma once
// Files a server lists but never delivers (meowy_skip_missing_downloads, on by default).
//
// A server's download list names loose files (resource.AddFile) for players to
// fetch from its FastDL host. When the host doesn't have some of them (a stale
// list), the game asks for each one on every join, a .bz2 and then the plain
// file, both fail, nothing is saved, and the next join asks again: on one
// public server, 152 such files cost 15 s of every join, forever.
//
// The game only asks for a listed file that isn't on disk; it checks that
// through filesystem_stdio's GetFileAttributesEx, which the pack's file hooks
// see (file_probes.h). So, per server:
//   * Every join that gets through its downloads ("Loading the map..."), each
//     file the loading screen said "is downloading" is looked for afterwards in
//     garrysmod\download: not there means one more miss for that file.
//   * From kMissesToSkip misses in a row, the next joins answer the game's
//     check for exactly that file as "there", only while the join is at its
//     downloads (until "Loading the map..."): the game doesn't ask the host for
//     it. In game nothing changes: the file is missing as it always was.
//   * After kSkipsBeforeRetry such joins a file is asked for once more, so a
//     server that fixes its host gets its files to the player again.
// The record is kept per server address in the pack's folder
// (fastdl_misses\<address>.txt). Nothing is written to the game's folders.

#include <map>
#include <set>
#include <string>
#include <vector>

namespace fastdl_misses
{
	constexpr int kMissesToSkip = 2;
	constexpr int kSkipsBeforeRetry = 10;
	constexpr size_t kMaxEntries = 20000;

	struct Entry
	{
		int misses = 0;   // joins in a row the file was asked for and never arrived
		int skips = 0;    // joins since then that answered for it
	};
	using Record = std::map<std::string, Entry>;   // relative path, lowercase, '/' separators

	namespace detail
	{
		// "12/768 - materials/x.vmt.bz2 is downloading" (or with "(1.6 KB)" after
		// the count) -> "materials/x.vmt": lowercase, '/' separators, without
		// ".bz2". "" for any other status.
		std::string DownloadingPath(const std::string& status);
		// The record file: "misses skips path" per line.
		Record Parse(const std::string& text);
		std::string Format(const Record& r);
		// The paths to answer for at the next join.
		std::vector<std::string> ToSkip(const Record& r);
		// After a join that got through its downloads: `tried` the files the game
		// asked for, `skipped` the ones answered for; present(path) whether a file
		// is on disk now.
		void Update(Record& r, const std::set<std::string>& tried, const std::set<std::string>& skipped,
			bool (*present)(const std::string& path, void* ctx), void* ctx);
	}

	// Once, at load: the pack's folder, and the engine's "Connecting to" line
	// starts a join (connect_watch::SetOnConnect).
	void Init(const std::wstring& dataDir);
	// Menu: the setting.
	void SetEnabled(bool on);
	// A join starts (the game is loading): read the server's record and arm the
	// answers. `address`: the server's ("1.2.3.4:27015"); "" for none.
	void JoinBegin(const std::wstring& dataDir, const std::string& address);
	// Every loading status of the join, with the server's address as known by
	// then (the record is read at the first status that has one).
	void Status(const std::string& status, const std::string& address);
	// The join stopped loading (in game, or not): the answers off, and the
	// record updated if the downloads got done. `gameDir`: ...\garrysmod.
	void JoinEnd(const std::wstring& gameDir);
	// For meowy_skip_missing_downloads_status.
	std::string Describe();
}
