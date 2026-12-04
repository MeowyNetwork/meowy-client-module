// gmcl_meowy: optional client module for Meowy Network.
//
// Lua API (global table `meowy`, created by require("meowy")):
//   meowy.VERSION                     "1.3.0"
//   meowy.DiscordStart(clientId)      connect to the local Discord app (1.7.2+:
//                                     not while the player has Discord status
//                                     off in Meowy settings; it's remembered)
//   meowy.DiscordSetActivity(tbl)     set Rich Presence (fields below)
//   meowy.DiscordClear()              remove it
//   meowy.DiscordState()              "unsupported" | "stopped" | "connecting" | "ready"
//   meowy.DiscordLastError()          Discord's last error reply (raw JSON), or nil
//   meowy.CrashReports(since, max)    the game's crash reports written after
//                                     `since` (unix time): { { time, lua, fault }, ... },
//                                     newest first; `lua` is only the report's
//                                     Lua stack trace section (max 4 KB); `fault`
//                                     is "module.dll+0xOFFSET (0xCODE)" from the
//                                     dump beside it, or "" (1.2+); the same as
//                                     fault_module / fault_offset / fault_code
//   meowy.Hardware()                  { cpu, threads, ram_mb, gpu, vram_mb, os } (1.2+)
//   meowy.SkipMaterialReload()        true | false, reason (1.3+): stop
//                                     GMod reloading every material at the end of
//                                     client Lua start-up; call from client autorun
//   meowy.RestoreMaterialReload()     undo it
//   meowy.MaterialReloadState()       "patched" | "not patched" | "unsupported"
//   meowy.ServerAllowed()             true | false, reason (1.2.1+)
//   meowy.LoadingDone()               the player has spawned and the game runs
//                                     smoothly: fade out our loading screen (1.4+)
//   meowy.Notify(kind)                true | false, reason (1.5+): a Windows
//                                     notification while the game isn't in front.
//                                     `kind` is one of notify.cpp's fixed list; the
//                                     text shown is the pack's own for that kind
//                                     (anything else passed is ignored). Reasons:
//                                     "only works on Meowy Network servers",
//                                     "unknown kind", "disabled", "focused",
//                                     "rate limited". See notify.h, notify_toast.h
//   meowy.SetNotifyEnabled(bool)      true | false, reason: the player's switch for
//                                     all of them (on unless turned off; kept in
//                                     %LOCALAPPDATA%\MeowyClientPack\notify.txt)
//   meowy.NotifyEnabled()             true | false, or nil, reason
//   meowy.NotifyCatalogue(body, sig)  true, version | false, reason (1.6+): our
//                                     signed list of kinds and their words, so
//                                     kinds added after this release still toast.
//                                     Taken only if the signature is ours (key
//                                     compiled in), it parses, and it isn't older
//                                     than the one already taken; kept in
//                                     %LOCALAPPDATA%\MeowyClientPack and checked
//                                     again when read back. Reasons: "only works
//                                     on Meowy Network servers", "bad signature",
//                                     "bad catalogue: ...", "older catalogue".
//                                     See notify_catalogue.h
//   meowy.TimelineEvent(kind)         true | false, reason: a marker on Steam's
//                                     game-recording timeline ("Arrested"), whether
//                                     or not the game is in front. `kind` is one of
//                                     timeline.cpp's fixed list; title, description
//                                     and icon are the pack's. Reasons: "only works
//                                     on Meowy Network servers", "unknown kind",
//                                     "timeline unavailable", "rate limited". See
//                                     timeline.h, timeline_steam.h
//   meowy.ExpectRestart(seconds)      true, seconds | false, reason (1.6+): the
//                                     server restarts within `seconds` (clamped
//                                     to 30..600); if the connection ends before
//                                     then, players who opted in to staying
//                                     connected are rejoined once it's back.
//                                     See resilience.h
//   meowy.MulticoreManaged()          true | false, reason (1.8.0+): the pack
//                                     turned multicore rendering on this start
//                                     and still has it on (Meowy settings'
//                                     Multicore rendering on, its crash guard
//                                     allowing it, mat_queue_mode not the
//                                     player's own 0 or 1): leave
//                                     gmod_mcore_test to the pack. See multicore.h
//
// Since 1.2.1 everything except VERSION, DiscordState, DiscordClear,
// RestoreMaterialReload and MaterialReloadState only
// works while the game is connected to a Meowy Network server, checked against
// the engine's own connection (server_gate.h). Anywhere else the calls return
// false (CrashReports: an empty table; Hardware: nil) and a reason.
//
// DiscordSetActivity fields, all optional:
//   details, state       strings, shown on two lines
//   start                unix time; Discord shows "elapsed"
//   large_image, large_text
//   party_size, party_max
//   buttons              up to 2 { label = "...", url = "https://..." } (https only)
//
// The module only talks to Discord's local IPC pipe (and, for TimelineEvent,
// to Steam through the steam_api the game already loaded), reads the game's own
// crashes/ folder and asks Windows for the CPU/GPU/RAM description. It makes
// no network connections. It writes only in %LOCALAPPDATA%\MeowyClientPack
// (not garrysmod/data, which servers' Lua can read): the start-up stub's
// boot.lock, the loading screen's join_times.txt, last_join.txt and
// css_scale.txt (loading_screen.h), notify.txt and notify_icon.png (the
// notifications' switch and the toast's logo), resilience.txt and on_server.txt
// (connection resilience, resilience.h), and WebView2's profile. The one change it can make to
// the game is SkipMaterialReload, in memory only, and only when Lua asks.

#include "GarrysMod/Lua/Interface.h"
#include "crash_reports.h"
#include "discord_ipc.h"
#include "engine_patches.h"
#include "lua_find.h"
#include "lua_lookup.h"
#include "font_loads.h"
#include "fs_cache.h"
#include "file_probes.h"
#include "lua_profile.h"
#include "shader_count.h"
#include "workshop_fast.h"
#include "client_db.h"
#include "dxvk.h"
#include "dxvk_boot.h"
#include "file_util.h"
#include "hardware.h"
#include "hitch_sampler.h"
#include "connect_watch.h"
#include "loading_screen.h"
#include "server_gate.h"
#include "data_sandbox.h"
#include "server_grants.h"
#include "server_rep.h"
#include "net_http.h"
#include "steam_ticket.h"
#include "launcher_pipe.h"
#include "notify.h"
#include "notify_catalogue.h"
#include "notify_toast.h"
#include "timeline.h"
#include "timeline_steam.h"
#include "prewarm.h"
#include "pak_cache.h"
#include "policy.h"
#include "version.h"
#include "brand.h"
#include "updater.h"
#include "mouse_confine.h"
#include "config_backup.h"
#include "console_capture.h"
#include "server_query.h"
#include "server_index.h"
#include "steam_health.h"
#include "party_steam.h"
#include "steam_ugc.h"
#include "storage.h"
#include "gma_check.h"
#include "fastdl_misses.h"
#include "content_advert.h"
#include "resilience.h"
#include "doctor.h"
#include "audio_watch.h"
#include "startup_hook.h"
#include "pack_versions.h"
#include "apps_entry.h"
#include "multicore.h"
#include "resource.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <mutex>
#include <string>
#include <algorithm>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>   // CommandLineToArgvW (meowy.LaunchOptions)
#endif

using namespace GarrysMod::Lua;

namespace
{
	const char* const VERSION = MEOWY_VERSION;   // version.h, also the DLL's version resource

	// Discord's own limits; anything longer makes it reject the whole activity.
	constexpr size_t MAX_TEXT = 128;
	constexpr size_t MAX_LABEL = 32;
	constexpr size_t MAX_URL = 512;

	// Cuts at a UTF-8 character boundary.
	std::string Truncate(const char* s, size_t len, size_t max)
	{
		if (len <= max)
			return std::string(s, len);
		size_t cut = max;
		while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
			--cut;
		return std::string(s, cut);
	}

	void AppendJsonString(std::string& out, const std::string& s)
	{
		out += '"';
		for (unsigned char c : s)
		{
			switch (c)
			{
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:
				if (c < 0x20)
				{
					char buf[8];
					snprintf(buf, sizeof(buf), "\\u%04x", c);
					out += buf;
				}
				else
				{
					out += static_cast<char>(c);
				}
			}
		}
		out += '"';
	}

	// Reads t[key] (t at stack index 1) as a string, if it is one.
	bool FieldString(ILuaBase* L, int tableIdx, const char* key, size_t max, std::string& out)
	{
		L->GetField(tableIdx, key);
		bool ok = L->IsType(-1, Type::String);
		if (ok)
		{
			unsigned int len = 0;
			const char* s = L->GetString(-1, &len);
			out = Truncate(s, len, max);
		}
		L->Pop();
		return ok && !out.empty();
	}

	bool FieldNumber(ILuaBase* L, int tableIdx, const char* key, double& out)
	{
		L->GetField(tableIdx, key);
		bool ok = L->IsType(-1, Type::Number);
		if (ok)
			out = L->GetNumber(-1);
		L->Pop();
		return ok;
	}

	// https only: a button on someone's Discord profile shouldn't lead anywhere in the clear.
	bool IsHttpUrl(const std::string& url)
	{
		return url.rfind("https://", 0) == 0;
	}

	// textOnly: the two lines, the start time and the party size, nothing else
	// (no images, buttons or links): what a server other than ours may set.
	std::string BuildActivity(ILuaBase* L, bool textOnly = false)
	{
		std::string json = "{";
		bool first = true;
		auto comma = [&] { if (!first) json += ','; first = false; };

		std::string s;
		// Discord needs at least 2 characters in these.
		if (FieldString(L, 1, "details", MAX_TEXT, s) && s.size() >= 2)
		{
			comma(); json += "\"details\":"; AppendJsonString(json, s);
		}
		if (FieldString(L, 1, "state", MAX_TEXT, s) && s.size() >= 2)
		{
			comma(); json += "\"state\":"; AppendJsonString(json, s);
		}

		double start = 0;
		if (FieldNumber(L, 1, "start", start) && start > 0)
		{
			comma(); json += "\"timestamps\":{\"start\":" + std::to_string(static_cast<long long>(start)) + "}";
		}

		std::string image, imageText;
		bool hasImage = FieldString(L, 1, "large_image", MAX_URL, image);
		bool hasImageText = FieldString(L, 1, "large_text", MAX_TEXT, imageText) && imageText.size() >= 2;
		if (!textOnly && (hasImage || hasImageText))
		{
			comma(); json += "\"assets\":{";
			if (hasImage) { json += "\"large_image\":"; AppendJsonString(json, image); }
			if (hasImageText) { if (hasImage) json += ','; json += "\"large_text\":"; AppendJsonString(json, imageText); }
			json += '}';
		}

		double size = 0, max = 0;
		if (FieldNumber(L, 1, "party_size", size) && FieldNumber(L, 1, "party_max", max) && size >= 1 && max >= size)
		{
			comma();
			json += "\"party\":{\"id\":\"meowy\",\"size\":[" + std::to_string(static_cast<long long>(size)) + "," +
				std::to_string(static_cast<long long>(max)) + "]}";
		}

		L->GetField(1, "buttons");
		if (!textOnly && L->IsType(-1, Type::Table))
		{
			std::string buttons;
			int count = 0;
			for (int i = 1; i <= 2; ++i)
			{
				L->PushNumber(i);
				L->GetTable(-2);
				if (L->IsType(-1, Type::Table))
				{
					std::string label, url;
					int btn = L->Top();
					if (FieldString(L, btn, "label", MAX_LABEL, label) && FieldString(L, btn, "url", MAX_URL, url) && IsHttpUrl(url))
					{
						if (count++ > 0) buttons += ',';
						buttons += "{\"label\":";
						AppendJsonString(buttons, label);
						buttons += ",\"url\":";
						AppendJsonString(buttons, url);
						buttons += '}';
					}
				}
				L->Pop();
			}
			if (count > 0)
			{
				comma(); json += "\"buttons\":[" + buttons + "]";
			}
		}
		L->Pop();

		json += '}';
		return json;
	}

	bool IsSnowflake(const char* s)
	{
		size_t n = 0;
		for (; s[n]; ++n)
			if (s[n] < '0' || s[n] > '9')
				return false;
		return n >= 15 && n <= 25;
	}

	// Pushes `false, reason` and returns true when this game isn't connected to one
	// of our servers. Every call that reads the player's data or acts for them
	// goes through this; see server_gate.h for why it can't be done in Lua.
	bool Refuse(ILuaBase* LUA, int& results)
	{
		server_gate::Result r = server_gate::Check();
		if (r == server_gate::Result::Allowed)
			return false;
		LUA->PushBool(false);
		LUA->PushString(server_gate::Describe(r));
		results = 2;
		return true;
	}

	// meowy.ServerAllowed() -> true | false, reason
	int ServerAllowed(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		int results = 0;
		if (Refuse(LUA, results))
			return results;
		LUA->PushBool(true);
		return 1;
	}

	// meowy.MulticoreManaged() -> true | false (false, reason off our servers):
	// the menu realm turned multicore rendering on this start and still has it
	// on (multicore.h), so Meowy Network's FPS Booster leaves it to the pack.
	int MulticoreManaged(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		int results = 0;
		if (Refuse(LUA, results))
			return results;
		LUA->PushBool(multicore::Managed());
		return 1;
	}

	// What the server this game is on may do with `cap` (defined with the grants,
	// below): 2 ours, 1 another public server the player granted it, 0 another
	// public server without the grant, -1 neither. `address`: the engine's.
	int GrantState(server_grants::Cap cap, std::string* address);

	// A server other than ours set the Discord status this session (its own
	// application, by the player's grant): the menu's own status for other
	// servers (DiscordAnywhere) stands back. Cleared when the client state closes.
	std::atomic<bool> g_discordByServer{ false };

	// Pushes `false, reason` and returns true unless this is our server or one
	// the player granted "discord" (`other`).
	bool DiscordRefuse(ILuaBase* LUA, int& results, bool& other)
	{
		const int g = GrantState(server_grants::Cap::Discord, nullptr);
		other = g == 1;
		if (g >= 1)
			return false;
		LUA->PushBool(false);
		LUA->PushString(g == 0 ? "the player hasn't allowed this server" : server_gate::Describe(server_gate::Check()));
		results = 2;
		return true;
	}

	int DiscordStart(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		int results = 0;
		bool other = false;
		if (DiscordRefuse(LUA, results, other))
			return results;
		const char* id = LUA->CheckString(1);
		if (!IsSnowflake(id))
			LUA->ArgError(1, "not a Discord application id");
		if (other)
			g_discordByServer = true;
		discord::Start(id);
		return 0;
	}

	int DiscordSetActivity(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		int results = 0;
		bool other = false;
		if (DiscordRefuse(LUA, results, other))
			return results;
		LUA->CheckType(1, Type::Table);
		discord::SetActivity(BuildActivity(LUA, other));
		return 0;
	}

	int DiscordClear(lua_State*)
	{
		discord::SetActivity("null");
		return 0;
	}

	int DiscordState(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->PushString(discord::State());
		return 1;
	}

	// Menu only: meowy.DiscordAllow(on), the player's Discord status switch
	// (meowy_discord in Meowy settings, read the menu's way). Off: what Discord
	// shows is cleared at once, and nothing a server asks for reaches Discord.
	// The client realm has no such function: a server can't turn it back on.
	int DiscordAllow(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		discord::SetAllowed(LUA->GetBool(1));
		return 0;
	}

	// Menu only: meowy.DiscordAnywhere(tbl | nil), the pack's own status on
	// servers other than Meowy Network (opt-in: meowy_discord_anywhere, home.lua).
	// A table (DiscordSetActivity's fields) shows it through a neutral Discord
	// application, so the status never says "Meowy Network" on someone else's
	// server; nil clears it and disconnects from Discord. The player's Discord switch (DiscordAllow) still
	// rules: off, nothing reaches Discord. The client realm has no such
	// function, so no server can set a status this way.
	constexpr const char* kDiscordAnywhereApp = "1576404347179503686";
	int DiscordAnywhere(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (LUA->IsType(1, Type::Table))
		{
			discord::Start(kDiscordAnywhereApp);
			discord::SetActivity(BuildActivity(LUA));
		}
		else
		{
			// Cleared and disconnected: no server's client realm is there to
			// stop the worker on these servers (ClientClose does it on ours),
			// and the next status, here or Meowy Network's own, starts it again.
			discord::Shutdown();
		}
		return 0;
	}

	// Menu only: meowy.DiscordByServer() -> bool: a server the player granted
	// "discord" is showing its own status, so the menu leaves Discord alone.
	int DiscordByServer(lua_State* L)
	{
		L->luabase->PushBool(g_discordByServer.load());
		return 1;
	}

	// Menu only: meowy.DiscordStatus() -> state ("unsupported" | "stopped" |
	// "connecting" | "ready"), Discord's last error reply (raw JSON) or nil.
	// For meowy_discord_status.
	int DiscordStatus(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->PushString(discord::State());
		const std::string err = discord::LastError();
		if (err.empty())
			LUA->PushNil();
		else
			LUA->PushString(err.c_str(), static_cast<unsigned int>(err.size()));
		return 2;
	}

	int DiscordLastError(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		int results = 0;
		bool other = false;
		if (DiscordRefuse(LUA, results, other))
			return results;
		std::string err = discord::LastError();
		if (err.empty())
			LUA->PushNil();
		else
			LUA->PushString(err.c_str(), static_cast<unsigned int>(err.size()));
		return 1;
	}

#ifdef _WIN32
	std::wstring DataDir();
#endif

	// Only crashes on Meowy Network (resilience::OurCrashes): a report from a
	// crash on another server names that server's Lua files, and a report
	// can't say where the game was, so one the pack didn't note as ours is
	// never sent. The folder is listed first and filtered to ours by name,
	// newest first, and only then are reports read, one at a time, until
	// `want` have a Lua trace: this runs on the main thread, often during a
	// join, and a long-time player's crashes folder holds hundreds of reports
	// and dumps. (Filtering after reading also let 20 newer reports from other
	// servers hide every one of ours.)
	int CrashReports(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		server_gate::Result gate = server_gate::Check();
		if (gate != server_gate::Result::Allowed)
		{
			LUA->CreateTable();
			LUA->PushString(server_gate::Describe(gate));
			return 2;
		}
		long long since = static_cast<long long>(LUA->CheckNumber(1));
		double max = LUA->IsType(2, Type::Number) ? LUA->GetNumber(2) : 5;
		const size_t want = max < 1 ? 1 : max > 20 ? 20 : static_cast<size_t>(max);
		std::vector<crashes::Report> reports;
#ifdef _WIN32
		{
			const std::wstring root = crashes::Root();
			std::vector<crashes::Candidate> listed = crashes::Candidates(root, since);
			std::vector<std::string> names;
			names.reserve(listed.size());
			for (const crashes::Candidate& c : listed)
				names.push_back(c.name);
			const std::vector<std::string> ours = resilience::OurCrashes(DataDir(), names);
			listed.erase(std::remove_if(listed.begin(), listed.end(), [&ours](const crashes::Candidate& c) {
				return std::find(ours.begin(), ours.end(), c.name) == ours.end();
			}), listed.end());
			std::stable_sort(listed.begin(), listed.end(), [](const crashes::Candidate& a, const crashes::Candidate& b) {
				return a.time > b.time;
			});
			for (const crashes::Candidate& c : listed)
			{
				if (reports.size() >= want)
					break;
				crashes::Report r;
				if (crashes::Read(root, c, r))
					reports.push_back(std::move(r));
			}
		}
#endif

		LUA->CreateTable();
		int i = 0;
		for (const crashes::Report& r : reports)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushNumber(static_cast<double>(r.time));
			LUA->SetField(-2, "time");
			LUA->PushString(r.luaTrace.c_str(), static_cast<unsigned int>(r.luaTrace.size()));
			LUA->SetField(-2, "lua");
			LUA->PushString(r.fault.c_str(), static_cast<unsigned int>(r.fault.size()));
			LUA->SetField(-2, "fault");
			LUA->PushString(r.faultModule.c_str(), static_cast<unsigned int>(r.faultModule.size()));
			LUA->SetField(-2, "fault_module");
			LUA->PushNumber(static_cast<double>(r.faultOffset));
			LUA->SetField(-2, "fault_offset");
			LUA->PushNumber(static_cast<double>(r.faultCode));
			LUA->SetField(-2, "fault_code");
			LUA->SetTable(-3);
		}
		return 1;
	}

	// Menu only: meowy.LastCrash(maxAgeSeconds) -> { time, lua, fault_module,
	// fault_offset, fault_code, bits } | nil: the newest crash report Garry's
	// Mod wrote in that time, on any server or none, for the crash explainer
	// (crash.lua). It stays on this PC: shown to the player, never sent. The
	// Lua section has had its paths masked, and only the module's file name is
	// read from the dump.
	int LastCrash(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
#ifdef _WIN32
		const double age = LUA->IsType(1, Type::Number) ? LUA->GetNumber(1) : 7 * 86400.0;
		const long long since = static_cast<long long>(std::time(nullptr)) - static_cast<long long>(age < 60 ? 60 : age);
		const std::wstring root = crashes::Root();
		std::vector<crashes::Candidate> listed = crashes::Candidates(root, since);
		std::stable_sort(listed.begin(), listed.end(), [](const crashes::Candidate& a, const crashes::Candidate& b) {
			return a.time > b.time;
		});
		for (const crashes::Candidate& c : listed)
		{
			crashes::Report r;
			if (!crashes::Read(root, c, r))
				continue;
			LUA->CreateTable();
			LUA->PushNumber(static_cast<double>(r.time));
			LUA->SetField(-2, "time");
			LUA->PushString(r.luaTrace.c_str(), static_cast<unsigned int>(r.luaTrace.size()));
			LUA->SetField(-2, "lua");
			LUA->PushString(r.faultModule.c_str(), static_cast<unsigned int>(r.faultModule.size()));
			LUA->SetField(-2, "fault_module");
			LUA->PushNumber(static_cast<double>(r.faultOffset));
			LUA->SetField(-2, "fault_offset");
			LUA->PushNumber(static_cast<double>(r.faultCode));
			LUA->SetField(-2, "fault_code");
			LUA->PushNumber(r.bits);
			LUA->SetField(-2, "bits");
			return 1;
		}
#endif
		LUA->PushNil();
		return 1;
	}

	// Menu only: meowy.LaunchOptions() -> { "-dxlevel", "-windowed", ... }: the
	// names of the game's "-" launch options, lower case, without their values,
	// for the PC doctor (some undo the player's settings at every start).
	int LaunchOptions(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->CreateTable();
#ifdef _WIN32
		int argc = 0;
		LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
		double n = 0;
		for (int i = 1; argv && i < argc && n < 64; ++i)
		{
			const std::wstring a = argv[i];
			if (a.size() < 2 || a.size() > 40 || a[0] != L'-' || !((a[1] >= L'a' && a[1] <= L'z') || (a[1] >= L'A' && a[1] <= L'Z')))
				continue;
			std::string name;
			for (wchar_t c : a)
			{
				if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'_'))
				{
					name.clear();
					break;
				}
				name += static_cast<char>(c >= L'A' && c <= L'Z' ? c + 32 : c);
			}
			if (name.empty())
				continue;
			LUA->PushNumber(++n);
			LUA->PushString(name.c_str());
			LUA->SetTable(-3);
		}
		if (argv)
			LocalFree(argv);
