-- Connection resilience's menu glue (src/lua/resilience.lua) against a stubbed
-- Garry's Mod menu state, no game. It runs the same joined chunk module.cpp runs:
--   lua tests/resilience_menu_test.lua        (from the repository root; Lua 5.1+)
-- What it can't show: that the engine's IsTimingOut / GetTimeSinceLastReceived
-- read correctly in game, or that the menu state's Derma looks right.
local here = (arg and arg[0] or ""):match("^(.*)[/\\]") or "."
local function readFile(p) local f = assert(io.open(p, "rb")) local s = f:read("*a") f:close() return s end
-- The same order as module.cpp's ResilienceChunk: the UI kit, the rules, the PC doctor, the glue.
local chunkText = "local UI = (function()\n" .. readFile(here .. "/../src/lua/ui.lua") .. "\nend)()\n"
	.. "local Logic = (function()\n" .. readFile(here .. "/../src/lua/resilience_logic.lua")
	.. "\nend)()\n" .. "local Doctor = (function()\n" .. readFile(here .. "/../src/lua/doctor_logic.lua")
	.. "\nend)()\n" .. readFile(here .. "/../src/lua/doctor.lua") .. "\n"
	.. readFile(here .. "/../src/lua/resilience.lua")
	-- The Home card, as module.cpp appends it.
	.. "\nlocal Home = (function(...)\n" .. readFile(here .. "/../src/lua/home_logic.lua") .. "\nend)(Logic);\n"
	.. "local Content = (function()\n" .. readFile(here .. "/../src/lua/content_logic.lua") .. "\nend)();\n"
	.. "(function()\n" .. readFile(here .. "/../src/lua/home.lua") .. "\nend)();\n"
	.. "(function()\nlocal BrowseLogic = (function()\n" .. readFile(here .. "/../src/lua/browse_logic.lua") .. "\nend)()\n"
	.. readFile(here .. "/../src/lua/menu_page.lua") .. "\nend)()\n"
	-- Parties, as module.cpp appends them.
	.. ";(function()\nlocal PartyLogic = (function()\n" .. readFile(here .. "/../src/lua/party_logic.lua") .. "\nend)()\n"
	.. readFile(here .. "/../src/lua/party.lua") .. "\nend)()\n"
	-- The Meowy console, as module.cpp appends it.
	.. ";(function()\nlocal ConsoleLogic = (function()\n" .. readFile(here .. "/../src/lua/console_logic.lua") .. "\nend)()\n"
	.. readFile(here .. "/../src/lua/console.lua") .. "\nend)()\n"
	-- The settings guard, likewise.
	.. ";(function()\nlocal SettingsGuard = (function()\n" .. readFile(here .. "/../src/lua/settings_guard_logic.lua") .. "\nend)()\n"
	.. readFile(here .. "/../src/lua/settings_guard.lua") .. "\nend)()\n"
	-- Multicore rendering, likewise.
	.. ";(function()\nlocal MulticoreLogic = (function()\n" .. readFile(here .. "/../src/lua/multicore_logic.lua") .. "\nend)()\n"
	.. readFile(here .. "/../src/lua/multicore.lua") .. "\nend)()\n"
	-- The crash explainer, likewise.
	.. ";(function()\nlocal CrashLogic = (function()\n" .. readFile(here .. "/../src/lua/crash_logic.lua") .. "\nend)()\n"
	.. readFile(here .. "/../src/lua/crash.lua") .. "\nend)()\n"
local loadstring = loadstring or load

local failures, count = 0, 0
local function check(name, got, want)
	count = count + 1
	if got ~= want then
		failures = failures + 1
		print(("FAIL %s: got %s, want %s"):format(name, tostring(got), tostring(want)))
	end
end

local OURS = "138.201.62.52:27015"

-- Garry's Mod's Lua adds `continue` as a keyword: as a bare name (a table key,
-- a field, a variable) the whole chunk fails to compile in game, though plain
-- Lua takes it.
do
	local code = chunkText:gsub("%[(=*)%[.-%]%1%]", ""):gsub("%-%-[^\n]*", ""):gsub('"[^"\n]*"', ""):gsub("'[^'\n]*'", "")
	local bad = code:match("[%w_%.]*continue%s*=[^=]") or code:match("%.continue[^%w_]") or code:match("local%s+continue[^%w_]")
	check("no `continue` used as a name (a keyword in Garry's Mod's Lua)", bad, nil)
end

