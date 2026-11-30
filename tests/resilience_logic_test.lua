-- Connection resilience's decision rules (src/lua/resilience_logic.lua), no game:
--   lua tests/resilience_logic_test.lua        (from the repository root; Lua 5.1+)
local here = (arg and arg[0] or ""):match("^(.*)[/\\]") or "."
local M = dofile(here .. "/../src/lua/resilience_logic.lua")

local failures, count = 0, 0
local function check(name, got, want)
	count = count + 1
	if got ~= want then
		failures = failures + 1
		print(("FAIL %s: got %s, want %s"):format(name, tostring(got), tostring(want)))
	end
end
local function near(a, b) return math.abs(a - b) < 1e-9 end

-- How the connection ended -----------------------------------------------------
local function ended(timingOut, silence, restartExpected, connectionEnded)
	if connectionEnded == nil then connectionEnded = true end
	return M.classifyEnd({ connectionEnded = connectionEnded, timingOut = timingOut, silence = silence, restartExpected = restartExpected })
end
check("drop: timing out, 60 s silent", ended(true, 60, false), "timeout")
check("drop: timing out, exactly 10 s", ended(true, 10, false), "timeout")
check("drop: timing out but only 9.9 s", ended(true, 9.9, false), nil)
check("silence without IsTimingOut", ended(false, 60, false), nil)
check("kick/ban/quit: packets flowing", ended(false, 0.02, false), nil)
check("timing out flag but packets flowing", ended(true, 0.5, false), nil)
check("no sample (couldn't read)", ended(nil, nil, false), nil)
check("only silence read", ended(nil, 60, false), nil)
check("only flag read", ended(true, nil, false), nil)
check("planned restart, packets flowing", ended(false, 0.02, true), "restart")
check("planned restart, no sample", ended(nil, nil, true), "restart")
check("planned restart wins over a timeout", ended(true, 60, true), "restart")
check("connection didn't end (went elsewhere)", ended(true, 60, false, false), nil)
check("restart expected but went elsewhere", ended(false, 0, true, false), nil)
local function needDown(timingOut, silence, restartExpected)
	return select(2, M.classifyEnd({ connectionEnded = true, timingOut = timingOut, silence = silence, restartExpected = restartExpected }))
end
check("restart, packets flowing: must see it go down", needDown(false, 0.02, true), true)
check("restart, no sample: must see it go down", needDown(nil, nil, true), true)
check("restart, connection went silent: a drop, no need", needDown(true, 60, true), false)
check("timeout: no need", needDown(true, 60, false), false)
check("nothing", M.classifyEnd(nil), nil)
check("silence as a string isn't a number", ended(true, "60", false), nil)

-- Joins that don't get in --------------------------------------------------------
check("join: connected, then server went silent", M.classifyJoinEnd({ reachedOurs = true, timingOut = true, silence = 30 }), "retry")
check("join: connected, then kicked/banned", M.classifyJoinEnd({ reachedOurs = true, timingOut = false, silence = 0.1 }), "final")
check("join: connected, no sample", M.classifyJoinEnd({ reachedOurs = true }), "final")
check("join: turned away at once", M.classifyJoinEnd({ reachedOurs = false, waited = 1.5 }), "final")
check("join: no answer for 20 s", M.classifyJoinEnd({ reachedOurs = false, waited = 20 }), "retry")
check("join: nothing", M.classifyJoinEnd(nil), "final")

-- Backoff -------------------------------------------------------------------------
local bases = { 2, 4, 8, 15, 30, 30, 30 }
for n, b in ipairs(bases) do
	check("delay " .. n .. " middle", near(M.delay(n, 0.5), b), true)
	check("delay " .. n .. " low", near(M.delay(n, 0), b * 0.7), true)
	check("delay " .. n .. " high bound", M.delay(n, 0.999999) <= b * 1.3 and M.delay(n, 0.999999) > b * 1.29, true)
end

