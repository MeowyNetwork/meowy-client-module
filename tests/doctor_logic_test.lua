-- PC doctor's rules (src/lua/doctor_logic.lua), no game:
--   lua tests/doctor_logic_test.lua        (from the repository root; Lua 5.1+)
local here = (arg and arg[0] or ""):match("^(.*)[/\\]") or "."
local M = dofile(here .. "/../src/lua/doctor_logic.lua")

local failures, count = 0, 0
local function check(name, got, want)
	count = count + 1
	if got ~= want then
		failures = failures + 1
		print(("FAIL %s: got %s, want %s"):format(name, tostring(got), tostring(want)))
	end
end
local function ids(tips)
	local t = {}
	for _, tip in ipairs(tips) do t[#t + 1] = tip.id end
	return table.concat(t, ",")
end

-- The hybrid laptop this was built on (doctor_smoke output), plugged in, game mode.
local RTX = { name = "NVIDIA GeForce RTX 3070 Ti Laptop GPU", vram_mb = 8017, perf_rank = 1, power_rank = 2 }
local IGPU = { name = "AMD Radeon(TM) Graphics", vram_mb = 485, perf_rank = 2, power_rank = 1 }
local function laptop(rtxShare, igpuShare, extra)
	local f = { arch = "x64", gpu_time_known = true, on_battery = false, battery_saver = false, power_mode = "game_mode",
		adapters = {
			{ name = RTX.name, vram_mb = RTX.vram_mb, perf_rank = 1, power_rank = 2, share = rtxShare },
			{ name = IGPU.name, vram_mb = IGPU.vram_mb, perf_rank = 2, power_rank = 1, share = igpuShare },
		} }
	for k, v in pairs(extra or {}) do f[k] = v end
	return f
end
local GOOD = { mcore = "1", queue = "-1" }

-- GPU ------------------------------------------------------------------------
local tips, report = M.diagnose(laptop(1, 0), GOOD)
check("on the dGPU: no tips", ids(tips), "")
check("summary none", M.summary(tips), "No tips")
check("report names the drawing GPU", report[1], "GPU: NVIDIA GeForce RTX 3070 Ti Laptop GPU (8017 MB), drawing the game (100% of its GPU time)")

tips = M.diagnose(laptop(0, 1), GOOD)
check("on the iGPU: gpu tip", ids(tips), "gpu")
check("gpu tip title", tips[1].title, "Garry's Mod is using AMD Radeon(TM) Graphics. You have NVIDIA GeForce RTX 3070 Ti Laptop GPU.")
check("gpu tip opens Graphics settings", tips[1].action, "graphics_settings")
check("gpu tip matters most", tips[1].severity, "high")
check("64-bit exe path", tips[1].text:find("bin\\win64\\gmod.exe", 1, true) ~= nil, true)
tips = M.diagnose(laptop(0, 1, { arch = "x86" }), GOOD)
check("32-bit exe path", tips[1].text:find("GarrysMod\\hl2.exe", 1, true) ~= nil, true)

tips, report = M.diagnose(laptop(0.3, 0.3), GOOD)
check("no clear winner: no gpu tip", ids(tips), "")
check("no clear winner: says so", report[3], "Couldn't tell which GPU draws the game.")

tips = M.diagnose(laptop(0, 1, { gpu_time_known = false }), GOOD)
check("GPU time unknown: no gpu tip", ids(tips), "")

-- Two discrete GPUs of similar strength, game on the second: not a tip
tips = M.diagnose({ arch = "x64", gpu_time_known = true, adapters = {
	{ name = "A", vram_mb = 8000, perf_rank = 1, power_rank = 1, share = 0 },
	{ name = "B", vram_mb = 6000, perf_rank = 2, power_rank = 2, share = 1 },
} }, GOOD)
check("similar discrete GPUs: no tip", ids(tips), "")

-- No DXGI 1.6 ranks: falls back to video memory
tips = M.diagnose({ arch = "x64", gpu_time_known = true, adapters = {
	{ name = "Intel(R) UHD Graphics 620", vram_mb = 128, perf_rank = 0, power_rank = 0, share = 0.97 },
	{ name = "NVIDIA GeForce MX150", vram_mb = 2048, perf_rank = 0, power_rank = 0, share = 0.03 },
} }, GOOD)
check("no ranks, iGPU by memory: tip", ids(tips), "gpu")

tips = M.diagnose({ arch = "x64", gpu_time_known = true, adapters = { { name = "Only", vram_mb = 4096, perf_rank = 1, power_rank = 1, share = 1 } } }, GOOD)
check("single GPU: no tip", ids(tips), "")

-- Power -------------------------------------------------------------------------
check("on battery", ids((M.diagnose(laptop(1, 0, { on_battery = true }), GOOD))), "battery")
check("battery is a medium tip", (M.diagnose(laptop(1, 0, { on_battery = true }), GOOD))[1].severity, "medium")
check("battery saver", ids((M.diagnose(laptop(1, 0, { battery_saver = true }), GOOD))), "battery_saver")
check("saver mode counts once", ids((M.diagnose(laptop(1, 0, { battery_saver = true, power_mode = "battery_saver" }), GOOD))), "battery_saver")
check("best power efficiency", ids((M.diagnose(laptop(1, 0, { power_mode = "better_battery" }), GOOD))), "power_mode")
check("balanced is fine", ids((M.diagnose(laptop(1, 0, { power_mode = "balanced" }), GOOD))), "")
_, report = M.diagnose(laptop(1, 0, { power_mode = "high_performance" }), GOOD)
local hasMode = false
for _, l in ipairs(report) do if l == "Power mode: high performance" then hasMode = true end end
check("power mode reported", hasMode, true)

-- Multicore -----------------------------------------------------------------------
check("mcore off", ids((M.diagnose(laptop(1, 0), { mcore = "0", queue = "0" }))), "mcore")
check("queue 0 with mcore on", ids((M.diagnose(laptop(1, 0), { mcore = "1", queue = "0" }))), "queue")
check("queue 2 fine", ids((M.diagnose(laptop(1, 0), { mcore = "1", queue = "2" }))), "")
_, report = M.diagnose(laptop(1, 0), {})
local mc = false
for _, l in ipairs(report) do if l == "Multicore: gmod_mcore_test unknown, mat_queue_mode unknown" then mc = true end end
do
	local _, r = M.diagnose({ arch = "x64", adapters = {} }, { mcore = "1", queue = "-1.00" })
	local plain = false
	for _, l in ipairs(r) do if l == "Multicore: gmod_mcore_test 1, mat_queue_mode -1" then plain = true end end
	check("cvars shown as typed", plain, true)
end
check("cvars unknown: reported, no tip", mc, true)

-- The pack's multicore (cvars.pack, multicore.lua): the tip points to Meowy
-- settings, not the console.
local function mcoreTip(cvars)
	for _, t in ipairs((M.diagnose(laptop(1, 0), cvars))) do if t.id == "mcore" then return t end end
end
local function hasLine(cvars, line)
	local _, r = M.diagnose(laptop(1, 0), cvars)
	for _, l in ipairs(r) do if l == line then return true end end
	return false
end
check("not the pack's: the console command", mcoreTip({ mcore = "0", queue = "-1" }).text:find("gmod_mcore_test 1 in the console", 1, true) ~= nil, true)
local t = mcoreTip({ mcore = "0", queue = "-1", pack = "setting_off" })
check("setting off: a tip", t ~= nil, true)
check("setting off: points to Meowy settings", t.text:find("Meowy settings", 1, true) ~= nil, true)
check("setting off: no console command", t.text:find("console", 1, true), nil)
check("setting off: still high", t.severity, "high")
check("setting off: reported", hasLine({ mcore = "0", queue = "-1", pack = "setting_off" }, "Multicore setting: off in Meowy settings"), true)
t = mcoreTip({ mcore = "0", queue = "-1", pack = "guard_off" })
check("guard off: says why", t.text:find("closed unexpectedly twice", 1, true) ~= nil, true)
check("guard off: points to Meowy settings", t.text:find("Meowy settings", 1, true) ~= nil, true)
check("guard off: no console command", t.text:find("console", 1, true), nil)
t = mcoreTip({ mcore = "0", queue = "-1", pack = "managed" })
check("managed but 0: says the pack turns it on", t.text:find("The pack turns it on", 1, true) ~= nil, true)
check("managed but 0: no console command", t.text:find("console", 1, true), nil)
check("managed and on: no tip", ids((M.diagnose(laptop(1, 0), { mcore = "1", queue = "-1", pack = "managed" }))), "")
check("managed and on: reported", hasLine({ mcore = "1", queue = "-1", pack = "managed" }, "Multicore setting: on (Meowy settings), turned on by the pack"), true)
check("not the pack's: no setting line", hasLine({ mcore = "1", queue = "-1" }, "Multicore setting: off in Meowy settings"), false)

-- Branch ----------------------------------------------------------------------------
tips = M.diagnose(laptop(1, 0, { arch = "x86" }), GOOD)
check("32-bit: branch tip", ids(tips), "branch")
check("branch tip opens the guide", tips[1].action, "branch_guide")

-- Everything at once, and the summary
tips, report = M.diagnose(laptop(0, 1, { arch = "x86", on_battery = true, power_mode = "better_battery" }), { mcore = "0", queue = "0" })
check("all tips", ids(tips), "gpu,battery,power_mode,mcore,branch")
check("summary", M.summary(tips), "5 tips")
check("summary one", M.summary({ {} }), "1 tip")
local text = M.consoleText(tips, report)
check("console text header", text:match("^[^\n]+"), "[Meowy Client Pack] PC doctor: 5 tips")
check("console text has the settings page", text:find("ms-settings:display-advancedgraphics", 1, true) ~= nil, true)

-- Sound and the microphone ----------------------------------------------------------
local function withAudio(audio) return laptop(1, 0, { audio = audio }) end
local function has(lines, want) for _, l in ipairs(lines) do if l == want then return true end end return false end
tips, report = M.diagnose(withAudio({ output = "Speakers (Realtek)", input = "Mic (USB)", comms_input = "Mic (USB)", inputs = 1 }), GOOD)
check("sound: a normal setup, no tip", ids(tips), "")
check("sound: output reported", has(report, "Sound: Speakers (Realtek)"), true)
check("sound: mic reported", has(report, "Microphone: Mic (USB)"), true)
check("sound: one mic, no calls line", has(report, "Calls microphone: Mic (USB)"), false)
tips = M.diagnose(withAudio({ output = "Headphones (WH-1000XM4 Stereo)", input = "Headset (WH-1000XM4 Hands-Free AG Audio)",
	comms_input = "Headset (WH-1000XM4 Hands-Free AG Audio)", input_handsfree = true, inputs = 1 }), GOOD)
check("sound: a hands-free mic gets a tip", ids(tips), "mic_handsfree")
check("sound: it opens Sound settings", tips[1] and tips[1].action, "sound_settings")
tips, report = M.diagnose(withAudio({ output = "Speakers", input = "Mic (USB)", comms_input = "Webcam mic", inputs = 2 }), GOOD)
check("sound: two default mics get a tip", ids(tips), "mic_two")
check("sound: it names both", tips[1] ~= nil and tips[1].text:find("Mic (USB)", 1, true) ~= nil and tips[1].text:find("Webcam mic", 1, true) ~= nil, true)
check("sound: it opens Steam's voice settings", tips[1] and tips[1].action, "steam_voice")
check("sound: calls mic reported", has(report, "Calls microphone: Webcam mic"), true)
tips, report = M.diagnose(withAudio({ output = "", input = "", comms_input = "", inputs = 0 }), GOOD)
check("sound: no mic at all is reported, not a tip", ids(tips) .. "|" .. tostring(has(report, "Microphone: none found")), "|true")
check("sound: no output reported", has(report, "Sound: no output device"), true)
check("sound: console text points at Steam", M.consoleText((M.diagnose(withAudio({ input = "A", comms_input = "B" }), GOOD)), {}):find("Steam: Settings, Voice", 1, true) ~= nil, true)
check("sound: no audio facts, no sound lines", has(select(2, M.diagnose(laptop(1, 0), GOOD)), "Microphone: none found"), false)

-- Garbage in: no crash, no tips
-- Launch options that undo settings at every start.
do
	local t, r = M.diagnose({}, { launch = { "-windowed", "-dxlevel", "-autoconfig" } })
	check("launch: -dxlevel and -autoconfig are tips", ids(t), "launch_dxlevel,launch_autoconfig")
	check("launch: the tip says where to remove it", t[1].text:find("Launch options", 1, true) ~= nil, true)
	check("launch: all of them in the report", table.concat(r, "|"):find("Launch options: -windowed -dxlevel -autoconfig", 1, true) ~= nil, true)
	t, r = M.diagnose({}, { launch = { "-windowed", "-w" } })
	check("launch: harmless ones are no tip", ids(t), "")
	t, r = M.diagnose({}, { launch = {} })
	check("launch: none", table.concat(r, "|"):find("Launch options: none", 1, true) ~= nil, true)
	t, r = M.diagnose({}, {})
	check("launch: unknown, nothing said", table.concat(r, "|"):find("Launch options", 1, true), nil)
end

check("nil facts", ids((M.diagnose(nil, nil))), "")
check("junk adapters", ids((M.diagnose({ gpu_time_known = true, adapters = { 1, "x", { share = "1" } } }, nil))), "")

-- The game's web browser in the report.
check("browser: not known yet", M.browserLine(nil, nil), nil)
check("browser: stock", M.browserLine(86, false), "Web browser: Chromium 86, as Garry's Mod ships it")
check("browser: GModPatchTool's", M.browserLine(137, true), "Web browser: Chromium 137, replaced by GModPatchTool (it plays H.264 video)")
check("browser: version unknown", M.browserLine(0, false), "Web browser: Chromium, as Garry's Mod ships it")
-- Storage rows.
local DOT = " \194\183 "
local GB = 1024 * 1024 * 1024
check("bytes: GB", M.bytes(4.97 * GB), "5.0 GB")
check("bytes: MB", M.bytes(412 * 1048576), "412 MB")
check("bytes: a little is 1 MB", M.bytes(10), "1 MB")
check("bytes: nothing", M.bytes(0), "0 MB")
check("bytes: nonsense", M.bytes("x"), "0 MB")
do
	local rows, note = M.storageRows(nil)
	check("storage: nothing yet", #rows .. "|" .. tostring(note), "0|Not measured yet.")
	rows, note = M.storageRows({ scanning = true, done = false })
	check("storage: measuring", #rows == 0 and note:find("Measuring", 1, true) ~= nil, true)
	rows, note = M.storageRows({ done = true, free = 120 * GB, total = 931 * GB, items = {
		{ id = "cache", bytes = 4.97 * GB, files = 12340, present = true },
		{ id = "workshop", bytes = 29 * GB, files = 1204, present = true, capped = true },
		{ id = "data", bytes = 5, files = 1, present = true },
		{ id = "addons", bytes = 0, files = 0, present = true },
		{ id = "crashes", bytes = 99, files = 3, present = false },
		{ id = "unknown", bytes = 99, files = 3, present = true }, "junk",
	} })
	check("storage: measured, no note", note, nil)
	check("storage: Workshop first, at least when capped", rows[1][1] .. "=" .. rows[1][2],
		"Workshop content=at least 29.0 GB" .. DOT .. "1,204 files" .. DOT .. "downloaded again by Steam when a server or you need it")
	check("storage: the cache", rows[2][1] .. "=" .. rows[2][2], "Game cache=5.0 GB" .. DOT .. "12,340 files" .. DOT .. "rebuilt when needed")
	check("storage: one file", rows[3][2], "1 MB" .. DOT .. "1 file" .. DOT .. "saves and settings: not rebuilt")
	check("storage: empty, absent and unknown folders left out; the drive last", #rows .. "|" .. rows[4][1] .. "=" .. rows[4][2], "4|Free on this drive=120.0 GB of 931.0 GB")
end

-- Clean-up: which buttons, and what a finished one says.
do
	local state = { done = true, items = {
		{ id = "cache", bytes = 8.3 * GB, files = 20710, present = true },
		{ id = "downloads", bytes = 276 * 1048576, files = 262, present = true },
		{ id = "crashes", bytes = 5 * 1048576, files = 3, present = true },
		{ id = "workshop", bytes = 35 * GB, files = 694, present = true },
		{ id = "data", bytes = 9, files = 28, present = true },
	} }
	local list = M.cleanables(state)
	local ids = {}
	for _, c in ipairs(list) do ids[#ids + 1] = c.id .. "=" .. c.size end
	check("clean: only the folders that refill, with their sizes; three crash dumps aren't worth a button", table.concat(ids, ","), "cache=8.3 GB,downloads=276 MB")
	state.items[3].files = 9
	check("clean: more crash dumps than are kept get one", #M.cleanables(state), 3)
	check("clean: nothing measured, no buttons", #M.cleanables({ done = false }) + #M.cleanables(nil), 0)
	check("clean: said afterwards", M.cleanedText({ done = true, id = "cache", bytes = 8.1 * GB, files = 20100, kept = 610 }),
		"Cleared 8.1 GB (20,100 files) from the game cache. 610 files were in use and stayed.")
	check("clean: nothing in use", M.cleanedText({ done = true, id = "downloads", bytes = 276 * 1048576, files = 262, kept = 0 }),
		"Cleared 276 MB (262 files) from server downloads.")
	check("clean: crash dumps keep the newest", M.cleanedText({ done = true, id = "crashes", bytes = 3 * 1048576, files = 6, kept = 3 }),
		"Cleared 3 MB (6 files) from old crash dumps. The three newest crashes stayed.")
	check("clean: nothing went", M.cleanedText({ done = true, id = "cache", bytes = 0, files = 0, kept = 2 }),
		"Nothing could be cleared from the game cache. 2 files were in use and stayed.")
	check("clean: not finished", M.cleanedText({ done = false, id = "cache" }), nil)
end

-- What the player reads goes through M.T (doctor.lua puts the menu's lookup there); the report stays English.
do
	local english = M.T
	local facts = { arch = "x64", gpu_time_known = true, adapters = {
		{ name = "Intel UHD", vram_mb = 512, perf_rank = 2, power_rank = 1, share = 0.9 },
		{ name = "RTX {1}", vram_mb = 8192, perf_rank = 1, power_rank = 2, share = 0.05 } } }
	local before, reportBefore = M.diagnose(facts, { mcore = "1", queue = "-1" })
	local words = { ["Garry's Mod is using {0}. You have {1}."] = "Benutzt {0}, du hast {1}.", ["{0} files"] = "{0} Dateien",
		["Cleared {0} ({1} files) from {2}."] = "{1} Dateien ({0}) aus {2} entfernt.", ["the game cache"] = "dem Spielcache",
		["rebuilt when needed"] = "wird neu gebaut", ["The three newest crashes stayed."] = "Die drei neuesten bleiben." }
	M.T = function(s, ...) return M.fill(words[s] or s, ...) end
	local tips, report = M.diagnose(facts, { mcore = "1", queue = "-1" })
	check("text: a tip's title in the language, a name never filled", tips[1] and tips[1].title, "Benutzt Intel UHD, du hast RTX {1}.")
	check("text: the report stays English", table.concat(report, "|"), table.concat(reportBefore, "|"))
	local rows = M.storageRows({ done = true, items = { { id = "cache", present = true, files = 1200, bytes = 5 * 1048576 } } })
	check("text: a storage row", rows[1][2]:find("Dateien", 1, true) ~= nil and rows[1][2]:find("wird neu gebaut", 1, true) ~= nil, true)
	check("text: what a clean-up did", M.cleanedText({ done = true, id = "cache", files = 1200, bytes = 5 * 1048576, kept = 0 }):find("^1,200 Dateien %(.-%) aus dem Spielcache entfernt%.$") ~= nil, true)
	check("text: its button's folder", M.cleanables({ done = true, items = { { id = "cache", present = true, files = 3, bytes = 1 } } })[1].what, "dem Spielcache")
	M.T = english
	check("text: English again", M.diagnose(facts, { mcore = "1", queue = "-1" })[1].title, before[1].title)
end

print(("%d checks, %d failed"):format(count, failures))
os.exit(failures == 0 and 0 or 1)
