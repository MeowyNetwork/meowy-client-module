-- Connection resilience: the decisions, as pure functions (no GMod API), so
-- they can be tested with a plain Lua interpreter (tests/resilience_logic_test.lua).
-- Lua 5.1 compatible: Garry's Mod runs LuaJIT.
--
-- The menu glue (resilience.lua) supplies only native facts and our own
-- server's word, never text:
--   * the server we were on: the engine's own net-channel address (server_gate),
--     recorded while connected, never a string a server's Lua could set;
--   * the engine's last sample of that connection before it went away, taken
--     every frame: INetChannelInfo::IsTimingOut and GetTimeSinceLastReceived
--     (nil when they couldn't be read);
--   * whether our server had said it was about to restart (meowy.ExpectRestart,
--     callable only while connected to our server).
-- The server went silent before the connection ended: a drop, rejoin. Packets
-- were still flowing when it ended: a kick, ban, quit or map change, never
-- rejoin, unless our server had said it was restarting. Even then the end
-- only counts as the restart once the server is seen going down (it stops
-- answering): a server that keeps answering wasn't restarting, and the player
-- left, was kicked or joined another server during the notice.

local M = {}

M.BACKOFF = { 2, 4, 8, 15, 30 }   -- seconds before each try; the last repeats
M.JITTER = 0.3                    -- each delay +-30%
M.CAP = { timeout = 180, restart = 300, steam = 300 }   -- seconds from the drop, then give up
                                                         -- (steam: once the server answered but Steam was offline)
M.MAX_FAILED_JOINS = 3            -- joins that failed in a row, then stop for good
M.MIN_SILENCE = 10                -- a real drop: the engine heard nothing for this long
M.JOIN_WAIT = 20                  -- a join that has no connection after this long got no answer
M.JOIN_RETRY = 3                  -- seconds before trying again after a failed join
M.UP_WAIT = 15                    -- a restart's server still answering this long after the end: not a restart
M.TIMEOUT_CL = "60"               -- cl_timeout while the player has opted in
M.DEFAULT_CL_TIMEOUT = "30"       -- the engine's own cl_timeout

-- The engine had given up hearing from the server: timing out, and silent long enough.
local function silent(timingOut, silence)
	return timingOut == true and type(silence) == "number" and silence >= M.MIN_SILENCE
end

-- How the connection to our server ended. f = {
--   connectionEnded = true,  -- the engine's connection to our server went away
--   timingOut = bool|nil,    -- last sample before that: IsTimingOut
--   silence = number|nil,    -- last sample before that: seconds since a packet
--   restartExpected = bool,  -- our server had said it was restarting, still in force
-- }
-- Returns "timeout", "restart" or nil (final: no automatic rejoin), and for a
-- restart whether the server must be seen going down before any join (true
-- unless the connection itself had gone silent, which is a drop either way).
function M.classifyEnd(f)
	if type(f) ~= "table" or f.connectionEnded ~= true then return nil end
	local drop = silent(f.timingOut, f.silence)
	if f.restartExpected == true then return "restart", not drop end
	if drop then return "timeout", false end
	return nil
end

-- Why a rejoin attempt didn't get in. f = {
--   reachedOurs = bool,     -- the engine's connection to our server came up
--   timingOut, silence,     -- its last sample, if it did
--   waited = seconds,       -- how long the join had been going without a connection
-- }
-- "retry" when the server went silent, or never answered for JOIN_WAIT seconds;
-- "final" otherwise (turned away, kicked on the way in, the player cancelled).
function M.classifyJoinEnd(f)
	if type(f) ~= "table" then return "final" end
	if f.reachedOurs then
		return silent(f.timingOut, f.silence) and "retry" or "final"
	end
	if type(f.waited) == "number" and f.waited >= M.JOIN_WAIT then return "retry" end
	return "final"
end