-- A timeout episode: probes fail, server answers, join ------------------------------
local s = M.start("timeout", 0, 0.5)
check("first try at 2 s", near(s.nextAt, 2), true)
check("not stopped", s.stopped, nil)
check("probe fails -> wait", M.onProbe(s, false, false, 2, 0.5), "wait")
check("second try 4 s later", near(s.nextAt, 6), true)
check("probe answers -> join", M.onProbe(s, true, false, 6, 0.5), "join")

-- Hard cap: 3 minutes for a timeout
s = M.start("timeout", 0, 0.5)
local t, steps = 0, 0
while not s.stopped and steps < 100 do
	t = s.nextAt
	M.onProbe(s, false, false, t, 0.999)
	steps = steps + 1
end
check("timeout episode stops", s.stopped ~= nil, true)
check("never past 3 min", t <= 180, true)
check("last planned try was past the cap", s.nextAt > 180, true)

-- Restart: up to 5 minutes of polling, join once it answers
s = M.start("restart", 0, 0.5)
t = 0
for _ = 1, 9 do t = s.nextAt M.onProbe(s, false, false, t, 0.5) end
check("still polling at ~3 min", s.stopped == nil and t > 150, true)
check("restart answers -> join", M.onProbe(s, true, false, t + 1, 0.5), "join")
s = M.start("restart", 0, 0.999)
t = 0
while not s.stopped do t = s.nextAt M.onProbe(s, false, false, t, 0.999) end
check("restart polling never past 5 min", t <= 300, true)
-- Restart notice, but the server never goes down (the player's own Disconnect,
-- a kick, a join elsewhere): never joins, stops at UP_WAIT with nothing offered
s = M.start("restart", 0, 0.5)
check("restart needs the server seen down", s.needDown, true)
check("restart that answers at once -> wait, not join", M.onProbe(s, true, false, 2, 0.5), "wait")
check("waiting to see it go down", s.waitingFor, "down")
check("asked again soon", near(s.nextAt, 4), true)
check("not a try", s.attempt, 1)
check("still nothing to show", M.confirmingDown(s), true)
t = 2
while t + 2 < M.UP_WAIT do t = t + 2 check("still up -> wait", M.onProbe(s, true, false, t, 0.5), "wait") end
check("still up after UP_WAIT -> stop", M.onProbe(s, true, false, M.UP_WAIT, 0.5), "stop")
check("not a restart", s.stopKind, "not_restart")
check("not a restart: no Rejoin now", M.offerRejoin(s), false)
check("not a restart: no card", M.announceStop(s), false)
check("not a restart: never joins after", M.onProbe(s, true, false, 40, 0.5), "stop")
-- Server up for a moment (the old instance saving), then down, then back: joins
s = M.start("restart", 0, 0.5)
check("old instance still up", M.onProbe(s, true, false, 2, 0.5), "wait")
check("then down", M.onProbe(s, false, false, 4, 0.5), "wait")
check("seen down", s.sawDown, true)
check("backoff starts at the second step", near(s.nextAt, 8), true)
check("shown once down", M.confirmingDown(s), false)
check("back up past UP_WAIT -> join", M.onProbe(s, true, false, 40, 0.5), "join")
-- Up and Steam offline before it went down: still just waiting to see it go down
s = M.start("restart", 0, 0.5)
check("up, Steam offline, not seen down -> wait", M.onProbe(s, true, false, 2, 0.5, true), "wait")
check("a password still stops at once", M.onProbe(s, true, true, 4, 0.5), "stop")
check("password: announced", M.announceStop(s), true)
-- The connection went silent and a restart was expected: a drop, joins as before
s = M.start("restart", 0, 0.5, false)
check("silent restart end: no need to see it down", s.needDown, false)
check("silent restart end, answers at once -> join", M.onProbe(s, true, false, 2, 0.5), "join")
-- A timeout drop is unchanged: joins as soon as the server answers
s = M.start("timeout", 0, 0.5, true)
check("timeout never waits to see it go down", s.needDown, false)
check("timeout answers at once -> join", M.onProbe(s, true, false, 2, 0.5), "join")
s = M.start("timeout", 0, 0.5)
M.stop(s, "cancelled", "cancelled")
check("cancel: no card", M.announceStop(s), false)
s = M.start("timeout", 0, 0.999)
t = 0
while not s.stopped do t = s.nextAt M.onProbe(s, false, false, t, 0.999) end
check("gave up: card", M.announceStop(s), true)