#endif
		return 1;
	}

	// meowy.SkipMaterialReload() -> true | false, reason
	int SkipMaterialReload(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		int results = 0;
		if (Refuse(LUA, results))
			return results;
		std::string why;
		bool ok = engine_patches::SkipMaterialReload(why);
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.c_str());
		return 2;
	}

	int RestoreMaterialReload(lua_State* L)
	{
		L->luabase->PushBool(engine_patches::RestoreMaterialReload());
		return 1;
	}

	// meowy.SkipMaterialReloadAnyServer() -> true | false, reason. Menu realm
	// only: the player's own opt-in (meowy_skipmatreload_anyserver) for joins to
	// any server, applied while a join loads and put back once it's in game.
	int SkipMaterialReloadAnyServer(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::string why;
		const bool ok = engine_patches::SkipMaterialReload(why);
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.c_str());
		return 2;
	}

	int MaterialReloadState(lua_State* L)
	{
		L->luabase->PushString(engine_patches::MaterialReloadState());
		return 1;
	}

	// meowy.FastLuaLookup(on) -> true | false, reason. Menu realm only: the
	// patch must outlive any one server, and this DLL is pinned there.
	int FastLuaLookup(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (!LUA->GetBool(1))
		{
			lua_lookup::Uninstall();
			LUA->PushBool(true);
			return 1;
		}
		std::string why;
		const bool ok = lua_lookup::Install(why);
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.c_str());
		return 2;
	}

	int FastLuaLookupState(lua_State* L)
	{
		L->luabase->PushString(lua_lookup::Describe().c_str());
		return 1;
	}

	int FastLuaLookupNewJoin(lua_State*)
	{
		lua_lookup::NewJoin();
		lua_find::NewJoin();
		return 0;
	}

	// meowy.FastLuaFind(on) -> true | false, reason (lua_find.h). Menu realm
	// only, like FastLuaLookup.
	int FastLuaFind(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (!LUA->GetBool(1))
		{
			lua_find::Uninstall();
			LUA->PushBool(true);
			return 1;
		}
		std::string why;
		const bool ok = lua_find::Install(why);
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.c_str());
		return 2;
	}

	int FastLuaFindState(lua_State* L)
	{
		L->luabase->PushString(lua_find::Describe().c_str());
		return 1;
	}

	// meowy.FastFonts(on) -> true | false, reason (font_loads.h). Menu realm
	// only, like FastLuaLookup.
	int FastFonts(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (!LUA->GetBool(1))
		{
			font_loads::Uninstall();
			LUA->PushBool(true);
			return 1;
		}
		std::string why;
		const bool ok = font_loads::Install(why);
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.c_str());
		return 2;
	}

	// meowy.MouseConfine(on): hold the mouse inside the game window while aiming (mouse_confine.h).
	int MouseConfine(lua_State* L)
	{
		mouse_confine::Set(L->luabase->GetBool(1));
		return 0;
	}

	int MouseConfineState(lua_State* L)
	{
		L->luabase->PushString(mouse_confine::Describe().c_str());
		return 1;
	}

	int FastFontsState(lua_State* L)
	{
		L->luabase->PushString(font_loads::Describe().c_str());
		return 1;
	}

	// meowy.FastFileChecks(on) -> true | false, reason (fs_cache.h). Menu realm only.
	int FastFileChecks(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (!LUA->GetBool(1))
		{
			fs_cache::Uninstall();
			LUA->PushBool(true);
			return 1;
		}
		std::string why;
		const bool ok = fs_cache::Install(why);
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.c_str());
		return 2;
	}

	// Menu only (file_probes.h). meowy.FileProbes(on) -> true | false, reason:
	// the four import-table hooks in or out. meowy.FileProbesAnswer(on): whether
	// misses are answered from the folder listings. meowy.FileProbesWatch(on) and
	// meowy.FileProbesCount() -> calls, missed, answered, ms: this thread's, for
	// the frame recorder. meowy.FileProbesState() -> a line for the status command.
	int FileProbes(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::string why;
		const bool on = LUA->IsType(1, Type::Bool) && LUA->GetBool(1);
		const bool ok = on ? file_probes::Install(why) : file_probes::Uninstall();
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.empty() ? "couldn't be taken out again" : why.c_str());
		return 2;
	}

	int FileProbesAnswer(lua_State* L)
	{
		const bool on = L->luabase->IsType(1, Type::Bool) && L->luabase->GetBool(1);
		file_probes::SetAnswering(on);
		// The open hook one level up answers too, so a missing file costs one lookup, not two tries.
		fs_cache::SetPlayAnswers(on);
		return 0;
	}

	// meowy.ReadAhead(on) -> true when it's now as asked (file_probes.h, read-ahead).
	int ReadAhead(lua_State* L)
	{
		L->luabase->PushBool(file_probes::SetReadAhead(L->luabase->IsType(1, Type::Bool) && L->luabase->GetBool(1)));
		return 1;
	}

	// meowy.JoinLuaTune(bits): lua_profile.h's join tuning experiment.
	int JoinLuaTune(lua_State* L)
	{
		lua_profile::SetTune(L->luabase->IsType(1, Type::Number) ? static_cast<int>(L->luabase->GetNumber(1)) : 0);
		return 0;
	}

	int FileProbesWatch(lua_State* L)
	{
		file_probes::Watch(L->luabase->IsType(1, Type::Bool) && L->luabase->GetBool(1));
		return 0;
	}

	int FileProbesCount(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const file_probes::Totals t = file_probes::Read();
		LUA->PushNumber(static_cast<double>(t.calls));
		LUA->PushNumber(static_cast<double>(t.missed));
		LUA->PushNumber(static_cast<double>(t.answered));
		LUA->PushNumber(t.ms);
		// ... and the reads: { reads, bytes, readMs, seeks, seekMs, sizeAsks, sizeAskMs }.
		LUA->CreateTable();
		LUA->PushNumber(static_cast<double>(t.reads));
		LUA->SetField(-2, "reads");
		LUA->PushNumber(static_cast<double>(t.readBytes));
		LUA->SetField(-2, "bytes");
		LUA->PushNumber(t.readMs);
		LUA->SetField(-2, "readMs");
		LUA->PushNumber(static_cast<double>(t.seeks));
		LUA->SetField(-2, "seeks");
		LUA->PushNumber(t.seekMs);
		LUA->SetField(-2, "seekMs");
		LUA->PushNumber(static_cast<double>(t.sizeAsks));
		LUA->SetField(-2, "sizeAsks");
		LUA->PushNumber(t.sizeAskMs);
		LUA->SetField(-2, "sizeAskMs");
		LUA->PushNumber(static_cast<double>(file_probes::AllCalls()));
		LUA->SetField(-2, "allCalls");
		LUA->PushNumber(static_cast<double>(fs_cache::WatchAnswered()));
		LUA->SetField(-2, "openAnswered");
		{
			const shader_count::Totals shaders = shader_count::Read();
			LUA->PushNumber(static_cast<double>(shaders.made));
			LUA->SetField(-2, "shadersMade");
			LUA->PushNumber(static_cast<double>(shaders.distinct));
			LUA->SetField(-2, "shadersNew");
			LUA->PushNumber(static_cast<double>(shaders.drawn));
			LUA->SetField(-2, "shadersDrawn");
			LUA->PushNumber(static_cast<double>(shaders.drawnWarmed));
			LUA->SetField(-2, "shadersWarmed");
		}
		return 5;
	}

	// meowy.FileProbesRecent() -> { { how, path }, ... }: this thread's most recent checks.
	int FileProbesRecent(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		static file_probes::Recent recent[96];
		const size_t n = file_probes::ReadRecent(recent, 96);
		LUA->CreateTable();
		for (size_t i = 0; i < n; ++i)
		{
			LUA->PushNumber(static_cast<double>(i + 1));
			LUA->CreateTable();
			const char how[2] = { recent[i].how, 0 };
			LUA->PushString(how);
			LUA->SetField(-2, "how");
			LUA->PushString(recent[i].path);
			LUA->SetField(-2, "path");
			LUA->SetTable(-3);
		}
		return 1;
	}

	// Menu only (shader_count.h). meowy.ShaderCount(on) -> true | false, reason: the two
	// hooks on the game's Direct3D device in or out. meowy.ShaderCountState() -> text.
	int ShaderCount(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const bool on = LUA->IsType(1, Type::Bool) && LUA->GetBool(1);
		std::string why;
		const bool ok = on ? shader_count::Install(why) : shader_count::Uninstall();
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.empty() ? "couldn't be taken out (something else changed the device since)" : why.c_str());
		return 2;
	}

	// meowy.VbRecycle(on) -> true when it's now as asked (shader_count.h, recycling).
	// meowy.VbRecycleState() -> text.
	int VbRecycle(lua_State* L)
	{
		L->luabase->PushBool(shader_count::Recycle(L->luabase->IsType(1, Type::Bool) && L->luabase->GetBool(1)));
		return 1;
	}

	int VbRecycleState(lua_State* L)
	{
		L->luabase->PushString(shader_count::DescribeRecycle().c_str());
		return 1;
	}

	// meowy.FastWorkshop(on) -> true | false, why (workshop_fast.h).
	// meowy.FastWorkshopState() -> text.
	int FastWorkshop(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const bool on = LUA->IsType(1, Type::Bool) && LUA->GetBool(1);
		std::string why;
		const bool ok = !on || workshop_fast::Install(why);
		workshop_fast::SetOn(on && ok);
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.c_str());
		return 2;
	}

	int FastWorkshopState(lua_State* L)
	{
		L->luabase->PushString(workshop_fast::Describe().c_str());
		return 1;
	}

	int FastWorkshopLog(lua_State* L)
	{
		L->luabase->PushString(workshop_fast::Log().c_str());
		return 1;
	}

	int ShaderCountState(lua_State* L)
	{
		const std::string text = shader_count::Describe();
		L->luabase->PushString(text.c_str());
		return 1;
	}

	// Menu only (shader_count.h, "Warming"). meowy.ShaderWarm(on) -> true |
	// false, reason; meowy.ShaderWarmAllowed(on): may it draw now (not in a
	// server); meowy.ShaderWarmSave() -> true | false, reason.
	int ShaderWarm(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const bool on = LUA->IsType(1, Type::Bool) && LUA->GetBool(1);
		std::string why;
		const bool ok = shader_count::Warm(on, DataDir() + L"\\shader_warm.bin", why);
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.c_str());
		return 2;
	}

	int ShaderWarmAllowed(lua_State* L)
	{
		shader_count::WarmAllowed(L->luabase->IsType(1, Type::Bool) && L->luabase->GetBool(1));
		return 0;
	}

	int ShaderWarmSave(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::string why;
		const bool ok = shader_count::WarmSave(why);
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.c_str());
		return 2;
	}

	int FileProbesState(lua_State* L)
	{
		const std::string text = file_probes::Describe();
		L->luabase->PushString(text.c_str());
		return 1;
	}

	// meowy.FastFileChecksActive(on): the join window.
	int FastFileChecksActive(lua_State* L)
	{
		fs_cache::SetActive(L->luabase->GetBool(1));
		return 0;
	}

	int FastFileChecksState(lua_State* L)
	{
		L->luabase->PushString(fs_cache::Describe().c_str());
		return 1;
	}

	// Menu only, for the frame recorder (frames.lua; hitch_sampler.h): what a
	// long frame was doing. meowy.HitchSampler(on) -> running: started from the
	// game's main thread (this one), which it then watches; meowy.HitchBeat()
	// once a frame; meowy.HitchLast() -> { samples, missed, kinds = { { name,
	// samples }, ... }, sites = { { module, rva, label, samples }, ... } } for
	// the frame that ended at the last beat, or nil when it wasn't sampled.
	int HitchSampler(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (LUA->IsType(1, Type::Bool) && LUA->GetBool(1))
			hitch_sampler::Start();
		else
			hitch_sampler::Stop();
		LUA->PushBool(hitch_sampler::Running());
		return 1;
	}

	int HitchBeat(lua_State*)
	{
		hitch_sampler::Beat();
		return 0;
	}

	// meowy.HitchIdle(): no frame is being timed now (hitch_sampler::Idle).
	int HitchIdle(lua_State*)
	{
		hitch_sampler::Idle();
		return 0;
	}

	int HitchLast(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const hitch_sampler::Report r = hitch_sampler::Last();
		if (r.samples == 0 && r.missed == 0)
		{
			LUA->PushNil();
			return 1;
		}
		LUA->CreateTable();
		LUA->PushNumber(r.samples);
		LUA->SetField(-2, "samples");
		LUA->PushNumber(r.missed);
		LUA->SetField(-2, "missed");
		LUA->PushNumber(r.throughPack);
		LUA->SetField(-2, "through");
		LUA->CreateTable();
		double i = 0;
		for (const hitch_sampler::Kind& k : r.kinds)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(k.name.c_str());
			LUA->SetField(-2, "name");
			LUA->PushNumber(k.samples);
			LUA->SetField(-2, "samples");
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "kinds");
		LUA->CreateTable();
		i = 0;
		for (const hitch_sampler::Site& s : r.sites)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(s.module.c_str());
			LUA->SetField(-2, "module");
			LUA->PushNumber(static_cast<double>(s.rva));
			LUA->SetField(-2, "rva");
			LUA->PushString(s.label.c_str());
			LUA->SetField(-2, "label");
			LUA->PushNumber(s.samples);
			LUA->SetField(-2, "samples");
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "sites");
		LUA->CreateTable();
		i = 0;
		for (const hitch_sampler::Kind& k : r.leaves)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(k.name.c_str());
			LUA->SetField(-2, "name");
			LUA->PushNumber(k.samples);
			LUA->SetField(-2, "samples");
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "leaves");
		LUA->CreateTable();
		i = 0;
		for (const hitch_sampler::Kind& k : r.running)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(k.name.c_str());
			LUA->SetField(-2, "name");
			LUA->PushNumber(k.samples);
			LUA->SetField(-2, "samples");
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "running");
		LUA->CreateTable();
		i = 0;
		for (const hitch_sampler::Site& s : r.spots)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(s.module.c_str());
			LUA->SetField(-2, "module");
			LUA->PushNumber(static_cast<double>(s.rva));
			LUA->SetField(-2, "rva");
			LUA->PushString(s.label.c_str());
			LUA->SetField(-2, "label");
			LUA->PushNumber(s.samples);
			LUA->SetField(-2, "samples");
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "spots");
		LUA->PushNumber(r.otherRounds);
		LUA->SetField(-2, "otherRounds");
		LUA->CreateTable();
		i = 0;
		for (const hitch_sampler::Kind& k : r.others)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(k.name.c_str());
			LUA->SetField(-2, "name");
			LUA->PushNumber(k.samples);
			LUA->SetField(-2, "samples");
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "others");
		return 1;
	}

	// Menu only, for the frame recorder (frames.lua; fs_cache.h's watch):
	// meowy.FileOpenWatch(on), meowy.FileOpenCount() -> opens seen, and
	// meowy.FileOpenRecent(after) -> { { name, ms }, ... } the opens since.
	int FileOpenWatch(lua_State* L)
	{
		fs_cache::Watch(L->luabase->IsType(1, Type::Bool) && L->luabase->GetBool(1));
		return 0;
	}

	int FileOpenCount(lua_State* L)
	{
		L->luabase->PushNumber(static_cast<double>(fs_cache::WatchCount()));
		return 1;
	}

	int FileOpenRecent(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const double after = LUA->IsType(1, Type::Number) ? LUA->GetNumber(1) : 0;
		fs_cache::Opened opens[32];
		const size_t n = fs_cache::WatchRecent(after > 0 ? static_cast<uint64_t>(after) : 0, opens, 32);
		LUA->CreateTable();
		for (size_t i = 0; i < n; ++i)
		{
			LUA->PushNumber(static_cast<double>(i + 1));
			LUA->CreateTable();
			LUA->PushString(opens[i].name);
			LUA->SetField(-2, "name");
			LUA->PushNumber(opens[i].ms);
			LUA->SetField(-2, "ms");
			LUA->SetTable(-3);
		}
		return 1;
	}

	int Hardware(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		server_gate::Result gate = server_gate::Check();
		if (gate != server_gate::Result::Allowed)
		{
			LUA->PushNil();
			LUA->PushString(server_gate::Describe(gate));
			return 2;
		}
		hardware::Info hw = hardware::Get();
		LUA->CreateTable();
		LUA->PushString(hw.cpu.c_str());
		LUA->SetField(-2, "cpu");
		LUA->PushNumber(hw.threads);
		LUA->SetField(-2, "threads");
		LUA->PushNumber(static_cast<double>(hw.ramMb));
		LUA->SetField(-2, "ram_mb");
		LUA->PushString(hw.gpu.c_str());
		LUA->SetField(-2, "gpu");
		LUA->PushNumber(static_cast<double>(hw.vramMb));
		LUA->SetField(-2, "vram_mb");
		LUA->PushString(hw.os.c_str());
		LUA->SetField(-2, "os");
		return 1;
	}

	void SetFunction(ILuaBase* L, const char* name, CFunc fn)
	{
		L->PushCFunction(fn);
		L->SetField(-2, name);
	}

	// Every function Lua can call is registered through this. A C++ exception
	// (std::bad_alloc in a 32-bit game, say) must never unwind into the game's
	// Lua: it becomes `false, "internal error"`, returned after every C++ local
	// of the function is gone. Lua's own errors (CheckString's argument errors)
	// aren't std::exceptions and pass through untouched.
	template <CFunc F>
	int Guarded(lua_State* L)
	{
		const int top = L->luabase->Top();
		try
		{
			return F(L);
		}
		catch (const std::exception&)
		{
		}
		const int pushed = L->luabase->Top() - top;
		if (pushed > 0)
			L->luabase->Pop(pushed);
		L->luabase->PushBool(false);
		L->luabase->PushString("internal error");
		return 2;
	}

	// --- Loading screen (loading_screen.h) ----------------------------------

#ifdef _WIN32
	// garrysmod\data\meowy, from this DLL's own path (garrysmod\lua\bin): where
	// the pack kept its files before 1.4.1.
	std::wstring LegacyDataDir()
	{
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&LegacyDataDir), &self);
		wchar_t path[MAX_PATH];
		DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
		std::wstring s(path, n < MAX_PATH ? n : 0);
		size_t slash = s.find_last_of(L"\\/");
		return slash == std::wstring::npos ? L"" : s.substr(0, slash + 1) + L"..\\..\\data\\meowy";
	}

	// %LOCALAPPDATA%\MeowyClientPack. Not garrysmod\data, which every server's
	// Lua can read (file.Read): a file there would tell any server that this
	// player has the pack. The first call moves the join times over from the
	// old folder and removes the old files.
	std::wstring DataDir()
	{
		static std::wstring dir;
		if (!dir.empty())
			return dir;

		wchar_t base[MAX_PATH];
		DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
		if (n == 0 || n >= MAX_PATH)
			return LegacyDataDir();
		dir = std::wstring(base) + L"\\MeowyClientPack";
		CreateDirectoryW(dir.c_str(), nullptr);

		const std::wstring old = LegacyDataDir();
		if (!old.empty())
		{
			MoveFileW((old + L"\\join_times.txt").c_str(), (dir + L"\\join_times.txt").c_str());
			for (const wchar_t* name : { L"join_times.txt", L"last_join.txt", L"css_scale.txt", L"boot.lock" })
				DeleteFileW((old + L"\\" + name).c_str());
			RemoveDirectoryW(old.c_str()); // only if nothing else is left in it
		}
		return dir;
	}

	// The game's garrysmod folder: two up from its lua\bin, where the installer
	// put the start-up stub and the pack. An update runs from
	// %LOCALAPPDATA%\MeowyClientPack\bin\<version> (pack_versions.h), so this
	// DLL's own folder says nothing then: the stub's does (loaded for the whole
	// game in the menu state), or the installed copy's (a server's require).
	// 1.7.0 and 1.7.1 took this DLL's own path, so an update looked for config.cfg
	// and menu.lua in %LOCALAPPDATA%: no settings backups, and "Start with the
	// game" showing off.
	std::wstring ModulePath(HMODULE m)
	{
		wchar_t path[MAX_PATH * 2];
		const DWORD n = m ? GetModuleFileNameW(m, path, MAX_PATH * 2) : 0;
		return std::wstring(path, n < MAX_PATH * 2 ? n : 0);
	}

	std::wstring GarrysModDir()
	{
		static std::wstring dir;
		if (!dir.empty())
			return dir;
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&GarrysModDir), &self);
		const std::wstring stub = std::wstring(L"gmsv_meowy_boot_") + pack_versions::Arch() + L".dll";
		for (HMODULE m : { self, GetModuleHandleW(stub.c_str()), GetModuleHandleW(pack_versions::DllName().c_str()) })
		{
			const std::wstring found = config_backup::GameDirOf(ModulePath(m));
			if (!found.empty())
				return dir = found;
		}
		// Neither (not expected): as before, two up from this DLL, not kept.
		const std::wstring s = ModulePath(self);
		const size_t slash = s.find_last_of(L"\\/");
		return slash == std::wstring::npos ? L"" : s.substr(0, slash + 1) + L"..\\..";
	}

	// --- Start with the game (startup_hook.h) ------------------------------------

	// Menu: meowy.StartupHook() -> on (the line is in menu.lua), off (the player
	// turned it off).
	int StartupHookState(lua_State* L)
	{
		L->luabase->PushBool(startup_hook::Present(GarrysModDir()));
		L->luabase->PushBool(startup_hook::Off(DataDir()));
		return 2;
	}

	// Menu: meowy.SetStartupHook(on) -> ok. Meowy settings' "Start with the game".
	int SetStartupHook(lua_State* L)
	{
		L->luabase->PushBool(startup_hook::Set(GarrysModDir(), DataDir(), L->luabase->GetBool(1)));
		return 1;
	}
#endif

	// --- Notifications (notify.h, notify_toast.h) -------------------------------

	notify::RateLimiter g_notifyLimiter;
	notify::RateLimiter g_notifyOpenLimiter;   // servers the player granted "notify": their own count
	int g_notifyEnabled = -1;   // -1: not read from notify.txt yet

#ifdef _WIN32
	std::wstring NotifySettingsFile()
	{
		return DataDir() + L"\\notify.txt";
	}
#endif

	bool NotifyEnabledSetting()
	{
#ifdef _WIN32
		if (g_notifyEnabled < 0)
			g_notifyEnabled = notify::LoadEnabled(NotifySettingsFile()) ? 1 : 0;
		return g_notifyEnabled == 1;
#else
		return false;
#endif
	}

	// --- The signed notification catalogue (notify_catalogue.h) ------------------

	bool g_catalogueLoaded = false;

#ifdef _WIN32
	// One file: the signature's 128 hex digits, a newline, then the body. Read
	// back through the same checks as one from the server.
	std::wstring CatalogueFile()
	{
		return DataDir() + L"\\notify_catalogue.txt";
	}
#endif

	// The last body and signature that passed Verify. Our server sends the same
	// catalogue at every join, usually the one already kept on disk: the same
	// bytes skip the signature check (ECDSA through freshly opened BCrypt
	// providers, a few ms on the main thread). Parse and the version check
	// still run every time.
	std::string g_verifiedBody, g_verifiedSig;

	// Verifies, parses and installs a catalogue. True when it's in use (a
	// re-send of the current version included); else false with *why.
	bool TakeCatalogue(const std::string& body, const std::string& sig, bool persist, std::string* why)
	{
		const bool known = !g_verifiedSig.empty() && sig == g_verifiedSig && body == g_verifiedBody;
		if (!known)
		{
			if (!notify_catalogue::Verify(body, sig))
			{
				*why = "bad signature";
				return false;
			}
			g_verifiedBody = body;
			g_verifiedSig = sig;
		}
		notify_catalogue::Catalogue c;
		const char* parseWhy = nullptr;
		if (!notify_catalogue::Parse(body, &c, &parseWhy))
		{
			*why = std::string("bad catalogue: ") + (parseWhy ? parseWhy : "unknown");
			return false;
		}
		uint64_t current = notify::CatalogueVersion();
		if (c.version < current)
		{
			*why = "older catalogue";
			return false;
		}
		if (c.version == current)
			return true;
		if (!notify::Install(c))
		{
			*why = "older catalogue";
			return false;
		}
		g_notifyLimiter.ResetKinds();
#ifdef _WIN32
		if (persist)
			file_util::WriteAtomic(CatalogueFile(), sig + "\n" + body);
#else
		(void)persist;
#endif
		return true;
	}

	// The catalogue kept from an earlier game, once per game. A missing, edited
	// or older file just leaves the compiled list (or what the server sends).
	void EnsureCatalogueLoaded()
	{
		if (g_catalogueLoaded)
			return;
		g_catalogueLoaded = true;
#ifdef _WIN32
		std::string saved = file_util::ReadSmall(CatalogueFile(), notify_catalogue::kSigHexLen + 1 + notify_catalogue::kMaxBody);
		if (saved.size() <= notify_catalogue::kSigHexLen + 1 || saved[notify_catalogue::kSigHexLen] != '\n')
			return;
		std::string why;
		TakeCatalogue(saved.substr(notify_catalogue::kSigHexLen + 1), saved.substr(0, notify_catalogue::kSigHexLen),
			false, &why);
#endif
	}

	// meowy.NotifyCatalogue(body, sig) -> true, version | false, reason
	int NotifyCatalogue(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		int results = 0;
		if (Refuse(LUA, results))
			return results;
		std::string why;
		bool ok = false;
		try
		{
			unsigned int bodyLen = 0, sigLen = 0;
			const char* body = LUA->IsType(1, Type::String) ? LUA->GetString(1, &bodyLen) : nullptr;
			const char* sig = LUA->IsType(2, Type::String) ? LUA->GetString(2, &sigLen) : nullptr;
			if (!body || !sig || bodyLen == 0 || bodyLen > notify_catalogue::kMaxBody ||
				sigLen != notify_catalogue::kSigHexLen)
				why = "bad catalogue: bad arguments";
			else
			{
				EnsureCatalogueLoaded();
				ok = TakeCatalogue(std::string(body, bodyLen), std::string(sig, sigLen), true, &why);
			}
		}
		catch (...)
		{
			ok = false;
			why = "internal error";
		}
		if (!ok)
		{
			LUA->PushBool(false);
			LUA->PushString(why.c_str());
			return 2;
		}
		LUA->PushBool(true);
		LUA->PushNumber(static_cast<double>(notify::CatalogueVersion()));
		return 2;
	}

	// meowy.Notify(kind) -> true | false, reason. Only the kind is read; the
	// words shown are the pack's. Never blocks: the worker thread shows it.
	int Notify(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* kind = nullptr;
		unsigned int len = 0;
		if (LUA->IsType(1, Type::String))
			kind = LUA->GetString(1, &len);

		const char* reason = nullptr;
		try
		{
			notify::Inputs in;
			std::string address;
			const int grant = GrantState(server_grants::Cap::Notify, &address);
			in.ourServer = grant == 2;
			in.otherServer = grant == 0 || grant == 1;
			in.granted = grant == 1;
			// The rest only matters (and is only worked out) for our server.
			if (in.ourServer)
			{
				EnsureCatalogueLoaded();
				in.enabled = NotifyEnabledSetting();
				in.focused = notify_toast::GameFocused();
#ifdef _WIN32
				in.nowMs = GetTickCount64();
#endif
			}
			else if (in.granted)
			{
				// The grant is the switch there; the rest as on ours.
				in.focused = notify_toast::GameFocused();
#ifdef _WIN32
				in.nowMs = GetTickCount64();
#endif
			}
			int index = -1;
			notify::Refusal r = notify::Decide(kind, len, in, in.ourServer ? g_notifyLimiter : g_notifyOpenLimiter, &index);
			if (r != notify::Refusal::None)
				reason = notify::Describe(r);
			// Another server's: titled with its address, which it can't choose.
			else if (!(in.ourServer ? notify_toast::Post(index)
				: notify_toast::PostOpen(index, L"Garry's Mod server " + std::wstring(address.begin(), address.end()))))
				reason = "couldn't start the notification thread";
		}
		catch (...)
		{
			reason = "internal error";
		}

		LUA->PushBool(reason == nullptr);
		if (!reason)
			return 1;
		LUA->PushString(reason);
		return 2;
	}

	// meowy.SetNotifyEnabled(on) -> true | false, reason
	int SetNotifyEnabled(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		int results = 0;
		if (Refuse(LUA, results))
			return results;
		bool on = LUA->GetBool(1);   // anything but false/nil is "on"
		bool saved = false;
		try
		{
#ifdef _WIN32
			g_notifyEnabled = on ? 1 : 0;
			saved = notify::SaveEnabled(NotifySettingsFile(), on);
#endif
		}
		catch (...)
		{
			saved = false;
		}
		LUA->PushBool(saved);
		if (saved)
			return 1;
		LUA->PushString("couldn't save the setting");
		return 2;
	}

	// meowy.NotifyEnabled() -> true | false, or nil, reason
	int NotifyEnabled(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		server_gate::Result gate = server_gate::Check();
		if (gate != server_gate::Result::Allowed)
		{
			LUA->PushNil();
			LUA->PushString(server_gate::Describe(gate));
			return 2;
		}
		bool on = false;
		try
		{
			on = NotifyEnabledSetting();
		}
		catch (...)
		{
		}
		LUA->PushBool(on);
		return 1;
	}

	// --- Steam Timeline markers (timeline.h, timeline_steam.h) -------------------

	timeline::RateLimiter g_timelineLimiter;
	bool g_timelineLoading = false;   // the bar is in LoadingScreen mode for one of our joins

	// meowy.TimelineEvent(kind) -> true | false, reason. Only the kind is read;
	// what Steam shows is the pack's. One short call into the local Steam client.
	int TimelineEvent(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* kind = nullptr;
		unsigned int len = 0;
		if (LUA->IsType(1, Type::String))
			kind = LUA->GetString(1, &len);

		const char* reason = nullptr;
		try
		{
			timeline::Inputs in;
			const int grant = GrantState(server_grants::Cap::Timeline, nullptr);
			in.ourServer = grant == 2;
			in.otherServer = grant == 0 || grant == 1;
			in.granted = grant == 1;
			// Steam is only asked once the gate and the kind have passed.
			if ((in.ourServer && timeline::FindKind(kind, len) >= 0) || (in.granted && timeline::FindOpenKind(kind, len) >= 0))
			{
				in.available = timeline_steam::Available();
#ifdef _WIN32
				in.nowMs = GetTickCount64();
#endif
			}
			int index = -1;
			timeline::Refusal r = timeline::Decide(kind, len, in, g_timelineLimiter, &index);
			if (r != timeline::Refusal::None)
				reason = timeline::Describe(r);
			else if (!(in.ourServer ? timeline_steam::Add(index) : timeline_steam::AddOpen(index)))
				reason = timeline::Describe(timeline::Refusal::Unavailable);
		}
		catch (...)
		{
			reason = "internal error";
		}

		LUA->PushBool(reason == nullptr);
		if (!reason)
			return 1;
		LUA->PushString(reason);
		return 2;
	}

	// Menu: the join to our server shows as loading on Steam's timeline, so a
	// recording's "Playing" part starts when the player is in.
	void TimelineLoading(bool loading)
	{
		if (loading == g_timelineLoading)
			return;
		g_timelineLoading = loading;
		timeline_steam::SetMode(loading ? timeline_steam::Mode::LoadingScreen : timeline_steam::Mode::Playing);
	}

	// Menu only: meowy.TimelineMode("menus" | "loading" | "playing") -> bool.
	// Which part of the session this is, for Steam's recording timeline, on any
	// server: the main menu, a join, and playing each get their own colour on
	// the bar, so a recording's "Playing" parts are the ones in a game. A local
	// message to the Steam client; false when Steam's Timeline can't be reached
	// or the name isn't one of the three.
	int TimelineMode(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const std::string name = LUA->IsType(1, Type::String) ? LUA->GetString(1) : "";
		timeline_steam::Mode mode;
		if (name == "menus")
			mode = timeline_steam::Mode::Menus;
		else if (name == "loading")
			mode = timeline_steam::Mode::LoadingScreen;
		else if (name == "playing")
			mode = timeline_steam::Mode::Playing;
		else
		{
			LUA->PushBool(false);
			return 1;
		}
		g_timelineLoading = mode == timeline_steam::Mode::LoadingScreen;   // TimelineLoading's record follows
		LUA->PushBool(timeline_steam::SetMode(mode));
		return 1;
	}

	// Menu: is the join that's loading one to our server? Same check as everything else.
	int LoadingTarget(lua_State* L)
	{
		L->luabase->PushBool(server_gate::Check() == server_gate::Result::Allowed);
		return 1;
	}

	// LoadingBegin(ms): ms = how long GMod's own loading panel had been open.
	int LoadingBegin(lua_State* L)
	{
		// Either the engine's real connection is ours, or it has just printed
		// that it's connecting to one of ours (connect_watch.h).
		if (server_gate::Check() != server_gate::Result::Allowed && !connect_watch::HeadingToUs(10000))
			return 0;
		connect_watch::JoinStarted();
		net_http::SetJoining(true);
#ifdef _WIN32
		ILuaBase* LUA = L->luabase;
		loading_screen::Begin(DataDir(), LUA->IsType(1, Type::Number) ? LUA->GetNumber(1) : -1);
		loading_screen::Note("watch", connect_watch::Describe());
#endif
		TimelineLoading(true);
		return 0;
	}

	// LoadingBeginOther(ms, name, map): another server's join (meowy_loadingscreen_everywhere),
	// only once the engine's connection is to it and not one of ours. Its address
	// (for its own stage times) is the engine's, read here.
	int LoadingBeginOther(lua_State* L)
	{
		std::string address;
		if (server_gate::Check(&address) != server_gate::Result::OtherServer)
			return 0;
		net_http::SetJoining(true);
#ifdef _WIN32
		ILuaBase* LUA = L->luabase;
		// A fourth argument of true: only the strip (the server shows a loading page of its own).
		loading_screen::BeginOther(DataDir(), LUA->IsType(1, Type::Number) ? LUA->GetNumber(1) : -1,
			LUA->IsType(2, Type::String) ? LUA->GetString(2) : "", LUA->IsType(3, Type::String) ? LUA->GetString(3) : "", address,
			LUA->IsType(4, Type::Bool) && LUA->GetBool(4));
#endif
		TimelineLoading(true);
		return 0;
	}

	// The server's name, the map and the player's SteamID go to the page only
	// once the real connection is to one of our servers.
	int LoadingDetails(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (server_gate::Check() != server_gate::Result::Allowed)
			return 0;
		loading_screen::Details(LUA->CheckString(1), LUA->CheckString(2),
			LUA->IsType(3, Type::String) ? LUA->GetString(3) : "");
		return 0;
	}

	// Menu: before the connection exists, the join is "heading to us" from the
	// engine's own "Connecting to ..." line. Then: "ours", "other" or "waiting".
	int LoadingHeadsUp(lua_State* L)
	{
		L->luabase->PushBool(connect_watch::HeadingToUs(10000));
		return 1;
	}

	int LoadingTargetState(lua_State* L)
	{
		switch (server_gate::Check())
		{
		case server_gate::Result::Allowed: L->luabase->PushString("ours"); break;
		case server_gate::Result::OtherServer: L->luabase->PushString("other"); break;
		default: L->luabase->PushString("waiting"); break;
		}
		return 1;
	}

	// meowy.LoadingStatus(status [, frames]): frames are the loading frames since the last status.
	int LoadingStatus(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const double frames = LUA->IsType(2, Type::Number) ? LUA->GetNumber(2) : 0;
		loading_screen::Status(LUA->CheckString(1), frames > 0 && frames < 1e9 ? static_cast<unsigned>(frames) : 0);
		return 0;
	}

	// meowy.LoadingHint(text): a line for the player on the loading screen until
	// the status changes (loading_screen.h).
	int LoadingHint(lua_State* L)
	{
		loading_screen::Hint(L->luabase->CheckString(1));
		return 0;
	}

	// meowy.BenchSave(line) -> cpu, gpu, path: for meowy_bench. Appends the line to
	// bench.txt in the pack's own folder (the menu's Lua can't write files) and
	// returns this PC's processor and graphics card for the line, read locally
	// (hardware.h; nothing is sent anywhere). The file keeps its last 64 KB.
	int BenchSave(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const hardware::Info hw = hardware::Get();
		if (LUA->IsType(1, Type::String))
		{
			const std::wstring path = DataDir() + L"\\bench.txt";
			std::string text = file_util::ReadSmall(path, 64 * 1024);
			text += LUA->GetString(1);
			text += "\n";
			if (text.size() > 64 * 1024)
				text.erase(0, text.size() - 64 * 1024);
			file_util::WriteAtomic(path, text, file_util::Durability::Relaxed);
		}
		LUA->PushString(hw.cpu.c_str());
		LUA->PushString(hw.gpu.c_str());
		const std::wstring w = DataDir() + L"\\bench.txt";
		LUA->PushString(std::string(w.begin(), w.end()).c_str());
		return 3;
	}

	int LoadingCancelRequested(lua_State* L)
	{
		L->luabase->PushBool(loading_screen::CancelRequested());
		return 1;
	}

	int LoadingInGame(lua_State*)
	{
		net_http::SetJoining(false);
		TimelineLoading(false);
		loading_screen::InGame();
		return 0;
	}

	// JoinLoading(loading): IsInLoading() changed, sent by the menu's Loading
	// hook on every edge, whichever server it is and whether or not the pack's
	// screen shows: background network work (the updater, the policy refresh)
	// waits while a join loads (net_http.h). A join cancelled or failed ends
	// here too.
	int JoinLoading(lua_State* L)
	{
		const bool loading = L->luabase->GetBool(1);
		net_http::SetJoining(loading);
		// Files the server never delivers (fastdl_misses.h): armed for this server's join.
		if (loading)
			fastdl_misses::JoinBegin(DataDir(), connect_watch::LastAddress());
		else
			fastdl_misses::JoinEnd(GarrysModDir());
		return 0;
	}

	// meowy.FastDlStatus(status): every loading status of every join (fastdl_misses.h).
	int FastDlStatus(lua_State* L)
	{
		fastdl_misses::Status(L->luabase->CheckString(1), connect_watch::LastAddress());
		return 0;
	}

	// meowy.FastDl(on) -> state line: the setting, and what it did last join.
	int FastDl(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (LUA->IsType(1, Type::Bool))
			fastdl_misses::SetEnabled(LUA->GetBool(1));
		LUA->PushString(fastdl_misses::Describe().c_str());
		return 1;
	}

	// Menu: load the screen's page (WebView2) now, hidden, so a join shows it at once.
	int LoadingPrewarm(lua_State*)
	{
#ifdef _WIN32
		loading_screen::Prewarm(DataDir());
#endif
		return 0;
	}

	// Menu: unload it once no join is on screen (in game, or a menu left in the
	// background); the next LoadingPrewarm or join starts it again.
	int LoadingPark(lua_State*)
	{
#ifdef _WIN32
		loading_screen::Park();
#endif
		return 0;
	}

	int LoadingEnd(lua_State*)
	{
		TimelineLoading(false);
		loading_screen::End();
		return 0;
	}

	// Client: the player has spawned and the game runs smoothly; fade out.
	int LoadingDone(lua_State*)
	{
		// Any server's client Lua can call this; only ours ends our screen.
		if (server_gate::Check() == server_gate::Result::Allowed)
			loading_screen::Done();
		return 0;
	}

	// --- Honest server list (server_rep.h) -------------------------------------

	int ServerRepFetch(lua_State*)
	{
		server_rep::FetchList();
		return 0;
	}

	// The verdicts JSON when a fetch has finished since the last call, else nil.
	// The server list's Think asks every frame, on the game's thread: the reports'
	// Steam tickets the backend is done with are cancelled here (steam_ticket.h).
	int ServerRepTake(lua_State* L)
	{
		steam_ticket::Pump();
		std::string json = server_rep::TakeList();
		if (json.empty())
			L->luabase->PushNil();
		else
			L->luabase->PushString(json.c_str(), (unsigned int)json.size());
		return 1;
	}

	int ServerRepReport(lua_State* L)
	{
		if (L->luabase->IsType(1, Type::String))
			server_rep::SendReport(L->luabase->GetString(1));
		return 0;
	}

	// Menu only: meowy.HookReport(json) -> whether it was handed to a worker
	// (hooks.lua: the hook-health report, sent only when the player turned it on).
	int HookReport(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		unsigned int len = 0;
		const char* text = LUA->IsType(1, Type::String) ? LUA->GetString(1, &len) : nullptr;
		LUA->PushBool(text && server_rep::SendHookReport(std::string(text, len)));
		return 1;
	}

	// Menu only: meowy.ContentShare(json) -> whether it was handed to a worker
	// (home.lua: a shared Workshop list, only with meowy_share_content on).
	int ContentShare(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		unsigned int len = 0;
		const char* text = LUA->IsType(1, Type::String) ? LUA->GetString(1, &len) : nullptr;
		LUA->PushBool(text && server_rep::SendContentReport(std::string(text, len)));
		return 1;
	}

	// meowy.QueryPlayers(address) -> true if asked, false if not (too many in
	// flight, or not a public address): then no answer is coming.
	int QueryPlayers(lua_State* L)
	{
		bool asked = L->luabase->IsType(1, Type::String) && server_rep::QueryPlayers(L->luabase->GetString(1));
		L->luabase->PushBool(asked);
		return 1;
	}

	// TakePlayers() -> { { address, ok, answered, declared, players = { { name,
	// score, time }, ... } }, ... } | nil: the player-list queries finished
	// since the last call, nil when none. Built straight from the results: the
	// server list's Think asks every frame, and parsing a JSON copy of up to
	// 255 names a server in Lua cost more than the query itself. `declared`
	// and `players` only when ok; `time` in whole seconds, as before.
	int TakePlayers(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const std::vector<server_rep::PlayerResult> results = server_rep::TakePlayerResults();
		if (results.empty())
		{
			LUA->PushNil();
			return 1;
		}
		LUA->CreateTable();
		int i = 0;
		for (const server_rep::PlayerResult& r : results)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(r.address.c_str(), static_cast<unsigned int>(r.address.size()));
			LUA->SetField(-2, "address");
			LUA->PushBool(r.ok);
			LUA->SetField(-2, "ok");
			LUA->PushBool(r.answered);
			LUA->SetField(-2, "answered");
			if (r.ok)
			{
				LUA->PushNumber(r.declared);
				LUA->SetField(-2, "declared");
				LUA->CreateTable();
				int k = 0;
				for (const server_rep::PlayerResult::P& p : r.players)
				{
					LUA->PushNumber(++k);
					LUA->CreateTable();
					LUA->PushString(p.name.c_str(), static_cast<unsigned int>(p.name.size()));
					LUA->SetField(-2, "name");
					LUA->PushNumber(p.score);
					LUA->SetField(-2, "score");
					LUA->PushNumber(static_cast<double>(static_cast<int>(p.time)));
					LUA->SetField(-2, "time");
					LUA->SetTable(-3);
				}
				LUA->SetField(-2, "players");
			}
			LUA->SetTable(-3);
		}
		return 1;
	}

	int IsOurServer(lua_State* L)
	{
		L->luabase->PushBool(L->luabase->IsType(1, Type::String) && server_gate::IsOurAddress(L->luabase->GetString(1)));
		return 1;
	}

	// OurServerAddress() -> "a.b.c.d:port" of our main server.
	int OurServerAddress(lua_State* L)
	{
		L->luabase->PushString(server_gate::PrimaryAddress().c_str());
		return 1;
	}

	bool RejoinableAddress(const std::string& address);

	// ServerNow() -> address or nil, round trip ms, loss 0..1, seconds connected
	// (each nil when unreadable). The address is the engine's own connection,
	// given only when it's ours or a public a.b.c.d:port (never LAN, loopback or P2P).
	int ServerNow(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::string address;
		const server_gate::Result r = server_gate::Check(&address);
		const bool connected = r == server_gate::Result::Allowed || r == server_gate::Result::OtherServer;
		if (connected && RejoinableAddress(address))
			LUA->PushString(address.c_str());
		else
			LUA->PushNil();
		double latency = 0, loss = 0, since = 0;
		if (connected && server_gate::NetStats(latency, loss, since))
		{
			LUA->PushNumber(latency * 1000.0);
			LUA->PushNumber(loss);
			LUA->PushNumber(since);
		}
		else
		{
			LUA->PushNil();
			LUA->PushNil();
			LUA->PushNil();
		}
		return 4;
	}

	// DataSandbox(onServer): data/ belongs to the server being joined or played
	// (onServer true), or to the menu (false). See data_sandbox.h. Called every
	// frame; a switch only happens when the owner changes.
	int DataSandbox(lua_State* L)
	{
		bool onServer = L->luabase->IsType(1, Type::Bool) && L->luabase->GetBool(1);
		if (!onServer)
		{
			data_sandbox::Leave();
			return 0;
		}
		// Only the engine's own connection says whose folder it is. Never console
		// text: a server's Lua can print "Connecting to <another server>" itself.
		std::string address;
		switch (server_gate::Check(&address))
		{
		case server_gate::Result::Allowed:
		case server_gate::Result::OtherServer:
			break;
		case server_gate::Result::NotConnected:
			// Loading with no connection yet: a remote server's Lua can't run
			// before its connection exists (and then this switches to its folder),
			// while a game hosted here (singleplayer, listen server) runs its
			// server Lua before connecting to itself. Either way, the menu's.
			data_sandbox::Leave();
			return 0;
		case server_gate::Result::Unavailable:
			// The engine can't be asked (a game update): a fixed folder, never the menu's.
			data_sandbox::EnterUnknown();
			return 0;
		}
		// Singleplayer, or hosting a game here: the player's own game, the menu's files.
		if (address.find("loopback") != std::string::npos || address.rfind("localhost", 0) == 0)
			data_sandbox::Leave();
		else if (address.empty())
			data_sandbox::EnterUnknown();
		else
			data_sandbox::Enter(address);   // a P2P host or odd address gets a fixed folder of its own
		return 0;
	}

	int DataSandboxDescribe(lua_State* L)
	{
		L->luabase->PushString(data_sandbox::Describe().c_str());
		return 1;
	}

	// "ip:port" of the server the game is really connected to, when it's
	// someone else's (not ours, not singleplayer); else nil.
	// Only a public a.b.c.d:port: a Steam P2P game or a LAN server is someone's
	// own game, never reported.
	// LauncherState(state): the menu Lua's "menu", "joining" or "ingame" for the
	// Meowy Launcher's pipe, with the engine's own address (never one from Lua).
	int LauncherState(lua_State* L)
	{
		if (!L->luabase->IsType(1, Type::String))
			return 0;
		const std::string state = L->luabase->GetString(1);
		std::string address;
		if (state != "menu")
			server_gate::Check(&address);
		launcher_pipe::SetState(state, address);
		return 0;
	}

	// LauncherTakeJoin() -> an address the launcher asked to join (checked: ours
	// or public), or nil.
	int LauncherTakeJoin(lua_State* L)
	{
		const std::string join = launcher_pipe::TakeJoin();
		if (join.empty())
			L->luabase->PushNil();
		else
			L->luabase->PushString(join.c_str());
		return 1;
	}

	int OtherServerAddress(lua_State* L)
	{
		std::string address;
		if (server_gate::Check(&address) == server_gate::Result::OtherServer && server_rep::IsPublicAddress(address)
			&& !server_gate::IsOurAddress(address))
			L->luabase->PushString(address.c_str());
		else
			L->luabase->PushNil();
		return 1;
	}

	int StatusCaptureBegin(lua_State*)
	{
		server_rep::CaptureBegin();
		return 0;
	}

	int ServerRepNote(lua_State* L)
	{
		if (L->luabase->IsType(1, Type::String))
			server_rep::Note(L->luabase->GetString(1));
		return 0;
	}

	int StatusCaptureEnd(lua_State* L)
	{
		std::string text = server_rep::CaptureEnd();
		server_rep::Note("status captured, " + std::to_string(text.size()) + " bytes");
		L->luabase->PushString(text.c_str(), (unsigned int)text.size());
		return 1;
	}

	// --- PC doctor (doctor.h, src/lua/doctor*.lua) -------------------------------

	// Menu: meowy.DoctorFacts() -> { arch, gpu_time_known, on_battery, battery_saver,
	// power_mode, adapters = { { name, vram_mb, perf_rank, power_rank, share } } }.
	// Read-only, local; no adapter LUIDs or serials.
	int DoctorFacts(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		doctor::Facts f = doctor::Gather();
		LUA->CreateTable();
		LUA->PushString(f.arch.c_str());
		LUA->SetField(-2, "arch");
		LUA->PushBool(f.gpuTimeKnown);
		LUA->SetField(-2, "gpu_time_known");
		if (f.onBattery >= 0) { LUA->PushBool(f.onBattery == 1); LUA->SetField(-2, "on_battery"); }
		if (f.batterySaver >= 0) { LUA->PushBool(f.batterySaver == 1); LUA->SetField(-2, "battery_saver"); }
		if (!f.powerMode.empty()) { LUA->PushString(f.powerMode.c_str()); LUA->SetField(-2, "power_mode"); }
		LUA->CreateTable();
		int i = 0;
		for (const doctor::Adapter& a : f.adapters)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(a.name.c_str());
			LUA->SetField(-2, "name");
			LUA->PushNumber(static_cast<double>(a.vramMb));
			LUA->SetField(-2, "vram_mb");
			LUA->PushNumber(a.perfRank);
			LUA->SetField(-2, "perf_rank");
			LUA->PushNumber(a.powerRank);
			LUA->SetField(-2, "power_rank");
			if (a.share >= 0) { LUA->PushNumber(a.share); LUA->SetField(-2, "share"); }
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "adapters");
		// audio = { output, input, comms_input, output_handsfree, input_handsfree, inputs } (audio_watch.h)
		const audio_watch::Devices d = audio_watch::Read();
		if (d.ok)
		{
			LUA->CreateTable();
			LUA->PushString(d.output.c_str());
			LUA->SetField(-2, "output");
			LUA->PushString(d.input.c_str());
			LUA->SetField(-2, "input");
			LUA->PushString(d.commsInput.c_str());
			LUA->SetField(-2, "comms_input");
			LUA->PushBool(d.outputHandsFree);
			LUA->SetField(-2, "output_handsfree");
			LUA->PushBool(d.inputHandsFree);
			LUA->SetField(-2, "input_handsfree");
			LUA->PushNumber(d.inputs);
			LUA->SetField(-2, "inputs");
			LUA->SetField(-2, "audio");
		}
		return 1;
	}

	// Menu: meowy.AudioChanges() -> how many times Windows' default output changed
	// (watching starts on the first call), or nil if it can't be watched.
	int AudioChanges(lua_State* L)
	{
		if (audio_watch::Start())
			L->luabase->PushNumber(audio_watch::Changes());
		else
			L->luabase->PushNil();
		return 1;
	}

	int AudioState(lua_State* L)
	{
		L->luabase->PushString(audio_watch::Describe().c_str());
		return 1;
	}

	// Menu: meowy.DoctorOpen(id) -> bool. Only the doctor's fixed pages (doctor::Open).
	// Menu only (storage.h). StorageScan([force]) -> bool: start measuring the
	// game's folders (false: one is running, or one finished under a minute ago
	// and `force` isn't set).
	int StorageScan(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->PushBool(storage::Start(GarrysModDir(), DataDir(), LUA->GetBool(1)));
		return 1;
	}

	// StorageClean(id) -> bool: delete what's in one of the three folders the
	// game refills ("cache", "downloads", "crashes": storage.h says exactly
	// what), on a worker thread. The player's click only: the PC doctor asks
	// twice, and never while on a server.
	int StorageClean(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->PushBool(LUA->IsType(1, Type::String) && storage::StartClean(GarrysModDir(), LUA->GetString(1)));
		return 1;
	}

	// StorageCleanState() -> { running, done, id, bytes, files, kept }: the
	// clean-up running or last finished.
	int StorageCleanState(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const storage::CleanResult r = storage::CleanState();
		LUA->CreateTable();
		LUA->PushBool(r.running);
		LUA->SetField(-2, "running");
		LUA->PushBool(r.done);
		LUA->SetField(-2, "done");
		LUA->PushString(r.id.c_str());
		LUA->SetField(-2, "id");
		LUA->PushNumber(static_cast<double>(r.bytes));
		LUA->SetField(-2, "bytes");
		LUA->PushNumber(static_cast<double>(r.files));
		LUA->SetField(-2, "files");
		LUA->PushNumber(static_cast<double>(r.kept));
		LUA->SetField(-2, "kept");
		return 1;
	}

	// StorageState() -> { scanning, done, seconds, free, total,
	//   items = { { id, bytes, files, present, capped }, ... } }: the last finished
	// scan (done = false: none yet). Sizes are bytes, as numbers.
	int StorageState(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const storage::Result r = storage::State();
		LUA->CreateTable();
		LUA->PushBool(r.scanning);
		LUA->SetField(-2, "scanning");
		LUA->PushBool(r.done);
		LUA->SetField(-2, "done");
		LUA->PushNumber(r.seconds);
		LUA->SetField(-2, "seconds");
		LUA->PushNumber(static_cast<double>(r.freeBytes));
		LUA->SetField(-2, "free");
		LUA->PushNumber(static_cast<double>(r.totalBytes));
		LUA->SetField(-2, "total");
		LUA->CreateTable();
		int n = 0;
		for (const storage::Item& item : r.items)
		{
			LUA->PushNumber(++n);
			LUA->CreateTable();
			LUA->PushString(item.id.c_str());
			LUA->SetField(-2, "id");
			LUA->PushNumber(static_cast<double>(item.bytes));
			LUA->SetField(-2, "bytes");
			LUA->PushNumber(static_cast<double>(item.files));
			LUA->SetField(-2, "files");
			LUA->PushBool(item.present);
			LUA->SetField(-2, "present");
			LUA->PushBool(item.capped);
			LUA->SetField(-2, "capped");
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "items");
		return 1;
	}

	int DoctorOpen(lua_State* L)
	{
		bool ok = L->luabase->IsType(1, Type::String) && doctor::Open(L->luabase->GetString(1));
		L->luabase->PushBool(ok);
		return 1;
	}

	// --- Connection resilience (resilience.h, src/lua/resilience*.lua) -----------

	// meowy.ResilienceWatch() -> state, address, timingOut, silence. state: "ours",
	// "other", "none" (not connected) or "unknown"; the rest only when "ours":
	// the engine's own address of our server, and its net channel's IsTimingOut
	// and seconds since it last heard from the server (nil, nil when they
	// couldn't be read). The menu samples this every frame.
	int ResilienceWatch(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::string address;
		server_gate::Result r = server_gate::Check(&address);
		switch (r)
		{
		case server_gate::Result::Allowed: LUA->PushString("ours"); break;
		case server_gate::Result::OtherServer: LUA->PushString("other"); break;
		case server_gate::Result::NotConnected: LUA->PushString("none"); break;
		default: LUA->PushString("unknown"); break;
		}
		// Our own server, or another public one (1.8.1: staying connected works
		// on any server): its address and the connection's health. Anything else
		// (a LAN or P2P address, a game hosted here) is only named.
		if (r != server_gate::Result::Allowed
			&& !(r == server_gate::Result::OtherServer && server_rep::IsPublicAddress(address)))
			return 1;
		LUA->PushString(address.c_str());
		bool timingOut = false;
		double silence = 0;
		if (server_gate::NetHealth(timingOut, silence))
		{
			LUA->PushBool(timingOut);
			LUA->PushNumber(silence);
		}
		else
		{
			LUA->PushNil();
			LUA->PushNil();
		}
		return 4;
	}

	// meowy.ResilienceLastDisconnect() -> reason, secondsAgo, address: the engine's
	// last "Disconnected: <reason>" line (connect_watch), and the last address a
	// join went to ("Connecting to ..."); nil before the first.
	int ResilienceLastDisconnect(lua_State* L)
	{
		std::string reason;
		unsigned long long msAgo = 0;
		if (!connect_watch::LastDisconnect(reason, msAgo))
			return 0;
		L->luabase->PushString(reason.c_str());
		L->luabase->PushNumber(static_cast<double>(msAgo) / 1000.0);
		L->luabase->PushString(connect_watch::LastAddress().c_str());
		return 3;
	}

	// Menu: meowy.ResilienceRestartExpected() -> bool, address: a server said it
	// restarts soon (meowy.ExpectRestart), still in force, and which server.
	int ResilienceRestartExpected(lua_State* L)
	{
		std::string address;
		const bool expected = resilience::RestartExpected(&address);
		L->luabase->PushBool(expected);
		L->luabase->PushString(expected ? address.c_str() : "");
		return 2;
	}

	int ResilienceClearRestart(lua_State*)
	{
		resilience::ClearRestart();
		return 0;
	}

	// Menu: meowy.ResilienceProbe(address) -> bool: asks our server (A2S_INFO,
	// plain UDP, not through Steam) whether it's up. Our addresses only.
	int ResilienceProbe(lua_State* L)
	{
		bool started = L->luabase->IsType(1, Type::String) && resilience::StartProbe(L->luabase->GetString(1));
		L->luabase->PushBool(started);
		return 1;
	}

	// Menu: meowy.ResilienceProbeResult() -> nil (waiting) | answered, locked.
	int ResilienceProbeResult(lua_State* L)
	{
		bool locked = false;
		int r = resilience::ProbeResult(locked);
		if (r == 0)
		{
			L->luabase->PushNil();
			return 1;
		}
		L->luabase->PushBool(r > 0);
		L->luabase->PushBool(locked);
		return 2;
	}

	// Menu: meowy.ResilienceSteamOnline() -> true | false | nil (unknown).
	int ResilienceSteamOnline(lua_State* L)
	{
		int r = resilience::SteamOnline();
		if (r < 0)
			L->luabase->PushNil();
		else
			L->luabase->PushBool(r == 1);
		return 1;
	}

	// Client: meowy.ExpectRestart(seconds) -> true, seconds | false, reason.
	// The server, about to restart, says so: if the connection ends within
	// `seconds` (30..600), the menu waits for that server to go down and come
	// back, and rejoins (for players who left "Stay connected" on). Any public
	// server may say it (after 1.10.0; ours only before): all it can do is bring the
	// player back to the server they were on, after it really went down, and
	// other servers get a few automatic rejoins an hour at most (resilience.lua).
	int ExpectRestart(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::string address;
		const server_gate::Result gate = server_gate::Check(&address);
		const bool other = gate == server_gate::Result::OtherServer && server_rep::IsPublicAddress(address);
		if (gate != server_gate::Result::Allowed && !other)
		{
			LUA->PushBool(false);
			LUA->PushString(gate == server_gate::Result::OtherServer ? "only works on a public server" : server_gate::Describe(gate));
			return 2;
		}
		double seconds = LUA->CheckNumber(1);
		int used = resilience::ExpectRestart(seconds, address);
		LUA->PushBool(true);
		LUA->PushNumber(used);
		return 2;
	}