-- The engine's reason for a join that ended before it had a connection
-- ("Disconnected: <reason>"). Right after a drop these clear up by
-- themselves (Steam still re-validating the old session, the network
-- settling): "retry". Anything else is the server turning the player down
-- (ban, whitelist, password): "final". Unknown (nil): nil, decided by the clock.
local PASSING = { "steam validation rejected", "bad server address", "timed out", "server is full",
	"no steam logon", "steam connection lost", "connection failed", "couldn't connect",
	"server is still starting up", "just getting some stuff ready" }
function M.classifyRefusal(reason)
	if type(reason) ~= "string" then return nil end
	local r = reason:lower()
	for _, p in ipairs(PASSING) do
		if r:find(p, 1, true) then return "retry" end
	end
	return "final"
end

-- gluapack turns joins away while a server that just (re)started is still
-- building its Lua pack: "The server is still starting up. Please try again in
-- a moment." And while it repacks after an autorefresh it kicks with its
-- gluapack_selfhost_kick_msg, which on Meowy Network reads "Sorry! We're just
-- getting some stuff ready - this server will be ready to join in a few
-- seconds, just rejoin!". Any join the player started that ends either way is
-- tried again, STARTUP_RETRY_DELAY seconds later, at most STARTUP_RETRY_MAX
-- times in a row for the same address (a streak older than STARTUP_RETRY_RESET
-- starts over).
M.STARTUP_RETRY_DELAY = 5
M.STARTUP_RETRY_MAX = 8
M.STARTUP_RETRY_RESET = 120
local STARTING_UP = { "server is still starting up", "just getting some stuff ready" }
function M.startingUp(reason)
	if type(reason) ~= "string" then return false end
	local r = reason:lower()
	for _, p in ipairs(STARTING_UP) do
		if r:find(p, 1, true) then return true end
	end
	return false
end
-- streak: { address, count, last } or nil. Returns the streak to keep, and
-- whether to try again now (after the delay) for a refusal of `address` at `now`.
function M.startupRetry(streak, address, now)
	if type(address) ~= "string" or address == "" then return streak, false end
	if not streak or streak.address ~= address or now - streak.last > M.STARTUP_RETRY_RESET then
		streak = { address = address, count = 0, last = now }
	end
	if streak.count >= M.STARTUP_RETRY_MAX then return streak, false end
	streak.count, streak.last = streak.count + 1, now
	return streak, true
end

