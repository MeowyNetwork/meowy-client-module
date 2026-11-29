-- PC doctor: what to tell the player, as pure functions (no GMod API), so it
-- can be tested with a plain Lua interpreter (tests/doctor_logic_test.lua).
-- Lua 5.1 compatible: Garry's Mod runs LuaJIT.
--
-- facts: meowy.DoctorFacts() (doctor.cpp): { arch, gpu_time_known, on_battery,
--   battery_saver, power_mode, adapters = { { name, vram_mb, perf_rank,
--   power_rank, share } }, audio = { output, input, comms_input,
--   output_handsfree, input_handsfree, inputs } }. Any field may be missing.
-- cvars: { mcore = gmod_mcore_test, queue = mat_queue_mode } as strings, or nil;
--   pack: what the pack does with multicore (meowy.MulticoreStatus, multicore.lua),
--   so the tip points to Meowy settings, not the console, when it's the pack's.
-- Everything stays on this PC. Nothing is changed: tips say what to do.

local M = {}

-- Text the player reads: the English is the key, {0} {1} are filled in from
-- what follows. doctor.lua puts the menu's lookup in M.T; until then, and in
-- tests, it's the English as written. The report (for a support message)
-- stays English whatever the language.
function M.fill(s, ...)
	local a = { ... }
	return (string.gsub(s, "{(%d)}", function(n) local v = a[tonumber(n) + 1]; if v ~= nil then return tostring(v) end end))
end
M.T = M.fill
local function T(...) return M.T(...) end

M.MIN_SHARE = 0.5   -- the adapter with at least this much of the game's GPU time draws it

-- How much each tip matters: "high" (a big, fixable slowdown or crashes) or "medium".
M.SEVERITY = { gpu = "high", mcore = "high", branch = "high", queue = "medium", battery = "medium", battery_saver = "medium", power_mode = "medium",
	mic_handsfree = "medium", mic_two = "medium" }

local function str(v) return type(v) == "string" and v or "" end

-- The adapter drawing the game: most of this process's GPU time, if known.
function M.inUse(facts)
	if type(facts) ~= "table" or facts.gpu_time_known ~= true or type(facts.adapters) ~= "table" then return nil end
	local best
	for _, a in ipairs(facts.adapters) do
		if type(a) == "table" and type(a.share) == "number" and a.share >= M.MIN_SHARE and (not best or a.share > best.share) then
			best = a
		end
	end
	return best
end

-- The strongest adapter: Windows' first "high performance" choice, else the
-- one with the most video memory.
function M.strongest(facts)
	if type(facts) ~= "table" or type(facts.adapters) ~= "table" then return nil end
	local best
	for _, a in ipairs(facts.adapters) do
		if type(a) == "table" and a.perf_rank == 1 then return a end
		if type(a) == "table" and (not best or (tonumber(a.vram_mb) or 0) > (tonumber(best.vram_mb) or 0)) then best = a end
	end
	return best
end

local function gameExe(arch)
	if arch == "x86" then return "GarrysMod\\hl2.exe" end
	return "GarrysMod\\bin\\win64\\gmod.exe"
end

M.BRANCH_STEPS = "In Steam: Library, right-click Garry's Mod, Properties, Betas, and pick "
	.. "\"x86-64 - Chromium + 64-bit binaries\"."

