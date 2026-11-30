// lua_profile: how a join's Lua samples are named and grouped.

#include "../src/lua_profile.h"

#include <cstdio>
#include <string>

using namespace lua_profile::detail;

static int g_failed = 0;
static void Check(bool ok, const char* what)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		++g_failed;
}

int main()
{
	Check(FileOf("@addons/darkrpmodification/lua/darkrp_customthings/jobs.lua:212") == "addons/darkrpmodification/lua/darkrp_customthings/jobs.lua",
		"file: the chunk name without @ and the line");
	Check(FileOf("@lua/includes/init.lua") == "lua/includes/init.lua", "file: no line");
	Check(FileOf("[C]:-1") == "[C]:-1" && FileOf("[C]") == "[C]", "file: C frames stay as they are");
	Check(FileOf("@gamemodes\\darkrp\\gamemode\\cl_init.lua:5") == "gamemodes/darkrp/gamemode/cl_init.lua", "file: forward slashes");
	Check(FileOf("=stdin:3") == "stdin", "file: a = chunk name");
	Check(FileOf("@C:/x/y.lua:9") == "C:/x/y.lua", "file: a drive colon stays");

	Check(OwnerOf("addons/pixel-hud/lua/autorun/client/x.lua") == "addons/pixel-hud", "owner: a legacy addon");
	Check(OwnerOf("gamemodes/darkrp/gamemode/cl_init.lua") == "gamemodes/darkrp", "owner: a gamemode");
	Check(OwnerOf("lua/autorun/client/y.lua") == "lua", "owner: lua/");
	Check(OwnerOf("addons/x") == "addons/x" && OwnerOf("[C]") == "[C]", "owner: odd names stay");

	const auto top = Top({ { "b", 5 }, { "a", 5 }, { "c", 9 }, { "d", 1 } }, 3);
	Check(top.size() == 3 && top[0].name == "c" && top[1].name == "a" && top[2].name == "b", "top: biggest first, ties by name, cut");
	Check(Top({}, 5).empty(), "top: nothing from nothing");

	Check(lua_profile::End().empty(), "end: nothing when it never started");

	std::printf("%s (%d failed)\n", g_failed ? "FAILED" : "all passed", g_failed);
	return g_failed ? 1 : 0;
}