-- A fresh fake menu state per scenario.
local function world(opts)
	local w = {
		now = 0, state = "none", address = nil, timingOut = nil, silence = nil, inGame = false, loading = false,
		restartUntil = nil, commands = {}, settingsText = opts.settings or "", crashed = opts.crashed, backupList = opts.backupList,
		cl_timeout = "30", pingAnswer = true, pingPass = false, buttons = {}, think = nil, jsCalls = 0,
	}
	-- Globals the menu state doesn't have: touching one fails the test, the way
	-- it fails in game ("attempt to call global 'RealTime' (a nil value)").
	local NOT_IN_MENU = { RealTime = true, CurTime = true, FrameTime = true, RealFrameTime = true,
		LocalPlayer = true, player = true, ents = true, net = true, timer = true,
		TEXT_ALIGN_LEFT = true, TEXT_ALIGN_CENTER = true, TEXT_ALIGN_RIGHT = true, TEXT_ALIGN_TOP = true, TEXT_ALIGN_BOTTOM = true }
	local env = setmetatable({}, { __index = function(_, k)
		if NOT_IN_MENU[k] then error("menu state has no global '" .. k .. "'", 2) end
		return _G[k]
	end })
	env.meowy = {
		ResilienceWatch = function()
			if w.state == "ours" then return "ours", w.address, w.timingOut, w.silence end
			-- Another public server: its address and health too (w.otherAddress).
			if w.state == "other" and w.otherAddress then return "other", w.otherAddress, w.timingOut, w.silence end
			return w.state
		end,
		-- Whether a restart notice is in force, and the server it came from (w.restartOn; nil: ours).
		ResilienceRestartExpected = function() return w.restartUntil ~= nil and w.now <= w.restartUntil, w.restartOn or "" end,
		ResilienceClearRestart = function() w.restartUntil = nil end,
		ResilienceSettingsRead = function() return w.settingsText end,
		ResilienceSettingsWrite = function(t) w.settingsText = t return true end,
		-- Multicore rendering (module.cpp): the managed flag the client realm reads,
		-- and the text native writes at a clean exit.
		SetMulticoreManaged = function(on) w.mcManaged = on end,
		MulticoreGuardAtExit = function(text) w.mcAtExit = text end,
		-- Whether Garry's Mod wrote a crash report since (opts.crashReport); what was asked.
		CrashSince = function(since) w.crashSinceAsked = since return opts.crashReport == true end,
		-- Discord status (module.cpp's DiscordAllow): each call kept, in order.
		DiscordAllow = function(on) w.discordCalls = w.discordCalls or {} w.discordCalls[#w.discordCalls + 1] = on w.discord = on end,
		-- The pack's own status on other servers: each call kept (false for a clear).
		DiscordAnywhere = function(a) w.anywhere = w.anywhere or {} w.anywhere[#w.anywhere + 1] = a or false end,
		-- A server the player granted "discord" is showing its own status (w.discordByServer).
		DiscordByServer = function() return w.discordByServer == true end,
		-- Steam's timeline mode: each change kept.
		TimelineMode = function(m) w.timeline = w.timeline or {} w.timeline[#w.timeline + 1] = m return true end,
		ResilienceSession = function(on, name) w.session = on w.sessionName = name w.marks = (w.marks or 0) + 1 end,
		ResilienceCrashedSession = function() return w.crashed, w.crashedName end,
		-- Continue: native keeps the engine's address (w.otherAddress on another server).
		LastServerMark = function(name)
			w.lastMarks = (w.lastMarks or 0) + 1
			local address = w.state == "ours" and OURS or w.otherAddress
			if not address then return false end
			w.last = { address, name, w.osTime }
			return true
		end,
		LastServer = function() if w.last then return w.last[1], w.last[2], w.last[3] end end,
		-- The Home card: our address, and the game's own query over w.lists[type].
		OurServerAddress = function() return OURS end,
		MenuShellJs = function() return opts.noPage and "" or "/*shell*/" end,
		-- The engine's connection now: our address while on ours, w.otherNow elsewhere.
		ServerNow = function()
			if w.state == "ours" then return OURS, w.latency, w.loss, w.connected end
			if w.state == "other" then return w.otherNow, w.latency, w.loss, w.connected end
			return nil
		end,
		-- What the player allowed other servers (server_grants.h): w.grants is
		-- { [address] = { discord = "granted", ..., asked = { ... }, dismissed = bool } }.
		ServerGrants = function()
			local out = {}
			for address, g in pairs(w.grants or {}) do
				local row = { address = address, used = 1, discord = g.discord or "none", notify = g.notify or "none", timeline = g.timeline or "none" }
				if g.asked and not g.dismissed then
					row.asked = {}
					for _, cap in ipairs(g.asked) do if row[cap] == "none" then row.asked[#row.asked + 1] = cap end end
				end
				out[#out + 1] = row
			end
			table.sort(out, function(x, y) return x.address < y.address end)
			return out
		end,
		ServerGrantSet = function(address, cap, state)
			w.grants = w.grants or {}
			w.grants[address] = w.grants[address] or {}
			w.grants[address][cap] = state ~= "none" and state or nil
			w.grantSets = (w.grantSets or 0) + 1
			return true
		end,
		ServerGrantDismiss = function(address) if w.grants and w.grants[address] then w.grants[address].dismissed = true end end,
		ServerRequestsAllow = function(on) w.requestsAllowed = on end,
		StockServerQuery = function(data)
			w.queried = w.queried or {}
			w.queried[data.Type] = (w.queried[data.Type] or 0) + 1
			for _, s in ipairs((w.lists or {})[data.Type] or {}) do
				local more
				if s.failed then more = data.CallbackFailed(s.address)
				else more = data.Callback(s.ping or 30, s.name, "", s.map or "gm_x", s.players or 0, s.max or 32, s.bots or 0, s.pass or false, s.last or 0, s.address) end
				if more == false then break end
			end
			data.Finished()
		end,
		LastServerForget = function() w.last = nil w.forgot = (w.forgot or 0) + 1 end,
		-- Join pre-warm: what was recorded (w.recorded[address]) and what was asked.
		PrewarmBeginJoin = function() w.pwBegins = (w.pwBegins or 0) + 1 end,
		PrewarmEndJoin = function() w.pwEnds = (w.pwEnds or 0) + 1 return 12 end,
		PrewarmRecorded = function(a) return (w.recorded or {})[a] == true, 100 end,
		PrewarmForget = function(a) w.prewarmForgot = w.prewarmForgot or {} w.prewarmForgot[#w.prewarmForgot + 1] = a w.recorded = w.recorded or {} w.recorded[a] = nil return true end,
		PrewarmStart = function(a) w.pwStarts = w.pwStarts or {} w.pwStarts[#w.pwStarts + 1] = a return true end,
		PrewarmCancel = function() w.pwCancels = (w.pwCancels or 0) + 1 end,
		PrewarmState = function() return "idle" end,
		-- Steam's server lists: what was asked (w.sqArgs), what arrived (w.sq, taken
		-- once), whether it's complete (w.sqDone), and stops (w.sqCancels).
		ServerQueryStart = function(...) w.sqArgs = { ... } w.sqStarts = (w.sqStarts or 0) + 1 return w.sqStarts end,
		ServerQueryTake = function() local l = w.sq or {} w.sq = {} return l, w.sqDone == true, 0 end,
		ServerQueryCancel = function() w.sqCancels = (w.sqCancels or 0) + 1 end,
		-- The console's lines (w.console), read after an id.
		ConsoleCaptureStart = function() w.consoleStarts = (w.consoleStarts or 0) + 1 return true end,
		-- As console_capture::Read: the newest `max` after the id, and the newest id.
		ConsoleRead = function(after, max)
			w.consoleReads = (w.consoleReads or 0) + 1
			w.consoleReadMax = w.consoleReadMax or {}
			w.consoleReadMax[#w.consoleReadMax + 1] = max
			local out, last = {}, after
			for _, l in ipairs(w.console or {}) do
				if l.id > after then out[#out + 1] = l end
				if l.id > last then last = l.id end
			end
			while max and #out > max do table.remove(out, 1) end
			return out, last
		end,
		ConsoleState = function() return "spew function; 3 lines kept" end,
		ConsoleRun = function(line)
			w.consoleRuns = w.consoleRuns or {}
			w.consoleRuns[#w.consoleRuns + 1] = line
			-- w.applyConsole: "name value" takes effect, as the engine runs it at its next frame.
			local name, value = line:match("^([%w_]+) (%S+)$")
			if w.applyConsole and name and w.cvars[name] ~= nil then w.cvars[name] = value end
			return not w.noEngine
		end,
		-- Windows' default output changes so far (w.audioChanges); nil when it can't be watched.
		AudioChanges = function()
			w.audioAsks = (w.audioAsks or 0) + 1
			if opts.noAudio then return nil end
			return w.audioChanges or 0
		end,
		-- Copies of config.cfg: made (w.backups counts), listed (w.backupList), put back (w.restored).
		-- As config_backup.cpp: a new copy goes first, and only the newest 10 are kept.
		ConfigBackup = function()
			if w.backupFails then return false, "config.cfg couldn't be read" end
			w.backups = (w.backups or 0) + 1
			w.backupList = w.backupList or {}
			table.insert(w.backupList, 1, { name = "config-new-" .. w.backups .. ".cfg", when = "now " .. w.backups, size = 1 })
			while #w.backupList > 10 do table.remove(w.backupList) end
			return true, "copied"
		end,
		ConfigBackups = function() local t = {} for i, b in ipairs(w.backupList or {}) do t[i] = b end return t end,
		ConfigRestore = function(name)
			for _, b in ipairs(w.backupList or {}) do
				if b.name == name then w.restored, w.restoreFile = name, true return true, "meowy_restore.cfg" end
			end
			return false, "that copy couldn't be read"
		end,
		-- meowy_restore.cfg in the game's cfg folder (w.restoreFile; opts.restoreFile: one left from an earlier run).
		ConfigRestoreDone = function()
			if w.restoreFile == nil then w.restoreFile = opts.restoreFile end
			w.restoreRemoves = (w.restoreRemoves or 0) + 1
			if w.restoreFile then w.restoreFile, w.restoreRemovedFrame = false, w.frames end
			return true
		end,
		-- The menu Lua's own files (module.cpp's MenuFileRead/Write; opts.menuFiles: what's on disk at start).
		MenuFileRead = function(kind)
			if w.menuFiles == nil then w.menuFiles = { repairs = (not opts.welcome) and "welcome_1\n" or nil } for k, v in pairs(opts.menuFiles or {}) do w.menuFiles[k] = v end end
			return w.menuFiles[kind] or ""
		end,
		MenuFileWrite = function(kind, text)
			if w.menuFiles == nil then w.menuFiles = { repairs = (not opts.welcome) and "welcome_1\n" or nil } for k, v in pairs(opts.menuFiles or {}) do w.menuFiles[k] = v end end
			w.menuFiles[kind] = text ~= "" and text or nil
			w.menuFileWrites = (w.menuFileWrites or 0) + 1
			return true
		end,
		-- menu_settings.txt (opts.menuSettings), as kMenuLua keeps the pack's settings.
		MenuSettingsRead = function() return w.menuSettings or opts.menuSettings or "" end,
		MenuSettingsWrite = function(text) w.menuSettings = text return true end,
		JoinBoost = function(on) w.boost = on return true end,
		-- cvar_restore.txt: the player's own values while the pack has them changed
		-- (opts.held: what the last session left).
		CvarHold = function(name, v)
			w.held = w.held or {}
			if w.held[name] == nil then w.held[name] = v end
			return true
		end,
		CvarRelease = function(name) if w.held then w.held[name] = nil end end,
		CvarHeld = function()
			if w.held == nil then w.held = {} for k, v in pairs(opts.held or {}) do w.held[k] = v end end
			local t = {} for k, v in pairs(w.held) do t[k] = v end return t
		end,
		-- The loading screen's page: kept loaded (true) or parked (false).
		LoadingPrewarm = function() w.web = true w.webCalls = (w.webCalls or 0) + 1 end,
		LoadingPark = function() w.web = false w.webCalls = (w.webCalls or 0) + 1 end,
		ConsoleFileRead = function(kind) return (w.consoleFiles or opts.consoleFiles or {})[kind] or "" end,
		ConsoleFileWrite = function(kind, text) w.consoleFiles = w.consoleFiles or {} w.consoleFiles[kind] = text return true end,
		MaskPaths = function(text) return (text:gsub("%a:[\\/][^\n:]*", "<path>")) end,
		-- The pack's settings, as settings.lua lists them (hidden from cvarlist).
		SettingsList = function() return { { name = "meowy_updates", value = "1", default = "1", help = "updates" } } end,
		-- The real path (module.cpp masks the lines, not the path it returns).
		ConsoleSaveLog = function(text) w.savedLog = text return "C:\\Users\\Ann\\AppData\\Local\\MeowyClientPack\\logs\\console_2026-11-07_16-00-00.txt" end,
		PrewarmWorkshop = function(a) local ids = {} for i, id in ipairs((w.workshop or {})[a] or {}) do ids[i] = id end return ids end,
		-- Steam's view of an item: installed, needsUpdate, busy, legacy, updated
		-- (w.wsState[id] = false: Steam can't say; default: installed, the version of 1600000000).
		WorkshopItemState = function(id)
			local s = (w.wsState or {})[id]
			if s == false then return nil end
			s = s or { true, false, false, false, 1600000000 }
			return s[1], s[2], s[3], s[4], s[5]
		end,
		-- The content platform (content_advert.h): a server's advert is
		-- opts.adverts[address] (nil: no rule), answered on the next Take.
		ContentAsk = opts.adverts and function(a)
			w.advertAsked = w.advertAsked or {}
			w.advertAsked[#w.advertAsked + 1] = a
			w.advertQueue = w.advertQueue or {}
			w.advertQueue[#w.advertQueue + 1] = a
			return true
		end or nil,
		ContentTake = opts.adverts and function()
			local out = {}
			for _, a in ipairs(w.advertQueue or {}) do out[#out + 1] = { address = a, answered = true, value = opts.adverts[a] } end
			w.advertQueue = {}
			return out
		end or nil,
		ContentState = function() return "adverts" end,
		-- A server's rules (content_advert.h): answered on the next Take.
		RulesAsk = function(a)
			w.rulesAsked = w.rulesAsked or {}
			w.rulesAsked[#w.rulesAsked + 1] = a
			w.rulesQueue = w.rulesQueue or {}
			w.rulesQueue[#w.rulesQueue + 1] = a
			return true
		end,
		RulesTake = function()
			local out = {}
			for _, a in ipairs(w.rulesQueue or {}) do
				out[#out + 1] = { address = a, answered = true, rules = { { "sv_allowcslua", "0" }, { "x", "</script>" }, { 5, "not a rule" } } }
			end
			w.rulesQueue = {}
			return #out > 0 and out or nil
		end,
		WorkshopItemProgress = function(id) return (w.progress or {})[id] end,
		-- Menu settings (module.cpp's meowy.Setting): a convar-like value.
		Setting = function(name, default)
			w.convars = w.convars or {}
			-- Unless a test says otherwise, a player who chose Garry's Mod's main
			-- screen after the home screen left preview, and multicore rendering
			-- off (it runs its own console line at start; opts.fresh: nothing saved).
			local saved = not opts.fresh and ({ meowy_menu = "0", meowy_menu_version = "2", meowy_multicore = "0" })[name] or nil
			if w.convars[name] == nil then w.convars[name] = (opts.convars and opts.convars[name]) or saved or default end
			-- As in game: SetBool on these is refused ("not created by Lua"); the
			-- console sets them (RunConsoleCommand below).
			return {
				GetBool = function() return w.convars[name] == "1" end,
				GetString = function() return w.convars[name] end,
				SetBool = function() error("calling 'SetBool' on bad self (attempted to modify ConVar not created by Lua)", 2) end,
			}
		end,
		-- Settings other chunks own (module.cpp, console.lua, ...), for the
		-- settings window's switches: opts.others = { name = value }.
		SettingOf = function(name)
			if not opts.others or opts.others[name] == nil then return nil end
			w.convars = w.convars or {}
			if w.convars[name] == nil then w.convars[name] = opts.others[name] end
			return {
				GetBool = function() return (tonumber(w.convars[name]) or 0) ~= 0 end,
				GetInt = function() return math.floor(tonumber(w.convars[name]) or 0) end,
				GetString = function() return w.convars[name] end,
			}
		end,
		DoctorFacts = function() return opts.facts or { arch = "x64", gpu_time_known = false, adapters = {} } end,
		DoctorOpen = function(id) w.opened = id return true end,
		-- Storage (storage.h): w.storage is what a scan found (nil: none yet).
		StorageScan = function() w.storageScans = (w.storageScans or 0) + 1 return true end,
		StorageState = function() return w.storage or { scanning = true, done = false, items = {} } end,
		-- Clearing: each start kept; w.cleanResult is what StorageCleanState says.
		StorageClean = function(id) w.cleans = w.cleans or {} w.cleans[#w.cleans + 1] = id return true end,
		StorageCleanState = function() return w.cleanResult or { running = true, done = false } end,
		ResilienceProbe = opts.native and function(a) w.pinged = a w.probeAsked = true return true end or nil,
		ResilienceProbeResult = opts.native and function()
			if not w.probeAsked then return nil end
			w.probeAsked = false
			return w.pingAnswer, false
		end or nil,
		ResilienceSteamOnline = opts.native and function() return w.steam end or nil,
		IsOurServer = function(a) return type(a) == "string" and a == "138.201.62.52:27015" end,
		-- The start-up line (opts.startup: the stubs exist; w.startup: it's in menu.lua).
		StartupHook = opts.startup ~= nil and function() return w.startup, not w.startup end or nil,
		SetStartupHook = opts.startup ~= nil and function(on) w.startup = on return true end or nil,
		-- The engine's last "Disconnected: <reason>" (w.refuse sets it).
		ResilienceLastDisconnect = function()
			if not w.refusedAt then return nil end
			return w.refusal, w.now - w.refusedAt, w.refusalAddress
		end,
	}
	-- The jitter at its middle, so timings in these tests are the same every run.
	env.math = setmetatable({ random = function() return 0.5 end,
		Clamp = function(v, lo, hi) return v < lo and lo or (v > hi and hi or v) end }, { __index = math })
	env.SysTime = function() return w.now end
	w.osTime = opts.osTime or 1000000
	env.os = setmetatable({ time = function() return w.osTime end }, { __index = os })
	env.IsInGame = function() return w.inGame end
	env.IsInLoading = function() return w.loading end
	-- The game window: focused unless w.focus is false; windowed unless w.fullscreen.
	env.system = { HasFocus = function() return w.focus ~= false end, IsWindowed = function() return not w.fullscreen end }
	-- Convars other parts of the pack own (module.cpp's chunks), only when a test asks.
	env.GetConVar = opts.engineConVars and function(n)
		local value = function() if w.cvars[n] ~= nil then return w.cvars[n] end return w.convars and w.convars[n] end
		if value() ~= nil then return { GetBool = function() return value() == "1" end, GetString = function() return value() end, GetDefault = function() return (w.cvarDefaults or {})[n] end } end
	end or nil
	-- Engine convars the Escape card reads and sets.
	w.cvars = { volume = "0.7", voice_scale = "1", fov_desired = "90" }
	for k, v in pairs(opts.cvars or {}) do w.cvars[k] = v end
	if opts.applyConsole then w.applyConsole = true end
	env.GetConVarString = function(n) if n == "cl_timeout" then return w.cl_timeout end return w.cvars[n] or "" end
	env.RunConsoleCommand = function(cmd, ...)
		w.commands[#w.commands + 1] = table.concat({ cmd, ... }, " ")
		if cmd == "cl_timeout" then w.cl_timeout = (...) end
		if w.cvars[cmd] ~= nil then w.cvars[cmd] = (...) end
		if w.convars and w.convars[cmd] ~= nil then w.convars[cmd] = (...) end
	end
	env.SetClipboardText = function(t) w.clipboard = t end
	env.RunGameUICommand = function(c) w.gameUI = c end
	-- The Escape menu is open (in game, the menu shows only then).
	env.gui = { IsGameUIVisible = function() return w.escOpen == true end, IsConsoleVisible = function() return w.stockConsole == true end }
	-- Every Think hook runs each frame, in the order added (resilience, then the Home card).
	local thinks, order = {}, {}
	w.hooks = {}
	env.hook = { Add = function(event, id, fn)
		if event ~= "Think" then
			w.hooks[event] = w.hooks[event] or {}
			w.hooks[event][id] = fn
			return
		end
		if not thinks[id] then order[#order + 1] = id end
		thinks[id] = fn
	end }
	function w.fire(event, ...) for _, fn in pairs(w.hooks[event] or {}) do fn(...) end end
	-- Steam's Workshop, as the menu has it: each DownloadUGC waits in w.ugc until
	-- the test answers it (w.answer).
	w.ugc, w.infos = {}, {}
	env.steamworks = {
		DownloadUGC = function(id, cb) w.ugc[#w.ugc + 1] = { id = id, cb = cb } end,
		FileInfo = function(id, cb) w.infos[#w.infos + 1] = { id = id, cb = cb } end,
	}
	function w.answer(i, path)
		local q = table.remove(w.ugc, i or 1)
		if q then q.cb(path ~= false and (path or ("cache/workshop/" .. q.id .. ".gma")) or nil, nil) end
		return q and q.id
	end
	-- The Workshop's current version of each asked item (w.published[id]); by
	-- default the installed one, rounded the way FileInfo's float rounds it.
	function w.answerInfos()
		while #w.infos > 0 do
			local q = table.remove(w.infos, 1)
			q.cb({ updated = (w.published or {})[q.id] or 1600000064, size = (w.sizes or {})[q.id] })
		end
	end
	-- The game's files: everything there but w.missing[path].
	env.file = { Exists = function(p, where) w.existsAsked = where return not (w.missing or {})[p] end }
	env.istable = function(v) return type(v) == "table" end
	env.KEY_UP, env.KEY_DOWN, env.KEY_ENTER, env.KEY_TAB, env.KEY_R, env.KEY_ESCAPE = 88, 90, 64, 67, 28, 70
	env.KEY_F, env.KEY_C, env.KEY_A, env.KEY_F3, env.MOUSE_LEFT, env.MOUSE_RIGHT = 16, 13, 11, 94, 107, 108
	env.input = { IsControlDown = function() return w.ctrl == true end, IsShiftDown = function() return w.shift == true end, IsMouseDown = function() return false end }
	env.unpack = env.unpack or unpack or table.unpack
	-- The menu state's engine library: your subscribed addons (w.addons).
	env.engine = { GetAddons = function() return w.addons or {} end }
	w.frames = 0
	w.think = function() w.frames = w.frames + 1 for _, id in ipairs(order) do thinks[id]() end end
	env.hook.Run = function(event) w.hookRuns = w.hookRuns or {} w.hookRuns[#w.hookRuns + 1] = event end
	-- What Garry's Mod's menu Lua has (mainmenu.lua), for refilling its page.
	env.VERSIONSTR, env.NETVERSIONSTR, env.BRANCH = "2026.09.16", "2026.09.16", "x86-64"
	env.LanguageChanged = function(lang) w.languageReplays = (w.languageReplays or 0) + 1 end
	-- Garry's Mod adds JavascriptSafe to the string library (so s:JavascriptSafe() works).
	string.JavascriptSafe = string.JavascriptSafe or function(s) return (s:gsub("[\\'\"]", "\\%0")) end
	env.isfunction = function(v) return type(v) == "function" end
	env.serverlist = { PingServer = function(addr, cb)
		w.pinged = addr
		if w.pingAnswer then cb(30, "Meowy", "", "map", 10, 64, 0, w.pingPass) end
	end }
	if opts.joinServer then
		env.JoinServer = function(addr) w.joinServer = (w.joinServer or 0) + 1 w.joinedVia = addr end
	end
	env.concommand = { Add = function(name, fn) w.concommands = w.concommands or {} w.concommands[name] = fn end }
	env.Color = function(r, g, b, a) return { r = r, g = g, b = b, a = a or 255 } end
	env.draw = { RoundedBox = function() end, RoundedBoxEx = function() end, SimpleText = function() end }
	env.surface = {
		CreateFont = function(name) w.fonts = (w.fonts or 0) + 1 end,
		SetFont = function(f) w.font = f end,
		GetTextSize = function(t) return #tostring(t) * 8, 16 end,
		SetDrawColor = function() end, DrawLine = function() end,
		DrawRect = function() end, SetTextColor = function() end, SetTextPos = function() end,
		DrawText = function(t) w.drawnText = t end,
	}
	env.ScrW = function() return 1920 end
	env.ScrH = function() return 1080 end
	if opts.menu then
		-- The menu page: w.js is the last menu-entry call, w.homeJS the last Home card call.
		env.pnlMainMenu = { Call = function(self, js)
			w.jsCalls = w.jsCalls + 1
			if js:find("window.MeowyHome(", 1, true) then
				w.homeJS, w.homeCalls = js, (w.homeCalls or 0) + 1
				if js:find("meowy-home-style", 1, true) then w.homeCodeSends = (w.homeCodeSends or 0) + 1 end
			elseif js:find("window.MeowyEsc(", 1, true) then w.escJS = js
			elseif js:find("window.MeowyEscLive(", 1, true) then w.escLiveJS = js w.escLiveSends = (w.escLiveSends or 0) + 1
			elseif js:find("window.MeowyAddons", 1, true) then w.addonsJS = js w.addonsSends = (w.addonsSends or 0) + 1
			elseif js:find("MeowyBrowse.prep(", 1, true) then w.prepJS = js
			elseif js:find("window.MeowyBrowse", 1, true) then w.browseJS = js w.browseCalls = w.browseCalls or {} w.browseCalls[#w.browseCalls + 1] = js
			elseif js:find("window.MeowyShell(", 1, true) then w.shellJS = js w.shellSends = (w.shellSends or 0) + 1
			elseif js:find("window.MeowyDisconnect = ", 1, true) then w.discJS = js w.discSends = (w.discSends or 0) + 1
			elseif js:find("style.zoom", 1, true) then w.zoomCalls = w.zoomCalls or {} w.zoomCalls[#w.zoomCalls + 1] = js
			elseif js:find("meowy.post('cef'", 1, true) then w.cefAsks = (w.cefAsks or 0) + 1   -- which web browser the game has
			else
				w.js = js
				if js:find("OpenOptionsDialog", 1, true) then w.entryCode = js w.entryCodeSends = (w.entryCodeSends or 0) + 1 end
				if js:find("window.MeowyContinue = ", 1, true) then w.entrySends = (w.entrySends or 0) + 1 end
			end
		end }
		-- The menu's browser (DHTML): its callbacks, the bridge, what it loads.
		local stockRun = function() w.stockRuns = (w.stockRuns or 0) + 1 end
		env.pnlMainMenu.HTML = {
			Callbacks = { ["lua.Run"] = stockRun },
			AddFunction = function(self, obj, name, fn) self.Callbacks[obj .. "." .. name] = fn w.bridges = (w.bridges or 0) + 1 end,
			OpenURL = function(self, url) w.loads = w.loads or {} w.loads[#w.loads + 1] = url w.url = url w.page = url:find("meowy/home", 1, true) and "ours" or "stock" end,
			SetHTML = function(self, html) w.loads = w.loads or {} w.loads[#w.loads + 1] = "html" w.page = "ours" w.html = html end,
		}
		w.stockRun = stockRun
		-- What the page would post through meowy.post.
		function w.post(kind, value) return env.pnlMainMenu.HTML.Callbacks["meowy.post"](kind, value) end
	end
	env.Msg = function(m) w.printed = (w.printed or "") .. m end
	env.MsgN = function(m) w.logs = (w.logs or "") .. m .. "\n" end
	env.FILL, env.TOP = 1, 4
	env.isnumber = function(v) return type(v) == "number" end
	env.isstring = function(v) return type(v) == "string" end
	env.ErrorNoHalt = function(m) w.errors = (w.errors or "") .. m end
	env.IsValid = function(p) return type(p) == "table" and not p.removed end
	local function panel(class)
		local p = { class = class }
		return setmetatable(p, { __index = function(t, k)
			if k == "SetText" then return function(self, s) self.text = s if self.class == "DButton" then w.buttons[#w.buttons + 1] = self end end end
			if k == "SetTitle" then return function(self, s) self.title = s end end
			if k == "Remove" or k == "Close" then
				return function(self)
					self.removed = true
					if rawget(self, "OnRemove") then self:OnRemove() end
				end
			end
			if k == "SetValue" then return function(self, v) self.value = v end end
			if k == "GetText" then return function(self) return self.text end end
			-- Position and size, as real panels keep them (the layout reads them back).
			if k == "SetPos" then return function(self, x, y) self.px, self.py = x, y end end
			if k == "GetPos" then return function(self) return self.px or 0, self.py or 0 end end
			if k == "SetSize" then return function(self, x, y) self.sw, self.sh = x, y end end
			if k == "SetWide" then return function(self, x) self.sw = x end end
			if k == "SetTall" then return function(self, y) self.sh = y end end
			if k == "GetWide" then return function(self) return self.sw or 0 end end
			if k == "GetTall" then return function(self) return self.sh or 0 end end
			if k == "GetSize" then return function(self) return self.sw or 0, self.sh or 0 end end
			if k == "SetVisible" then return function(self, v) self.visible = v end end
			if k == "Add" then return function(self, child) if type(child) == "string" then return env.vgui.Create(child) end return child end end
			if type(k) == "string" and k:match("^%u") then return function() end end
		end })
	end
	env.vgui = { Create = function(class) local p = panel(class) w.panels = w.panels or {} w.panels[#w.panels + 1] = p return p end }
	w.env = env
	-- opts.strings: a made-up language table in place of menu_page.lua's empty one (Lua source).
	local text = chunkText
	if opts.strings then
		local n
		text, n = text:gsub("local STRINGS = {}", function() return "local STRINGS = " .. opts.strings end)
		assert(n == 1, "menu_page.lua: local STRINGS = {} not found")
	end
	local fn = assert(loadstring(text, "resilience"))
	if setfenv then setfenv(fn, env) else fn = assert(load(text, "resilience", "t", env)) end
	fn()

	function w.run(seconds)
		local stop = w.now + seconds
		while w.now < stop do
			w.now = w.now + 0.1
			w.think()
		end
	end
	-- Paints every live panel once, as Derma would: any Lua error is returned.
	function w.paintAll()
		local errs = {}
		for _, p in ipairs(w.panels or {}) do
			if not p.removed and rawget(p, "Paint") then
				local ok, err = pcall(p.Paint, p, 300, 60)
				if ok and p.meowyOverlay then p.busy = true ok, err = pcall(p.Paint, p, 300, 60) end
				if not ok then errs[#errs + 1] = (p.class or "?") .. ": " .. tostring(err) end
			end
		end
		return table.concat(errs, "; ")
	end
	function w.click(text)
		for i = #w.buttons, 1, -1 do
			local b = w.buttons[i]
			if b.text == text and b.DoClick and not b.removed then b.DoClick() return true end
		end
		return false
	end
	function w.connects()
		local n = 0
		for _, c in ipairs(w.commands) do if c:match("^connect ") then n = n + 1 end end
		return n
	end
	function w.firstConnect()
		for _, c in ipairs(w.commands) do if c:match("^connect ") then return c end end
	end
	function w.lastConnect()
		for i = #w.commands, 1, -1 do if w.commands[i]:match("^connect ") then return w.commands[i] end end
	end
	function w.ran(command)
		local n = 0
		for _, c in ipairs(w.commands) do if c == command then n = n + 1 end end
		return n
	end
	-- On our server, in game, packets flowing.
	function w.play(seconds)
		w.state, w.address, w.timingOut, w.silence, w.inGame, w.loading = "ours", OURS, false, 0.02, true, false
		w.run(seconds or 5)
	end
	-- The server goes silent; the engine gives up after `after` seconds.
	-- The engine refuses the join under way: "Disconnected: <reason>".
	function w.refuse(reason) w.refusal, w.refusedAt = reason, w.now end
	function w.drop(after)
		local t = 0
		while t < (after or 60) do
			w.run(0.5)
			t = t + 0.5
			w.silence, w.timingOut = t, t > 4
		end
		w.state, w.inGame = "none", false
	end
	-- Packets flowing right up to the end (kick, ban, quit, map change).
	function w.cut() w.state, w.inGame = "none", false end
	return w
end

local w
local function find(pred)
	for _, p in ipairs(w and w.panels or {}) do if not p.removed and pred(p) then return p end end
end

-- The first start: a welcome with the two settings that are the player's to
-- decide, shown once. Then the opt-in, but only on an install that has been on
-- our server (the question is about it).
w = world({ welcome = true })
w.run(4)
check("welcome: shown at the first start", find(function(p) return p.meowyWelcome end) ~= nil, true)
check("welcome: the opt-in waits behind it", find(function(p) return type(p.text) == "string" and p.text:find("Back within 3 minutes", 1, true) ~= nil end), nil)
check("welcome: no choice without the setting in this build", find(function(p) return p.meowyToggle == "welcome_meowy_data_sandbox" end), nil)
check("welcome: Done closes it", w.click("Done"), true)
check("welcome: remembered", (w.menuFiles.repairs or ""):find("welcome_1\n", 1, true) ~= nil, true)
check("welcome: then the stay-connected question, on any install", w.click("Stay connected"), true)
w = world({ welcome = true, others = { meowy_serverlist_reports = "1", meowy_data_sandbox = "0" } })
w.recorded = { [OURS] = true }
w.run(4)
local wr = find(function(p) return p.meowyToggle == "welcome_meowy_serverlist_reports" end)
local ws = find(function(p) return p.meowyToggle == "welcome_meowy_data_sandbox" end)
check("welcome: reports shown as they are (on)", wr and wr.on, true)
check("welcome: the data folder shown as it is (off)", ws and ws.on, false)
if wr then wr:SetOn(false) end
if ws then ws:SetOn(true) end
check("welcome: reports turned off through the console", w.convars.meowy_serverlist_reports, "0")
check("welcome: the data folder turned on through the console", w.convars.meowy_data_sandbox, "1")
check("welcome: Done", w.click("Done"), true)
check("welcome: then the opt-in", w.click("Stay connected"), true)
w = world({ welcome = true })
w.run(4)
check("welcome: All settings opens the Privacy tab", w.click("All settings"), true)
check("welcome: the settings window is open", find(function(p) return p.tabId == "privacy" end) ~= nil, true)
check("welcome: and it's remembered", (w.menuFiles.repairs or ""):find("welcome_1\n", 1, true) ~= nil, true)
w = world({})
w.run(4)
check("welcome: not shown again", find(function(p) return p.meowyWelcome end), nil)
check("no welcome: the stay-connected question is asked", w.click("Stay connected"), true)

-- Opt-in: asked once, Yes sets cl_timeout 60 and remembers the old value
w = world({})
w.recorded = { [OURS] = true }
w.run(4)
-- It promises only what the server reliably restores (meowy_resilience).
local promise = find(function(p) return type(p.text) == "string" and p.text:find("Back within 3 minutes", 1, true) ~= nil end)
check("opt-in: the promise has its limits", promise ~= nil and promise.text:find("unless you were just in a fight, restrained or downed. Not after a server restart, and at most 3 times an hour.", 1, true) ~= nil, true)
check("asked at start", w.click("Stay connected"), true)
check("cl_timeout set", w.cl_timeout, "60")
check("saved", w.settingsText, "asked=1\r\nenabled=1\r\nsaved_cl_timeout=30\r\n")
check("config.cfg never rewritten by the pack", w.ran("host_writeconfig"), 0)
check("fonts made", (w.fonts or 0) > 0, true)
local w2 = world({ settings = w.settingsText })
w2.cl_timeout = "60"
w2.run(4)
check("not asked twice", w2.click("Stay connected"), false)
check("still 60 at start: nothing run", #w2.commands, 0)

-- No changes nothing
w = world({})
w.recorded = { [OURS] = true }
w.run(4)
w.click("Not now")
check("No: cl_timeout untouched", w.cl_timeout, "30")
check("No: remembered", w.settingsText, "asked=1\r\nenabled=0\r\n")

-- Settings window: the toggle shows the setting; turning it off restores cl_timeout
w = world({ settings = "asked=1\r\nenabled=1\r\nsaved_cl_timeout=30\r\n" })
w.cl_timeout = "60"
w.run(4)
w.concommands.meowy_settings()
local toggle = find(function(p) return p.meowyToggle == "stay_connected" end)
check("toggle shows on", toggle and toggle.on, true)
toggle:SetOn(false)
check("off restores", w.cl_timeout, "30")
check("off saved", w.settingsText, "asked=1\r\nenabled=0\r\n")
toggle:SetOn(true)
check("on again: 60", w.cl_timeout, "60")
check("on and off: config.cfg never rewritten", w.ran("host_writeconfig"), 0)

-- On, but the game crashed before the engine saved cl_timeout 60 (or a config
-- file set it back): at start it's the old value again, so 60 is set again.
w = world({ settings = "asked=1\r\nenabled=1\r\nsaved_cl_timeout=45\r\n" })
w.cl_timeout = "45"
w.run(2)
check("lost 60: not before config.cfg has run", w.cl_timeout, "45")
w.run(2)
check("lost 60 (saved value): set again", w.cl_timeout, "60")
check("lost 60: config.cfg not rewritten (set again at each start instead)", w.ran("host_writeconfig"), 0)
check("lost 60: saved value kept for turning it off", w.settingsText, "asked=1\r\nenabled=1\r\nsaved_cl_timeout=45\r\n")
check("lost 60: logged", (w.logs or ""):find("cl_timeout is 45 again", 1, true) ~= nil, true)
w.run(10)
check("lost 60: once", w.ran("cl_timeout 60"), 1)
w = world({ settings = "asked=1\r\nenabled=1\r\n" })
w.run(4)
check("lost 60 (the default, nothing saved): set again", w.cl_timeout, "60")
w = world({ settings = "asked=1\r\nenabled=1\r\nsaved_cl_timeout=30\r\n" })
w.cl_timeout = "120"
w.run(4)
check("player's own value since: left alone", w.cl_timeout, "120")
w = world({ settings = "asked=1\r\nenabled=0\r\n" })
w.run(4)
check("off: cl_timeout left alone", w.cl_timeout, "30")

-- Start with the game: shows whether the line is in menu.lua, and flips it
w = world({ settings = "asked=1\r\nenabled=1\r\n", startup = true })
w.startup = true
w.run(4)
w.concommands.meowy_settings()
local start = find(function(p) return p.meowyToggle == "start_with_game" end)
check("start-up toggle shows on", start and start.on, true)
start:SetOn(false)
check("start-up off: line removed", w.startup, false)
check("settings with start-up paint", w.paintAll(), "")

-- Main menu entry: the menu page gets the JS, and once it says the entry is
-- there, no fallback pill
w = world({ settings = "asked=1\r\nenabled=0\r\n", menu = true })
w.run(2)
check("entry JS sent", w.jsCalls > 0, true)
check("entry goes after Options", (w.js or ""):find("OpenOptionsDialog", 1, true) ~= nil, true)
check("entry opens the settings", (w.js or ""):find("MeowyClientPackOpenSettings()", 1, true) ~= nil, true)
local pill = find(function(p) return p.text == "Meowy settings" end)
check("no pill while the entry may still show up", pill == nil or pill.visible == false, true)
w.env.MeowyClientPackMenuEntry()   -- what the page does once the entry is in
w.run(10)
pill = find(function(p) return p.text == "Meowy settings" end)
check("entry there: no pill", pill == nil or pill.visible == false, true)
w = world({ settings = "asked=1" .. string.char(13, 10) .. "enabled=0" .. string.char(13, 10), menu = true })
w.run(8)
pill = find(function(p) return p.text == "Meowy settings" end)
check("entry never confirmed: pill after 6 s", pill and pill.visible, true)

-- No menu page to add to: the pill shows, and opens the same window
w = world({ settings = "asked=1\r\nenabled=0\r\n" })
w.run(1)
pill = find(function(p) return p.text == "Meowy settings" end)
check("pill shown", pill and pill.visible, true)
check("pill opens settings", w.click("Meowy settings"), true)
check("settings window from the pill", find(function(p) return p.meowyToggle == "stay_connected" end) ~= nil, true)
local buttons = 0
for _, p in ipairs(w.panels) do if p.text == "Meowy settings" then buttons = buttons + 1 end end
check("one pill, not one per tick", buttons, 1)

-- PC doctor: a tab with a badge in the settings window, and meowy_doctor
w = world({ settings = "asked=1\r\nenabled=0\r\n", facts = {
	arch = "x64", gpu_time_known = true, on_battery = false, battery_saver = false, power_mode = "balanced",
	adapters = {
		{ name = "NVIDIA GeForce RTX 3070 Ti Laptop GPU", vram_mb = 8017, perf_rank = 1, power_rank = 2, share = 0 },
		{ name = "AMD Radeon(TM) Graphics", vram_mb = 485, perf_rank = 2, power_rank = 1, share = 1 },
	} } })
w.run(1)
w.concommands.meowy_settings()
local docTab = find(function(p) return p.tabId == "doctor" end)
check("doctor tab", docTab and docTab.text, "PC doctor")
check("doctor tab badge", docTab and docTab.badge, "1 tip")
check("general tab", find(function(p) return p.tabId == "general" end) ~= nil, true)
check("open the doctor tab", w.click("PC doctor"), true)
check("a card for the GPU tip", find(function(p) return p.meowyTip == "gpu" end) ~= nil, true)
check("doctor button opens Graphics settings", w.click("Open Graphics settings"), true)
check("opened by id", w.opened, "graphics_settings")
w.concommands.meowy_doctor()
check("meowy_doctor prints", (w.printed or ""):match("^[^\n]+"), "[Meowy Client Pack] PC doctor: 1 tip")
check("settings and doctor cards paint", w.paintAll(), "")
-- Storage on the doctor tab: measuring starts when the tab is built; rows once it's done.
check("storage: measuring started", (w.storageScans or 0) >= 1, true)
check("storage: a note while there's nothing yet", find(function(p) return p.meowyStorage == "note" end) ~= nil
	and find(function(p) return p.meowyStorage == "rows" end) == nil, true)
w.storage = { done = true, scanning = false, free = 5 * 1024 ^ 3, total = 10 * 1024 ^ 3, items = {
	{ id = "cache", bytes = 3 * 1024 ^ 3, files = 1500, present = true } } }
w.logs = nil
w.concommands.meowy_storage()
check("storage: meowy_storage prints the rows", (w.logs or ""):find("Game cache: 3.0 GB \194\183 1,500 files", 1, true) ~= nil
	and (w.logs or ""):find("Free on this drive: 5.0 GB of 10.0 GB", 1, true) ~= nil, true)
-- The tab that's open fills in by itself (the nav panel's Think), without being opened again.
local navPanel = find(function(p) return p.meowyNav end)
check("storage: the window watches for the result", navPanel ~= nil and type(navPanel.Think), "function")
if navPanel then navPanel.Think(navPanel) end
local storageRows = find(function(p) return p.meowyStorage == "rows" end)
check("storage: rows on the open tab once measured", storageRows ~= nil and storageRows.rows[1][1], "Game cache")
local scansBefore = w.storageScans
if navPanel then navPanel.Think(navPanel) navPanel.Think(navPanel) end
check("storage: then it's left alone", w.storageScans, scansBefore)
-- Clearing: a button per folder that refills, two clicks to delete, never while on a server.
local function cleanButton(id) return find(function(p) return p.meowyClean == id and not p.gone end) end
local function lastCleanButton(id)
	local found
	for _, p in ipairs(w.panels) do if p.meowyClean == id and not p.removed then found = p end end
	return found
end
check("clean: a button for the cache, with its size", lastCleanButton("cache") ~= nil and lastCleanButton("cache").text, "Clear the game cache (3.0 GB)")
check("clean: no button for what isn't there", lastCleanButton("downloads"), nil)
lastCleanButton("cache").DoClick()
check("clean: one click deletes nothing", w.cleans, nil)
check("clean: it asks again", lastCleanButton("cache").text, "Click again to delete 3.0 GB")
w.inGame = true
lastCleanButton("cache").DoClick()
check("clean: not while on a server", w.cleans, nil)
local function lastTagged(tag)
	local found
	for _, p in ipairs(w.panels) do if p.meowyStorage == tag and not p.removed then found = p end end
	return found
end
check("clean: and says why", lastTagged("cleannote") ~= nil, true)
w.inGame = false
lastCleanButton("cache").DoClick()
lastCleanButton("cache").DoClick()
check("clean: the second click starts it", table.concat(w.cleans or {}, ","), "cache")
check("clean: clearing is shown", lastTagged("clearing") ~= nil, true)
w.cleanResult = { running = false, done = true, id = "cache", bytes = 2 * 1024 ^ 3, files = 1400, kept = 100 }
local scansAt = w.storageScans
navPanel.Think(navPanel)
check("clean: done, the page says what went", lastTagged("cleared") ~= nil and lastTagged("cleared").text or (lastTagged("cleared") and lastTagged("cleared").GetText and lastTagged("cleared"):GetText()),
	"Cleared 2.0 GB (1,400 files) from the game cache. 100 files were in use and stayed.")
check("clean: and the folders are measured again", w.storageScans > scansAt, true)

local ON = "asked=1\r\nenabled=1\r\nsaved_cl_timeout=30\r\n"

-- The server went silent: rejoins the address the engine had, after asking the server
w = world({ settings = ON })
w.play(10)
w.drop(60)
w.run(1.5)
local overlayShown = false
for _, p in ipairs(w.panels) do if p.meowyOverlay and not p.removed then overlayShown = true end end
check("timeout: overlay up", overlayShown, true)
check("overlay paints", w.paintAll(), "")
w.run(3)
check("timeout: pinged our address", w.pinged, OURS)
check("timeout: joined", w.lastConnect(), "connect " .. OURS)
check("timeout: one join", w.connects(), 1)

check("timeout: logged the decision", (w.logs or ""):find("connection ended: state=none, fresh sample=true", 1, true) ~= nil, true)
check("timeout: logged rejoin", (w.logs or ""):find("-> rejoin (timeout)", 1, true) ~= nil, true)
check("timeout: logged the join", (w.logs or ""):find("reconnect: joining " .. OURS, 1, true) ~= nil, true)

-- With the engine's JoinServer (the menu state has it): joins through it, the
-- way the server browser does, not RunConsoleCommand("connect").
w = world({ settings = ON, joinServer = true })
w.play(10)
w.drop(60)
w.run(5)
check("JoinServer: used", w.joinServer, 1)
check("JoinServer: our address", w.joinedVia, OURS)
check("JoinServer: no connect command", w.connects(), 0)

-- A join refused at once for a reason that clears up (Steam re-validating the
-- old session, 6 Nov Wi-Fi run 3): tries again within seconds, not after 20.
w = world({ settings = ON })
w.play(10)
w.drop(60)
w.run(5)
check("refused: first join", w.connects(), 1)
w.refuse("STEAM validation rejected")
w.run(5)
check("refused (Steam): joined again within 5 s", w.connects(), 2)
check("refused (Steam): logged", (w.logs or ""):find("join refused after", 1, true) ~= nil, true)

-- Refused for any other reason (a ban, the whitelist): stops, no Rejoin now.
w = world({ settings = ON })
w.play(10)
w.drop(60)
w.run(5)
w.refuse("You are banned from this server")
w.run(30)
check("refused (ban): one join only", w.connects(), 1)
check("refused (ban): no Rejoin now", w.click("Rejoin now"), false)

-- Any server (1.8.1): a drop on another public server is rejoined the same
-- way, to the address the engine itself was connected to.
local OTHER = "5.6.7.8:27015"
local function playOther(ww, seconds)
	ww.state, ww.otherAddress, ww.timingOut, ww.silence, ww.inGame, ww.loading = "other", OTHER, false, 0.02, true, false
	ww.run(seconds or 5)
end
w = world({ settings = ON })
playOther(w, 10)
w.drop(60)
w.run(5)
check("other server: a timeout is rejoined, to its own address", w.lastConnect(), "connect " .. OTHER)
check("other server: logged as a timeout", (w.logs or ""):find("-> rejoin (timeout)", 1, true) ~= nil, true)
-- Kicked or banned there (packets flowing to the end): never.
w = world({ settings = ON })
playOther(w, 10)
w.cut()
w.run(20)
check("other server: a kick isn't rejoined", w.connects(), 0)
-- A LAN or P2P server (the engine's address isn't a public one: none given): never.
w = world({ settings = ON })
w.state, w.timingOut, w.silence, w.inGame, w.loading = "other", false, 0.02, true, false
w.run(10)
w.drop(60)
w.run(5)
check("other server without a public address: not rejoined", w.connects(), 0)
-- Staying connected off: nothing, as on ours.
w = world({ settings = "asked=1\r\nenabled=0\r\n" })
playOther(w, 10)
w.drop(60)
w.run(5)
check("other server: off is off", w.connects(), 0)
-- A restart notice from a different server means nothing there.
w = world({ settings = ON })
playOther(w, 10)
w.restartUntil, w.restartOn = w.now + 600, "9.9.9.9:27015"
w.cut()
w.run(30)
check("other server: another server's restart notice isn't its own", w.connects(), 0)
check("other server: and the notice is spent", w.restartUntil, nil)
-- Its own restart notice (1.11: any public server may give one): down, then back, then a rejoin.
w = world({ settings = ON })
playOther(w, 10)
w.restartUntil, w.restartOn = w.now + 120, OTHER
w.run(30)
w.pingAnswer = false
w.cut()
w.run(120)
check("other server restart: no join while it's down", w.connects(), 0)
check("other server restart: logged as a restart", (w.logs or ""):find("-> rejoin (restart)", 1, true) ~= nil, true)
w.pingAnswer = true
w.run(40)
check("other server restart: joins when it answers, to its own address", w.lastConnect(), "connect " .. OTHER)
-- A notice, then a kick or the player's own Disconnect (the server never goes down): never rejoined.
w = world({ settings = ON })
playOther(w, 10)
w.restartUntil, w.restartOn = w.now + 120, OTHER
w.cut()
w.run(120)
check("other server restart: still up means it wasn't one", w.connects(), 0)
-- Staying connected off: a notice changes nothing.
w = world({ settings = "asked=1\r\nenabled=0\r\n" })
playOther(w, 10)
w.restartUntil, w.restartOn = w.now + 120, OTHER
w.pingAnswer = false
w.cut()
w.run(60)
w.pingAnswer = true
w.run(60)
check("other server restart: off is off", w.connects(), 0)
-- At most 3 automatic rejoins an hour to a server that isn't ours.
w = world({ settings = ON })
for _ = 1, 4 do
	playOther(w, 10)
	w.drop(60)
	w.run(8)
end
check("other server: three automatic rejoins, not a fourth", w.connects(), 3)
check("other server: the fourth says why", (w.logs or ""):find("no rejoin: 3 automatic rejoins to this server in the last hour", 1, true) ~= nil, true)
-- Joining a different server during a rejoin ends it.
w = world({ settings = ON })
playOther(w, 10)
w.drop(60)
w.run(0.5)   -- the rejoin has started
w.state, w.otherAddress, w.inGame = "other", "9.9.9.9:27015", true
w.run(2)
check("other server: on a different server now: stopped", (w.logs or ""):find("reconnect: stopped (joined another server)", 1, true) ~= nil, true)
-- Going straight from one server to another isn't a drop.
w = world({ settings = ON })
playOther(w, 10)
w.state, w.otherAddress = "other", "9.9.9.9:27015"
w.run(5)
check("other server: switching servers isn't a drop", w.connects(), 0)

-- The live test's case: the client times out, the network (and Steam) are down
-- for a while, then come back within the cap: the pack's own A2S keeps asking,
-- waits for Steam, then joins
w = world({ settings = ON, native = true })
w.play(10)
w.steam = false
w.pingAnswer = false
w.drop(60)
w.run(60)
check("network down: no join yet", w.connects(), 0)
check("network down: still trying", (w.logs or ""):find("reconnect: stopped", 1, true) == nil, true)
w.pingAnswer = true
w.run(35)
check("server back, Steam still offline: no join", w.connects(), 0)
check("logged Steam offline", (w.logs or ""):find("Steam offline", 1, true) ~= nil, true)
w.steam = true
w.run(35)
check("Steam back: joins", w.lastConnect(), "connect " .. OURS)
w.concommands.meowy_resilience_debug()
check("debug command prints the reading", (w.logs or ""):find("debug: state=", 1, true) ~= nil, true)

-- The live test's sequence: the connection is gone, but GMod still says
-- "in game" for a moment (its disconnect dialog, the teardown). That must not
-- end the rejoin it just started (it used to: "stopped (no longer needed)").
w = world({ settings = ON, native = true })
w.play(10)
w.steam = false
w.drop(60)
w.inGame = true            -- the teardown frames
w.run(0.6)
w.inGame = false
w.run(1)
check("teardown: rejoin still running", (w.logs or ""):find("reconnect: stopped", 1, true) == nil, true)
w.steam = true
w.run(5)
check("teardown: joins", w.lastConnect(), "connect " .. OURS)
w.state, w.address, w.timingOut, w.silence, w.inGame, w.loading = "ours", OURS, false, 0.02, true, false
w.run(1)
check("teardown: back in the game ends it", (w.logs or ""):find("reconnect: stopped (back in the game)", 1, true) ~= nil, true)

-- The player joins another server while it waits: the rejoin steps aside
w = world({ settings = ON })
w.play(10)
w.pingAnswer = false
w.drop(60)
w.run(3)
w.state, w.address, w.inGame = "other", nil, true
w.run(1)
check("joined elsewhere: stopped", (w.logs or ""):find("reconnect: stopped (joined another server)", 1, true) ~= nil, true)
w.pingAnswer = true
w.state, w.inGame = "none", false
w.run(60)
check("joined elsewhere: never joins ours", w.connects(), 0)

-- The player rejoins by hand while it waits: ends, no second join
w = world({ settings = ON })
w.play(10)
w.pingAnswer = false
w.drop(60)
w.run(3)
w.state, w.address, w.timingOut, w.silence = "ours", OURS, false, 0.02
w.run(1)
check("rejoined by hand: stopped", (w.logs or ""):find("reconnect: stopped (back on our server)", 1, true) ~= nil, true)

-- The second live test: after the drop GMod's disconnect dialog keeps
-- IsInLoading()/IsInGame() true; when the server answers, it still connects
-- (it used to wait "for a join already under way" forever)
w = world({ settings = ON, native = true })
w.play(10)
w.steam = true
w.pingAnswer = false
w.drop(60)
w.loading, w.inGame = true, true
w.run(20)
check("dialog up, server down: no join yet", w.connects(), 0)
w.pingAnswer = true
w.run(35)
check("dialog up, server answers: connects", w.lastConnect(), "connect " .. OURS)
check("no 'already under way' loop", (w.logs or ""):find("already under way", 1, true) == nil, true)
check("no menu-state errors", w.errors, nil)

-- The third live test: the server is back but Steam takes ~3 min to log on
-- again. The pack waits for Steam (checked every second, not counted as
-- tries) up to 5 min from the drop, then joins as soon as it's back.
w = world({ settings = ON, native = true })
w.play(10)
w.steam = false
w.pingAnswer = false
w.drop(60)
w.run(20)
w.pingAnswer = true
w.run(25)
local function overlayTitle()
	local o = find(function(p) return p.meowyOverlay end)
	return o and o.title and o.title.text
end
check("Steam offline: waiting card", overlayTitle(), "Waiting for Steam to reconnect")
check("Steam offline: logged", (w.logs or ""):find("waiting for Steam to reconnect", 1, true) ~= nil, true)
w.run(200)
check("Steam offline 3+ min: still waiting, no join", w.connects() == 0 and (w.logs or ""):find("reconnect: stopped", 1, true) == nil, true)
w.steam = true
w.run(3)
check("Steam back: joins at once", w.lastConnect(), "connect " .. OURS)
check("Steam back: server checked once more", (w.logs or ""):find("Steam is back; checking the server once more", 1, true) ~= nil, true)

-- Steam never comes back: stops at 5 min, offers "Rejoin now"
w = world({ settings = ON, native = true })
w.play(10)
w.steam = false
w.drop(60)
w.run(320)
check("Steam never back: stopped", (w.logs or ""):find("Steam didn't reconnect", 1, true) ~= nil, true)
check("Steam never back: no join", w.connects(), 0)
w.steam = true
check("Rejoin now offered and joins", w.click("Rejoin now"), true)
check("Rejoin now: one join to our address", w.lastConnect() == "connect " .. OURS and w.connects() == 1, true)

-- Gave up (server never answered): the card stays with Rejoin now and Close
w = world({ settings = ON })
w.play(10)
w.pingAnswer = false
w.drop(60)
w.run(400)
check("gave up: card still up long after", overlayTitle(), "Couldn't reconnect to Meowy Network")
check("gave up: Close works", w.click("Close"), true)
check("gave up: card gone after Close", overlayTitle(), nil)

-- The offer goes away by itself once the player is on a server again
w = world({ settings = ON })
w.play(10)
w.pingAnswer = false
w.drop(60)
w.run(400)
w.state, w.address = "ours", OURS
w.run(1)
check("offer hidden once back on a server", overlayTitle(), nil)

-- A password (final): no Rejoin now
w = world({ settings = ON })
w.play(10)
w.pingPass = true
w.drop(60)
w.run(10)
check("password: stopped", (w.logs or ""):find("the server has a password", 1, true) ~= nil, true)
check("password: no Rejoin now", w.click("Rejoin now"), false)

-- Silent only briefly (under 10 s) when it ended: not a drop
w = world({ settings = ON })
w.play(10)
w.drop(5)
w.run(60)
check("short silence: no rejoin", w.connects(), 0)

-- Kick, ban, quit, map change: packets were flowing, nothing
w = world({ settings = ON })
w.play(10)
w.cut()
w.run(60)
check("packets flowing: no rejoin", w.connects(), 0)
check("packets flowing: logged why", (w.logs or ""):find("-> no rejoin: packets were still arriving", 1, true) ~= nil, true)

-- Engine sample unreadable: nothing
w = world({ settings = ON })
w.play(10)
w.timingOut, w.silence = nil, nil
w.run(1)
w.cut()
w.run(60)
check("no sample: no rejoin", w.connects(), 0)
check("no sample: logged why", (w.logs or ""):find("-> no rejoin: no engine sample", 1, true) ~= nil, true)

-- Not opted in: nothing
w = world({ settings = "asked=1\r\nenabled=0\r\n" })
w.play(10)
w.drop(60)
w.run(60)
check("opted out: no rejoin", w.connects(), 0)
check("opted out: logged why", (w.logs or ""):find("staying connected is off", 1, true) ~= nil, true)

-- Another server: nothing (the address never comes from anywhere else)
w = world({ settings = ON })
w.state, w.address, w.timingOut, w.silence, w.inGame = "other", nil, true, 60, true
w.run(5)
w.cut()
w.run(60)
check("other server: no rejoin", w.connects(), 0)

-- Cancel stops it for good
w = world({ settings = ON })
w.play(10)
w.pingAnswer = false
w.drop(60)
w.run(1.5)
check("cancel button there", w.click("Cancel"), true)
w.pingAnswer = true
w.run(200)
check("cancelled: no join", w.connects(), 0)

-- Server never answers: gives up within 3 minutes, no join
w = world({ settings = ON })
w.play(10)
w.pingAnswer = false
w.drop(60)
w.run(400)
check("no answer: no join", w.connects(), 0)
check("no answer: says so", w.click("Close"), true)

-- Planned restart: our server said so, the connection ends with packets flowing;
-- polls while it's down and joins once it answers (~4 min in)
w = world({ settings = ON })
w.play(10)
w.restartUntil = w.now + 120
w.run(30)
w.pingAnswer = false
w.cut()
w.run(240)
check("restart: no join while down", w.connects(), 0)
check("restart: flag spent", w.restartUntil, nil)
w.pingAnswer = true
w.run(40)
check("restart: joins when it answers", w.lastConnect(), "connect " .. OURS)

-- During a restart notice the player clicks Disconnect (packets flowing, the
-- server stays up): never rejoined, nothing shown, nothing offered
w = world({ settings = ON })
w.play(10)
w.restartUntil = w.now + 120
w.run(5)
w.cut()
w.run(3)
check("own disconnect in a restart notice: no card while it checks", overlayTitle(), nil)
check("own disconnect in a restart notice: no join yet", w.connects(), 0)
w.run(60)
check("own disconnect in a restart notice: never joins", w.connects(), 0)
check("own disconnect in a restart notice: no card", overlayTitle(), nil)
check("own disconnect in a restart notice: no Rejoin now", w.click("Rejoin now"), false)
check("own disconnect in a restart notice: logged", (w.logs or ""):find("reconnect: stopped (the server never went down", 1, true) ~= nil, true)
check("own disconnect in a restart notice: flag spent", w.restartUntil, nil)
w.pingAnswer = false   -- the server restarts later, after the episode ended
w.run(60)
w.pingAnswer = true
w.run(120)
check("own disconnect, server restarts later: still no join", w.connects(), 0)

-- Kicked during the notice ("Disconnected: Kicked by ..."; packets flowing, the
-- server stays up): never rejoined
w = world({ settings = ON, native = true })
w.steam = true
w.play(10)
w.restartUntil = w.now + 300
w.run(5)
w.refuse("Kicked by Console : AFK")
w.cut()
w.run(120)
check("kicked in a restart notice: never joins", w.connects(), 0)
check("kicked in a restart notice: no Rejoin now", w.click("Rejoin now"), false)
check("kicked in a restart notice: no card", overlayTitle(), nil)

-- The real restart: kicked, the old instance answers a few more seconds while
-- it saves, then it's down, then back: joins once it answers again
w = world({ settings = ON, native = true })
w.steam = true
w.play(10)
w.restartUntil = w.now + 120
w.run(5)
w.cut()
w.run(6)
check("restart, old instance still up: no join", w.connects(), 0)
check("restart, old instance still up: no card yet", overlayTitle(), nil)
w.pingAnswer = false
w.run(60)
check("restart, down: no join", w.connects(), 0)
check("restart, down: reconnect card", overlayTitle(), "Reconnecting to Meowy Network")
w.pingAnswer = true
w.run(40)
check("restart, back: joins", w.lastConnect(), "connect " .. OURS)
check("restart, back: one join", w.connects(), 1)

-- Joining another server during the notice: the old connection closes first
-- (no connection for a moment, past the first probe), then the other server's
-- comes up. Ours stays up: never joined, even during the slow handshake.
w = world({ settings = ON })
w.play(10)
w.restartUntil = w.now + 120
w.run(5)
w.cut()
w.loading = true
w.run(4)
check("joining elsewhere in a restart notice: no join during the handshake", w.connects(), 0)
check("joining elsewhere in a restart notice: no card", overlayTitle(), nil)
w.state, w.address, w.inGame, w.loading = "other", nil, true, false
w.run(2)
check("joining elsewhere in a restart notice: stopped", (w.logs or ""):find("reconnect: stopped (joined another server)", 1, true) ~= nil, true)
w.run(120)
check("joining elsewhere in a restart notice: never joins ours", w.connects(), 0)
-- ... and when that join fails and the player is back at the menu: still nothing
w = world({ settings = ON })
w.play(10)
w.restartUntil = w.now + 120
w.run(5)
w.cut()
w.loading = true
w.run(4)
w.loading = false
w.run(120)
check("join elsewhere failed, ours up: never joins ours", w.connects(), 0)
check("join elsewhere failed, ours up: no Rejoin now", w.click("Rejoin now"), false)

-- A real drop (the connection went silent) during a restart notice: as before,
-- joins as soon as the server answers, without waiting to see it go down
w = world({ settings = ON })
w.play(10)
w.restartUntil = w.now + 300
w.drop(60)
w.run(4)
check("silent end in a restart notice: joins", w.lastConnect(), "connect " .. OURS)

-- Restart notice that ran out before the connection ended: a plain kick
w = world({ settings = ON })
w.play(10)
w.restartUntil = w.now + 30
w.run(40)
w.cut()
w.run(60)
check("expired restart: no rejoin", w.connects(), 0)

-- Joins whose connection keeps going silent: at most 3, then it stops
w = world({ settings = ON })
w.play(10)
w.drop(60)
local seen = 0
for _ = 1, 3000 do
	w.run(0.1)
	if w.connects() > seen then
		seen = w.connects()
		w.state, w.address, w.timingOut, w.silence, w.loading = "ours", OURS, false, 0.02, true
		w.run(1)
		w.drop(30)
		w.loading = false
	end
end
w.run(200)
check("at most 3 joins", w.connects(), 3)

-- A join turned away before any connection (banned, password): stops at once
w = world({ settings = ON })
w.play(10)
w.drop(60)
w.run(5)
check("first join", w.connects(), 1)
w.loading = true
w.run(1)
w.loading = false
w.run(200)
check("turned away: no more joins", w.connects(), 1)

-- Kicked during the rejoin's loading (packets flowing): stops at once
w = world({ settings = ON })
w.play(10)
w.drop(60)
w.run(5)
w.state, w.address, w.timingOut, w.silence, w.loading = "ours", OURS, false, 0.02, true
w.run(2)
w.cut()
w.loading = false
w.run(200)
check("kicked while joining: no more joins", w.connects(), 1)

-- Crash card: offered, never joins without the click
w = world({ settings = ON, crashed = OURS })
w.run(10)
check("crash: no join on its own", w.connects(), 0)
check("crash card paints", w.paintAll(), "")
check("crash: card", w.click("Rejoin"), true)
check("crash: joins on click", w.lastConnect(), "connect " .. OURS)
-- Another server: a card with its name, one click connects, nothing on its own.
w = world({ settings = ON, crashed = "1.2.3.4:27015" })
w.crashedName = "Foo RP | 24/7"
w.run(10)
check("other server's crash: no join on its own", w.connects(), 0)
check("other server's crash card paints", w.paintAll(), "")
check("other server's crash: card", w.click("Rejoin"), true)
check("other server's crash: joins that server on click", w.lastConnect(), "connect 1.2.3.4:27015")
-- No name stored: the address stands in for it, still a card.
w = world({ settings = ON, crashed = "5.6.7.8:27015" })
w.run(10)
check("unnamed server's crash: card", w.click("Rejoin"), true)
-- With the menu's JoinServer (always, in game): that, never `connect`, which the engine refuses.
w = world({ settings = ON, crashed = "1.2.3.4:27015", joinServer = true })
w.run(10)
w.click("Rejoin")
check("other server's crash: joins through JoinServer", (w.joinedVia or "") .. " " .. w.connects(), "1.2.3.4:27015 0")

-- The crash explainer (crash.lua): with a crash report to read, the card has
-- "What happened?", which opens the reading with Copy and Rejoin.
local function crashReport(w, age, module, code)
	w.env.meowy.LastCrash = function(maxAge)
		w.lastCrashAsked = maxAge
		return { time = w.env.os.time() - age, lua = "-Lua Stack Traces-\n  Client\n    1. Draw - addons/cool_hud/lua/cl_draw.lua:42\n",
			fault_module = module or "nvd3dumx.dll", fault_offset = 0x1A2B3C, fault_code = code or 0xC0000005, bits = 64 }
	end
end
w = world({ settings = ON, crashed = "1.2.3.4:27015" })
w.crashedName = "Foo RP"
crashReport(w, 120)
w.run(10)
check("crash explainer: the card offers it", w.click("What happened?"), true)
check("crash explainer: its window paints", w.paintAll(), "")
check("crash explainer: the window is up", find(function(p) return p.meowyCrash end) ~= nil, true)
local causeText = find(function(p) return p.meowyCrashCause end)
check("crash explainer: the reading names the driver", causeText ~= nil and tostring(causeText.text or ""):find("graphics driver", 1, true) ~= nil, true)
check("crash explainer: no join yet", w.connects(), 0)
check("crash explainer: copy", w.click("Copy report"), true)
check("crash explainer: the text is on the clipboard", (w.clipboard or ""):find("Stopped in: nvd3dumx.dll+0x1A2B3C (0xC0000005)", 1, true) ~= nil, true)
check("crash explainer: with the server", (w.clipboard or ""):find("Server: Foo RP | 1.2.3.4:27015", 1, true) ~= nil, true)
check("crash explainer: no path in it", (w.clipboard or ""):find("%a:[\\/]"), nil)
check("crash explainer: rejoin from the window", w.click("Rejoin"), true)
check("crash explainer: joins that server", w.lastConnect(), "connect 1.2.3.4:27015")
check("crash explainer: remembered as shown", tonumber(w.menuFiles.crash_seen) ~= nil, true)
-- No report to read: the card is as before.
w = world({ settings = ON, crashed = "1.2.3.4:27015" })
w.run(10)
check("crash explainer: no report, no button", w.click("What happened?"), false)
check("crash explainer: the card still rejoins", w.click("Rejoin"), true)
-- A crash with no server to rejoin (the main menu, singleplayer): offered once.
w = world({ settings = ON })
crashReport(w, 300, "client.dll")
w.run(10)
check("crash explainer: a crash without a server is offered", find(function(p) return p.meowyCrash end) ~= nil, true)
check("crash explainer: closed", w.click("Close"), true)
local seenFiles = w.menuFiles
w = world({ settings = ON, menuFiles = seenFiles })
crashReport(w, 900, "client.dll")
w.run(10)
check("crash explainer: not offered again for the same crash", find(function(p) return p.meowyCrash end), nil)
-- An old crash isn't news at start, but the console still explains it.
w = world({ settings = ON })
crashReport(w, 3 * 86400, "gmcl_meowy_win64.dll")
w.run(10)
check("crash explainer: a crash from days ago isn't offered at start", find(function(p) return p.meowyCrash end), nil)
do
	local said, realPrint = {}, w.env.print
	w.env.print = function(s) said[#said + 1] = tostring(s) end
	w.concommands.meowy_crash_status()
	w.env.print = realPrint
	check("crash explainer: the console command says it", table.concat(said, "\n"):find("inside the Meowy Client Pack itself", 1, true) ~= nil, true)
end

-- On another server: marked (with the name once it's known), cleared on leaving.
w = world({ settings = ON })
w.state = "other"
w.run(2)
check("other server: marked", w.session, true)
w.env.meowy.JoiningName = "Bar TTT"
w.run(2)
check("other server: marked again with its name", w.sessionName, "Bar TTT")
local marks = w.marks
w.run(5)
check("other server: not marked every frame", w.marks, marks)
w.state = "none"
w.run(2)
check("left the other server: cleared", w.session, false)

-- Continue: the main menu's entry for the last server the player was in the game on.
local function continueJS(w) return (w.js or ""):match("window%.MeowyContinue = (.-);\n") end
w = world({ settings = ON, menu = true })
w.run(4)
check("continue: nothing kept, none shown", continueJS(w), "null")
check("continue: the page code is still sent", (w.entryCode or ""):find("OpenOptionsDialog", 1, true) ~= nil, true)
-- The code goes in once a page, the data only when it changes.
local entrySends = w.entrySends
w.run(5)
check("entry: the same data isn't sent again", w.entrySends, entrySends)
check("entry: the code once a page", w.entryCodeSends, 1)
w.env.pnlMainMenu.HTML:OnDocumentReady("asset://garrysmod/html/menu.html")
w.run(1.5)
check("entry: a page just loaded gets the code again", w.entryCodeSends, 2)
w.env.meowy.JoiningName = "Meowy Network | DarkRP"
w.state, w.address, w.loading = "ours", OURS, true
w.run(3)
check("continue: not kept while loading", w.lastMarks, nil)
w.play(5)
check("continue: kept once in the game", w.lastMarks, 1)
check("continue: with the server's name", w.last and w.last[2], "Meowy Network | DarkRP")
w.run(5)
check("continue: kept once, not every frame", w.lastMarks, 1)
check("continue: not shown in game", continueJS(w), "null")
w.osTime = w.osTime + 7200
w.cut()
w.run(2)
check("continue: shown in the menu after leaving", continueJS(w), '["Continue","Meowy Network | DarkRP"," \194\183 2 h ago"]')
check("continue: the entry goes before Start New Game", (w.entryCode or ""):find("#/newgame/", 1, true) ~= nil, true)
check("continue: nothing joined on its own", w.connects(), 0)
w.env.MeowyClientPackContinue()
check("continue: click joins our server", w.lastConnect(), "connect " .. OURS)
check("continue: logged", (w.logs or ""):find("continue: joining " .. OURS, 1, true) ~= nil, true)
w.loading = true
local before = w.connects()
w.env.MeowyClientPackContinue()
check("continue: not while a join loads", w.connects(), before)
w.loading = false
-- Through the engine's JoinServer when the menu has it, like the rejoin.
w = world({ settings = ON, menu = true, joinServer = true })
w.last = { OURS, "Meowy", w.osTime }
w.run(2)
w.env.MeowyClientPackContinue()
check("continue: joins through JoinServer", w.joinedVia, OURS)
-- Any other public server too, by the engine's address; the name only as text.
w = world({ settings = ON, menu = true })
w.otherAddress = "1.2.3.4:27015"
w.env.meowy.JoiningName = [[Evil "RP" </script><script>lua.Run('x')]]
w.state, w.inGame = "other", true
w.run(2)
check("continue: another server kept", w.last and w.last[1], "1.2.3.4:27015")
w.state, w.inGame = "none", false
w.run(2)
local data = continueJS(w) or ""
check("continue: the name can't break out of the script", data:find("</script>", 1, true) == nil and data:find("'", 1, true) == nil, true)
check("continue: the name escaped", data:find([[Evil \x22RP\x22 \x3c/script\x3e]], 1, true) ~= nil, true)
w.env.MeowyClientPackContinue()
check("continue: click joins that server", w.lastConnect(), "connect 1.2.3.4:27015")
-- The console command does the same.
w.commands = {}
w.concommands.meowy_continue()
check("continue: meowy_continue joins it", w.lastConnect(), "connect 1.2.3.4:27015")
-- Not shown while a rejoin is under way (its own card has the buttons).
w = world({ settings = ON, menu = true })
w.play(10)
check("continue: kept for our server", w.last ~= nil, true)
w.drop(60)
w.run(1)
check("continue: hidden during a rejoin", continueJS(w), "null")
-- Off: nothing kept, nothing shown, and the kept one forgotten.
w = world({ settings = ON, menu = true, convars = { meowy_menu_continue = "0" } })
w.play(5)
w.cut()
w.run(2)
check("continue off: nothing kept", w.lastMarks, nil)
check("continue off: none shown", continueJS(w), "null")
w.last = { OURS, "Meowy", w.osTime }
w.env.MeowyClientPackContinue()
check("continue off: the command does nothing", w.connects(), 0)
w = world({ settings = ON, menu = true })
w.play(5)
w.cut()
w.run(2)
w.concommands.meowy_settings()
local ct = find(function(p) return p.meowyToggle == "menu_continue" end)
check("continue: a toggle in settings, on", ct and ct.on, true)
if ct then ct:SetOn(false) end
check("continue: toggled off", w.convars.meowy_menu_continue, "0")
check("continue: toggled off forgets the server", w.last == nil and w.forgot == 1, true)
w.run(2)
check("continue: toggled off, none shown", continueJS(w), "null")
check("continue: settings window paints", w.paintAll(), "")

-- The Home card: our server, favourites and recent, live, on the main page.
local function homeData(w) return (w.homeJS or ""):match("window%.MeowyHome%((.*),%d+%);\nif %(window%.MeowyShellLists%)") end
local LISTS = {
	favorite = {
		{ address = "1.1.1.1:27015", name = "Small", players = 2, max = 16 },
		{ address = "2.2.2.2:27015", name = "Big RP", players = 40, max = 64, bots = 4 },
		{ address = "3.3.3.3:27015", failed = true },
	},
	history = {
		{ address = "5.5.5.5:27015", name = "Fresh", players = 5, max = 10, last = 1000000 - 7200 },
	},
	friends = {
		{ address = "8.8.4.4:27015", name = "Pals TTT", players = 9, max = 24 },
	},
}
-- Our own server is a featured row the player can take off: then it isn't
-- shown and isn't asked for its player count.
w = world({ settings = ON, menu = true, convars = { meowy_menu_featured = "0" } })
w.lists = LISTS
w.run(2)
check("home: featured off: no Meowy Network row", (homeData(w) or ""):find('"title":"Meowy Network"', 1, true), nil)
check("home: featured off: the rest still shows", (homeData(w) or ""):find('"Big RP"', 1, true) ~= nil, true)
check("home: featured off: our server isn't asked", w.pinged, nil)
w.concommands.meowy_settings()
local feat = find(function(p) return p.meowyToggle == "menu_featured" end)
check("home: featured: a switch in settings, off", feat ~= nil and feat.on, false)
if feat then feat:SetOn(true) end
check("home: featured: turned on through the console", w.convars.meowy_menu_featured, "1")
w = world({ settings = ON, menu = true })
w.lists = LISTS
w.run(2)
local data = homeData(w) or ""
check("home: sent to the page", data ~= "" and data ~= "null", true)
check("home: our server first, live", data:find('"title":"Meowy Network"', 1, true) ~= nil and data:find('"name":"Meowy"', 1, true) ~= nil, true)
check("home: our count", data:find('"stats":"10/64 \194\183 30 ms"', 1, true) ~= nil, true)
check("home: favourites, busiest first", (data:find('"Big RP"', 1, true) or 1e9) < (data:find('"Small"', 1, true) or 0), true)
check("home: bots left out", data:find("36/64", 1, true) ~= nil, true)
check("home: recent, with when", data:find('"detail":"gm_x \194\183 2 h ago"', 1, true) ~= nil, true)
check("home: asked once each", w.queried.favorite == 1 and w.queried.history == 1 and w.queried.friends == 1, true)
check("home: friends' servers, after ours", (data:find('"Friends are playing on"', 1, true) or 1e9) < (data:find('"Favourites"', 1, true) or 0)
	and data:find('"Pals TTT"', 1, true) ~= nil, true)
check("home: each section says how many to show", data:find('"show":5', 1, true) ~= nil and data:find('"show":3', 1, true) ~= nil, true)
check("home: never through the honest-count wrapper", w.env.serverlist.Query == nil, true)
-- Steam friends by server (party.lua's list): their names on that server's row.
check("home: no names without Steam's word", data:find("with ", 1, true), nil)
w.env.MeowyClientPackFriendsPlaying = function()
	return { { name = "Dee", at = "8.8.4.4:27015" }, { name = "</script>Al", at = "8.8.4.4:27015" }, { name = "Nowhere" }, { name = "Odd", at = "nonsense" } }
end
w.run(2)
data = homeData(w) or ""
check("home: friends' names on their server's row", data:find("with </script>Al and Dee", 1, true) == nil and data:find("Al and Dee", 1, true) ~= nil, true)
check("home: a name can't end the script", data:find("</script>", 1, true), nil)
check("home: a friend with no server adds nothing", data:find("Nowhere", 1, true) == nil and data:find("Odd", 1, true) == nil, true)
check("home: nothing joined on its own", w.connects(), 0)
w.run(30)
check("home: not asked again within a minute", w.queried.favorite, 1)
w.run(31)
check("home: asked again after a minute", w.queried.favorite, 2)
local calls = w.homeCalls
w.run(3)
check("home: unchanged data not resent every frame", w.homeCalls - calls <= 1, true)
calls = w.homeCalls
w.run(12)
check("home: unchanged data not sent again at all", w.homeCalls, calls)
check("home: its code once a page", w.homeCodeSends, 1)
w.env.pnlMainMenu.HTML:OnDocumentReady("asset://garrysmod/html/menu.html")
w.run(1)
check("home: a page just loaded gets the code and the data again", w.homeCalls == calls + 1 and w.homeCodeSends == 2, true)
-- Clicks: a row number in, the address from Lua's own list.
w.env.MeowyClientPackHomeJoin(1)
check("home: row 1 joins our server", w.lastConnect(), "connect " .. OURS)
w.env.MeowyClientPackHomeJoin(2)
check("home: row 2 joins the friends' server", w.lastConnect(), "connect 8.8.4.4:27015")
w.env.MeowyClientPackHomeJoin(3)
check("home: row 3 joins the busiest favourite", w.lastConnect(), "connect 2.2.2.2:27015")
local before = w.connects()
w.env.MeowyClientPackHomeJoin(99)
w.env.MeowyClientPackHomeJoin("2); RunConsoleCommand('quit'")
w.env.MeowyClientPackHomeJoin(nil)
check("home: unknown or junk row numbers join nothing", w.connects(), before)
check("home: logged", (w.logs or ""):find("home: joining 2.2.2.2:27015", 1, true) ~= nil, true)
w.logs = ""
w.concommands.meowy_home()
check("home: meowy_home lists numbered rows", (w.logs or ""):find("  3. Big RP", 1, true) ~= nil, true)
check("home: meowy_home shows the silent count", (w.logs or ""):find("1 more isn't answering", 1, true) ~= nil, true)
w.commands = {}
w.concommands.meowy_home_join(nil, "meowy_home_join", { "4" })
check("home: meowy_home_join joins that row", w.lastConnect(), "connect 1.1.1.1:27015")
w.commands = {}
w.concommands.meowy_home_join(nil, "meowy_home_join", { "x" })
w.concommands.meowy_home_join(nil, "meowy_home_join", {})
check("home: meowy_home_join with junk joins nothing", w.connects(), 0)
-- In game: the card goes (the Escape menu is the same page), and clicks do nothing.
w.play(3)
check("home: hidden in game", homeData(w), "null")
before = w.connects()
w.env.MeowyClientPackHomeJoin(1)
check("home: no join from in game", w.connects(), before)
w.cut()
w.run(2)
check("home: back after leaving", (homeData(w) or "null") ~= "null", true)
-- A hostile server name is text, not code.
w = world({ settings = ON, menu = true })
w.lists = { favorite = { { address = "6.6.6.6:27015", name = "</script><img src=x onerror=\"lua.Run('quit')\">", players = 1, max = 2 } }, history = {} }
w.run(2)
data = homeData(w) or ""
check("home: hostile name escaped", data:find("<", 1, true) == nil and data:find("'", 1, true) == nil and data:find("\\x3c/script\\x3e", 1, true) ~= nil, true)
-- Off in settings: card removed, nothing asked.
w = world({ settings = ON, menu = true })
w.lists = LISTS
w.run(2)
w.concommands.meowy_settings()
local ht = find(function(p) return p.meowyToggle == "menu_home" end)
check("home: a toggle in settings, on", ht and ht.on, true)
if ht then ht:SetOn(false) end
w.run(2)
check("home: off removes the card", homeData(w), "null")
local asked = w.queried.favorite
w.run(70)
check("home: off asks nothing", w.queried.favorite, asked)
check("home: settings window paints", w.paintAll(), "")
-- No menu page (another menu, or none yet): nothing asked, nothing sent.
w = world({ settings = ON })
w.lists = LISTS
w.run(5)
check("home: no menu page, nothing asked", w.queried, nil)

-- The Escape menu's card: the server you're on, Reconnect, Copy, quick sliders.
local function escData(w) return (w.escJS or ""):match("window%.MeowyEsc%((.*),%d+%);\n$") end
w = world({ settings = ON, menu = true })
w.latency, w.loss, w.connected = 45.6, 0.013, 4320
w.play(3)
check("escape: nothing while the Escape menu is closed", escData(w), nil)
w.escOpen = true
w.run(1)
data = escData(w) or ""
check("escape: shown when opened", data ~= "" and data ~= "null", true)
check("escape: the server's own name", data:find('"name":"Meowy"', 1, true) ~= nil, true)
check("escape: map and players from its answer", data:find('"line1":"map \194\183 10/64 players"', 1, true) ~= nil, true)
check("escape: the card without the live numbers", data:find('"line2":""', 1, true) ~= nil, true)
check("escape: the engine's ping (to 5 ms), loss, time here, on their own", (w.escLiveJS or ""):find('MeowyEscLive("ping 45 ms \194\183 loss 1% \194\183 1 h 12 min here")', 1, true) ~= nil, true)
-- The numbers change all the time: the card isn't redrawn for them, and their
-- line goes at most every 2 seconds.
local escSends, liveSends = w.escJS, w.escLiveSends
w.latency = 61.2
w.connected = 4380
w.run(0.6)
check("escape: new numbers, the card isn't sent again", w.escJS, escSends)
w.run(2.5)
check("escape: new numbers, their line sent", (w.escLiveJS or ""):find("ping 60 ms", 1, true) ~= nil and (w.escLiveJS or ""):find("1 h 13 min", 1, true) ~= nil, true)
check("escape: not more than every 2 s", w.escLiveSends - liveSends <= 2, true)
w.latency = 61.9
liveSends = w.escLiveSends
w.run(3)
check("escape: the same line isn't sent again", w.escLiveSends, liveSends)
data = escData(w) or ""
check("escape: the address", data:find('"address":"' .. OURS .. '"', 1, true) ~= nil, true)
check("escape: quick settings with current values", data:find('"label":"Master volume"', 1, true) ~= nil and data:find('"value":0.7', 1, true) ~= nil, true)
check("escape: the Home card isn't shown in game", (homeData(w) or "null"), "null")
w.env.MeowyClientPackEscAction("reconnect")
check("escape: Reconnect retries", w.ran("retry"), 1)
w.env.MeowyClientPackEscAction("copy")
check("escape: Copy puts the address on the clipboard", w.clipboard, OURS)
local before = #w.commands
w.env.MeowyClientPackEscAction("quit")
w.env.MeowyClientPackEscAction(nil)
check("escape: other actions do nothing", #w.commands, before)
w.env.MeowyClientPackEscSet(1, 0.42)
check("escape: volume set, snapped", w.cvars.volume, "0.40")
w.env.MeowyClientPackEscSet(3, 999)
check("escape: FOV clamped", w.cvars.fov_desired, "100")
local n = #w.commands
w.env.MeowyClientPackEscSet(7, 1)
w.env.MeowyClientPackEscSet("1); RunConsoleCommand('quit'", 1)
w.env.MeowyClientPackEscSet(2, "loud")
check("escape: unknown rows and junk set nothing", #w.commands, n)
w.run(1)
check("escape: new value shown", (escData(w) or ""):find('"value":0.4', 1, true) ~= nil, true)
w.escOpen = false
w.run(1)
check("escape: closed, card gone", escData(w), "null")
-- Not on a public server (LAN, P2P, singleplayer): no server section, sliders still.
w = world({ settings = ON, menu = true })
w.state, w.inGame, w.escOpen, w.otherNow = "other", true, true, nil
w.run(1)
data = escData(w) or ""
check("escape: no public address: no server section", data:find('"server"', 1, true) == nil and data:find('"settings":[{', 1, true) ~= nil, true)
w.env.MeowyClientPackEscAction("copy")
check("escape: nothing to copy", w.clipboard, nil)
-- At the main menu the buttons do nothing.
w = world({ settings = ON, menu = true })
w.run(1)
w.env.MeowyClientPackEscAction("reconnect")
w.env.MeowyClientPackEscSet(1, 0.1)
check("escape: out of game, nothing runs", #w.commands, 0)
-- Off in settings.
w = world({ settings = ON, menu = true })
w.play(2)
w.escOpen = true
w.run(1)
w.concommands.meowy_settings()
local et = find(function(p) return p.meowyToggle == "menu_escape" end)
check("escape: a toggle in settings, on", et and et.on, true)
if et then et:SetOn(false) end
w.run(1)
check("escape: off removes the card", escData(w), "null")
w.env.MeowyClientPackEscAction("reconnect")
check("escape: off, buttons do nothing", w.ran("retry"), 0)
check("escape: settings window paints", w.paintAll(), "")

-- The Meowy home screen (meowy_menu): our home inside the stock page, off by default.
local function shellState(w) return w.shellJS and w.shellJS:match("window%.MeowyShell%((%a+)%);\n$") end
w = world({ settings = ON, menu = true })
w.run(3)
check("shell: turned off, the script loads once with the home off (for the Friends tab)", shellState(w) .. "/" .. tostring(w.shellSends), "false/1")
check("shell: the bridge is on the browser anyway", w.bridges, 1)
check("shell: a post while it's off is ignored", (function() w.post("quit") return w.gameUI end)(), nil)
check("shell: the stock page is never reloaded", w.loads, nil)
-- On: the script and MeowyShell(true), again every second; nothing reloaded.
local PAGE_ON = { meowy_menu = "1" }
w = world({ settings = ON, menu = true, convars = PAGE_ON })
w.lists = LISTS
w.run(1)
check("shell: on, sent with its script", shellState(w) == "true" and w.shellJS:find("/*shell*/", 1, true) ~= nil, true)
local sends = w.shellSends
w.run(3)
check("shell: called again each second", w.shellSends - sends >= 2, true)
check("shell: but the script itself only once a page", shellState(w) == "true" and w.shellJS:find("/*shell*/", 1, true) == nil, true)
check("shell: a page that lost it asks for it", w.shellJS:find("meowy.post('need_shell')", 1, true) ~= nil, true)
w.post("need_shell")
w.run(0.1)
check("shell: asked for, sent again", w.shellJS:find("/*shell*/", 1, true) ~= nil, true)
w.run(1.5)
check("shell: and then only the call again", w.shellJS:find("/*shell*/", 1, true) == nil, true)
-- A page that's just loaded (the game starting, a language change) gets the
-- script on the next frame, not up to a second later; the stock callback still runs.
local readyCalls = 0
w.env.pnlMainMenu.HTML.OnDocumentReady = function() readyCalls = readyCalls + 1 end
w.env.pnlMainMenu.HTML = setmetatable({}, { __index = w.env.pnlMainMenu.HTML })   -- a new browser panel
w.env.pnlMainMenu.HTML.Callbacks = { ["lua.Run"] = w.stockRun }
w.run(0.9)   -- bridged and wrapped, and a send since
sends = w.shellSends
w.env.pnlMainMenu.HTML:OnDocumentReady("asset://garrysmod/html/menu.html")
check("shell: the stock page's ready callback still runs", readyCalls, 1)
w.run(0.1)
check("shell: a page just loaded gets it on the next frame", w.shellSends - sends, 1)
check("shell: with its script again", w.shellJS:find("/*shell*/", 1, true) ~= nil, true)
check("shell: the new panel bridged too", w.env.pnlMainMenu.HTML.Callbacks["meowy.post"] ~= nil, true)
check("shell: never a reload", w.loads, nil)
check("shell: lua.Run left alone (it's the stock page's)", w.env.pnlMainMenu.HTML.Callbacks["lua.Run"], w.stockRun)
check("shell: the lists reach it", (w.homeJS or ""):find("MeowyShellLists", 1, true) ~= nil and (homeData(w) or ""):find('"Meowy Network"', 1, true) ~= nil, true)
check("shell: Continue reaches it", (w.js or ""):find("MeowyShellContinue", 1, true) ~= nil, true)
check("shell: no settings pill", (function() local p = find(function(p) return p.text == "Meowy settings" end) return p == nil or p.visible == false end)(), true)
-- Its messages: a fixed table, each value checked.
w.post("join", 1)
check("shell: join by row number", w.lastConnect(), "connect " .. OURS)
w.post("options")
check("shell: Options", w.gameUI, "OpenOptionsDialog")
w.post("quit")
check("shell: Quit", w.gameUI, "QuitNoConfirm")
w.gameUI = nil
local n = #w.commands
w.post("RunString", "x")
w.post("join", string.rep("9", 40))
w.post(nil)
w.post("open", "servers")
w.post("settings", { "table" })
check("shell: unknown, junk or bad values do nothing", w.gameUI == nil and #w.commands == n, true)
w.last = { "1.2.3.4:27015", "Foo", w.osTime }
w.post("continue")
check("shell: Continue", w.lastConnect(), "connect 1.2.3.4:27015")
w.concommands.meowy_menu_status()
check("shell: meowy_menu_status", (w.logs or ""):find("menu page: our home, switch on", 1, true) ~= nil, true)
-- The disconnect card: why the last join ended, once back at the menu (the
-- game hides our home while its own message is up).
local function discData() return (w.discJS or ""):match("window%.MeowyDisconnect = (.-);\n") end
w.loading = true
w.run(0.5)
w.refusal, w.refusedAt, w.refusalAddress = "Kicked by Console : <b>test</b>", w.now, "1.2.3.4:27015"
w.run(0.5)
check("disconnect: nothing while the game's own message is up", discData() ~= nil and discData() ~= "null", false)
w.loading = false
w.run(0.5)
check("disconnect: the reason on our home", (discData() or ""):find("Kicked by Console", 1, true) ~= nil, true)
check("disconnect: with the address", (discData() or ""):find("1.2.3.4:27015", 1, true) ~= nil, true)
local discSends = w.discSends
w.run(2)
check("disconnect: told once", w.discSends, discSends)
w.post("disc_copy")
check("disconnect: Copy", w.clipboard, "Kicked by Console : <b>test</b> (1.2.3.4:27015)")
w.post("disc_retry")
check("disconnect: Retry joins the address", w.lastConnect(), "connect 1.2.3.4:27015")
w.run(0.5)
check("disconnect: Retry closes it", discData(), "null")
-- Leaving with `disconnect` prints no reason: the kick before isn't shown again.
w.loading = true
w.run(0.5)
w.loading = false
w.run(0.5)
check("disconnect: no new reason, no card (not the one before)", discData(), "null")
-- Leaving on purpose: no card. A reason not from this trip back (too old): none either.
w.loading = true
w.run(0.5)
w.refusal, w.refusedAt, w.refusalAddress = "Disconnect by user.", w.now, "1.2.3.4:27015"
w.loading = false
w.run(0.5)
check("disconnect: not for leaving on purpose", discData(), "null")
w.loading = true
w.run(0.5)
w.refusal, w.refusedAt, w.refusalAddress = "Server shutting down", w.now - 2000, "garbage; quit"
w.loading = false
w.run(0.5)
check("disconnect: not for an old reason", discData(), "null")
w.loading = true
w.run(0.5)
w.refusal, w.refusedAt = "Server shutting down", w.now
w.loading = false
w.run(0.5)
check("disconnect: a bad address is left out", (discData() or ""):find('"a":""', 1, true) ~= nil, true)
local connects = #w.commands
w.post("disc_retry")
check("disconnect: no address, no retry", #w.commands, connects)
w.post("disc_dismiss")
w.run(0.5)
check("disconnect: Dismiss closes it", discData(), "null")
-- "Missing map": Steam's log first, then the map search (only with the index
-- allowed), then subscribing to the item it found, from this side only.
do
	local m = w.env.meowy
	local searches, fetchFree = {}, true
	m.ServerIndexFetch = function() return false end
	m.ServerIndexTake = function() return nil end
	m.SteamWorkshopLog = function() return w.steamBroken == true, 3, "2026-12-04 07:32:01" end
	m.MapSearchFetch = function(name) if not fetchFree then return false end searches[#searches + 1] = name fetchFree = false return true end
	m.MapSearchTake = function() local r = w.mapResult w.mapResult = nil if r then fetchFree = true return r[1], r[2] end end
	w.env.util = { JSONToTable = function(s) return s == "MAP" and { v = 1, map = "ttt_x", items = {
		{ id = "1", title = "TTT X + extras", size = 5, exact = false },
		{ id = "2217754806", title = "ttt_x", size = 92000000, exact = true } } } or nil end }
	w.env.steamworks.Subscribe = function(id) w.subscribed = id end
	w.env.gui.OpenURL = function(u) w.url = u end
	local function missing()
		w.loading = true
		w.run(0.5)
		w.refusal, w.refusedAt, w.refusalAddress = "Missing map 'maps/ttt_x.bsp', disconnecting", w.now, "1.2.3.4:27015"
		w.loading = false
		w.run(0.5)
	end
	missing()
	check("missing map: searched for by name", table.concat(searches, ","), "ttt_x")
	check("missing map: looking", (discData() or ""):find("Looking for ttt_x on the Workshop", 1, true) ~= nil, true)
	w.mapResult = { "ok", "MAP" }
	w.run(0.5)
	check("missing map: the exact item offered", (discData() or ""):find("on the Workshop: ", 1, true) ~= nil
		and (discData() or ""):find('"disc_map_sub"', 1, true) ~= nil, true)
	w.wsState = { ["2217754806"] = { false, false, true, false, 0 } }
	w.post("disc_map_sub")
	check("missing map: subscribed to the item found", w.subscribed, "2217754806")
	w.run(3)
	check("missing map: downloading", (discData() or ""):find("Steam is downloading ttt_x", 1, true) ~= nil, true)
	w.subscribed = nil
	w.post("disc_map_sub")
	check("missing map: subscribed once", w.subscribed, nil)
	w.wsState = nil
	w.run(3)
	check("missing map: installed, Retry", (discData() or ""):find("ttt_x is installed. Retry to join.", 1, true) ~= nil, true)
	w.post("disc_map_page")
	check("missing map: the item's Workshop page", w.url, "https://steamcommunity.com/sharedfiles/filedetails/?id=2217754806")
	w.post("disc_dismiss")
	w.run(0.5)
	-- Steam skipping Workshop items: restart it; nothing is searched.
	w.steamBroken = true
	w.run(6)   -- past the log's 5 s
	missing()
	check("missing map, Steam broken: restart Steam", (discData() or ""):find("Restart Steam, then Retry", 1, true) ~= nil, true)
	check("missing map, Steam broken: no search", #searches, 1)
	w.post("disc_map_sub")
	check("missing map, Steam broken: nothing to subscribe", w.subscribed, nil)
	w.post("disc_dismiss")
	w.steamBroken = false
	w.run(6)
	-- The index switched off: the name never leaves the PC; the Workshop's own search instead.
	m.ServerIndexFetch = nil
	missing()
	check("missing map, index off: no search", #searches, 1)
	check("missing map, index off: find it yourself", (discData() or ""):find('"disc_map_search"', 1, true) ~= nil, true)
	w.post("disc_map_search")
	check("missing map, index off: the Workshop's search", w.url, "https://steamcommunity.com/workshop/browse/?appid=4000&requiredtags%5B%5D=Map&searchtext=ttt_x")
	w.post("disc_dismiss")
	w.run(0.5)
	m.SteamWorkshopLog, m.MapSearchFetch, m.MapSearchTake, m.ServerIndexTake = nil, nil, nil, nil
	w.env.util, w.env.steamworks.Subscribe, w.env.gui.OpenURL = nil, nil, nil
end
w.refusedAt = nil
-- In game: off (the Escape menu is the stock one); back at the menu: on again.
w.play(2)
check("shell: in game, off", shellState(w), "false")
w.post("quit")
check("shell: in game, posts ignored", w.gameUI, nil)
w.cut()
w.run(1)
check("shell: back at the menu, on", shellState(w), "true")
check("shell: still never a reload", w.loads, nil)
-- "Use Garry's Mod's menu": off for the rest of this start; turning the switch off and on again brings it back.
w.post("stock")
w.run(3)
check("shell: the escape hatch", shellState(w), "false")
w.convars.meowy_menu = "0"
w.run(1)
w.convars.meowy_menu = "1"
w.run(1)
check("shell: switched off and on, back", shellState(w), "true")
-- Off while it shows: taken out.
w.convars.meowy_menu = "0"
w.run(1)
check("shell: off takes it out", shellState(w), "false")
local before = w.shellSends
w.run(5)
check("shell: off, not sent every second", w.shellSends, before)
-- No script in the DLL: nothing sent.
w = world({ settings = ON, menu = true, convars = PAGE_ON, noPage = true })
w.run(3)
check("shell: none built in, nothing sent", w.shellJS, nil)
-- The toggle in settings.
w = world({ settings = ON, menu = true })
w.run(1)
w.concommands.meowy_settings()
local mt = find(function(p) return p.meowyToggle == "menu_page" end)
check("shell: a toggle in settings, off", mt ~= nil and mt.on, false)
if mt then mt:SetOn(true) end
w.run(1)
check("shell: turned on from settings (through the console)", shellState(w), "true")

-- Discord status (meowy_discord): on by default, applied at start; off in
-- Meowy settings clears it at once, and the frame before the console command
-- has run doesn't turn it back on.
w = world({ settings = ON, menu = true })
w.run(0.1)
check("discord: on at start", table.concat((function() local t = {} for i, v in ipairs(w.discordCalls or {}) do t[i] = tostring(v) end return t end)(), ","), "true")
w.concommands.meowy_settings()
local dt = find(function(p) return p.meowyToggle == "discord" end)
check("discord: a toggle in settings, on", dt ~= nil and dt.on, true)
local rawRun, queuedDiscord = w.env.RunConsoleCommand, nil
w.env.RunConsoleCommand = function(cmd, ...) if cmd == "meowy_discord" then queuedDiscord = (...) else rawRun(cmd, ...) end end
if dt then dt:SetOn(false) end
check("discord: off at once, before any frame", w.discord, false)
w.run(0.3)
check("discord: not turned back on while the command waits", w.discord, false)
w.env.RunConsoleCommand = rawRun
rawRun("meowy_discord", queuedDiscord)   -- the console runs it
w.run(0.3)
check("discord: the setting saved off", w.convars.meowy_discord, "0")
check("discord: still off", w.discord, false)
local calls = #w.discordCalls
w.run(1)
check("discord: no repeated calls", #w.discordCalls, calls)
-- Changed another way (the Meowy console): applied at the next frame.
rawRun("meowy_discord", "1")
w.run(0.1)
check("discord: on again from the console", w.discord, true)
-- A click on applies once the setting reads on (the policy may keep it off).
rawRun("meowy_discord", "0")
w.run(0.1)
w.env.RunConsoleCommand = function(cmd, ...) if cmd == "meowy_discord" then queuedDiscord = (...) else rawRun(cmd, ...) end end
if dt then dt:SetOn(true) end
w.run(0.3)
check("discord: on waits for the setting", w.discord, false)
w.env.RunConsoleCommand = rawRun
rawRun("meowy_discord", queuedDiscord)
w.run(0.1)
check("discord: on once it reads on", w.discord, true)
check("discord: settings window paints", w.paintAll(), "")
-- Saved off: off from the first frame.
w = world({ settings = ON, menu = true, convars = { meowy_discord = "0" } })
w.run(0.1)
check("discord: saved off, off at start", w.discord, false)

-- The page's language: the game's own, sent with the script and again when it changes.
do
	local saved = w
	w = world({ settings = ON, menu = true, convars = PAGE_ON })
	local calls = {}
	local real = w.env.pnlMainMenu.Call
	w.env.pnlMainMenu.Call = function(self, js)
		local lang = js:match('window%.MeowyStrings%("([^"]*)", {}%)')
		if lang then calls[#calls + 1] = lang end
		return real(self, js)
	end
	w.cvars.gmod_language = "de"
	w.run(3)
	check("language: the game's own, with the script", calls[1], "de")
	check("language: said once", #calls, 1)
	w.convars.meowy_menu_english = "1"
	w.run(2)
	check("language: English when the setting says so", calls[#calls], "en")
	w.convars.meowy_menu_english = "0"
	w.cvars.gmod_language = "</script>"
	w.run(2)
	check("language: a nonsense code is English", calls[#calls], "en")
	w.cvars.gmod_language = "pt-BR"
	w.run(2)
	check("language: a code with a region, lower case", calls[#calls], "pt-br")
	w = saved
end
-- A language with a table: the page is given it, and the pack's own windows read it too.
do
	local saved = w
	local STR = '{ xx = { ["Stay connected through drops"] = "Verbunden bleiben", ["Connection"] = "Verbindung", ["Start-up"] = 5, ["Find servers"] = "Server finden",'
		.. ' ["Your settings already match {0}. Nothing to change."] = "Schon {0}.", ["{0} would change {1} settings"] = "{0}: {1} anders",'
		.. ' ["{0} would change 1 setting"] = "{0}: 1 anders", ["Apply {0}"] = "{0} nehmen", ["Low"] = "Niedrig", ["Medium"] = "Mittel", ["High"] = "Hoch",'
		.. ' ["No setting or bind matches \\"{0}\\"."] = "Nichts zu {0}." } }'
	w = world({ settings = ON, menu = true, convars = PAGE_ON, strings = STR })
	local told
	local real = w.env.pnlMainMenu.Call
	w.env.pnlMainMenu.Call = function(self, js)
		if js:find("window.MeowyStrings(", 1, true) then told = js end
		return real(self, js)
	end
	w.cvars.gmod_language = "xx"
	w.run(3)
	check("strings: the page gets the language's table", told ~= nil and told:find("Server finden", 1, true) ~= nil, true)
	w.concommands.meowy_settings()
	local t = find(function(p) return p.meowyToggle == "stay_connected" end)
	check("strings: a setting's name in the language", t and t.title and t.title.text, "Verbunden bleiben")
	check("strings: a section label, upper case", find(function(p) return p.text == "VERBINDUNG" end) ~= nil, true)
	check("strings: English where the table has nothing", find(function(p) return p.text == "MAIN MENU" or p.text == "START-UP" end) ~= nil, true)
	check("strings: its description too", t and t.desc and t.desc.text:find("Waits through short drops", 1, true) ~= nil, true)
	-- Texts built from parts are templates: the Video tab's lines, with the preset's name translated too.
	local vt = find(function(p) return p.tabId == "video" end)
	if vt and vt.DoClick then vt:DoClick() end
	local lines = {}
	for _, p in ipairs(w.panels) do if not p.removed and type(p.text) == "string" then lines[#lines + 1] = p.text end end
	local all = table.concat(lines, "|")
	check("strings: a line built from parts, in the language", all:find("Schon ", 1, true) ~= nil or all:find(" ANDERS", 1, true) ~= nil, true)
	check("strings: no English left in it", all:find("would change", 1, true) == nil and all:find("already match", 1, true) == nil, true)
	-- English when the setting says so, the next time the window opens.
	w.convars.meowy_menu_english = "1"
	w.run(2)
	w.concommands.meowy_settings()
	t = nil
	for _, p in ipairs(w.panels) do if p.meowyToggle == "stay_connected" then t = p end end   -- the window just opened
	check("strings: English when the setting says so", t and t.title and t.title.text, "Stay connected through drops")
	w = saved
end
-- Server grants (the server SDK): what a server asked for is answered on the Escape menu's card.
do
	local saved = w
	local THERE = "5.6.7.8:27015"
	local function there(convars)
		local ww = world({ settings = ON, menu = true, convars = convars })
		ww.grants = { [THERE] = { asked = { "notify", "discord", "nonsense" } } }
		ww.state, ww.otherAddress, ww.otherNow, ww.timingOut, ww.silence, ww.inGame, ww.loading = "other", THERE, THERE, false, 0.02, true, false
		ww.latency, ww.loss, ww.connected = 40, 0, 60
		ww.escOpen = true
		ww.run(2)
		return ww
	end
	local function card(ww) return (ww.escJS or ""):match("window%.MeowyEsc%((.*),%d+%);\n$") or "" end
	w = there()
	check("grants: the switch reaches the module, on by default", w.requestsAllowed, true)
	check("grants: the card asks", card(w):find('"title":"This server asks to"', 1, true) ~= nil, true)
	check("grants: what it asks for, in words, in the pack's order", card(w):find('"items":["show what you\\x27re doing here in your Discord status","send you Windows notifications while the game is in the background"]', 1, true) ~= nil, true)
	check("grants: nothing is allowed by asking", w.grantSets, nil)
	w.env.MeowyClientPackEscAction("grant_allow")
	check("grants: Allow grants what was asked", w.grants[THERE].notify .. "/" .. w.grants[THERE].discord, "granted/granted")
	check("grants: and nothing that wasn't", w.grants[THERE].timeline, nil)
	w.run(2)
	check("grants: answered, the card stops asking", card(w):find('"grant"', 1, true), nil)
	w.env.MeowyClientPackEscAction("grant_allow")
	check("grants: with nothing asked, an answer does nothing", w.grantSets, 2)

	w = there()
	w.env.MeowyClientPackEscAction("grant_never")
	check("grants: Never refuses what was asked", w.grants[THERE].notify .. "/" .. w.grants[THERE].discord, "denied/denied")
	w.run(2)
	check("grants: refused, the card stops asking", card(w):find('"grant"', 1, true), nil)

	w = there()
	w.env.MeowyClientPackEscAction("grant_later")
	check("grants: Not now sets nothing", w.grantSets, nil)
	w.run(2)
	check("grants: and the card stops asking for this start", card(w):find('"grant"', 1, true), nil)

	-- The answer is for the server the engine is on, whatever asked elsewhere.
	w = there()
	w.grants["9.9.9.9:27015"] = { asked = { "timeline" } }
	w.env.MeowyClientPackEscAction("grant_allow")
	check("grants: another server's request isn't answered here", w.grants["9.9.9.9:27015"].timeline, nil)

	-- Off: servers can't ask, and the card shows nothing.
	w = there({ meowy_server_requests = "0" })
	check("grants: off reaches the module", w.requestsAllowed, false)
	check("grants: off, the card doesn't ask", card(w):find('"grant"', 1, true), nil)
	w.env.MeowyClientPackEscAction("grant_allow")
	check("grants: off, an answer does nothing", w.grantSets, nil)

	-- Meowy settings, Privacy: the switch, each server's answers, Forget.
	w = world({ settings = ON, menu = true, others = { meowy_server_requests = "1" } })
	w.grants = { [THERE] = { discord = "granted", notify = "denied" }, ["9.9.9.9:27015"] = { asked = { "timeline" } } }
	w.run(1)
	w.concommands.meowy_settings()
	local tab = find(function(p) return p.tabId == "privacy" end)
	tab:DoClick()
	check("grants: the switch in Privacy", find(function(p) return p.meowyToggle == "meowy_server_requests" end) ~= nil, true)
	local row = find(function(p) return p.meowyGrant == THERE end)
	check("grants: a server's answers in a line", row and row.text, THERE .. ": Discord status allowed, notifications never")
	check("grants: a server only waiting for an answer isn't listed", find(function(p) return p.meowyGrant == "9.9.9.9:27015" end), nil)
	local forget = find(function(p) return p.meowyGrantForget == THERE end)
	forget:DoClick()
	check("grants: Forget removes every answer", w.grants[THERE].discord == nil and w.grants[THERE].notify == nil, true)
	local last
	for _, p in ipairs(w.panels) do if p.meowyGrant then last = p end end
	check("grants: then nothing is listed", last and last.meowyGrant, "none")
	w = saved
end
-- The console's text size: its font is made at the size chosen.
do
	local saved = w
	local function opened(convars)
		w = world({ settings = ON, menu = true, convars = convars, others = { meowy_console_text = "15" } })
		local made = {}
		local real = w.env.surface.CreateFont
		w.env.surface.CreateFont = function(name, t)
			if name == "MeowyPack.Mono" then made[#made + 1] = t and t.size end
			return real(name, t)
		end
		w.run(1)
		w.concommands.meowy_console()
		return made
	end
	local made = opened(nil)
	check("console text: the normal size by default", made[#made], 15)
	local count = #made
	w.concommands.meowy_console()
	w.concommands.meowy_console()
	check("console text: not made again while nothing changed", #made, count)
	w.concommands.meowy_settings()
	local choice = find(function(p) return p.meowyChoice == "meowy_console_text" end)
	check("console text: a choice in settings", choice ~= nil and #choice.options, 4)
	made = opened({ meowy_console_text = "21" })
	check("console text: larger when chosen", made[#made], 21)
	made = opened({ meowy_console_text = "13" })
	check("console text: or smaller", made[#made], 13)
	made = opened({ meowy_console_text = "500" })
	check("console text: a nonsense size is the normal one", made[#made], 15)
	made = opened({ meowy_console_text = "x" })
	check("console text: so is anything that isn't a number", made[#made], 15)
	w = saved
end
-- Forget this server: what the pack keeps about it goes, and the page is told what went.
do
	local ww = world({ settings = ON, menu = true, convars = PAGE_ON, joinServer = true })
	ww.recorded = { ["1.2.3.4:27015"] = true }
	ww.last = { "1.2.3.4:27015", "A server", 1700000000 }
	ww.run(1)
	ww.post("browse")
	ww.sq = { { address = "1.2.3.4:27015", name = "A server", map = "rp_x", tags = "", desc = "DarkRP", players = 64, max = 64, bots = 0, ping = 30, pass = false } }
	ww.sqDone = true
	ww.run(0.5)
	local i1 = 1   -- the only row
	local function told()
		local last
		for _, js in ipairs(ww.browseCalls or {}) do if js:find("MeowyBrowse.forgot(", 1, true) then last = js end end
		return last
	end
	ww.post("browse_forget", i1)
	local js = told() or ""
	check("forget: the files it learned go", (ww.prewarmForgot or {})[1], "1.2.3.4:27015")
	check("forget: Continue goes when it was the last server", ww.last, nil)
	check("forget: the page is told what went, as strings", js:find("the list of its files that made your joins faster", 1, true) ~= nil
		and js:find("Continue (it was your last server)", 1, true) ~= nil, true)
	ww.post("browse_forget", i1)
	check("forget: again, nothing was kept", (told() or ""):find("MeowyBrowse.forgot(" .. i1 .. ", []);", 1, true) ~= nil, true)
	check("forget: only once for the files", #(ww.prewarmForgot or {}), 1)
	local before = #(ww.browseCalls or {})
	ww.post("browse_forget", 9999)
	local after = 0
	for _, c in ipairs(ww.browseCalls or {}) do if c:find("MeowyBrowse.forgot(", 1, true) then after = after + 1 end end
	check("forget: an unknown row forgets nothing", after, 2)
end
-- Binds: a list of what every key does, and found by the search.
do
	local saved = w
	w = world({ settings = ON, menu = true })
	local bound = { [33] = "+forward", [11] = "+voicerecord", [107] = "+attack", [25] = "say hello" }
	local names = { [33] = "w", [11] = "k", [107] = "MOUSE1", [25] = "o" }
	w.env.input.LookupKeyBinding = function(c) return bound[c] end
	w.env.input.GetKeyName = function(c) return names[c] end
	w.env.MOUSE_LAST = 113
	local function lastWhere(pred)
		local found
		for _, p in ipairs(w.panels) do if pred(p) then found = p end end
		return found
	end
	w.run(1)
	w.consoleRuns = {}
	w.concommands.meowy_settings()
	check("binds: a tab", w.click("Binds"), true)
	local rows = lastWhere(function(p) return p.meowyBinds == "rows" end)
	local text = {}
	for _, r in ipairs(rows and rows.rows or {}) do text[#text + 1] = r[1] .. ": " .. r[2] end
	check("binds: every bound key, with words where there are any", table.concat(text, " | "),
		"K: Voice chat (hold)  (+voicerecord) | O: say hello | W: Move forward  (+forward) | MOUSE1: Primary fire  (+attack)")
	check("binds: how many", lastWhere(function(p) return p.meowyBinds == "intro" end).text:sub(1, 23), "4 keys and buttons have")
	check("binds: looking changes nothing", #w.consoleRuns, 0)
	local box = find(function(p) return p.meowySearch end)
	local typed = "voice"
	box.GetValue = function() return typed end
	box.SetText = function(_, v) typed = v end
	box.OnChange(box)
	local found = lastWhere(function(p) return p.meowyBinds == "found" end)
	check("binds: the search finds one by what it does", found ~= nil and #found.rows .. " " .. found.rows[1][1], "1 K")
	typed = "mouse1"
	box.OnChange(box)
	found = lastWhere(function(p) return p.meowyBinds == "found" end)
	check("binds: or by its key", found.rows[1][2], "Primary fire  (+attack)")
	-- A game whose menu can't read binds: the tab says so.
	w = world({ settings = ON, menu = true })
	w.run(1)
	w.concommands.meowy_settings()
	w.click("Binds")
	check("binds: without the game's functions, it says so", find(function(p)
		return type(p.text) == "string" and p.text:find("doesn't let the menu read binds", 1, true) ~= nil end) ~= nil, true)
	w = saved
end
-- Video presets: what one would change is shown first; Apply copies the settings, then sets them.
do
	local saved = w
	w = world({ settings = ON, menu = true })
	local function lastWhere(pred)
		local found
		for _, p in ipairs(w.panels) do if pred(p) then found = p end end
		return found
	end
	-- This PC: quality-like, with motion blur on and one setting the game doesn't have (no value).
	for k, v in pairs({ mat_antialias = "8", mat_forceaniso = "16", mat_picmip = "-1", r_rootlod = "0", r_shadowrendertotexture = "1",
		mat_hdr_level = "2", mat_specular = "1", mat_colorcorrection = "1", mat_motion_blur_enabled = "1" }) do w.cvars[k] = v end
	w.consoleRuns = {}
	w.run(3)
	w.concommands.meowy_settings()
	check("video: a tab", w.click("Video"), true)
	local choice = lastWhere(function(p) return p.meowyChoice == "video_preset" end)
	check("video: the settings match Quality (a setting the game lacks doesn't count)", choice ~= nil and choice.value, "quality")
	check("video: nothing to change, no button", lastWhere(function(p) return p.meowyVideo == "same" end) ~= nil
		and lastWhere(function(p) return p.meowyButton == "video_apply" end) == nil, true)
	check("video: looking changes nothing", #w.consoleRuns, 0)
	-- Look at Performance.
	choice:SetValue("performance")
	local changes = lastWhere(function(p) return p.meowyVideo == "changes" end)
	local text = {}
	for _, r in ipairs(changes and changes.rows or {}) do text[#text + 1] = r[1] .. ": " .. r[2] end
	check("video: what Performance would change, in words", table.concat(text, " | "),
		"Anti-aliasing: 8x  to  off | Texture filtering: 16x anisotropic  to  trilinear | Texture detail: very high  to  medium | "
		.. "Model detail: high  to  medium | Shadows: detailed  to  simple | HDR: full  to  off | Reflections on surfaces: on  to  off | "
		.. "Colour correction: on  to  off | Motion blur: on  to  off")
	check("video: still nothing changed", #w.consoleRuns, 0)
	local backupsBefore = w.backups or 0
	check("video: Apply", w.click("Apply Performance"), true)
	w.run(2)
	local runs = table.concat(w.consoleRuns, "|")
	check("video: the settings as they were are saved and copied first", (runs:find("host_writeconfig", 1, true) or 1e9) < (runs:find("mat_antialias 0", 1, true) or 0)
		and (w.backups or 0) > backupsBefore, true)
	check("video: every change goes through the console", runs:find("mat_picmip 1", 1, true) ~= nil and runs:find("mat_motion_blur_enabled 0", 1, true) ~= nil
		and runs:find("r_waterforceexpensive", 1, true) == nil, true)
	check("video: and the game saves again", select(2, runs:gsub("host_writeconfig", "")), 2)
	check("video: it says what happened", (lastWhere(function(p) return p.meowyVideo == "note" end) or {}).text,
		"Performance applied: 9 settings changed. The settings you had are the newest copy under Settings guard on General.")

	-- On a server: shown, never applied.
	w = world({ settings = ON, menu = true })
	w.cvars.mat_antialias = "8"
	w.consoleRuns = {}
	w.run(3)
	w.inGame = true
	w.concommands.meowy_settings()
	w.click("Video")
	lastWhere(function(p) return p.meowyChoice == "video_preset" end):SetValue("performance")
	check("video: on a server it says to leave first, with no Apply", lastWhere(function(p) return p.meowyVideo == "wait" end) ~= nil
		and lastWhere(function(p) return p.meowyButton == "video_apply" end) == nil, true)
	check("video: nothing run", #w.consoleRuns, 0)
	w = saved
end
-- Meowy settings: the search box, and the settings as text (copy, paste).
do
	local saved = w
	w = world({ settings = ON, menu = true })
	w.run(1)
	w.concommands.meowy_settings()
	local box = find(function(p) return p.meowySearch end)
	check("settings search: a box in the header", box ~= nil, true)
	local typed = ""
	box.GetValue = function() return typed end
	box.SetText = function(_, v) typed = v end
	local function lastWhere(pred)
		local found
		for _, p in ipairs(w.panels) do if pred(p) then found = p end end
		return found
	end
	local panelsBefore = #w.panels
	typed = "discord"
	box.OnChange(box)
	local hits = {}
	for i = panelsBefore + 1, #w.panels do
		local p = w.panels[i]
		if p.meowyToggle and not p.removed then hits[#hits + 1] = p.meowyToggle end
	end
	table.sort(hits)
	check("settings search: the switches that say it, from any tab", table.concat(hits, ","), "discord,discord_anywhere")
	local others = 0
	for i = panelsBefore + 1, #w.panels do
		local p = w.panels[i]
		if (p.meowyToggle or p.meowyChoice) and p.removed then others = others + 1 end
	end
	check("settings search: the rest aren't left behind", others > 5, true)
	typed = "zzzz nothing says this"
	box.OnChange(box)
	check("settings search: nothing found says so", lastWhere(function(p) return p.meowySearchEmpty end) ~= nil, true)
	check("settings search: a tab ends it", w.click("Privacy") and typed, "")
	panelsBefore = #w.panels
	typed = "   "
	box.OnChange(box)
	check("settings search: an empty box searches nothing", #w.panels, panelsBefore)

	-- The settings as text.
	w.env.meowy.SettingsList = function()
		return { { name = "meowy_updates", value = "1" }, { name = "meowy_discord", value = w.convars.meowy_discord or "1" },
			{ name = "meowy_menu_version", value = "2" } }
	end
	w.click("General")
	check("settings text: copied", w.click("Copy all settings") and (w.clipboard or ""):sub(1, 17), "meowy-settings 1\n")
	check("settings text: with a setting's line", (w.clipboard or ""):find("\nmeowy_discord=1\n", 1, true) ~= nil, true)
	check("settings text: the internal one left out", (w.clipboard or ""):find("meowy_menu_version", 1, true), nil)
	check("settings text: says it was copied", lastWhere(function(p) return p.meowyTransfer == "note" end).text:sub(1, 7), "Copied.")
	check("settings text: no box until asked", lastWhere(function(p) return p.meowyPaste end), nil)
	w.click("Paste settings")
	local paste = lastWhere(function(p) return p.meowyPaste end)
	check("settings text: a box to paste into", paste ~= nil, true)
	paste.GetValue = function() return "something else entirely" end
	w.click("Use these settings")
	w.run(0.2)
	check("settings text: not a copy, nothing changes", lastWhere(function(p) return p.meowyTransfer == "note" end).text, "That isn't a copy of Meowy settings.")
	check("settings text: discord still on", w.convars.meowy_discord, "1")
	paste = lastWhere(function(p) return p.meowyPaste end)
	paste.GetValue = function() return "meowy-settings 1\nmeowy_discord=0\nmeowy_made_up=7\n" end
	w.click("Use these settings")
	w.run(0.2)
	local nav = lastWhere(function(p) return p.meowyNav end)
	local built = #w.panels
	nav.Think(nav)
	check("settings text: the page is built again a frame later, once", #w.panels > built, true)
	built = #w.panels
	nav.Think(nav)
	check("settings text: and then left alone", #w.panels, built)
	check("settings text: a pasted copy is used", w.convars.meowy_discord, "0")
	check("settings text: and it says what happened", lastWhere(function(p) return p.meowyTransfer == "note" end).text, "1 setting changed. 1 line wasn't a setting of this version.")
	w = saved
end
-- Player-count history: the whole body fetched once, the picked server's counts to the page.
do
	local ww = world({ settings = ON, menu = true, convars = PAGE_ON, joinServer = true })
	local fetches, result = 0, nil
	ww.env.meowy.ServerIndexFetch = function() return false end
	ww.env.meowy.ServerIndexTake = function() end
	ww.env.meowy.ServerHistoryFetch = function() fetches = fetches + 1 return true end
	ww.env.meowy.ServerHistoryTake = function() local r = result result = nil if r then return r[1], r[2] end end
	ww.run(1)
	check("history: nothing asked before Find servers opens", fetches, 0)
	ww.post("browse")
	ww.sq = { { address = "1.2.3.4:27015", name = "A server", map = "rp_x", tags = "", desc = "DarkRP", players = 4, max = 64, bots = 0, ping = 30, pass = false } }
	ww.sqDone = true
	ww.run(2)
	check("history: nothing asked until a server is picked", fetches, 0)
	local function sentHistory()
		local last
		for _, js in ipairs(ww.browseCalls or {}) do if js:find("MeowyBrowse.history(", 1, true) then last = js end end
		return last
	end
	ww.post("browse_select", 1)
	ww.run(1)
	check("history: asked once one is", fetches, 1)
	check("history: nothing sent before it arrives", sentHistory(), nil)
	result = { "ok", "meowy-history 1 1795000000 3600 48\n1.2.3.4:27015 " .. string.rep("00", 46) .. "0aff\n" }
	ww.run(1)
	local js = sentHistory() or ""
	check("history: the picked server's counts go to the page", js:find('MeowyBrowse.history("1.2.3.4:27015", 1795000000, [0,', 1, true) ~= nil and js:find(",10,255]", 1, true) ~= nil, true)
	ww.run(60)
	check("history: not fetched again within the half hour", fetches, 1)
end
-- The game's web browser: asked of our page once, kept for the doctor's report.
do
	local ww = world({ settings = ON, menu = true, convars = PAGE_ON })
	local asked = 0
	local real = ww.env.pnlMainMenu.Call
	ww.env.pnlMainMenu.Call = function(self, js) if js:find("meowy.post('cef'", 1, true) then asked = asked + 1 end return real(self, js) end
	ww.run(3)
	check("browser: the page is asked once", asked, 1)
	check("browser: nothing known before it answers", ww.env.MeowyClientPackCef(), nil)
	ww.post("cef", 137 * 2 + 1)
	local chrome, h264 = ww.env.MeowyClientPackCef()
	check("browser: GModPatchTool's Chromium, playing H.264", tostring(chrome) .. " " .. tostring(h264), "137 true")
	ww.post("cef", 86 * 2)
	chrome, h264 = ww.env.MeowyClientPackCef()
	check("browser: the game's own", tostring(chrome) .. " " .. tostring(h264), "86 false")
	ww.post("cef", -5)
	ww.post("cef", "x")
	check("browser: nonsense changes nothing", (ww.env.MeowyClientPackCef()), 86)
	ww.concommands.meowy_doctor()
	check("browser: in the doctor's report", (ww.printed or ""):find("Web browser: Chromium 86, as Garry's Mod ships it", 1, true) ~= nil, true)
end
-- Colour-blind-safe colours: a class on the page, on and off, and again on a new page.
do
	local function classCalls(ww)
		local out = {}
		for _, js in ipairs(ww.pageCallsAll or {}) do
			local how = js:match("classList%.(%a+)%('meowy%-cb'%)")
			if how then out[#out + 1] = how end
		end
		return table.concat(out, ",")
	end
	local ww = world({ settings = ON, menu = true })
	local real = ww.env.pnlMainMenu.Call
	ww.env.pnlMainMenu.Call = function(self, js) ww.pageCallsAll = ww.pageCallsAll or {} ww.pageCallsAll[#ww.pageCallsAll + 1] = js return real(self, js) end
	ww.run(2)
	check("colours: off by default, the page isn't touched", classCalls(ww), "")
	ww.env.RunConsoleCommand("meowy_menu_colourblind", "1")
	ww.run(2)
	check("colours: on, the page gets the class", classCalls(ww), "add")
	ww.run(3)
	check("colours: said once", classCalls(ww), "add")
	ww.env.RunConsoleCommand("meowy_menu_colourblind", "0")
	ww.run(2)
	check("colours: off again, the class goes", classCalls(ww), "add,remove")
	ww.concommands.meowy_settings()
	local saved = w
	w = ww
	check("colours: a switch in settings", find(function(p) return p.meowyToggle == "menu_colourblind" end) ~= nil, true)
	w = saved
end
-- Steam's recording timeline: the menu, a join and playing, told once each.
do
	local ww = world({ settings = ON, menu = true })
	ww.run(2)
	check("timeline: the main menu", table.concat(ww.timeline or {}, ","), "menus")
	ww.state, ww.otherNow, ww.inGame, ww.loading = "other", "9.9.9.9:27015", false, true
	ww.run(2)
	check("timeline: a join is loading", table.concat(ww.timeline, ","), "menus,loading")
	ww.inGame, ww.loading = true, false
	ww.run(3)
	check("timeline: then playing, on any server, said once", table.concat(ww.timeline, ","), "menus,loading,playing")
	ww.state, ww.inGame = "none", false
	ww.run(2)
	check("timeline: back at the menu", table.concat(ww.timeline, ","), "menus,loading,playing,menus")
end
-- Discord status on other servers: nothing unless the player turned it on.
do
	local function other(convars)
		local ww = world({ settings = ON, menu = true, convars = convars })
		ww.run(1)
		ww.env.serverlist = { PingServer = function(a, cb) ww.dPing = { a, cb } end, IsServerFavorite = function() return false end }
		ww.state, ww.otherNow, ww.inGame, ww.loading, ww.connected = "other", "9.9.9.9:27015", true, false, 120
		ww.run(2)
		return ww
	end
	local ww = other(nil)
	check("discord anywhere: off by default, nothing shown", ww.anywhere, nil)
	check("discord anywhere: off by default, the server isn't asked for it", ww.dPing, nil)
	ww = other({ meowy_discord_anywhere = "1", meowy_discord = "0" })
	check("discord anywhere: Discord status off rules", ww.anywhere, nil)
	ww = other({ meowy_discord_anywhere = "1" })
	local first = ww.anywhere and ww.anywhere[1]
	check("discord anywhere: on, a status at once", type(first) == "table" and first.details ~= nil, true)
	check("discord anywhere: since you joined", first and math.abs((first.start or 0) - (ww.osTime - 120)) <= 3, true)
	check("discord anywhere: the server is asked", ww.dPing and ww.dPing[1], "9.9.9.9:27015")
	ww.dPing[2](30, "Big RP", "DarkRP", "rp_x", 12, 64, 0, false)
	ww.run(1)
	local last = ww.anywhere[#ww.anywhere]
	check("discord anywhere: its name, map and players", last.details .. "|" .. tostring(last.state), "Big RP|rp_x \194\183 12 of 64 players")
	check("discord anywhere: no address, no buttons", last.buttons == nil and not tostring(last.details .. (last.state or "")):find("9.9.9.9", 1, true), true)
	local n = #ww.anywhere
	ww.run(5)
	check("discord anywhere: not sent again unchanged", #ww.anywhere, n)
	check("discord anywhere: a status command", type(ww.concommands.meowy_discord_status), "function")
	check("discord anywhere: ... that runs", pcall(ww.concommands.meowy_discord_status), true)
	ww.state, ww.inGame = "none", false
	ww.run(1)
	check("discord anywhere: cleared on leaving", ww.anywhere[#ww.anywhere], false)
	n = #ww.anywhere
	ww.state, ww.inGame = "ours", true
	ww.run(2)
	check("discord anywhere: never on Meowy Network", #ww.anywhere, n)
	ww = other({ meowy_discord_anywhere = "1" })
	ww.otherNow = "192.168.1.5:27015"
	n = #ww.anywhere
	ww.run(1)
	check("discord anywhere: a LAN server ends it", ww.anywhere[#ww.anywhere], false)
	-- A server the player granted "discord" shows its own status: ours stands back, and doesn't clear theirs.
	ww = other({ meowy_discord_anywhere = "1" })
	n = #ww.anywhere
	ww.discordByServer = true
	ww.dPing[2](40, "Big RP", "DarkRP", "rp_y", 30, 64, 0)
	ww.run(120)
	check("discord anywhere: hands off while the server shows its own", #ww.anywhere, n)
	ww.discordByServer = false
	ww.run(2)
	check("discord anywhere: ours again once it stops", #ww.anywhere > n and type(ww.anywhere[#ww.anywhere]), "table")
end
-- The menu's text size (meowy_menu_scale): a zoom on the page, on or off.
local function zoomJS(w)
	local z
	for _, js in ipairs(w.zoomCalls or {}) do z = js:match("style%.zoom = '([%d%.]+)'") end
	return z
end
w = world({ settings = ON, menu = true })
w.run(4)
check("zoom: auto at 1080p, nothing sent", zoomJS(w), nil)
w = world({ settings = ON, menu = true })
w.env.ScrH = function() return 1440 end
w.run(1)
check("zoom: auto at 1440p", zoomJS(w), "1.33")
local zc = #w.zoomCalls
w.run(4)
check("zoom: not sent again while it's the same", #w.zoomCalls, zc)
w.env.pnlMainMenu.HTML:OnDocumentReady("asset://garrysmod/html/menu.html")
w.run(0.5)
check("zoom: sent again when the page reloads (a language change)", #w.zoomCalls, zc + 1)
zc = #w.zoomCalls
w.env.ScrH = function() return 2160 end
w.play(2)
check("zoom: never sent in game", #w.zoomCalls, zc)
w.cut()
w.run(1)
check("zoom: back at the menu, the new size", zoomJS(w), "2.00")
w = world({ settings = ON, menu = true, convars = { meowy_menu_scale = "150" } })
w.run(1)
check("zoom: a chosen size", zoomJS(w), "1.50")
w.concommands.meowy_settings()
local sc = find(function(p) return p.meowyChoice == "menu_scale" end)
check("zoom: a choice in settings, showing the size", sc and sc.value, "150")
check("zoom: six choices", sc and #sc.options, 6)
check("zoom: settings window paints", w.paintAll(), "")
-- Which segment a click lands on: 600 wide, 18 padding, 6 segments of 94.
if sc then
	sc:Fit(600)
	check("zoom: a click on the 4th segment is 150%", sc.options[sc:SegmentAt(18 + 94 * 3 + 10, sc.segY + 5)][2], "150")
	check("zoom: a click on the first is Auto", sc.options[sc:SegmentAt(20, sc.segY + 5)][2], "0")
	check("zoom: a click on the text above picks nothing", sc:SegmentAt(300, sc.segY - 5), nil)
	check("zoom: a click in the padding picks nothing", sc:SegmentAt(5, sc.segY + 5), nil)
end
if sc then sc:SetValue("100") end
w.run(1)
check("zoom: chosen through the console", w.convars.meowy_menu_scale, "100")
check("zoom: back to 1", zoomJS(w), "1.00")
local n2 = #w.zoomCalls
w.run(5)
check("zoom: 1 isn't sent again and again", #w.zoomCalls, n2)

-- Join pre-warm: recorded at every join; warmed for the Continue server after
-- a few seconds at the menu, or for a row the pointer rests on.
w = world({ settings = ON, menu = true })
w.lists = LISTS
w.recorded = { [OURS] = true, ["2.2.2.2:27015"] = true }
w.state, w.address, w.loading = "ours", OURS, true
w.run(2)
check("prewarm: a join starts recording (and stops any warming)", w.pwBegins, 1)
w.play(3)
check("prewarm: in game, the list is kept once", w.pwEnds, 1)
w.run(3)
check("prewarm: not kept again", w.pwEnds, 1)
check("prewarm: nothing warmed in game", w.pwStarts, nil)
w.cut()
w.last = { OURS, "Meowy", w.osTime }
w.run(2)
check("prewarm: not at once at the menu", w.pwStarts, nil)
w.run(3)
check("prewarm: the Continue server after a few seconds", w.pwStarts and w.pwStarts[1], OURS)
w.run(10)
check("prewarm: once per visit", #w.pwStarts, 1)
w.env.MeowyClientPackHomeIntent(3)   -- row 3: the busiest favourite, 2.2.2.2
check("prewarm: a row the pointer rests on", w.pwStarts[2], "2.2.2.2:27015")
w.run(5)
check("prewarm: the Continue server doesn't take it back", #w.pwStarts, 2)
w.env.MeowyClientPackHomeIntent(4)   -- 1.1.1.1: never recorded
w.env.MeowyClientPackHomeIntent(99)
w.env.MeowyClientPackHomeIntent("x")
check("prewarm: not recorded, unknown or junk rows warm nothing", #w.pwStarts, 2)
check("prewarm: logged", (w.logs or ""):find("prewarm: warming 2.2.2.2:27015 (pointer on its row)", 1, true) ~= nil, true)
-- A join that never gets in keeps nothing.
w.loading = true
w.run(1)
w.loading = false
w.run(1)
check("prewarm: a join that didn't get in stops recording (nothing kept: no server)", w.pwBegins == 2 and w.pwEnds == 2, true)
w.run(2)
check("prewarm: and only once", w.pwEnds, 2)
-- Both pre-warm switches off (or Meowy Network's policy turning them off): no
-- read hook, no list of the join's files.
w = world({ settings = ON, menu = true, convars = { meowy_prewarm = "0", meowy_prewarm_workshop = "0" } })
w.state, w.address, w.loading = "ours", OURS, true
w.run(1)
w.loading, w.inGame = false, true
w.run(1)
w.cut()
w.run(1)
check("prewarm off: nothing hooked or recorded", (w.pwBegins or 0) + (w.pwEnds or 0), 0)
-- The join priority guard: full speed and fps_max_nofocus lifted while a join
-- loads, both put back in game or when the join ends; a value left by a join
-- cut short is put back at the next start.
w = world({ settings = ON, menu = true })
w.cvars.fps_max_nofocus, w.cvars.fps_max = "20", "300"
w.state, w.address, w.loading = "ours", OURS, true
w.consoleRuns = {}
w.run(1)
check("join boost: on while loading, the old cap kept", tostring(w.boost) .. " " .. tostring(w.held and w.held.fps_max_nofocus), "true 20")
check("join boost: fps_max_nofocus lifted to fps_max", table.concat(w.consoleRuns, "|"):find("fps_max_nofocus 300", 1, true) ~= nil, true)
w.play(3)
check("join boost: off in game", w.boost, false)
check("join boost: fps_max_nofocus put back", w.consoleRuns[#w.consoleRuns], "fps_max_nofocus 20")
check("join boost: no longer kept once put back", w.held.fps_max_nofocus, nil)
w.cut()
w.cvars.fps_max_nofocus = "0"
w.loading = true
w.consoleRuns = {}
w.run(1)
check("join boost: no cap to lift (0), nothing set", w.boost == true and #w.consoleRuns == 0 and w.held.fps_max_nofocus == nil, true)
w.loading = false
w.run(1)
check("join boost: a join that didn't get in turns it off", w.boost, false)
w = world({ settings = ON, menu = true, held = { fps_max_nofocus = "20", fps_max_menu = "60" } })
local startRuns = table.concat(w.consoleRuns or {}, "|")
check("held convars: a value left by a cut-short join put back at start", startRuns:find("fps_max_nofocus 20", 1, true) ~= nil, true)
check("held convars: a menu cap left by a quit put back at start", startRuns:find("fps_max_menu 60", 1, true) ~= nil, true)
check("held convars: still kept until config.cfg has run", w.held.fps_max_menu, "60")
w.cvars.fps_max_nofocus, w.cvars.fps_max_menu = "20", "60"   -- the put-back ran
w.consoleRuns = {}
w.run(4)
w.cvars.fps_max_menu = "15"   -- config.cfg, saved with the pack's cap, runs after it
w.run(1.5)
local againRuns = #w.consoleRuns
check("held convars: put back again after config.cfg", againRuns >= 1 and (table.concat(w.consoleRuns, "|"):gsub("fps_max_menu 60", "")):gsub("|", "") == "", true)
check("held convars: said why", (w.logs or ""):find("fps_max_menu was 15 again", 1, true) ~= nil, true)
w.cvars.fps_max_menu = "60"
w.run(30)
check("held convars: released once they held", next(w.held), nil)
check("held convars: nothing more run once it held", #w.consoleRuns, againRuns)
-- One that never reads right (the game keeps another value): the record stays for the next start.
w = world({ settings = ON, menu = true, held = { fps_max_nofocus = "20" } })
w.cvars.fps_max_nofocus = "300"
w.run(32)
check("held convars: not released while it reads otherwise", w.held.fps_max_nofocus, "20")
-- 1.7.0 left fps_max_menu at the menu cap with nothing held: put back to the
-- default, once, where 1.7.0 ran (it made copies of config.cfg before this start).
local RAN_170 = { { name = "config-20261107-120000.cfg", when = "2026-11-07 12:00:00", size = 100 } }
w = world({ settings = ON, menu = true, backupList = RAN_170 })
w.cvars.fps_max_menu, w.cvars.fps_max_nofocus = "15", "20"
w.run(32)
check("menu cap repair: the game's default", table.concat(w.consoleRuns or {}, "|"):find("fps_max_menu 60", 1, true) ~= nil, true)
check("menu cap repair: noted as done", (w.menuFiles.repairs or ""):find("fps_max_menu_cap", 1, true) ~= nil, true)
local repairFiles = w.menuFiles
w = world({ settings = ON, menu = true, menuFiles = repairFiles, backupList = RAN_170 })
w.cvars.fps_max_menu, w.cvars.fps_max_nofocus = "15", "20"
w.run(32)
check("menu cap repair: only once (a 15 chosen since stays)", table.concat(w.consoleRuns or {}, "|"):find("fps_max_menu", 1, true), nil)
-- A fresh install (no copies from before this start): a 15 is the player's own.
w = world({ settings = ON, menu = true })
w.cvars.fps_max_menu, w.cvars.fps_max_nofocus = "15", "20"
w.run(32)
check("menu cap repair: not on a fresh install", table.concat(w.consoleRuns or {}, "|"):find("fps_max_menu", 1, true), nil)
check("menu cap repair: and never later", (w.menuFiles.repairs or ""):find("fps_max_menu_cap", 1, true) ~= nil, true)
w = world({ settings = ON, menu = true, backupList = RAN_170 })
w.cvars.fps_max_menu, w.cvars.fps_max_nofocus = "120", "20"
w.run(32)
check("menu cap repair: any other value is left alone", table.concat(w.consoleRuns or {}, "|"):find("fps_max_menu", 1, true), nil)
w = world({ settings = ON, menu = true, convars = { meowy_join_boost = "0" } })
w.cvars.fps_max_nofocus, w.cvars.fps_max = "20", "300"
w.state, w.address, w.loading = "ours", OURS, true
w.run(1)
check("join boost: off by the setting", w.boost, nil)
-- Idle savings: the loading screen's page loaded a few seconds after start-up
-- and kept while the menu has focus (or lost it under two minutes ago);
-- unloaded in game and at a menu left in the background. A menu in the
-- background held to 15 fps when fps_max_nofocus is 0, put back on focus or a join.
-- Our server's page is only loaded ahead once you've joined it.
w = world({ settings = ON, menu = true, engineConVars = true })
w.cvars.meowy_loadingscreen, w.cvars.fps_max_nofocus, w.cvars.fps_max_menu = "1", "0", "60"
w.run(6)
check("idle: never joined our server: its page isn't loaded ahead", w.web, false)
w = world({ settings = ON, menu = true, engineConVars = true })
w.recorded = { [OURS] = true }
w.cvars.meowy_loadingscreen, w.cvars.fps_max_nofocus, w.cvars.fps_max_menu = "1", "0", "60"
w.run(1)
check("idle: page not loaded during start-up", w.web, false)
w.run(5)
check("idle: page loaded a few seconds after start-up", w.web, true)
w.focus = false
w.consoleRuns = {}
w.run(1)
check("idle: menu in the background held to 15 fps", table.concat(w.consoleRuns, "|"):find("fps_max_menu 15", 1, true) ~= nil, true)
check("idle: the menu's own frame rate kept", w.held and w.held.fps_max_menu, "60")
w.run(60)
check("idle: page still loaded a minute later", w.web, true)
w.run(70)
check("idle: page unloaded after two minutes in the background", w.web, false)
w.focus = true
w.consoleRuns = {}
w.run(1)
check("idle: focus puts the menu's frame rate back", table.concat(w.consoleRuns, "|"):find("fps_max_menu 60", 1, true) ~= nil, true)
check("idle: and no longer keeps it", w.held.fps_max_menu, nil)
check("idle: focus loads the page again", w.web, true)
-- A join from the background: the cap put back as it starts; the page left to the join.
w.focus = false
w.run(1)
w.consoleRuns = {}
w.state, w.address, w.loading = "ours", OURS, true
w.run(1)
check("idle: a join puts the menu's frame rate back", table.concat(w.consoleRuns, "|"):find("fps_max_menu 60", 1, true) ~= nil, true)
local webCalls = w.webCalls
w.run(2)
check("idle: the page left alone while a join loads", w.webCalls, webCalls)
w.play(3)
check("idle: page unloaded in game", w.web, false)
w.cut()
w.focus = true
w.run(1)
check("idle: back at the menu, page loaded again", w.web, true)
-- fps_max_nofocus caps the background itself: the menu's left alone.
w.cvars.fps_max_nofocus = "20"
w.focus = false
w.consoleRuns = {}
w.run(2)
check("idle: fps_max_nofocus set, no menu cap", table.concat(w.consoleRuns, "|"):find("fps_max_menu", 1, true), nil)
-- Off: the page loaded for the whole session, nothing capped.
w = world({ settings = ON, menu = true, engineConVars = true, convars = { meowy_idle_savings = "0" } })
w.recorded = { [OURS] = true }
w.cvars.meowy_loadingscreen, w.cvars.fps_max_nofocus, w.cvars.fps_max_menu = "1", "0", "60"
w.focus = false
w.run(1)
check("idle off: page loaded at once", w.web, true)
w.play(3)
check("idle off: kept loaded in game", w.web, true)
check("idle off: nothing capped", (w.held or {}).fps_max_menu, nil)
-- The loading screen off: the page never loaded.
w = world({ settings = ON, menu = true, engineConVars = true })
w.cvars.meowy_loadingscreen = "0"
w.run(10)
check("idle: loading screen off, page never loaded", w.web, false)
-- Off: nothing warmed; the toggle cancels.
w = world({ settings = ON, menu = true, convars = { meowy_prewarm = "0" } })
w.recorded = { [OURS] = true }
w.last = { OURS, "Meowy", w.osTime }
w.run(6)
check("prewarm off: nothing warmed", w.pwStarts, nil)
w.concommands.meowy_settings()
local pt = find(function(p) return p.meowyToggle == "prewarm" end)
check("prewarm: a toggle in settings, off", pt ~= nil and pt.on, false)
if pt then pt:SetOn(true) end
check("prewarm: turned on through the console", w.convars.meowy_prewarm, "1")
if pt then pt:SetOn(false) end
check("prewarm: turning it off stops any warming", w.pwCancels, 1)
w.concommands.meowy_prewarm_status()
check("prewarm: status command", (w.logs or ""):find("prewarm: idle", 1, true) ~= nil, true)
check("prewarm: Workshop items not asked for when there are none", #w.ugc, 0)

-- Workshop items: of the server's last join's items, only those that need it
-- go to Steam's download, one at a time, at the same moments.
local IDS = { "101", "102", "103", "104", "105", "106" }
local function wsWorld(opts2)
	local ww = world(opts2 or { settings = ON, menu = true })
	ww.lists = LISTS
	ww.recorded = { [OURS] = true, ["2.2.2.2:27015"] = true }
	ww.workshop = { [OURS] = IDS, ["2.2.2.2:27015"] = IDS }
	ww.wsState = {
		["102"] = { false, false, false, false, 0 },            -- not installed
		["103"] = { true, true, false, false, 1600000000 },     -- Steam knows of an update
		["104"] = { true, false, false, true, 1600000000 },     -- legacy, its unpacked copy gone
		["106"] = false,                                        -- Steam can't say
	}
	ww.missing = { ["cache/workshop/104.gma"] = true }
	ww.published = { ["105"] = 1600003600 }   -- 105 republished an hour later; 101 the same, rounded up 64 s
	ww.last = { OURS, "Meowy", ww.osTime }
	return ww
end
w = wsWorld()
w.run(2)
check("workshop: nothing asked before the Continue moment", #w.ugc + #w.infos, 0)
w.run(2)
check("workshop: every item Steam can say about is looked up first", #w.infos, 5)
check("workshop: nothing downloaded before the check is done", #w.ugc, 0)
check("workshop: the game's own files looked in", w.existsAsked, "MOD")
check("workshop: files warmed as well", w.pwStarts and w.pwStarts[1], OURS)
w.answerInfos()
check("workshop: one download at a time", #w.ugc, 1)
check("workshop: the first that needs it", w.ugc[1] and w.ugc[1].id, "102")
w.answer()
check("workshop: an answer starts the next", w.ugc[1] and w.ugc[1].id, "103")
w.answer()
check("workshop: a legacy item without its unpacked copy", w.ugc[1] and w.ugc[1].id, "104")
w.answer(1, false)   -- Steam couldn't get it
check("workshop: a newer Workshop version is fetched", w.ugc[1] and w.ugc[1].id, "105")
w.answer()
check("workshop: up-to-date and unknown items left alone", #w.ugc, 0)
check("workshop: logged",
	(w.logs or ""):find("checked " .. OURS .. ": 6 Workshop items, 4 needed an update, download or unpack (0 MB), 3 done, 1 failed", 1, true) ~= nil, true)
w.concommands.meowy_prewarm_status()
check("workshop: in the status command", (w.logs or ""):find("prewarm workshop: checked " .. OURS, 1, true) ~= nil, true)
w.run(10)
check("workshop: once per visit", #w.ugc + #w.infos, 0)
-- A join stops it asking; what's in flight is left to Steam (and the join).
w.env.MeowyClientPackHomeIntent(3)   -- 2.2.2.2
w.answerInfos()
check("workshop: a row the pointer rests on", w.ugc[1] and w.ugc[1].id, "102")
w.loading = true
w.run(1)
w.answer()
w.answerInfos()
check("workshop: no new asks once a join starts", #w.ugc, 0)
check("workshop: logged as stopped", (w.logs or ""):find("stopped preparing 2.2.2.2:27015: 6 Workshop items, 4 needed", 1, true) ~= nil, true)
-- Steam never answers the version checks: what's known goes on after 20 s.
w = wsWorld()
w.wsState = {}   -- all installed and current, as Steam sees them
w.run(10)
check("workshop: only version checks pending", #w.ugc == 0 and #w.infos, 6)
w.run(25)
check("workshop: unanswered checks given up", (w.logs or ""):find("checked " .. OURS .. ": 6 Workshop items, 0 needed", 1, true) ~= nil, true)
w.answerInfos()
check("workshop: late answers ignored", #w.ugc, 0)
-- A download Steam never finishes (no bytes either): given up after two minutes.
w = wsWorld()
w.run(6)
w.answerInfos()
check("workshop: downloading", #w.ugc, 1)
w.run(125)
check("workshop: a stuck download given up", (w.logs or ""):find("stopped preparing " .. OURS, 1, true) ~= nil, true)
w.answer()
check("workshop: its late answer starts nothing", #w.ugc, 0)
-- Its own switch: off asks nothing, while the files are still warmed.
w = wsWorld({ settings = ON, menu = true, convars = { meowy_prewarm_workshop = "0" } })
w.run(6)
check("workshop off: nothing asked", #w.ugc + #w.infos, 0)
check("workshop off: files still warmed", w.pwStarts and w.pwStarts[1], OURS)
w.concommands.meowy_settings()
local wt = find(function(p) return p.meowyToggle == "prewarm_workshop" end)
check("workshop: a toggle in settings, off", wt ~= nil and wt.on, false)
if wt then wt:SetOn(true) end
check("workshop: turned on through the console", w.convars.meowy_prewarm_workshop, "1")
-- With file warming off, the Workshop check still runs.
w = wsWorld({ settings = ON, menu = true, convars = { meowy_prewarm = "0" } })
w.run(6)
w.answerInfos()
check("files off: Workshop items still checked", #w.ugc, 1)

-- The content platform: a server's advert (its meowy_content rule) says what
-- its join will ask for, so a server never joined here can be prepared too.
local MB, GB = 1048576, 1024 * 1048576
local function contentWorld(sizes, neverJoinedOurs)
	local ww = world({ settings = ON, menu = true, adverts = { ["1.1.1.1:27015"] = "1;ws=301,302,303", [OURS] = "1;ws=401,402" } })
	if not neverJoinedOurs then ww.recorded = { [OURS] = true } end
	ww.lists = LISTS
	ww.wsState = {}
	for _, id in ipairs({ "301", "302", "401", "402" }) do ww.wsState[id] = { false, false, false, false, 0 } end
	ww.sizes = sizes or { ["301"] = 300 * MB, ["302"] = 200 * MB, ["401"] = GB, ["402"] = GB / 2 }
	return ww
end
-- Our own server is no exception: never joined, nothing is asked of it and
-- nothing of it is downloaded.
w = contentWorld(nil, true)
w.run(6)
w.answerInfos()
check("content: ours, never joined here: its advert isn't asked", w.advertAsked, nil)
check("content: ours, never joined here: nothing downloaded", #w.ugc, 0)
w = contentWorld()
w.run(2)
check("content: nothing asked at once", w.advertAsked, nil)
w.run(2)
check("content: our server's advert asked a few seconds into the menu", w.advertAsked and w.advertAsked[1], OURS)
w.run(0.5)
w.answerInfos()
check("content: ours, joined before, prepared without asking", w.ugc[1] and w.ugc[1].id, "401")
w.progress = { ["401"] = 512 * MB }
w.run(1)
check("content: our row shows how far", (homeData(w) or ""):find('"prep":"Getting ready \194\183 512 MB of 1.5 GB"', 1, true) ~= nil, true)
w.answer()
check("content: then the next", w.ugc[1] and w.ugc[1].id, "402")
w.answer()
w.run(1)
check("content: our row says it's ready", (homeData(w) or ""):find('"prep":"Ready \194\183 content downloaded"', 1, true) ~= nil, true)
check("content: logged", (w.logs or ""):find("checked " .. OURS .. ": 2 Workshop items, 2 needed an update, download or unpack (1.5 GB), 2 done, 0 failed", 1, true) ~= nil, true)
-- A favourite never joined: its advert is read when the pointer rests on its
-- row; nothing downloads until "Get ready" is clicked.
w.env.MeowyClientPackHomeIntent(4)   -- 1.1.1.1
check("content: a favourite's advert asked", w.advertAsked[2], "1.1.1.1:27015")
w.run(0.5)
w.answerInfos()
w.run(1)
check("content: never joined: nothing downloaded", #w.ugc, 0)
local hd = homeData(w) or ""
check("content: its row has the button, with the size", hd:find('"prep":"Get ready \194\183 500 MB","prepAsk":true', 1, true) ~= nil, true)
check("content: logged as waiting", (w.logs or ""):find("1.1.1.1:27015 needs 2 of 3 Workshop items (500 MB): waiting for Get ready", 1, true) ~= nil, true)
w.env.MeowyClientPackHomePrepare(4)
check("content: the click downloads it", w.ugc[1] and w.ugc[1].id, "301")
w.run(1)
check("content: and the row shows how far", (homeData(w) or ""):find('"prep":"Getting ready \194\183 0 MB of 500 MB"', 1, true) ~= nil, true)
w.env.MeowyClientPackHomePrepare(99)
w.env.MeowyClientPackHomePrepare("x")
check("content: unknown or junk rows prepare nothing", #w.ugc, 1)
-- A join stops it asking.
w.loading = true
w.run(1)
w.answer()
check("content: nothing new once a join starts", #w.ugc, 0)
-- Over 4 GB waits for the click, even ours.
w = contentWorld({ ["401"] = 4 * GB, ["402"] = GB })
w.run(4.5)
w.answerInfos()
w.run(1)
check("content: ours over 4 GB waits", #w.ugc, 0)
check("content: ours over 4 GB has the button", (homeData(w) or ""):find('"prep":"Get ready \194\183 5.0 GB","prepAsk":true', 1, true) ~= nil, true)
w.concommands.meowy_content_get_ready(nil, nil, {}, OURS)
check("content: the console command is a click", w.ugc[1] and w.ugc[1].id, "401")
-- A bad advert: what the last join learned still counts; nothing else.
w = world({ settings = ON, menu = true, adverts = { [OURS] = "2;ws=999" } })
w.recorded = { [OURS] = true }
w.lists = LISTS
w.run(4.5)
check("content: an unusable advert logged", (w.logs or ""):find(OURS .. "'s advert isn't usable (not version 1)", 1, true) ~= nil, true)
check("content: nothing asked of Steam for it", #w.ugc + #w.infos, 0)
-- Shared Workshop lists: a server with no advert and no join record here gets
-- the players' list (only with the index allowed), and always waits for Get
-- ready. Sharing after a server is off unless turned on, never has the
-- player's own addons, and goes once per server.
do
	local sw = world({ settings = ON, menu = true, adverts = { ["9.9.9.9:27015"] = "1;ws=1" } })
	sw.lists = LISTS
	sw.addons = { { wsid = "801", title = "Mine" } }
	local m = sw.env.meowy
	local asked, sent = {}, {}
	m.ServerIndexFetch = function() return false end
	m.ServerIndexTake = function() return nil end
	m.ContentSharedFetch = function(a) asked[#asked + 1] = a return true end
	m.ContentSharedTake = function() local r = sw.sharedResult sw.sharedResult = nil if r then return r[1], r[2] end end
	m.ContentShare = function(b) sent[#sent + 1] = b return true end
	sw.env.util = { JSONToTable = function(s) return s == "SHARED" and { v = 1, address = "1.1.1.1:27015", items = { "701", "702", "x", "801" } } or nil end }
	sw.wsState = { ["701"] = { false, false, false, false, 0 }, ["702"] = { false, false, false, false, 0 } }
	sw.sizes = { ["701"] = 100 * MB, ["702"] = 50 * MB }
	sw.run(1)
	sw.env.MeowyClientPackHomeIntent(4)   -- 1.1.1.1
	sw.run(0.5)
	check("shared: asked for a server with no advert or join record", asked[1], "1.1.1.1:27015")
	sw.sharedResult = { "ok", "SHARED" }
	sw.run(0.5)
	sw.answerInfos()
	sw.run(1)
	check("shared: its plan from the list (bad IDs and your own addons left out), waiting for Get ready",
		(sw.logs or ""):find("1.1.1.1:27015 needs 2 of 2 Workshop items (150 MB): waiting for Get ready", 1, true) ~= nil, true)
	check("shared: nothing downloaded without the click", #sw.ugc, 0)
	-- Sharing: off by default.
	sw.workshop = { ["1.1.1.1:27015"] = { "701", "801" } }
	sw.state, sw.otherNow, sw.inGame = "other", "1.1.1.1:27015", true
	sw.run(1)
	sw.state, sw.inGame = "none", false
	sw.run(1)
	check("share: off by default, nothing sent", #sent, 0)
	sw.convars.meowy_share_content = "1"
	sw.state, sw.inGame = "other", true
	sw.run(1)
	sw.state, sw.inGame = "none", false
	sw.run(1)
	check("share: on, what the join opened without your own addons", sent[1], '{"v":1,"address":"1.1.1.1:27015","items":["701"]}')
	sw.state, sw.inGame = "other", true
	sw.run(1)
	sw.state, sw.inGame = "none", false
	sw.run(1)
	check("share: once per server and game start", #sent, 1)
	sw.state, sw.otherNow, sw.inGame = "other", "192.168.1.5:27015", true
	sw.workshop["192.168.1.5:27015"] = { "701" }
	sw.run(1)
	sw.state, sw.inGame = "none", false
	sw.run(1)
	check("share: never a private address", #sent, 1)
	-- The index switched off: no list is asked for.
	local ow = world({ settings = ON, menu = true, adverts = { ["9.9.9.9:27015"] = "1;ws=1" } })
	ow.lists = LISTS
	local oasked = 0
	ow.env.meowy.ContentSharedFetch = function() oasked = oasked + 1 return true end
	ow.run(1)
	ow.env.MeowyClientPackHomeIntent(4)
	ow.run(1)
	check("shared: not asked without the index", oasked, 0)
end
check("files off: nothing warmed", w.pwStarts, nil)

-- The home screen left preview: on by default, and once for everyone (a saved
-- "0" from the preview days was the old default, not a choice).
w = world({ settings = ON, menu = true, fresh = true })
w.run(1)
check("home default: on with nothing saved", shellState(w), "true")
check("home default: the change marked as applied", w.convars.meowy_menu_version, "2")
w = world({ settings = ON, menu = true, fresh = true, convars = { meowy_menu = "0" } })
w.run(1)
check("home default: a preview-days 0 turned on once", w.convars.meowy_menu, "1")
check("home default: and shown", shellState(w), "true")
w = world({ settings = ON, menu = true })   -- turned off after release
w.run(1)
check("home default: a choice made since is kept", w.convars.meowy_menu .. "/" .. tostring(shellState(w)), "0/false")
-- Its search gets your subscribed addons: sent when they change or the page reloads.
w = world({ settings = ON, menu = true, convars = PAGE_ON })
w.addons = { { title = "Wiremod", wsid = "160250458", mounted = true }, { title = "<b>Bad</b>\"", wsid = "1", mounted = false }, { title = "" } }
w.run(1)
check("addons: sent to the page", w.addonsJS ~= nil and w.addonsJS:find("Wiremod", 1, true) ~= nil, true)
check("addons: a quote in a title escaped", (w.addonsJS or ""):find("Bad", 1, true) ~= nil and (w.addonsJS or ""):find('</b>"', 1, true) == nil, true)
check("addons: empty titles left out", (w.addonsJS or ""):find("New one", 1, true) == nil and select(2, (w.addonsJS or ""):gsub("160250458", "")) == 1, true)
local sendsNow = w.addonsSends or 0
w.run(15)
check("addons: not sent again while unchanged", w.addonsSends, sendsNow)
w.addons[#w.addons + 1] = { title = "New one", wsid = "2", mounted = true }
w.run(11)
check("addons: sent again when they change", w.addonsSends, sendsNow + 1)
w.env.pnlMainMenu.HTML.OnDocumentReady(w.env.pnlMainMenu.HTML, "asset://garrysmod/html/menu.html")
w.run(1.1)
check("addons: sent again after the page reloads", w.addonsSends, sendsNow + 2)
-- Find servers, faster: its switch in settings (the setting is module.cpp's).
w = world({ settings = ON, menu = true, engineConVars = true })
w.cvars.meowy_fast_serverlist = "1"
w.concommands.meowy_settings()
local ft = find(function(p) return p.meowyToggle == "fast_serverlist" end)
check("fast server list: a toggle in settings, on", ft ~= nil and ft.on, true)
if ft then ft:SetOn(false) end
check("fast server list: turned off through the console", w.cvars.meowy_fast_serverlist, "0")
w = world({ settings = ON, menu = true })
w.concommands.meowy_settings()
check("fast server list: no toggle without the setting", find(function(p) return p.meowyToggle == "fast_serverlist" end), nil)

-- Every setting has a switch: Privacy and Performance tabs, and the rest on
-- General. Each is written through the console (the pack's own change).
local OTHERS = { meowy_serverlist_reports = "1", meowy_server_index = "1", meowy_honest_serverlist = "1", meowy_updates = "1",
	meowy_data_sandbox = "0", meowy_party = "1", meowy_fast_file_checks = "1", meowy_fast_lua_lookup = "1",
	meowy_fast_lua_find = "1", meowy_fast_fonts = "1", meowy_pak_cache = "1", meowy_join_boost = "1",
	meowy_skipmatreload_anyserver = "0", meowy_idle_savings = "1", meowy_loadingscreen = "1",
	meowy_loadingscreen_everywhere = "1", meowy_loading_strip = "1", meowy_mouse_confine = "1", meowy_audio_follow = "1",
	meowy_console_badge = "1", meowy_console_overlay = "0" }
local function toggleNamed(name) return find(function(p) return p.meowyToggle == name end) end
w = world({ settings = ON, menu = true, others = OTHERS })
w.cvars.snd_mute_losefocus = "1"   -- the game mutes in the background, as it does by default
w.concommands.meowy_settings()
check("settings: a Privacy tab", find(function(p) return p.tabId == "privacy" end) ~= nil, true)
check("settings: a Performance tab", find(function(p) return p.tabId == "performance" end) ~= nil, true)
for _, name in ipairs({ "meowy_loadingscreen", "meowy_loading_strip", "meowy_mouse_confine", "meowy_audio_follow", "meowy_console_badge" }) do
	check("settings: General has " .. name, toggleNamed(name) ~= nil, true)
end
-- The game's own background-sound setting: shown as it is, changed through the console.
do
	local bg = toggleNamed("background_sound")
	check("settings: background sound has a switch", bg ~= nil, true)
	check("settings: it shows the game's value (muted in the background: off)", bg and bg.on, false)
	if bg then bg:SetOn(true) end
	check("settings: on sets snd_mute_losefocus 0", w.commands[#w.commands], "snd_mute_losefocus 0")
	if bg then bg:SetOn(false) end
	check("settings: off sets it back to 1", w.commands[#w.commands], "snd_mute_losefocus 1")
end
check("settings: General has the other-servers loading screen choice",
	find(function(p) return p.meowyChoice == "meowy_loadingscreen_everywhere" end) ~= nil, true)
check("settings: open Privacy", w.click("Privacy"), true)
for _, name in ipairs({ "meowy_serverlist_reports", "meowy_server_index", "meowy_honest_serverlist", "meowy_updates",
	"meowy_data_sandbox", "meowy_party" }) do
	check("settings: Privacy has " .. name, toggleNamed(name) ~= nil, true)
end
local sb, rp = toggleNamed("meowy_data_sandbox"), toggleNamed("meowy_serverlist_reports")
check("settings: the data sandbox shows off", sb and sb.on, false)
if sb then sb:SetOn(true) end
check("settings: the data sandbox turned on through the console", w.convars.meowy_data_sandbox, "1")
check("settings: reports show on", rp and rp.on, true)
if rp then rp:SetOn(false) end
check("settings: reports turned off through the console", w.convars.meowy_serverlist_reports, "0")
check("settings: open Performance", w.click("Performance"), true)
for _, name in ipairs({ "meowy_fast_file_checks", "meowy_fast_lua_lookup", "meowy_fast_lua_find", "meowy_fast_fonts",
	"meowy_pak_cache", "meowy_join_boost", "meowy_skipmatreload_anyserver", "meowy_idle_savings" }) do
	check("settings: Performance has " .. name, toggleNamed(name) ~= nil, true)
end
local ff = toggleNamed("meowy_fast_fonts")
if ff then ff:SetOn(false) end
check("settings: a speed-up turned off through the console", w.convars.meowy_fast_fonts, "0")
check("settings: with every speed-up running, the tab has no badge",
	(find(function(p) return p.tabId == "performance" end) or {}).badge, nil)
-- The hook registry (hooks.lua): a speed-up that should be running and isn't
-- says so on its switch and on the tab, instead of a line in the console.
w = world({ settings = ON, menu = true, others = OTHERS })
local hookStates = {
	meowy_fast_fonts = { id = "fonts", state = "refused", attention = true, note = "Not running right now: NOTE-REFUSED" },
	meowy_pak_cache = { id = "pak_cache", state = "guard_off", attention = true, note = "Off right now: NOTE-GUARD" },
	meowy_fast_lua_find = { id = "lua_find", state = "on", attention = false },
}
w.env.meowy.HookOfSetting = function(name) return hookStates[name] end
w.env.meowy.HookStatus = function()
	local out = {}
	for _, e in pairs(hookStates) do out[#out + 1] = e end
	return out
end
local chose = {}
w.env.meowy.HookPlayerChose = function(name) chose[#chose + 1] = name end
w.concommands.meowy_settings()
local perfTab = find(function(p) return p.tabId == "performance" end)
check("settings: the tab counts the speed-ups that aren't running", perfTab and perfTab.badge, "2 speed-ups aren't running")
check("settings: open Performance, hooks", w.click("Performance"), true)
local refused, guarded, fine = toggleNamed("meowy_fast_fonts"), toggleNamed("meowy_pak_cache"), toggleNamed("meowy_fast_lua_find")
check("settings: a refused speed-up keeps its switch on", refused and refused.on, true)
check("settings: and says why", refused and refused.meowyHookState, "refused")
check("settings: one the crash guard turned off shows off", guarded and guarded.on, false)
check("settings: one that runs is unchanged", fine and fine.on, true)
if guarded then guarded:SetOn(true) end
check("settings: turning it on is the player's choice", chose[1], "meowy_pak_cache")
check("settings: its setting stays on", w.convars.meowy_pak_cache, "1")
if fine then fine:SetOn(false) end
check("settings: turning one off isn't trying again", #chose, 1)
-- A build without one of them shows no dead switch.
w = world({ settings = ON, menu = true, others = { meowy_updates = "1" } })
w.concommands.meowy_settings()
check("settings: open Privacy again", w.click("Privacy"), true)
check("settings: a setting this build lacks has no switch", toggleNamed("meowy_party"), nil)
check("settings: one it has does", toggleNamed("meowy_updates") ~= nil, true)

-- The Vulkan renderer (module.cpp, src/dxvk.h): a switch only where native
-- offers it (64-bit gmod.exe: meowy.DxvkNote), with native's sentence; the
-- crash guard's "off" shows as off, and a click starts the guard over.
w = world({ settings = ON, menu = true, others = { meowy_dxvk = "1" } })
w.concommands.meowy_settings()
check("dxvk: open Performance", w.click("Performance"), true)
check("dxvk: no switch where native doesn't offer it (32-bit)", toggleNamed("meowy_dxvk"), nil)
w = world({ settings = ON, menu = true, others = { meowy_dxvk = "1" } })
local dxvkChose = {}
w.env.meowy.DxvkNote = function() return "NOTE-GUARD", true end
w.env.meowy.DxvkPlayerChose = function(on) dxvkChose[#dxvkChose + 1] = on; return on and "on from the next start" or nil end
w.concommands.meowy_settings()
check("dxvk: open Performance, offered", w.click("Performance"), true)
local dx = toggleNamed("meowy_dxvk")
check("dxvk: a switch", dx ~= nil, true)
check("dxvk: the crash guard's off shows off, though the setting is 1", dx and dx.on, false)
check("dxvk: native's sentence is on it", dx and dx.desc and tostring(dx.desc.text):find("NOTE-GUARD", 1, true) ~= nil, true)
if dx then dx:SetOn(true) end
check("dxvk: on through the console", w.convars.meowy_dxvk, "1")
check("dxvk: and told to native as the player's choice", dxvkChose[1], true)
if dx then dx:SetOn(false) end
check("dxvk: off through the console", w.convars.meowy_dxvk, "0")
check("dxvk: off is the player's choice too", dxvkChose[2], false)

-- Find servers on the home screen: Steam's list in batches, servers with
-- players then the empty ones; the page asks for a server by its number.
w = world({ settings = ON, menu = true, convars = PAGE_ON, joinServer = true })
w.run(1)
w.post("browse")
check("browse: Steam asked for servers with players", table.concat(w.sqArgs or {}, " "), "internet gamedir garrysmod hasplayers 1")
check("browse: the page reset", (w.browseJS or ""):find('MeowyBrowse.reset(1, true, "internet", "", "", "")', 1, true) ~= nil, true)
w.sq = {
	{ address = "1.2.3.4:27015", name = "A\1 server", map = "rp_x", tags = " gm:darkrp gmws:1 gmc:rp loc:gb ", desc = "DarkRP", players = 12, max = 64, bots = 2, ping = 30, pass = false },
	{ address = "10.0.0.1:27015", name = "LAN box", map = "gm_l", tags = "", desc = "Sandbox", players = 1, max = 2, bots = 0, ping = 1, pass = false },
	{ address = "5.6.7.8:27016", name = "B", map = "gm_y", tags = "", desc = "Sandbox", players = 3, max = 10, bots = 0, ping = 50, pass = true },
}
w.run(0.3)
local batch = w.browseJS or ""
check("browse: a batch sent", batch:find("MeowyBrowse.add(1, [", 1, true) ~= nil, true)
check("browse: gamemode and category from the tags", batch:find('"g":"darkrp"', 1, true) ~= nil and batch:find('"c":"rp"', 1, true) ~= nil, true)
check("browse: players and slots without bots", batch:find('"p":10', 1, true) ~= nil and batch:find('"x":62', 1, true) ~= nil, true)
check("browse: the name cleaned", batch:find('"n":"A server"', 1, true) ~= nil, true)
check("browse: the address sent to be shown", batch:find('"a":"1.2.3.4:27015"', 1, true) ~= nil, true)
check("browse: Workshop ID, flag, description", batch:find('"ws":"1"', 1, true) ~= nil and batch:find('"f":"gb"', 1, true) ~= nil and batch:find('"d":"DarkRP"', 1, true) ~= nil, true)
check("browse: bots and the stage", batch:find('"b":2', 1, true) ~= nil and batch:match(", 1%);%s*$") ~= nil, true)
check("browse: private addresses left out", batch:find("LAN box", 1, true) == nil, true)
check("browse: numbered in order", batch:find('"i":1', 1, true) ~= nil and batch:find('"i":2', 1, true) ~= nil and batch:find('"i":3', 1, true) == nil, true)
local calls = #w.browseCalls
w.run(1)
check("browse: nothing sent while nothing arrives", #w.browseCalls, calls)
w.post("browse_join", 2)
check("browse: a row joined by its number", w.joinedVia, "5.6.7.8:27016")
check("browse: joining stops the list", w.sqCancels, 1)
w.post("browse_join", 99)
w.post("browse_join", "x")
check("browse: unknown rows join nothing", w.joinServer, 1)
-- Complete; a new list replaces the old; leaving or a join stops it.
w.post("browse")
check("browse: a refresh starts a new list", (w.browseJS or ""):find('MeowyBrowse.reset(2, true, "internet", "", "", "")', 1, true) ~= nil, true)
w.sqDone = true
w.browseCalls = {}
w.run(0.3)
check("browse: with players done, the empty ones asked for", table.concat(w.sqArgs or {}, " "), "internet gamedir garrysmod noplayers 1")
check("browse: not complete yet, stage 2", (w.browseCalls[1] or ""):find("MeowyBrowse.add(2, [], false", 1, true) ~= nil and (w.browseCalls[1] or ""):find(", 2);", 1, true) ~= nil, true)
w.run(0.3)
check("browse: complete", (w.browseJS or ""):find("MeowyBrowse.add(2, [], true", 1, true) ~= nil, true)
check("browse: logged", (w.logs or ""):find("browse: 0 internet servers in", 1, true) ~= nil, true)
check("browse: each stage let go", w.sqCancels, 3)
w.sqDone = false
w.post("browse")
w.post("browse_stop")
check("browse: Back stops it", w.sqCancels, 4)
w.post("browse")
w.loading = true
w.run(0.5)
check("browse: a join elsewhere stops it", w.sqCancels, 5)
w.loading = false
-- Garry's Mod's blacklist, each address once; the star, right-click and Install.
w = world({ settings = ON, menu = true, convars = PAGE_ON })
w.env.IsServerBlacklisted = function(address, name) if name == "Banned" then return "host: Banned" end end
local favs = { ["1.2.3.4:27015"] = true }
w.env.serverlist = {
	IsServerFavorite = function(a) return favs[a] == true end,
	AddServerToFavorites = function(a) favs[a] = true end,
	RemoveServerFromFavorites = function(a) favs[a] = nil end,
}
local subscribed
w.env.steamworks.Subscribe = function(id) subscribed = id end
w.run(1)
w.post("browse")
w.sq = {
	{ address = "1.2.3.4:27015", name = "Fav", map = "m", tags = "gm:ttt gmws:777 ver:251104", desc = "TTT", players = 4, max = 16, bots = 0, ping = 9, pass = false, lastplayed = 1700000000, version = 20250429 },
	{ address = "1.2.3.4:27015", name = "Fav again", map = "m", tags = "", desc = "TTT", players = 4, max = 16, bots = 0, ping = 9, pass = false },
	{ address = "9.9.9.9:27015", name = "Banned", map = "m", tags = "", desc = "x", players = 4, max = 16, bots = 0, ping = 9, pass = false },
}
w.run(0.3)
batch = w.browseJS or ""
check("browse: blacklisted servers left out", batch:find("Banned", 1, true), nil)
check("browse: each address once", batch:find("Fav again", 1, true), nil)
check("browse: a favourite marked", batch:find('"fv":true', 1, true) ~= nil, true)
check("browse: the network version (not the build) and last visit", batch:find('"v":20250429', 1, true) ~= nil and batch:find('"lp":1700000000', 1, true) ~= nil, true)
w.post("browse_fav", 1)
check("browse: the star takes it off the favourites", favs["1.2.3.4:27015"], nil)
w.post("browse_fav", 1)
check("browse: and puts it back", favs["1.2.3.4:27015"], true)
w.post("browse_copy", 1)
check("browse: right-click copies the address", w.clipboard, "1.2.3.4:27015")
w.post("browse_install", "123")
check("browse: Install only for a gamemode a server named", subscribed, nil)
w.post("browse_install", "777")
check("browse: Install subscribes", subscribed, "777")
-- The other lists, a picked server, its password, finding by address, the
-- browser's settings, and the honest list's tags.
w = world({ settings = ON, menu = true, convars = PAGE_ON, joinServer = true })
local stockRun
w.env.meowy.StockServerQuery = function(data) stockRun = data end
local asked = {}
w.env.GetPlayerList = function(a) asked[#asked + 1] = "players " .. a end
w.env.PingServer = function(a) asked[#asked + 1] = "ping " .. a end
local cookies = {}
w.env.cookie = { GetString = function(k, d) return cookies[k] or d end, Set = function(k, v) cookies[k] = v end }
w.env.meowy.ServerTag = function(a) if a == "4.4.4.4:27015" then return "[FAKE - 2 real] ", { verdict = "fake", real = 2 } end end
w.run(1)
w.post("browse", "favorite")
check("lists: Favourites from the game's own query", stockRun and stockRun.Type, "favorite")
check("lists: the page told which list", (w.browseJS or ""):find('MeowyBrowse.reset(1, true, "favorite", "", "", "")', 1, true) ~= nil, true)
stockRun.Callback(20, "Fav", "Sandbox", "gm_x", 12, 16, 0, false, 1700000000, "4.4.4.4:27015", "sandbox", "0", false, 20260429, 260917, "de", "other")
stockRun.Finished()
w.run(0.3)
batch = w.browseJS or ""
check("lists: a favourite sent, complete", batch:find("MeowyBrowse.add(1, [", 1, true) ~= nil and batch:find("true, ", 1, true) ~= nil, true)
check("lists: the honest tag, the real count", batch:find('"h":"FAKE - 2 real"', 1, true) ~= nil and batch:find('"p":2', 1, true) ~= nil, true)
check("lists: its fields", batch:find('"f":"de"', 1, true) ~= nil and batch:find('"c":"other"', 1, true) ~= nil and batch:find('"v":20260429', 1, true) ~= nil, true)
local fav = tonumber(batch:match('"i":(%d+)'))
w.post("browse_select", fav)
check("picked: its players and numbers asked for", table.concat(asked, ","), "players 4.4.4.4:27015,ping 4.4.4.4:27015")
w.post("browse_select", fav)
check("picked: not again within 2 seconds", #asked, 2)
w.post("browse_pass", fav .. ":hunter2")
w.post("browse_join", fav)
check("password: set before the join", table.concat(w.commands, "|"):find("password|hunter2", 1, true) ~= nil or table.concat(w.commands, "|"):find("password hunter2", 1, true) ~= nil, true)
check("password: joined", w.joinedVia, "4.4.4.4:27015")
local cmds = #w.commands
w.post("browse_join", fav)
check("password: only for that one join", #w.commands, cmds)
w.post("browse_pass", fav .. ':bad"quote')
w.post("browse_pass", fav .. ":" .. string.rep("x", 80))
w.post("browse_join", fav)
check("password: refused when odd or too long", #w.commands, cmds)
-- Local network: private addresses, joined only from that list.
w.post("browse", "lan")
stockRun.Callback(1, "LAN game", "Sandbox", "gm_x", 1, 8, 0, false, 0, "192.168.1.5:27015", "sandbox", "0", false, 0, 0, "", "")
stockRun.Finished()
w.run(0.3)
batch = w.browseJS or ""
check("lan: a private address listed", batch:find("LAN game", 1, true) ~= nil, true)
w.post("browse_join", tonumber(batch:match('"i":(%d+)')))
check("lan: joined", w.joinedVia, "192.168.1.5:27015")
-- Settings, kept as they came (JSON the page reads back), and sent with a list.
w.post("browse_prefs", '{"s":"name"}')
check("settings: kept", cookies.meowy_browser_prefs, '{"s":"name"}')
w.post("browse_prefs", "not json")
w.post("browse_prefs", "{" .. string.rep("x", 700) .. "}")
check("settings: only JSON, not too long", cookies.meowy_browser_prefs, '{"s":"name"}')
-- The hide list and the presets: a JSON list each, kept and sent back with a list.
w.post("browse_hidden", '["1.2.3.4:27015"]')
check("hide list: kept", cookies.meowy_browser_hidden, '["1.2.3.4:27015"]')
w.post("browse_hidden", '{"not":"a list"}')
w.post("browse_hidden", "[" .. string.rep("1", 8100) .. "]")
check("hide list: only a list, not too long", cookies.meowy_browser_hidden, '["1.2.3.4:27015"]')
w.post("browse_presets", '[{"n":"Evening","f":[1,0,0,0,0,0,80],"r":{}}]')
check("presets: kept", cookies.meowy_browser_presets, '[{"n":"Evening","f":[1,0,0,0,0,0,80],"r":{}}]')
w.post("browse_presets", "[" .. string.rep("1", 2500) .. "]")
check("presets: not too long", cookies.meowy_browser_presets, '[{"n":"Evening","f":[1,0,0,0,0,0,80],"r":{}}]')
w.post("browse", "internet")
check("settings: sent with the list", (w.browseJS or ""):find('"internet", "{\\x22s\\x22:\\x22name\\x22}", "[\\x221.2.3.4:27015\\x22]", "[{\\x22n\\x22:\\x22Evening\\x22,', 1, true) ~= nil, true)
-- Find by address: the usual ports of a host, or the one given.
local pinged = {}
w.env.serverlist = { PingServer = function(a, cb) pinged[#pinged + 1] = { a, cb } end, IsServerFavorite = function() return false end }
w.post("browse_find", "5.6.7.8")
check("find: the usual ports", #pinged .. " " .. pinged[1][1], "12 5.6.7.8:27015")
pinged = {}
w.post("browse_find", "5.6.7.8:27999")
check("find: the port given", #pinged .. " " .. pinged[1][1], "1 5.6.7.8:27999")
pinged[1][2](30, "Found", "Sandbox", "gm_x", 3, 10, 0, false, 0, "5.6.7.8:27999", "sandbox", "0", false, 20260429, 0, "", "")
check("find: the answer sent", (w.browseCalls[#w.browseCalls] or ""):find("MeowyBrowse.found(2, [", 1, true) ~= nil and (w.browseCalls[#w.browseCalls] or ""):find('"n":"Found"', 1, true) ~= nil, true)
pinged = {}
w.post("browse_find", "bad host!")
check("find: nothing asked for odd text", #pinged, 0)
-- The slot queue: a full server waited for from here, so it goes on with Find
-- servers closed; joined the moment the server has room.
do
	w = world({ settings = ON, menu = true, convars = PAGE_ON })
	w.run(1)
	w.post("browse")
	w.sq = { { address = "1.2.3.4:27015", name = "Full RP", map = "rp_x", tags = "", desc = "DarkRP", players = 64, max = 64, bots = 0, ping = 30, pass = true } }
	w.sqDone = true
	w.run(0.5)
	local asked = {}
	w.env.serverlist = { PingServer = function(a, cb) asked[#asked + 1] = { a, cb } end, IsServerFavorite = function() return false end }
	local row = 1
	local before = w.connects()
	w.post("browse_pass", tostring(row) .. ":hunter2")
	w.post("browse_wait", row)
	w.run(0.5)
	check("queue: the server is asked", #asked >= 1, true)
	check("queue: the page is told, the name as a string", (w.browseJS or ""):find('window.MeowyQueue = {', 1, true) ~= nil and (w.browseJS or ""):find('Full RP', 1, true) ~= nil, true)
	local address = asked[1][1]
	asked[#asked][2](30, "Full RP", "DarkRP", "rp_x", 64, 64, 0, true)
	w.run(0.5)
	check("queue: still full, no join", w.connects(), before)
	w.run(6)
	check("queue: asked again a few seconds later", #asked >= 2, true)
	asked[#asked][2](30, "Full RP", "DarkRP", "rp_x", 63, 64, 0, true)
	check("queue: room, joined", w.connects(), before + 1)
	check("queue: that server", w.lastConnect(), "connect " .. address)
	check("queue: with the password typed for it", w.commands[#w.commands - 1], "password hunter2")
	local n = #asked
	w.run(12)
	check("queue: over, no more asking", #asked, n)
end
-- Cancelled: no more asking, and the page is told.
do
	w = world({ settings = ON, menu = true, convars = PAGE_ON, joinServer = true })
	w.run(1)
	w.post("browse")
	w.sq = { { address = "1.2.3.4:27015", name = "A server", map = "rp_x", tags = "", desc = "DarkRP", players = 64, max = 64, bots = 0, ping = 30, pass = false } }
	w.sqDone = true
	w.run(0.5)
	local asked = {}
	w.env.serverlist = { PingServer = function(a, cb) asked[#asked + 1] = { a, cb } end, IsServerFavorite = function() return false end }
	w.post("browse_wait", 1)
	w.run(0.5)
	check("queue: waiting", #asked, 1)
	w.post("wait_cancel", "")
	w.run(12)
	check("queue: cancelled, no more asking", #asked, 1)
	-- A late answer for the cancelled wait joins nothing.
	asked[1][2](30, "A server", "DarkRP", "rp_x", 10, 64, 0, false)
	check("queue: an answer after cancelling joins nothing", w.joinedVia, nil)
	-- Waiting, then the player joins something else: the wait is over.
	w.post("browse_wait", 1)
	w.run(0.5)
	local n = #asked
	w.loading = true
	w.run(1)
	w.loading = false
	w.run(12)
	-- (The home screen asks its own servers again at the menu; only this one counts.)
	local later = 0
	for k = n + 1, #asked do if asked[k][1] == "1.2.3.4:27015" then later = later + 1 end end
	check("queue: a join of the player's own ends it", later, 0)
end
-- Steam friends by server: names to the page, only when the picture changes.
do
	w = world({ settings = ON, menu = true, convars = PAGE_ON, joinServer = true })
	local playing = {
		{ name = "Dee", at = "1.2.3.4:27015" }, { name = "</script>Al", at = "1.2.3.4:27015" }, { name = "", at = "5.6.7.8:27015" },
		{ name = "Nowhere" }, { name = "Odd", at = "not an address" },
	}
	w.env.MeowyClientPackFriendsPlaying = function() return playing end
	w.run(1)
	w.post("browse")
	w.run(1)
	local sent, count = nil, 0
	for _, js in ipairs(w.browseCalls or {}) do if js:find("MeowyBrowse.friends(", 1, true) then sent = js count = count + 1 end end
	check("friends: sent by server", sent ~= nil and sent:find('"1.2.3.4:27015":[', 1, true) ~= nil and sent:find('"Dee"', 1, true) ~= nil, true)
	check("friends: a friend with no name still counts", sent ~= nil and sent:find('"5.6.7.8:27015":["A friend"]', 1, true) ~= nil, true)
	check("friends: a name can't end the script", sent ~= nil and sent:find("</script>", 1, true) == nil, true)
	check("friends: no server, no entry", sent ~= nil and sent:find("Nowhere", 1, true) == nil and sent:find("Odd", 1, true) == nil, true)
	w.run(3)
	local again = 0
	for _, js in ipairs(w.browseCalls or {}) do if js:find("MeowyBrowse.friends(", 1, true) then again = again + 1 end end
	check("friends: not sent again unchanged", again, count)
	playing = {}
	w.run(1)
	sent = nil
	for _, js in ipairs(w.browseCalls or {}) do if js:find("MeowyBrowse.friends(", 1, true) then sent = js end end
	check("friends: gone, the page is told", sent ~= nil and sent:find("MeowyBrowse.friends({});", 1, true) ~= nil, true)
end
-- A picked server's settings: asked once, sent to the page as strings.
do
	w = world({ settings = ON, menu = true, convars = PAGE_ON, joinServer = true })
	w.run(1)
	w.post("browse")
	w.sq = { { address = "1.2.3.4:27015", name = "A server", map = "rp_x", tags = "", desc = "DarkRP", players = 4, max = 64, bots = 0, ping = 30, pass = false } }
	w.sqDone = true
	w.run(0.5)
	w.post("browse_select", 1)
	w.run(0.5)
	check("rules: asked for the picked server", (w.rulesAsked or {})[1], "1.2.3.4:27015")
	local sent
	for _, js in ipairs(w.browseCalls or {}) do if js:find("MeowyBrowse.rules(", 1, true) then sent = js end end
	check("rules: the page gets them, by address", sent ~= nil and sent:find('window.MeowyBrowse.rules("1.2.3.4:27015", [["sv_allowcslua","0"],["x","', 1, true) ~= nil, true)
	check("rules: a value can't end the script", sent ~= nil and sent:find("</script>", 1, true) == nil, true)
	check("rules: only pairs of strings", sent ~= nil and sent:find("not a rule", 1, true) == nil, true)
	w.run(3)
	w.post("browse_select", 1)
	w.run(0.5)
	check("rules: not asked again right away", #(w.rulesAsked or {}), 1)
end
-- Without Steam's lists: the page is told.
w = world({ settings = ON, menu = true, convars = PAGE_ON })
w.env.meowy.ServerQueryStart = nil
w.run(1)
w.post("browse")
check("browse: no Steam list, the page is told", (w.browseJS or ""):find("MeowyBrowse.reset(1, false, ", 1, true) ~= nil, true)
-- Pointing at a row: that server is got ready (if it was ever joined).
w = world({ settings = ON, menu = true, convars = PAGE_ON })
w.recorded = { ["1.2.3.4:27015"] = true }
w.run(1)
w.post("browse")
w.sq = { { address = "1.2.3.4:27015", name = "A", map = "m", tags = "", desc = "D", players = 1, max = 2, bots = 0, ping = 9, pass = false } }
w.run(0.3)
w.post("browse_intent", 1)
check("browse: a row pointed at is got ready", w.pwStarts and w.pwStarts[1], "1.2.3.4:27015")
-- Meowy's server index (MR3): the Internet list from the index at once, then
-- Steam's answers update the same rows; unreachable, Steam's list alone.
local INDEX_COLS = { "a", "n", "d", "m", "g", "w", "c", "l", "p", "x", "b", "v", "pw", "q", "h", "r", "la", "lo" }
local function indexWorld(convars)
	local iw = world({ settings = ON, menu = true, convars = convars or PAGE_ON, joinServer = true })
	iw.env.util = { JSONToTable = function(s) return s == "INDEX" and iw.indexData or nil end, TableToJSON = function() return '{"45.10.1":[33,1]}' end }
	iw.env.meowy.ServerIndexFetch = function() iw.indexFetches = (iw.indexFetches or 0) + 1 return true end
	iw.env.meowy.ServerIndexTake = function() local r = iw.indexResult iw.indexResult = nil if r then return r[1], r[2], r[3], 0.3 end end
	iw.env.meowy.PingMemoryLoad = function() return "" end
	iw.env.meowy.PingMemorySave = function(s) iw.pingsSaved = s return true end
	iw.indexData = { v = 1, at = os.time() - 20, cols = INDEX_COLS, s = {
		{ "45.10.1.7:27015", "Index RP", "DarkRP", "rp_a", "darkrp", "", "rp", "de", 40, 64, 0, 20260429, 0, 1, "fake", 12, 525, 134 },
		{ "45.10.2.7:27015", "Quiet box", "", "gm_c", "sandbox", "", "", "", 0, 16, 0, 20260429, -1, 0, "", -1 },
		{ "192.168.1.5:27015", "LAN box", "", "m", "sandbox", "", "", "", 3, 8, 0, 0, 0, 1, "", -1 },
	} }
	iw.run(1)
	return iw
end
w = indexWorld()
w.post("browse")
check("index: asked for", w.indexFetches, 1)
check("index: the page told it's coming", (w.browseJS or ""):find('"idx":"waiting"', 1, true) ~= nil, true)
check("index: Steam asked at the same time", table.concat(w.sqArgs or {}, " "), "internet gamedir garrysmod hasplayers 1")
w.browseCalls = {}
w.indexResult = { "ok", "INDEX", "52.5,13.4" }
w.run(0.3)
local all = table.concat(w.browseCalls, "\n")
check("index: its rows sent at once", all:find('"n":"Index RP"', 1, true) ~= nil, true)
check("index: a fake's real count from the index", all:find('"h":"FAKE - 12 real"', 1, true) ~= nil and all:find('"p":12', 1, true) ~= nil, true)
check("index: a ping hint from the distance", all:find('"ph":2', 1, true) ~= nil and all:find('"ms":10', 1, true) ~= nil, true)
check("index: silent servers and private addresses left for Steam", all:find("Quiet box", 1, true) == nil and all:find("LAN box", 1, true) == nil, true)
check("index: the page told it's shown", all:find('"idx":"shown"', 1, true) ~= nil, true)
w.browseCalls = {}
w.sq = { { address = "45.10.1.7:27015", name = "Index RP", map = "rp_b", tags = "gm:darkrp gmc:rp", desc = "DarkRP", players = 41, max = 64, bots = 0, ping = 33, pass = false } }
w.sqDone = true
w.run(0.3)
all = table.concat(w.browseCalls, "\n")
check("index: Steam's answer updates the same row", all:find("MeowyBrowse.update(1, [", 1, true) ~= nil and all:find('"i":1,', 1, true) ~= nil and all:find('"ms":33', 1, true) ~= nil, true)
check("index: Steam's numbers, no hint", all:find('"m":"rp_b"', 1, true) ~= nil and all:find('"ph"', 1, true) == nil, true)
check("index: no second Steam stage (the index listed the empty ones)", w.sqStarts, 1)
check("index: complete", all:find("MeowyBrowse.add(1, [], true", 1, true) ~= nil, true)
check("index: Steam's pings remembered", w.pingsSaved ~= nil, true)
-- A minute later the page asks again: changed rows go as updates, new ones are added.
w.indexData.s[1][9] = 50
w.indexData.s[4] = { "45.10.3.7:27015", "New one", "", "gm_x", "sandbox", "", "", "", 5, 10, 0, 20260429, 0, 1, "", -1 }
w.browseCalls = {}
w.post("browse_refresh")
check("index: refreshed on the page's ask", w.indexFetches, 2)
w.indexResult = { "ok", "INDEX", "52.5,13.4" }
w.run(0.3)
all = table.concat(w.browseCalls, "\n")
check("index: a changed row updated, keeping Steam's ping", all:find("MeowyBrowse.update(1, [", 1, true) ~= nil and all:find('"ms":33', 1, true) ~= nil, true)
check("index: a new server added", all:find('"n":"New one"', 1, true) ~= nil, true)
-- Joining from it: by number. The list's work stops with the join: an index
-- fetched before it isn't taken during the join, and is dropped (not read) at
-- the menu; the page's next ask does nothing until the list is opened again.
w.post("browse_refresh")
local fetches = w.indexFetches
w.post("browse_join", 1)
check("index: a row from it joins by number", w.joinedVia, "45.10.1.7:27015")
w.post("browse_refresh")
check("index: after a join, the page's ask does nothing", w.indexFetches, fetches)
w.indexData.s[5] = { "45.10.4.7:27015", "During the join", "", "gm_x", "sandbox", "", "", "", 5, 10, 0, 20260429, 0, 1, "", -1 }
w.indexResult = { "ok", "INDEX", "52.5,13.4" }
local parsed = 0
local rawJSON = w.env.util.JSONToTable
w.env.util.JSONToTable = function(s) parsed = parsed + 1 return rawJSON(s) end
w.browseCalls = {}
w.state, w.address, w.loading = "ours", OURS, true
w.run(1)
check("index: not taken while loading", w.indexResult ~= nil and parsed == 0, true)
w.play(2)
check("index: not taken in game", w.indexResult ~= nil and parsed == 0, true)
w.cut()
w.run(1)
check("index: taken back at the menu, dropped unread", w.indexResult == nil and parsed == 0, true)
check("index: nothing from it reached the page", table.concat(w.browseCalls, "\n"):find("During the join", 1, true), nil)
check("index: dropped, logged", (w.logs or ""):find("from before a join: dropped", 1, true) ~= nil, true)
-- Opened again: the index read before the join is fresh enough, shown as it is.
w.browseCalls = {}
w.post("browse")
w.run(0.5)
check("index: opened again, the one read before shown", w.indexFetches == fetches and table.concat(w.browseCalls, "\n"):find('"idx":"shown"', 1, true) ~= nil, true)
-- Older than a minute: asked again, and this time read.
w.run(61)
w.post("browse")
check("index: opened again later, asked again", w.indexFetches, fetches + 1)
w.indexResult = { "ok", "INDEX", "52.5,13.4" }
w.run(0.5)
check("index: opened again later, read", parsed, 1)
-- The pings Steam measured are saved back at the menu, not as the join starts.
w = indexWorld()
w.post("browse")
w.sq = { { address = "45.10.9.7:27015", name = "Pinged", map = "m", tags = "", desc = "D", players = 3, max = 8, bots = 0, ping = 44, pass = false } }
w.run(0.3)
w.pingsSaved = nil
w.post("browse_join", 1)
check("pings: not saved as a join starts", w.pingsSaved, nil)
w.state, w.address, w.loading = "ours", OURS, true
w.run(1)
w.play(1)
check("pings: not saved during the join", w.pingsSaved, nil)
w.cut()
w.run(1)
check("pings: saved back at the menu", w.pingsSaved ~= nil, true)
-- A big index is read over several frames, never all in one.
w = indexWorld()
local bigRows = {}
for i = 1, 3000 do
	bigRows[i] = { "45.11." .. math.floor(i / 250) .. "." .. (i % 250) .. ":27015", "Row " .. i, "", "m", "sandbox", "", "", "", i % 50, 64, 0, 20260429, 0, 1, "", -1 }
end
w.indexData.s = bigRows
local clock = w.now
w.env.SysTime = function() clock = clock + 0.0001 return clock end   -- 0.1 ms a look: ~80 looks a slice
w.post("browse")
w.indexResult = { "ok", "INDEX", "52.5,13.4" }
local frames = 0
w.browseCalls = {}
while frames < 400 and not table.concat(w.browseCalls, "\n"):find('"idx":"shown"', 1, true) do
	clock = clock + 0.05
	w.now = clock
	w.think()
	frames = frames + 1
end
check("index: a big one read and shown", table.concat(w.browseCalls, "\n"):find('"idx":"shown"', 1, true) ~= nil, true)
check("index: a big one read over several frames", frames > 2, true)
check("index: a big one, read over frames, logged", (w.logs or ""):find("servers over", 1, true) ~= nil, true)
-- Unreachable (or switched off): Steam's list alone, both stages, and the page told.
w = indexWorld()
w.post("browse")
w.indexResult = { "error: HTTP 503", "", "" }
w.run(0.3)
check("index: unreachable, the page told", (w.browseJS or ""):find('"idx":"failed"', 1, true) ~= nil, true)
w.sq = { { address = "1.2.3.4:27015", name = "Steam row", map = "m", tags = "", desc = "D", players = 3, max = 8, bots = 0, ping = 9, pass = false } }
w.sqDone = true
w.run(0.3)
check("index: unreachable, Steam's second stage as before", table.concat(w.sqArgs or {}, " "), "internet gamedir garrysmod noplayers 1")
w = indexWorld({ meowy_menu = "1", meowy_server_index = "0" })
w.post("browse")
check("index: switched off, never asked", w.indexFetches, nil)
-- Parties (party.lua): Steam's lobby stubbed. The leader moves the party; a
-- member counts down, then follows (or stays); invites accepted in Steam join.
local function partyWorld(convars)
	local pw = world({ settings = ON, menu = true, convars = convars or PAGE_ON, joinServer = true })
	pw.sets, pw.partyJoins = {}, {}
	local m = pw.env.meowy
	m.PartyAvailable = function() return true, "" end
	m.PartyStart = function() pw.partyStarted = true end
	m.PartyPoll = function() local e = pw.events or {} pw.events = {} return e end
	m.PartyState = function() return pw.party end
	m.PartySet = function(kind, key, value) pw.sets[kind .. "." .. key] = value return true end
	m.PartyCreate = function() pw.creates = (pw.creates or 0) + 1 return true end
	m.PartyJoin = function(id) pw.partyJoins[#pw.partyJoins + 1] = id return true end
	m.PartyLeave = function() pw.leaves = (pw.leaves or 0) + 1 pw.party = nil end
	m.PartyFriends = function() return { { id = "7656", name = "Dee", ingmod = true, pack = false } } end
	m.PartyInviteToServer = function(id, address) pw.serverInvite = id .. " " .. address return true end
	m.PartyInvite = function(id) pw.invited = id return true end
	m.PartyInviteDialog = function() pw.dialog = true return true end
	m.PartyStatus = function() return "parties: test" end
	m.VERSION = "1.9.0"
	pw.run(1)
	return pw
end
-- The page's party model goes out with the browser's calls (it names window.MeowyBrowserParty).
local function partyJS(pw)
	local calls = pw.browseCalls or {}
	for i = #calls, 1, -1 do if calls[i]:find("window.MeowyParty = ", 1, true) then return calls[i] end end
	return ""
end
local function lobby(owner, go)
	return { lobby = "109775241000000001", owner = owner, self = "2", srv = "5.6.7.8:27015", srvname = "Big RP", go = go or "",
		members = { { id = "1", name = "Ann", at = "1.2.3.4:27015", atname = "Small RP", pack = "1.9.0" }, { id = "2", name = "Me", at = "", atname = "", pack = "1.9.0" } } }
end
w = partyWorld()
check("party: the invite callback registered", w.partyStarted, true)
check("party: friends see the pack (Rich Presence)", w.sets["presence.meowy_pack"], "1.9.0")
w.post("party", "create")
check("party: Start a party", w.creates, 1)
w.events = { "created" }
w.party = lobby("2")
w.run(1)
check("party: Steam's friends list groups it", (w.sets["presence.steam_player_group"] or "") .. "/" .. (w.sets["presence.steam_player_group_size"] or ""), "109775241000000001/2")
check("party: the page gets the model", partyJS(w):find('"leader":true', 1, true) ~= nil, true)
check("party: where the members are", partyJS(w):find('"w":"Small RP"', 1, true) ~= nil, true)
-- The leader takes the party to a server from Find servers.
w.post("browse")
w.sq = { { address = "9.9.9.9:27015", name = "Target", map = "m", tags = "", desc = "D", players = 3, max = 8, bots = 0, ping = 9, pass = false } }
w.run(0.3)
w.post("party_go", 1)
check("party: the target set", (w.sets["lobby.srv"] or "") .. " " .. (w.sets["lobby.go"] or ""), "9.9.9.9:27015 1|9.9.9.9:27015")
check("party: the leader goes", w.joinedVia, "9.9.9.9:27015")
-- A member: nothing on the first look, then a countdown, then the join.
w = partyWorld()
w.events = { "joined" }
w.party = lobby("1", "3|5.6.7.8:27015")
w.run(1)
check("party: an earlier move isn't followed", w.joinedVia, nil)
w.party.go = "4|5.6.7.8:27015"
w.inGame, w.state, w.otherNow = true, "other", "1.2.3.4:27015"
w.run(1)
check("party: counting down", partyJS(w):find('"follow":', 1, true) ~= nil, true)
w.fire("DrawOverlay")
check("party: the banner over the game", (w.drawnText or ""):find("Party: following Ann to Big RP in", 1, true) ~= nil, true)
check("party: not joined yet", w.joinedVia, nil)
w.run(10)
check("party: joined after the countdown", w.joinedVia, "5.6.7.8:27015")
check("party: where I am, for the others", w.sets["member.at"], "1.2.3.4:27015")
-- Stay, and the gap between follows.
w = partyWorld()
w.party = lobby("1", "1|5.6.7.8:27015")
w.run(1)
w.party.go = "2|5.6.7.8:27015"
w.run(1)
w.post("party", "stay")
w.run(12)
check("party: Stay stays", w.joinedVia, nil)
w.party.go = "3|9.9.9.9:27015"
w.run(12)
check("party: the next move is followed", w.joinedVia, "9.9.9.9:27015")
w.joinedVia = nil
w.party.go = "4|5.6.7.8:27015"
w.run(12)
check("party: never twice in 30 s", w.joinedVia, nil)
check("party: a move that soon waits, it isn't dropped", partyJS(w):find('"follow":', 1, true) ~= nil, true)
w.run(20)
check("party: followed once the 30 s have passed", w.joinedVia, "5.6.7.8:27015")
-- The countdown is a card with Stay wherever the menu is up (Find servers,
-- Garry's Mod's own menu), and only runs while it's on screen: not while a join loads.
w = partyWorld({ meowy_menu = "0" })
w.recorded = { ["5.6.7.8:27015"] = true }
w.party = lobby("1", "1|5.6.7.8:27015")
w.run(1)
w.party.go = "2|5.6.7.8:27015"
w.run(1)
-- The card's title panel, while the card itself is up (a removed card's own panels stay in w.panels).
local cardTitle = function()
	local card = find(function(p) return p.buttons and p.title and type(p.title.text) == "string" and p.title.text:find("Your party is going to", 1, true) ~= nil end)
	return card and card.title
end
check("party card: shown at the menu, any menu", cardTitle() ~= nil and cardTitle().text, "Your party is going to Big RP")
check("party card: with Stay and Go now", find(function(p) return p.text == "Stay" end) ~= nil and find(function(p) return p.text == "Go now" end) ~= nil, true)
check("party: the next server isn't contacted before you go", w.pwStarts, nil)
w.loading = true   -- a join of the player's own, loading
w.run(15)
check("party: no countdown while a join loads", w.joinedVia, nil)
check("party card: not over the loading screen", cardTitle(), nil)
w.loading = false
w.run(5)
check("party: the countdown goes on once it's seen again", w.joinedVia, nil)
w.run(6)
check("party: then joins", w.joinedVia, "5.6.7.8:27015")
-- Go now: at once, the player's own click.
w = partyWorld({ meowy_menu = "0" })
w.party = lobby("1", "1|5.6.7.8:27015")
w.run(1)
w.party.go = "2|5.6.7.8:27015"
w.run(1)
w.click("Go now")
check("party card: Go now joins at once", w.joinedVia, "5.6.7.8:27015")
w.run(1)
check("party card: gone once joined", cardTitle(), nil)
-- Stay on the card.
w = partyWorld({ meowy_menu = "0" })
w.party = lobby("1", "1|5.6.7.8:27015")
w.run(1)
w.party.go = "2|5.6.7.8:27015"
w.run(1)
w.click("Stay")
w.run(12)
check("party card: Stay stays", w.joinedVia, nil)
-- In game with the Escape card off: the Escape menu still has the card with Stay.
w = partyWorld({ meowy_menu = "1", meowy_menu_escape = "0" })
w.party = lobby("1", "1|5.6.7.8:27015")
w.inGame, w.state, w.otherNow = true, "other", "1.2.3.4:27015"
w.run(1)
w.party.go = "2|5.6.7.8:27015"
w.run(1)
check("party card: not over the game itself (the banner is)", cardTitle(), nil)
w.escOpen = true
w.run(0.5)
check("party card: in the Escape menu, Escape card off", cardTitle() ~= nil, true)
check("party card: its Stay works there", w.click("Stay"), true)
w.run(12)
check("party card: stayed", w.joinedVia, nil)
-- Invites accepted in Steam join that party; a friend without the pack gets the server.
w = partyWorld()
w.party = lobby("2")
w.run(1)
w.events = { "invite 109775241000000009" }
w.run(1)
check("party: an accepted invite joins it", w.partyJoins[1], "109775241000000009")
check("party: the party you're in stays until the new one is checked (native leaves it on \"joined\")", w.leaves, nil)
w.events = { "failed: that party's leader isn't on your Steam friends list" }
w.run(1)
check("party: a stranger's party refused, still in your own", w.party ~= nil and w.leaves == nil, true)
w.events = { "joined" }
w.run(1)
w.party = lobby("2")
w.run(1)
w.post("party_friend", 1)
check("party: a friend without the pack gets the server", w.serverInvite, "7656 5.6.7.8:27015")
w.post("party", "invite")
check("party: Steam's invite dialog", w.dialog, true)
w.post("party", "leave")
check("party: leave", w.leaves, 1)
-- A lobby we're no longer in ends the party.
w = partyWorld()
w.party = lobby("2")
w.run(1)
w.party.members = {}
w.run(1)
check("party: an empty lobby ends it", w.leaves, 1)
-- Switched off: nothing joined, nothing published.
w = partyWorld({ meowy_menu = "1", meowy_party = "0" })
w.events = { "invite 109775241000000009" }
w.run(1)
check("party: off, invites ignored", #w.partyJoins, 0)
check("party: off, no pack in Rich Presence", w.sets["presence.meowy_pack"], "")
-- Garry's Mod's blacklist check is slow (~0.6 ms a server): the rows go a
-- slice a frame, the most players first, never all in one frame.
w = indexWorld()
for k = 1, 300 do
	w.indexData.s[k] = { "46.1." .. math.floor(k / 200) .. "." .. (k % 200 + 1) .. ":27015", "Box " .. k, "", "gm_c", "sandbox", "", "", "", 300 - k, 400, 0, 20260429, 0, 1, "", -1 }
end
local blacklistCalls = 0
w.env.IsServerBlacklisted = function(a) blacklistCalls = blacklistCalls + 1 w.now = w.now + 0.0006 return nil end
w.post("browse")
w.browseCalls = {}
w.indexResult = { "ok", "INDEX", "" }
w.run(0.5)
local firstBatch = "[]"
for _, c in ipairs(w.browseCalls) do local b = c:match("MeowyBrowse%.add%(1, (%b[])") if b then firstBatch = b break end end
local _, inFirst = firstBatch:gsub('"i":', "")
check("index: the first slice is part of the list", inFirst > 0 and inFirst < 300, true)
check("index: the biggest server first", firstBatch:find('"n":"Box 1"', 1, true) ~= nil, true)
w.run(5)
local sent = 0
for _, c in ipairs(w.browseCalls) do local b = c:match("MeowyBrowse%.add%(1, (%b[])") if b then local _, n = b:gsub('"i":', "") sent = sent + n end end
check("index: then the rest, slice by slice", sent, 300)
check("index: each server checked once", blacklistCalls, 300)
w.browseCalls = {}
w.post("browse")
w.run(0.3)
check("index: the blacklist's answers kept (no new checks on a refresh)", blacklistCalls, 300)
-- The Meowy console: the capture starts with the menu; meowy_console opens the
-- window, reads the lines, and a typed line runs as the console would run it.
w = world({ settings = ON, menu = true })
check("console: capture started", w.consoleStarts, 1)
w.console = { { id = 1, t = 1000, s = 0, c = -1, x = "hello" }, { id = 2, t = 2000, s = 3, c = -1, x = "[ERROR] boom" } }
w.concommands.meowy_console()
local consoleFrame
for _, p in ipairs(w.panels or {}) do if rawget(p, "meowyConsole") then consoleFrame = p end end
check("console: a window", consoleFrame ~= nil, true)
check("console: its lines read", w.consoleReads, 1)
local cmdEntry
for _, p in ipairs(w.panels or {}) do if p.class == "DTextEntry" and rawget(p, "OnEnter") then cmdEntry = p end end
check("console: a command line", cmdEntry ~= nil, true)
if cmdEntry then
	cmdEntry.GetValue = function() return 'net_graph 1; say "a; b"' end
	cmdEntry:OnEnter()
	check("console: the line run as typed, through the engine", w.consoleRuns and w.consoleRuns[#w.consoleRuns], 'net_graph 1; say "a; b"')
	w.noEngine = true
	local before = #w.commands
	cmdEntry:OnEnter()
	check("console: without the engine, each command through RunConsoleCommand", table.concat(w.commands, "/", before + 1), "net_graph 1/say a; b")
	w.noEngine = nil
	local recalled
	cmdEntry.SetText = function(_, v) recalled = v end
	cmdEntry:OnKeyCodeTyped(88)   -- Up
	check("console: Up recalls what was typed", recalled, 'net_graph 1; say "a; b"')
	-- `clear` empties this window: a mark is echoed first, so what came before
	-- it goes and what comes after stays; the game's console is cleared too.
	local copyAll
	for _, p in ipairs(w.panels or {}) do if p.class == "DButton" and p.text == "Copy" then copyAll = p end end
	local function shown() w.clipboard = nil copyAll.DoClick() return w.clipboard or "" end
	cmdEntry.GetValue = function() return "status; clear; echo after" end
	cmdEntry:OnEnter()
	local clearMark = w.consoleRuns[#w.consoleRuns]:match("^status;echo (__meowy_console_clear_%x+__);clear;echo after$")
	check("clear: the mark (with this start's own part), then the game's clear", clearMark ~= nil, true)
	-- A server printing the plain mark empties nothing.
	w.console[#w.console + 1] = { id = 3, t = 3000, s = 0, c = -1, x = "server line" }
	w.console[#w.console + 1] = { id = 4, t = 3000, s = 0, c = -1, x = "__meowy_console_clear__ " }
	w.now = w.now + 1
	consoleFrame.Think()
	check("clear: a server's plain mark empties nothing", shown():find("hello", 1, true) ~= nil, true)
	w.console[#w.console + 1] = { id = 5, t = 3000, s = 0, c = -1, x = "status output" }
	w.console[#w.console + 1] = { id = 6, t = 3000, s = 0, c = -1, x = (clearMark or "?") .. " " }
	w.console[#w.console + 1] = { id = 7, t = 3000, s = 0, c = -1, x = "after" }
	-- The same mark again (no clear typed for it): nothing more is emptied.
	w.console[#w.console + 1] = { id = 8, t = 3000, s = 0, c = -1, x = (clearMark or "?") .. " " }
	w.console[#w.console + 1] = { id = 9, t = 3000, s = 0, c = -1, x = "still here" }
	w.now = w.now + 1
	consoleFrame.Think()
	local after = shown()
	check("clear: the mark counts once per clear typed", after:find("still here", 1, true) ~= nil and after:find("after", 1, true) ~= nil, true)
	check("clear: what came before is gone", after:find("hello", 1, true) == nil and after:find("status output", 1, true) == nil, true)
	check("clear: what came after stays", after:find("after", 1, true) ~= nil, true)
	check("clear: the mark it waited for isn't shown; the extra one is just a line", select(2, after:gsub(clearMark or "?", "")), 1)
	-- Without the engine: emptied here.
	w.noEngine = true
	cmdEntry.GetValue = function() return "clear" end
	cmdEntry:OnEnter()
	w.noEngine = nil
	check("clear: without the engine, emptied here", shown(), "")
	-- showconsole leaves the window open, toggleconsole closes it; neither
	-- shows the game's console.
	local runs = #w.consoleRuns
	cmdEntry.GetValue = function() return "showconsole" end
	cmdEntry:OnEnter()
	check("showconsole: nothing sent", #w.consoleRuns, runs)
	check("showconsole: still open", consoleFrame.removed, nil)
	cmdEntry.GetValue = function() return "toggleconsole" end
	cmdEntry:OnEnter()
	check("toggleconsole: nothing sent", #w.consoleRuns, runs)
	check("toggleconsole: closed", consoleFrame.removed, true)
end
w.concommands.meowy_console_status()
check("console: status command", (w.logs or ""):find("console: spew function", 1, true) ~= nil, true)
-- Without the native part: nothing, quietly.
w = world({ settings = ON, menu = true })
check("console: capture once per start", w.consoleStarts, 1)
-- The console key: the game's console showing is hidden again and ours opens,
-- or closes when open; the key toggles it. Off, the game's console stays.
local function consoleWindow(ww)
	for _, p in ipairs(ww.panels or {}) do if rawget(p, "meowyConsole") and not p.removed then return p end end
end
w = world({ settings = ON, menu = true })
w.run(0.5)
check("console key: nothing while the game's console is shut", consoleWindow(w), nil)
w.stockConsole = true
w.run(0.2)
check("console key: the game's console hidden", table.concat(w.consoleRuns or {}, "|"):find("hideconsole", 1, true) ~= nil, true)
check("console key: ours opens", consoleWindow(w) ~= nil, true)
w.stockConsole = false
w.run(0.2)
w.stockConsole = true
w.run(0.2)
check("console key: again closes ours", consoleWindow(w), nil)
w.stockConsole = false
w = world({ settings = ON, menu = true, convars = { meowy_console_key = "0" } })
w.stockConsole = true
w.run(0.5)
check("console key off: the game's console left alone", w.consoleRuns, nil)
w = world({ settings = ON, menu = true, engineConVars = true })
w.concommands.meowy_settings()
local ckt = find(function(p) return p.meowyToggle == "console_key" end)
check("console key: a toggle in settings, on", ckt ~= nil and ckt.on, true)
if ckt then ckt:SetOn(false) end
check("console key: turned off through the console", w.convars.meowy_console_key, "0")
-- Typing in the console: the command list (cvarlist between two markers, kept
-- out of the window), Tab completes, the inspector resets, pins and history.
w = world({ settings = ON, menu = true, engineConVars = true })
w.consoleFiles = nil
w.concommands.meowy_console()
local listBegin, listEnd = table.concat(w.consoleRuns or {}, "|"):match("^echo (__meowy_cvars_begin_%x+__)|cvarlist|echo (__meowy_cvars_end_%x+__)$")
check("typing: the command list asked for (marks with this start's own part)", listBegin ~= nil and listEnd ~= nil, true)
w.console = {
	{ id = 0, t = 1, s = 0, c = -1, x = "__meowy_cvars_begin__ " },   -- a server printing the plain mark: just a line
	{ id = 1, t = 1, s = 0, c = -1, x = (listBegin or "?") .. " " },   -- echo adds a space
	{ id = 2, t = 1, s = 0, c = -1, x = "cvar list" },
	{ id = 3, t = 1, s = 0, c = -1, x = 'net_graph                                : 1        : , "a", "cl"      : Draw the network usage graph' },
	{ id = 4, t = 1, s = 0, c = -1, x = 'net_graphheight                          : 64       : , "a", "cl"      : Height of netgraph panel' },
	{ id = 5, t = 1, s = 0, c = -1, x = "retry                                    : cmd      :                  : Retry connection to last server." },
	{ id = 6, t = 1, s = 0, c = -1, x = (listEnd or "?") .. " " },
	{ id = 7, t = 1, s = 0, c = -1, x = "after the list" },
}
w.cvars.net_graph, w.cvarDefaults = "1", { net_graph = "0" }
local typed
for _, p in ipairs(w.panels or {}) do if p.class == "DTextEntry" and rawget(p, "OnEnter") then typed = p end end
local holderPanel
for _, p in ipairs(w.panels or {}) do if rawget(p, "meowyConsole") then holderPanel = p end end
holderPanel.Think()   -- reads the list
local text = "net_g"
typed.GetValue = function() return text end
typed.SetText = function(_, v) text = v end
typed.OnChange()
typed:OnKeyCodeTyped(67)   -- Tab
check("typing: Tab completes the best match", text, "net_graph ")
-- The pack's settings are hidden from cvarlist; settings.lua's list adds them.
text = "meowy_upd"
typed.OnChange()
typed:OnKeyCodeTyped(67)   -- Tab
check("typing: the pack's own (hidden) settings complete too", text, "meowy_updates ")
text = "net_g"
typed.OnChange()
typed:OnKeyCodeTyped(67)
typed.OnChange()
local resetButton
for _, p in ipairs(w.panels or {}) do if p.class == "DButton" and p.text == "Reset to default" then resetButton = p end end
check("typing: the inspector offers a reset", resetButton ~= nil, true)
if resetButton then resetButton.DoClick() end
check("typing: reset sets its default as one argument", w.commands[#w.commands], "net_graph 0")
-- A default with a quote or ";" in it (a server's convar can have any) gets no reset.
w.cvarDefaults = { net_graph = '0";bind w kill;"' }
typed.OnChange()
check("typing: no reset for a default that would be two commands", resetButton.visible, false)
local commandsBefore = #w.commands
resetButton.DoClick()
check("typing: and clicking it anyway sends nothing", #w.commands, commandsBefore)
w.cvarDefaults = { net_graph = "0" }
-- Pins: "+ Pin" pins what's typed; a pin runs; right-click unpins; kept in a file.
local function pinChip(label)
	local found
	for _, p in ipairs(w.panels or {}) do if rawget(p, "meowyPin") == label and not p.removed then found = p end end
	return found
end
text = "retry"
pinChip("+").DoClick()
check("pins: saved", w.consoleFiles and w.consoleFiles.pins, "retry")
check("pins: shown", pinChip("retry") ~= nil, true)
pinChip("retry").DoClick()
check("pins: a click runs it", w.consoleRuns[#w.consoleRuns], "retry")
pinChip("retry").DoRightClick()
check("pins: right-click unpins", w.consoleFiles.pins, "")
-- History: kept between starts; Up recalls the last; Ctrl+R lists them.
check("history: what was run is saved", (w.consoleFiles.history or ""):find("retry", 1, true) ~= nil, true)
-- A password or rcon line runs, but isn't kept, and its echo hides the secret.
text = 'connect 1.2.3.4:27015; password "hunter2"'
typed:OnEnter()
check("history: a password runs", w.consoleRuns[#w.consoleRuns], 'connect 1.2.3.4:27015; password "hunter2"')
text = "rcon_password hunter2"
typed:OnEnter()
check("history: secrets aren't saved", (w.consoleFiles.history or ""):find("hunter2", 1, true), nil)
local copyButton
for _, p in ipairs(w.panels or {}) do if p.class == "DButton" and p.text == "Copy" and not p.removed then copyButton = p end end
w.clipboard = nil
copyButton.DoClick()
check("history: the echo hides it", (w.clipboard or ""):find("hunter2", 1, true), nil)
check("history: and shows the command", (w.clipboard or ""):find("] rcon_password ********", 1, true) ~= nil, true)
-- Save: the real path on the clipboard, the file named in the note.
local saveButton
for _, p in ipairs(w.panels or {}) do if p.class == "DButton" and p.text == "Save" and not p.removed then saveButton = p end end
saveButton.DoClick()
check("save: the real path copied", w.clipboard, "C:\\Users\\Ann\\AppData\\Local\\MeowyClientPack\\logs\\console_2026-11-07_16-00-00.txt")
w = world({ settings = ON, menu = true, consoleFiles = { history = "first\nrcon_password old\nsecond", pins = 'status\nbind k "rcon_password old"' } })
w.concommands.meowy_console()
local recallEntry, shown
for _, p in ipairs(w.panels or {}) do if p.class == "DTextEntry" and rawget(p, "OnEnter") then recallEntry = p end end
recallEntry.SetText = function(_, v) shown = v end
recallEntry:OnKeyCodeTyped(88)   -- Up
check("history: kept from the last start", shown, "second")
check("history: an older version's secret lines dropped", w.consoleFiles.history, "first\nsecond")
check("pins: an older version's secret pins dropped", w.consoleFiles.pins, "status")
local savedPin
for _, p in ipairs(w.panels or {}) do if rawget(p, "meowyPin") == "status" then savedPin = p end end
check("pins: kept from the last start", savedPin ~= nil, true)-- Reading the console: dividers at a join, in game and leaving; the right-click
-- menu; selected lines copied.
w = world({ settings = ON, menu = true })
w.console = { { id = 1, t = 1000, s = 0, c = -1, x = "before" }, { id = 2, t = 2000, s = 3, c = -1, x = "[ERROR] addons/foo/lua/autorun/cl_foo.lua:12: boom" } }
w.loading = true
w.run(0.2)
w.state, w.address, w.loading, w.inGame = "ours", OURS, false, true
w.run(0.2)
w.inGame, w.state = false, "none"
w.run(0.2)
-- meowy_console right after a join (a server's queued command after its
-- `disconnect`) or during one doesn't open it; at the main menu it does.
local function consoleOpen()
	for _, p in ipairs(w.panels or {}) do if rawget(p, "meowyConsole") and not p.removed then return true end end
	return false
end
w.concommands.meowy_console()
check("meowy_console: not just after a join", consoleOpen(), false)
w.run(2)
w.concommands.meowy_console()
check("meowy_console: at the main menu it opens", consoleOpen(), true)
local function panelWith(field, value)
	for _, p in ipairs(w.panels or {}) do
		if rawget(p, field) ~= nil and (value == nil or rawget(p, field) == value) and not p.removed then return p end
	end
end
local copyButton
for _, p in ipairs(w.panels or {}) do if p.class == "DButton" and p.text == "Copy" then copyButton = p end end
copyButton.DoClick()
local copiedAll = w.clipboard or ""
check("markers: a join", copiedAll:find("Joining a server", 1, true) ~= nil or copiedAll:find("Joining " .. OURS, 1, true) ~= nil, true)
check("markers: in game", copiedAll:find("In game on " .. OURS, 1, true) ~= nil, true)
check("markers: leaving", copiedAll:find("Left the server", 1, true) ~= nil, true)
check("markers: in order", (copiedAll:find("before", 1, true) or 99) < (copiedAll:find("Joining", 1, true) or 0), true)
-- With the window shut, a join reads no lines (only the newest id, for the
-- dividers); opened later, it reads them all once, with the dividers between
-- the right lines; closed, its lines go; opened again, they're all back.
do
	local cw = world({ settings = ON, menu = true })
	local function add(from, to, what)
		for i = from, to do cw.console[#cw.console + 1] = { id = i, t = i * 1000, s = 0, c = -1, x = what .. " " .. i } end
	end
	cw.console = {}
	add(1, 10, "menu")
	cw.run(0.2)
	cw.consoleReadMax = {}
	cw.loading = true
	cw.run(0.2)
	add(11, 20, "join")
	cw.state, cw.address, cw.loading, cw.inGame = "ours", OURS, false, true
	cw.run(0.2)
	add(21, 25, "game")
	cw.inGame, cw.state = false, "none"
	cw.run(0.2)
	local many = 0
	for _, m in ipairs(cw.consoleReadMax) do if (m or 0) > 1 then many = many + 1 end end
	check("console shut: a join reads no lines", many .. "/" .. #cw.consoleReadMax, "0/3")
	cw.run(2.5)
	local function copyAll()
		local button
		for _, p in ipairs(cw.panels or {}) do if p.class == "DButton" and p.text == "Copy" and not p.removed then button = p end end
		cw.clipboard = nil
		button.DoClick()
		return cw.clipboard or ""
	end
	local function before(text, a, b)
		local i, j = text:find(a, 1, true), text:find(b, 1, true)
		return i ~= nil and j ~= nil and i < j
	end
	cw.consoleReadMax = {}
	cw.concommands.meowy_console()
	check("console opened: every line read once", cw.consoleReadMax[#cw.consoleReadMax], 50000)
	local all = copyAll()
	check("console opened: the join's divider after the menu's lines", before(all, "menu 10", "Joining") and before(all, "Joining", "join 11"), true)
	check("console opened: in game after the join's lines", before(all, "join 20", "In game on") and before(all, "In game on", "game 21"), true)
	check("console opened: leaving at the end", before(all, "game 25", "Left the server"), true)
	local holderPanel
	for _, p in ipairs(cw.panels or {}) do if rawget(p, "meowyConsole") and not p.removed then holderPanel = p end end
	holderPanel:Remove()
	add(26, 27, "later")
	cw.run(0.5)
	cw.consoleReadMax = {}
	cw.run(0.5)
	check("console closed: nothing read", #cw.consoleReadMax, 0)
	cw.concommands.meowy_console()
	all = copyAll()
	check("console opened again: the history and dividers back", before(all, "menu 1", "Joining") and before(all, "Joining", "join 11")
		and before(all, "join 20", "In game on") and before(all, "game 25", "Left the server") and before(all, "Left the server", "later 27"), true)
	local _, joins = all:gsub("Joining", "")
	check("console opened again: each divider once", joins, 1)
end
-- The overlay keeps its own few lines as they're read (small reads with the
-- window shut), and draws only those: mode 1 warnings and errors, 2 every line.
do
	local ow = world({ settings = ON, menu = true, convars = { meowy_console_overlay = "1" } })
	local drawn = {}
	ow.env.draw.SimpleText = function(t) drawn[#drawn + 1] = t end
	local now = os.time() * 1000
	ow.console = {}
	for i = 1, 30 do
		ow.console[i] = { id = i, t = now, s = (i % 10 == 0) and 1 or 0, c = -1, x = ((i % 10 == 0) and "Warning: w" or "plain ") .. i }
	end
	ow.inGame, ow.state, ow.address = true, "ours", OURS
	ow.consoleReadMax = {}
	local function frame()
		ow.now = ow.now + 0.3
		drawn = {}
		ow.fire("DrawOverlay")
		ow.fire("DrawOverlay")   -- the setting is read on the first, the lines on the next
		return table.concat(drawn, "|")
	end
	frame()
	local shown = frame()
	check("overlay 1: only warnings and errors", shown:find("Warning: w10", 1, true) ~= nil and shown:find("Warning: w30", 1, true) ~= nil
		and shown:find("plain", 1, true) == nil, true)
	local big = 0
	for _, m in ipairs(ow.consoleReadMax) do if (m or 0) > 200 then big = big + 1 end end
	check("overlay: small reads with the window shut", big, 0)
	ow.convars.meowy_console_overlay = "2"
	ow.console[31] = { id = 31, t = now, s = 0, c = -1, x = "plain 31" }
	frame()
	shown = frame()
	check("overlay 2: every line, the newest", shown:find("plain 31", 1, true) ~= nil and shown:find("plain 21", 1, true) == nil, true)
end
-- The log panel (the one with keys of its own).
local logP = panelWith("OnKeyCodePressed")
for _, p in ipairs(w.panels or {}) do if p.class == "DPanel" and rawget(p, "OnKeyCodePressed") then logP = p end end
logP.GetWide, logP.GetTall = function() return 800 end, function() return 400 end
panelWith("meowyConsole"):PerformLayout(1000, 700)   -- the scroll worked out again with that height
logP.CursorPos = function() return 50, 15 end   -- the first row
logP:OnMousePressed(108)   -- right-click
local items = {}
for _, p in ipairs(w.panels or {}) do if rawget(p, "meowyMenuItem") and not p.removed then items[#items + 1] = p.meowyMenuItem end end
check("menu: on a line", table.concat(items, "|"), "Copy line|Search for this|Only lines like this")
local item = panelWith("meowyMenuItem", "Copy line")
item.DoClick()
check("menu: copy line", w.clipboard, "before")
-- A line with a Lua file: which addon has it.
logP.CursorPos = function() return 50, 35 end   -- the second row
w.consoleRuns = {}
logP:OnMousePressed(108)
local which = panelWith("meowyMenuItem", "Which addon has cl_foo.lua")
check("menu: which addon has a file", which ~= nil, true)
if which then which.DoClick() end
check("menu: asks the game (whereis)", w.consoleRuns[#w.consoleRuns], "whereis addons/foo/lua/autorun/cl_foo.lua")
-- Select two lines, Ctrl+C.
logP.CursorPos = function() return 50, 15 end
logP:OnMousePressed(107)
w.shift = true
logP.CursorPos = function() return 50, 35 end
logP:OnMousePressed(107)
w.shift = false
w.ctrl = true
logP:OnKeyCodePressed(13)   -- C
w.ctrl = false
check("select: two lines copied", select(2, (w.clipboard or ""):gsub("\n", "")) + 1, 2)
-- Errors: OnLuaError recorded by addon; the Errors tab lists them; a report is
-- copied with paths hidden; an addon can be disabled at the menu (asked first).
w = world({ settings = ON, menu = true })
w.env.steamworks.SetShouldMountAddon = function(id, on) w.mounted = { id, on } end
w.env.steamworks.ApplyAddons = function() w.applied = true end
w.fire("OnLuaError", "lua/autorun/cl_foo.lua:12: attempt to index a nil value", "client",
	{ { File = "C:\\Users\\Jane\\gm\\lua\\autorun\\cl_foo.lua", Line = 12, Function = "Draw" } }, "Foo HUD", "123456")
w.fire("OnLuaError", "lua/autorun/cl_foo.lua:12: attempt to index a nil value", "client", {}, "Foo HUD", "123456")
w.concommands.meowy_console()
local errTab
for _, p in ipairs(w.panels or {}) do if rawget(p, "meowyTab") == "errors" then errTab = p end end
check("errors: a tab", errTab ~= nil, true)
errTab.DoClick()
local reportButton, disableButton
for _, p in ipairs(w.panels or {}) do
	if rawget(p, "meowyReport") then reportButton = p end
	if rawget(p, "meowyDisable") == "123456" then disableButton = p end
end
check("errors: one card for the repeated error", reportButton ~= nil, true)
reportButton.DoClick()
local report = w.clipboard or ""
check("errors: the report names the addon", report:find("Foo HUD (Workshop 123456", 1, true) ~= nil, true)
check("errors: counted twice", report:find("2x, first", 1, true) ~= nil, true)
check("errors: the stack", report:find("1. Draw - ", 1, true) ~= nil, true)
check("errors: paths hidden", report:find("Jane", 1, true) == nil and report:find("<path>", 1, true) ~= nil, true)
check("errors: disable offered at the menu", disableButton ~= nil, true)
if disableButton then disableButton.DoClick() end
check("errors: disabling asks first", w.mounted, nil)

-- Sound follows Windows' default output: snd_restart 1.5 s after a change, not
-- while a join loads, at most once every 10 s.
local function restarts(w) local n = 0 for _, l in ipairs(w.consoleRuns or {}) do if l == "snd_restart" then n = n + 1 end end return n end
w = world({ settings = ON, menu = true })
w.run(2)
check("audio: nothing changed, nothing run", restarts(w), 0)
w.audioChanges = 1
w.run(1)
check("audio: not at once", restarts(w), 0)
w.run(1)
check("audio: restarted 1.5 s after the change", restarts(w), 1)
w.audioChanges = 2
w.run(3)
check("audio: another change within 10 s waits", restarts(w), 1)
w.run(8)
check("audio: then restarted once more", restarts(w), 2)
w.run(20)
check("audio: once per change", restarts(w), 2)
w.loading, w.audioChanges = true, 3
w.run(3)
check("audio: not while a join loads", restarts(w), 2)
w.loading = false
w.run(10)
check("audio: after the join", restarts(w), 3)
w = world({ settings = ON, menu = true, convars = { meowy_audio_follow = "0" } })
w.run(1)
w.audioChanges = 1
w.run(15)
check("audio: off, never restarted", restarts(w), 0)
w = world({ settings = ON, menu = true, noAudio = true })
w.run(5)
check("audio: can't be watched, asked once", w.audioAsks, 1)
-- The settings guard: a session from a join's start until a few seconds back
-- at the menu (not reconnecting); what changed is listed, put back in one click.
local function guardSession(w, changes, opts)
	opts = opts or {}
	w.cvars.mat_specular, w.cvars.r_3dsky, w.cvars.cl_interp = "1", "1", opts.interp or "0.1"
	w.otherNow = opts.address or "1.2.3.4:27015"
	w.state, w.loading, w.inGame = "other", true, false
	w.run(1)
	for k, v in pairs(changes) do w.cvars[k] = v end   -- the server's Lua
	w.loading, w.inGame = false, true
	w.env.meowy.JoiningName = opts.name or "Foo RP"
	w.run(2)
	w.cut()
	w.consoleRuns = {}
end
-- The newest prompt's title (an answered prompt's text panels stay in w.panels).
local function promptTitle(w)
	for i = #(w.panels or {}), 1, -1 do
		local p = w.panels[i]
		if not p.removed and type(p.text) == "string" and p.text:find("changed while you were on", 1, true) then return p.text end
	end
end
-- How many guard prompts were shown so far.
local function promptCount(w)
	local n = 0
	for _, p in ipairs(w.panels or {}) do
		if type(p.text) == "string" and p.text:find("changed while you were on", 1, true) then n = n + 1 end
	end
	return n
end
w = world({ settings = ON, menu = true })
check("settings backup: a copy at start", w.backups, 1)
guardSession(w, { mat_specular = "0", r_3dsky = "0" })
w.run(1)
check("settings guard: not at once (it could be reconnecting)", promptTitle(w), nil)
w.run(3)
check("settings guard: names the server and how many", promptTitle(w), "2 settings changed while you were on Foo RP")
check("settings guard: unanswered, it's kept on disk (a quit now asks again next start)", (w.menuFiles.settings_guard_session or ""):find("part 1.2.3.4:27015 ", 1, true) ~= nil, true)
local note = find(function(p) return type(p.text) == "string" and p.text:find("Keep leaves them all", 1, true) ~= nil end)
check("settings guard: says your own changes show too", note ~= nil, true)
local listed = find(function(p) return type(p.text) == "string" and p.text:find("Specular reflections (mat_specular): 1, now 0", 1, true) ~= nil end)
check("settings guard: lists each change", listed ~= nil, true)
w.click("Put back")
local ran = table.concat(w.consoleRuns, "|")
check("settings guard: put back", ran, "mat_specular 1|r_3dsky 1")
check("settings guard: answered, the file's gone", w.menuFiles.settings_guard_session, nil)
-- Keep: nothing run.
w = world({ settings = ON, menu = true })
guardSession(w, { mat_specular = "0" })
w.run(4)
w.click("Keep")
check("settings guard: Keep runs nothing", #w.consoleRuns, 0)
-- Nothing changed: no prompt.
w = world({ settings = ON, menu = true })
guardSession(w, {})
w.run(5)
check("settings guard: nothing changed, no prompt", promptTitle(w), nil)
-- Reconnecting in between: one session, one prompt at its end.
w = world({ settings = ON, menu = true })
guardSession(w, { r_3dsky = "0" })
w.run(1)
w.state, w.loading = "other", true
w.run(1)
w.cvars.mat_specular = "0"
w.loading, w.inGame = false, true
w.run(2)
w.cut()
w.run(1)
check("settings guard: a reconnect keeps the session going", promptTitle(w), nil)
w.run(3)
check("settings guard: both changes, at the end", promptTitle(w), "2 settings changed while you were on Foo RP")
-- Always put back for that server: next time without asking. The list is the
-- pack's own file, never a convar (any server's Lua can read convars).
w = world({ settings = ON, menu = true })
guardSession(w, { mat_specular = "0" })
w.run(4)
w.click("Always put back here")
check("settings guard: always: put back now", table.concat(w.consoleRuns, "|"), "mat_specular 1")
check("settings guard: always: the server remembered, in the pack's file", w.menuFiles.settings_guard_always, "1.2.3.4:27015")
check("settings guard: always: no convar holds it", w.convars.meowy_settings_guard_always, nil)
guardSession(w, { mat_specular = "0" })
w.run(4)
check("settings guard: always: put back next time", table.concat(w.consoleRuns, "|"), "mat_specular 1")
guardSession(w, { mat_specular = "0" }, { address = "5.6.7.8:27015", name = "Bar RP" })
w.run(4)
check("settings guard: always: other servers still ask", promptTitle(w), "1 setting changed while you were on Bar RP")
w.click("Keep")
-- Taken off the list (Meowy settings' Remove, or the console after a prompt): asked again.
-- A server can run the command too, so it does nothing in game, nor without the click.
w.state, w.otherNow, w.inGame = "other", "1.2.3.4:27015", true
w.run(1)
w.concommands.meowy_settings_guard_forget(nil, nil, nil, "1.2.3.4 : 27015")
check("settings guard: forget: refused in game", w.menuFiles.settings_guard_always, "1.2.3.4:27015")
w.cut()
w.concommands.meowy_settings_guard_forget(nil, nil, nil, "1.2.3.4 : 27015")
check("settings guard: forget: refused right after leaving a server", find(function(p) return type(p.text) == "string" and p.text:find("Ask again about", 1, true) ~= nil end), nil)
w.run(5)
for _ = 1, 5 do if promptTitle(w) then w.click("Keep") end w.run(1) end   -- that short session's own prompt
w.concommands.meowy_settings_guard_forget(nil, nil, nil, "1.2.3.4 : 27015")
check("settings guard: forget: not without the player's click", w.menuFiles.settings_guard_always, "1.2.3.4:27015")
check("settings guard: forget: asks first", w.click("Ask again"), true)
check("settings guard: forget: off the list", w.menuFiles.settings_guard_always, nil)
guardSession(w, { mat_specular = "0" })
w.run(4)
check("settings guard: forget: asked again", promptTitle(w), "1 setting changed while you were on Foo RP")
w.click("Keep")
-- Meowy settings: the always list, each server with Remove.
w = world({ settings = ON, menu = true, menuFiles = { settings_guard_always = "1.2.3.4:27015\n5.6.7.8:27015" } })
w.env.MeowyClientPackOpenSettings()
local rowFor = find(function(p) return p.text == "5.6.7.8:27015" end)
check("settings window: lists the servers always put back", rowFor ~= nil, true)
check("settings window: each with Remove", w.click("Remove"), true)
check("settings window: Remove takes one off", w.menuFiles.settings_guard_always, "1.2.3.4:27015")
check("settings window: the guard's own switch", find(function(p) return p.meowyToggle == "settings_guard" end) ~= nil, true)
-- 1.7.0's list, in the convar meowy_settings_guard_always (menu_settings.txt): moved
-- into the file once, and the line taken out.
w = world({ settings = ON, menu = true, menuSettings = "meowy_menu=1\nmeowy_settings_guard_always=1.2.3.4:27015 5.6.7.8:27015\nmeowy_party=1" })
check("settings guard: 1.7.0's list moved to the file", w.menuFiles.settings_guard_always, "1.2.3.4:27015\n5.6.7.8:27015")
check("settings guard: and out of menu_settings.txt", w.menuSettings, "meowy_menu=1\nmeowy_party=1")
-- Server A, then B without the menu in between (a party follow): each answers for its own.
w = world({ settings = ON, menu = true })
w.cvars.mat_specular, w.cvars.r_3dsky, w.cvars.mat_picmip = "1", "1", "0"
w.otherNow, w.state, w.loading = "1.2.3.4:27015", "other", true
w.run(1)
w.loading, w.inGame = false, true
w.env.meowy.JoiningName = "Foo RP"
w.run(1)
w.cvars.mat_specular = "0"   -- A's Lua
w.otherNow, w.state, w.inGame, w.loading = OURS, "ours", false, true
w.run(1)
w.loading, w.inGame = false, true
w.env.meowy.JoiningName = "Meowy Network"
w.run(1)
w.cvars.r_3dsky = "0"   -- the player's FPS Booster on ours
w.cut()
w.run(5)
check("settings guard: hop: the first server's changes asked about, under its name", promptTitle(w), "1 setting changed while you were on Foo RP")
w.click("Put back")
check("settings guard: hop: only that server's change put back", table.concat(w.consoleRuns, "|"), "mat_specular 1")
w.run(2)
check("settings guard: hop: ours isn't second-guessed", promptCount(w), 1)
-- The other way round: ours, then a server always put back. Ours's changes stay.
w = world({ settings = ON, menu = true, menuFiles = { settings_guard_always = "1.2.3.4:27015" } })
w.cvars.mat_specular, w.cvars.r_3dsky = "1", "1"
w.otherNow, w.state, w.loading = OURS, "ours", true
w.run(1)
w.loading, w.inGame = false, true
w.run(1)
w.cvars.r_3dsky = "0"   -- the player's FPS Booster on ours
w.otherNow, w.state, w.inGame, w.loading = "1.2.3.4:27015", "other", false, true
w.run(1)
w.loading, w.inGame = false, true
w.run(1)
w.cvars.mat_specular = "0"   -- B's Lua
w.cut()
w.consoleRuns = {}
w.run(5)
check("settings guard: hop: B's change put back, ours's kept", table.concat(w.consoleRuns, "|"), "mat_specular 1")
check("settings guard: hop: nothing asked", promptTitle(w), nil)
-- The game closed on a server (a quit from in game, a crash): the session was
-- on disk, and the next start asks about what was saved.
w = world({ settings = ON, menu = true })
w.cvars.mat_specular, w.cvars.r_3dsky = "1", "1"
w.otherNow, w.state, w.loading = "1.2.3.4:27015", "other", true
w.run(1)
w.loading, w.inGame = false, true
w.env.meowy.JoiningName = "Foo RP"
w.run(1)
local onDisk = w.menuFiles.settings_guard_session
check("settings guard: the session kept on disk while it runs", onDisk ~= nil and onDisk:find("cur 1.2.3.4:27015 1000000 Foo RP", 1, true) ~= nil, true)
w = world({ settings = ON, menu = true, menuFiles = { settings_guard_session = onDisk } })
w.cvars.mat_specular, w.cvars.r_3dsky = "0", "1"   -- config.cfg, saved at the quit with the server's change
w.run(4)
check("settings guard: next start: not before config.cfg has run", promptTitle(w), nil)
w.run(6)
check("settings guard: next start: asked about the server's change", promptTitle(w), "1 setting changed while you were on Foo RP")
check("settings guard: next start: says the game closed there", find(function(p) return type(p.text) == "string" and p.text:find("The game closed while you were there", 1, true) ~= nil end) ~= nil, true)
w.click("Put back")
check("settings guard: next start: put back, and config.cfg written at once (a crash can't bring them back)", table.concat(w.consoleRuns or {}, "|"), "mat_specular 1|host_writeconfig")
check("settings guard: next start: the file's gone once answered", w.menuFiles.settings_guard_session, nil)
-- Even for a server always put back: a leftover is asked about, never put back on its own
-- (the player may have changed things since).
w = world({ settings = ON, menu = true, menuFiles = { settings_guard_session = onDisk, settings_guard_always = "1.2.3.4:27015" } })
w.cvars.mat_specular, w.cvars.r_3dsky = "0", "1"
w.run(10)
check("settings guard: leftover, always-listed: asked, not put back", promptTitle(w) ~= nil and #(w.consoleRuns or {}) == 0, true)
-- Over a week old (the pack didn't start with the game for a while): dropped.
w = world({ settings = ON, menu = true, menuFiles = { settings_guard_session = onDisk }, osTime = 1000000 + 8 * 86400 })
w.cvars.mat_specular, w.cvars.r_3dsky = "0", "1"
w.run(10)
check("settings guard: a leftover over a week old is dropped", promptTitle(w), nil)
check("settings guard: and said so", (w.logs or ""):find("over a week old", 1, true) ~= nil, true)
-- Only what config.cfg keeps counts after a restart: the rest is back to its default anyway.
w = world({ settings = ON, menu = true, engineConVars = true, menuFiles = { settings_guard_session = onDisk } })
w.cvars.mat_specular = "0"
w.env.GetConVar = function(n) return { IsFlagSet = function(_, flag) return n ~= "mat_specular" end, GetBool = function() return false end, GetString = function() return w.cvars[n] end } end
w.run(10)
check("settings guard: next start: a setting the game doesn't save isn't asked about", promptTitle(w), nil)
-- Nothing changed by the time of the next start (a crash: nothing saved).
w = world({ settings = ON, menu = true, menuFiles = { settings_guard_session = onDisk } })
w.cvars.mat_specular, w.cvars.r_3dsky = "1", "1"
w.run(10)
check("settings guard: next start: nothing saved, nothing asked", promptTitle(w), nil)
check("settings guard: next start: the file's gone anyway", w.menuFiles.settings_guard_session, nil)
-- Started straight into a join (a Steam join link): the leftover is settled first.
w = world({ settings = ON, menu = true, menuFiles = { settings_guard_session = onDisk } })
w.cvars.mat_specular, w.cvars.r_3dsky = "0", "1"
w.otherNow, w.state, w.loading = "5.6.7.8:27015", "other", true
w.run(1)
w.loading, w.inGame = false, true
w.run(2)
w.cut()
w.run(5)
check("settings guard: leftover settled at a join, asked at the menu", promptTitle(w), "1 setting changed while you were on Foo RP")
-- A value that isn't a plain number is never run back.
w = world({ settings = ON, menu = true })
guardSession(w, { cl_interp = "0.0152" }, { interp = "0;quit" })
w.run(4)
w.click("Put back")
check("settings guard: only plain numbers run", #w.consoleRuns, 0)
-- Off: no prompt.
w = world({ settings = ON, menu = true, convars = { meowy_settings_guard = "0" } })
guardSession(w, { mat_specular = "0" })
w.run(5)
check("settings guard: off, no prompt", promptTitle(w), nil)
-- Meowy Network's own server: its FPS Booster is the player's own choice, not second-guessed.
w = world({ settings = ON, menu = true })
guardSession(w, { mat_specular = "0", r_3dsky = "0" }, { address = OURS, name = "Meowy Network" })
w.run(5)
check("settings guard: our own server, no prompt", promptTitle(w), nil)
check("settings guard: our own server, nothing put back", #w.consoleRuns, 0)
-- A join cut short while loading (never in game): the server is still named.
w = world({ settings = ON, menu = true })
w.cvars.cl_new_impact_effects = "0"
w.otherNow, w.state, w.loading = "5.6.7.8:27015", "other", true
w.env.meowy.JoiningName = "Bar RP"
w.run(1)
w.cvars.cl_new_impact_effects = "1"
w.run(1)
w.state, w.loading = "none", false
w.run(5)
check("settings guard: a join cut short still names the server", promptTitle(w), "1 setting changed while you were on Bar RP")
-- The copies in Meowy settings: the newest few, each with Put back, asked first.
do
	local saved = w
	w = world({ settings = ON, menu = true })
	w.backupList = {}
	for i = 1, 7 do w.backupList[i] = { name = ("config-2026110%d-120000.cfg"):format(8 - i), when = ("2026-11-0%d 12:00:00"):format(8 - i), size = 100 } end
	w.run(3)
	w.concommands.meowy_settings()
	local rows = {}
	for _, p in ipairs(w.panels) do if p.meowyBackup and not p.removed then rows[#rows + 1] = p end end
	check("backups list: the five newest", #rows, 5)
	check("backups list: the newest first, and marked", rows[1].text.text, "2026-11-07 12:00:00  (the newest)")
	check("backups list: the fifth", rows[5].text.text .. " " .. rows[5].meowyBackup, "2026-11-03 12:00:00 config-20261103-120000.cfg")
	check("backups list: the older ones are a line, not rows", find(function(p)
		return type(p.text) == "string" and p.text:find("2 older copies", 1, true) ~= nil end) ~= nil, true)
	rows[5].button.DoClick()
	w.run(1)
	check("backups list: a click asks first", w.restored, nil)
	check("backups list: for that copy", find(function(p)
		return type(p.text) == "string" and p.text:find("Put back your settings from 2026-11-03 12:00:00?", 1, true) ~= nil end) ~= nil, true)
	w.click("Put back")
	w.run(1)
	check("backups list: then that copy goes back", w.restored, "config-20261103-120000.cfg")

	-- On a server: no put-back, it says to leave first.
	w = world({ settings = ON, menu = true })
	w.backupList = { { name = "config-20261107-120000.cfg", when = "2026-11-07 12:00:00", size = 100 } }
	w.run(3)
	w.concommands.meowy_settings()
	w.inGame = true
	local one
	for _, p in ipairs(w.panels) do if p.meowyBackup and not p.removed then one = p end end
	one.button.DoClick()
	w.run(1)
	check("backups list: on a server, it says to leave first", find(function(p)
		return type(p.text) == "string" and p.text == "Leave the server first" end) ~= nil, true)
	check("backups list: and nothing goes back", w.restored, nil)

	-- None yet.
	w = world({ settings = ON, menu = true })
	w.backupList = {}
	w.run(3)
	w.concommands.meowy_settings()
	local head = find(function(p) return p.meowyBackups == "head" end)
	check("backups list: none yet, said so", head ~= nil and head.text:find("No copies of your settings and binds yet", 1, true) ~= nil, true)
	w = saved
end
-- The copies' commands. A copy goes back only at the main menu, and only after
-- a prompt the player answers there: a server's Lua can run the command too.
w = world({ settings = ON, menu = true })
w.backupList = { { name = "config-20261107-120000.cfg", when = "2026-11-07 12:00:00", size = 100 } }
w.run(3)
local backupsBefore = w.backups
w.consoleRuns = {}
w.concommands.meowy_settings_restore(nil, nil, { "1" })
w.run(1)
check("settings restore: nothing without the player's click", w.restored, nil)
check("settings restore: asks first", find(function(p) return type(p.text) == "string" and p.text:find("Put back your settings from 2026-11-07 12:00:00?", 1, true) ~= nil end) ~= nil, true)
w.click("Put back")
w.run(1)
check("settings restore: that copy", w.restored, "config-20261107-120000.cfg")
local restoreRuns = table.concat(w.consoleRuns, "|")
local wrote, execd = restoreRuns:find("host_writeconfig", 1, true), restoreRuns:find("exec meowy_restore.cfg", 1, true)
check("settings restore: the settings now saved and copied first", wrote ~= nil and execd ~= nil and wrote < execd, true)
check("settings restore: a copy of them made", w.backups, backupsBefore + 1)
-- meowy_restore.cfg goes once the game has run it: when its last line,
-- meowy_restore_done, runs (not before, however many frames pass).
w.run(5)
check("settings restore: meowy_restore.cfg kept until its last line runs", w.restoreFile, true)
w.concommands.meowy_restore_done()
check("settings restore: removed when its last line runs", w.restoreFile, false)
local removes = w.restoreRemoves
w.concommands.meowy_restore_done()   -- again, or a server running it: nothing under way, nothing done
check("settings restore: the marker with no restore under way does nothing", w.restoreRemoves, removes)
w.restored = nil
w.concommands.meowy_settings_restore(nil, nil, { "9" })
w.run(1)
check("settings restore: a number that isn't listed does nothing", w.restored, nil)
-- In game, or a server that disconnects first in the same breath: refused, no prompt.
local asks = function() local n = 0 for _, p in ipairs(w.panels) do if type(p.text) == "string" and p.text:find("Put back your settings from", 1, true) then n = n + 1 end end return n end
local asksBefore = asks()
w.state, w.address, w.inGame = "ours", OURS, true
w.run(1)
w.concommands.meowy_settings_restore(nil, nil, { "1" })
check("settings restore: refused in game", asks(), asksBefore)
w.cut()   -- the server's queued disconnect, then the command, before a frame passes
w.concommands.meowy_settings_restore(nil, nil, { "1" })
check("settings restore: refused right after leaving a server", asks(), asksBefore)
-- The oldest of 10 copies: written out before the settings now are copied
-- (that copy is an 11th, and the oldest is dropped).
local ten = {}
for i = 1, 10 do ten[i] = { name = string.format("config-202611%02d-120000.cfg", 11 - i), when = "day " .. (11 - i), size = 100 } end
w = world({ settings = ON, menu = true, backupList = ten })
w.run(3)
local oldest = w.backupList[10].name
w.concommands.meowy_settings_restore(nil, nil, { "10" })
w.click("Put back")
w.run(1)
check("settings restore: the oldest of ten still puts back", w.restored, oldest)
check("settings restore: and runs", (table.concat(w.consoleRuns or {}, "|")):find("exec meowy_restore.cfg", 1, true) ~= nil, true)
check("no Lua errors", w.errors, nil)
-- One left behind (the game closed between the exec and its removal): gone at start.
w = world({ settings = ON, menu = true, restoreFile = true })
check("settings restore: a meowy_restore.cfg left behind is removed at start", w.restoreFile, false)
check("settings restore: at start, before any frame", w.restoreRemovedFrame, 0)
-- The settings now can't be copied: nothing is run, and the written file goes at once.
w = world({ settings = ON, menu = true })
w.backupList = { { name = "config-20261107-120000.cfg", when = "2026-11-07 12:00:00", size = 100 } }
w.run(3)
w.backupFails, w.consoleRuns = true, {}
w.concommands.meowy_settings_restore(nil, nil, { "1" })
w.click("Put back")
w.run(1)
check("settings restore: no copy of the settings now, nothing run", (table.concat(w.consoleRuns, "|")):find("exec meowy_restore.cfg", 1, true), nil)
check("settings restore: no copy of the settings now, the file written is removed", w.restoreFile, false)
-- The marker never runs (the console held up): removed after 30 s anyway.
w = world({ settings = ON, menu = true })
w.backupList = { { name = "config-20261107-120000.cfg", when = "2026-11-07 12:00:00", size = 100 } }
w.run(3)
w.concommands.meowy_settings_restore(nil, nil, { "1" })
w.click("Put back")
w.run(29)
check("settings restore: kept while the marker may still run", w.restoreFile, true)
w.run(2)
check("settings restore: removed after 30 s without the marker", w.restoreFile, false)
check("no Lua errors", w.errors, nil)

-- Servers A then B, back to back, both changing the same setting (the player
-- had 0, A set 2, B set 5): B answers for 2 -> 5, then A for 0 -> 2.
local function hopTwice(w)
	w.applyConsole = true
	w.cvars.mat_picmip = "0"
	w.otherNow, w.state, w.loading = "1.1.1.1:27015", "other", true
	w.env.meowy.JoiningName = "A RP"
	w.run(1)
	w.loading, w.inGame = false, true
	w.run(1)
	w.cvars.mat_picmip = "2"   -- A's Lua
	w.otherNow, w.inGame, w.loading = "2.2.2.2:27015", false, true
	w.run(1)
	w.env.meowy.JoiningName = "B RP"
	w.loading, w.inGame = false, true
	w.run(1)
	w.cvars.mat_picmip = "5"   -- B's Lua
	w.cut()
	w.consoleRuns = {}
	w.run(5)
end
w = world({ settings = ON, menu = true })
hopTwice(w)
check("hop chain: the newest server first", promptTitle(w), "1 setting changed while you were on B RP")
check("hop chain: B's own step", find(function(p) return type(p.text) == "string" and p.text:find("(mat_picmip): 2, now 5", 1, true) ~= nil end) ~= nil, true)
w.click("Put back")
w.run(2)
check("hop chain: then the earlier server, for its own step", promptTitle(w), "1 setting changed while you were on A RP")
check("hop chain: A's step", find(function(p) return type(p.text) == "string" and p.text:find("(mat_picmip): 0, now 2", 1, true) ~= nil end) ~= nil, true)
w.click("Put back")
w.run(1)
check("hop chain: back to the player's own", w.cvars.mat_picmip, "0")
-- B always put back: done without asking, then A is asked.
w = world({ settings = ON, menu = true, menuFiles = { settings_guard_always = "2.2.2.2:27015" } })
hopTwice(w)
check("hop chain: B always, put back without asking, A asked", promptTitle(w), "1 setting changed while you were on A RP")
w.click("Put back")
w.run(1)
check("hop chain: B always: back to the player's own", w.cvars.mat_picmip, "0")
-- Keeping B's: A's step isn't in place any more, so A isn't asked.
w = world({ settings = ON, menu = true })
hopTwice(w)
w.click("Keep")
w.run(3)
check("hop chain: B kept, A not asked about a setting B changed again", promptCount(w), 1)
check("hop chain: B kept: B's value stays", w.cvars.mat_picmip, "5")

-- A leftover settled as a join starts (Continue within seconds of starting):
-- nothing put back then, and the next session's snapshot is the values as they are.
w = world({ settings = ON, menu = true, menuFiles = { settings_guard_session = onDisk, settings_guard_always = "1.2.3.4:27015" } })
w.cvars.mat_specular, w.cvars.r_3dsky = "0", "1"
w.otherNow, w.state, w.loading = "1.2.3.4:27015", "other", true
w.run(1)
check("leftover at a join: nothing put back as it starts", #(w.consoleRuns or {}), 0)
check("leftover at a join: still waiting, on disk", (w.menuFiles.settings_guard_session or ""):find("part 1.2.3.4:27015 ", 1, true) ~= nil, true)
w.loading, w.inGame = false, true
w.run(2)
-- The game closes again in game: the prompt still waits for the next start.
local again = w.menuFiles.settings_guard_session
w = world({ settings = ON, menu = true, menuFiles = { settings_guard_session = again } })
w.cvars.mat_specular, w.cvars.r_3dsky = "0", "1"
w.run(10)
check("leftover at a join: asked at the start after", promptTitle(w), "1 setting changed while you were on Foo RP")

-- Find servers: the picked server's content line, and its "Get ready" button.
w = world({ settings = ON, menu = true, convars = PAGE_ON, adverts = { ["4.4.4.4:27015"] = "1;ws=501" } })
local fsRun
w.env.meowy.StockServerQuery = function(data) fsRun = data end
w.wsState = { ["501"] = { false, false, false, false, 0 } }
w.sizes = { ["501"] = 80 * 1048576 }
w.run(1)
w.post("browse", "favorite")
fsRun.Callback(20, "Fav", "Sandbox", "gm_x", 12, 16, 0, false, 0, "4.4.4.4:27015", "sandbox", "0", false, 20260429, 260917, "de", "other")
fsRun.Finished()
w.run(0.3)
local fi = tonumber((w.browseJS or ""):match('"i":(%d+)'))
check("find servers: nothing pushed before a server is picked", w.prepJS, nil)
w.post("browse_select", fi)
check("find servers: the picked server's advert asked", w.advertAsked and w.advertAsked[1], "4.4.4.4:27015")
w.run(0.5)
w.answerInfos()
w.run(0.5)
check("find servers: its Get ready button", (w.prepJS or ""):find("MeowyBrowse.prep(" .. fi .. ', "Get ready \194\183 80 MB", true, "1 item \194\183 80 MB \194\183 1 to download (80 MB)")', 1, true) ~= nil, true)
w.post("browse_prepare", fi)
check("find servers: the button downloads it", w.ugc[1] and w.ugc[1].id, "501")
w.run(0.5)
check("find servers: then how far", (w.prepJS or ""):find('"Getting ready \194\183 0 MB of 80 MB", false, "1 item \194\183 80 MB \194\183 1 to download (80 MB)")', 1, true) ~= nil, true)
w.post("browse_prepare", 9999)
check("find servers: an unknown row prepares nothing", #w.ugc, 1)
check("find servers: no Lua errors", w.errors, nil)
-- Multicore rendering (multicore.lua): on by default at start, through the
-- menu's own console line, before any join; the crash guard's file and the
-- text native writes at a clean exit.
local function mcRuns(w)
	local t = {}
	for _, l in ipairs(w.consoleRuns or {}) do if l:find("^gmod_mcore_test") then t[#t + 1] = l end end
	return table.concat(t, "|")
end
local MC_ON = { meowy_multicore = "1" }
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true })
check("multicore: on at start, before any frame", mcRuns(w), "gmod_mcore_test 1")
check("multicore: managed", w.mcManaged, true)
check("multicore: running marked", (w.menuFiles.multicore_guard or ""):find("running=1\nmode=on\n", 1, true) ~= nil, true)
check("multicore: native writes the clean exit", (w.mcAtExit or ""):find("running=0\nmode=on\n", 1, true) ~= nil, true)
w.run(1)
check("multicore: the game has it", w.cvars.gmod_mcore_test, "1")
check("multicore: the doctor knows it's the pack's", w.env.meowy.MulticoreStatus(), "managed")
w.run(40)
check("multicore: set once", mcRuns(w), "gmod_mcore_test 1")
check("multicore: no prompt on a normal start", find(function(p) return type(p.text) == "string" and p.text:find("Multicore rendering is", 1, true) ~= nil end), nil)
-- The menu's ShutDown, if the game sends one: running cleared.
w.fire("ShutDown")
check("multicore: ShutDown clears running", (w.menuFiles.multicore_guard or ""):find("running=0\n", 1, true) ~= nil, true)
check("multicore: no Lua errors", w.errors, nil)

-- A server's change mid-join isn't fought, and the session's mode follows it.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true })
w.run(1)
w.state, w.loading = "other", true
w.otherNow = "9.9.9.9:27015"
w.run(1)
w.cvars.gmod_mcore_test = "0"   -- the server's Lua
w.loading, w.inGame = false, true
w.run(5)
check("multicore: a server's 0 not fought", mcRuns(w), "gmod_mcore_test 1")
check("multicore: a crash now counts as with it off", (w.menuFiles.multicore_guard or ""):find("mode=off", 1, true) ~= nil, true)
check("multicore: native's exit text follows", (w.mcAtExit or ""):find("mode=off", 1, true) ~= nil, true)

-- The second unclean session in a row with it on: off, and the player told.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true,
	menuFiles = { multicore_guard = "running=1\nmode=on\nunclean=1\noff=0\nreverted=0\nreverts=0\nstarted=999000\n" }, crashReport = true })
check("multicore: two crashes, not turned on", mcRuns(w), "")
check("multicore: two crashes, not managed", w.mcManaged, false)
check("multicore: two crashes, the guard has it off", (w.menuFiles.multicore_guard or ""):find("off=1\nreverted=1\nreverts=1", 1, true) ~= nil, true)
w.run(3)
check("multicore: the notice waits a moment", find(function(p) return p.text == "Multicore rendering is off" end), nil)
w.run(2)
check("multicore: the player told", find(function(p) return p.text == "Multicore rendering is off" end) ~= nil, true)
check("multicore: the doctor says the guard did it", w.env.meowy.MulticoreStatus(), "guard_off")
-- Meowy settings shows it off; turning it on starts the guard over.
w.concommands.meowy_settings()
local mt = find(function(p) return p.meowyToggle == "multicore" end)
check("multicore: a toggle in settings, off", mt ~= nil and mt.on, false)
if mt then mt:SetOn(true) end
check("multicore: on again from settings", mcRuns(w), "gmod_mcore_test 1")
check("multicore: managed again", w.mcManaged, true)
check("multicore: the guard starts over", (w.menuFiles.multicore_guard or ""):find("unclean=0\noff=0\nreverted=0", 1, true) ~= nil, true)
w.run(1)
check("multicore: still on", mcRuns(w), "gmod_mcore_test 1")
check("multicore: settings window paints", w.paintAll(), "")

-- Crashed with it off after the guard turned it off: back on, and said so.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true,
	menuFiles = { multicore_guard = "running=1\nmode=off\nunclean=0\noff=1\nreverted=1\nreverts=1\nstarted=999000\n" }, crashReport = true })
check("multicore: back on after a crash without it", mcRuns(w), "gmod_mcore_test 1")
w.run(5)
check("multicore: back on, the player told", find(function(p) return p.text == "Multicore rendering is back on" end) ~= nil, true)

-- mat_queue_mode 0 or 1 is the player's: left alone.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "0" }, applyConsole = true })
check("multicore: queue 0, left alone", mcRuns(w), "")
check("multicore: queue 0, not managed", w.mcManaged, false)
check("multicore: queue 0, the doctor's own tip", w.env.meowy.MulticoreStatus(), nil)
-- config.cfg sets it after start: set back to 0.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true })
w.run(1)
w.cvars.mat_queue_mode = "1"   -- config.cfg runs
w.run(1)
check("multicore: queue 1 from config.cfg, set back", mcRuns(w), "gmod_mcore_test 1|gmod_mcore_test 0")
check("multicore: queue 1 from config.cfg, not managed", w.mcManaged, false)
-- autoexec.cfg turns it off again: the player's, left off this start.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true })
w.run(2)
w.cvars.gmod_mcore_test = "0"   -- autoexec.cfg
w.run(2)
check("multicore: autoexec's 0 kept", mcRuns(w), "gmod_mcore_test 1")
check("multicore: autoexec's 0, not managed", w.mcManaged, false)
w.run(40)
check("multicore: autoexec's 0, still kept", mcRuns(w), "gmod_mcore_test 1")

-- Off in Meowy settings: set back to 0 at once, and the frame before the
-- console runs the command doesn't turn it back on.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true })
w.run(1)
w.concommands.meowy_settings()
mt = find(function(p) return p.meowyToggle == "multicore" end)
check("multicore: toggle shows on", mt ~= nil and mt.on, true)
local rawRunMc, queuedMc = w.env.RunConsoleCommand, nil
w.env.RunConsoleCommand = function(cmd, ...) if cmd == "meowy_multicore" then queuedMc = (...) else rawRunMc(cmd, ...) end end
if mt then mt:SetOn(false) end
check("multicore: off at once", mcRuns(w), "gmod_mcore_test 1|gmod_mcore_test 0")
check("multicore: off, not managed", w.mcManaged, false)
w.run(0.6)
check("multicore: not turned back on while the command waits", mcRuns(w), "gmod_mcore_test 1|gmod_mcore_test 0")
w.env.RunConsoleCommand = rawRunMc
rawRunMc("meowy_multicore", queuedMc)
w.run(1)
check("multicore: the setting saved off", w.convars.meowy_multicore, "0")
check("multicore: still off", mcRuns(w), "gmod_mcore_test 1|gmod_mcore_test 0")
check("multicore: the doctor points to the setting", w.env.meowy.MulticoreStatus(), "setting_off")
-- Turned on another way (the Meowy console): applied at the next check.
rawRunMc("meowy_multicore", "1")
w.run(1)
check("multicore: on again from the console", mcRuns(w), "gmod_mcore_test 1|gmod_mcore_test 0|gmod_mcore_test 1")
check("multicore: no Lua errors (toggles)", w.errors, nil)

-- Off (the default world here): nothing run, and someone else's 1 makes a crash count as with it on.
w = world({ settings = ON, menu = true, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" } })
check("multicore: setting off, nothing run", mcRuns(w), "")
check("multicore: setting off, mode off", (w.menuFiles.multicore_guard or ""):find("mode=off", 1, true) ~= nil, true)
w.cvars.gmod_mcore_test = "1"   -- a server's FPS booster
w.run(1)
check("multicore: someone else's 1, mode on", (w.menuFiles.multicore_guard or ""):find("mode=on", 1, true) ~= nil, true)

-- The kill switch turns it off: set back to 0, and the guard isn't reset
-- (that's not the player's choice); back on when the policy lets it.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true,
	menuFiles = { multicore_guard = "running=1\nmode=on\nunclean=0\noff=0\nreverted=0\nreverts=0\nstarted=999000\n" }, crashReport = true })
w.run(1)
check("multicore policy: one crash counted", (w.menuFiles.multicore_guard or ""):find("unclean=1", 1, true) ~= nil, true)
w.env.meowy.PolicyState = function() return { off = { "meowy_multicore" }, pack_enabled = true } end
w.run(1)
w.convars.meowy_multicore = "0"   -- the setting reads off through the policy (settings.lua), up to 2 s later
w.run(1)
check("multicore policy: set back to 0", mcRuns(w), "gmod_mcore_test 1|gmod_mcore_test 0")
check("multicore policy: not managed", w.mcManaged, false)
check("multicore policy: the guard's count kept", (w.menuFiles.multicore_guard or ""):find("unclean=1", 1, true) ~= nil, true)
check("multicore policy: the doctor leaves it to the console tip", w.env.meowy.MulticoreStatus(), nil)
w.env.meowy.PolicyState = function() return { off = {}, pack_enabled = true } end
w.run(1)
w.convars.meowy_multicore = "1"
w.run(1)
check("multicore policy: on again", mcRuns(w), "gmod_mcore_test 1|gmod_mcore_test 0|gmod_mcore_test 1")
check("multicore policy: the guard's count still kept", (w.menuFiles.multicore_guard or ""):find("unclean=1", 1, true) ~= nil, true)
check("multicore policy: no Lua errors", w.errors, nil)

-- The marker left behind, but no crash report from that session (the exit
-- write didn't happen on a normal quit): a clean session, no count, logged.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true,
	menuFiles = { multicore_guard = "running=1\nmode=on\nunclean=1\noff=0\nreverted=0\nreverts=0\nstarted=999000\n" } })
check("multicore evidence: asked since the session's start", w.crashSinceAsked, 999000)
check("multicore evidence: no report, still on", mcRuns(w), "gmod_mcore_test 1")
check("multicore evidence: no report, no count", (w.menuFiles.multicore_guard or ""):find("unclean=0", 1, true) ~= nil, true)
check("multicore evidence: this session's start kept", (w.menuFiles.multicore_guard or ""):find("started=1000000", 1, true) ~= nil, true)
check("multicore evidence: said so", (w.logs or ""):find("wrote no crash report in it: counted as clean", 1, true) ~= nil, true)
w.run(6)
check("multicore evidence: no prompt", find(function(p) return p.text == "Multicore rendering is off" end), nil)
-- With a report from that session: the second crash in a row, off.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true,
	menuFiles = { multicore_guard = "running=1\nmode=on\nunclean=1\noff=0\nreverted=0\nreverts=0\nstarted=999000\n" }, crashReport = true })
check("multicore evidence: a report, off", mcRuns(w), "")
check("multicore evidence: a report, logged", (w.logs or ""):find("the last session crashed", 1, true) ~= nil, true)
-- A clean exit: nothing asked.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1" }, applyConsole = true,
	menuFiles = { multicore_guard = "running=0\nmode=on\nunclean=1\noff=0\nreverted=0\nreverts=0\nstarted=999000\n" }, crashReport = true })
check("multicore evidence: clean exit, nothing asked", w.crashSinceAsked, nil)
check("multicore evidence: clean exit, on", mcRuns(w), "gmod_mcore_test 1")

-- On our server, the FPS Booster puts back a player's past untick
-- (revertOptimizationCommands: gmod_mcore_test and mat_queue_mode to their
-- defaults, 0 and -1): the pack doesn't fight it, in game or back at the menu.
w = world({ settings = ON, menu = true, convars = MC_ON, cvars = { gmod_mcore_test = "0", mat_queue_mode = "-1", cl_threaded_bone_setup = "1" }, applyConsole = true })
w.run(40)   -- past the config-file watch
w.state, w.address, w.loading = "ours", OURS, true
w.run(1)
w.loading, w.inGame = false, true
w.run(1)
w.cvars.gmod_mcore_test, w.cvars.mat_queue_mode, w.cvars.cl_threaded_bone_setup = "0", "-1", "0"   -- the booster's revert
w.run(10)
check("multicore booster revert: not fought in game", mcRuns(w), "gmod_mcore_test 1")
check("multicore booster revert: the game keeps 0", w.cvars.gmod_mcore_test, "0")
w.state, w.address, w.inGame = "none", nil, false
w.run(10)
check("multicore booster revert: not fought back at the menu", mcRuns(w), "gmod_mcore_test 1")
check("multicore booster revert: no Lua errors", w.errors, nil)

print(("%d checks, %d failed"):format(count, failures))
os.exit(failures == 0 and 0 or 1)