#ifdef _WIN32
	// --- What a player allowed other servers (the open server SDK; server_grants.h) ---
	// One store for the process, read from server_grants.txt the first time it's
	// needed. Both Lua states run on the game's main thread; the lock is there
	// so that stays an assumption nothing depends on.
	std::mutex g_grantsLock;
	server_grants::Store g_grants;
	bool g_grantsLoaded = false;
	// This game start: what each server's Lua asked for (meowy.Request), once
	// per server. `dismissed`: the player said "not now", so it isn't shown
	// again until the next start.
	struct GrantAsk
	{
		std::string address;
		bool caps[server_grants::kCaps] = { false, false, false };
		bool dismissed = false;
	};
	std::vector<GrantAsk> g_grantAsks;
	// The player's "servers may ask" switch (Meowy settings, Privacy), told by
	// the menu (meowy.ServerRequestsAllow). On until the menu says otherwise.
	std::atomic<bool> g_grantRequests{ true };
	constexpr size_t kMaxGrantAsks = 64;

	std::wstring GrantsPath() { return DataDir() + L"\\server_grants.txt"; }

	void SaveGrantsLocked()
	{
		const std::string text = server_grants::Serialize(g_grants);
		const std::wstring path = GrantsPath();
		if (text.empty())
			DeleteFileW(path.c_str());
		else
			file_util::WriteAtomic(path, text, file_util::Durability::Relaxed);
	}

	void LoadGrantsLocked()
	{
		if (g_grantsLoaded)
			return;
		g_grantsLoaded = true;
		g_grants = server_grants::Parse(file_util::ReadSmall(GrantsPath(), server_grants::kMaxText));
		if (server_grants::Prune(g_grants, static_cast<long long>(std::time(nullptr))))
			SaveGrantsLocked();
	}

	GrantAsk* FindAskLocked(const std::string& address)
	{
		for (GrantAsk& a : g_grantAsks)
			if (a.address == address)
				return &a;
		return nullptr;
	}

	// Where this game is, for a grant: on one of ours (everything allowed), on
	// another public server (`address` is the engine's), or neither (`why`).
	enum class GrantWhere { Ours, Other, No };
	GrantWhere WhereForGrants(std::string& address, const char*& why)
	{
		const server_gate::Result r = server_gate::Check(&address);
		if (r == server_gate::Result::Allowed)
			return GrantWhere::Ours;
		if (r != server_gate::Result::OtherServer)
		{
			why = server_gate::Describe(r);
			return GrantWhere::No;
		}
		// Singleplayer, a listen server on this PC or a LAN address: nothing to grant to.
		if (!server_grants::ValidAddress(address) || !server_rep::IsPublicAddress(address))
		{
			why = "only works on a public server";
			return GrantWhere::No;
		}
		return GrantWhere::Other;
	}

	// "granted" | "denied" | "asked" (waiting for the player) | "none".
	const char* GrantTextLocked(const std::string& address, server_grants::Cap cap)
	{
		const server_grants::State s = server_grants::Get(g_grants, address, cap, static_cast<long long>(std::time(nullptr)));
		if (s != server_grants::State::None)
			return server_grants::Name(s);
		const GrantAsk* ask = FindAskLocked(address);
		return ask && ask->caps[static_cast<int>(cap)] ? "asked" : "none";
	}

	// Whether the server this game is on may use `cap` now: ours, or another
	// the player granted it to (its "last used" moves on). For the functions a
	// grant opens.
	bool GrantedHere(server_grants::Cap cap)
	{
		std::string address;
		const char* why = nullptr;
		const GrantWhere where = WhereForGrants(address, why);
		if (where == GrantWhere::Ours)
			return true;
		if (where != GrantWhere::Other)
			return false;
		std::lock_guard<std::mutex> lock(g_grantsLock);
		LoadGrantsLocked();
		const long long now = static_cast<long long>(std::time(nullptr));
		if (server_grants::Get(g_grants, address, cap, now) != server_grants::State::Granted)
			return false;
		if (server_grants::Touch(g_grants, address, now))
			SaveGrantsLocked();
		return true;
	}

	int GrantState(server_grants::Cap cap, std::string* address)
	{
		std::string where;
		const char* why = nullptr;
		const GrantWhere w = WhereForGrants(where, why);
		if (address)
			*address = where;
		if (w == GrantWhere::Ours)
			return 2;
		if (w != GrantWhere::Other)
			return -1;
		return GrantedHere(cap) ? 1 : 0;
	}

	// Pushes { version, restart = true, discord, notify, timeline } for `address`
	// ("" on ours: all granted).
	void PushCapabilitiesLocked(ILuaBase* LUA, const std::string& address)
	{
		LUA->CreateTable();
		LUA->PushString(VERSION);
		LUA->SetField(-2, "version");
		LUA->PushBool(true);
		LUA->SetField(-2, "restart");
		for (int i = 0; i < server_grants::kCaps; ++i)
		{
			const server_grants::Cap cap = static_cast<server_grants::Cap>(i);
			LUA->PushString(address.empty() ? "granted" : GrantTextLocked(address, cap));
			LUA->SetField(-2, server_grants::Name(cap));
		}
	}

	// Client: meowy.Capabilities() -> { version = "1.x", restart = true,
	//   discord = s, notify = s, timeline = s } | false, reason
	// What this build offers the server this game is on, and what the player
	// allowed it: s is "granted", "denied" (asked and refused: don't ask again),
	// "asked" (waiting for the player) or "none". Only ever about this server.
	int Capabilities(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::string address;
		const char* why = nullptr;
		const GrantWhere where = WhereForGrants(address, why);
		if (where == GrantWhere::No)
		{
			LUA->PushBool(false);
			LUA->PushString(why);
			return 2;
		}
		std::lock_guard<std::mutex> lock(g_grantsLock);
		LoadGrantsLocked();
		PushCapabilitiesLocked(LUA, where == GrantWhere::Ours ? std::string() : address);
		return 1;
	}

	// Client: meowy.Request({ "discord", "notify", "timeline" }) -> the same
	// table as meowy.Capabilities() | false, reason
	// Asks the player to allow this server those. Nothing is allowed by the
	// call: the player answers in the pack's own menu, and the answer shows in
	// meowy.Capabilities() later. Counted once per server per game start;
	// names the pack doesn't know and ones already answered are skipped.
	int Request(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->CheckType(1, Type::Table);
		bool want[server_grants::kCaps] = { false, false, false };
		for (int i = 1; i <= 8; ++i)
		{
			LUA->PushNumber(i);
			LUA->GetTable(1);
			if (LUA->IsType(-1, Type::String))
			{
				server_grants::Cap cap = server_grants::Cap::Discord;
				if (server_grants::CapOf(LUA->GetString(-1), &cap))
					want[static_cast<int>(cap)] = true;
			}
			LUA->Pop();
		}
		std::string address;
		const char* why = nullptr;
		const GrantWhere where = WhereForGrants(address, why);
		if (where == GrantWhere::No)
		{
			LUA->PushBool(false);
			LUA->PushString(why);
			return 2;
		}
		if (where == GrantWhere::Other && !g_grantRequests)
		{
			LUA->PushBool(false);
			LUA->PushString("the player turned requests off");
			return 2;
		}
		std::lock_guard<std::mutex> lock(g_grantsLock);
		LoadGrantsLocked();
		if (where == GrantWhere::Other && !FindAskLocked(address) && g_grantAsks.size() < kMaxGrantAsks)
		{
			const long long now = static_cast<long long>(std::time(nullptr));
			GrantAsk ask;
			ask.address = address;
			bool any = false;
			for (int i = 0; i < server_grants::kCaps; ++i)
			{
				ask.caps[i] = want[i] && server_grants::Get(g_grants, address, static_cast<server_grants::Cap>(i), now) == server_grants::State::None;
				any = any || ask.caps[i];
			}
			// Recorded even with nothing left to ask: this start's one request is used.
			ask.dismissed = !any;
			g_grantAsks.push_back(ask);
		}
		PushCapabilitiesLocked(LUA, where == GrantWhere::Ours ? std::string() : address);
		return 1;
	}

	// Menu: meowy.ServerGrants() -> { { address, discord = s, notify = s,
	//   timeline = s, used = unix, asked = { "discord", ... } | nil }, ... }
	// Every server with an answer, and every one waiting for one (asked this
	// start and not put off). s: "granted" | "denied" | "none".
	int ServerGrants(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::lock_guard<std::mutex> lock(g_grantsLock);
		LoadGrantsLocked();
		const long long now = static_cast<long long>(std::time(nullptr));
		std::vector<std::string> addresses;
		for (const server_grants::Entry& e : g_grants.entries)
			addresses.push_back(e.address);
		for (const GrantAsk& a : g_grantAsks)
			if (!a.dismissed && std::find(addresses.begin(), addresses.end(), a.address) == addresses.end())
				addresses.push_back(a.address);
		LUA->CreateTable();
		double n = 0;
		for (const std::string& address : addresses)
		{
			LUA->PushNumber(++n);
			LUA->CreateTable();
			LUA->PushString(address.c_str());
			LUA->SetField(-2, "address");
			long long used = 0;
			for (const server_grants::Entry& e : g_grants.entries)
				if (e.address == address)
					used = e.used;
			LUA->PushNumber(static_cast<double>(used));
			LUA->SetField(-2, "used");
			for (int i = 0; i < server_grants::kCaps; ++i)
			{
				const server_grants::Cap cap = static_cast<server_grants::Cap>(i);
				LUA->PushString(server_grants::Name(server_grants::Get(g_grants, address, cap, now)));
				LUA->SetField(-2, server_grants::Name(cap));
			}
			const GrantAsk* ask = FindAskLocked(address);
			if (ask && !ask->dismissed)
			{
				LUA->CreateTable();
				double k = 0;
				for (int i = 0; i < server_grants::kCaps; ++i)
				{
					const server_grants::Cap cap = static_cast<server_grants::Cap>(i);
					if (!ask->caps[i] || server_grants::Get(g_grants, address, cap, now) != server_grants::State::None)
						continue;
					LUA->PushNumber(++k);
					LUA->PushString(server_grants::Name(cap));
					LUA->SetTable(-3);
				}
				LUA->SetField(-2, "asked");
			}
			LUA->SetTable(-3);
		}
		return 1;
	}

	// Menu: meowy.ServerGrantSet(address, capability, "granted" | "denied" | "none") -> ok.
	// The player's answer; "none" forgets it (the server may ask again).
	int ServerGrantSet(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		server_grants::Cap cap = server_grants::Cap::Discord;
		server_grants::State state = server_grants::State::None;
		bool ok = LUA->IsType(1, Type::String) && LUA->IsType(2, Type::String) && LUA->IsType(3, Type::String)
			&& server_grants::CapOf(LUA->GetString(2), &cap) && server_grants::StateOf(LUA->GetString(3), &state);
		if (ok)
		{
			std::lock_guard<std::mutex> lock(g_grantsLock);
			LoadGrantsLocked();
			ok = server_grants::Set(g_grants, LUA->GetString(1), cap, state, static_cast<long long>(std::time(nullptr)));
			if (ok)
				SaveGrantsLocked();
		}
		LUA->PushBool(ok);
		return 1;
	}

	// Menu: meowy.ServerRequestsAllow(on): whether a server's meowy.Request is
	// taken at all. Off: it answers false, "the player turned requests off".
	int ServerRequestsAllow(lua_State* L)
	{
		g_grantRequests = L->luabase->GetBool(1);
		return 0;
	}

	// Menu: meowy.ServerGrantDismiss(address): "not now". What the server asked
	// this start isn't shown again until the next one; nothing is remembered.
	int ServerGrantDismiss(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (LUA->IsType(1, Type::String))
		{
			std::lock_guard<std::mutex> lock(g_grantsLock);
			if (GrantAsk* ask = FindAskLocked(LUA->GetString(1)))
				ask->dismissed = true;
		}
		return 0;
	}

	int ResilienceSettingsRead(lua_State* L)
	{
		std::string text = resilience::ReadSettings(DataDir());
		L->luabase->PushString(text.c_str(), static_cast<unsigned int>(text.size()));
		return 1;
	}

	int ResilienceSettingsWrite(lua_State* L)
	{
		bool ok = L->luabase->IsType(1, Type::String) && resilience::WriteSettings(DataDir(), L->luabase->GetString(1));
		L->luabase->PushBool(ok);
		return 1;
	}

	// The menu's own settings (meowy.Setting in the menu Lua). The game saves
	// client-realm Lua convars to cfg/client.vdf but not menu-state ones, so
	// without this every pack setting was back to its default at each start.
	constexpr size_t kMaxMenuSettings = 4096;

	int MenuSettingsRead(lua_State* L)
	{
		const std::string text = file_util::ReadSmall(DataDir() + L"\\menu_settings.txt", kMaxMenuSettings);
		L->luabase->PushString(text.c_str(), static_cast<unsigned int>(text.size()));
		return 1;
	}

	int MenuSettingsWrite(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		unsigned int len = 0;
		const char* text = LUA->IsType(1, Type::String) ? LUA->GetString(1, &len) : nullptr;
		const bool ok = text && len <= kMaxMenuSettings &&
			file_util::WriteAtomic(DataDir() + L"\\menu_settings.txt", std::string(text, len), file_util::Durability::Relaxed);
		LUA->PushBool(ok);
		return 1;
	}

	// The menu Lua's own small files in %LOCALAPPDATA%\MeowyClientPack, by kind
	// (only these): the settings guard's session (settings_guard.lua: a game
	// that closed on a server is asked about at the next start) and its list of
	// servers always put back (kept here, not in a convar any server's Lua can
	// read), one-time repairs done (home.lua), multicore rendering's crash
	// guard (multicore.lua), and the join hooks' (hooks.lua).
	constexpr size_t kMaxMenuFile = 16384;
	const wchar_t* MenuFileName(const char* kind)
	{
		static const struct { const char* kind; const wchar_t* file; } kFiles[] = {
			{ "settings_guard_session", L"settings_guard_session.txt" },
			{ "settings_guard_always", L"settings_guard_always.txt" },
			{ "repairs", L"repairs.txt" },
			{ "multicore_guard", L"multicore_guard.txt" },
			{ "hook_guard", L"hook_guard.txt" },
			{ "frames", L"frames.txt" },
			{ "crash_seen", L"crash_seen.txt" },
			{ "hitches", L"hitches.txt" },
		};
		for (const auto& f : kFiles)
			if (kind && std::strcmp(kind, f.kind) == 0)
				return f.file;
		return nullptr;
	}

	// MenuFileRead(kind) -> its text ("" when there's none).
	int MenuFileRead(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const wchar_t* file = MenuFileName(LUA->IsType(1, Type::String) ? LUA->GetString(1) : nullptr);
		const std::string text = file ? file_util::ReadSmall(DataDir() + L"\\" + file, kMaxMenuFile) : std::string();
		LUA->PushString(text.c_str(), static_cast<unsigned int>(text.size()));
		return 1;
	}

	// MenuFileWrite(kind, text) -> ok. "" removes the file.
	int MenuFileWrite(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const wchar_t* file = MenuFileName(LUA->IsType(1, Type::String) ? LUA->GetString(1) : nullptr);
		unsigned int len = 0;
		const char* text = LUA->IsType(2, Type::String) ? LUA->GetString(2, &len) : nullptr;
		bool ok = false;
		if (file && text && len <= kMaxMenuFile)
		{
			const std::wstring path = DataDir() + L"\\" + file;
			ok = len == 0 ? (DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND)
				: file_util::WriteAtomic(path, std::string(text, len), file_util::Durability::Relaxed);
		}
		LUA->PushBool(ok);
		return 1;
	}

	// Menu only: meowy.ClientDbMode() -> the journal mode cl.db is in, read
	// through the pack's SQLite without changing anything (client_db.h).
	int ClientDbMode(lua_State* L)
	{
		const std::string mode = client_db::Mode(GarrysModDir() + L"\\cl.db");
		L->luabase->PushString(mode.c_str());
		return 1;
	}

	// Menu only: meowy.FastClientDb(on) -> what cl.db is now ("wal", "default",
	// "in use": tried again at the next start, or why it was left alone): the
	// "fast client database" switch (client_db.h), applied to the file itself
	// while nothing has it open.
	int FastClientDb(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const bool on = LUA->IsType(1, Type::Bool) && LUA->GetBool(1);
		const std::string state = client_db::Apply(GarrysModDir() + L"\\cl.db", DataDir() + L"\\client_db_wal.txt", on);
		LUA->PushString(state.c_str());
		return 1;
	}

	// Menu only: meowy.SetMulticoreManaged(on), whether the menu turned
	// multicore rendering on this start and still has it on (multicore.lua).
	// The client realm reads it (meowy.MulticoreManaged) and can't set it.
	int SetMulticoreManaged(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		multicore::SetManaged(LUA->IsType(1, Type::Bool) && LUA->GetBool(1));
		return 0;
	}

	// When this process started (unix time).
	long long ProcessStartedUnix()
	{
		FILETIME created, exited, kernel, user;
		if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
			return static_cast<long long>(std::time(nullptr));
		ULARGE_INTEGER t;
		t.LowPart = created.dwLowDateTime;
		t.HighPart = created.dwHighDateTime;
		return static_cast<long long>(t.QuadPart / 10000000ULL) - 11644473600LL;
	}

	// Menu only: meowy.MulticoreGuardAtExit(text), what multicore_guard.txt holds
	// after a clean exit (the crash guard's state with `running` cleared). The
	// pinned DLL writes it as the process exits (DllMain, below), unless the game
	// wrote a crash report during this run. Anything but a non-empty string:
	// nothing is written.
	int MulticoreGuardAtExit(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		unsigned int len = 0;
		const char* text = LUA->IsType(1, Type::String) ? LUA->GetString(1, &len) : nullptr;
		if (!text || len == 0 || len > kMaxMenuFile)
		{
			multicore::Disarm();
			return 0;
		}
		static const std::wstring crashRoot = crashes::Root();
		static const long long started = ProcessStartedUnix();
		multicore::ArmExitWrite(DataDir() + L"\\multicore_guard.txt", std::string(text, len), crashRoot, started);
		return 0;
	}

	// Menu only: meowy.CrashSince(unix) -> bool, whether Garry's Mod's crash
	// handler wrote a report (crashes\*.txt) after `unix` and before this
	// process started: multicore rendering's crash guard counts a session whose
	// marker was left behind as a crash only then (multicore.h).
	int CrashSince(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const long long since = LUA->IsType(1, Type::Number) ? static_cast<long long>(LUA->GetNumber(1)) : 0;
		LUA->PushBool(multicore::CrashSince(crashes::Root(), since, ProcessStartedUnix()));
		return 1;
	}

	// --- The Vulkan renderer (dxvk.h), menu only, 64-bit gmod.exe only --------
	// Its files (beside the running gmod.exe), its crash guard's state
	// (dxvk_guard.txt), and what the last change said (for the settings page).
	struct DxvkRun
	{
		bool started = false;
		bool tripped = false;          // this start's guard turned it off
		dxvk::Guard guard;
		std::string problem;           // why the last turn-on didn't put it in ("" if it did)
		int vulkan = -1;               // the Vulkan 1.3 check this start: -1 not asked, 0 no, 1 yes
		std::string vulkanWhat;
	};
	DxvkRun g_dxvk;

	const dxvk::Paths& DxvkPaths()
	{
		static const dxvk::Paths p = dxvk::PathsFor(ModulePath(GetModuleHandleW(nullptr)));
		return p;
	}

	void DxvkSaveGuard()
	{
		file_util::WriteAtomic(DataDir() + L"\\dxvk_guard.txt", dxvk::EncodeGuard(g_dxvk.guard), file_util::Durability::Relaxed);
	}

	// Once, at the first call this start (the main menu): a copy set aside last
	// time goes; the shim's count of starts that never reached the menu goes
	// back to zero, and if it ran this start on Windows' d3d9.dll because of
	// them (dxvk_boot.h), that turns it off; and the guard learns how the last
	// start ended (a crash report written during it, multicore.h's CrashSince)
	// and whether this one runs on the pack's DXVK. Two crashed starts in a row
	// on it also turn it off. Off: its files are taken out.
	void DxvkStart()
	{
		if (g_dxvk.started || DxvkPaths().dll.empty())
			return;
		g_dxvk.started = true;
		dxvk::Sweep(DxvkPaths());
		const std::wstring bootPath = DataDir() + L"\\dxvk_boot.txt";
		const std::string bootText = file_util::ReadSmall(bootPath, 4096);
		dxvk_boot::State boot = dxvk_boot::Decode(bootText);
		const bool fellBack = dxvk_boot::ReachedMenu(boot);
		if (!bootText.empty() || dxvk::ShimLoaded())
			file_util::WriteAtomic(bootPath, dxvk_boot::Encode(boot), file_util::Durability::Durable);
		const dxvk::Guard last = dxvk::DecodeGuard(file_util::ReadSmall(DataDir() + L"\\dxvk_guard.txt", 4096));
		const bool crashed = last.active && last.started > 0 && multicore::CrashSince(crashes::Root(), last.started, ProcessStartedUnix());
		const bool active = dxvk::LoadedD3d9() == dxvk::Loaded::Ours;
		g_dxvk.guard = dxvk::GuardStart(last, crashed, active, ProcessStartedUnix(), &g_dxvk.tripped);
		if (fellBack)
		{
			g_dxvk.guard.off = true;
			g_dxvk.guard.crashes = 0;
			g_dxvk.tripped = true;
		}
		DxvkSaveGuard();
		if (g_dxvk.tripped)
			dxvk::Remove(DxvkPaths());
	}

	// A resource of this DLL's, as bytes ("" if it isn't there).
	std::string DxvkResource(int id)
	{
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&DxvkResource), &self);
		HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
		HGLOBAL data = res ? LoadResource(self, res) : nullptr;
		const char* p = data ? static_cast<const char*>(LockResource(data)) : nullptr;
		const DWORD size = res ? SizeofResource(self, res) : 0;
		return p && size ? std::string(p, size) : std::string();
	}

	// DXVK's d3d9.dll, unpacked ("" in a build without it).
	std::string DxvkDll()
	{
		const std::string packed = DxvkResource(IDR_DXVK_D3D9);
		return packed.empty() ? packed : dxvk::Unpack(packed.data(), packed.size());
	}

	// The switch, applied to the files: what it did, for the console.
	std::string DxvkApply(bool want)
	{
		DxvkStart();
		const dxvk::Paths& p = DxvkPaths();
		const bool running = dxvk::LoadedD3d9() == dxvk::Loaded::Ours;
		if (!want || g_dxvk.guard.off)
		{
			g_dxvk.problem.clear();
			const std::string r = dxvk::Remove(p);
			const std::string why = want ? " (the crash guard turned it off; turn it on in Meowy settings to try again)" : "";
			if (r == "nothing" || r == "removed" || r == "set aside")
				return std::string(running ? "off from the next start" : "off") + why;
			return r + why;
		}
		std::string dll;
		if (dxvk::DxvkOwner(p.dxvk) == dxvk::Owner::None)
		{
			// Without Vulkan 1.3 the game wouldn't reach the menu, where the pack
			// could take it out again: asked once a start (it makes a Vulkan instance).
			if (g_dxvk.vulkan < 0 && !running)
				g_dxvk.vulkan = dxvk::VulkanReady(g_dxvk.vulkanWhat) ? 1 : 0;
			if (g_dxvk.vulkan == 0)
			{
				g_dxvk.problem = g_dxvk.vulkanWhat + " (DXVK needs Vulkan 1.3)";
				return "not turned on: " + g_dxvk.problem;
			}
			dll = DxvkDll();
		}
		const std::string r = dxvk::Install(p, DxvkResource(IDR_DXVK_SHIM), dll);
		if (r != "installed" && r != "already")
		{
			g_dxvk.problem = r;
			return "not turned on: " + r;
		}
		g_dxvk.problem.clear();
		return running ? "on" : "on from the next start";
	}

	// Menu only: meowy.Dxvk(on) -> what the Vulkan renderer switch did ("on",
	// "on from the next start", "off", "off from the next start", or why not).
	int Dxvk(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const std::string said = DxvkApply(LUA->IsType(1, Type::Bool) && LUA->GetBool(1));
		LUA->PushString(said.c_str());
		return 1;
	}

	// Menu only: meowy.DxvkPlayerChose(on) -> what it did, or nil: the player's
	// own click on its switch. The crash guard starts over, and on is applied
	// now (the setting may already be 1 when the guard had it off).
	int DxvkPlayerChose(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		DxvkStart();
		g_dxvk.guard = dxvk::PlayerChose(g_dxvk.guard);
		DxvkSaveGuard();
		if (!(LUA->IsType(1, Type::Bool) && LUA->GetBool(1)))
			return 0;
		const std::string said = DxvkApply(true);
		LUA->PushString(said.c_str());
		return 1;
	}

	// Menu only: meowy.DxvkTripped() -> whether this start's crash guard turned it off.
	int DxvkTripped(lua_State* L)
	{
		DxvkStart();
		L->luabase->PushBool(g_dxvk.tripped);
		return 1;
	}

	// Menu only: meowy.DxvkNote() -> a sentence for its switch on the settings
	// page ("" for none), whether the crash guard has it off.
	int DxvkNote(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		DxvkStart();
		const dxvk::Loaded loaded = dxvk::LoadedD3d9();
		const bool file = dxvk::Installed(DxvkPaths());
		std::string note;
		if (g_dxvk.guard.off)
			note = "It's off now: the game closed unexpectedly twice in a row with it. Turn it on to try again.";
		else if (!g_dxvk.problem.empty())
			note = "Not turned on: " + g_dxvk.problem + ".";
		else if (loaded == dxvk::Loaded::OtherDxvk)
			note = "The game already runs on a DXVK of your own; the pack leaves it alone.";
		else if (loaded == dxvk::Loaded::Ours)
			note = file ? "Running now." : "Running until you close the game.";
		else if (file)
			note = "It starts the next time the game starts.";
		LUA->PushString(note.c_str());
		LUA->PushBool(g_dxvk.guard.off);
		return 2;
	}

	// Menu only: meowy.DxvkState() -> one line for meowy_dxvk_status.
	int DxvkState(lua_State* L)
	{
		DxvkStart();
		const dxvk::Paths& p = DxvkPaths();
		const char* owners[] = { "none", "the pack's", "someone else's" };
		std::string s = std::string("this start runs on ") + dxvk::Describe(dxvk::LoadedD3d9())
			+ (dxvk::ShimLoaded() ? " (through the pack's d3d9.dll)" : "")
			+ "; d3d9.dll beside gmod.exe: " + owners[static_cast<int>(dxvk::DllOwner(p.dll))]
			+ ", dxvk_d3d9.dll: " + owners[static_cast<int>(dxvk::DxvkOwner(p.dxvk))]
			+ ", dxvk.conf: " + owners[static_cast<int>(dxvk::ConfOwner(p.conf))]
			+ "; crash guard: " + (g_dxvk.guard.off ? "turned it off" : std::to_string(g_dxvk.guard.crashes) + " crashed start(s) in a row")
			+ (g_dxvk.tripped ? " (turned off at this start)" : "");
		if (g_dxvk.vulkan >= 0)
			s += std::string("; Vulkan 1.3: ") + (g_dxvk.vulkan ? "yes, " : "no, ") + g_dxvk.vulkanWhat;
		if (!g_dxvk.problem.empty())
			s += "; last turn-on: " + g_dxvk.problem;
		L->luabase->PushString(s.c_str());
		return 1;
	}

	// A server a crash card may offer: ours, or any public a.b.c.d:port (never a
	// LAN, loopback or P2P address).
	bool RejoinableAddress(const std::string& address)
	{
		return server_gate::IsOurAddress(address) || server_rep::IsPublicAddress(address);
	}

	// ResilienceSession(true, name): on a server now, ours or any public one
	// (the address is the engine's, read here; the name is the server's, only
	// ever shown as text); false: left it.
	int ResilienceSession(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (LUA->IsType(1, Type::Bool) && LUA->GetBool(1))
		{
			std::string address;
			const server_gate::Result r = server_gate::Check(&address);
			if ((r == server_gate::Result::Allowed || r == server_gate::Result::OtherServer) && RejoinableAddress(address))
				resilience::MarkSession(DataDir(), address, LUA->IsType(2, Type::String) ? LUA->GetString(2) : "");
		}
		else
		{
			resilience::ClearSession(DataDir());
		}
		return 0;
	}

	// The server to offer a rejoin to after a crash: address, name; or nil.
	int ResilienceCrashedSession(lua_State* L)
	{
		std::string name;
		const std::string address = resilience::CrashedSession(DataDir(), &name);
		if (address.empty() || !RejoinableAddress(address))
		{
			L->luabase->PushNil();
			return 1;
		}
		L->luabase->PushString(address.c_str());
		L->luabase->PushString(name.c_str());
		return 2;
	}

	// --- Join pre-warm (prewarm.h) ---------------------------------------------------
	constexpr uint64_t kPrewarmBudget = 4ull << 30;   // bytes read per warm, at most

	// A join is loading: start recording its big files and the blocks it reads
	// (and stop any warming). The read hook goes in on the first join; if it
	// can't, meowy_prewarm_status says "read hook off".
	// -> true | false, reason: whether the read hook is in (for the hook registry).
	int PrewarmBeginJoin(lua_State* L)
	{
		static bool hookTried = false, hookOk = false;
		static std::string hookWhy;
		if (!hookTried)
		{
			hookTried = true;
			hookOk = prewarm::InstallReadHook(hookWhy);
		}
		prewarm::BeginJoin();
		L->luabase->PushBool(hookOk);
		if (hookOk)
			return 1;
		L->luabase->PushString(hookWhy.c_str());
		return 2;
	}

	// --- Convars the pack changes for a while -----------------------------------------
	// fps_max_nofocus while a join loads, fps_max_menu at a menu left in the
	// background (home.lua): the player's own value is kept in cvar_restore.txt
	// ("name value" lines) while it's changed, so a crash or a quit in between
	// (the game saves config.cfg at quit) is put right at the next start. Only
	// these names, and only numbers, since the values are run as commands.
	const char* const kHeldCvars[] = { "fps_max_nofocus", "fps_max_menu" };
	std::wstring HeldCvarFile() { return DataDir() + L"\\cvar_restore.txt"; }

	bool HeldCvarName(const std::string& name)
	{
		for (const char* n : kHeldCvars)
			if (name == n)
				return true;
		return false;
	}

	bool NumberText(const std::string& v)
	{
		return !v.empty() && v.size() <= 12 && v.find_first_not_of("0123456789.") == std::string::npos;
	}

	using HeldCvars = std::vector<std::pair<std::string, std::string>>;

	HeldCvars ReadHeldCvars()
	{
		HeldCvars held;
		const std::string text = file_util::ReadSmall(HeldCvarFile(), 1024);
		size_t at = 0;
		while (at < text.size())
		{
			size_t end = text.find('\n', at);
			if (end == std::string::npos)
				end = text.size();
			std::string line = text.substr(at, end - at);
			at = end + 1;
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			const size_t space = line.find(' ');
			if (space == std::string::npos)
				continue;
			std::string name = line.substr(0, space), value = line.substr(space + 1);
			bool dup = false;
			for (const auto& h : held)
				dup = dup || h.first == name;
			if (!dup && HeldCvarName(name) && NumberText(value))
				held.emplace_back(std::move(name), std::move(value));
		}
		return held;
	}

	void WriteHeldCvars(const HeldCvars& held)
	{
		if (held.empty())
		{
			DeleteFileW(HeldCvarFile().c_str());
			return;
		}
		std::string text;
		for (const auto& h : held)
			text += h.first + " " + h.second + "\n";
		file_util::WriteAtomic(HeldCvarFile(), text, file_util::Durability::Relaxed);
	}

	// meowy.CvarHold(name, value) -> whether it's kept: the player's own value,
	// before the pack changes it. A name already kept keeps its first value.
	int CvarHold(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const std::string name = LUA->CheckString(1), value = LUA->CheckString(2);
		if (!HeldCvarName(name) || !NumberText(value))
		{
			LUA->PushBool(false);
			return 1;
		}
		HeldCvars held = ReadHeldCvars();
		bool there = false;
		for (const auto& h : held)
			there = there || h.first == name;
		if (!there)
		{
			held.emplace_back(name, value);
			WriteHeldCvars(held);
		}
		LUA->PushBool(true);
		return 1;
	}

	// meowy.CvarRelease(name): the caller put it back; no longer kept.
	int CvarRelease(lua_State* L)
	{
		const std::string name = L->luabase->CheckString(1);
		HeldCvars held = ReadHeldCvars();
		const size_t before = held.size();
		held.erase(std::remove_if(held.begin(), held.end(),
			[&](const std::pair<std::string, std::string>& h) { return h.first == name; }), held.end());
		if (held.size() != before)
			WriteHeldCvars(held);
		return 0;
	}

	// meowy.CvarHeld() -> { name = value }: values a quit or a crash left to put back.
	int CvarHeld(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->CreateTable();
		for (const auto& h : ReadHeldCvars())
		{
			LUA->PushString(h.second.c_str());
			LUA->SetField(-2, h.first.c_str());
		}
		return 1;
	}

	// --- Join priority guard ---------------------------------------------------------
	// While a join loads, the game asks Windows for full speed: its own QoS tag
	// (otherwise Windows lowers an unfocused or minimised game to Medium or Low:
	// efficiency clocks or cores on battery, and its 1 ms timer ignored once
	// occluded). Its fps_max_nofocus (20 by default) is lifted in Lua and kept
	// with CvarHold. The tag belongs to the process: it ends with it.
	bool SetJoinQoS(bool on)
	{
		using SetInfoFn = BOOL(WINAPI*)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
		static const SetInfoFn set = reinterpret_cast<SetInfoFn>(
			GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation"));
		if (!set)
			return false;
		PROCESS_POWER_THROTTLING_STATE s = {};
		s.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
		// EXECUTION_SPEED (1) | IGNORE_TIMER_RESOLUTION (4), state 0: never throttle,
		// always honour the timer resolution. Off: both back to Windows' own policy.
		s.ControlMask = on ? (PROCESS_POWER_THROTTLING_EXECUTION_SPEED | 0x4) : 0;
		s.StateMask = 0;
		if (set(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof(s)))
			return true;
		if (!on)
			return false;
		s.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;   // Windows 10: no timer flag
		return set(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof(s)) != FALSE;
	}

	// meowy.JoinBoost(on) -> whether Windows took the QoS tag.
	int JoinBoost(lua_State* L)
	{
		L->luabase->PushBool(SetJoinQoS(L->luabase->GetBool(1)));
		return 1;
	}

	// meowy.JoinBoostState() -> "on" / "off": what Windows has for the game now.
	int JoinBoostState(lua_State* L)
	{
		using GetInfoFn = BOOL(WINAPI*)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
		static const GetInfoFn get = reinterpret_cast<GetInfoFn>(
			GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetProcessInformation"));
		PROCESS_POWER_THROTTLING_STATE s = {};
		s.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
		const bool ok = get && get(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof(s));
		L->luabase->PushString(!ok ? "unknown" : (s.ControlMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) && !(s.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) ? "on" : "off");
		return 1;
	}

	// In game: keep the list for this server (ours or public, the engine's own
	// address). -> entries noted this join (the merge with the kept list runs on the prewarm I/O thread).
	int PrewarmEndJoin(lua_State* L)
	{
		std::string address;
		const server_gate::Result r = server_gate::Check(&address);
		const bool connected = r == server_gate::Result::Allowed || r == server_gate::Result::OtherServer;
		const int kept = prewarm::EndJoin(DataDir(), connected && RejoinableAddress(address) ? address : std::string());
		L->luabase->PushNumber(kept);
		return 1;
	}

	// PrewarmForget(address) -> bool: remove what earlier joins of that server
	// learned (its file and Workshop list, prewarm.h). Menu only.
	int PrewarmForget(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->PushBool(LUA->IsType(1, Type::String) && prewarm::Forget(DataDir(), LUA->GetString(1)));
		return 1;
	}

	// PrewarmRecorded(address) -> true, MB | false.
	int PrewarmRecorded(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* a = LUA->IsType(1, Type::String) ? LUA->GetString(1) : nullptr;
		uint64_t bytes = 0;
		if (!a || !RejoinableAddress(a) || !prewarm::Recorded(DataDir(), a, &bytes))
		{
			LUA->PushBool(false);
			return 1;
		}
		LUA->PushBool(true);
		LUA->PushNumber(static_cast<double>(bytes) / 1048576.0);
		return 2;
	}

	// PrewarmStart(address) -> true | false, reason.
	int PrewarmStart(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* a = LUA->IsType(1, Type::String) ? LUA->GetString(1) : nullptr;
		std::string why = "not a server address";
		const bool ok = a && RejoinableAddress(a) && prewarm::Start(DataDir(), a, kPrewarmBudget, why);
		LUA->PushBool(ok);
		if (ok)
			return 1;
		LUA->PushString(why.c_str());
		return 2;
	}

	// PrewarmWorkshop(address) -> { "<id>", ... }: the Workshop items its last
	// join mounted (as strings: steamworks takes IDs as strings), possibly empty.
	int PrewarmWorkshop(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* a = LUA->IsType(1, Type::String) ? LUA->GetString(1) : nullptr;
		std::vector<uint64_t> ids;
		if (a && RejoinableAddress(a))
			ids = prewarm::WorkshopItems(DataDir(), a);
		LUA->CreateTable();
		int i = 0;
		for (uint64_t id : ids)
		{
			LUA->PushNumber(++i);
			LUA->PushString(std::to_string(static_cast<unsigned long long>(id)).c_str());
			LUA->SetTable(-3);
		}
		return 1;
	}

	// A Workshop ID passed as a decimal string (steamworks' way), or 0.
	uint64_t WorkshopIdArg(ILuaBase* LUA, int at)
	{
		const char* s = LUA->IsType(at, Type::String) ? LUA->GetString(at) : nullptr;
		uint64_t id = 0;
		for (const char* p = s; p && *p; ++p)
		{
			if (*p < '0' || *p > '9' || id > 1000000000000000000ull)
				return 0;
			id = id * 10 + static_cast<uint64_t>(*p - '0');
		}
		return id;
	}

	// WorkshopItemState(id) -> installed, needsUpdate, busy, legacy, updated |
	// nil: what Steam knows about a Workshop item here (steam_ugc.h). Read-only.
	int WorkshopItemState(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const uint64_t id = WorkshopIdArg(LUA, 1);
		steam_ugc::ItemState st;
		if (!id || !steam_ugc::State(id, st))
		{
			LUA->PushNil();
			return 1;
		}
		LUA->PushBool(st.installed);
		LUA->PushBool(st.needsUpdate);
		LUA->PushBool(st.busy);
		LUA->PushBool(st.legacy);
		LUA->PushNumber(static_cast<double>(st.updated));
		return 5;
	}

	// WorkshopItemProgress(id) -> bytes done, bytes in all | nil: a download's
	// progress, as Steam reports it (steam_ugc.h). Read-only.
	int WorkshopItemProgress(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const uint64_t id = WorkshopIdArg(LUA, 1);
		uint64_t done = 0, total = 0;
		if (!id || !steam_ugc::Progress(id, done, total))
		{
			LUA->PushNil();
			return 1;
		}
		LUA->PushNumber(static_cast<double>(done));
		LUA->PushNumber(static_cast<double>(total));
		return 2;
	}

	// WorkshopCheckStart(id, id, ...) -> count | false: checks that the installed
	// copies of these items are whole .gma files, on a worker (gma_check.h): the
	// game's unpacked copy for a legacy item (garrysmod\cache\workshop\<id>.gma,
	// deleted when damaged), else the .gma in Steam's folder for it (only
	// reported). Items not installed, or with no copy to check, are skipped.
	// False while a check runs.
	int WorkshopCheckStart(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::vector<gma_check::Item> items;
		const int top = LUA->Top();
		for (int at = 1; at <= top && items.size() < 1000; ++at)
		{
			const uint64_t id = WorkshopIdArg(LUA, at);
			steam_ugc::ItemState st;
			if (!id || !steam_ugc::State(id, st) || !st.installed || st.needsUpdate || st.busy)
				continue;
			gma_check::Item it;
			it.id = std::to_string(static_cast<unsigned long long>(id));
			if (st.legacy)
			{
				it.legacy = true;
				it.path = GarrysModDir() + L"\\cache\\workshop\\" + std::wstring(it.id.begin(), it.id.end()) + L".gma";
				if (GetFileAttributesW(it.path.c_str()) == INVALID_FILE_ATTRIBUTES)
					continue;   // not unpacked yet: the join does that
			}
			else
			{
				if (st.folder.empty())
					continue;
				const int n = MultiByteToWideChar(CP_UTF8, 0, st.folder.c_str(), -1, nullptr, 0);
				if (n <= 1)
					continue;
				std::wstring folder(static_cast<size_t>(n - 1), L'\0');
				MultiByteToWideChar(CP_UTF8, 0, st.folder.c_str(), -1, &folder[0], n);
				WIN32_FIND_DATAW f;
				HANDLE h = FindFirstFileW((folder + L"\\*.gma").c_str(), &f);
				if (h == INVALID_HANDLE_VALUE)
					continue;
				it.path = folder + L"\\" + f.cFileName;
				FindClose(h);
			}
			items.push_back(std::move(it));
		}
		const size_t count = items.size();
		if (count == 0)
		{
			LUA->PushNumber(0);
			return 1;
		}
		if (!gma_check::Start(std::move(items)))
		{
			LUA->PushBool(false);
			return 1;
		}
		LUA->PushNumber(static_cast<double>(count));
		return 1;
	}

	// WorkshopCheckTake() -> { { id, verdict, legacy, deleted, size, needed }, ... }, done:
	// the outcomes since the last call ("whole", "cut short", "not a gma", "unreadable").
	int WorkshopCheckTake(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		bool done = false;
		const std::vector<gma_check::Outcome> out = gma_check::Take(done);
		LUA->CreateTable();
		int i = 0;
		for (const gma_check::Outcome& o : out)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(o.id.c_str());
			LUA->SetField(-2, "id");
			LUA->PushString(gma_check::Describe(o.result.verdict));
			LUA->SetField(-2, "verdict");
			LUA->PushBool(o.legacy);
			LUA->SetField(-2, "legacy");
			LUA->PushBool(o.deleted);
			LUA->SetField(-2, "deleted");
			LUA->PushNumber(static_cast<double>(o.result.size));
			LUA->SetField(-2, "size");
			LUA->PushNumber(static_cast<double>(o.result.needed));
			LUA->SetField(-2, "needed");
			LUA->SetTable(-3);
		}
		LUA->PushBool(done);
		return 2;
	}

	// --- Content platform (content_advert.h, docs/CONTENT_PLATFORM.md) ------------
	// ContentAsk(address) -> true | false: read a public server's `meowy_content`
	// rule (A2S_RULES) on a worker thread.
	int ContentAsk(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->PushBool(LUA->IsType(1, Type::String) && content_advert::Ask(LUA->GetString(1)));
		return 1;
	}

	// ContentTake() -> { { address =, answered = bool, value = string | nil }, ... }
	// | nil: the answers since the last call, nil when there are none (home.lua
	// polls it every frame, so an empty call makes no table). `value` is the
	// server's own text (printable ASCII, at most 4 KB); content_logic.lua
	// checks it.
	int ContentTake(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const std::vector<content_advert::Answer> answers = content_advert::Take();
		if (answers.empty())
		{
			LUA->PushNil();
			return 1;
		}
		LUA->CreateTable();
		int i = 0;
		for (const content_advert::Answer& a : answers)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(a.address.c_str());
			LUA->SetField(-2, "address");
			LUA->PushBool(a.answered);
			LUA->SetField(-2, "answered");
			if (a.found)
			{
				LUA->PushString(a.value.c_str(), static_cast<unsigned int>(a.value.size()));
				LUA->SetField(-2, "value");
			}
			LUA->SetTable(-3);
		}
		return 1;
	}

	// RulesAsk(address) -> true | false: every rule of a public server's
	// A2S_RULES answer, for Find servers' details (content_advert.h).
	int RulesAsk(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->PushBool(LUA->IsType(1, Type::String) && content_advert::AskRules(LUA->GetString(1)));
		return 1;
	}

	// RulesTake() -> { { address =, answered = bool, rules = { { name, value }, ... } }, ... }
	// | nil: the answers since the last call. Names and values are the server's
	// own text (printable ASCII, 64 and 256 bytes at most, 256 rules at most).
	int RulesTake(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const std::vector<content_advert::RulesAnswer> answers = content_advert::TakeRules();
		if (answers.empty())
		{
			LUA->PushNil();
			return 1;
		}
		LUA->CreateTable();
		int i = 0;
		for (const content_advert::RulesAnswer& a : answers)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(a.address.c_str());
			LUA->SetField(-2, "address");
			LUA->PushBool(a.answered);
			LUA->SetField(-2, "answered");
			LUA->CreateTable();
			int r = 0;
			for (const auto& rule : a.rules)
			{
				LUA->PushNumber(++r);
				LUA->CreateTable();
				LUA->PushNumber(1);
				LUA->PushString(rule.first.c_str(), static_cast<unsigned int>(rule.first.size()));
				LUA->SetTable(-3);
				LUA->PushNumber(2);
				LUA->PushString(rule.second.c_str(), static_cast<unsigned int>(rule.second.size()));
				LUA->SetTable(-3);
				LUA->SetTable(-3);
			}
			LUA->SetField(-2, "rules");
			LUA->SetTable(-3);
		}
		return 1;
	}

	int ContentState(lua_State* L)
	{
		L->luabase->PushString(content_advert::Describe().c_str());
		return 1;
	}

	int PrewarmCancel(lua_State*)
	{
		prewarm::Cancel();
		return 0;
	}

	// --- The console's lines (console_capture.h, U8) -------------------------------
	// ConsoleCaptureStart() -> true | false, reason.
	int ConsoleCaptureStart(lua_State* L)
	{
		std::string why;
		const bool ok = console_capture::Install(why);
		L->luabase->PushBool(ok);
		if (ok)
			return 1;
		L->luabase->PushString(why.c_str());
		return 2;
	}

	// ConsoleRead(afterId, max) -> { {id, t, s, c, x}, ... }, lastId: the lines
	// after `afterId` (the newest `max` when there are more), and the id to pass
	// next time. t: unix ms; s: severity; c: 0xRRGGBB or -1; x: the text.
	int ConsoleRead(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const double after = LUA->IsType(1, Type::Number) ? LUA->GetNumber(1) : 0;
		const double max = LUA->IsType(2, Type::Number) ? LUA->GetNumber(2) : 1000;
		uint64_t next = 1;
		const std::vector<console_capture::Line> lines = console_capture::Read(after > 0 ? static_cast<uint64_t>(after) : 0,
			max < 1 ? 1 : max > 50000 ? 50000 : static_cast<size_t>(max), &next);
		LUA->CreateTable();
		int i = 0;
		for (const console_capture::Line& l : lines)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushNumber(static_cast<double>(l.id));
			LUA->SetField(-2, "id");
			LUA->PushNumber(static_cast<double>(l.timeMs));
			LUA->SetField(-2, "t");
			LUA->PushNumber(l.severity);
			LUA->SetField(-2, "s");
			LUA->PushNumber(l.color == 0xFFFFFFFF ? -1.0 : static_cast<double>(l.color));
			LUA->SetField(-2, "c");
			LUA->PushString(l.text.c_str(), static_cast<unsigned int>(l.text.size()));
			LUA->SetField(-2, "x");
			LUA->SetTable(-3);
		}
		LUA->PushNumber(static_cast<double>(next - 1));
		return 2;
	}

	int ConsoleState(lua_State* L)
	{
		L->luabase->PushString(console_capture::Describe().c_str());
		return 1;
	}

	// The console's saved lists: ConsoleFileRead(kind) -> text, ConsoleFileWrite(kind,
	// text) -> ok, for kind "history" or "pins" only, in
	// %LOCALAPPDATA%\MeowyClientPack\console_<kind>.txt (64 KB at most).
	constexpr size_t kMaxConsoleFile = 64 * 1024;
	const wchar_t* ConsoleFileName(const char* kind)
	{
		if (!kind)
			return nullptr;
		if (std::strcmp(kind, "history") == 0)
			return L"\\console_history.txt";
		if (std::strcmp(kind, "pins") == 0)
			return L"\\console_pins.txt";
		return nullptr;
	}

	int ConsoleFileRead(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const wchar_t* name = ConsoleFileName(LUA->IsType(1, Type::String) ? LUA->GetString(1) : nullptr);
		const std::string text = name ? file_util::ReadSmall(DataDir() + name, kMaxConsoleFile) : std::string();
		LUA->PushString(text.c_str(), static_cast<unsigned int>(text.size()));
		return 1;
	}

	int ConsoleFileWrite(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const wchar_t* name = ConsoleFileName(LUA->IsType(1, Type::String) ? LUA->GetString(1) : nullptr);
		unsigned int size = 0;
		const char* text = LUA->IsType(2, Type::String) ? LUA->GetString(2, &size) : nullptr;
		LUA->PushBool(name && text && size <= kMaxConsoleFile && file_util::WriteAtomic(DataDir() + name, std::string(text, size), file_util::Durability::Relaxed));
		return 1;
	}

	// MaskPaths(text) -> text with absolute paths (which carry the Windows user
	// name) replaced by "<path>": crash_reports.h's masker, for the console's
	// error reports.
	int MaskPathsLua(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		unsigned int size = 0;
		const char* text = LUA->IsType(1, Type::String) ? LUA->GetString(1, &size) : "";
		const std::string masked = crashes::MaskPaths(std::string(text, size));
		LUA->PushString(masked.c_str(), static_cast<unsigned int>(masked.size()));
		return 1;
	}

	// ConsoleSaveLog(text) -> path | nil: the console's lines, paths masked, in
	// %LOCALAPPDATA%\MeowyClientPack\logs\console_YYYY-MM-DD_HH-MM-SS.txt (8 MB at
	// most; the newest 20 kept). The path returned is the file's real one.
	int ConsoleSaveLog(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		unsigned int size = 0;
		const char* text = LUA->IsType(1, Type::String) ? LUA->GetString(1, &size) : nullptr;
		if (!text || size > 8u * 1024 * 1024)
		{
			LUA->PushNil();
			return 1;
		}
		const std::wstring dir = DataDir() + L"\\logs";
		CreateDirectoryW(dir.c_str(), nullptr);
		SYSTEMTIME st;
		GetLocalTime(&st);
		wchar_t name[64];
		swprintf_s(name, L"\\console_%04u-%02u-%02u_%02u-%02u-%02u.txt", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		const std::wstring path = dir + name;
		if (!file_util::WriteAtomic(path, crashes::MaskPaths(std::string(text, size))))
		{
			LUA->PushNil();
			return 1;
		}
		// The newest 20 kept (the names sort by time).
		std::vector<std::wstring> logs;
		WIN32_FIND_DATAW fd;
		HANDLE h = FindFirstFileW((dir + L"\\console_*.txt").c_str(), &fd);
		if (h != INVALID_HANDLE_VALUE)
		{
			do logs.push_back(fd.cFileName); while (FindNextFileW(h, &fd));
			FindClose(h);
		}
		std::sort(logs.begin(), logs.end());
		for (size_t i = 0; i + 20 < logs.size(); ++i)
			DeleteFileW((dir + L"\\" + logs[i]).c_str());
		// The file's own path, unmasked: it goes to the player's clipboard and the
		// console's note (menu Lua only), never off this PC. Masked, it was all "<path>".
		const int n = WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, nullptr, 0, nullptr, nullptr);
		std::string utf8(n > 0 ? n - 1 : 0, '\0');
		if (n > 1)
			WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, &utf8[0], n, nullptr, nullptr);
		LUA->PushString(utf8.c_str(), static_cast<unsigned int>(utf8.size()));
		return 1;
	}

	// ConsoleRun(line) -> ok: the line run as if typed into the console (the
	// player's own line, from the pack's console window).
	int ConsoleRun(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* line = LUA->IsType(1, Type::String) ? LUA->GetString(1) : nullptr;
		LUA->PushBool(console_capture::RunLine(line));
		return 1;
	}

	// --- Server lists from Steam (server_query.h, U6 N1) ----------------------------
	// ServerQueryStart("internet"|"friends", key1, value1, key2, value2, ...) ->
	// id | nil, reason. The filters are Steam's master-server keys (checked).
	int ServerQueryStart(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* list = LUA->IsType(1, Type::String) ? LUA->GetString(1) : "";
		server_query::Filters filters;
		const int top = LUA->Top();
		for (int i = 2; i + 1 <= top && filters.size() < 17; i += 2)
		{
			if (!LUA->IsType(i, Type::String) || !LUA->IsType(i + 1, Type::String))
				break;
			filters.emplace_back(LUA->GetString(i), LUA->GetString(i + 1));
		}
		std::string why = "unknown list";
		const bool friends = std::strcmp(list, "friends") == 0;
		const int id = (friends || std::strcmp(list, "internet") == 0)
			? server_query::Start(friends ? server_query::List::Friends : server_query::List::Internet, filters, why)
			: 0;
		if (id)
		{
			LUA->PushNumber(id);
			return 1;
		}
		LUA->PushNil();
		LUA->PushString(why.c_str());
		return 2;
	}

	// ServerQueryTake(id) -> { {address, name, map, gamedir, desc, tags, ping,
	// players, max, bots, pass, secure, anon, lastplayed, version}, ... },
	// finished, failed. version is the network version (the tags' ver: is the build).
	// Server text is the server's own: shown as text only.
	int ServerQueryTake(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const int id = LUA->IsType(1, Type::Number) ? static_cast<int>(LUA->GetNumber(1)) : 0;
		bool finished = true;
		int failed = 0;
		const std::vector<server_query::Server> servers = server_query::Take(id, &finished, &failed);
		LUA->CreateTable();
		int i = 0;
		for (const server_query::Server& s : servers)
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			const auto str = [&](const char* k, const std::string& v) {
				LUA->PushString(v.c_str(), static_cast<unsigned int>(v.size()));
				LUA->SetField(-2, k);
			};
			const auto num = [&](const char* k, double v) { LUA->PushNumber(v); LUA->SetField(-2, k); };
			str("address", s.address);
			str("name", s.name);
			str("map", s.map);
			str("gamedir", s.gameDir);
			str("desc", s.description);
			str("tags", s.tags);
			num("ping", s.ping);
			num("players", s.players);
			num("max", s.maxPlayers);
			num("bots", s.bots);
			LUA->PushBool(s.password);
			LUA->SetField(-2, "pass");
			LUA->PushBool(s.secure);
			LUA->SetField(-2, "secure");
			LUA->PushBool(s.anonymous);
			LUA->SetField(-2, "anon");
			num("lastplayed", s.lastPlayed);
			num("version", s.version);
			LUA->SetTable(-3);
		}
		LUA->PushBool(finished);
		LUA->PushNumber(failed);
		return 3;
	}

	int ServerQueryCancel(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		if (LUA->IsType(1, Type::Number))
			server_query::Cancel(static_cast<int>(LUA->GetNumber(1)));
		return 0;
	}

	int ServerQueryState(lua_State* L)
	{
		L->luabase->PushString(server_query::Describe().c_str());
		return 1;
	}

	// --- Meowy's server index (server_index.h, MR3) ---------------------------------
	// ServerIndexFetch() -> true when a fetch started (false: one is running).
	int ServerIndexFetch(lua_State* L)
	{
		L->luabase->PushBool(server_index::Fetch());
		return 1;
	}

	// ServerIndexTake() -> nil while nothing finished; else status ("ok", "same",
	// "error: ..."), body (JSON for "ok", else ""), geo ("lat,lon" or ""), seconds.
	// The body is the backend's; menu_page.lua checks every row it uses.
	int ServerIndexTake(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		server_index::Result r = server_index::Take();
		if (!r.ready)
		{
			LUA->PushNil();
			return 1;
		}
		LUA->PushString(r.status.c_str(), static_cast<unsigned int>(r.status.size()));
		LUA->PushString(r.body.c_str(), static_cast<unsigned int>(r.body.size()));
		LUA->PushString(r.geo.c_str(), static_cast<unsigned int>(r.geo.size()));
		LUA->PushNumber(r.seconds);
		return 4;
	}

	// ServerHistoryFetch() -> true when a fetch of the player-count history
	// started; ServerHistoryTake() -> nil while nothing finished, else status
	// ("ok", "same", "error: ...") and the body (text for "ok", else "").
	// menu_page.lua checks every line (BrowseLogic.parseHistory).
	int ServerHistoryFetch(lua_State* L)
	{
		L->luabase->PushBool(server_index::FetchHistory());
		return 1;
	}

	int ServerHistoryTake(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		server_index::Result r = server_index::TakeHistory();
		if (!r.ready)
		{
			LUA->PushNil();
			return 1;
		}
		LUA->PushString(r.status.c_str(), static_cast<unsigned int>(r.status.size()));
		LUA->PushString(r.body.c_str(), static_cast<unsigned int>(r.body.size()));
		return 2;
	}

	// MapSearchFetch(name) -> true when a search for the map's Workshop item
	// started (false: a bad name, or one is running); MapSearchTake() -> nil
	// while nothing finished, else status ("ok", "error: ...") and the body
	// (JSON for "ok", else ""). The caller checks every item it uses.
	int MapSearchFetch(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* name = LUA->IsType(1, Type::String) ? LUA->GetString(1) : nullptr;
		LUA->PushBool(name && server_index::FetchMap(name));
		return 1;
	}

	int MapSearchTake(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		server_index::Result r = server_index::TakeMap();
		if (!r.ready)
		{
			LUA->PushNil();
			return 1;
		}
		LUA->PushString(r.status.c_str(), static_cast<unsigned int>(r.status.size()));
		LUA->PushString(r.body.c_str(), static_cast<unsigned int>(r.body.size()));
		return 2;
	}

	// ContentSharedFetch(address) -> true when a fetch of a server's shared
	// Workshop list started (false: not an a.b.c.d:port, or one is running);
	// ContentSharedTake() -> nil while nothing finished, else status and body.
	int ContentSharedFetch(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* address = LUA->IsType(1, Type::String) ? LUA->GetString(1) : nullptr;
		LUA->PushBool(address && server_index::FetchShared(address));
		return 1;
	}

	int ContentSharedTake(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		server_index::Result r = server_index::TakeShared();
		if (!r.ready)
		{
			LUA->PushNil();
			return 1;
		}
		LUA->PushString(r.status.c_str(), static_cast<unsigned int>(r.status.size()));
		LUA->PushString(r.body.c_str(), static_cast<unsigned int>(r.body.size()));
		return 2;
	}

	// SteamWorkshopLog() -> nil when Steam's workshop_log.txt can't be read;
	// else broken (since Steam last started it skipped GMod's non-legacy
	// Workshop items: restarting Steam fixes it), how many it skipped, and the
	// last skip's time ("2026-12-04 07:32:01" or ""). steam_health.h.
	int SteamWorkshopLog(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const steam_health::WorkshopLog r = steam_health::ReadWorkshopLog();
		if (!r.found)
		{
			LUA->PushNil();
			return 1;
		}
		LUA->PushBool(r.broken);
		LUA->PushNumber(r.skipped);
		LUA->PushString(r.last.c_str(), static_cast<unsigned int>(r.last.size()));
		return 3;
	}

	int ServerIndexState(lua_State* L)
	{
		L->luabase->PushString(server_index::Describe().c_str());
		return 1;
	}

	// PingMemoryLoad() -> the ping memory's JSON, or "" (server_index.h: kept out
	// of garrysmod/data and the game's cookies, which any server's Lua can read).
	int PingMemoryLoad(lua_State* L)
	{
		const std::string json = server_index::LoadPings(DataDir());
		L->luabase->PushString(json.c_str(), static_cast<unsigned int>(json.size()));
		return 1;
	}

	// PingMemorySave(json) -> true | false
	int PingMemorySave(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->PushBool(LUA->IsType(1, Type::String) && server_index::SavePings(DataDir(), LUA->GetString(1)));
		return 1;
	}

	// --- Parties (party_steam.h, MR3) --------------------------------------------------
	// SteamIDs go to and from Lua as decimal strings (a Lua number can't hold them).
	uint64_t SteamIdArg(ILuaBase* LUA, int i)
	{
		if (!LUA->IsType(i, Type::String))
			return 0;
		const char* s = LUA->GetString(i);
		if (!s || !*s || std::strlen(s) > 20)
			return 0;
		for (const char* p = s; *p; ++p)
			if (*p < '0' || *p > '9')
				return 0;
		return std::strtoull(s, nullptr, 10);
	}

	void PushId(ILuaBase* LUA, uint64_t id)
	{
		const std::string s = std::to_string(id);
		LUA->PushString(s.c_str(), static_cast<unsigned int>(s.size()));
	}

	// PartyAvailable() -> true | false, why
	int PartyAvailable(lua_State* L)
	{
		const std::string why = party_steam::Unavailable();
		L->luabase->PushBool(why.empty());
		L->luabase->PushString(why.c_str());
		return 2;
	}

	int PartyStart(lua_State*)
	{
		party_steam::Start();
		return 0;
	}

	int PartyCreate(lua_State* L)
	{
		L->luabase->PushBool(party_steam::Create(8));
		return 1;
	}

	// PartyJoin(lobbyId) -> true | false (only a lobby's SteamID)
	int PartyJoin(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const uint64_t lobby = LUA->IsType(1, Type::String) ? party_steam::detail::ParseLobbyId(LUA->GetString(1)) : 0;
		LUA->PushBool(lobby && party_steam::Join(lobby));
		return 1;
	}

	int PartyLeave(lua_State*)
	{
		party_steam::Leave();
		return 0;
	}

	int PartyInviteDialog(lua_State* L)
	{
		L->luabase->PushBool(party_steam::OpenInviteDialog());
		return 1;
	}

	// PartyInvite(friendId) -> true | false
	int PartyInvite(lua_State* L)
	{
		L->luabase->PushBool(party_steam::Invite(SteamIdArg(L->luabase, 1)));
		return 1;
	}

	// PartyInviteToServer(friendId, "a.b.c.d:port") -> true | false: the stock
	// "join game" invite, for a friend without the pack.
	int PartyInviteToServer(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* address = LUA->IsType(2, Type::String) ? LUA->GetString(2) : "";
		LUA->PushBool(party_steam::InviteToServer(SteamIdArg(LUA, 1), address));
		return 1;
	}

	// PartySet("lobby" | "member" | "presence", key, value) -> true | false.
	// Only the keys the party uses: lobby srv, srvname, go; member at, atname,
	// pack; presence steam_player_group, steam_player_group_size, meowy_pack.
	int PartySet(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const char* kind = LUA->IsType(1, Type::String) ? LUA->GetString(1) : "";
		const char* key = LUA->IsType(2, Type::String) ? LUA->GetString(2) : "";
		const std::string value = LUA->IsType(3, Type::String) ? LUA->GetString(3) : "";
		const auto is = [&](const char* a) { return std::strcmp(key, a) == 0; };
		bool ok = false;
		if (std::strcmp(kind, "lobby") == 0 && (is("srv") || is("srvname") || is("go")))
			ok = party_steam::SetLobbyData(key, value);
		else if (std::strcmp(kind, "member") == 0 && (is("at") || is("atname") || is("pack")))
			ok = party_steam::SetMemberData(key, value);
		else if (std::strcmp(kind, "presence") == 0 && (is("steam_player_group") || is("steam_player_group_size") || is("meowy_pack")))
			ok = party_steam::SetPresence(key, value);
		LUA->PushBool(ok);
		return 1;
	}

	// PartyState() -> nil (no party) or { lobby, owner, self, srv, srvname, go,
	// members = { { id, name, at, atname, pack }, ... } }. Names and data are
	// other people's: shown as text only.
	int PartyState(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const party_steam::State s = party_steam::Read();
		if (!s.lobby)
		{
			LUA->PushNil();
			return 1;
		}
		const auto str = [&](const char* k, const std::string& v) {
			LUA->PushString(v.c_str(), static_cast<unsigned int>(v.size()));
			LUA->SetField(-2, k);
		};
		const auto id = [&](const char* k, uint64_t v) { PushId(LUA, v); LUA->SetField(-2, k); };
		LUA->CreateTable();
		id("lobby", s.lobby);
		id("owner", s.owner);
		id("self", s.self);
		str("srv", s.srv);
		str("srvname", s.srvName);
		str("go", s.go);
		LUA->CreateTable();
		int n = 0;
		for (const party_steam::Member& m : s.members)
		{
			LUA->PushNumber(++n);
			LUA->CreateTable();
			id("id", m.id);
			str("name", m.name);
			str("at", m.at);
			str("atname", m.atName);
			str("pack", m.pack);
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "members");
		return 1;
	}

	// PartyPoll() -> { "created" | "joined" | "failed: ..." | "invite <lobby id>", ... }
	int PartyPoll(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const std::vector<std::string> events = party_steam::Poll();
		LUA->CreateTable();
		int n = 0;
		for (const std::string& e : events)
		{
			LUA->PushNumber(++n);
			LUA->PushString(e.c_str(), static_cast<unsigned int>(e.size()));
			LUA->SetTable(-3);
		}
		return 1;
	}

	// PartyFriends() -> { { id, name, ingmod, pack, at }, ... }: Steam friends
	// playing Garry's Mod (and whether their pack says so), at most 200. `at` is
	// the server Steam says they're on ("a.b.c.d:port"), absent when it doesn't.
	int PartyFriends(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const std::vector<party_steam::Friend> friends = party_steam::Friends(200);
		LUA->CreateTable();
		int n = 0;
		for (const party_steam::Friend& f : friends)
		{
			LUA->PushNumber(++n);
			LUA->CreateTable();
			PushId(LUA, f.id);
			LUA->SetField(-2, "id");
			LUA->PushString(f.name.c_str(), static_cast<unsigned int>(f.name.size()));
			LUA->SetField(-2, "name");
			LUA->PushBool(f.inGmod);
			LUA->SetField(-2, "ingmod");
			LUA->PushBool(f.hasPack);
			LUA->SetField(-2, "pack");
			if (!f.address.empty())
			{
				LUA->PushString(f.address.c_str());
				LUA->SetField(-2, "at");
			}
			LUA->SetTable(-3);
		}
		return 1;
	}

	int PartyStatus(lua_State* L)
	{
		L->luabase->PushString(party_steam::Describe().c_str());
		return 1;
	}

	int PrewarmState(lua_State* L)
	{
		L->luabase->PushString(prewarm::Describe().c_str());
		return 1;
	}

	// meowy.PakCache(on) -> true | false, reason (pak_cache.h). On while a join
	// loads (patched in on the first); off empties it.
	int PakCache(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const bool on = LUA->GetBool(1);
		if (on)
		{
			std::string why;
			if (!pak_cache::Install(why))
			{
				LUA->PushBool(false);
				LUA->PushString(why.c_str());
				return 2;
			}
		}
		pak_cache::SetActive(on);
		LUA->PushBool(true);
		return 1;
	}

	int PakCacheState(lua_State* L)
	{
		L->luabase->PushString(pak_cache::Describe().c_str());
		return 1;
	}

	// --- The signed policy: Meowy Network's kill switch (policy.h) -------------------
	std::wstring PolicyDir() { return DataDir() + L"\\state"; }

	// Whether this version may run under the policy kept (or the default: all on).
	bool PolicyAllows()
	{
		return policy::VersionAllowed(policy::Effective(), VERSION);
	}

	// The line printed when it may not.
	std::string PolicyOffLine()
	{
		const policy::Policy p = policy::Effective();
		std::string s = std::string("[Meowy Client Pack] ") + VERSION + (p.packEnabled ? " has been paused by Meowy Network" : " is switched off by Meowy Network")
			+ " (policy " + std::to_string(p.seq) + "); the game runs as it would without it";
		if (!p.notice.empty())
			s += ": " + p.notice;
		return s;
	}

	// --- The signed updater (updater.h) ------------------------------------------------
	// The start-up stub's version (meowy_stub_version; 0 for a stub from before updates).
	int StubVersion()
	{
		HMODULE stub = GetModuleHandleW(sizeof(void*) == 8 ? L"gmsv_meowy_boot_win64.dll" : L"gmsv_meowy_boot_win32.dll");
		using Fn = int (*)();
		Fn f = stub ? reinterpret_cast<Fn>(GetProcAddress(stub, "meowy_stub_version")) : nullptr;
		return f ? f() : 0;
	}

	// meowy.UpdaterStart(): check for signed updates (meowy_updates on).
	int UpdaterStart(lua_State*)
	{
		updater::Start(DataDir(), VERSION, StubVersion());
		return 0;
	}

	int UpdaterState(lua_State* L)
	{
		L->luabase->PushString(updater::Describe().c_str());
		return 1;
	}

	// meowy.UpdaterReady() -> the version staged this session, once; else nil.
	int UpdaterReady(lua_State* L)
	{
		const std::string v = updater::TakeReadyNotice();
		if (v.empty())
			L->luabase->PushNil();
		else
			L->luabase->PushString(v.c_str());
		return 1;
	}

	// meowy.PolicyState() -> { seq, allowed, pack_enabled, off = { setting names },
	// off_build = { "<game build> <setting name>" }, notice, describe }.
	int PolicyState(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		const policy::Policy p = policy::Effective();
		LUA->CreateTable();
		LUA->PushNumber(static_cast<double>(p.seq));
		LUA->SetField(-2, "seq");
		LUA->PushBool(policy::VersionAllowed(p, VERSION));
		LUA->SetField(-2, "allowed");
		LUA->PushBool(p.packEnabled);
		LUA->SetField(-2, "pack_enabled");
		LUA->CreateTable();
		double i = 0;
		for (const std::string& name : p.off)
		{
			LUA->PushNumber(++i);
			LUA->PushString(name.c_str());
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "off");
		LUA->CreateTable();
		i = 0;
		for (const std::string& line : p.offBuild)
		{
			LUA->PushNumber(++i);
			LUA->PushString(line.c_str());
			LUA->SetTable(-3);
		}
		LUA->SetField(-2, "off_build");
		LUA->PushString(p.notice.c_str());
		LUA->SetField(-2, "notice");
		LUA->PushString(policy::Describe().c_str());
		LUA->SetField(-2, "describe");
		return 1;
	}

	void PrintLine(ILuaBase* LUA, const std::string& line)
	{
		LUA->PushSpecial(SPECIAL_GLOB);
		LUA->GetField(-1, "print");
		if (LUA->IsType(-1, Type::Function))
		{
			LUA->PushString(line.c_str());
			LUA->Call(1, 0);
		}
		else
		{
			LUA->Pop();
		}
		LUA->Pop();
	}

	// --- Copies of config.cfg (config_backup.h), menu only ---------------------------
	std::wstring ConfigBackupDir() { return DataDir() + L"\\config_backups"; }

	// meowy.ConfigBackup() -> true, "copied" | "unchanged"; or false, why. Once per start.
	int ConfigBackup(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		SYSTEMTIME t;
		GetLocalTime(&t);
		char stamp[32];
		std::snprintf(stamp, sizeof stamp, "%04u%02u%02u-%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
		std::string result;
		const bool ok = config_backup::Backup(GarrysModDir() + L"\\cfg\\config.cfg", ConfigBackupDir(), stamp, result);
		LUA->PushBool(ok);
		LUA->PushString(result.c_str());
		return 2;
	}

	// meowy.ConfigBackups() -> { { name, when, size } }, newest first.
	int ConfigBackups(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		LUA->CreateTable();
		double i = 0;
		for (const config_backup::Entry& e : config_backup::List(ConfigBackupDir()))
		{
			LUA->PushNumber(++i);
			LUA->CreateTable();
			LUA->PushString(e.name.c_str());
			LUA->SetField(-2, "name");
			LUA->PushString(e.when.c_str());
			LUA->SetField(-2, "when");
			LUA->PushNumber(static_cast<double>(e.size));
			LUA->SetField(-2, "size");
			LUA->SetTable(-3);
		}
		return 1;
	}

	// meowy.ConfigRestore(name) -> true, "meowy_restore.cfg" (for exec); or false, why.
	int ConfigRestore(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::string why;
		const bool ok = config_backup::Restore(ConfigBackupDir(), LUA->CheckString(1), GarrysModDir() + L"\\cfg", why);
		LUA->PushBool(ok);
		LUA->PushString(why.c_str());
		return 2;
	}

	// meowy.ConfigRestoreDone() -> ok: meowy_restore.cfg removed from the game's
	// cfg folder (the exec has run, or it was left behind); true when it's gone.
	int ConfigRestoreDone(lua_State* L)
	{
		L->luabase->PushBool(config_backup::RemoveRestore(GarrysModDir() + L"\\cfg"));
		return 1;
	}

	// LastServerMark(name) -> ok: the player is in the game on a server now; kept
	// for the main menu's "Continue" when it's ours or a public one (the engine's
	// address, read here; the name is the server's, only ever shown as text).
	int LastServerMark(lua_State* L)
	{
		ILuaBase* LUA = L->luabase;
		std::string address;
		const server_gate::Result r = server_gate::Check(&address);
		const bool ok = (r == server_gate::Result::Allowed || r == server_gate::Result::OtherServer) && RejoinableAddress(address);
		if (ok)
			resilience::MarkLastServer(DataDir(), address, LUA->IsType(1, Type::String) ? LUA->GetString(1) : "");
		LUA->PushBool(ok);
		return 1;
	}

	// LastServer() -> address, name, unix time; or nil.
	int LastServer(lua_State* L)
	{
		std::string name;
		long long since = 0;
		const std::string address = resilience::LastServer(DataDir(), &name, &since);
		if (address.empty() || !RejoinableAddress(address))
		{
			L->luabase->PushNil();
			return 1;
		}
		L->luabase->PushString(address.c_str());
		L->luabase->PushString(name.c_str());
		L->luabase->PushNumber(static_cast<double>(since));
		return 3;
	}

	int LastServerForget(lua_State*)
	{
		resilience::ForgetLastServer(DataDir());
		return 0;
	}

	// src/lua/resilience_logic.lua, doctor_logic.lua, doctor.lua and
	// resilience.lua (meowy.rc), as one chunk: the rules become the locals
	// `Logic` and `Doctor`, and doctor.lua's `DoctorUI` is a tab of
	// resilience.lua's settings window.
	std::string ResourceText(int id)
	{
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&ResourceText), &self);
		HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
		HGLOBAL data = res ? LoadResource(self, res) : nullptr;
		const char* p = data ? static_cast<const char*>(LockResource(data)) : nullptr;
		DWORD size = res ? SizeofResource(self, res) : 0;
		return p && size ? std::string(p, size) : std::string();
	}

	std::string ResilienceChunk()
	{
		std::string ui = ResourceText(IDR_UI_LUA);   // the menu UI kit, as the local `UI`
		std::string logic = ResourceText(IDR_RESILIENCE_LOGIC_LUA);
		std::string glue = ResourceText(IDR_RESILIENCE_LUA);
		if (ui.empty() || logic.empty() || glue.empty())
			return std::string();
		// The PC doctor (doctor_logic.lua as the local `Doctor`, then doctor.lua,
		// whose local `DoctorUI` becomes a tab of resilience.lua's settings window).
		std::string doctorLogic = ResourceText(IDR_DOCTOR_LOGIC_LUA);
		std::string doctorGlue = ResourceText(IDR_DOCTOR_LUA);
		std::string doctor;
		if (!doctorLogic.empty() && !doctorGlue.empty())
			doctor = "local Doctor = (function()\n" + doctorLogic + "\nend)()\n" + doctorGlue + "\n";
		// The main menu's Home card (home_logic.lua as `Home`, given `Logic`; then
		// home.lua in a function of its own, which sees resilience.lua's locals).
		std::string homeLogic = ResourceText(IDR_HOME_LOGIC_LUA);
		std::string homeGlue = ResourceText(IDR_HOME_LUA);
		// The content platform's rules (content_logic.lua as `Content`), which
		// home.lua uses to prepare a server's Workshop items before a join.
		std::string contentLogic = ResourceText(IDR_CONTENT_LOGIC_LUA);
		std::string home;
		if (!homeLogic.empty() && !homeGlue.empty() && !contentLogic.empty())
		{
			home = "\nlocal Home = (function(...)\n" + homeLogic + "\nend)(Logic);\n"
				"local Content = (function()\n" + contentLogic + "\nend)();\n"
				"(function()\n" + homeGlue + "\nend)();\n";
			// Our own main menu page (preview, menu_page.lua), in a function of its own too,
			// with Find servers' index rules (browse_logic.lua) as its local `BrowseLogic`.
			std::string menuPage = ResourceText(IDR_MENU_PAGE_LUA);
			std::string browseLogic = ResourceText(IDR_BROWSE_LOGIC_LUA);
			if (!menuPage.empty() && !browseLogic.empty())
				home += "(function()\nlocal BrowseLogic = (function()\n" + browseLogic + "\nend)()\n" + menuPage + "\nend)()\n";
			// Parties (party_logic.lua as `PartyLogic`, then party.lua), after the menu
			// page, whose handlers call it. The leading ";": after "end)()" a "(" would call its result.
			std::string partyLogic = ResourceText(IDR_PARTY_LOGIC_LUA);
			std::string party = ResourceText(IDR_PARTY_LUA);
			if (!partyLogic.empty() && !party.empty())
				home += ";(function()\nlocal PartyLogic = (function()\n" + partyLogic + "\nend)()\n" + party + "\nend)()\n";
		}
		// The Meowy console (console_logic.lua as `ConsoleLogic`, then console.lua),
		// in a function of its own that sees resilience.lua's locals.
		std::string consoleLogic = ResourceText(IDR_CONSOLE_LOGIC_LUA);
		std::string consoleGlue = ResourceText(IDR_CONSOLE_LUA);
		if (!consoleLogic.empty() && !consoleGlue.empty())
			// The leading ";": after "end)()" a "(" would call its result.
			home += ";(function()\nlocal ConsoleLogic = (function()\n" + consoleLogic + "\nend)()\n" + consoleGlue + "\nend)()\n";
		// The settings guard (settings_guard_logic.lua as `SettingsGuard`, then
		// settings_guard.lua), likewise.
		std::string guardLogic = ResourceText(IDR_SETTINGS_GUARD_LOGIC_LUA);
		std::string guardGlue = ResourceText(IDR_SETTINGS_GUARD_LUA);
		if (!guardLogic.empty() && !guardGlue.empty())
			home += ";(function()\nlocal SettingsGuard = (function()\n" + guardLogic + "\nend)()\n" + guardGlue + "\nend)()\n";
		// Multicore rendering on by default, with its crash guard
		// (multicore_logic.lua as `MulticoreLogic`, then multicore.lua), likewise.
		std::string multicoreLogic = ResourceText(IDR_MULTICORE_LOGIC_LUA);
		std::string multicoreGlue = ResourceText(IDR_MULTICORE_LUA);
		if (!multicoreLogic.empty() && !multicoreGlue.empty())
			home += ";(function()\nlocal MulticoreLogic = (function()\n" + multicoreLogic + "\nend)()\n" + multicoreGlue + "\nend)()\n";
		// The crash explainer (crash_logic.lua as `CrashLogic`, then crash.lua), likewise.
		std::string crashLogic = ResourceText(IDR_CRASH_LOGIC_LUA);
		std::string crashGlue = ResourceText(IDR_CRASH_LUA);
		if (!crashLogic.empty() && !crashGlue.empty())
			home += ";(function()\nlocal CrashLogic = (function()\n" + crashLogic + "\nend)()\n" + crashGlue + "\nend)()\n";
		return "local UI = (function()\n" + ui + "\nend)()\n"
			"local Logic = (function()\n" + logic + "\nend)()\n" + doctor + glue + home;
	}

	// MenuShellJs() -> the Meowy home screen's script, which menu_page.lua puts
	// into the stock menu page: Find servers (src/menu/browser.js) first, then
	// the home (src/menu/shell.js), which builds it in; "" if missing.
	int MenuShellJs(lua_State* L)
	{
		const std::string shell = ResourceText(IDR_MENU_SHELL_JS);
		const std::string js = shell.empty() ? shell : ResourceText(IDR_MENU_BROWSER_JS) + "\n" + shell;
		L->luabase->PushString(js.c_str(), static_cast<unsigned int>(js.size()));
		return 1;
	}