-- Steam offline (it went down with the same drop): wait for Steam, checked
-- every second, up to 5 min from the drop, then re-check the server and join
s = M.start("timeout", 0, 0.5)
check("server up, Steam offline -> steam", M.onProbe(s, true, false, 2, 0.5, true), "steam")
check("waiting for Steam", s.waitingFor, "steam")
local attempts = s.attempt
t = 2
for _ = 1, 200 do t = t + 1 check("steam check while offline", M.onSteamCheck(s, false, t), "wait") end
check("Steam checks aren't tries", s.attempt, attempts)
check("still waiting at 202 s (past the timeout cap)", s.stopped, nil)
check("Steam back -> probe the server once more", M.onSteamCheck(s, true, 203), "probe")
check("and it's due now", s.nextAt, 203)
check("server answers, Steam on -> join (past 180 s)", M.onProbe(s, true, false, 204, 0.5, false), "join")
s = M.start("timeout", 0, 0.5)
M.onProbe(s, true, false, 2, 0.5, true)
t = 2
local act
repeat t = t + 1 act = M.onSteamCheck(s, false, t) until act ~= "wait"
check("Steam never back: stops", act, "stop")
check("at 5 min from the drop", t > 300 and t <= 302, true)
check("says why", s.stopped:find("Steam didn't reconnect", 1, true) ~= nil, true)
check("offers Rejoin now", M.offerRejoin(s), true)
check("Steam unknown (nil) doesn't hold the join", M.onProbe(M.start("timeout", 0, 0.5), true, false, 2, 0.5, nil), "join")
check("Steam check, unknown -> probe", M.onSteamCheck(M.start("timeout", 0, 0.5), nil, 3), "probe")

-- Which stops offer "Rejoin now"
s = M.start("timeout", 0, 0.5)
M.onProbe(s, true, true, 2, 0.5)
check("password: no offer", M.offerRejoin(s), false)
s = M.start("timeout", 0, 0.5)
M.onJoinFailed(s, "final", 3, 0.5)
check("turned down: no offer", M.offerRejoin(s), false)
s = M.start("timeout", 0, 0.5)
M.stop(s, "cancelled", "cancelled")
check("cancelled: no offer", M.offerRejoin(s), false)
s = M.start("timeout", 0, 0.5)
for i = 1, 3 do M.onJoinFailed(s, "retry", i, 0.5) end
check("3 failed joins: offer", M.offerRejoin(s), true)
s = M.start("timeout", 0, 0.999)
t = 0
while not s.stopped do t = s.nextAt M.onProbe(s, false, false, t, 0.999) end
check("cap reached: offer", M.offerRejoin(s), true)
check("running: no offer", M.offerRejoin(M.start("timeout", 0, 0.5)), false)

-- Network down for a while, then back within the cap: still joins
s = M.start("timeout", 0, 0.5)
t = 0
for _ = 1, 6 do t = s.nextAt M.onProbe(s, false, false, t, 0.5) end
check("still trying after ~80 s of no network", s.stopped == nil and s.waitingFor == "server", true)
check("network back -> join", M.onProbe(s, true, false, s.nextAt, 0.5, false), "join")

-- Password: never sent
s = M.start("timeout", 0, 0.5)
check("password -> stop", M.onProbe(s, true, true, 2, 0.5), "stop")

