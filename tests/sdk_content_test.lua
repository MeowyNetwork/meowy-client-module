-- The server SDK's content advert (sdk/meowy_content), no game:
--   lua tests/sdk_content_test.lua        (from the repository root; Lua 5.1+)
-- What the addon publishes is read back with the pack's own parser
-- (src/lua/content_logic.lua), so the two can't drift apart.
local here = (arg and arg[0] or ""):match("^(.*)[/\\]") or "."
local FILE = here .. "/../sdk/meowy_content/lua/autorun/!!!meowy_content.lua"
local Content = dofile(here .. "/../src/lua/content_logic.lua")

SERVER, CLIENT = true, false
FCVAR_NOTIFY, FCVAR_DONTRECORD = 256, 131072

local LOG = {}
function MsgN(...)
	local parts = {}
	for _, v in ipairs({ ... }) do parts[#parts + 1] = tostring(v) end
	LOG[#LOG + 1] = table.concat(parts)
end

local CVARS = {}
function CreateConVar(name, value, flags)
	local cv = CVARS[name] or { value = value, flags = flags, sets = 0 }
	function cv:GetString() return self.value end
	function cv:SetString(v) self.value = v self.sets = self.sets + 1 end
	CVARS[name] = cv
	return cv
end

local HOOKS, COMMANDS, LATER, NAMED = {}, {}, {}, {}
hook = { Add = function(ev, id, fn) HOOKS[ev] = HOOKS[ev] or {} HOOKS[ev][id] = fn end }
concommand = { Add = function(name, fn) COMMANDS[name] = fn end }
timer = {
	Simple = function(_, fn) LATER[#LATER + 1] = fn end,
	Create = function(name, _, _, fn) NAMED[name] = fn end,
}
local function runLater() local l = LATER LATER = {} for _, fn in ipairs(l) do fn() end end
function IsValid(v) return v ~= nil end

local ADDED = {}
resource = { AddWorkshop = function(id) ADDED[#ADDED + 1] = id end }
local GAMEMODES = { { name = "sandbox", workshopid = "" }, { name = "darkrp", workshopid = "248302805" } }
engine = { GetGamemodes = function() return GAMEMODES end, ActiveGamemode = function() return "darkrp" end }

local failures, count = 0, 0
local function check(name, got, want)
	count = count + 1
	if got ~= want then
		failures = failures + 1
		print(("FAIL %s: got %s, want %s"):format(name, tostring(got), tostring(want)))
	end
end

dofile(FILE)
local M = MeowyContent
local cvar = CVARS.meowy_content

check("convar made", cvar ~= nil, true)
check("convar is FCVAR_NOTIFY (in A2S_RULES)", cvar and type(cvar.flags) == "table" and cvar.flags[1] == FCVAR_NOTIFY, true)
check("empty until the map has loaded", cvar.value, "")

-- Every call after this file is recorded, and still reaches the engine as it was made.
resource.AddWorkshop("3791005669")
resource.AddWorkshop("3791005866")
resource.AddWorkshop(3706313781)          -- a number, as some addons pass it
resource.AddWorkshop("3791005669")        -- twice
resource.AddWorkshop("not an id")
check("the engine still gets every call", #ADDED, 5)
check("the engine gets the caller's value", ADDED[3], 3706313781)

HOOKS.InitPostEntity["MeowyContent.Publish"]()
check("published on the next tick, not before", cvar.value, "")
resource.AddWorkshop("2299543771")        -- another InitPostEntity hook's, same tick
runLater()
check("advert", cvar.value, "1;ws=3791005669,3791005866,3706313781,2299543771,248302805")
check("log line", LOG[#LOG], "[meowy_content] advert: 5 Workshop items, " .. #cvar.value .. " bytes")

-- The pack reads exactly what was published.
local parsed = Content.parseAdvert(cvar.value)
check("the pack's parser takes it", parsed ~= nil and table.concat(parsed.ids, ","), "3791005669,3791005866,3706313781,2299543771,248302805")
check("nothing is deferred", parsed ~= nil and next(parsed.deferred), nil)

-- Publishing again with nothing new doesn't touch the convar (a change is announced in chat).
local sets = cvar.sets
M.Publish()
check("unchanged: not set again", cvar.sets, sets)

-- A late call: published again once the calls stop.
check("no republish pending yet", NAMED["MeowyContent.Republish"], nil)
resource.AddWorkshop("2328355906")
check("late call: republish pending", NAMED["MeowyContent.Republish"] ~= nil, true)
NAMED["MeowyContent.Republish"]()
check("late call: in the advert", cvar.value, "1;ws=3791005669,3791005866,3706313781,2299543771,2328355906,248302805")

-- An item the server's Lua names itself: in the advert, not passed to the engine.
NAMED["MeowyContent.Republish"] = nil
local engineCalls = #ADDED
M.Add(104607228)
check("Add: the engine isn't called", #ADDED, engineCalls)
check("Add: republish pending", NAMED["MeowyContent.Republish"] ~= nil, true)
NAMED["MeowyContent.Republish"]()
check("Add: in the advert", cvar.value:find(",104607228,", 1, true) ~= nil, true)

-- A reload keeps the list and doesn't wrap the wrapper.
local wrapped = resource.AddWorkshop
dofile(FILE)
check("reload: same wrapper", resource.AddWorkshop, wrapped)
resource.AddWorkshop("1907060869")
check("reload: one record per call", #M.ids, 9)
check("reload: the engine gets it once", #ADDED, engineCalls + 1)

-- Build's rules, each checked against the pack's parser.
check("build: none", M.Build({}), "")
check("build: junk only", M.Build({ "x", "0", "007", "-5", "1.5e+09" }), "")
check("build: 2^64-1", M.Build({ "18446744073709551615" }), "1;ws=18446744073709551615")
check("build: over 2^64-1 dropped, as the pack drops it", M.Build({ "18446744073709551616" }), "")
check("build: 21 digits dropped", M.Build({ "100000000000000000000" }), "")
local many = {}
for i = 1, 300 do many[i] = tostring(100000 + i) end
local capped = M.Build(many)
check("build: capped at MAX_ITEMS", select(2, capped:gsub(",", ",")) + 1, M.MAX_ITEMS)
check("build: the cap is the pack's", M.MAX_ITEMS, Content.MAX_ITEMS)
check("build: the pack reads every one", #Content.parseAdvert(capped).ids, M.MAX_ITEMS)
local long = {}
for i = 1, 300 do long[i] = "1844674407370955" .. string.format("%04d", i) end
local longAdvert = M.Build(long)
check("build: within MAX_LEN", #longAdvert <= M.MAX_LEN, true)
check("build: MAX_LEN fits what the pack takes", M.MAX_LEN <= Content.MAX_VALUE, true)
check("build: the pack reads a full-length one", Content.parseAdvert(longAdvert) ~= nil, true)
check("build: printable ASCII only", longAdvert:find("[^%d;,=%a]") == nil, true)

-- No gamemode item: nothing added for it.
GAMEMODES[2].workshopid = "0"
check("gamemode without an item", M.GamemodeItem(), nil)
engine.GetGamemodes = function() error("no") end
check("gamemode list failing", M.GamemodeItem(), nil)

-- Status: server console only.
LOG = {}
COMMANDS.meowy_content_status({})
check("status: not for players", #LOG, 0)
COMMANDS.meowy_content_status(nil)
check("status: console", LOG[1] ~= nil and LOG[1]:find("meowy_content = \"1;ws=", 1, true) ~= nil, true)

-- On a client the file does nothing.
SERVER, CLIENT = false, true
MeowyContent = nil
dofile(FILE)
check("client: nothing", MeowyContent, nil)

print(("%d checks, %d failed"):format(count, failures))
if failures > 0 then os.exit(1) end