-- Returns tips (each { id, title, text, action?, action_label? }) and report
-- lines (what was found, tip or not).
function M.diagnose(facts, cvars)
	facts = type(facts) == "table" and facts or {}
	cvars = type(cvars) == "table" and cvars or {}
	local tips, report = {}, {}

	-- GPU
	local adapters = type(facts.adapters) == "table" and facts.adapters or {}
	local used, strong = M.inUse(facts), M.strongest(facts)
	for _, a in ipairs(adapters) do
		if type(a) == "table" then
			local line = ("GPU: %s (%d MB)"):format(str(a.name), tonumber(a.vram_mb) or 0)
			if a == used then line = line .. (", drawing the game (%d%% of its GPU time)"):format(math.floor(a.share * 100 + 0.5)) end
			report[#report + 1] = line
		end
	end
	if #adapters > 1 and not used then
		report[#report + 1] = "Couldn't tell which GPU draws the game."
	end
	if used and strong and used ~= strong then
		local usedVram, strongVram = tonumber(used.vram_mb) or 0, tonumber(strong.vram_mb) or 0
		local weaker = used.power_rank == 1 or strongVram >= 2 * math.max(usedVram, 1)
		if weaker and strongVram > usedVram then
			tips[#tips + 1] = {
				id = "gpu",
				title = T("Garry's Mod is using {0}. You have {1}.", str(used.name), str(strong.name)),
				text = T("Open Windows' Graphics settings, add Garry's Mod (Browse: steamapps\\common\\{0}), "
					.. "choose Options, pick High performance ({1}), Save, and restart Garry's Mod.", gameExe(facts.arch), str(strong.name)),
				action = "graphics_settings",
				action_label = "Open Graphics settings",
			}
		end
	end

	-- Power
	local saverTip = false
	if facts.on_battery == true then
		tips[#tips + 1] = { id = "battery", title = "You're running on battery.",
			text = "Laptops slow down on battery. Plug in for full speed." }
		report[#report + 1] = "Power: on battery"
	elseif facts.on_battery == false then
		report[#report + 1] = "Power: plugged in"
	end
	if facts.battery_saver == true or facts.power_mode == "battery_saver" then
		saverTip = true
		tips[#tips + 1] = { id = "battery_saver", title = "Battery saver is on.",
			text = "It holds the game back. Turn it off in Windows' quick settings, or in Settings, System, Power & battery." }
	end
	if not saverTip and facts.power_mode == "better_battery" then
		tips[#tips + 1] = { id = "power_mode", title = "Windows is set to save power.",
			text = "In Settings, System, Power & battery, set Power mode to Best performance (or Balanced)." }
	end
	if type(facts.power_mode) == "string" then report[#report + 1] = "Power mode: " .. facts.power_mode:gsub("_", " ") end

	-- Multicore
	local mcore, queue = tonumber(cvars.mcore), tonumber(cvars.queue)
	-- Cvars read back as "-1.00"; show whole numbers as typed ("-1").
	local function plain(v)
		local n = tonumber(v)
		if n and n == math.floor(n) then return ("%d"):format(n) end
		return v or "unknown"
	end
	report[#report + 1] = ("Multicore: gmod_mcore_test %s, mat_queue_mode %s"):format(plain(cvars.mcore), plain(cvars.queue))
	-- cvars.pack: what the pack does with it (multicore_logic.lua's status):
	-- "managed", "setting_off", "guard_off", or nil (the pack leaves it alone).
	local pack = cvars.pack
	if pack == "managed" then
		report[#report + 1] = "Multicore setting: on (Meowy settings), turned on by the pack"
	elseif pack == "setting_off" then
		report[#report + 1] = "Multicore setting: off in Meowy settings"
	elseif pack == "guard_off" then
		report[#report + 1] = "Multicore setting: off after two crashes in a row with it on"
	end
	if mcore == 0 and pack == "managed" then
		tips[#tips + 1] = { id = "mcore", title = "Multicore rendering is off.",
			text = "The pack turns it on at every start (Meowy settings, Multicore rendering), but something turned it "
				.. "off since: a server or a config file. Restarting Garry's Mod turns it on again." }
	elseif mcore == 0 and pack == "setting_off" then
		tips[#tips + 1] = { id = "mcore", title = "Multicore rendering is off.",
			text = "Turn on Multicore rendering in Meowy settings (General). It's much faster on most PCs, and the pack "
				.. "then turns it on at every start. If the game gets unstable, turn it off again." }
	elseif mcore == 0 and pack == "guard_off" then
		tips[#tips + 1] = { id = "mcore", title = "Multicore rendering is off.",
			text = "The pack turned it off after Garry's Mod closed unexpectedly twice in a row with it on. To try it "
				.. "again, turn on Multicore rendering in Meowy settings (General)." }
	elseif mcore == 0 then
		tips[#tips + 1] = { id = "mcore", title = "Multicore rendering is off.",
			text = "Type gmod_mcore_test 1 in the console, then rejoin. It's much faster on most PCs. If the game "
				.. "gets unstable, set it back to 0." }
	elseif mcore == 1 and queue == 0 then
		tips[#tips + 1] = { id = "queue", title = "mat_queue_mode 0 turns multicore rendering off.",
			text = "Type mat_queue_mode -1 in the console to let the game decide." }
	end

	-- Branch
	if facts.arch == "x86" then
		tips[#tips + 1] = { id = "branch", title = "You're on the 32-bit game.",
			text = T("It crashes when it runs out of memory on big maps. Switch to the 64-bit one:") .. " " .. T(M.BRANCH_STEPS),
			action = "branch_guide", action_label = "How to switch branches" }
		report[#report + 1] = "Game: 32-bit"
	elseif facts.arch == "x64" then
		report[#report + 1] = "Game: 64-bit"
	end

	-- Sound and the microphone. Voice chat records through Steam, not the game:
	-- the mic Steam's voice settings pick is the one others hear.
	local audio = type(facts.audio) == "table" and facts.audio or nil
	if audio then
		local output, input, comms = str(audio.output), str(audio.input), str(audio.comms_input)
		report[#report + 1] = "Sound: " .. (output ~= "" and output or "no output device")
		report[#report + 1] = "Microphone: " .. (input ~= "" and input or "none found")
		if comms ~= "" and comms ~= input then report[#report + 1] = "Calls microphone: " .. comms end
		if input ~= "" and audio.input_handsfree == true then
			tips[#tips + 1] = { id = "mic_handsfree", title = "Your mic is a Bluetooth headset's hands-free mic.",
				text = "While voice chat is open, Bluetooth drops the headset's sound to phone quality, and some headsets "
					.. "then play the game on the wrong device. A wired or USB mic, or the headset's own USB dongle, sounds much better.",
				action = "sound_settings", action_label = "Open Sound settings" }
		elseif input ~= "" and comms ~= "" and comms ~= input then
			tips[#tips + 1] = { id = "mic_two", title = "Windows has two default microphones.",
				text = T("Your default mic is {0}, but calls use {1}, and Steam's voice chat may pick either. "
					.. "Set both to the mic you talk into in Windows' Sound settings, then choose it in Steam, Settings, Voice.", input, comms),
				action = "steam_voice", action_label = "Open Steam voice settings" }
		end
	end

	-- Launch options that undo the player's settings at every start
	-- (cvars.launch: the game's "-" options, lower case, without values).
	if type(cvars.launch) == "table" then
		local has = {}
		for _, name in ipairs(cvars.launch) do has[tostring(name)] = true end
		if has["-dxlevel"] then
			tips[#tips + 1] = { id = "launch_dxlevel", title = "The -dxlevel launch option is still set.",
				text = "It is meant to be used once: left in, it puts your video settings back to that level's defaults at "
					.. "every start. Remove it: in Steam, right-click Garry's Mod, Properties, Launch options." }
		end
		if has["-autoconfig"] then
			tips[#tips + 1] = { id = "launch_autoconfig", title = "The -autoconfig launch option is still set.",
				text = "It resets your video and performance settings to the defaults at every start. Remove it: in Steam, "
					.. "right-click Garry's Mod, Properties, Launch options." }
		end
		local shown = {}
		for _, name in ipairs(cvars.launch) do shown[#shown + 1] = tostring(name) end
		report[#report + 1] = "Launch options: " .. (#shown > 0 and table.concat(shown, " ") or "none")
	end

	for _, t in ipairs(tips) do t.severity = t.severity or M.SEVERITY[t.id] or "medium" end
	return tips, report
end

function M.summary(tips)
	local n = type(tips) == "table" and #tips or 0
	if n == 0 then return "No tips" end
	return n == 1 and "1 tip" or (n .. " tips")
end

-- The game's web browser, for the report: stock, or GModPatchTool's (the only
-- widely used tool that replaces it; it's known by playing H.264 video, which
-- the game's own browser can't). chrome: Chromium's major version (0 unknown).
function M.browserLine(chrome, h264)
	if chrome == nil then return nil end
	local version = (tonumber(chrome) or 0) > 0 and ("Chromium " .. math.floor(chrome)) or "Chromium"
	if h264 then
		return "Web browser: " .. version .. ", replaced by GModPatchTool (it plays H.264 video)"
	end
	return "Web browser: " .. version .. ", as Garry's Mod ships it"
end

-- Storage (storage.h): what the game's folders take, as rows for the doctor
-- tab and meowy_storage. "4.9 GB", "412 MB", "0 MB" (1024-based).
function M.bytes(n)
	n = tonumber(n) or 0
	if n ~= n or n <= 0 then return "0 MB" end
	local mb = n / 1048576
	if mb < 1000 then return math.max(1, math.floor(mb + 0.5)) .. " MB" end
	return string.format("%.1f GB", mb / 1024)
end
local function thousands(n)
	local s = tostring(math.floor(tonumber(n) or 0))
	local out = s:reverse():gsub("(%d%d%d)", "%1,"):reverse()
	return (out:gsub("^,", ""))
end
M.STORAGE = {
	{ "workshop", "Workshop content", "downloaded again by Steam when a server or you need it" },
	{ "cache", "Game cache", "rebuilt when needed" },
	{ "downloads", "Server downloads", "sent again by a server that needs them" },
	{ "addons", "Addons folder", "addons you put there yourself" },
	{ "data", "Addon data", "saves and settings: not rebuilt" },
	{ "crashes", "Crash dumps", "only useful for a crash report" },
	{ "pack", "Meowy Client Pack", "its caches and settings" },
}
-- state: meowy.StorageState()'s table. Returns rows ({ label, text }) and a
-- note: nil when measured, else why there's nothing yet.
function M.storageRows(state)
	if type(state) ~= "table" or not state.done then
		return {}, (type(state) == "table" and state.scanning) and "Measuring your folders\226\128\166 open this tab again in a moment."
			or "Not measured yet."
	end
	local by = {}
	for _, item in ipairs(type(state.items) == "table" and state.items or {}) do
		if type(item) == "table" and type(item.id) == "string" then by[item.id] = item end
	end
	local rows = {}
	for _, def in ipairs(M.STORAGE) do
		local item = by[def[1]]
		if item and item.present and (tonumber(item.files) or 0) > 0 then
			local files = tonumber(item.files) or 0
			rows[#rows + 1] = { def[2], (item.capped and T("at least {0}", M.bytes(item.bytes)) or M.bytes(item.bytes)) .. " \194\183 "
				.. (files == 1 and T("1 file") or T("{0} files", thousands(files))) .. " \194\183 " .. T(def[3]) }
		end
	end
	local free, total = tonumber(state.free) or 0, tonumber(state.total) or 0
	if total > 0 then rows[#rows + 1] = { "Free on this drive", T("{0} of {1}", M.bytes(free), M.bytes(total)) } end
	return rows, nil
end

-- Clearing (storage.h): the three folders that refill by themselves.
-- { id, what it's called in a sentence, the fewest files worth a button }.
M.CLEANABLE = {
	{ "cache", "the game cache", 1 },
	{ "downloads", "server downloads", 1 },
	{ "crashes", "old crash dumps", 4 },   -- the three newest always stay
}
-- The buttons worth showing for a measured state: { id, what, size = "8.3 GB" }.
function M.cleanables(state)
	local out = {}
	if type(state) ~= "table" or not state.done then return out end
	local by = {}
	for _, item in ipairs(type(state.items) == "table" and state.items or {}) do
		if type(item) == "table" and type(item.id) == "string" then by[item.id] = item end
	end
	for _, def in ipairs(M.CLEANABLE) do
		local item = by[def[1]]
		if item and item.present and (tonumber(item.files) or 0) >= def[3] then
			out[#out + 1] = { id = def[1], what = T(def[2]), size = M.bytes(item.bytes) }
		end
	end
	return out
end
-- What a finished clean-up did, in a sentence. r: meowy.StorageCleanState()'s table.
function M.cleanedText(r)
	if type(r) ~= "table" or not r.done then return nil end
	local what = T("that folder")
	for _, def in ipairs(M.CLEANABLE) do if def[1] == r.id then what = T(def[2]) end end
	local files, kept = math.floor(tonumber(r.files) or 0), math.floor(tonumber(r.kept) or 0)
	local out
	if files <= 0 then
		out = T("Nothing could be cleared from {0}.", what)
	else
		out = files == 1 and T("Cleared {0} (1 file) from {1}.", M.bytes(r.bytes), what)
			or T("Cleared {0} ({1} files) from {2}.", M.bytes(r.bytes), thousands(files), what)
	end
	if kept > 0 and r.id ~= "crashes" then
		out = out .. " " .. (kept == 1 and T("1 file was in use and stayed.") or T("{0} files were in use and stayed.", thousands(kept)))
	elseif r.id == "crashes" and kept > 0 then
		out = out .. " " .. T("The three newest crashes stayed.")   -- each a dump and its report: `kept` counts files
	end
	return out
end

-- What meowy_doctor prints.
function M.consoleText(tips, report)
	local out = { "[Meowy Client Pack] PC doctor: " .. M.summary(tips) }
	for i, t in ipairs(tips or {}) do
		out[#out + 1] = ("  %d. %s %s"):format(i, t.title, t.text)
		if t.action == "graphics_settings" then out[#out + 1] = "     (Settings: ms-settings:display-advancedgraphics)" end
		if t.action == "sound_settings" then out[#out + 1] = "     (Settings: ms-settings:sound)" end
		if t.action == "steam_voice" then out[#out + 1] = "     (Steam: Settings, Voice)" end
	end
	for _, line in ipairs(report or {}) do out[#out + 1] = "  - " .. line end
	return table.concat(out, "\n") .. "\n"
end

return M