#endif

	// Runs in the menu state. Honest server list: counts in the server browser
	// checked before they're believed. GMod's browser shows players minus bots
	// and ranks servers by it, so a server that reports clients that aren't
	// there (a rewritten query reply, hidden bots, idle boost accounts) jumps
	// the list. This wraps serverlist.Query: each listed server's player list
	// is sampled twice GAP seconds apart and compared with its advertised count,
	// the backend's verdicts (crawler + other players' reports) are applied, and
	// a flagged server shows its real count with a tag and is ranked by it.
	// The rules match the backend's serverRep/score.js; keep them in step.
	// While the player is on someone else's server, the game's own `status`
	// list (SteamIDs, bots) is reported once per server so the backend can
	// spot boost accounts; meowy_serverlist_reports 0 turns that off.
	const char* const kServerListLua = R"lua(
local meowy = meowy
local enabled = meowy.Setting("meowy_honest_serverlist", "1",
	"Meowy Client Pack: check player counts in the server list (0 = off)")
local reports = meowy.Setting("meowy_serverlist_reports", "1",
	"Meowy Client Pack: tell Meowy Network who was really on other servers you join, to catch fake counts (0 = off)")

local MIN_PLAYERS, GAP, MIN_FAKE, MIN_SHARE, DUPE_TOLERANCE = 10, 45, 5, 0.2, 15
local MAX_CHECKS, PARALLEL, LIST_TIMEOUT, RECHECK = 60, 4, 10, 600 -- the query itself gives up within ~8 s