-- Seconds before try n (1-based), with rand in [0, 1).
function M.delay(n, rand)
	local base = M.BACKOFF[math.min(math.max(n, 1), #M.BACKOFF)]
	local r = type(rand) == "number" and rand or 0.5
	return base * (1 + (r * 2 - 1) * M.JITTER)
end

-- One rejoin episode, after a drop classified as `mode` at time `now`.
-- needDown (classifyEnd's second value): no join until a probe has gone
-- unanswered. A restart needs it unless needDown is false.
function M.start(mode, now, rand, needDown)
	local s = { mode = mode, startedAt = now, attempt = 0, failedJoins = 0,
		needDown = mode == "restart" and needDown ~= false }
	return M.schedule(s, now, rand)
end

-- The cap for this episode: the mode's, or Steam's longer one once the pack
-- has waited for Steam (it may take minutes to log back on after a drop).
function M.capFor(s)
	local cap = M.CAP[s.mode] or 0
	if s.steamWait then cap = math.max(cap, M.CAP.steam) end
	return cap
end

local function gaveUp(s, now, extra)
	return "gave up after " .. math.floor(now - s.startedAt + 0.5) .. " s" .. (extra or "")
end

-- Stops the episode. kind: "gave_up" (the cap, joins that kept failing: the
-- card offers "Rejoin now"), "final" (a password, a join turned down: no
-- offer), "cancelled" (the player) or "not_restart" (the server never went
-- down: nothing to rejoin, and nothing to say).
function M.stop(s, why, kind)
	if not s.stopped then s.stopped, s.stopKind = why, kind or "gave_up" end
	return s
end

-- Whether the card should offer "Rejoin now" after this episode stopped.
function M.offerRejoin(s)
	return s.stopped ~= nil and s.stopKind == "gave_up"
end

-- Whether the card should say the episode stopped: not for the player's own
-- Cancel, nor for an end that turned out not to be the restart (the player
-- left, was kicked or joined another server: no reconnect was ever shown).
function M.announceStop(s)
	return s.stopped ~= nil and s.stopKind ~= "cancelled" and s.stopKind ~= "not_restart"
end

-- Whether the episode is still waiting to see the server go down (nothing is
-- shown meanwhile: it may not be a restart at all).
function M.confirmingDown(s)
	return s.needDown == true and not s.sawDown and not s.stopped
end

-- Plans the next try, or stops when it would come after the cap.
function M.schedule(s, now, rand)
	if s.stopped then return s end
	s.attempt = s.attempt + 1
	s.nextAt = now + M.delay(s.attempt, rand)
	if s.nextAt - s.startedAt > M.capFor(s) then M.stop(s, gaveUp(s, now)) end
	return s
end

-- The server was asked (A2S) whether it's up. Returns "join", "wait", "steam"
-- or "stop". answered: it replied; locked: the reply says it has a password;
-- steamOffline: Steam itself says it isn't logged on (a join would fail its
-- Steam check): "steam" means wait for Steam (onSteamCheck), not the server.
-- A restart (needDown) joins only after an unanswered probe: until then an
-- answer means "ask again soon", and still answering UP_WAIT seconds after the
-- end means it wasn't the restart: "stop", with nothing offered.
function M.onProbe(s, answered, locked, now, rand, steamOffline)
	if s.stopped then return "stop" end
	s.waitingFor = nil
	if not answered then
		s.sawDown = true
		s.waitingFor = "server"
		M.schedule(s, now, rand)
		return s.stopped and "stop" or "wait"
	end
	if locked then
		M.stop(s, "the server has a password", "final")   -- passwords are never stored or sent
		return "stop"
	end
	if s.needDown and not s.sawDown then
		if now - s.startedAt >= M.UP_WAIT then
			M.stop(s, "the server never went down: not a restart (left, kicked or joined elsewhere)", "not_restart")
			return "stop"
		end
		-- Not a try: the backoff starts once it's down.
		s.waitingFor, s.nextAt = "down", now + M.delay(1, rand)
		return "wait"
	end
	-- Past the cap, but a join already reached the server: MAX_FAILED_JOINS decides.
	if s.failedJoins == 0 and now - s.startedAt > M.capFor(s) then
		M.stop(s, gaveUp(s, now))
		return "stop"
	end
	if steamOffline == true then
		s.waitingFor, s.steamWait = "steam", true
		if now - s.startedAt > M.capFor(s) then
			M.stop(s, gaveUp(s, now, " (Steam didn't reconnect)"))
			return "stop"
		end
		return "steam"
	end
	return "join"
end

-- While waiting for Steam (checked about once a second, no server query, not
-- a try): "probe" when it's back (ask the server once more, then join),
-- "wait", or "stop" past Steam's cap from the drop.
function M.onSteamCheck(s, online, now)
	if s.stopped then return "stop" end
	if online ~= false then   -- true, or unknown: don't hold the join on it
		s.waitingFor = nil
		s.nextAt = now
		return "probe"
	end
	if now - s.startedAt > M.capFor(s) then
		M.stop(s, gaveUp(s, now, " (Steam didn't reconnect)"))
		return "stop"
	end
	return "wait"
end

-- A join didn't get in. kind: classifyJoinEnd's verdict.
function M.onJoinFailed(s, kind, now, rand)
	if s.stopped then return s end
	s.failedJoins = s.failedJoins + 1
	if kind ~= "retry" then return M.stop(s, "the server turned the join down", "final") end
	if s.failedJoins >= M.MAX_FAILED_JOINS then return M.stop(s, "3 joins in a row failed") end
	-- The server answered just before this join, so try again soon, and past
	-- the cap: MAX_FAILED_JOINS bounds these, not the clock. (A join right after
	-- the network came back can fail at once while the server is fine.)
	s.attempt = s.attempt + 1
	s.nextAt = now + M.JOIN_RETRY
	return s
end

-- Settings file (%LOCALAPPDATA%\MeowyClientPack\resilience.txt): key=value lines.
function M.parseSettings(text)
	local out = { asked = false, enabled = false, saved_cl_timeout = nil }
	if type(text) ~= "string" then return out end
	for line in string.gmatch(text, "[^\r\n]+") do
		local k, v = string.match(line, "^%s*([%w_]+)%s*=%s*(.-)%s*$")
		if k == "asked" then out.asked = v == "1"
		elseif k == "enabled" then out.enabled = v == "1"
		elseif k == "saved_cl_timeout" and M.validTimeout(v) then out.saved_cl_timeout = v end
	end
	return out
end

function M.formatSettings(t)
	local lines = {
		"asked=" .. (t.asked and "1" or "0"),
		"enabled=" .. (t.enabled and "1" or "0"),
	}
	if M.validTimeout(t.saved_cl_timeout) then lines[#lines + 1] = "saved_cl_timeout=" .. t.saved_cl_timeout end
	return table.concat(lines, "\r\n") .. "\r\n"
end

-- A cl_timeout value worth restoring: a plain number of seconds.
function M.validTimeout(v)
	return type(v) == "string" and string.match(v, "^%d+%.?%d*$") ~= nil and #v <= 12
end

-- What to put cl_timeout back to when the player turns it off: their own
-- value, but only if it's still the one we set (they may have changed it since).
function M.restoreTimeout(current, saved)
	if M.validTimeout(saved) and tonumber(current) == tonumber(M.TIMEOUT_CL) then return saved end
	return nil
end

-- With staying connected on: whether cl_timeout lost our 60 and should get it
-- again. The engine writes config.cfg only at a clean exit, so a crash (or a
-- config file) puts back the player's previous value or the default. Any other
-- value is one the player chose since: left alone.
function M.reapplyTimeout(current, saved)
	local n = tonumber(current)
	if not n or n == tonumber(M.TIMEOUT_CL) then return false end
	return (M.validTimeout(saved) and n == tonumber(saved)) or n == tonumber(M.DEFAULT_CL_TIMEOUT)
end

-- The main menu's "Continue" ---------------------------------------------------

-- How long ago, for the entry's second line. nil for a time ahead of now (the
-- clock was moved) or not a number.
-- A text with its places filled: "{0} of {1}" and what follows it. What is
-- filled in is never read for places itself.
function M.fill(s, ...)
	local a = { ... }
	return (string.gsub(s, "{(%d)}", function(n) local v = a[tonumber(n) + 1]; if v ~= nil then return tostring(v) end end))
end

-- One server's answers to what it asked (the server SDK; server_grants.h) in a
-- line for Meowy settings: "Discord status allowed, notifications never".
-- g: a row of meowy.ServerGrants(). nil when it has no answer. T: the menu's
-- text lookup (optional).
M.GRANT_CAPS = { "discord", "notify", "timeline" }
M.GRANT_SHORT = { discord = "Discord status", notify = "notifications", timeline = "Steam Timeline" }
function M.grantLine(g, T)
	if type(g) ~= "table" then return nil end
	T = T or M.fill
	local out = {}
	for _, cap in ipairs(M.GRANT_CAPS) do
		if g[cap] == "granted" then out[#out + 1] = T("{0} allowed", T(M.GRANT_SHORT[cap]))
		elseif g[cap] == "denied" then out[#out + 1] = T("{0} never", T(M.GRANT_SHORT[cap])) end
	end
	return #out > 0 and table.concat(out, ", ") or nil
end

-- T (optional): the page's text lookup (home_logic.lua's M.T), for the menu page.
function M.ago(seconds, T)
	if type(seconds) ~= "number" or seconds ~= seconds or seconds < 0 then return nil end
	T = T or function(s, n) return (string.gsub(s, "{0}", tostring(n))) end
	if seconds < 60 then return T("just now") end
	if seconds < 3600 then return T("{0} min ago", math.floor(seconds / 60)) end
	if seconds < 86400 then return T("{0} h ago", math.floor(seconds / 3600)) end
	local days = math.floor(seconds / 86400)
	return days == 1 and T("1 day ago") or T("{0} days ago", days)
end

-- Any text as a JavaScript string literal for the menu page: quotes,
-- backslashes, control characters, < > & and U+2028/U+2029 escaped, so a
-- server's name can never end the literal or the script around it.
function M.jsString(s)
	s = string.gsub(tostring(s == nil and "" or s), "[%c\"'\\<>&]", function(c) return string.format("\\x%02x", string.byte(c)) end)
	s = string.gsub(s, "\226\128\168", "\\u2028")
	s = string.gsub(s, "\226\128\169", "\\u2029")
	return '"' .. s .. '"'
end

-- The entry for the last server the player was in the game on, or nil for
-- none: its title, the server (shortened on the page when long) and when ("" if
-- unknown), kept apart so a long name never hides the time. address: the
-- engine's (checked natively); name: the server's own (cleaned natively, may
-- be empty); since, now: unix times.
-- Video presets (Meowy settings, Video): three sets of the game's own graphics
-- settings. { convar, what it's called, performance, balanced, quality (nil:
-- that preset leaves it alone), how a value reads }. Only settings the game
-- changes safely at the main menu; nothing the pack manages itself (multicore).
local function onOff(v) return (tonumber(v) or 0) ~= 0 and "on" or "off" end
local function level(names)
	return function(v) return names[math.floor(tonumber(v) or 0)] or tostring(v) end
end
M.VIDEO_PRESETS = { "performance", "balanced", "quality" }
M.VIDEO_NAMES = { performance = "Performance", balanced = "Balanced", quality = "Quality" }
M.VIDEO = {
	{ "mat_antialias", "Anti-aliasing", "0", "4", "8", function(v) local n = tonumber(v) or 0 return n <= 1 and "off" or (math.floor(n) .. "x") end },
	{ "mat_forceaniso", "Texture filtering", "1", "8", "16", function(v) local n = tonumber(v) or 0 return n <= 1 and "trilinear" or (math.floor(n) .. "x anisotropic") end },
	{ "mat_picmip", "Texture detail", "1", "0", "-1", level({ [-1] = "very high", [0] = "high", [1] = "medium", [2] = "low" }) },
	{ "r_rootlod", "Model detail", "1", "0", "0", level({ [0] = "high", [1] = "medium", [2] = "low" }) },
	{ "r_shadowrendertotexture", "Shadows", "0", "1", "1", level({ [0] = "simple", [1] = "detailed" }) },
	{ "mat_hdr_level", "HDR", "0", "2", "2", level({ [0] = "off", [1] = "bloom only", [2] = "full" }) },
	{ "r_waterforceexpensive", "Water reflections", "0", "0", "1", level({ [0] = "simple", [1] = "full" }) },
	{ "mat_specular", "Reflections on surfaces", "0", "1", "1", onOff },
	{ "mat_colorcorrection", "Colour correction", "0", "1", "1", onOff },
	{ "mat_motion_blur_enabled", "Motion blur", "0", nil, nil, onOff },
}
local VIDEO_COLUMN = { performance = 3, balanced = 4, quality = 5 }
-- What a preset would change: { { cvar, label, from, to, value }, ... }, for the
-- settings this game has (read(cvar) gives its value now, "" or nil when it
-- doesn't exist) whose value isn't the preset's already. nil for an unknown preset.
function M.videoChanges(preset, read)
	local col = VIDEO_COLUMN[preset]
	if not col or type(read) ~= "function" then return nil end
	local out = {}
	for _, s in ipairs(M.VIDEO) do
		local want, now = s[col], read(s[1])
		if want ~= nil and now ~= nil and now ~= "" and tonumber(now) ~= tonumber(want) then
			out[#out + 1] = { cvar = s[1], label = s[2], from = s[6](now), to = s[6](want), value = want }
		end
	end
	return out
end
-- The preset the settings match now (the first that would change nothing), or nil.
function M.videoPresetNow(read)
	for _, preset in ipairs(M.VIDEO_PRESETS) do
		local changes = M.videoChanges(preset, read)
		if changes and #changes == 0 then return preset end
	end
	return nil
end

-- Binds (Meowy settings, Binds): every key or mouse button with something bound
-- to it, as the game has it now. Read-only: the game's own Options changes them.
-- What a common command does, in words (the rest show as they are).
M.BIND_NAMES = {
	["+forward"] = "Move forward", ["+back"] = "Move back", ["+moveleft"] = "Move left", ["+moveright"] = "Move right",
	["+jump"] = "Jump", ["+duck"] = "Crouch", ["+speed"] = "Sprint", ["+walk"] = "Walk", ["+use"] = "Use",
	["+attack"] = "Primary fire", ["+attack2"] = "Secondary fire", ["+reload"] = "Reload", ["+zoom"] = "Suit zoom",
	["+voicerecord"] = "Voice chat (hold)", ["messagemode"] = "Chat", ["messagemode2"] = "Team chat",
	["+showscores"] = "Scoreboard", ["+menu"] = "Spawn menu", ["+menu_context"] = "Context menu",
	["impulse 100"] = "Flashlight", ["impulse 201"] = "Spray", ["noclip"] = "Noclip", ["kill"] = "Kill yourself",
	["toggleconsole"] = "Console", ["cancelselect"] = "Menu (Escape)", ["invprev"] = "Previous weapon", ["invnext"] = "Next weapon",
	["lastinv"] = "Last weapon", ["undo"] = "Undo", ["gmod_undo"] = "Undo", ["gm_showhelp"] = "Gamemode help (F1)",
	["gm_showteam"] = "Gamemode team menu (F2)", ["gm_showspare1"] = "Gamemode menu (F3)", ["gm_showspare2"] = "Gamemode menu (F4)",
	["jpeg"] = "Screenshot", ["screenshot"] = "Screenshot", ["pause"] = "Pause", ["quit"] = "Quit the game",
	["phys_swap"] = "Swap physics gun and last weapon", ["save quick"] = "Quick save", ["load quick"] = "Quick load",
}
M.BINDS_MAX = 256
-- lookup(code) -> the command bound to that button, or nil; keyName(code) -> its
-- name; codes 1..last are asked. Returns { { key = "MOUSE1", command, what }, ... }
-- in the game's own order (keyboard, then mouse). `what` is BIND_NAMES' words or nil.
function M.binds(lookup, keyName, last)
	local out = {}
	if type(lookup) ~= "function" or type(keyName) ~= "function" then return out end
	for code = 1, math.min(math.floor(tonumber(last) or 0), 2048) do
		local ok, command = pcall(lookup, code)
		if ok and type(command) == "string" and command ~= "" then
			local okName, key = pcall(keyName, code)
			key = okName and type(key) == "string" and key ~= "" and string.upper(key) or ("#" .. code)
			command = string.sub(string.gsub(command, "%c", ""), 1, 120)
			local lower = string.lower(command)
			local slot = string.match(lower, "^slot(%d+)$")
			out[#out + 1] = { key = key, command = command, what = M.BIND_NAMES[lower] or (slot and ("Weapon slot " .. slot)) or nil, slot = slot }
			if #out >= M.BINDS_MAX then break end
		end
	end
	return out
end
-- A bind as a row: { key, text }, the words first when there are any.
-- T (optional): the menu's text lookup, for what the command does in words.
function M.bindRow(b, T)
	local what = b.what
	if T and what then what = b.slot and T("Weapon slot {0}", b.slot) or T(what) end
	return { b.key, what and (what .. "  (" .. b.command .. ")") or b.command }
end

-- Meowy settings' search: every word of the query is somewhere in a setting's
-- title or description, any case. An empty query matches nothing.
function M.settingMatches(text, query)
	text, query = string.lower(tostring(text or "")), string.lower(tostring(query or ""))
	local any = false
	for word in string.gmatch(query, "%S+") do
		any = true
		if not string.find(text, word, 1, true) then return false end
	end
	return any
end

-- The pack's settings as text to keep or share ("Copy all settings"), and read
-- back ("Paste settings"). list: meowy.SettingsList()'s entries.
--   meowy-settings 1
--   name=value          (sorted by name)
-- Left out both ways: settings that only make sense on the PC that set them.
M.SETTINGS_HEAD = "meowy-settings 1"
M.SETTINGS_SKIP = { meowy_menu_version = true }
M.SETTINGS_MAX_TEXT = 64 * 1024
local function settingValueOk(v)
	return #v <= 1024 and not string.find(v, "[%c\";]")
end
function M.exportSettings(list)
	local lines = {}
	for _, s in ipairs(type(list) == "table" and list or {}) do
		if type(s) == "table" and type(s.name) == "string" and not M.SETTINGS_SKIP[s.name] then
			local v = tostring(s.value == nil and "" or s.value)
			if settingValueOk(v) then lines[#lines + 1] = s.name .. "=" .. v end
		end
	end
	table.sort(lines)
	return M.SETTINGS_HEAD .. "\n" .. table.concat(lines, "\n") .. (#lines > 0 and "\n" or "")
end
-- Returns changes ({ { name, value }, ... }: known settings whose value differs
-- from now), how many lines were skipped (unknown names, values that can't be
-- a setting's), or nil and why when the text isn't a copy of the settings.
function M.importSettings(text, list)
	if type(text) ~= "string" or #text > M.SETTINGS_MAX_TEXT then return nil, "That's too long to be a copy of Meowy settings." end
	local known = {}
	for _, s in ipairs(type(list) == "table" and list or {}) do
		if type(s) == "table" and type(s.name) == "string" then known[s.name] = tostring(s.value == nil and "" or s.value) end
	end
	local changes, skipped, seenHead, seen = {}, 0, false, {}
	for line in string.gmatch(string.gsub(text, "\r", "") .. "\n", "([^\n]*)\n") do
		line = string.match(line, "^%s*(.-)%s*$")
		if line ~= "" then
			if not seenHead then
				if line ~= M.SETTINGS_HEAD then return nil, "That isn't a copy of Meowy settings." end
				seenHead = true
			else
				local name, value = string.match(line, "^([%l%d_]+)=(.*)$")
				if name and known[name] ~= nil and not M.SETTINGS_SKIP[name] and not seen[name] and settingValueOk(value) then
					seen[name] = true
					if value ~= known[name] then changes[#changes + 1] = { name, value } end
				else
					skipped = skipped + 1
				end
			end
		end
	end
	if not seenHead then return nil, "That isn't a copy of Meowy settings." end
	return changes, skipped
end

function M.continueEntry(address, name, since, now)
	if type(address) ~= "string" or address == "" then return nil end
	local label = (type(name) == "string" and string.find(name, "%S")) and name or address
	local ago = type(since) == "number" and type(now) == "number" and M.ago(now - since) or nil
	return { title = "Continue", name = label, ago = ago and (" \194\183 " .. ago) or "" }
end

return M
