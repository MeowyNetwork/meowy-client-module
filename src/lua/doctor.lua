-- PC doctor, menu state. Runs with `Doctor` (doctor_logic.lua) in scope:
-- module.cpp joins the files into one chunk, before resilience.lua, which
-- shows the doctor as a tab of the settings window through `DoctorUI`.
-- meowy_doctor prints the same findings to the console. Read-only and local:
-- nothing is changed and nothing is sent anywhere.
local meowy, Doctor = meowy, Doctor

-- The doctor's text in the menu's language (UI.T is menu_page.lua's lookup;
-- without it, the English), for its rules too (Doctor.T).
local function T(s, ...)
	if UI and UI.T then return UI.T(s, ...) end
	return Doctor.fill(s, ...)
end
Doctor.T = T

local function cvarString(name)
	local cv = GetConVar and GetConVar(name)
	if cv then return cv:GetString() end
	if GetConVarString then
		local v = GetConVarString(name)
		if v ~= "" then return v end
	end
	return nil
end

-- Sound that follows Windows' default output (audio_watch.h): the game opens
-- its sound device once, so headphones plugged in later stay silent until a
-- restart (Facepunch issue #6388). When the default output changes, the
-- game's sound is restarted (snd_restart) 1.5 s later, not while a join
-- loads, at most once every 10 s. snd_restart stops every sound for a moment,
-- so it runs only on a real change, never on a timer.
local followSetting = meowy.Setting and meowy.Setting("meowy_audio_follow", "1",
	"Meowy Client Pack: when Windows' default sound device changes (headphones plugged in), restart the game's sound so it follows (0 = off)")
local function followOn() return followSetting == nil or followSetting:GetBool() end
local audio = { next = 0, lastRestart = -math.huge }
hook.Add("Think", "MeowyClientPack.AudioFollow", function()
	local now = SysTime()
	if now < audio.next then return end
	audio.next = now + 0.25
	local n = meowy.AudioChanges and meowy.AudioChanges()
	if n == nil then audio.next = math.huge return end   -- can't watch: stop asking
	if audio.seen == nil then audio.seen = n return end
	if n ~= audio.seen then audio.seen, audio.changedAt = n, now end
	if not audio.changedAt or now - audio.changedAt < 1.5 or IsInLoading() or now - audio.lastRestart < 10 then return end
	audio.changedAt = nil
	if not followOn() then return end
	audio.lastRestart = now
	if meowy.ConsoleRun then meowy.ConsoleRun("snd_restart") else RunConsoleCommand("snd_restart") end
	MsgN("[Meowy Client Pack] sound: Windows' default output changed; restarted the game's sound to follow it")
end)

local DoctorUI = {}

function DoctorUI.diagnose()
	local ok, facts = pcall(meowy.DoctorFacts)
	if not ok or type(facts) ~= "table" then facts = {} end
	-- What the pack does with multicore (multicore.lua, a later chunk; nil without it).
	local okStatus, pack = pcall(function() return meowy.MulticoreStatus and meowy.MulticoreStatus() end)
	local tips, report = Doctor.diagnose(facts, { mcore = cvarString("gmod_mcore_test"), queue = cvarString("mat_queue_mode"),
		pack = okStatus and pack or nil,
		launch = (function()
			local ok2, list = pcall(function() return meowy.LaunchOptions and meowy.LaunchOptions() end)
			return ok2 and list or nil
		end)() })
	-- The last crash (crash.lua, a later chunk): its reading, with the window a click away.
	local okCrash, crash = pcall(function() return meowy.CrashLast and meowy.CrashLast() end)
	if okCrash and type(crash) == "table" and os.time() - (crash.time or 0) < 7 * 86400 then
		table.insert(tips, 1, { id = "crash", severity = "medium", title = "Garry's Mod closed unexpectedly not long ago.",
			text = crash.cause, run = function() meowy.CrashExplain() end, action_label = "What happened?" })
		report[#report + 1] = "Last crash: " .. tostring(crash.what)
	end
	-- The game's web browser (menu_page.lua, a later chunk): stock or GModPatchTool's.
	local okCef, chrome, h264 = pcall(function() if MeowyClientPackCef then return MeowyClientPackCef() end end)
	local browserLine = okCef and Doctor.browserLine(chrome, h264) or nil
	if browserLine then report[#report + 1] = browserLine end
	if type(facts.audio) == "table" then
		report[#report + 1] = "Sound device changes: " .. (not followOn() and "not followed (meowy_audio_follow 0)"
			or audio.next == math.huge and "can't be watched" or "followed")
	end
	return tips, report
end

-- Storage: start measuring (a worker thread; nothing if one ran in the last
-- minute) and give what's known now as rows, or a note while there's nothing.
-- Clearing: arm = the id whose button was clicked once (armAt: when), running
-- = the id being cleared, last = the last clean-up's result, waiting = a scan
-- is awaited, note = a line to show once ("leave the server first").
DoctorUI.clean = { arm = nil, armAt = 0, running = nil, last = nil, waiting = false, note = nil }
local CLEAN_ARMED = 8   -- seconds a first click stays armed

function DoctorUI.storage()
	if not (meowy.StorageScan and meowy.StorageState) then return nil end
	local st = DoctorUI.clean
	-- A clean-up that's done: kept for the page, and the folders are measured again at once.
	if st.running and meowy.StorageCleanState then
		local okClean, r = pcall(meowy.StorageCleanState)
		if okClean and type(r) == "table" and r.done and not r.running then
			st.running, st.last = nil, r
			pcall(meowy.StorageScan, true)
		end
	end
	pcall(meowy.StorageScan)
	local ok, state = pcall(meowy.StorageState)
	state = ok and type(state) == "table" and state or nil
	local rows, note = Doctor.storageRows(state)
	return rows, note, state
end

-- Whether the doctor page should be built again now: a clean-up or a scan it
-- was waiting for has finished, or an armed button has timed out.
function DoctorUI.storagePoll()
	local st = DoctorUI.clean
	if st.arm and SysTime() - st.armAt > CLEAN_ARMED then
		st.arm = nil
		return true
	end
	if st.running and meowy.StorageCleanState then
		local ok, r = pcall(meowy.StorageCleanState)
		if ok and type(r) == "table" and r.done and not r.running then return true end
		return false
	end
	if st.waiting and meowy.StorageState then
		local ok, state = pcall(meowy.StorageState)
		if ok and type(state) == "table" and state.done and not state.scanning then return true end
	end
	return false
end

-- A clean-up button's click: the first arms it, the second (within a few
-- seconds) deletes. Never while on a server: its files are in use then.
function DoctorUI.cleanClick(id)
	local st = DoctorUI.clean
	st.note = nil
	if IsInGame() or IsInLoading() then
		st.arm, st.note = nil, "Leave the server first: the game is using these files."
		return
	end
	if st.running then return end
	if st.arm == id and SysTime() - st.armAt <= CLEAN_ARMED then
		st.arm = nil
		local ok, started = pcall(meowy.StorageClean, id)
		if ok and started then
			st.running, st.last = id, nil
		else
			st.note = "The clean-up couldn't start."
		end
	else
		st.arm, st.armAt = id, SysTime()
	end
end

-- "GPU: NVIDIA ... (8017 MB), drawing the game" -> { "GPU", "NVIDIA ... drawing the game" }
local function splitLine(line)
	local key, value = tostring(line):match("^([^:]+):%s*(.+)$")
	if key and #key <= 18 then
		-- Sentence case, except a value that starts with a cvar ("gmod_mcore_test 1").
		if not value:match("^%S*_") then value = value:sub(1, 1):upper() .. value:sub(2) end
		return { key, value }
	end
	return { "", tostring(line) }
end

-- The PC doctor tab's contents, as blocks for the settings window to stack:
-- a verdict card, one card per tip (with its button), then what was checked.
function DoctorUI.build(tips, report, storageRows, storageNote, storageState, refresh)
	local C, S = UI.C, UI.S
	local blocks = {}

	local verdict = UI.Card(nil)
	if #tips == 0 then
		verdict.badge = { "check", "green" }
		verdict:Add(UI.Text(verdict, "Your PC is set up well", "MeowyPack.Heading", C.text))
		verdict:Add(UI.Text(verdict, "Garry's Mod runs on your strongest graphics card, multicore is on and nothing is holding it back.", "MeowyPack.Small", C.body), S(4))
	else
		verdict.badge = { "alert", "amber" }
		verdict:Add(UI.Text(verdict, #tips == 1 and T("1 thing to look at") or T("{0} things to look at", #tips), "MeowyPack.Heading", C.text))
		verdict:Add(UI.Text(verdict, "Fixing these can make the game noticeably smoother on this PC.", "MeowyPack.Small", C.body), S(4))
	end
	blocks[#blocks + 1] = verdict

	for _, tip in ipairs(tips) do
		local card = UI.Card(nil)
		card.badge = { "alert", tip.severity == "high" and "accent" or "amber" }
		card.meowyTip = tip.id
		card:Add(UI.Text(card, tip.title, "MeowyPack.Heading", C.text))
		card:Add(UI.Text(card, tip.text, "MeowyPack.Small", C.body), S(4))
		if tip.run then
			-- A tip the pack answers itself (the crash explainer).
			local run = tip.run
			card:Add(UI.Button(card, tip.action_label or "Open", "primary", function() run() end), S(14))
		elseif tip.action then
			local action = tip.action
			card:Add(UI.Button(card, tip.action_label or "Open", "primary", function() meowy.DoctorOpen(action) end), S(14))
		end
		card.gapBefore = S(10)
		blocks[#blocks + 1] = card
	end

	local label = UI.Label(nil, "What was checked")
	label.gapBefore = S(22)
	blocks[#blocks + 1] = label
	local rows = {}
	for _, line in ipairs(report) do rows[#rows + 1] = splitLine(line) end
	local details = UI.Details(nil, rows)
	details.gapBefore = S(10)
	blocks[#blocks + 1] = details

	-- Storage: what the game's folders take on disk (measured, never changed).
	if storageRows then
		local sl = UI.Label(nil, "Storage")
		sl.gapBefore = S(22)
		sl.meowyStorage = "label"
		blocks[#blocks + 1] = sl
		if #storageRows > 0 then
			local sd = UI.Details(nil, storageRows)
			sd.gapBefore = S(10)
			sd.meowyStorage = "rows"
			blocks[#blocks + 1] = sd
		else
			local st = UI.Text(nil, storageNote or "Not measured yet.", "MeowyPack.Small", C.body)
			st.gapBefore = S(10)
			st.meowyStorage = "note"
			blocks[#blocks + 1] = st
		end
		-- Clearing what refills by itself: a click arms a button, a second deletes.
		local clean = DoctorUI.clean
		local function line(text, tag)
			local t = UI.Text(nil, text, "MeowyPack.Small", C.body)
			t.gapBefore = S(10)
			t.meowyStorage = tag
			blocks[#blocks + 1] = t
		end
		if clean.running then
			line("Clearing\226\128\166", "clearing")
		elseif meowy.StorageClean then
			if clean.last then
				local said = Doctor.cleanedText(clean.last)
				if said then line(said, "cleared") end
			end
			if clean.note then line(clean.note, "cleannote") end
			for _, c in ipairs(Doctor.cleanables(storageState)) do
				local armed = clean.arm == c.id
				local label = armed and T("Click again to delete {0}", c.size) or T("Clear {0} ({1})", c.what, c.size)
				local id = c.id
				local b = UI.Button(nil, label, armed and "primary" or "secondary", function()
					DoctorUI.cleanClick(id)
					if refresh then refresh() end
				end)
				b.gapBefore = S(8)
				b.meowyClean = id
				blocks[#blocks + 1] = b
			end
			if #Doctor.cleanables(storageState) > 0 then
				line("Deleted for good, not to the recycle bin. The game and its servers fetch these again when they're needed, "
					.. "so the next join to each server takes longer once.", "cleanhelp")
			end
		end
	end

	local note = UI.Text(nil, "Nothing here changes a setting, and nothing leaves your PC. Only the Clear buttons delete anything.", "MeowyPack.Small", C.dim)
	note.gapBefore = S(18)
	blocks[#blocks + 1] = note
	return blocks
end

if concommand then
	-- meowy_storage: the same rows in the console (run it again once measuring is done).
	concommand.Add("meowy_storage", function()
		local rows, note = DoctorUI.storage()
		if not rows then MsgN("[Meowy Client Pack] storage: unavailable") return end
		MsgN("[Meowy Client Pack] storage" .. (note and (": " .. note) or ":"))
		for _, r in ipairs(rows) do MsgN("  " .. r[1] .. ": " .. r[2]) end
	end, nil, "Meowy Client Pack: what the game's folders take on disk (read-only)")
	concommand.Add("meowy_doctor", function()
		local tips, report = DoctorUI.diagnose()
		Msg(Doctor.consoleText(tips, report))
	end, nil, "Meowy Client Pack: check this PC for common slowdowns (read-only)")
end