local rep = {}       -- address -> verdict from the backend
local afk = {}       -- address -> { share, judged, minutes }: the observer saw most of them idle
local mine = {}      -- address -> verdict from this PC's checks (.at = SysTime)
local seen = {}      -- address -> { players, bots, type }
local tagged = {}    -- type .. address -> true once the browser shows a tag
local samples = {}   -- address -> { at = SysTime, list = { {name, time} } }
local waiting = {}   -- address -> { done, deadline }: player lists asked for
local declared = {}  -- address -> the count the last reply's header claimed
local repAt = -1e9

-- The menu state has no timer library: a small one, run from Think.
local later = {}
local function after(seconds, fn) later[#later + 1] = { at = SysTime() + seconds, fn = fn } end
hook.Add("Think", "MeowyClientPack.ServerListTimers", function()
	if #later == 0 then return end
	local now, due = SysTime(), {}
	for i = #later, 1, -1 do
		if later[i].at <= now then due[#due + 1] = later[i].fn table.remove(later, i) end
	end
	-- Each on its own: one that fails mustn't drop the rest (a check left
	-- pending for the session, a status capture never ended).
	for _, fn in ipairs(due) do
		local ok, err = pcall(fn)
		if not ok then ErrorNoHalt("[Meowy Client Pack] server list: " .. tostring(err) .. "\n") end
	end
end)

-- Players' reports (who was really connected) beat everything; then this PC's
-- own fresh check; the crawler's verdict only for servers not checked here.
-- A clean check here doesn't hide what the observer learned by joining: that
-- it saw nothing fake (verified) or that the server refused it (unverified).
local function verdictOf(address)
	local r = rep[address]
	if r and r.source == "players" then return r end
	local m = mine[address]
	if m and SysTime() - m.at < RECHECK then
		if m.verdict ~= "ok" then return m end
		if r and r.source == "observer" and (r.verdict == "verified" or r.verdict == "unverified" or r.verdict == "suspicious" or r.verdict == "checked") then return r end
		return nil
	end
	return r
end

local function tagFor(v)
	if v.verdict == "fake" then return "[FAKE - " .. tostring(v.real) .. " real] " end
	if v.verdict == "verified" then return "[VERIFIED] " end -- the observer saw most of the listed players active
	if v.verdict == "suspicious" then return "[SUSPICIOUS] " end -- signs of padding, not enough for fake
	-- "checked" has no tag: visited, nothing wrong found, count not confirmed (its "Why?" says so).
	if v.verdict == "unverified" then
		-- A hidden list is a fact, not an accusation: big servers block the query against floods.
		-- Neither is a server that refuses the observer ("blocks automated checks": VPN/hosting blocks).
		local why = istable(v.reasons) and tostring(v.reasons[1] or "") or ""
		return why:find("hidden", 1, true) and "[LIST HIDDEN] " or "[UNVERIFIED] "
	end
end

-- Unverified servers (either kind) sit a little lower than otherwise-equal
-- ones, never hidden: added to the browser's rank, where lower is better.
local UNVERIFIED_RANK = 40
local function rankPenalty(v)
	return v and (v.verdict == "unverified" or v.verdict == "suspicious") and UNVERIFIED_RANK or 0
end

-- Separate from the verdicts: plenty of honest DarkRP servers are mostly AFK,
-- and players may want to know. Only from a visit that judged 10+ players.
local AFK_MIN_SHARE, AFK_MIN_JUDGED = 0.5, 10
local function afkTag(address)
	local a = afk[address]
	local share, judged = istable(a) and tonumber(a.share), istable(a) and tonumber(a.judged)
	if not share or not judged or share < AFK_MIN_SHARE or share > 1 or judged < AFK_MIN_JUDGED then return "" end
	return string.format("[~%d%% AFK] ", math.floor(share * 20 + 0.5) * 5)
end

-- The tag a listed server gets (verdict first, then the AFK share), or nil.
local function tagOf(address)
	local v = verdictOf(address)   -- our own server too: it gets no pass
	local tag = (v and tagFor(v) or "") .. afkTag(address)
	if tag == "" then return nil end
	return tag, v
end

-- The page's helpers, sent once per page (markHelpers). MeowyMarkMany takes a
-- frame's marks ([address, real, tag, penalty]) and rank moves ([address,
-- penalty]) together: one map from address to the listed servers, every
-- change applied through it, one redraw. (One call per server used to walk
-- every list and redraw the page each time.)
local MARK_JS = [=[
if (!window.MeowyMarkMany) {
window.MeowyMark = function (s, gm, real, tag, penalty) {
	if (s.meowyTag) return false;
	s.meowyTag = tag; s.name = tag + s.name;
	if (real >= 0 && real < s.players) {
		var d = s.players - real; s.players = real;
		gm.num_players -= d; if (!s.isAnon) gm.sort_players -= d; gm.order = gm.sort_players;
		s.recommended = CalculateRank(s);
	}
	if (penalty > 0 && !s.meowyRankAdj) { s.meowyRankAdj = true; s.recommended += penalty; }
	return true;
};
window.MeowyRank = function (s, penalty) {
	if (s.meowyRankAdj) return false;
	s.meowyRankAdj = true; s.recommended += penalty;
	return true;
};
window.MeowyMarkMany = function (marks, ranks) {
	var byAddress = {}, changed = false, j, n, at;
	for (var t in ServerTypes) { var g = ServerTypes[t].gamemodes;
	for (var k in g) { var gm = g[k];
	for (var i = 0; i < gm.servers.length; i++) { var s = gm.servers[i];
		(byAddress[s.address] = byAddress[s.address] || []).push([s, gm]);
	} } }
	for (j = 0; j < marks.length; j++) { at = byAddress[marks[j][0]] || [];
		for (n = 0; n < at.length; n++) if (MeowyMark(at[n][0], at[n][1], marks[j][1], marks[j][2], marks[j][3])) changed = true; }
	for (j = 0; j < ranks.length; j++) { at = byAddress[ranks[j][0]] || [];
		for (n = 0; n < at.length; n++) if (MeowyRank(at[n][0], ranks[j][1])) changed = true; }
	if (changed) UpdateDigest(RootScope, 50);
};
}
]=]