-- Failed joins: 3 in a row, then stop for good
s = M.start("timeout", 0, 0.5)
M.onJoinFailed(s, "retry", 3, 0.5)
check("1 failed join: continues", s.stopped, nil)
M.onJoinFailed(s, "retry", 10, 0.5)
check("2 failed joins: continues", s.stopped, nil)
M.onJoinFailed(s, "retry", 20, 0.5)
check("3 failed joins: stops", s.stopped, "3 joins in a row failed")
check("stopped episode never joins", M.onProbe(s, true, false, 30, 0.5), "stop")

-- The 6 Nov Wi-Fi test: the server answered at 145 s, the join failed at once
-- ("Bad server address") and waited out JOIN_WAIT to 165 s. The next try
-- would be past the 180 s cap: it must still go ahead, soon.
s = M.start("timeout", 0, 0.5)
check("late join, server answered -> join", M.onProbe(s, true, false, 145, 0.5, false), "join")
M.onJoinFailed(s, "retry", 165, 0.5)
check("failed late join: not stopped by the clock", s.stopped, nil)
check("failed late join: retries in JOIN_RETRY", s.nextAt, 165 + M.JOIN_RETRY)
check("failed late join: past the cap, server answers -> join", M.onProbe(s, true, false, 190, 0.5, false), "join")
check("refusal: Steam validation -> retry", M.classifyRefusal("STEAM validation rejected"), "retry")
check("refusal: bad address -> retry", M.classifyRefusal("Bad server address."), "retry")
check("refusal: banned -> final", M.classifyRefusal("You are banned from this server"), "final")
check("refusal: whitelist -> final", M.classifyRefusal("You are not whitelisted"), "final")
check("refusal: unknown -> nil", M.classifyRefusal(nil), nil)
local UP = "The server is still starting up. Please try again in a moment."
check("refusal: still starting up -> retry", M.classifyRefusal(UP), "retry")
check("starting up: gluapack's line", M.startingUp(UP), true)
local REPACK = "Sorry! We're just getting some stuff ready - this server will be ready to join in a few seconds, just rejoin! Thank you for your patience"
check("starting up: Meowy's repack kick", M.startingUp(REPACK), true)
check("refusal: repack kick -> retry", M.classifyRefusal(REPACK), "retry")
check("starting up: other reasons", M.startingUp("You are banned from this server"), false)
check("starting up: nil", M.startingUp(nil), false)
do
	local streak, go = M.startupRetry(nil, "1.2.3.4:27015", 100)
	check("startup retry: the first", go, true)
	for i = 2, M.STARTUP_RETRY_MAX do streak, go = M.startupRetry(streak, "1.2.3.4:27015", 100 + i * 6) end
	check("startup retry: up to the max", go, true)
	streak, go = M.startupRetry(streak, "1.2.3.4:27015", 160)
	check("startup retry: not past the max", go, false)
	local other
	other, go = M.startupRetry(streak, "5.6.7.8:27015", 161)
	check("startup retry: another server starts over", go and other.count == 1, true)
	streak, go = M.startupRetry(streak, "1.2.3.4:27015", 160 + M.STARTUP_RETRY_RESET + 1)
	check("startup retry: an old streak starts over", go and streak.count == 1, true)
	local _, none = M.startupRetry(nil, nil, 1)
	check("startup retry: no address, no retry", none, false)
end
check("past the cap, no answer -> stops", M.onProbe(M.start("timeout", 0, 0.5), false, false, 190, 0.5), "stop")

s = M.start("timeout", 0, 0.5)
M.onJoinFailed(s, "final", 3, 0.5)
check("final failure stops at once", s.stopped, "the server turned the join down")

s = M.start("timeout", 0, 0.5)
M.stop(s, "cancelled")
check("cancel sticks", M.onProbe(s, true, false, 5, 0.5), "stop")
check("cancel reason", s.stopped, "cancelled")

-- Settings --------------------------------------------------------------------------
local st = M.parseSettings("asked=1\r\nenabled=1\r\nsaved_cl_timeout=30\r\n")
check("parse asked", st.asked, true)
check("parse enabled", st.enabled, true)
check("parse saved", st.saved_cl_timeout, "30")
st = M.parseSettings("asked=1\nenabled=0\nsaved_cl_timeout=30; quit\n")
check("junk timeout dropped", st.saved_cl_timeout, nil)
check("parse off", st.enabled, false)
check("empty file", M.parseSettings(nil).asked, false)
check("round trip", M.formatSettings({ asked = true, enabled = true, saved_cl_timeout = "45" }), "asked=1\r\nenabled=1\r\nsaved_cl_timeout=45\r\n")
check("restore when still ours", M.restoreTimeout("60", "30"), "30")
check("player changed it since: leave it", M.restoreTimeout("120", "30"), nil)
check("nothing saved", M.restoreTimeout("60", nil), nil)
check("engine float form", M.restoreTimeout("60.000000", "30.000000"), "30.000000")
check("lost 60, back to the saved value: set again", M.reapplyTimeout("45", "45"), true)
check("lost 60, back to the default: set again", M.reapplyTimeout("30", nil), true)
check("default, engine float form", M.reapplyTimeout("30.000000", "45"), true)
check("still 60: nothing", M.reapplyTimeout("60", "30"), false)
check("player's own value since: left alone", M.reapplyTimeout("120", "30"), false)
check("unreadable: left alone", M.reapplyTimeout(nil, "30"), false)
check("junk saved value ignored", M.reapplyTimeout("45", "45; quit"), false)