-- Marks and rank moves wait here and go to the page together, once a frame
-- (flushMarks, from the ServerList Think).
local markQueue, rankQueue = {}, {}
local markHtml, markDefined   -- the page panel last seen; whether its page has the helpers

-- The helpers when the page doesn't have them yet: a new menu panel, or a
-- page that has loaded anew (the game starting, a language change), which
-- OnDocumentReady says. Without a panel to watch they go every time (the
-- page keeps its first copy).
local function markHelpers()
	local html = IsValid(pnlMainMenu) and pnlMainMenu.HTML or nil
	if html ~= markHtml then
		markHtml, markDefined = html, false
		if IsValid(html) then
			local ready = html.OnDocumentReady
			html.OnDocumentReady = function(self, ...)
				markDefined = false
				if ready then return ready(self, ...) end
			end
		end
	end
	if markDefined then return "" end
	markDefined = IsValid(html)
	return MARK_JS
end

local function jsonList(list) return #list > 0 and util.TableToJSON(list) or "[]" end

local function flushMarks()
	if #markQueue == 0 and #rankQueue == 0 then return end
	local marks, ranks = markQueue, rankQueue
	markQueue, rankQueue = {}, {}
	if not pnlMainMenu then return end
	-- Guarded: a flush between a page starting to load and its OnDocumentReady
	-- reaches a page without the helpers. Its lists are empty until the next
	-- serverlist.Query, which clears tagged[] and marks them again.
	pnlMainMenu:Call(markHelpers() .. "if (window.MeowyMarkMany) MeowyMarkMany(" .. jsonList(marks) .. ", " .. jsonList(ranks) .. ");")
end