-- The main menu's "Continue" -------------------------------------------------------
check("ago: seconds", M.ago(5), "just now")
check("ago: 59 s", M.ago(59), "just now")
check("ago: a minute", M.ago(60), "1 min ago")
check("ago: 59 min", M.ago(3599), "59 min ago")
check("ago: an hour", M.ago(3600), "1 h ago")
check("ago: 23 h", M.ago(86399), "23 h ago")
check("ago: a day", M.ago(86400), "1 day ago")
check("ago: days", M.ago(86400 * 5 + 7), "5 days ago")
check("ago: ahead of now (clock moved)", M.ago(-5), nil)
check("ago: not a number", M.ago("5"), nil)
check("ago: NaN", M.ago(0 / 0), nil)
check("js: plain", M.jsString("Meowy Network"), '"Meowy Network"')
check("js: quotes and backslash", M.jsString([[a"b'c\d]]), [["a\x22b\x27c\x5cd"]])
check("js: can't close the script", M.jsString("</script><script>x()"), [["\x3c/script\x3e\x3cscript\x3ex()"]])
check("js: line breaks and controls", M.jsString("a\nb\rc\0d\127"), [["a\x0ab\x0dc\x00d\x7f"]])
check("js: U+2028 and U+2029 (line ends in older JS)", M.jsString("a\226\128\168b\226\128\169c"), [["a\u2028b\u2029c"]])
check("js: other UTF-8 kept", M.jsString("Caf\195\169 \226\153\161"), '"Caf\195\169 \226\153\161"')
check("js: & escaped", M.jsString("a&b"), [["a\x26b"]])
check("js: nil", M.jsString(nil), '""')
local e = M.continueEntry("1.2.3.4:27015", "Foo RP", 1000, 1000 + 7200)
check("entry: title", e and e.title, "Continue")
check("entry: name", e and e.name, "Foo RP")
check("entry: when, apart from the name", e and e.ago, " \194\183 2 h ago")
e = M.continueEntry("1.2.3.4:27015", "", 1000, 1030)
check("entry: no name, the address", e and e.name, "1.2.3.4:27015")
check("entry: just now", e and e.ago, " \194\183 just now")
e = M.continueEntry("1.2.3.4:27015", "   ", nil, 1030)
check("entry: blank name: the address", e and e.name, "1.2.3.4:27015")
check("entry: no time: nothing for it", e and e.ago, "")
check("entry: no server", M.continueEntry(nil, "x", 1, 2), nil)
check("entry: empty address", M.continueEntry("", "x", 1, 2), nil)

-- Binds.
do
	local bound = { [33] = "+forward", [11] = "+VoiceRecord", [107] = "+attack", [40] = "say hi\n", [50] = "", [60] = 5 }
	local names = { [33] = "w", [11] = "k", [107] = "MOUSE1", [40] = "" }
	local list = M.binds(function(c) if c == 70 then error("boom") end return bound[c] end, function(c) return names[c] end, 113)
	local text = {}
	for _, b in ipairs(list) do text[#text + 1] = b.key .. "=" .. b.command .. (b.what and ("/" .. b.what) or "") end
	check("binds: what's bound, in key order; words for the usual ones, any case", table.concat(text, " | "),
		"K=+VoiceRecord/Voice chat (hold) | W=+forward/Move forward | #40=say hi | MOUSE1=+attack/Primary fire")
	check("binds: a row with words", table.concat(M.bindRow(list[1]), ": "), "K: Voice chat (hold)  (+VoiceRecord)")
	check("binds: a row without", table.concat(M.bindRow(list[3]), ": "), "#40: say hi")
	-- In a language: what a command does is looked up, a weapon slot is a template, the command stays.
	local words = { ["Voice chat (hold)"] = "Sprechen (halten)", ["Weapon slot {0}"] = "Waffenplatz {0}" }
	local function T(text, ...) return M.fill(words[text] or text, ...) end
	check("binds: the words in the language", table.concat(M.bindRow(list[1], T), ": "), "K: Sprechen (halten)  (+VoiceRecord)")
	check("binds: a weapon slot", M.bindRow({ key = "3", command = "slot3", what = "Weapon slot 3", slot = "3" }, T)[2], "Waffenplatz 3  (slot3)")
	check("binds: a command with no words is left alone", table.concat(M.bindRow(list[3], T), ": "), "#40: say hi")
	check("fill: places in order, a missing one stays", M.fill("{1}, {0} and {2}", "a", "b"), "b, a and {2}")
	check("fill: what is filled in is not read for places", M.fill("{0} {1}", "{1}", "x"), "{1} x")
	check("ago: through a lookup", M.ago(7200, function(text, n) return (text == "{0} h ago" and "vor {0} Std." or text):gsub("{0}", tostring(n)) end), "vor 2 Std.")
	check("binds: only the codes asked for", #M.binds(function(c) return bound[c] end, function(c) return names[c] end, 20), 1)
	check("binds: no functions, no list", #M.binds(nil, nil, 113), 0)
	check("binds: weapon slots in words", M.binds(function(c) return c == 2 and "slot1" or nil end, function() return "1" end, 5)[1].what, "Weapon slot 1")
	check("binds: found by what it does", M.settingMatches(list[1].key .. " " .. list[1].command .. " " .. list[1].what, "voice"), true)
end
-- Video presets.
do
	local have = { mat_antialias = "8", mat_forceaniso = "16", mat_picmip = "-1", r_rootlod = "0", r_shadowrendertotexture = "1",
		mat_hdr_level = "2", r_waterforceexpensive = "1", mat_specular = "1", mat_colorcorrection = "1", mat_motion_blur_enabled = "0" }
	local read = function(n) return have[n] end
	check("video: these settings are Quality", M.videoPresetNow(read), "quality")
	check("video: Quality changes nothing then", #M.videoChanges("quality", read), 0)
	local c = M.videoChanges("balanced", read)
	check("video: Balanced from Quality", #c .. " " .. c[1].cvar .. " " .. c[1].from .. ">" .. c[1].to .. "=" .. c[1].value, "4 mat_antialias 8x>4x=4")
	check("video: a preset leaves alone what it doesn't name", (function()
		for _, x in ipairs(c) do if x.cvar == "mat_motion_blur_enabled" then return false end end
		return true
	end)(), true)
	have.mat_motion_blur_enabled = "1"
	check("video: motion blur on still counts as Quality (Quality doesn't name it)", M.videoPresetNow(read), "quality")
	check("video: Performance turns it off", (function()
		for _, x in ipairs(M.videoChanges("performance", read)) do if x.cvar == "mat_motion_blur_enabled" then return x.from .. ">" .. x.to end end
	end)(), "on>off")
	have.mat_picmip = "2"
	check("video: your own mix matches no preset", M.videoPresetNow(read), nil)
	check("video: a value that reads the same isn't a change", #M.videoChanges("quality", function(n) return n == "mat_picmip" and "-1.0" or have[n] end), 0)
	check("video: a setting the game doesn't have is left out", #M.videoChanges("performance", function() return "" end), 0)
	check("video: an unknown preset", M.videoChanges("ultra", read), nil)
	check("video: no reader", M.videoChanges("quality", nil), nil)
end
-- Meowy settings' search.
check("search: a word of the title", M.settingMatches("Stay connected through drops Waits through short drops", "drops"), true)
check("search: any case, every word", M.settingMatches("Discord status on other servers", "DISCORD other"), true)
check("search: one word missing", M.settingMatches("Discord status on other servers", "discord steam"), false)
check("search: nothing typed matches nothing", M.settingMatches("anything", "   "), false)
check("search: not a pattern", M.settingMatches("100% of it (really)", "% ("), true)
check("search: no text", M.settingMatches(nil, "x"), false)
-- Copy and paste of the settings.
do
	local list = {
		{ name = "meowy_updates", value = "1" }, { name = "meowy_discord", value = "0" },
		{ name = "meowy_menu_version", value = "2" }, { name = "meowy_odd", value = "a;b" },
		{ name = "meowy_settings_guard_always", value = "1.2.3.4:27015 5.6.7.8:27015" },
	}
	local text = M.exportSettings(list)
	check("export: a header, then name=value sorted; internal and unusable ones left out", text,
		"meowy-settings 1\nmeowy_discord=0\nmeowy_settings_guard_always=1.2.3.4:27015 5.6.7.8:27015\nmeowy_updates=1\n")
	check("export: nothing to say", M.exportSettings({}), "meowy-settings 1\n")
	local changes, skipped = M.importSettings(text, list)
	check("import: its own copy changes nothing", #changes .. " " .. skipped, "0 0")
	changes, skipped = M.importSettings("  meowy-settings 1\r\n\r\nmeowy_discord=1\r\nmeowy_updates=1\nmeowy_unknown=5\nmeowy_menu_version=1\nmeowy_discord=0\nnot a line\nmeowy_updates=\"x\"\n", list)
	check("import: only what differs, by known names, the first line for a name counting", #changes == 1 and changes[1][1] .. "=" .. changes[1][2], "meowy_discord=1")
	check("import: the rest are counted", skipped, 5)
	local none, why = M.importSettings("hello\nmeowy_discord=1\n", list)
	check("import: not a copy", tostring(none) .. " " .. tostring(why), "nil That isn't a copy of Meowy settings.")
	none, why = M.importSettings("", list)
	check("import: empty", none, nil)
	none, why = M.importSettings(string.rep("x", 70000), list)
	check("import: far too long", tostring(none) .. " " .. tostring(why), "nil That's too long to be a copy of Meowy settings.")
	check("import: not text", (M.importSettings(nil, list)), nil)
end
-- A server's answers in a line for Meowy settings.
check("grant line: none", M.grantLine({ address = "1.2.3.4:27015", discord = "none", notify = "none", timeline = "none" }), nil)
check("grant line: allowed and never", M.grantLine({ discord = "granted", notify = "denied", timeline = "none" }), "Discord status allowed, notifications never")
check("grant line: all three", M.grantLine({ discord = "granted", notify = "granted", timeline = "granted" }), "Discord status allowed, notifications allowed, Steam Timeline allowed")
check("grant line: junk", M.grantLine("x"), nil)
check("grant line: an unknown state says nothing", M.grantLine({ discord = "maybe" }), nil)
print(("%d checks, %d failed"):format(count, failures))
os.exit(failures == 0 and 0 or 1)