-- For servers tagged as they arrived: the browser adds a server to its list
-- only after the callback returns, so the rank is moved a moment later. Every
-- server tagged within half a second shares one pass at 0.5 s and one more at
-- 3 s (a busy browser may not have them yet; the page's flag stops a double
-- penalty).
local rankBatch
local function rankLater(address, penalty)
	if penalty <= 0 then return end
	if not rankBatch then
		local batch = {}
		rankBatch = batch
		local function pass()
			for a, p in pairs(batch) do rankQueue[#rankQueue + 1] = { a, p } end
		end
		after(0.5, function()
			if rankBatch == batch then rankBatch = nil end
			pass()
		end)
		after(3, pass)
	end
	rankBatch[address] = penalty
end

-- Shows a verdict that arrived after the server was already listed (with the
-- next flush).
local function mark(address)
	local s = seen[address]
	if not s or not pnlMainMenu or tagged[s.type .. address] then return end
	local tag, v = tagOf(address)
	if not tag then return end
	tagged[s.type .. address] = true
	local real = v and v.verdict == "fake" and tonumber(v.real) or -1
	markQueue[#markQueue + 1] = { address, math.floor(real), tag, rankPenalty(v) }
end

local function fetchRep()
	if SysTime() - repAt < 300 then return end
	repAt = SysTime()
	meowy.ServerRepFetch()
end

local function usable(name) return isstring(name) and #(name:match("^%s*(.-)%s*$")) >= 3 end

-- name -> the moments (SysTime) players of that name joined, for one sample.
-- At most MAX_SAME per name: a list of one name repeated can't make a long one.
local MAX_SAME = 8
local function joinedIndex(list, at)
	local index = {}
	for _, f in ipairs(list) do
		if usable(f.name) then
			local times = index[f.name]
			if not times then times = {} index[f.name] = times end
			if #times < MAX_SAME then times[#times + 1] = at - f.time end
		end
	end
	return index
end

-- The rules of serverRep/score.js, for one server with one or two samples.
local function judge(address, listA, listB, gap)
	local s = seen[address]
	local reported = s.players - s.bots
	if not listA or (#listA == 0 and reported > 0) then
		return { verdict = "unverified", reasons = { "player list hidden" } }
	end
	local suspicious = {}
	if listB and gap > 0 then
		local countA, countB, timeB = {}, {}, {}
		for _, e in ipairs(listA) do countA[e.name] = (countA[e.name] or 0) + 1 end
		for _, e in ipairs(listB) do countB[e.name] = (countB[e.name] or 0) + 1 timeB[e.name] = e.time end
		for _, e in ipairs(listA) do
			if usable(e.name) and countA[e.name] == 1 and countB[e.name] == 1 then
				local grown = timeB[e.name] - e.time
				if grown >= 0 and grown < gap * 0.5 then suspicious[e.name] = true end
			end
		end
	end
	-- Nearly everyone frozen is a cached reply, not fakes (serverRep/score.js).
	local frozen = 0
	for _ in pairs(suspicious) do frozen = frozen + 1 end
	if #listA > 0 and frozen >= #listA * 0.8 then suspicious = {} end
	-- The same name, joined at the same moment, on another server we sampled.
	-- Through each sample's name index (joinedIndex), so the work grows with
	-- the names and servers, not with names times every other server's names.
	for _, e in ipairs(listA) do
		if usable(e.name) and not suspicious[e.name] then
			local joined = samples[address].at - e.time
			for other, o in pairs(samples) do
				local times = other ~= address and samples[address].at - o.at < RECHECK and o.joined[e.name]
				if times then
					for _, t in ipairs(times) do
						if math.abs(t - joined) <= DUPE_TOLERANCE then suspicious[e.name] = true break end
					end
					if suspicious[e.name] then break end
				end
			end
		end
	end
	local n = 0
	for _ in pairs(suspicious) do n = n + 1 end
	local real = math.min(reported, math.max(0, #listA - n))
	local fake = reported - real
	local reasons = { "lists " .. #listA .. " of " .. reported }
	if declared[address] and declared[address] > #listA then
		reasons[#reasons + 1] = "reply says " .. declared[address] .. ", sends " .. #listA
	end
	if fake >= MIN_FAKE and fake >= reported * MIN_SHARE then
		return { verdict = "fake", real = real, reasons = reasons }
	end
	return { verdict = "ok", real = reported }
end

-- (The module already stops at 255 entries and 64-byte names; so does this.)
local MAX_LIST = 255
local function toList(tbl)
	local out = {}
	for _, p in pairs(istable(tbl) and tbl or {}) do
		if #out >= MAX_LIST then break end
		if istable(p) then out[#out + 1] = { name = string.sub(tostring(p.name or ""), 1, 64), time = tonumber(p.time) or 0, score = tonumber(p.score) or 0 } end
	end
	return out
end

-- Check queue: sample A, then B GAP seconds later, then judge.
local queue, running, pending = {}, 0, {}

-- The time-growth rule in judge() expects two samples about GAP apart. A
-- second sample much later than that (a menu that stalled) would make real
-- players who left and came back look frozen, so it isn't used.
local MAX_GAP = GAP * 2

-- Player lists come from the pack's own query (server_rep.cpp), not
-- serverlist.PlayerList, which shows nothing for a reply that doesn't add up.
-- (waiting and declared are declared above judge(), which reads declared.)

-- The side panel's list for a clicked server, from the same query; GMod's own
-- call is the fallback when ours gets no answer.
local panelWanted = {}
local stockGetPlayerList = GetPlayerList
if isfunction(stockGetPlayerList) then
	GetPlayerList = function(serverip, ...)
		if enabled:GetBool() and isstring(serverip) then
			if meowy.QueryPlayers(serverip) then
				panelWanted[serverip] = true
				return
			end
		end
		return stockGetPlayerList(serverip, ...)
	end
end

local function deliver(address, list)
	local w = waiting[address]
	if not w then return end
	waiting[address] = nil
	running = running - 1
	-- One bad result mustn't stop the rest of the batch (they'd all time out).
	local ok, err = pcall(w.done, list)
	if not ok then ErrorNoHalt("[Meowy Client Pack] server list check: " .. tostring(err) .. "\n") end
end

-- A list is delivered as a table (the reply's entries), nil (the server
-- answered with no list: hidden) or false (no answer at all, or not asked:
-- says nothing, so no verdict).
local function sample(address, done)
	running = running + 1
	waiting[address] = { done = done, deadline = SysTime() + LIST_TIMEOUT }
	if not meowy.QueryPlayers(address) then deliver(address, false) end
end

local function startChecks(type)
	local now = SysTime()
	-- Samples only count against each other while fresh (judge's same-moment
	-- check); older ones go, so the session's list doesn't keep growing.
	for address, smp in pairs(samples) do
		if now - smp.at > RECHECK and not pending[address] then samples[address] = nil end
	end
	local list = {}
	for address, s in pairs(seen) do
		if s.type == type and s.players - s.bots >= MIN_PLAYERS
			and not pending[address] and not (mine[address] and now - mine[address].at < RECHECK) then
			list[#list + 1] = address
		end
	end
	table.sort(list, function(a, b) return seen[a].players > seen[b].players end)
	for i = 1, math.min(#list, MAX_CHECKS) do queue[#queue + 1] = list[i] pending[list[i]] = true end
end

hook.Add("Think", "MeowyClientPack.ServerList", function()
	local json = meowy.ServerRepTake()
	if json then
		local data = util.JSONToTable(json)
		if istable(data) and istable(data.servers) then
			rep = data.servers
			afk = istable(data.afk) and data.afk or {}
			for address in pairs(seen) do mark(address) end
		end
	end
	local results = meowy.TakePlayers()
	if results then
		for _, r in ipairs(results) do
			if istable(r) and isstring(r.address) then
				if r.ok then declared[r.address] = tonumber(r.declared) end
				if panelWanted[r.address] and not r.ok then
					panelWanted[r.address] = nil
					stockGetPlayerList(r.address)
				elseif panelWanted[r.address] and pnlMainMenu then
					panelWanted[r.address] = nil
					local rows = {}
					for _, p in ipairs(toList(r.players)) do rows[#rows + 1] = { name = p.name, score = tonumber(p.score) or 0, time = p.time } end
					pnlMainMenu:Call("SetPlayerList( '" .. r.address:JavascriptSafe() .. "', " .. util.TableToJSON(rows) .. ")")
				end
				local list = false
				if r.ok then list = toList(r.players) elseif r.answered then list = nil end
				deliver(r.address, list)
			end
		end
	end
	for address, w in pairs(waiting) do
		if SysTime() > w.deadline then deliver(address, false) end
	end
	-- While a join loads or the game runs, no check starts: its queries would
	-- compete with the join, and the queue is still there at the menu.
	local busy = IsInLoading() or IsInGame()
	while not busy and running < PARALLEL and #queue > 0 do
		local address = table.remove(queue, 1)
		sample(address, function(listA)
			local atA = SysTime()
			-- No answer: no verdict from here (the backend's, if any, stands).
			if listA == false then pending[address] = nil return end
			if listA then samples[address] = { at = atA, list = listA, joined = joinedIndex(listA, atA) } end
			if not listA or #listA == 0 then
				pending[address] = nil
				mine[address] = judge(address, listA, nil, 0)
				mine[address].at = SysTime()
				mark(address)
				return
			end
			-- A second sample due while a join loads or the game runs isn't
			-- asked for (its query would compete with the join): the first is
			-- judged alone, as when the second gets no answer.
			after(GAP, function()
				local function finish(listB)
					pending[address] = nil
					local gap = SysTime() - atA
					if listB == false or gap > MAX_GAP then listB = nil end -- no usable second answer: judge on the first alone
					mine[address] = judge(address, listA, listB, listB and gap or 0)
					mine[address].at = SysTime()
					mark(address)
				end
				if IsInLoading() or IsInGame() then finish(false) return end
				sample(address, finish)
			end)
		end)
	end
	flushMarks()
end)

local stockQuery = serverlist.Query
-- The game's own query, for lists that aren't the browser's (the main menu's
-- Home card): no count checks, no backend calls.
meowy.StockServerQuery = stockQuery
-- For the pack's own Find servers (menu_page.lua): a server's tag ([VERIFIED],
-- [FAKE - 12 real], ...) and verdict, as this list marks it, and the verdicts fetched.
meowy.ServerTag = function(address)
	if not enabled:GetBool() or not isstring(address) then return nil end
	return tagOf(address)
end
meowy.FetchServerRep = function() if enabled:GetBool() then fetchRep() end end

-- Find servers, faster (U6 N1, server_query.h): the browser's Internet list
-- straight from Steam, whose master server leaves out empty servers before
-- anything is pinged (Steam pings at most ~5,000 a minute). About a fifth of
-- the ~4,800 servers, complete in ~20 s instead of ~90 s. Each server reaches
-- the browser through the query's own Callback, with the values the game's
-- query gives (its tags read the same way), so the stock page, its blacklist
-- and the count checks above see no difference.
local fastList = meowy.Setting("meowy_fast_serverlist", "1",
	"Meowy Client Pack: Find servers lists only servers with players, straight from Steam (0 = every server, the game's way)")
local fastRuns = {}   -- [list id] = { data, started, count, rows, head, tail, finished, inGame }
local FAST_ROWS = 50   -- rows handed to the browser a frame at most; the rest wait (Steam sends ~50-80 a second)
local function tagValue(tags, key) return (" " .. tags .. " "):match(" " .. key .. ":(%S+)") end
local function fastQuery(data)
	if not (fastList:GetBool() and meowy.ServerQueryStart and istable(data) and isfunction(data.Callback)) then return false end
	if data.Type ~= "internet" or (data.AppID and data.AppID ~= 4000) or (data.GameDir and data.GameDir ~= "garrysmod") then return false end
	for id in pairs(fastRuns) do meowy.ServerQueryCancel(id) fastRuns[id] = nil end   -- a refresh replaces the last list
	local id = meowy.ServerQueryStart("internet", "gamedir", "garrysmod", "hasplayers", "1")
	if not id then return false end
	fastRuns[id] = { data = data, started = SysTime(), count = 0, rows = {}, head = 1, tail = 0, inGame = IsInGame() }
	return true
end
hook.Add("Think", "MeowyClientPack.FastServerList", function()
	if next(fastRuns) == nil then return end
	-- A join starting (or the game, for a list asked for at the menu) stops the
	-- list: Steam's pings and the browser's rows would compete with the join
	-- on the main thread, and rows queued while the game was busy would all
	-- land in one frame. The browser asks again when it's opened next, so
	-- Finished isn't called.
	local loading, inGame = IsInLoading(), IsInGame()
	for id, run in pairs(fastRuns) do
		if loading or (inGame and not run.inGame) then
			meowy.ServerQueryCancel(id)
			fastRuns[id] = nil
			print(string.format("[Meowy Client Pack] fast server list: stopped for a join after %d servers (%.1f s)", run.count,
				SysTime() - run.started))
		end
	end
	local budget = FAST_ROWS
	for id, run in pairs(fastRuns) do
		if not run.finished then
			local list, finished = meowy.ServerQueryTake(id)
			for _, s in ipairs(list) do run.tail = run.tail + 1 run.rows[run.tail] = s end
			if finished then
				run.finished = true
				meowy.ServerQueryCancel(id)   -- everything is taken; the rest is Lua's
			end
		end
		local stop = false
		while budget > 0 and run.head <= run.tail do
			local s = run.rows[run.head]
			run.rows[run.head] = nil
			run.head = run.head + 1
			budget = budget - 1
			local tags = s.tags or ""
			run.count = run.count + 1
			local ok, more = pcall(run.data.Callback, s.ping, s.name, s.desc, s.map, s.players, s.max, s.bots, s.pass,
				s.lastplayed, s.address, tagValue(tags, "gm") or "", tagValue(tags, "gmws") or "0", s.anon,
				-- netVersion is the network version and luaVersion the build (the tags' ver:), as the
				-- game's own list gives them: the page marks a server outdated by the first.
				tonumber(s.version) or 0, tonumber(tagValue(tags, "ver") or "") or 0, tagValue(tags, "loc") or "", tagValue(tags, "gmc") or "")
			if not ok then ErrorNoHalt("[Meowy Client Pack] fast server list: " .. tostring(more) .. "\n") end
			if not ok or more == false then stop = true break end
		end
		if stop or (run.finished and run.head > run.tail) then
			fastRuns[id] = nil
			if not run.finished then meowy.ServerQueryCancel(id) end
			print(string.format("[Meowy Client Pack] fast server list: %d servers with players in %.1f s%s", run.count,
				SysTime() - run.started, stop and " (stopped)" or ""))
			if run.finished and not stop and isfunction(run.data.Finished) then run.data.Finished() end
		end
	end
end)
concommand.Add("meowy_fast_serverlist_status", function()
	print("[Meowy Client Pack] fast server list: " .. (fastList:GetBool() and "on" or "off") .. "; " ..
		(meowy.ServerQueryState and meowy.ServerQueryState() or "unavailable"))
end)
serverlist.Query = function(data)
	if enabled:GetBool() and istable(data) and isfunction(data.Callback) then
		local type, callback, finished = data.Type, data.Callback, data.Finished
		for key in pairs(tagged) do if key:sub(1, #tostring(type)) == tostring(type) then tagged[key] = nil end end
		data.Callback = function(ping, name, desc, map, players, maxplayers, botplayers, pass, lastplayed, address, ...)
			seen[address] = { players = players or 0, bots = botplayers or 0, type = tostring(type) }
			local tag, v = tagOf(address)
			if tag then
				tagged[tostring(type) .. address] = true
				name = tag .. tostring(name)
				-- The browser shows players minus bots: count the fakes as bots.
				local fake = v and v.verdict == "fake" and v.real and math.max(0, (players - botplayers) - v.real) or 0
				botplayers, maxplayers = botplayers + fake, maxplayers + fake
				rankLater(address, rankPenalty(v))
			end
			return callback(ping, name, desc, map, players, maxplayers, botplayers, pass, lastplayed, address, ...)
		end
		data.Finished = function(...)
			if finished then finished(...) end
			startChecks(tostring(type))
		end
		fetchRep()
	end
	if fastQuery(data) then return end
	return stockQuery(data)
end

-- SteamID ("STEAM_0:1:23" or "[U:1:47]") to SteamID64, in decimal strings:
-- the 64-bit numbers don't fit a Lua double.
local function addToDecimal(base, n)
	local digits, carry, out = base:reverse(), n, {}
	for i = 1, #digits do
		local d = tonumber(digits:sub(i, i)) + carry % 10
		carry = math.floor(carry / 10) + math.floor(d / 10)
		out[i] = tostring(d % 10)
	end
	while carry > 0 do out[#out + 1] = tostring(carry % 10) carry = math.floor(carry / 10) end
	return table.concat(out):reverse()
end

local function toSteamID64(id)
	local x, y = id:match("^STEAM_%d:(%d):(%d+)$")
	if x then return addToDecimal("76561197960265728", tonumber(y) * 2 + tonumber(x)) end
	local u = id:match("^%[U:1:(%d+)%]$")
	if u then return addToDecimal("76561197960265728", tonumber(u)) end
end

-- One report per server per game session: `status` a while after joining and
-- again RUN_GAP seconds later, so the backend can see pings that don't move and
-- clients that never get past connecting (serverRep/reports.js).
local FIRST_RUN, RUN_GAP = 90, 240

-- "01:22" or "1:02:03" to seconds.
local function toSeconds(s)
	if not isstring(s) then return nil end
	local h, m, sec = s:match("^(%d+):(%d+):(%d+)$")
	if h then return tonumber(h) * 3600 + tonumber(m) * 60 + tonumber(sec) end
	m, sec = s:match("^(%d+):(%d+)$")
	if m then return tonumber(m) * 60 + tonumber(sec) end
end

-- One `status` run: { bots = n, rows = { { id, ping, loss, state, secs } } }.
local function runStatus(done)
	meowy.StatusCaptureBegin()
	RunConsoleCommand("status")
	after(2, function()
		local text = meowy.StatusCaptureEnd()
		local run, seenIds, sawSelf = { bots = 0, rows = {} }, {}, false
		for line in string.gmatch(text, "[^\n]+") do
			local uid, rest = line:match('^#%s*%d+%s+".*"%s+(%S+)%s*(.-)%s*$')
			if uid == "BOT" then
				run.bots = run.bots + 1
			elseif uid then
				local id64 = toSteamID64(uid)
				-- Our own row stays out of the rows. Who sent the report is only in the
			-- Steam ticket native adds (steam_ticket.h), which Meowy Network checks
			-- with Steam and keeps as a salted hash, for one vote per account.
				if id64 and id64 == meowy.SelfSteamID64 then
					sawSelf = true
				elseif id64 and not seenIds[id64] and #run.rows < 128 then
					seenIds[id64] = true
					-- "connected ping loss state [adr]"; a client still connecting may lack the first three.
					local connected, ping, loss, state = rest:match("^(%S+)%s+(%d+)%s+(%d+)%s+(%a+)")
					if not connected then state = rest:match("(%a+)") end
					run.rows[#run.rows + 1] = {
						id = id64, ping = tonumber(ping), loss = tonumber(loss),
						state = string.lower(state or "unknown"):sub(1, 16), secs = toSeconds(connected),
					}
				end
			end
		end
		meowy.ServerRepNote(string.format("status parsed: %d accounts, %d bots", #run.rows, run.bots))
		done(run, sawSelf)
	end)
end

local reported, joinedAt, nextLook, lastAddress = {}, {}, 0, nil
hook.Add("Think", "MeowyClientPack.ServerReport", function()
	if SysTime() < nextLook then return end
	nextLook = SysTime() + 5
	local address = IsInGame() and not IsInLoading() and meowy.OtherServerAddress() or nil
	-- Each visit's FIRST_RUN counts from when it began, a return to a server too.
	if address ~= lastAddress then
		lastAddress = address
		if address then joinedAt[address] = SysTime() end
	end
	if not address or reported[address] or not enabled:GetBool() or not reports:GetBool() then return end
	if SysTime() - joinedAt[address] < FIRST_RUN then return end
	reported[address] = true

	runStatus(function(first, sawSelf)
		-- Without our own row found (our SteamID unknown), nothing is sent: it
		-- could be among the rows.
		if not sawSelf then return meowy.ServerRepNote("report skipped: own row not identified") end
		if #first.rows + 1 + first.bots < MIN_PLAYERS then return end
		after(RUN_GAP, function()
			-- Still on the same server? Otherwise send what the first run saw.
			local still = meowy.OtherServerAddress() == address
			local function send(runs)
				serverlist.PingServer(address, function(ping, name, desc, map, players, maxplayers, botplayers)
					meowy.ServerRepNote("server answered the ping: " .. tostring(players) .. " players, " .. tostring(botplayers) .. " bots")
					if not players then return end
					meowy.ServerRepReport(util.TableToJSON({
						address = address, advertised = players, advertisedBots = botplayers or 0, runs = runs,
					}))
				end)
			end
			if still then runStatus(function(second) send({ first, second }) end) else send({ first }) end
		end)
	end)
end)
)lua";

	// Runs in the menu state. The loading panel is active from the moment a
	// connect starts (IsInLoading); once the engine's connection is to one of
	// our servers, our screen takes over. It only gets fed while the game's
	// main thread runs, but draws on its own thread regardless.
	const char* const kMenuLua = R"lua(
local meowy = meowy

-- The pack's settings (meowy.Setting) come from settings.lua, run just before this.

-- A setting by name, read the way its own chunk reads it (the policy
-- included): meowy.SettingOf(name), settings.lua's too. It gives the same
-- object meowy.Setting returned, or nil, for a setting made by any chunk (the
-- hook registry's, which runs before this one, included). Another chunk reads
-- a setting it doesn't own through it, never GetConVar's raw value.

-- Signed updates (updater.h): checked a minute after start and every 6 hours;
-- a new version is downloaded, checked against Meowy Network's signature, and
-- starts the next time the game opens (never mid-session).
local updates = meowy.Setting("meowy_updates", "1",
	"Meowy Client Pack: get new versions of the pack, signed by Meowy Network; one starts the next time you open the game (0 = off)")
local updaterAsked, nextUpdateCheck = false, 0
hook.Add("Think", "MeowyClientPack.Updates", function()
	local now = SysTime()
	if now < nextUpdateCheck then return end
	nextUpdateCheck = now + 10
	if not updaterAsked and updates:GetBool() then
		updaterAsked = true
		meowy.UpdaterStart()
	end
	local ready = meowy.UpdaterReady()
	if ready then print("[Meowy Client Pack] Client Pack " .. ready .. " is ready; it starts the next time you open Garry's Mod") end
end)
concommand.Add("meowy_update_status", function()
	print("[Meowy Client Pack] updates: " .. meowy.UpdaterState())
end)

local enabled = meowy.Setting("meowy_loadingscreen", "1",
	"Meowy Client Pack: our own loading screen when joining Meowy Network (0 = Garry's Mod's)")
-- Other servers get the same screen, neutral (loading_screen.h BeginOther),
-- unless they show a loading page of their own: theirs stays.
local everywhere = meowy.Setting("meowy_loadingscreen_everywhere", "1",
	"Meowy Client Pack: the pack's loading screen on other servers too: 1 = on servers without a loading page of their own, 2 = on every server, 0 = only on Meowy Network")
-- A server with a loading page of its own keeps it (unless the setting above
-- is 2). Its page and the game's own panel freeze for most of the join, which
-- reads as a crash, so a small strip at the top of the window says what stage
-- the join is at and that the game is working (loading_screen.h).
local strip = meowy.Setting("meowy_loading_strip", "1",
	"Meowy Client Pack: on servers with a loading page of their own, a small live status strip at the top while the join loads (0 = nothing over their page)")
local active, sure, lastStatus, details = false, false, nil, nil
local loadFrames = 0   -- loading frames since the last status (meowy.LoadingStatus)

-- The screen's page is loaded ahead (hidden, so a join shows it at once) and
-- unloaded while you play or the game sits in the background: home.lua.
local panelSince -- SysTime when GMod's loading panel opened, for how long it showed before ours

-- A separate garrysmod/data for each server (data_sandbox.h): a server's Lua
-- sees only the files it wrote itself, never other servers' or the menu's.
-- Off unless you turn it on (1.8.1): with it, a server doesn't see your PAC3
-- outfits, dupes or addon settings either. An install that already had it on
-- keeps it (the saved setting wins over this default).
local sandbox = meowy.Setting("meowy_data_sandbox", "0",
	"Meowy Client Pack: give every server its own garrysmod/data (0 = one data folder for all, as the game does)")
hook.Add("Think", "MeowyClientPack.DataSandbox", function()
	meowy.DataSandbox(sandbox:GetBool() and (IsInLoading() or IsInGame()))
end)
concommand.Add("meowy_data_sandbox_status", function()
	print("[Meowy Client Pack] data sandbox: " .. meowy.DataSandboxDescribe())
end)

-- Client Lua files are found through the string table's own index instead of
-- a full scan per include and search path (lua_lookup.h): the same answers,
-- on any server. Switched only between servers, never while one is loading.
local fastLookup = meowy.Setting("meowy_fast_lua_lookup", "1",
	"Meowy Client Pack: find a server's Lua files through the string table's index (0 = the game's own scan)")
local fastLookupApplied, wasJoining, wasLoading
-- The hook registry (hooks.lua, an earlier chunk): its guard is asked before a
-- hook goes in, and told how that went (nothing once it's taken out again).
local function hookAllowed(id) return not meowy.HookAllowed or meowy.HookAllowed(id) end
local function hookResult(id, want, ok, why)
	if not meowy.HookResult then return end
	if want then meowy.HookResult(id, ok and true or false, why) else meowy.HookResult(id, nil) end
end
local function applyFastLookup()
	local want = fastLookup:GetBool() and hookAllowed("lua_lookup")
	if want == fastLookupApplied then return end
	fastLookupApplied = want
	local ok, why = meowy.FastLuaLookup(want)
	hookResult("lua_lookup", want, ok, why)
	if not ok then print("[Meowy Client Pack] fast Lua lookup: " .. tostring(why)) end
end
-- Once now, as the pack starts, and not only from Think: a game started
-- straight into a server (a Steam or Discord join link, +connect) is already
-- loading by its first Think, and that join would go without it. The same for
-- file.Find, the fonts and the file checks below.
local startsAtMenu = not (IsInLoading() or IsInGame())
if startsAtMenu then applyFastLookup() end
hook.Add("Think", "MeowyClientPack.FastLuaLookup", function()
	local loading = IsInLoading()
	local joining = loading or IsInGame()
	-- Each join's table is checked again before it's used (lua_lookup.h,
	-- lua_find.h): at every loading start, a changelevel's on the same server
	-- included (its new table can sit where the old one was).
	if (joining and not wasJoining) or (loading and not wasLoading) then meowy.FastLuaLookupNewJoin() end
	wasJoining, wasLoading = joining, loading
	if not joining then applyFastLookup() end
end)
concommand.Add("meowy_fast_lua_lookup_status", function()
	print("[Meowy Client Pack] fast Lua lookup: " .. meowy.FastLuaLookupState())
end)

-- file.Find on "LUA" walks only the string table entries that can match the
-- pattern instead of copying and testing all of them (lua_find.h): the same
-- answers, on any server. Re-indexed at each join (FastLuaLookupNewJoin above).
local fastFind = meowy.Setting("meowy_fast_lua_find", "1",
	"Meowy Client Pack: let file.Find on a server's Lua skip the files that can't match (0 = the game's own walk)")
local fastFindApplied
local function applyFastFind()
	local want = fastFind:GetBool() and hookAllowed("lua_find")
	if want == fastFindApplied then return end
	fastFindApplied = want
	local ok, why = meowy.FastLuaFind(want)
	hookResult("lua_find", want, ok, why)
	if not ok then print("[Meowy Client Pack] fast file.Find: " .. tostring(why)) end
end
if startsAtMenu then applyFastFind() end
hook.Add("Think", "MeowyClientPack.FastLuaFind", function()
	if IsInLoading() or IsInGame() then return end
	applyFastFind()
end)
concommand.Add("meowy_fast_lua_find_status", function()
	print("[Meowy Client Pack] fast file.Find: " .. meowy.FastLuaFindState())
end)

-- At every map load the game registers all ~400 custom font files again, and
-- loads and frees gdi32.dll for each one; the gdi32 that's already loaded is
-- used instead (font_loads.h).
local fastFonts = meowy.Setting("meowy_fast_fonts", "1",
	"Meowy Client Pack: don't load gdi32.dll again for every font file on each join (0 = the game's own way)")
local fastFontsApplied
local function applyFastFonts()
	local want = fastFonts:GetBool() and hookAllowed("fonts")
	if want == fastFontsApplied then return end
	fastFontsApplied = want
	local ok, why = meowy.FastFonts(want)
	hookResult("fonts", want, ok, why)
	if not ok then print("[Meowy Client Pack] fast fonts: " .. tostring(why)) end
end
if startsAtMenu then applyFastFonts() end
hook.Add("Think", "MeowyClientPack.FastFonts", function()
	if IsInLoading() or IsInGame() then return end
	applyFastFonts()
end)
concommand.Add("meowy_fast_fonts_status", function()
	print("[Meowy Client Pack] fast fonts: " .. meowy.FastFontsState())
end)

-- While you aim (the cursor hidden, the game in front), the mouse is held
-- inside the game's window, so a fast flick can't click another window or
-- monitor and drop the game to the background; menus and alt-tab free it at
-- once (mouse_confine.h).
local mouseConfine = meowy.Setting("meowy_mouse_confine", "1",
	"Meowy Client Pack: while you aim, keep the mouse inside the game so a fast flick can't click another window or monitor (0 = off)")
local mouseConfineApplied
hook.Add("Think", "MeowyClientPack.MouseConfine", function()
	local want = mouseConfine:GetBool()
	if want == mouseConfineApplied then return end
	mouseConfineApplied = want
	meowy.MouseConfine(want)
end)
concommand.Add("meowy_mouse_confine_status", function()
	print("[Meowy Client Pack] mouse confine: " .. meowy.MouseConfineState())
end)

-- While a join loads, the game looks for each model and material in every
-- search folder in turn; a folder already read once answers "not there"
-- without trying to open the file (fs_cache.h). Installed between servers,
-- active only while a join loads.
local fastFiles = meowy.Setting("meowy_fast_file_checks", "1",
	"Meowy Client Pack: answer missing-file checks from folder listings while a server loads (0 = the game's own way)")
local fastFilesApplied, fastFilesActive
local function applyFastFiles()
	local want = fastFiles:GetBool() and hookAllowed("file_checks")
	if want == fastFilesApplied then return end
	fastFilesApplied = want
	local ok, why = meowy.FastFileChecks(want)
	hookResult("file_checks", want, ok, why)
	if not ok then print("[Meowy Client Pack] fast file checks: " .. tostring(why)) end
end
if startsAtMenu then applyFastFiles() end
hook.Add("Think", "MeowyClientPack.FastFileChecks", function()
	local loading = IsInLoading() and not IsInGame()
	if not IsInLoading() and not IsInGame() then applyFastFiles() end
	local active = loading and fastFilesApplied == true
	if active ~= fastFilesActive then
		fastFilesActive = active
		meowy.FastFileChecksActive(active)
	end
end)
concommand.Add("meowy_fast_file_checks_status", function()
	print("[Meowy Client Pack] fast file checks: " .. meowy.FastFileChecksState())
end)

-- The same checks one level down, and in game too (file_probes.h): most of the
-- game's "is this file there?" questions never reach the hook above. The four
-- import-table hooks go in whenever they're allowed, so the frame recorder can
-- count them; they answer only with the setting on, while a server is loading
-- or being played. On by default since 2026-12-01 (with the client database
-- below: 80 new models on the dev server, two fresh starts each, alternating:
-- 1,055 and 1,740 ms off, 836 and 624 ms with both on).
local fastProbes = meowy.Setting("meowy_fast_file_probes", "1",
	"Meowy Client Pack: answer the game's checks for files that aren't there from folder listings, while a server loads and while you play (0 = off)")
local probesApplied, probesAnswering
-- On by default: the game's small reads of a file in order answered from 1 MB read ahead (file_probes.h).
local readAhead = meowy.Setting("meowy_read_ahead", "1",
	"Meowy Client Pack: read the map check's small reads 1 MB ahead, about 0.2-0.4 s off every join (0 = off)")
local readAheadOn
-- On by default (3): GC pause / JIT thresholds raised while a server's start-up Lua runs (lua_profile.h).
local joinLuaTune = meowy.Setting("meowy_join_lua_tune", "3",
	"Meowy Client Pack: while a server's start-up Lua runs, 1 = a longer garbage collector pause (64-bit), 2 = higher JIT thresholds, 3 = both (about 2 s off a join measured; 0 = off)")
local function applyFileProbes()
	if not meowy.FileProbes then return end
	local want = hookAllowed("file_probes")
	if want == probesApplied then return end
	probesApplied = want
	local ok, why = meowy.FileProbes(want)
	hookResult("file_probes", want and fastProbes:GetBool(), ok, why)
	if not ok then print("[Meowy Client Pack] fast file probes: " .. tostring(why)) end
end
if startsAtMenu then applyFileProbes() end
hook.Add("Think", "MeowyClientPack.FileProbes", function()
	if not meowy.FileProbes then return end
	local away = IsInLoading() or IsInGame()
	if not away then applyFileProbes() end
	local answering = away and probesApplied == true and fastProbes:GetBool() and hookAllowed("file_probes")
	if answering ~= probesAnswering then
		probesAnswering = answering
		meowy.FileProbesAnswer(answering)
	end
	-- Read-ahead for small reads in order (the map check), on the same hooks.
	if meowy.JoinLuaTune then meowy.JoinLuaTune(joinLuaTune:GetInt()) end
	local ahead = probesApplied == true and readAhead:GetBool() and hookAllowed("file_probes")
	if meowy.ReadAhead and ahead ~= readAheadOn then
		readAheadOn = ahead
		if not meowy.ReadAhead(ahead) then print("[Meowy Client Pack] read-ahead: couldn't be turned on (its hooks aren't in place)") end
	end
end)
-- Counting the shaders the game makes (shader_count.h): which frames make new
-- ones, how many a session uses. Two hooks on the game's Direct3D device that
-- change nothing; off by default, and put in or taken out at the menu only.
local shaderCount = meowy.Setting("meowy_shader_count", "0",
	"Meowy Client Pack: count the shaders the game makes, for finding out what a hitch compiled (1 = on; takes effect at the menu)")
-- The client's database (cl.db) in WAL mode (client_db.h): the game writes a
-- row to it for every model it loads. Switched by the pack's own SQLite while
-- nothing has cl.db open: at the main menu of a fresh start. After a game the
-- game keeps it open, and it is done at the next start. On by default since
-- 2026-12-01 (measured with the file probes above).
local fastClientDb = meowy.Setting("meowy_fast_client_db", "1",
	"Meowy Client Pack: keep the game's client database in WAL mode, so loading models doesn't wait on it (0 = off; takes effect when the game next starts)")
local fastClientDbWanted, fastClientDbState
local function applyFastClientDb()
	if not meowy.FastClientDb then return end
	local want = fastClientDb:GetBool()
	if want == fastClientDbWanted then return end
	fastClientDbWanted = want
	fastClientDbState = meowy.FastClientDb(want)
	if fastClientDbState ~= "wal" and fastClientDbState ~= "default" then
		print("[Meowy Client Pack] fast client database: " .. tostring(fastClientDbState)
			.. (fastClientDbState == "in use" and " (the game has it open: done when the game next starts)" or ""))
	end
end
if startsAtMenu then applyFastClientDb() end
hook.Add("Think", "MeowyClientPack.FastClientDb", function()
	if not (IsInLoading() or IsInGame()) then applyFastClientDb() end
end)
concommand.Add("meowy_fast_client_db_status", function()
	print("[Meowy Client Pack] fast client database: " .. (fastClientDb:GetBool() and "on" or "off (meowy_fast_client_db 0)")
		.. ", cl.db is " .. tostring(meowy.ClientDbMode and meowy.ClientDbMode() or "unknown")
		.. (fastClientDbState and (", this start: " .. tostring(fastClientDbState)) or ""))
end)

-- The Vulkan renderer (dxvk.h): DXVK 3.1.1's d3d9.dll next to gmod.exe and the
-- pack's dxvk.conf, taking effect when the game next starts; off takes them out
-- again. 64-bit Garry's Mod only (meowy.Dxvk is there only then). Applied at
-- the menu when the setting changes (the kill switch included); its crash guard
-- lives in native (meowy.DxvkTripped: resilience.lua tells the player).
if meowy.Dxvk then
	local dxvkSetting = meowy.Setting("meowy_dxvk", "0",
		"Meowy Client Pack: draw the game through Vulkan (DXVK 3.1.1) instead of Direct3D 9; takes effect when the game next starts (1 = on)")
	local dxvkWanted
	local function applyDxvk()
		local want = dxvkSetting:GetBool()
		if want == dxvkWanted then return end
		local first = dxvkWanted == nil
		dxvkWanted = want
		local said = meowy.Dxvk(want)
		-- At start, only what isn't the plain state (it's off and was off).
		if not (first and (said == "off" or said == "on")) then print("[Meowy Client Pack] Vulkan renderer: " .. tostring(said)) end
	end
	if startsAtMenu then applyDxvk() end
	hook.Add("Think", "MeowyClientPack.Dxvk", function()
		if not (IsInLoading() or IsInGame()) then applyDxvk() end
	end)
	concommand.Add("meowy_dxvk_status", function()
		print("[Meowy Client Pack] Vulkan renderer: " .. (dxvkSetting:GetBool() and "set on" or "off (meowy_dxvk 0)") .. "; " .. meowy.DxvkState())
	end)
end

-- meowy_bench [seconds]: frame times while you play (10-300 s, 60 by default),
-- for comparing a setting on your own PC, such as the Vulkan renderer
-- (docs/DXVK_TESTING.md). Counts every frame from the menu state's Think;
-- prints the average, median, 1% and 0.1% lows, frames over 50 ms and the
-- longest, with the renderer, CPU and graphics card, and appends the same line
-- to data/meowy_bench.txt. Frames while the game's window isn't in front are
-- counted apart: the game slows itself down then, so such a run says so.
local bench
concommand.Add("meowy_bench", function(_, _, args)
	if not IsInGame() or IsInLoading() then
		print("[Meowy Client Pack] bench: join a server first, then run meowy_bench")
		return
	end
	local secs = math.Clamp(tonumber(args[1] or "") or 60, 10, 300)
	bench = { ends = SysTime() + secs, last = SysTime(), ms = {}, secs = secs, unfocused = 0 }
	print("[Meowy Client Pack] bench: measuring for " .. secs .. " s; play as usual and keep the game in front")
end, nil, "Meowy Client Pack: measure frame times for a while (meowy_bench [seconds]) and save the result to data/meowy_bench.txt")
hook.Add("Think", "MeowyClientPack.Bench", function()
	if not bench then return end
	local now = SysTime()
	if not IsInGame() or IsInLoading() then
		bench = nil
		print("[Meowy Client Pack] bench: stopped, you left the server")
		return
	end
	bench.ms[#bench.ms + 1] = (now - bench.last) * 1000
	bench.last = now
	if system and system.HasFocus and not system.HasFocus() then bench.unfocused = bench.unfocused + 1 end
	if now < bench.ends then return end
	local b = bench
	bench = nil
	local s, sum, over50, longest = {}, 0, 0, 0
	for i, v in ipairs(b.ms) do
		s[i] = v
		sum = sum + v
		if v > 50 then over50 = over50 + 1 end
		if v > longest then longest = v end
	end
	if #s < 100 then
		print("[Meowy Client Pack] bench: too few frames to say anything")
		return
	end
	table.sort(s)
	local function low(p) return 1000 / s[math.max(1, math.floor(#s * p))] end
	local renderer = meowy.DxvkState and (meowy.DxvkState():match("^this start runs on ([^;(]+)") or "?") or "Direct3D 9"
	local cpu, gpu = "?", "?"
	if meowy.BenchSave then cpu, gpu = meowy.BenchSave() end
	local where = meowy.ServerNow and meowy.ServerNow() or "?"
	local line = string.format("%s | %s | %.0f s, %d frames: average %.0f fps, median %.2f ms, 1%% low %.0f fps, 0.1%% low %.0f fps, %d over 50 ms, longest %.0f ms | %s | %s | %s%s",
		os.date("%Y-%m-%d %H:%M"), string.Trim(renderer), sum / 1000, #s, #s / (sum / 1000), s[math.floor(#s / 2)], low(0.99), low(0.999),
		over50, longest, tostring(cpu), tostring(gpu), tostring(where),
		b.unfocused > #s / 20 and (" | NOT VALID: the game wasn't in front for " .. b.unfocused .. " frames") or "")
	print("[Meowy Client Pack] bench: " .. line)
	if meowy.BenchSave then
		local _, _, path = meowy.BenchSave(line)
		print("[Meowy Client Pack] bench: saved to " .. tostring(path))
	end
end)

-- Warming (shader_count.h, "Warming"): the shaders this PC's game drew with are
-- kept in shader_warm.bin; at the next start they are drawn once each, while the
-- game is at the menu or loading a server, so their first use in a server
-- compiles nothing. Needs the same two hooks as the count; off by default.
local shaderWarm = meowy.Setting("meowy_shader_warm", "0",
	"Meowy Client Pack: compile the shaders this PC used before, at the menu, so new things appear without the driver's pause (1 = on; takes effect at the menu)")
-- Recycling the small vertex buffers every join of a map makes again (shader_count.h,
-- "Vertex buffer recycling"). Needs the same device hooks (puts them in); on by default.
local vbRecycle = meowy.Setting("meowy_vb_recycle", "1",
	"Meowy Client Pack: keep the small vertex buffers a map makes when you leave, and give them back on the next join (0 = off; takes effect at the menu)")
local shadersApplied, warmApplied, warmAllowedNow, recycleApplied
local warmSavedAt, warmWasAway = 0, false
local function applyShaderCount()
	if not meowy.ShaderCount then return end
	local count = shaderCount:GetBool() and hookAllowed("shader_count")
	local warm = shaderWarm:GetBool() and hookAllowed("shader_warm") and meowy.ShaderWarm ~= nil
	local recycle = vbRecycle:GetBool() and hookAllowed("vb_recycle") and meowy.VbRecycle ~= nil
	local want = count or warm or recycle
	if want ~= shadersApplied then
		if not want and warmApplied then
			meowy.ShaderWarmSave()
			meowy.ShaderWarm(false)
			warmApplied = false
		end
		shadersApplied = want
		local ok, why = meowy.ShaderCount(want)
		if not ok then shadersApplied = false end
		hookResult("shader_count", count, ok, why)
		if not ok then print("[Meowy Client Pack] shader count: " .. tostring(why)) end
	end
	local warmWant = warm and shadersApplied == true
	if warmWant ~= (warmApplied or false) then
		if not warmWant then meowy.ShaderWarmSave() end
		local ok, why = meowy.ShaderWarm(warmWant)
		warmApplied = warmWant and ok
		hookResult("shader_warm", warmWant, ok, why)
		if not ok then print("[Meowy Client Pack] shader warming: " .. tostring(why)) end
	end
	local recycleWant = recycle and shadersApplied == true
	if recycleWant ~= (recycleApplied or false) then
		local ok = meowy.VbRecycle(recycleWant)
		recycleApplied = recycleWant and ok
		hookResult("vb_recycle", recycleWant, ok, ok and nil or "the device hooks aren't in place")
	end
end
if startsAtMenu then applyShaderCount() end
hook.Add("Think", "MeowyClientPack.ShaderCount", function()
	if not meowy.ShaderCount then return end
	local inGame = IsInGame()
	local away = IsInLoading() or inGame
	if not away then applyShaderCount() end
	if not warmApplied then return end
	-- Drawn at the menu and while a server loads, never in a server.
	local allowed = not inGame
	if allowed ~= warmAllowedNow then
		warmAllowedNow = allowed
		meowy.ShaderWarmAllowed(allowed)
	end
	-- Kept when the player is back at the menu, and every two minutes in a
	-- server (a game closed from a server never comes back to the menu).
	local now = SysTime()
	if (warmWasAway and not away) or (inGame and now - warmSavedAt > 120) then
		warmSavedAt = now
		local ok, why = meowy.ShaderWarmSave()
		if not ok then print("[Meowy Client Pack] shader warming: " .. tostring(why)) end
	end
	warmWasAway = away
end)
-- The join's Workshop items without one frame per item (workshop_fast.h): on by
-- default (64-bit, the client.dll build it was read from), put in or changed at the menu only.
local fastWorkshop = meowy.Setting("meowy_fast_workshop", "1",
	"Meowy Client Pack: check the server's installed Workshop items several per frame while joining, not one (0 = off; takes effect at the menu)")
local fastWorkshopApplied
hook.Add("Think", "MeowyClientPack.FastWorkshop", function()
	if not meowy.FastWorkshop or IsInLoading() or IsInGame() then return end
	local want = fastWorkshop:GetBool() and hookAllowed("workshop_fast")
	if want == fastWorkshopApplied then return end
	fastWorkshopApplied = want
	local ok, why = meowy.FastWorkshop(want)
	hookResult("workshop_fast", want, ok, why)
	if not ok then print("[Meowy Client Pack] fast Workshop items: " .. tostring(why)) end
end)
concommand.Add("meowy_fast_workshop_log", function()
	if not meowy.FastWorkshopLog then return end
	for l in string.gmatch(meowy.FastWorkshopLog(), "[^\n]+") do print("[Meowy Client Pack] workshop " .. l) end
end)
concommand.Add("meowy_fast_workshop_status", function()
	if not meowy.FastWorkshopState then return end
	print("[Meowy Client Pack] fast Workshop items: " .. (fastWorkshop:GetBool() and "set on" or "off (meowy_fast_workshop 0)")
		.. ", " .. meowy.FastWorkshopState())
end)
concommand.Add("meowy_vb_recycle_status", function()
	if not meowy.VbRecycleState then return end
	print("[Meowy Client Pack] vertex buffer recycling: " .. (vbRecycle:GetBool() and "set on" or "off (meowy_vb_recycle 0)")
		.. ", " .. meowy.VbRecycleState())
end)
concommand.Add("meowy_shader_count_status", function()
	if not meowy.ShaderCountState then return end
	print("[Meowy Client Pack] shader count: " .. (shaderCount:GetBool() and "on" or "off (meowy_shader_count 0)")
		.. (shaderWarm:GetBool() and ", warming on" or "") .. ", " .. meowy.ShaderCountState())
end)

-- meowy_fast_file_probes_recent: the last checks the game made, and how each ended
-- (A: answered "file not found", P: answered "path not found", M: Windows said
-- not found, O: found). For finding out what a burst of them is.
concommand.Add("meowy_fast_file_probes_recent", function()
	if not meowy.FileProbesRecent then return end
	for _, r in ipairs(meowy.FileProbesRecent()) do print("[Meowy Client Pack] probe " .. tostring(r.how) .. " " .. tostring(r.path)) end
end)
concommand.Add("meowy_fast_file_probes_status", function()
	if not meowy.FileProbesState then return end
	print("[Meowy Client Pack] fast file probes: " .. (fastProbes:GetBool() and "on" or "off (meowy_fast_file_probes 0)") .. ", " .. meowy.FileProbesState())
end)

-- At the end of a server's Lua start-up the game throws every material away and
-- loads them all again (5-17 s on a big map). On our servers the server asks the
-- pack to skip that; this lets a player opt in for every server. Off by default:
-- a server whose downloads replace a material that's already loaded would show
-- the old one until the next map. Applied while a join loads, put back in game.
local matAnyServer = meowy.Setting("meowy_skipmatreload_anyserver", "0",
	"Meowy Client Pack: skip the second material load on every server, not just ours (a server's replaced textures can show their old version until the next map)")
local matPatchedHere
hook.Add("Think", "MeowyClientPack.MaterialReloadAnyServer", function()
	if IsInLoading() and not IsInGame() then
		if matPatchedHere == nil and matAnyServer:GetBool() and hookAllowed("mat_reload") then
			local ok, why = meowy.SkipMaterialReloadAnyServer()
			matPatchedHere = ok and true or false
			hookResult("mat_reload", true, ok, why)
			if not ok then print("[Meowy Client Pack] material reload not skipped: " .. tostring(why)) end
		end
	elseif matPatchedHere ~= nil then
		if matPatchedHere then meowy.RestoreMaterialReload() end
		matPatchedHere = nil
	end
end)

local stockGameDetails = GameDetails
if isfunction(stockGameDetails) then
	GameDetails = function(name, url, map, maxplayers, visible, steamid, ...)
		-- details[4]: the server shows a loading page of its own (as loading.lua decides).
		local page = isstring(url) and tonumber(maxplayers) and tonumber(maxplayers) > 1
			and (url:sub(1, 4) == "http" or url:sub(1, 8) == "asset://")
			and GetConVar("cl_enable_loadingurl") and GetConVar("cl_enable_loadingurl"):GetBool()
		details = { tostring(name or ""), tostring(map or ""), tostring(steamid or ""), page and true or false }
		-- The server's name, for the rejoin-after-a-crash card (resilience.lua).
		meowy.JoiningName = details[1]
		-- Our own SteamID64, so the server-list reports can leave our row out.
		if details[3]:match("^7656119%d+$") then meowy.SelfSteamID64 = details[3] end
		if active and sure then meowy.LoadingDetails(details[1], details[2], details[3]) end
		return stockGameDetails(name, url, map, maxplayers, visible, steamid, ...)
	end
end

-- Files a server lists but never delivers (fastdl_misses.h): skipped once they've
-- failed to arrive twice in a row; asked for again now and then. On by default.
local skipMissing = meowy.Setting("meowy_skip_missing_downloads", "1",
	"Meowy Client Pack: don't ask a server's download host again for files it failed to deliver on the last two joins (0 = off)")
local skipMissingOn, fdlLast
concommand.Add("meowy_skip_missing_downloads_status", function()
	if meowy.FastDl then print("[Meowy Client Pack] files a server never delivers: " .. meowy.FastDl()) end
end, nil, "Meowy Client Pack: what was skipped on the last join because the server never delivered it")

local joinLoading = false
hook.Add("Think", "MeowyClientPack.Loading", function()
	local loading = IsInLoading()
	if meowy.FastDl and not loading then
		local want = skipMissing:GetBool()
		if want ~= skipMissingOn then
			skipMissingOn = want
			meowy.FastDl(want)
		end
	end
	-- Every join, the pack's screen or not: background downloads wait it out.
	if loading ~= joinLoading then
		joinLoading = loading
		meowy.JoinLoading(loading)
	end
	-- Every status of every join, for the files a server never delivers.
	if loading and meowy.FastDlStatus then
		local s = GetLoadStatus()
		if isstring(s) and s ~= fdlLast then
			fdlLast = s
			meowy.FastDlStatus(s)
		end
	elseif not loading then
		fdlLast = nil
	end
	if not active then
		if not loading then details, panelSince = nil, nil return end
		panelSince = panelSince or SysTime()
		if not enabled:GetBool() or not system.IsWindowed() then return end
		-- Start as soon as the engine says it's connecting to one of ours; the
		-- real connection confirms it a moment later (or ends it).
		local confirmed = meowy.LoadingTarget()
		if not confirmed and not meowy.LoadingHeadsUp() then
			-- Another server: once the connection says so and its details are in.
			local mode = everywhere:GetInt()
			if details and meowy.LoadingTargetState() == "other" then
				local full = mode > 0 and (mode == 2 or not details[4])
				-- Its own page stays: only the strip, if that's on.
				local onlyStrip = not full and details[4] and strip:GetBool()
				if full or onlyStrip then
					active, sure, lastStatus = true, true, GetLoadStatus()
					loadFrames = 0
					meowy.LoadingBeginOther((SysTime() - panelSince) * 1000, details[1], details[2], onlyStrip and true or false)
				end
			end
			return
		end
		-- Whatever status is showing now is left over from the last join (a retry
		-- starts on "Ready to play!"), so only changes from here on count.
		active, sure, lastStatus = true, confirmed, GetLoadStatus()
		loadFrames = 0
		meowy.LoadingBegin((SysTime() - panelSince) * 1000)
		if sure and details then meowy.LoadingDetails(details[1], details[2], details[3]) end
	end
	if not sure then
		local state = meowy.LoadingTargetState()
		if state == "ours" then
			sure = true
			if details then meowy.LoadingDetails(details[1], details[2], details[3]) end
		elseif state == "other" then
			active, details = false, nil
			meowy.LoadingEnd()
			return
		end
	end
	if meowy.LoadingCancelRequested() then RunConsoleCommand("disconnect") end
	if loading then
		loadFrames = loadFrames + 1
		local s = GetLoadStatus()
		if isstring(s) and s ~= lastStatus then
			lastStatus = s
			meowy.LoadingStatus(s, loadFrames)
			loadFrames = 0
		end
	else
		active, sure, details = false, false, nil
		if IsInGame() then meowy.LoadingInGame() else meowy.LoadingEnd() end
	end
end)
)lua";

#ifdef _WIN32
	// The copy the start-up stub loaded, when it isn't this one (pack_versions.h):
	// the stub loads an update from %LOCALAPPDATA% and says where in
	// MEOWY_PACK_MODULE, while a server's require("meowy") loads the installed
	// copy from lua\bin. That copy hands the client realm over to the stub's
	// (its exported `name`), so both realms share one copy. Only a module that's
	// already loaded is used; nothing is ever loaded from that variable.
	using ClientFn = int (*)(ILuaBase*);
	ClientFn HandOver(const char* name)
	{
		wchar_t path[MAX_PATH * 2];
		const DWORD n = GetEnvironmentVariableW(L"MEOWY_PACK_MODULE", path, MAX_PATH * 2);
		if (n == 0 || n >= MAX_PATH * 2)
			return nullptr;
		HMODULE self = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&HandOver), &self);
		HMODULE other = GetModuleHandleW(path);
		if (!other || other == self)
			return nullptr;
		return reinterpret_cast<ClientFn>(GetProcAddress(other, name));
	}
#endif
}

namespace
{
#ifdef _WIN32
// Discord status off, as the menu reads the setting: the saved meowy_discord
// (menu_settings.txt) or the policy. For when the menu's own Lua hasn't said:
// the client realm without the menu state, and the menu before its chunks run.
bool DiscordOffSaved()
{
	const policy::Policy p = policy::Effective();
	return discord::OffInMenuSettings(file_util::ReadSmall(DataDir() + L"\\menu_settings.txt", kMaxMenuSettings))
		|| std::find(p.off.begin(), p.off.end(), "meowy_discord") != p.off.end();
}
#endif

// A C++ exception out of a realm's open (std::bad_alloc in a 32-bit game, say)
// must never unwind into the game: the stack goes back to how the game passed
// it, one line says what happened, and the realm opens without the pack (or
// with what was set up before it). Lua's own errors aren't std::exceptions and
// pass through untouched, as in Guarded.
template <int (*Open)(ILuaBase*)>
int OpenGuarded(ILuaBase* LUA, const char* realm)
{
	const int top = LUA->Top();
	try
	{
		return Open(LUA);
	}
	catch (const std::exception& e)
	{
		const int pushed = LUA->Top() - top;
		if (pushed > 0)
			LUA->Pop(pushed);
		try
		{
			PrintLine(LUA, std::string("[Meowy Client Pack] the ") + realm + " realm couldn't open: " + e.what());
		}
		catch (const std::exception&)
		{
		}
	}
	return 0;
}

int ClientOpenBody(ILuaBase* LUA)
{
#ifdef _WIN32
	// Switched off by the signed policy (policy.h): only the version, nothing runs.
	// The menu realm's fetch already runs when the start-up stub loaded this
	// DLL (pinned); without it, one fetch on a thread holding its own reference
	// to the DLL, which the game frees after the realm closes.
	policy::StartFetching(PolicyDir(), startup_hook::MenuLoaded() ? policy::Fetch::Periodic : policy::Fetch::OnceUnpinned);
	if (!PolicyAllows())
	{
		LUA->PushSpecial(SPECIAL_GLOB);
		LUA->CreateTable();
		LUA->PushString(VERSION);
		LUA->SetField(-2, "VERSION");
		LUA->SetField(-2, "meowy");
		LUA->Pop();
		PrintLine(LUA, PolicyOffLine());
		return 0;
	}
#endif

	LUA->PushSpecial(SPECIAL_GLOB);
	LUA->CreateTable();

	LUA->PushString(VERSION);
	LUA->SetField(-2, "VERSION");
	SetFunction(LUA, "DiscordStart", Guarded<DiscordStart>);
	SetFunction(LUA, "DiscordSetActivity", Guarded<DiscordSetActivity>);
	SetFunction(LUA, "DiscordClear", Guarded<DiscordClear>);
	SetFunction(LUA, "DiscordState", Guarded<DiscordState>);
	SetFunction(LUA, "DiscordLastError", Guarded<DiscordLastError>);
	SetFunction(LUA, "CrashReports", Guarded<CrashReports>);
	SetFunction(LUA, "Hardware", Guarded<Hardware>);
	SetFunction(LUA, "SkipMaterialReload", Guarded<SkipMaterialReload>);
	SetFunction(LUA, "RestoreMaterialReload", Guarded<RestoreMaterialReload>);
	SetFunction(LUA, "MaterialReloadState", Guarded<MaterialReloadState>);
	SetFunction(LUA, "ServerAllowed", Guarded<ServerAllowed>);
	SetFunction(LUA, "LoadingDone", Guarded<LoadingDone>);
	SetFunction(LUA, "Notify", Guarded<Notify>);
	SetFunction(LUA, "SetNotifyEnabled", Guarded<SetNotifyEnabled>);
	SetFunction(LUA, "NotifyEnabled", Guarded<NotifyEnabled>);
	SetFunction(LUA, "NotifyCatalogue", Guarded<NotifyCatalogue>);
	SetFunction(LUA, "TimelineEvent", Guarded<TimelineEvent>);
	SetFunction(LUA, "ExpectRestart", Guarded<ExpectRestart>);
	SetFunction(LUA, "Capabilities", Guarded<Capabilities>);
	SetFunction(LUA, "Request", Guarded<Request>);
	SetFunction(LUA, "MulticoreManaged", Guarded<MulticoreManaged>);

	LUA->SetField(-2, "meowy");
	LUA->Pop();

#ifdef _WIN32
	notify_toast::Configure(DataDir());
	// Without the menu state (the pack didn't start with the game), nothing has
	// said whether the player turned Discord status off: their saved setting and
	// the policy, read as the menu reads them, say.
	if (!startup_hook::MenuLoaded())
		discord::SetAllowed(!DiscordOffSaved());
#endif

	// Client Lua starting is the start of the join's longest stage, and the
	// menu can't report it: the game's main thread is busy until it's over.
	loading_screen::ClientLuaStarted();

#ifdef _WIN32
	// Loaded by our server's client Lua without having started with the game:
	// a Garry's Mod update (or a file check) put the stock menu.lua back. Put
	// the start-up line back for next time, unless the player turned it off.
	if (!startup_hook::MenuLoaded() && server_gate::Check() == server_gate::Result::Allowed)
	{
		const std::string did = startup_hook::Heal(GarrysModDir(), DataDir());
		if (did != "present" && did != "off")
		{
			LUA->PushSpecial(SPECIAL_GLOB);
			LUA->GetField(-1, "print");
			LUA->PushString(("[Meowy Client Pack] start-up line in lua/includes/menu.lua: " + did +
				(did == "added" ? " (a game update had removed it; the pack starts with the game again next time)" : "")).c_str());
			LUA->Call(1, 0);
			LUA->Pop();
		}
	}
	// Updates only start through the start-up stub (pack_versions.h), so without
	// "Start with the game" this copy stays as installed: say so once a start.
	// (The client realm doesn't load a downloaded copy itself: without the
	// stub's crash guard a broken update couldn't be rolled back.)
	static bool toldUpdates = false;
	if (!startup_hook::MenuLoaded() && !toldUpdates)
	{
		toldUpdates = true;
		pack_versions::Pointer pending;
		const bool waiting = pack_versions::ReadPointer(pack_versions::StatePath(DataDir(), L"pending"), &pending);
		LUA->PushSpecial(SPECIAL_GLOB);
		LUA->GetField(-1, "print");
		LUA->PushString((std::string("[Meowy Client Pack] ") + VERSION + " didn't start with the game, so it can't update itself"
			+ (waiting ? " (" + pending.version + " is downloaded and waiting)" : "")
			+ ". Turn on \"Start with the game\": run MeowyClientPack.exe again and leave it ticked.").c_str());
		LUA->Call(1, 0);
		LUA->Pop();
	}
#endif
	return 0;
}

int ClientOpen(ILuaBase* LUA)
{
	return OpenGuarded<ClientOpenBody>(LUA, "client");
}

int ClientClose(ILuaBase* LUA)
{
	(void)LUA;
	// The client realm closes as the player leaves the server (cancelled,
	// kicked or dropped before InitPostEntity put it back, too): the material
	// reload is never skipped for whatever is joined next. Unpinned (the pack
	// didn't start with the game), the DLL is freed after this, and with it the
	// only record of where the patch is. So no thread may run in an unpinned
	// copy without its own reference to the DLL (thread_util.h): the policy's
	// one-shot fetch and a toast worker hold one and keep the DLL mapped until
	// they end, and nothing here waits for them. Discord's worker is stopped
	// here with a bounded wait; one that doesn't stop in time holds its own
	// reference too.
	engine_patches::RestoreMaterialReload();
	discord::Shutdown();
	g_discordByServer = false;
	// No more notifications; the badge and the toasts' click handlers go.
	notify_toast::Shutdown();
	return 0;
}
}

// The client realm's entry points, also for an installed copy handing over (HandOver).
GMOD_DLL_EXPORT int meowy_client_open(ILuaBase* LUA) { return ClientOpen(LUA); }
GMOD_DLL_EXPORT int meowy_client_close(ILuaBase* LUA) { return ClientClose(LUA); }

GMOD_MODULE_OPEN()
{
#ifdef _WIN32
	if (ClientFn other = HandOver("meowy_client_open"))
		return other(LUA);
#endif
	return ClientOpen(LUA);
}

#ifdef _WIN32
namespace
{
// The menu realm's open (meowy_menu_open, below).
int MenuOpenBody(ILuaBase* LUA)
{
	// The kill switch first (policy.h): the policy kept from last time decides
	// this start; a newer one is fetched in the background and applies to
	// settings at once (meowy.Setting) and to the whole pack from the next start.
	policy::StartFetching(PolicyDir(), policy::Fetch::Periodic);
	const bool allowed = PolicyAllows();

	LUA->PushSpecial(SPECIAL_GLOB);
	LUA->CreateTable();
	LUA->PushString(VERSION);
	LUA->SetField(-2, "VERSION");
	// The site this build belongs to (brand.h), so no menu Lua spells it out.
	LUA->PushString(MEOWY_BRAND_SITE);
	LUA->SetField(-2, "SITE");
	LUA->PushString("menu");
	LUA->SetField(-2, "REALM");
	SetFunction(LUA, "PolicyState", Guarded<PolicyState>);
	SetFunction(LUA, "DiscordAllow", Guarded<DiscordAllow>);
	SetFunction(LUA, "DiscordAnywhere", Guarded<DiscordAnywhere>);
	SetFunction(LUA, "DiscordByServer", Guarded<DiscordByServer>);
	SetFunction(LUA, "DiscordStatus", Guarded<DiscordStatus>);
	SetFunction(LUA, "TimelineMode", Guarded<TimelineMode>);
	SetFunction(LUA, "UpdaterStart", Guarded<UpdaterStart>);
	SetFunction(LUA, "UpdaterState", Guarded<UpdaterState>);
	SetFunction(LUA, "UpdaterReady", Guarded<UpdaterReady>);
	if (!allowed)
	{
		// This version is revoked or too old, not the whole pack: a fixed one may
		// come, unless the player turned updates off (each check reads that too).
		if (policy::Effective().packEnabled && !pack_versions::UpdatesOff(DataDir()))
			updater::Start(DataDir(), VERSION, StubVersion());
		LUA->SetField(-2, "meowy");
		LUA->Pop();
		PrintLine(LUA, PolicyOffLine());
		return 0;
	}
	startup_hook::NoteMenuLoaded();
	// The saved Discord switch from the start, so it holds even if the menu
	// Lua that applies it (resilience.lua) didn't load.
	discord::SetAllowed(!DiscordOffSaved());
	SetFunction(LUA, "StartupHook", Guarded<StartupHookState>);
	SetFunction(LUA, "SetStartupHook", Guarded<SetStartupHook>);
	SetFunction(LUA, "LoadingTarget", Guarded<LoadingTarget>);
	SetFunction(LUA, "LoadingHeadsUp", Guarded<LoadingHeadsUp>);
	SetFunction(LUA, "LoadingTargetState", Guarded<LoadingTargetState>);
	SetFunction(LUA, "LoadingBegin", Guarded<LoadingBegin>);
	SetFunction(LUA, "LoadingBeginOther", Guarded<LoadingBeginOther>);
	SetFunction(LUA, "LoadingDetails", Guarded<LoadingDetails>);
	SetFunction(LUA, "LoadingStatus", Guarded<LoadingStatus>);
	SetFunction(LUA, "LoadingHint", Guarded<LoadingHint>);
	SetFunction(LUA, "BenchSave", Guarded<BenchSave>);
	SetFunction(LUA, "LoadingCancelRequested", Guarded<LoadingCancelRequested>);
	SetFunction(LUA, "LoadingInGame", Guarded<LoadingInGame>);
	SetFunction(LUA, "LoadingEnd", Guarded<LoadingEnd>);
	SetFunction(LUA, "JoinLoading", Guarded<JoinLoading>);
	SetFunction(LUA, "FastDlStatus", Guarded<FastDlStatus>);
	SetFunction(LUA, "FastDl", Guarded<FastDl>);
	SetFunction(LUA, "LoadingPrewarm", Guarded<LoadingPrewarm>);
	SetFunction(LUA, "LoadingPark", Guarded<LoadingPark>);
	SetFunction(LUA, "ServerRepFetch", Guarded<ServerRepFetch>);
	SetFunction(LUA, "ServerRepTake", Guarded<ServerRepTake>);
	SetFunction(LUA, "ServerRepReport", Guarded<ServerRepReport>);
	SetFunction(LUA, "QueryPlayers", Guarded<QueryPlayers>);
	SetFunction(LUA, "TakePlayers", Guarded<TakePlayers>);
	SetFunction(LUA, "IsOurServer", Guarded<IsOurServer>);
	SetFunction(LUA, "ServerGrants", Guarded<ServerGrants>);
	SetFunction(LUA, "ServerGrantSet", Guarded<ServerGrantSet>);
	SetFunction(LUA, "ServerGrantDismiss", Guarded<ServerGrantDismiss>);
	SetFunction(LUA, "ServerRequestsAllow", Guarded<ServerRequestsAllow>);
	SetFunction(LUA, "OurServerAddress", Guarded<OurServerAddress>);
	SetFunction(LUA, "ServerNow", Guarded<ServerNow>);
	SetFunction(LUA, "MenuShellJs", Guarded<MenuShellJs>);
	SetFunction(LUA, "OtherServerAddress", Guarded<OtherServerAddress>);
	SetFunction(LUA, "StatusCaptureBegin", Guarded<StatusCaptureBegin>);
	SetFunction(LUA, "StatusCaptureEnd", Guarded<StatusCaptureEnd>);
	SetFunction(LUA, "ServerRepNote", Guarded<ServerRepNote>);
	SetFunction(LUA, "DataSandbox", Guarded<DataSandbox>);
	SetFunction(LUA, "DataSandboxDescribe", Guarded<DataSandboxDescribe>);
	SetFunction(LUA, "ResilienceWatch", Guarded<ResilienceWatch>);
	SetFunction(LUA, "ResilienceRestartExpected", Guarded<ResilienceRestartExpected>);
	SetFunction(LUA, "ResilienceLastDisconnect", Guarded<ResilienceLastDisconnect>);
	SetFunction(LUA, "ResilienceClearRestart", Guarded<ResilienceClearRestart>);
	SetFunction(LUA, "ResilienceProbe", Guarded<ResilienceProbe>);
	SetFunction(LUA, "ResilienceProbeResult", Guarded<ResilienceProbeResult>);
	SetFunction(LUA, "ResilienceSteamOnline", Guarded<ResilienceSteamOnline>);
	SetFunction(LUA, "ResilienceSettingsRead", Guarded<ResilienceSettingsRead>);
	SetFunction(LUA, "ResilienceSettingsWrite", Guarded<ResilienceSettingsWrite>);
	SetFunction(LUA, "MenuSettingsRead", Guarded<MenuSettingsRead>);
	SetFunction(LUA, "MenuSettingsWrite", Guarded<MenuSettingsWrite>);
	SetFunction(LUA, "MenuFileRead", Guarded<MenuFileRead>);
	SetFunction(LUA, "HookReport", Guarded<HookReport>);
	SetFunction(LUA, "ContentShare", Guarded<ContentShare>);
	SetFunction(LUA, "MenuFileWrite", Guarded<MenuFileWrite>);
	SetFunction(LUA, "SetMulticoreManaged", Guarded<SetMulticoreManaged>);
	SetFunction(LUA, "FastClientDb", Guarded<FastClientDb>);
	SetFunction(LUA, "ClientDbMode", Guarded<ClientDbMode>);
	// The Vulkan renderer: only where it's offered (64-bit gmod.exe in bin\win64).
	if (!DxvkPaths().dll.empty())
	{
		SetFunction(LUA, "Dxvk", Guarded<Dxvk>);
		SetFunction(LUA, "DxvkPlayerChose", Guarded<DxvkPlayerChose>);
		SetFunction(LUA, "DxvkTripped", Guarded<DxvkTripped>);
		SetFunction(LUA, "DxvkNote", Guarded<DxvkNote>);
		SetFunction(LUA, "DxvkState", Guarded<DxvkState>);
	}
	SetFunction(LUA, "MulticoreGuardAtExit", Guarded<MulticoreGuardAtExit>);
	SetFunction(LUA, "CrashSince", Guarded<CrashSince>);
	SetFunction(LUA, "LastCrash", Guarded<LastCrash>);
	SetFunction(LUA, "LaunchOptions", Guarded<LaunchOptions>);
	SetFunction(LUA, "ResilienceSession", Guarded<ResilienceSession>);
	SetFunction(LUA, "ResilienceCrashedSession", Guarded<ResilienceCrashedSession>);
	SetFunction(LUA, "PrewarmBeginJoin", Guarded<PrewarmBeginJoin>);
	SetFunction(LUA, "PrewarmEndJoin", Guarded<PrewarmEndJoin>);
	SetFunction(LUA, "PrewarmRecorded", Guarded<PrewarmRecorded>);
	SetFunction(LUA, "PrewarmForget", Guarded<PrewarmForget>);
	SetFunction(LUA, "PrewarmStart", Guarded<PrewarmStart>);
	SetFunction(LUA, "PrewarmWorkshop", Guarded<PrewarmWorkshop>);
	SetFunction(LUA, "WorkshopItemState", Guarded<WorkshopItemState>);
	SetFunction(LUA, "WorkshopItemProgress", Guarded<WorkshopItemProgress>);
	SetFunction(LUA, "WorkshopCheckStart", Guarded<WorkshopCheckStart>);
	SetFunction(LUA, "WorkshopCheckTake", Guarded<WorkshopCheckTake>);
	SetFunction(LUA, "ContentAsk", Guarded<ContentAsk>);
	SetFunction(LUA, "ContentTake", Guarded<ContentTake>);
	SetFunction(LUA, "ContentState", Guarded<ContentState>);
	SetFunction(LUA, "RulesAsk", Guarded<RulesAsk>);
	SetFunction(LUA, "RulesTake", Guarded<RulesTake>);
	SetFunction(LUA, "PrewarmCancel", Guarded<PrewarmCancel>);
	SetFunction(LUA, "ConsoleCaptureStart", Guarded<ConsoleCaptureStart>);
	SetFunction(LUA, "ConsoleRead", Guarded<ConsoleRead>);
	SetFunction(LUA, "ConsoleState", Guarded<ConsoleState>);
	SetFunction(LUA, "ConsoleRun", Guarded<ConsoleRun>);
	SetFunction(LUA, "ConsoleFileRead", Guarded<ConsoleFileRead>);
	SetFunction(LUA, "ConsoleFileWrite", Guarded<ConsoleFileWrite>);
	SetFunction(LUA, "MaskPaths", Guarded<MaskPathsLua>);
	SetFunction(LUA, "ConsoleSaveLog", Guarded<ConsoleSaveLog>);
	SetFunction(LUA, "ServerQueryStart", Guarded<ServerQueryStart>);
	SetFunction(LUA, "ServerQueryTake", Guarded<ServerQueryTake>);
	SetFunction(LUA, "ServerQueryCancel", Guarded<ServerQueryCancel>);
	SetFunction(LUA, "ServerQueryState", Guarded<ServerQueryState>);
	SetFunction(LUA, "ServerIndexFetch", Guarded<ServerIndexFetch>);
	SetFunction(LUA, "ServerIndexTake", Guarded<ServerIndexTake>);
	SetFunction(LUA, "ServerHistoryFetch", Guarded<ServerHistoryFetch>);
	SetFunction(LUA, "ServerHistoryTake", Guarded<ServerHistoryTake>);
	SetFunction(LUA, "MapSearchFetch", Guarded<MapSearchFetch>);
	SetFunction(LUA, "ContentSharedFetch", Guarded<ContentSharedFetch>);
	SetFunction(LUA, "ContentSharedTake", Guarded<ContentSharedTake>);
	SetFunction(LUA, "MapSearchTake", Guarded<MapSearchTake>);
	SetFunction(LUA, "SteamWorkshopLog", Guarded<SteamWorkshopLog>);
	SetFunction(LUA, "ServerIndexState", Guarded<ServerIndexState>);
	SetFunction(LUA, "PingMemoryLoad", Guarded<PingMemoryLoad>);
	SetFunction(LUA, "PingMemorySave", Guarded<PingMemorySave>);
	SetFunction(LUA, "PartyAvailable", Guarded<PartyAvailable>);
	SetFunction(LUA, "PartyStart", Guarded<PartyStart>);
	SetFunction(LUA, "PartyCreate", Guarded<PartyCreate>);
	SetFunction(LUA, "PartyJoin", Guarded<PartyJoin>);
	SetFunction(LUA, "PartyLeave", Guarded<PartyLeave>);
	SetFunction(LUA, "PartyInviteDialog", Guarded<PartyInviteDialog>);
	SetFunction(LUA, "PartyInvite", Guarded<PartyInvite>);
	SetFunction(LUA, "PartyInviteToServer", Guarded<PartyInviteToServer>);
	SetFunction(LUA, "PartySet", Guarded<PartySet>);
	SetFunction(LUA, "PartyState", Guarded<PartyState>);
	SetFunction(LUA, "PartyPoll", Guarded<PartyPoll>);
	SetFunction(LUA, "PartyFriends", Guarded<PartyFriends>);
	SetFunction(LUA, "PartyStatus", Guarded<PartyStatus>);
	SetFunction(LUA, "PrewarmState", Guarded<PrewarmState>);
	SetFunction(LUA, "PakCache", Guarded<PakCache>);
	SetFunction(LUA, "PakCacheState", Guarded<PakCacheState>);
	SetFunction(LUA, "ConfigBackup", Guarded<ConfigBackup>);
	SetFunction(LUA, "ConfigBackups", Guarded<ConfigBackups>);
	SetFunction(LUA, "ConfigRestore", Guarded<ConfigRestore>);
	SetFunction(LUA, "ConfigRestoreDone", Guarded<ConfigRestoreDone>);
	SetFunction(LUA, "JoinBoost", Guarded<JoinBoost>);
	SetFunction(LUA, "CvarHold", Guarded<CvarHold>);
	SetFunction(LUA, "CvarRelease", Guarded<CvarRelease>);
	SetFunction(LUA, "CvarHeld", Guarded<CvarHeld>);
	SetFunction(LUA, "JoinBoostState", Guarded<JoinBoostState>);
	SetFunction(LUA, "LastServerMark", Guarded<LastServerMark>);
	SetFunction(LUA, "LastServer", Guarded<LastServer>);
	SetFunction(LUA, "LastServerForget", Guarded<LastServerForget>);
	SetFunction(LUA, "DoctorFacts", Guarded<DoctorFacts>);
	SetFunction(LUA, "DoctorOpen", Guarded<DoctorOpen>);
	SetFunction(LUA, "StorageScan", Guarded<StorageScan>);
	SetFunction(LUA, "StorageState", Guarded<StorageState>);
	SetFunction(LUA, "StorageClean", Guarded<StorageClean>);
	SetFunction(LUA, "StorageCleanState", Guarded<StorageCleanState>);
	SetFunction(LUA, "AudioChanges", Guarded<AudioChanges>);
	SetFunction(LUA, "AudioState", Guarded<AudioState>);
	SetFunction(LUA, "FastLuaLookup", Guarded<FastLuaLookup>);
	SetFunction(LUA, "FastLuaLookupState", Guarded<FastLuaLookupState>);
	SetFunction(LUA, "FastLuaLookupNewJoin", Guarded<FastLuaLookupNewJoin>);
	SetFunction(LUA, "FastLuaFind", Guarded<FastLuaFind>);
	SetFunction(LUA, "FastLuaFindState", Guarded<FastLuaFindState>);
	SetFunction(LUA, "FastFonts", Guarded<FastFonts>);
	SetFunction(LUA, "FastFontsState", Guarded<FastFontsState>);
	SetFunction(LUA, "MouseConfine", Guarded<MouseConfine>);
	SetFunction(LUA, "MouseConfineState", Guarded<MouseConfineState>);
	SetFunction(LUA, "FastFileChecks", Guarded<FastFileChecks>);
	SetFunction(LUA, "FastFileChecksActive", Guarded<FastFileChecksActive>);
	SetFunction(LUA, "FileProbes", Guarded<FileProbes>);
	SetFunction(LUA, "FileProbesAnswer", Guarded<FileProbesAnswer>);
	SetFunction(LUA, "FileProbesWatch", Guarded<FileProbesWatch>);
	SetFunction(LUA, "ReadAhead", Guarded<ReadAhead>);
	SetFunction(LUA, "JoinLuaTune", Guarded<JoinLuaTune>);
	SetFunction(LUA, "FileProbesCount", Guarded<FileProbesCount>);
	SetFunction(LUA, "FileProbesState", Guarded<FileProbesState>);
	SetFunction(LUA, "FileProbesRecent", Guarded<FileProbesRecent>);
	SetFunction(LUA, "ShaderCount", Guarded<ShaderCount>);
	SetFunction(LUA, "VbRecycle", Guarded<VbRecycle>);
	SetFunction(LUA, "VbRecycleState", Guarded<VbRecycleState>);
	SetFunction(LUA, "FastWorkshop", Guarded<FastWorkshop>);
	SetFunction(LUA, "FastWorkshopState", Guarded<FastWorkshopState>);
	SetFunction(LUA, "FastWorkshopLog", Guarded<FastWorkshopLog>);
	SetFunction(LUA, "ShaderCountState", Guarded<ShaderCountState>);
	SetFunction(LUA, "ShaderWarm", Guarded<ShaderWarm>);
	SetFunction(LUA, "ShaderWarmAllowed", Guarded<ShaderWarmAllowed>);
	SetFunction(LUA, "ShaderWarmSave", Guarded<ShaderWarmSave>);
	SetFunction(LUA, "FastFileChecksState", Guarded<FastFileChecksState>);
	SetFunction(LUA, "HitchSampler", Guarded<HitchSampler>);
	SetFunction(LUA, "HitchBeat", Guarded<HitchBeat>);
	SetFunction(LUA, "HitchIdle", Guarded<HitchIdle>);
	SetFunction(LUA, "HitchLast", Guarded<HitchLast>);
	SetFunction(LUA, "FileOpenWatch", Guarded<FileOpenWatch>);
	SetFunction(LUA, "FileOpenCount", Guarded<FileOpenCount>);
	SetFunction(LUA, "FileOpenRecent", Guarded<FileOpenRecent>);
	SetFunction(LUA, "SkipMaterialReloadAnyServer", Guarded<SkipMaterialReloadAnyServer>);
	SetFunction(LUA, "RestoreMaterialReload", Guarded<RestoreMaterialReload>);
	SetFunction(LUA, "MaterialReloadState", Guarded<MaterialReloadState>);
	SetFunction(LUA, "LauncherState", Guarded<LauncherState>);
	SetFunction(LUA, "LauncherTakeJoin", Guarded<LauncherTakeJoin>);
	LUA->SetField(-2, "meowy");

	// data/ was put right by the start-up stub (data_sandbox::Recover, under its
	// crash guard) before this was loaded.
	connect_watch::Start();
	fastdl_misses::Init(DataDir());
	launcher_pipe::Start(VERSION);

	const std::string resilienceLua = ResilienceChunk();
	// meowy.Setting first (settings.lua): every other chunk creates its settings with it.
	const std::string settingsLua = ResourceText(IDR_SETTINGS_LUA);
	// The hook registry next (hooks_logic.lua as `HooksLogic`, then hooks.lua):
	// the chunks after it ask it before they install a hook.
	const std::string hooksLogic = ResourceText(IDR_HOOKS_LOGIC_LUA);
	const std::string hooksGlue = ResourceText(IDR_HOOKS_LUA);
	const std::string hooksLua = hooksLogic.empty() || hooksGlue.empty() ? std::string()
		: "local HooksLogic = (function()\n" + hooksLogic + "\nend)()\n" + hooksGlue;
	// The frame recorder (frames_logic.lua as `FramesLogic`, then frames.lua).
	const std::string framesLogic = ResourceText(IDR_FRAMES_LOGIC_LUA);
	const std::string framesGlue = ResourceText(IDR_FRAMES_LUA);
	const std::string framesLua = framesLogic.empty() || framesGlue.empty() ? std::string()
		: "local FramesLogic = (function()\n" + framesLogic + "\nend)()\n" + framesGlue;
	for (const auto& chunk : { std::make_pair(settingsLua.c_str(), "meowy_client_pack/settings"),
		std::make_pair(hooksLua.c_str(), "meowy_client_pack/hooks"),
		std::make_pair(framesLua.c_str(), "meowy_client_pack/frames"),
		std::make_pair(kMenuLua, "meowy_client_pack/menu"),
		std::make_pair(kServerListLua, "meowy_client_pack/serverlist"),
		std::make_pair(resilienceLua.c_str(), "meowy_client_pack/resilience"),
		std::make_pair(launcher_pipe::kLua, "meowy_client_pack/launcher") })
	{
		if (!*chunk.first)
			continue;
		LUA->GetField(-1, "RunString");
		if (LUA->IsType(-1, Type::Function))
		{
			LUA->PushString(chunk.first);
			LUA->PushString(chunk.second);
			LUA->Call(2, 0);
		}
		else
		{
			LUA->Pop();
		}
	}

	// Settings → Apps shows the running version, also after an in-game update.
	apps_entry::RefreshVersion(apps_entry::kKey, VERSION);

	LUA->GetField(-1, "print");
	if (LUA->IsType(-1, Type::Function))
	{
		std::string msg = std::string("[Meowy Client Pack] ") + VERSION + " started with the game";
		LUA->PushString(msg.c_str());
		LUA->Call(1, 0);
	}
	else
	{
		LUA->Pop();
	}
	LUA->Pop();
	return 0;
}
}

// Menu-state entry point, called by gmsv_meowy_boot when the game starts
// (src/boot/boot.cpp). Only the version is exposed there for now; the menu
// realm is where the join features (our loading screen) will live.
GMOD_DLL_EXPORT int meowy_menu_open(ILuaBase* LUA)
{
	// The client realm's require("meowy") gets this same DLL and frees it when
	// the player leaves a server. Pinned, it stays loaded for the menu realm.
	HMODULE self = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
		reinterpret_cast<LPCWSTR>(&meowy_menu_open), &self);
	return OpenGuarded<MenuOpenBody>(LUA, "menu");
}

// The process is ending the normal way (ExitProcess: `reserved` is set; a
// FreeLibrary of an unpinned client-realm copy leaves it null). The menu state
// has no dependable "the game is closing" hook, so this is where multicore
// rendering's crash guard learns of a clean exit (multicore.h). A crash ends
// the process without getting here. Only file calls run here (a listing of
// crashes\ and one small write), and only when the menu armed it. Other
// threads are gone by now; nothing here waits on one.
BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_DETACH && reserved != nullptr)
		multicore::AtProcessExit();
	return TRUE;
}
#endif

GMOD_MODULE_CLOSE()
{
#ifdef _WIN32
	if (ClientFn other = HandOver("meowy_client_close"))
		return other(LUA);
#endif
	return ClientClose(LUA);
}
