-- Connection resilience, menu state. Runs with `Logic` (resilience_logic.lua)
-- in scope: module.cpp joins the two files into one chunk.
--
-- * Asks once: "Stay connected through drops?" Yes saves the player's cl_timeout,
--   sets it to 60 and turns on automatic rejoin; No changes nothing. Both are kept
--   in %LOCALAPPDATA%\MeowyClientPack\resilience.txt. meowy_settings opens a
--   window to change it; turning it off puts the player's cl_timeout back.
-- * Automatic rejoin, only to the server the game was really connected to
--   (the engine's own address, meowy.ResilienceWatch: ours, or from 1.8.1 any
--   other public a.b.c.d:port), and only when the engine says the server had
--   gone silent before the connection ended (IsTimingOut and 10+ s since a
--   packet, sampled every frame), or our own server had said it was restarting
--   (meowy.ExpectRestart) and then went down (stopped answering within 15 s;
--   one that keeps answering wasn't restarting: the player left, was kicked or
--   joined elsewhere). Never from text: no server can name another to join.
--   Only after the player had got into the game there. The server is asked
--   whether it's up (A2S, serverlist.PingServer) before each join. A small
--   window shows each try and has Cancel. On a server that isn't ours, at most
--   3 automatic rejoins an hour; after that the card only offers the button.
-- * After a crash while on our server, the next start offers "Rejoin Meowy
--   Network?"; after a crash on any other public server, "Rejoin the server?"
--   with its name (the engine's address; the name only as text). Neither ever
--   joins without the click; automatic rejoin stays Meowy-only.
-- * The main menu's list gets "Continue" with the last server the player got
--   into the game on, any server (kept natively, ours or a public address
--   only); one click joins it. Off in Meowy settings: none is kept.
local meowy, Logic = meowy, Logic

local settings = Logic.parseSettings(meowy.ResilienceSettingsRead())
local function save() meowy.ResilienceSettingsWrite(Logic.formatSettings(settings)) end

local function clTimeout()
	local cv = GetConVar and GetConVar("cl_timeout")
	if cv then return cv:GetString() end
	return GetConVarString("cl_timeout")
end

local function setEnabled(on)
	if on and not settings.enabled then
		local current = clTimeout()
		if Logic.validTimeout(current) and tonumber(current) ~= tonumber(Logic.TIMEOUT_CL) then
			settings.saved_cl_timeout = current
		end
		RunConsoleCommand("cl_timeout", Logic.TIMEOUT_CL)
	elseif not on and settings.enabled then
		local back = Logic.restoreTimeout(clTimeout(), settings.saved_cl_timeout)
		if back then RunConsoleCommand("cl_timeout", back) end
		settings.saved_cl_timeout = nil
	end
	settings.enabled, settings.asked = on and true or false, true
	save()
end

-- The main menu's "Continue": the last server the player got into the game on
-- (any server; native keeps it in last_server.txt, and only for ours or a
-- public address). Off: none is kept, and the one kept is forgotten.
local continueSetting = meowy.Setting and meowy.Setting("meowy_menu_continue", "1",
	"Meowy Client Pack: a Continue entry in the main menu that joins the last server you played on (0 = none, and none kept)")
local function continueOn() return continueSetting == nil or continueSetting:GetBool() end
local function setContinue(on)
	-- Through the console: Garry's Mod refuses ConVar:SetBool on these menu convars.
	RunConsoleCommand("meowy_menu_continue", on and "1" or "0")
	if not on and meowy.LastServerForget then meowy.LastServerForget() end
end

-- The main menu's Home card (home.lua): our server's status, favourites, recent.
local homeSetting = meowy.Setting and meowy.Setting("meowy_menu_home", "1",
	"Meowy Client Pack: a card on the main menu with Meowy Network, your favourites and recent servers (0 = none)")
local function homeOn() return homeSetting == nil or homeSetting:GetBool() end
local function setHome(on)
	-- Through the console: Garry's Mod refuses ConVar:SetBool on these menu convars.
	RunConsoleCommand("meowy_menu_home", on and "1" or "0")
end
-- Meowy Network's own row at the top of the home screen's servers (home.lua):
-- a featured server, and one you can take off. Off: no row, and the home screen
-- asks our server nothing.
local featuredSetting = meowy.Setting and meowy.Setting("meowy_menu_featured", "1",
	"Meowy Client Pack: show Meowy Network's server at the top of the home screen's servers (0 = not)")
local function featuredOn() return featuredSetting == nil or featuredSetting:GetBool() end

-- Our own home screen (menu_page.lua), on by default since it left preview.
local menuSetting = meowy.Setting and meowy.Setting("meowy_menu", "1",
	"Meowy Client Pack: the Meowy home screen instead of Garry's Mod's main screen (0 = Garry's Mod's)")
local function menuOn() return menuSetting ~= nil and menuSetting:GetBool() end
local function setMenu(on)
	-- Through the console: Garry's Mod refuses ConVar:SetBool on these menu convars.
	RunConsoleCommand("meowy_menu", on and "1" or "0")
end
-- Every setting is saved as soon as any one changes, so while the home screen
-- was a preview (off by default) most players got "meowy_menu=0" written
-- without choosing it. Once, when it left preview: on, whatever was saved.
local menuVersion = meowy.Setting and meowy.Setting("meowy_menu_version", "0",
	"Meowy Client Pack: internal (which home screen default has been applied)")
if menuVersion and menuVersion:GetString() ~= "2" then
	RunConsoleCommand("meowy_menu", "1")
	RunConsoleCommand("meowy_menu_version", "2")
end
-- The menu page's text size (menu_page.lua): "0" auto, or a percentage.
local menuScaleSetting = meowy.Setting and meowy.Setting("meowy_menu_scale", "0",
	"Meowy Client Pack: the main menu's size in percent (0 = auto: 100% at 1080p, 133% at 1440p, 200% at 4K)")
local function menuScale() return menuScaleSetting and menuScaleSetting:GetString() or "0" end
local function setMenuScale(v)
	-- Through the console: Garry's Mod refuses ConVar setters on these menu convars.
	RunConsoleCommand("meowy_menu_scale", tostring(v))
end
-- Colours that don't lean on telling red from green (menu_page.lua puts a
-- class on the page; browser.js has the blue and orange set). Off by default.
local colourSafeSetting = meowy.Setting and meowy.Setting("meowy_menu_colourblind", "0",
	"Meowy Client Pack: in Find servers, blue and orange in place of green and red (1 = on)")
local function colourSafeOn() return colourSafeSetting ~= nil and colourSafeSetting:GetBool() end

-- Join pre-warm (home.lua, prewarm.h): read a server's files into memory
-- before you join it.
local prewarmSetting = meowy.Setting and meowy.Setting("meowy_prewarm", "1",
	"Meowy Client Pack: read a server's files into memory when you're about to join it (0 = off)")
local function prewarmOn() return prewarmSetting == nil or prewarmSetting:GetBool() end
-- A map's compressed files decompressed once per join, not on every read (pak_cache.h).
local pakCacheSetting = meowy.Setting and meowy.Setting("meowy_pak_cache", "1",
	"Meowy Client Pack: decompress a map's compressed files once while a join loads, not on every read (0 = Garry's Mod's way)")
local function pakCacheOn() return pakCacheSetting == nil or pakCacheSetting:GetBool() end
-- Full speed while a join loads, even with the game in the background (home.lua).
local joinBoostSetting = meowy.Setting and meowy.Setting("meowy_join_boost", "1",
	"Meowy Client Pack: while a join loads, keep the game at full speed even when it's in the background (0 = Windows decides)")
local function joinBoostOn() return joinBoostSetting == nil or joinBoostSetting:GetBool() end
local function setPrewarm(on)
	RunConsoleCommand("meowy_prewarm", on and "1" or "0")
	if not on and meowy.PrewarmCancel then meowy.PrewarmCancel() end
end
-- ...and bring its Workshop items up to date first (home.lua): a download, so
-- its own switch.
local prewarmWorkshopSetting = meowy.Setting and meowy.Setting("meowy_prewarm_workshop", "1",
	"Meowy Client Pack: update a server's Workshop items when you're about to join it (0 = off)")
local function prewarmWorkshopOn() return prewarmWorkshopSetting == nil or prewarmWorkshopSetting:GetBool() end
local function setPrewarmWorkshop(on)
	RunConsoleCommand("meowy_prewarm_workshop", on and "1" or "0")
end

-- Set by menu_page.lua while our home shows on the stock page (its list, with
-- the settings entry, is hidden then).
local menuPage = { ours = false }

-- The Escape menu's card (home.lua): the server you're on, Reconnect, quick volume and FOV.
local escapeSetting = meowy.Setting and meowy.Setting("meowy_menu_escape", "1",
	"Meowy Client Pack: a card in the Escape menu with the server you're on and quick settings (0 = none)")
local function escapeOn() return escapeSetting == nil or escapeSetting:GetBool() end
local function setEscape(on)
	-- Through the console: Garry's Mod refuses ConVar:SetBool on these menu convars.
	RunConsoleCommand("meowy_menu_escape", on and "1" or "0")
end

-- Discord status on Meowy Network (our server's Lua asks for it; discord_ipc.h).
-- Off: nothing reaches Discord, and what it shows is cleared at once.
-- Protected (settings.lua): a server can't turn it back on.
local discordSetting = meowy.Setting and meowy.Setting("meowy_discord", "1",
	"Meowy Client Pack: on Meowy Network, show your job, the player count and how long you've played in your Discord status (0 = off)")
local function discordOn() return discordSetting == nil or discordSetting:GetBool() end
local function applyDiscord(on) if meowy.DiscordAllow then meowy.DiscordAllow(on) end end
-- Discord status on any other server (home.lua sets it: the server's name, map
-- and player count). Opt-in: off until the player turns it on, and off with
-- Discord status itself. Protected as well.
local discordAnywhere = meowy.Setting and meowy.Setting("meowy_discord_anywhere", "0",
	"Meowy Client Pack: on servers other than Meowy Network, show the server's name, map and player count in your Discord status (1 = on)")
local function discordAnywhereOn() return discordAnywhere ~= nil and discordAnywhere:GetBool() and discordOn() end
local function setDiscord(on)
	-- Through the console: Garry's Mod refuses ConVar:SetBool on these menu convars.
	RunConsoleCommand("meowy_discord", on and "1" or "0")
	-- Off at once: the command may only take effect at the next frame. On waits
	-- for the setting to read on (below): the policy may keep it off.
	if not on then applyDiscord(false) end
end
-- At start, and whenever the setting changes (a click, the Meowy console, the
-- policy): only a change of the setting itself is applied, so a click off
-- isn't undone by the frame before its command has run.
local discordSeen
hook.Add("Think", "MeowyClientPack.Discord", function()
	local on = discordOn()
	if on ~= discordSeen then
		discordSeen = on
		applyDiscord(on)
	end
end)

-- UI (ui.lua's kit) ----------------------------------------------------------------
local C, S = UI.C, UI.S

-- More of the General tab, from the chunks after this one (the settings guard):
-- functions that return blocks, given a function that draws the tab again.
local settingsSections = {}

-- Video presets (Logic.VIDEO): applying one. Only at the main menu, and only
-- after the settings as they are now are in a copy (the game writes
-- config.cfg, then the pack copies it: config_backup.h), so Put back under
-- Settings guard undoes it. Then each setting goes through the console, and
-- the game saves again. done(ok, text) says how it went.
local videoJob
-- A text of the pack's windows in the menu's language, its places filled
-- (UI.T is menu_page.lua's lookup; without it, the English).
local function T(s, ...)
	if UI.T then return UI.T(s, ...) end
	return Logic.fill(s, ...)
end
local function videoApply(preset, done)
	if videoJob then return end
	videoJob = { preset = preset, done = done, step = 1, at = 0 }
end
hook.Add("Think", "MeowyClientPack.VideoPreset", function()
	local job = videoJob
	if not job or SysTime() < job.at then return end
	local function finish(ok, text)
		videoJob = nil
		if job.done then pcall(job.done, ok, text) end
	end
	if IsInGame() or IsInLoading() then return finish(false, "Leave the server first: graphics settings are only changed at the main menu.") end
	if not meowy.ConsoleRun then return finish(false, "This build can't change the game's settings.") end
	if job.step == 1 then
		meowy.ConsoleRun("host_writeconfig")
		job.step, job.at = 2, SysTime() + 0.5
		return
	end
	if meowy.ConfigBackup then
		local ok, what = meowy.ConfigBackup()
		if ok == false then
			return finish(false, T("Your settings now couldn't be copied first ({0}), so nothing was changed.", tostring(what)))
		end
	end
	local changes = Logic.videoChanges(job.preset, function(name) return GetConVarString(name) end) or {}
	for _, c in ipairs(changes) do meowy.ConsoleRun(c.cvar .. " " .. c.value) end
	meowy.ConsoleRun("host_writeconfig")
	MsgN(string.format("[Meowy Client Pack] video preset: %s, %d settings changed", tostring(job.preset), #changes))
	finish(true, T("{0} applied: {1}", T(Logic.VIDEO_NAMES[job.preset] or "The preset"),
		#changes == 1 and T("1 setting changed.") or T("{0} settings changed.", #changes))
		.. " " .. T("The settings you had are the newest copy under Settings guard on General."))
end)

-- The settings window: a left tab list (General, Privacy, Performance, PC
-- doctor: every setting the pack has is on one of them) and the tab's
-- content on the right, scrolled. Escape or the "x" closes it.
local settingsWindow
local function openSettings(startTab)
	if IsValid(settingsWindow) then settingsWindow:Remove() end
	local back, card = UI.Modal(720)
	settingsWindow = back
	local W = card.w
	local headerH, nav, pad = S(64), S(184), S(24)
	local version = "v" .. tostring(meowy.VERSION or "")

	-- Header: the name, a version chip, the close button, a divider.
	local header = vgui.Create("DPanel", card)
	header:SetPos(0, 0)
	header:SetSize(W, headerH)
	header:SetMouseInputEnabled(false)
	header.Paint = function(self, w, h)
		draw.SimpleText("Meowy Client Pack", "MeowyPack.Title", pad, h / 2, C.text, UI.LEFT, UI.CENTER)
		local tw = UI.textW("Meowy Client Pack", "MeowyPack.Title")
		surface.SetFont("MeowyPack.Label")
		local _, ch = surface.GetTextSize("1")
		UI.chip(version, pad + tw + S(12), math.floor(h / 2 - (ch + S(8)) / 2))
		draw.RoundedBox(0, 0, h - 1, w, 1, C.divider)
		return true
	end
	local x = UI.Close(card, function() back:Dismiss() end)
	x:SetPos(W - S(18) - x.w, math.floor((headerH - x.w) / 2))

	-- PC doctor's findings, worked out once per opening (it asks Windows).
	local tips, report
	if DoctorUI then
		local ok, a, b = pcall(DoctorUI.diagnose)
		if ok then tips, report = a, b else ErrorNoHalt("[Meowy Client Pack] PC doctor: " .. tostring(a) .. "\n") end
	end

	local pages, show = {}, nil
	local transfer = { note = nil, pasting = false }   -- "Your settings": the copy and paste buttons' state
	local video = { pick = nil, note = nil, busy = false }   -- the Video tab: the preset looked at, what the last apply said
	local settingToggle, settingChoice, heading
	pages.general = function()
		local blocks = { UI.Label(nil, "Connection") }
		local t = UI.Toggle(nil, "Stay connected through drops",
			"Waits through short drops instead of giving up, and rejoins the server you were on by itself after a "
			.. "timeout, on any server (on Meowy Network after a server restart too). Never after a kick or a ban. "
			.. "Turning it off puts your own cl_timeout back.",
			settings.enabled, function(on) setEnabled(on) end)
		t.meowyToggle = "stay_connected"
		t.gapBefore = S(10)
		blocks[#blocks + 1] = t
		-- The start-up line in menu.lua (startup_hook.h). Off: the pack loads only
		-- when you join, and doesn't put the line back after a game update.
		if meowy.StartupHook then
			local present = meowy.StartupHook()
			local label = UI.Label(nil, "Start-up")
			label.gapBefore = S(22)
			blocks[#blocks + 1] = label
			local st = UI.Toggle(nil, "Start with the game",
				"Loads the pack when Garry's Mod starts, for our loading screen, faster joins and these settings "
				.. "in the main menu. Off: it loads only once you join Meowy Network. Takes effect next start.",
				present == true, function(on)
					if not meowy.SetStartupHook(on) then
						ErrorNoHalt("[Meowy Client Pack] couldn't change the start-up line in lua/includes/menu.lua\n")
					end
				end)
			st.meowyToggle = "start_with_game"
			st.gapBefore = S(10)
			blocks[#blocks + 1] = st
		end
		if meowy.LastServer or meowy.OurServerAddress or meowy.ServerNow then
			local label = UI.Label(nil, "Main menu")
			label.gapBefore = S(22)
			blocks[#blocks + 1] = label
		end
		if meowy.PrewarmStart then
			local pt = UI.Toggle(nil, "Get servers ready before you join",
				"When you're about to join a server you've played on (it's your Continue, or you point at it on the main "
				.. "menu), its big files (Workshop content, the map) are read into memory in the background, so a join "
				.. "after a restart doesn't wait on the disk. SSDs only, up to 4 GB, and it stops the moment a join starts.",
				prewarmOn(), function(on) setPrewarm(on) end)
			pt.meowyToggle = "prewarm"
			pt.gapBefore = S(10)
			blocks[#blocks + 1] = pt
		end
		if meowy.PrewarmWorkshop then
			local wt = UI.Toggle(nil, "Update a server's Workshop items before you join",
				"A server's Workshop items (what it says it uses, and what your last join there used) are checked with "
				.. "Steam on the main menu, and anything missing or out of date downloads there instead of on the loading "
				.. "screen. Servers you've joined before (up to 4 GB) download by themselves; any other server shows "
				.. "Get ready with the size, and nothing downloads until you click it. Pointing at a server asks it "
				.. "what it uses. Off stops "
				.. "what's queued.",
				prewarmWorkshopOn(), function(on) setPrewarmWorkshop(on) end)
			wt.meowyToggle = "prewarm_workshop"
			blocks[#blocks + 1] = wt
		end
		-- Find servers, faster (module.cpp's server list chunk owns the setting).
		local fastList = GetConVar and GetConVar("meowy_fast_serverlist")
		if fastList and meowy.ServerQueryStart then
			local ft = UI.Toggle(nil, "Garry's Mod's server list: only servers with players",
				"In Garry's Mod's own server list, Steam leaves out empty servers before anything is pinged, so the Internet "
				.. "list is complete in about 20 s instead of about 90 s. Off lists every server, the game's way. Favourites, "
				.. "History and LAN are always complete. The Meowy home screen's Find servers always lists every server, "
				.. "the empty ones after the rest.",
				fastList:GetBool(), function(on) RunConsoleCommand("meowy_fast_serverlist", on and "1" or "0") end)
			ft.meowyToggle = "fast_serverlist"
			blocks[#blocks + 1] = ft
		end
		-- The console key (console.lua owns the setting).
		local consoleKey = GetConVar and GetConVar("meowy_console_key")
		if consoleKey and meowy.ConsoleRun then
			local ck = UI.Toggle(nil, "The console key opens the Meowy console",
				"The Meowy console: search, warnings and errors only, repeats collapsed, copy, and commands run as "
				.. "typed. Off, the key opens Garry's Mod's console; meowy_console still opens this one.",
				consoleKey:GetBool(), function(on) RunConsoleCommand("meowy_console_key", on and "1" or "0") end)
			ck.meowyToggle = "console_key"
			blocks[#blocks + 1] = ck
		end
		if UI.Choice and menuScaleSetting then
			local options = {}
			for _, pct in ipairs({ 0, 100, 125, 150, 175, 200 }) do
				options[#options + 1] = { pct == 0 and "Auto" or (pct .. "%"), tostring(pct) }
			end
			local current = menuScale()
			local known = false
			for _, o in ipairs(options) do if o[2] == current then known = true end end
			local sc = UI.Choice(nil, "Menu text size",
				"Garry's Mod draws its menu at the same pixel size on any screen, so it's small at 1440p and tiny at 4K. "
				.. "Auto is 100% at 1080p, 133% at 1440p and 200% at 4K. Applies to the main and Escape menus, "
				.. "including Find servers and the other screens.",
				options, known and current or "0", function(v) setMenuScale(v) end)
			sc.meowyChoice = "menu_scale"
			sc.gapBefore = S(10)
			blocks[#blocks + 1] = sc
		end
		if colourSafeSetting then
			local cb = UI.Toggle(nil, "Colour-blind-safe colours",
				"In Find servers, blue and orange take the place of green and red (verified and fake servers, the "
				.. "ranking bars, maps you don't have, filters set to leave something out), so nothing depends on "
				.. "telling red from green.",
				colourSafeOn(), function(on) RunConsoleCommand("meowy_menu_colourblind", on and "1" or "0") end)
			cb.meowyToggle = "menu_colourblind"
			cb.gapBefore = S(10)
			blocks[#blocks + 1] = cb
		end
		if meowy.LastServer then
			local ct = UI.Toggle(nil, "Continue where you left off",
				"Shows Continue in the main menu with the last server you played on, any server. One click joins it; "
				.. "nothing joins on its own. Off: the pack doesn't keep which server it was.",
				continueOn(), function(on) setContinue(on) end)
			ct.meowyToggle = "menu_continue"
			ct.gapBefore = S(10)
			blocks[#blocks + 1] = ct
		end
		if meowy.OurServerAddress then
			local ht = UI.Toggle(nil, "Your servers on the main menu",
				"A card next to the menu with Meowy Network's player count, your favourites and the servers you played on "
				.. "lately, live. One click joins; nothing joins on its own. Asks each server at most once a minute.",
				homeOn(), function(on) setHome(on) end)
			ht.meowyToggle = "menu_home"
			ht.gapBefore = S(10)
			blocks[#blocks + 1] = ht
		end
		if meowy.OurServerAddress and featuredSetting then
			local ft2 = UI.Toggle(nil, "Meowy Network on the home screen",
				"Meowy Network makes this pack, so its server is shown first among your servers. Off: it isn't "
				.. "shown, and the home screen doesn't ask it for its player count.",
				featuredOn(), function(on) RunConsoleCommand("meowy_menu_featured", on and "1" or "0") end)
			ft2.meowyToggle = "menu_featured"
			blocks[#blocks + 1] = ft2
		end
		if meowy.ServerNow then
			local et = UI.Toggle(nil, "Server card in the Escape menu",
				"In game, the Escape menu shows the server you're on (players, ping, loss, time here), Reconnect, "
				.. "Copy address, and sliders for master volume, voice volume and field of view.",
				escapeOn(), function(on) setEscape(on) end)
			et.meowyToggle = "menu_escape"
			et.gapBefore = S(10)
			blocks[#blocks + 1] = et
		end
		if meowy.MenuShellJs then
			local mt = UI.Toggle(nil, "Meowy home screen",
				"Our home in place of Garry's Mod's main screen: Continue, your servers, one search for servers, maps, "
				.. "addons and settings, Garry's Mod's news, and the usual links (servers, addons and the rest are Garry's "
				.. "Mod's own screens, as before). \"Use Garry's Mod's menu\" at the bottom, or turning this off, puts the "
				.. "usual main screen back.",
				menuOn(), function(on) setMenu(on) end)
			mt.meowyToggle = "menu_page"
			mt.gapBefore = S(10)
			blocks[#blocks + 1] = mt
		end
		if meowy.DiscordAllow then
			local label = UI.Label(nil, "Discord")
			label.gapBefore = S(22)
			blocks[#blocks + 1] = label
			local dt = UI.Toggle(nil, "Discord status on Meowy Network",
				"While you play on Meowy Network, Discord shows your job, the player count, how long you've played and a "
				.. "Join button. Everyone who can see your Discord activity sees it, not only friends. Off: nothing is sent "
				.. "to Discord, and what it shows now is cleared at once.",
				discordOn(), function(on) setDiscord(on) end)
			dt.meowyToggle = "discord"
			dt.gapBefore = S(10)
			blocks[#blocks + 1] = dt
			if meowy.DiscordAnywhere and discordAnywhere then
				local da = UI.Toggle(nil, "Discord status on other servers",
					"On any other public server, Discord shows the server's name, its map, the player count and how long "
					.. "you've been there. Everyone who can see your Discord activity sees which server you're on. Off "
					.. "(the default): nothing is shown for other servers. Needs Discord status above to be on.",
					discordAnywhere:GetBool(), function(on) RunConsoleCommand("meowy_discord_anywhere", on and "1" or "0") end)
				da.meowyToggle = "discord_anywhere"
				da.gapBefore = S(10)
				blocks[#blocks + 1] = da
			end
		end
		heading(blocks, "Loading screen")
		settingToggle(blocks, "meowy_loadingscreen", "The pack's loading screen on Meowy Network",
			"A loading screen that keeps moving while Garry's Mod's own freezes: each stage, when you'll be in, and "
			.. "Cancel that works. Off: Garry's Mod's.", S(10))
		settingChoice(blocks, "meowy_loadingscreen_everywhere", "The pack's loading screen on other servers",
			"On servers that show no loading page of their own, or on every server.",
			{ { "Servers without their own", "1" }, { "Every server", "2" }, { "Only Meowy Network", "0" } })
		settingToggle(blocks, "meowy_loading_strip", "A status strip over a server's own loading page",
			"A server's loading page freezes for most of a join, which looks like a crash. A small strip at the top of "
			.. "the window keeps moving: the stage, the time so far, and that the game is working. The page itself "
			.. "stays as the server made it.")
		heading(blocks, "Game")
		settingToggle(blocks, "meowy_mouse_confine", "Keep the mouse in the game while you aim",
			"A fast flick can't click your other screen and drop the game to the background. Menus and alt-tab free "
			.. "the mouse at once.", S(10))
		settingToggle(blocks, "meowy_audio_follow", "Sound follows your headphones",
			"When Windows' default sound device changes (headphones plugged in or out), the game's sound restarts so "
			.. "it follows, instead of staying on the old device until you restart.")
		-- The game's own setting (snd_mute_losefocus), not one of the pack's: the
		-- switch shows what the game has and changes that, so the game saves it
		-- and it stays as set without the pack.
		if GetConVarString and GetConVarString("snd_mute_losefocus") ~= "" then
			local t = UI.Toggle(nil, "Keep the game's sound on in the background",
				"Garry's Mod goes silent when you switch to another window. On: you keep hearing it (voice chat, a round "
				.. "starting) while alt-tabbed. This is the game's own setting, snd_mute_losefocus.",
				tonumber(GetConVarString("snd_mute_losefocus")) == 0,
				function(on) RunConsoleCommand("snd_mute_losefocus", on and "0" or "1") end)
			t.meowyToggle = "background_sound"
			blocks[#blocks + 1] = t
		end
		heading(blocks, "Console")
		settingToggle(blocks, "meowy_console_badge", "A small badge for Lua errors",
			"In place of Garry's Mod's error notices: a count you can click to open the Meowy console's errors.", S(10))
		settingChoice(blocks, "meowy_console_overlay", "Show new console lines over the game",
			"The newest lines in a corner while you play.",
			{ { "Off", "0" }, { "Warnings and errors", "1" }, { "Everything", "2" } })
		settingChoice(blocks, "meowy_console_text", "Console text size",
			"The size of the Meowy console's text, and of the lines shown over the game. It takes effect the next time the console opens.",
			{ { "Small", "13" }, { "Normal", "15" }, { "Large", "18" }, { "Larger", "21" } }, S(10))
		for _, section in ipairs(settingsSections) do
			local ok, more = pcall(section, function() if show then show("general") end end)
			if ok then
				for _, b in ipairs(more or {}) do blocks[#blocks + 1] = b end
			else
				ErrorNoHalt("[Meowy Client Pack] settings: " .. tostring(more) .. "\n")
			end
		end
		-- Every setting as text, to keep or to move to another PC, and back.
		if meowy.SettingsList and Logic.exportSettings then
			heading(blocks, "Your settings")
			local copy = UI.Button(nil, "Copy all settings", "secondary", function()
				if SetClipboardText then SetClipboardText(Logic.exportSettings(meowy.SettingsList())) end
				transfer.note, transfer.pasting = "Copied. Paste it into a file or a message to keep it or to move it to another PC.", false
				if show then show("general") end
			end)
			copy.meowyButton = "settings_copy"
			copy.gapBefore = S(10)
			blocks[#blocks + 1] = copy
			if transfer.pasting then
				local box = vgui.Create("DTextEntry")
				box:SetMultiline(true)
				box:SetFont("MeowyPack.Small")
				box.h = S(110)
				box.Fit = function(self, width) self:SetSize(width, self.h) return self.h end
				box.meowyPaste = true
				box.gapBefore = S(8)
				blocks[#blocks + 1] = box
				local apply = UI.Button(nil, "Use these settings", "primary", function()
					local changes, skipped = Logic.importSettings(box:GetValue() or "", meowy.SettingsList())
					if not changes then
						transfer.note = skipped   -- why it isn't one
					else
						-- Through the console, as every switch here: the pack's own change.
						for _, c in ipairs(changes) do RunConsoleCommand(c[1], c[2]) end
						transfer.note = (#changes == 0 and T("Nothing to change: these are your settings already.")
							or (#changes == 1 and T("1 setting changed.") or T("{0} settings changed.", #changes)))
							.. (skipped > 0 and (" " .. (skipped == 1 and T("1 line wasn't a setting of this version.")
								or T("{0} lines weren't settings of this version.", skipped))) or "")
						transfer.pasting = false
					end
					-- Now for what it says, and again on the next frame (navPanel.Think):
					-- the console has taken the changes by then, so the switches show them.
					transfer.again = true
					if show then show("general") end
				end)
				apply.meowyButton = "settings_apply"
				apply.gapBefore = S(8)
				blocks[#blocks + 1] = apply
			else
				local paste = UI.Button(nil, "Paste settings", "secondary", function()
					transfer.pasting, transfer.note = true, "Paste a copy of Meowy settings into the box (Ctrl+V), then choose Use these settings."
					if show then show("general") end
				end)
				paste.meowyButton = "settings_paste"
				paste.gapBefore = S(8)
				blocks[#blocks + 1] = paste
			end
			if transfer.note then
				local n = UI.Text(nil, transfer.note, "MeowyPack.Small", C.body)
				n.gapBefore = S(8)
				n.meowyTransfer = "note"
				blocks[#blocks + 1] = n
			end
		end
		return blocks
	end
	-- A switch for a setting another chunk owns (module.cpp, console.lua, ...),
	-- shown only when this build has it. Written through the console, as every
	-- switch here: that is the pack's own change, so a protected setting takes it
	-- (settings.lua).
	function settingToggle(blocks, name, title, text, gap)
		local o = meowy.SettingOf and meowy.SettingOf(name)
		if not o then return end
		-- A setting that turns one of the hooks on (hooks.lua): when the hook
		-- isn't running though its switch is on, the switch says why. Turned off
		-- by the crash guard, it shows off, and turning it on is trying again.
		local hk = meowy.HookOfSetting and meowy.HookOfSetting(name)
		if hk and hk.note then text = text .. " " .. hk.note end
		local t = UI.Toggle(nil, title, text, o:GetBool() and not (hk and hk.state == "guard_off"), function(on)
			RunConsoleCommand(name, on and "1" or "0")
			if on and meowy.HookPlayerChose then meowy.HookPlayerChose(name) end
		end)
		t.meowyToggle = name
		t.meowyHookState = hk and hk.state or nil
		if gap then t.gapBefore = gap end
		blocks[#blocks + 1] = t
	end
	function settingChoice(blocks, name, title, text, options, gap)
		local o = meowy.SettingOf and meowy.SettingOf(name)
		if not o or not UI.Choice then return end
		local now, known = tostring(o:GetInt()), false
		for _, opt in ipairs(options) do if opt[2] == now then known = true end end
		local c = UI.Choice(nil, title, text, options, known and now or options[1][2],
			function(v) RunConsoleCommand(name, tostring(v)) end)
		c.meowyChoice = name
		if gap then c.gapBefore = gap end
		blocks[#blocks + 1] = c
	end
	function heading(blocks, text, first)
		local label = UI.Label(nil, text)
		if not first then label.gapBefore = S(22) end
		blocks[#blocks + 1] = label
	end

	-- Video: three presets of the game's own graphics settings. Picking one only
	-- shows what it would change; Apply does it (videoApply), at the main menu.
	pages.video = function()
		local blocks = {}
		heading(blocks, "Video presets", true)
		local read = function(name) return GetConVarString(name) end
		local now = Logic.videoPresetNow(read)
		video.pick = video.pick or now or "balanced"
		local intro = UI.Text(nil, "One click sets the game's own graphics settings to a known good set. Nothing changes until you choose "
			.. "Apply, and the settings you have now are copied first.", "MeowyPack.Small", C.dim)
		intro.gapBefore = S(10)
		blocks[#blocks + 1] = intro
		local options = {}
		for _, p in ipairs(Logic.VIDEO_PRESETS) do options[#options + 1] = { Logic.VIDEO_NAMES[p], p } end
		local choice = UI.Choice(nil, "Preset", now and T("Your settings match {0} now.", T(Logic.VIDEO_NAMES[now]))
			or "Your settings don't match a preset exactly: they're your own.",
			options, video.pick, function(v)
				video.pick, video.note = v, nil
				if show then show("video") end
			end)
		choice.meowyChoice = "video_preset"
		choice.gapBefore = S(10)
		blocks[#blocks + 1] = choice
		local changes = Logic.videoChanges(video.pick, read) or {}
		local name = T(Logic.VIDEO_NAMES[video.pick] or "It")
		if #changes == 0 then
			local same = UI.Text(nil, T("Your settings already match {0}. Nothing to change.", name), "MeowyPack.Body", C.body)
			same.gapBefore = S(14)
			same.meowyVideo = "same"
			blocks[#blocks + 1] = same
		else
			local label = UI.Label(nil, #changes == 1 and T("{0} would change 1 setting", name) or T("{0} would change {1} settings", name, #changes))
			label.gapBefore = S(22)
			blocks[#blocks + 1] = label
			local rows = {}
			for _, c in ipairs(changes) do rows[#rows + 1] = { c.label, T("{0}  to  {1}", c.from, c.to) } end
			local details = UI.Details(nil, rows)
			details.gapBefore = S(10)
			details.meowyVideo = "changes"
			blocks[#blocks + 1] = details
			if IsInGame() or IsInLoading() then
				local wait = UI.Text(nil, "Leave the server to apply it: graphics settings are only changed at the main menu.", "MeowyPack.Small", C.body)
				wait.gapBefore = S(14)
				wait.meowyVideo = "wait"
				blocks[#blocks + 1] = wait
			elseif video.busy then
				local busy = UI.Text(nil, T("Applying\226\128\166"), "MeowyPack.Small", C.body)
				busy.gapBefore = S(14)
				blocks[#blocks + 1] = busy
			else
				local pick = video.pick
				local apply = UI.Button(nil, T("Apply {0}", name), "primary", function()
					video.busy, video.note = true, nil
					videoApply(pick, function(_, text)
						video.busy, video.note = false, text
						-- The window may be gone by now, or on another tab: only this tab is drawn again.
						if show and video.onTab and video.onTab() then show("video") end
					end)
					if show then show("video") end
				end)
				apply.meowyButton = "video_apply"
				apply.gapBefore = S(14)
				blocks[#blocks + 1] = apply
				local warn = UI.Text(nil, "The game may pause for a few seconds while it reloads its materials.", "MeowyPack.Small", C.dim)
				warn.gapBefore = S(8)
				blocks[#blocks + 1] = warn
			end
		end
		if video.note then
			local n = UI.Text(nil, video.note, "MeowyPack.Small", C.body)
			n.gapBefore = S(14)
			n.meowyVideo = "note"
			blocks[#blocks + 1] = n
		end
		return blocks
	end

	-- Binds: what every key does now, as the game has it. Read-only.
	local function allBinds()
		if not (input and input.LookupKeyBinding and input.GetKeyName) then return nil end
		return Logic.binds(input.LookupKeyBinding, input.GetKeyName, MOUSE_LAST or 113)
	end
	pages.binds = function()
		local blocks = {}
		heading(blocks, "Binds", true)
		local binds = allBinds()
		if not binds then
			blocks[#blocks + 1] = UI.Text(nil, "This build of the game doesn't let the menu read binds.", "MeowyPack.Body", C.body)
			return blocks
		end
		local intro = UI.Text(nil, (#binds == 1 and T("1 key or button has something bound.") or T("{0} keys and buttons have something bound.", #binds))
			.. " " .. T("This is a list to look things up in: change a bind in Options, Keyboard, or with bind in the console. The search box above finds binds too."),
			"MeowyPack.Small", C.dim)
		intro.gapBefore = S(10)
		intro.meowyBinds = "intro"
		blocks[#blocks + 1] = intro
		local rows = {}
		for _, b in ipairs(binds) do rows[#rows + 1] = Logic.bindRow(b, T) end
		if #rows > 0 then
			local details = UI.Details(nil, rows)
			details.gapBefore = S(14)
			details.meowyBinds = "rows"
			blocks[#blocks + 1] = details
		end
		return blocks
	end

	-- Privacy: what leaves this PC, what a server gets to see, and who can move
	-- you. Every one of these had only a console name before 1.8.1.
	pages.privacy = function()
		local blocks = {}
		heading(blocks, "What the pack sends", true)
		settingToggle(blocks, "meowy_serverlist_reports", "Help check other servers' player counts",
			"After you've been on another server for a while, the pack tells Meowy Network who was really connected "
			.. "(the other players' Steam IDs, pings and times, with a Steam ticket so each account counts once). "
			.. "That is how fake player counts are found. Off: nothing about the servers you play on is sent.", S(10))
		settingToggle(blocks, "meowy_server_index", "Find servers starts from Meowy Network's index",
			"Find servers first shows the list Meowy Network keeps (its request shows Meowy Network your IP address, "
			.. "used for nearby servers, not stored), then asks Steam. Off: Steam alone, which takes longer.")
		settingToggle(blocks, "meowy_honest_serverlist", "Check player counts in the server list",
			"Downloads Meowy Network's verdicts and marks servers whose player count doesn't hold up. Off: no marks, "
			.. "and nothing is downloaded for them.")
		settingToggle(blocks, "meowy_hook_reports", "Tell Meowy Network when a speed-up stops working",
			"After a Garry's Mod update, one of the pack's join speed-ups may not recognise the game any more. On: at "
			.. "most once a day the pack sends its version, the game's build and what each speed-up is doing (and why one "
			.. "isn't running), so it gets fixed sooner. Nothing about you, your PC or the servers you play on. Off: "
			.. "nothing is sent.")
		settingToggle(blocks, "meowy_share_content", "Share which Workshop items servers use",
			"After you leave a server that doesn't say what it needs, the pack tells Meowy Network which Workshop items "
			.. "it used, with a Steam ticket so each account counts once. Only a code made from your account and that "
			.. "server is kept, not your account. Once three players agree, others can get that server ready before "
			.. "their first join. Off: nothing is sent.")
		settingToggle(blocks, "meowy_updates", "Keep the pack up to date",
			"New versions, signed by Meowy Network, download while you play and start the next time you open the "
			.. "game. Off: you stay on this version until you run a newer installer.")
		heading(blocks, "What servers can see and do")
		settingToggle(blocks, "meowy_data_sandbox", "A separate data folder for every server",
			"Garry's Mod lets any server read everything in garrysmod/data, other servers' files included. On: each "
			.. "server gets a folder of its own. Your own files (PAC3 outfits, dupes, addon settings) then stay with "
			.. "the main menu and singleplayer, and servers don't see them either. Off: one folder for all, as the "
			.. "game does.", S(10))
		settingToggle(blocks, "meowy_party", "Parties with Steam friends",
			"Play together across servers: when the party's leader joins a server, you're offered to follow, with "
			.. "Stay. Only Steam friends can lead you. Off: no parties, and your server isn't shared with one.")
		-- Other servers (the server SDK): whether they may ask, and what was answered.
		if meowy.ServerGrants and meowy.ServerGrantSet then
			heading(blocks, "What other servers may do")
			settingToggle(blocks, "meowy_server_requests", "Servers may ask to use the pack",
				"A server can ask to show what you're doing there in your Discord status, to send you Windows notifications "
				.. "while the game is in the background, or to add markers to your Steam recordings. It only asks: you answer "
				.. "on the Escape menu's server card, per server, and nothing is allowed until you do. Off: servers can't ask, "
				.. "and what you allowed below stays until you remove it.", S(10))
			local any = false
			for _, g in ipairs(meowy.ServerGrants()) do
				local line = istable(g) and isstring(g.address) and Logic.grantLine(g, T) or nil
				if line then
					any = true
					local row = UI.Text(nil, g.address .. ": " .. line, "MeowyPack.Body", C.text)
					row.gapBefore = S(12)
					row.meowyGrant = g.address
					blocks[#blocks + 1] = row
					local address = g.address
					local forget = UI.Button(nil, T("Forget {0}", address), "secondary", function()
						for _, cap in ipairs(Logic.GRANT_CAPS) do meowy.ServerGrantSet(address, cap, "none") end
						if show then show("privacy") end
					end)
					forget.meowyGrantForget = address
					forget.gapBefore = S(6)
					blocks[#blocks + 1] = forget
				end
			end
			if not any then
				local none = UI.Text(nil, "You haven't allowed or refused any server yet.", "MeowyPack.Small", C.dim)
				none.gapBefore = S(10)
				none.meowyGrant = "none"
				blocks[#blocks + 1] = none
			end
		end
		return blocks
	end

	-- Performance: every speed-up the pack applies to the game, each with what it
	-- changes, so one that misbehaves after a game update can be turned off.
	pages.performance = function()
		local blocks = {}
		heading(blocks, "Faster joins, on every server", true)
		settingToggle(blocks, "meowy_fast_file_checks", "Skip checks for files that aren't there",
			"While a server loads, the game looks for each model and material in every search folder. The pack reads "
			.. "each folder once and answers \"not there\" from that, instead of trying to open the file.", S(10))
		settingToggle(blocks, "meowy_fast_lua_lookup", "Find the server's Lua files through an index",
			"The game scans the whole list of a server's Lua files for every file it loads. The pack uses the list's "
			.. "own index. Same files, same order.")
		settingToggle(blocks, "meowy_fast_lua_find", "Faster file.Find on the server's Lua",
			"Addons that list their own files make the game copy and test every entry each time. The pack walks only "
			.. "the entries that can match.")
		settingToggle(blocks, "meowy_fast_fonts", "Don't reload the font library for every font",
			"At each join the game registers a few hundred font files and loads a Windows library again for each one.")
		settingToggle(blocks, "meowy_pak_cache", "Decompress a map's files once",
			"Compressed maps are decompressed again on every read while they load. The pack keeps what it "
			.. "decompressed until the join is over.")
		settingToggle(blocks, "meowy_join_boost", "Full speed while a join loads",
			"Windows slows a game in the background down. While a join loads, the pack asks it not to, so you can "
			.. "alt-tab away without the join taking longer.")
		settingToggle(blocks, "meowy_skipmatreload_anyserver", "Skip the second material load on every server",
			"At the end of a join the game throws every material away and loads them all again (5 to 17 seconds on a "
			.. "big map). Off by default: a server whose downloads replace a texture that's already loaded would "
			.. "show the old one until the next map.")
		heading(blocks, "While you play")
		settingToggle(blocks, "meowy_fast_file_probes", "Skip checks for files that aren't there, while you play",
			"The first time a server shows you something new, the game looks for each of its files in every search "
			.. "folder, and each folder that doesn't have it costs a failed question to Windows: that is a large part "
			.. "of the stutter when new things appear. With this on, the pack answers from each folder's list of files, "
			.. "read once, while a server loads and while you play. On by default. While you play it has Windows "
			.. "watch the game's folders, so a file another program adds (a download, a file you save) is still found.", S(10))
		settingToggle(blocks, "meowy_fast_client_db", "Faster model loading: the game's database in WAL mode",
			"Every time a model loads, the game writes a line about it to its own database (cl.db), and by default each "
			.. "write creates and deletes a temporary file. In WAL mode it is one small write instead: in our test, 300 new "
			.. "models loaded in about 0.6 seconds instead of 1.0 to 1.3. Takes effect the next time the game starts; turning it off puts "
			.. "the database back as it was. On by default.", S(10))
		settingToggle(blocks, "meowy_skip_missing_downloads", "Skip files a server never delivers",
			"Some servers list files for you to download that their download host doesn't have, so every join asks for "
			.. "each one, waits, and gets nothing: on one server that was 15 seconds of every join. Once a file has failed to "
			.. "arrive on two joins in a row, the pack lets the game skip it on that server; every tenth join it is asked "
			.. "for again, in case the server fixed it. Nothing is changed in your game's folders. On by default.", S(10))
		settingToggle(blocks, "meowy_shader_warm", "Prepare shaders before you join (experimental)",
			"When something new first appears, the game waits while the graphics driver compiles its shaders, and the driver "
			.. "forgets them when the game closes. With this on, the pack keeps the shaders this PC drew with and, the next time "
			.. "the game starts, has the driver compile them at the main menu and while a server loads, drawing nothing on screen. "
			.. "The menu may run slower for a few seconds after the game starts. Off by default; takes effect at the main menu.", S(10))
		-- The Vulkan renderer (module.cpp, src/dxvk.h): 64-bit Garry's Mod only
		-- (meowy.DxvkNote is there only then). Its own switch: turning it on
		-- starts its crash guard over, and the guard's "off" shows as off.
		local dxvkSetting = meowy.DxvkNote and meowy.SettingOf and meowy.SettingOf("meowy_dxvk")
		if dxvkSetting then
			local note, guardOff = meowy.DxvkNote()
			local text = "Draws the game through Vulkan instead of Direct3D 9, with DXVK 3.1.1 (the pack puts its d3d9.dll next to "
				.. "gmod.exe, and takes it out again when you turn this off). On our server it ran smoother on the PC we tested: "
				.. "about 25% more frames on average and no long hitches in a 10-minute run, but it was slower in singleplayer, so "
				.. "it depends on the PC. Needs a graphics driver with Vulkan 1.3. Takes effect the next time the game starts. "
				.. "If the game closes unexpectedly twice in a row with it, it's turned off and you're told. Off by default."
			if isstring(note) and note ~= "" then text = text .. " " .. note end
			local t = UI.Toggle(nil, "Vulkan renderer (DXVK)", text, dxvkSetting:GetBool() and not guardOff, function(on)
				RunConsoleCommand("meowy_dxvk", on and "1" or "0")
				local said = meowy.DxvkPlayerChose and meowy.DxvkPlayerChose(on)
				if isstring(said) then MsgN("[Meowy Client Pack] Vulkan renderer: " .. said) end
			end)
			t.meowyToggle = "meowy_dxvk"
			t.gapBefore = S(10)
			blocks[#blocks + 1] = t
		end
		settingToggle(blocks, "meowy_frame_recorder", "Measure how smoothly the game runs",
			"Counts frame times while you play: the average, the 1% low, and each hitch with the files the game opened "
			.. "during it. Kept on this PC only; meowy_frames_status in the console shows it.", S(10))
		settingToggle(blocks, "meowy_hitch_sampler", "Find out what each hitch was doing",
			"When a frame runs long, the pack pauses the game's main thread for an instant, reads where it was, and lets it "
			.. "go on: models, materials, scripts, files or the graphics driver. It changes nothing in the game and costs "
			.. "nothing while frames are on time. Off by default: pausing a thread from outside is something anti-cheat "
			.. "software may dislike, so leave it off on servers that use one. Kept on this PC only (hitches.txt).")
		settingToggle(blocks, "meowy_idle_savings", "Save memory and CPU in the background",
			"Unloads the loading screen's browser while you play, and slows the main menu down while the game is in "
			.. "the background.")
		return blocks
	end

	pages.doctor = function()
		if not DoctorUI or not tips then
			return { UI.Text(nil, "The PC doctor couldn't run.", "MeowyPack.Body", C.body) }
		end
		-- Storage is measured (and cleared) on a worker thread: the page is shown
		-- again by itself when that's done (navPanel.Think, below).
		local rows, note, state = DoctorUI.storage()
		-- What this page was built from: a scan still running is waited for (not what meowy_storage saw).
		DoctorUI.clean.waiting = rows ~= nil and (state == nil or state.scanning == true or not state.done)
		return DoctorUI.build(tips, report, rows, note, state, function() if show then show("doctor") end end)
	end

	-- The page area: a quiet scrollbar, used only when a page is taller than
	-- the screen allows.
	local contentX = nav + 1
	local contentW = W - contentX
	local innerW = contentW - pad * 2
	local scroll = vgui.Create("DScrollPanel", card)
	scroll:SetPos(contentX, headerH)
	local vbar = scroll.GetVBar and scroll:GetVBar()
	if vbar then
		vbar:SetWide(S(6))
		if vbar.SetHideButtons then vbar:SetHideButtons(true) end
		vbar.Paint = function() end
		if vbar.btnGrip then vbar.btnGrip.Paint = function(_, w, h) draw.RoundedBox(w / 2, 0, 0, w, h, C.raised) end end
	end

	-- Left nav, with a divider on its right.
	local navPanel = vgui.Create("DPanel", card)
	navPanel:SetPos(0, headerH)
	navPanel.Paint = function(self, w, h)
		draw.RoundedBox(0, w - 1, 0, 1, h, C.divider)
		return true
	end

	local current
	local maxH = math.floor(ScrH() * 0.8)
	-- Shows a page and sizes the window to it (between 300 px and 80% of the screen).
	function show(id)
		current = id
		scroll:Clear()
		local holder = vgui.Create("DPanel")
		holder.Paint = function() end
		local blocks = pages[id]()
		for _, b in ipairs(blocks) do b:SetParent(holder) end
		local h = UI.stack(blocks, pad, pad, innerW, S(10)) + pad
		holder:SetSize(contentW, h)
		scroll:AddItem(holder)
		local H = math.min(math.max(headerH + h, S(300)), maxH)
		card:SetSize(W, H)
		card:SetPos(math.floor((ScrW() - W) / 2), math.floor((ScrH() - H) / 2))
		scroll:SetSize(contentW, H - headerH)
		navPanel:SetSize(nav, H - headerH)
		if scroll.InvalidateLayout then scroll:InvalidateLayout(true) end
	end
	-- The doctor's Storage block fills in by itself: once the folders are
	-- measured, the page (still the one showing) is built again with the rows.
	navPanel.meowyNav = true
	navPanel.Think = function()
		if transfer.again and current == "general" then
			transfer.again = false
			show("general")
			return
		end
		if current ~= "doctor" or not (DoctorUI and DoctorUI.storagePoll) then return end
		local ok, again = pcall(DoctorUI.storagePoll)
		if ok and again then show("doctor") end
	end

	-- Search: a box in the header. While it holds anything, the page is every
	-- switch and choice of General, Privacy and Performance whose title or
	-- description has all the words typed, under its tab's name.
	local SEARCHED = { { "general", "General" }, { "privacy", "Privacy" }, { "performance", "Performance" } }
	local query, beforeSearch = "", nil
	pages.search = function()
		local out = {}
		for _, tabOf in ipairs(SEARCHED) do
			local ok, blocks = pcall(pages[tabOf[1]])
			local first = true
			for _, b in ipairs(ok and blocks or {}) do
				local isSetting = (b.meowyToggle ~= nil or b.meowyChoice ~= nil) and b.title ~= nil
				local text = isSetting and ((b.title.text or "") .. " " .. (b.desc and b.desc.text or "")) or ""
				if isSetting and Logic.settingMatches(text, query) then
					if first then
						first = false
						local l = UI.Label(nil, tabOf[2])
						if #out > 0 then l.gapBefore = S(22) end
						out[#out + 1] = l
					end
					b.gapBefore = S(10)
					out[#out + 1] = b
				elseif b.Remove then
					b:Remove()   -- built for nothing: not left behind
				end
			end
		end
		-- Binds that say it: the key, the command, or what it does in words.
		local rows = {}
		for _, b in ipairs(allBinds() or {}) do
			if Logic.settingMatches(b.key .. " " .. b.command .. " " .. (b.what or ""), query) then rows[#rows + 1] = Logic.bindRow(b, T) end
		end
		if #rows > 0 then
			local l = UI.Label(nil, "Binds")
			if #out > 0 then l.gapBefore = S(22) end
			out[#out + 1] = l
			local details = UI.Details(nil, rows)
			details.gapBefore = S(10)
			details.meowyBinds = "found"
			out[#out + 1] = details
		end
		if #out == 0 then
			out[1] = UI.Text(nil, T("No setting or bind matches \"{0}\".", query), "MeowyPack.Body", C.body)
			out[1].meowySearchEmpty = true
		end
		return out
	end
	local search = vgui.Create("DTextEntry", card)
	search.meowySearch = true
	search:SetSize(S(200), S(32))
	search:SetPos(W - S(18) - x.w - S(14) - S(200), math.floor((headerH - S(32)) / 2))
	search:SetFont("MeowyPack.Body")
	search:SetUpdateOnType(true)
	search:SetPaintBackground(false)
	search:SetTextColor(C.text)
	search:SetCursorColor(C.text)
	search.Paint = function(self, w, h)
		UI.box(S(8), 0, 0, w, h, C.surface, self:HasFocus() and C.accent or C.border)
		if (self:GetValue() or "") == "" then draw.SimpleText(T("Search settings"), "MeowyPack.Body", S(10), h / 2, C.dim, UI.LEFT, UI.CENTER) end
		self:DrawTextEntryText(C.text, C.accentSoft or C.accent, C.text)
		return true
	end
	search.OnChange = function(self)
		local q = string.match(tostring(self:GetValue() or ""), "^%s*(.-)%s*$")
		if q == query then return end
		query = q
		if q == "" then
			show(pages[beforeSearch or ""] and beforeSearch or "general")
		else
			if current ~= "search" then beforeSearch = current end
			show("search")
		end
	end

	local navY = S(14)
	local function tab(id, label, badge, tone)
		local b = vgui.Create("DButton", navPanel)
		local shown = UI.tr(label)
		b:SetText(shown)
		b.text, b.badge, b.tabId = label, badge, id
		b:SetPos(S(12), navY)
		b:SetSize(nav - S(24), S(38))
		navY = navY + S(42)
		b.Paint = function(self, w, h)
			local t = UI.hover(self, self:IsHovered())
			local on = current == id
			if on then
				draw.RoundedBox(S(8), 0, 0, w, h, C.raised)
				draw.RoundedBox(S(2), 0, S(10), S(3), h - S(20), C.accent)
			elseif t > 0.01 then
				draw.RoundedBox(S(8), 0, 0, w, h, Color(255, 255, 255, 8 * t))
			end
			draw.SimpleText(shown, "MeowyPack.Button", S(14), h / 2, on and C.text or UI.mix(C.body, C.text, t), UI.LEFT, UI.CENTER)
			if self.badge then
				surface.SetFont("MeowyPack.Label")
				local _, ch = surface.GetTextSize("1")
				UI.chip(self.chipText or self.badge, w - S(10), math.floor(h / 2 - (ch + S(8)) / 2), tone, true)
			end
			return true
		end
		b.DoClick = function()
			-- A tab picked while searching: the search is over.
			if query ~= "" then
				query = ""
				search:SetText("")
			end
			show(id)
		end
		return b
	end
	tab("general", "General")
	tab("privacy", "Privacy")
	-- Performance: how many speed-ups should be running and aren't (a game update
	-- one doesn't recognise, or the crash guard), instead of a line in the console.
	local hooksOff = 0
	for _, e in ipairs(meowy.HookStatus and meowy.HookStatus() or {}) do
		if e.attention then hooksOff = hooksOff + 1 end
	end
	if hooksOff > 0 then
		local t = tab("performance", "Performance", hooksOff == 1 and "1 speed-up isn't running" or (hooksOff .. " speed-ups aren't running"), "amber")
		t.chipText = tostring(hooksOff)
	else
		tab("performance", "Performance")
	end
	tab("video", "Video")
	tab("binds", "Binds")
	video.onTab = function() return current == "video" and IsValid(back) end
	if DoctorUI then
		local n = tips and #tips or 0
		local t = tab("doctor", "PC doctor", tips and Doctor.summary(tips) or "?", n > 0 and "amber" or "green")
		t.chipText = tips and (n == 0 and "OK" or tostring(n)) or "?"
	end

	card.w = W
	back:Open(S(300))
	show(pages[startTab or ""] and startTab or "general")
	return back
end

-- The main menu's own list (Start New Game ... Options, Quit) gets a "Meowy
-- settings" entry after Options, through the menu page's JS: the stock
-- entry's look, plus a small accent dot. The code goes in once a page; it puts
-- the entry back whenever the page redraws (a MutationObserver), and reports
-- back through lua.Run so we know it's there.
-- "Continue" goes before Start New Game, out of game only: window.MeowyContinue
-- is [title, server, when] or null, set by the Lua side when it changes (looked
-- at every second), and only ever shown as text. A long server name is cut
-- short; the time always shows.
local ENTRY_JS = [==[
(function () {
	if (!window.MeowyEntry) {
		window.MeowyContinueEntry = function (ul) {
			var c = ul.querySelector('.meowy-continue-entry');
			var data = window.MeowyContinue;
			if (!data) { if (c) c.parentNode.removeChild(c); return; }
			if (!c) {
				var start = ul.querySelector('a[ng-href="#/newgame/"]') || ul.querySelector('a[href="#/newgame/"]');
				if (!start) return;
				c = document.createElement('li');
				c.className = 'meowy-continue-entry';
				var a = document.createElement('a');
				a.style.cursor = 'pointer';
				var title = document.createElement('span');
				title.className = 'meowy-continue-title';
				var sub = document.createElement('span');
				sub.style.cssText = 'display:block;font-size:14px;letter-spacing:0;font-weight:normal;opacity:0.85;'
					+ 'white-space:nowrap;margin:-3px 0 6px 0;';
				var server = document.createElement('span');
				server.className = 'meowy-continue-server';
				server.style.cssText = 'display:inline-block;max-width:260px;overflow:hidden;text-overflow:ellipsis;'
					+ 'white-space:nowrap;vertical-align:bottom;';
				var when = document.createElement('span');
				when.className = 'meowy-continue-when';
				sub.appendChild(server);
				sub.appendChild(when);
				a.appendChild(title);
				a.appendChild(sub);
				a.onclick = function () { lua.Run('MeowyClientPackContinue()'); };
				c.appendChild(a);
				start.parentNode.parentNode.insertBefore(c, start.parentNode);
			}
			var t = c.querySelector('.meowy-continue-title'), s = c.querySelector('.meowy-continue-server'),
				w = c.querySelector('.meowy-continue-when');
			if (t.textContent !== data[0]) t.textContent = data[0];
			if (s.textContent !== data[1]) { s.textContent = data[1]; s.title = data[1]; }
			if (w.textContent !== data[2]) w.textContent = data[2];
		};
		window.MeowyEntry = function () {
			var lists = document.querySelectorAll('.options ul');
			var added = false;
			for (var i = 0; i < lists.length; i++) {
				var ul = lists[i];
				window.MeowyContinueEntry(ul);
				if (ul.querySelector('.meowy-settings-entry')) continue;
				var links = ul.querySelectorAll('a'), after = null;
				for (var j = 0; j < links.length; j++) {
					if ((links[j].getAttribute('ng-click') || '').indexOf('OpenOptionsDialog') >= 0) { after = links[j].parentNode; break; }
				}
				if (!after) continue;
				var li = document.createElement('li');
				li.className = 'meowy-settings-entry';
				var a = document.createElement('a');
				a.style.cursor = 'pointer';
				a.textContent = 'Meowy settings';
				a.onclick = function () { lua.Run('MeowyClientPackOpenSettings()'); };
				li.appendChild(a);
				after.parentNode.insertBefore(li, after.nextSibling);
				added = true;
			}
			if (added) lua.Run('MeowyClientPackMenuEntry()');
		};
		var MO = window.MutationObserver || window.WebKitMutationObserver;
		if (MO && document.body) new MO(function () { window.MeowyEntry(); }).observe(document.body, { childList: true, subtree: true });
	}
})();
]==]

-- The whole call: the functions (with `withCode`: once a page), then the
-- Continue data, then the entries put in.
local function entryJS(continueData, withCode)
	return (withCode and ENTRY_JS or "") .. "window.MeowyContinue = " .. continueData .. ";\n"
		.. "if (window.MeowyEntry) window.MeowyEntry();\n"
		.. "if (window.MeowyShellContinue) window.MeowyShellContinue();\n"   -- the Meowy home screen's Continue (shell.js)
end

-- What Continue shows now, as a JS value: [title, second line] or null.
local function continueData(hide)
	if hide or not continueOn() or IsInGame() or IsInLoading() or not meowy.LastServer then return "null" end
	local address, name, since = meowy.LastServer()
	local e = Logic.continueEntry(address, name, since, os.time())
	if not e then return "null" end
	return "[" .. Logic.jsString(e.title) .. "," .. Logic.jsString(e.name) .. "," .. Logic.jsString(e.ago) .. "]"
end

-- Called from the menu page (lua.Run): menu state only, no arguments.
function MeowyClientPackOpenSettings() openSettings() end

-- doc: the page (menuPage.doc, bumped by menu_page.lua when one loads) the
-- code went into; data: the Continue data that page was last sent.
local entry = { menu = nil, ok = false, since = 0, nextCall = 0, doc = nil, data = nil }
function MeowyClientPackMenuEntry() entry.ok = true end

local function menuVisible()
	if IsInLoading() then return false end
	if not IsInGame() then return true end
	return gui and gui.IsGameUIVisible and gui.IsGameUIVisible() or false
end

-- Only if the entry can't be added (a different menu page): a pill at the
-- bottom left, above the menu's footer bar, with the accent dot.
local pill
local function updatePill(show)
	if not show then
		if IsValid(pill) then pill:SetVisible(false) end
		return
	end
	if not IsValid(pill) then
		UI.fonts()
		pill = vgui.Create("DButton")
		pill:SetText("Meowy settings")
		pill:SetFont("MeowyPack.Button")
		surface.SetFont("MeowyPack.Button")
		local tw = surface.GetTextSize("Meowy settings")
		pill.w, pill.h = tw + S(50), S(38)
		pill:SetSize(pill.w, pill.h)
		pill:SetContentAlignment(6)
		pill:SetTextInset(S(18), 0)
		pill.UpdateColours = function(self) return self:SetTextStyleColor(C.white) end
		pill.Paint = function(self, w, h)
			local t = UI.hover(self, self:IsHovered())
			UI.box(h / 2, 0, 0, w, h, Color(31 + 12 * t, 32 + 12 * t, 35 + 12 * t, 235), Color(42 + 40 * t, 43 + 20 * t, 47 + 30 * t))
			local d = S(8)
			draw.RoundedBox(d / 2, S(16), math.floor((h - d) / 2), d, d, C.accent)
		end
		pill.DoClick = function() openSettings() end
		pill:MakePopup()
		pill:SetKeyboardInputEnabled(false)   -- clicks only, never the keyboard
	end
	pill:SetPos(S(24), ScrH() - S(64) - pill.h)
	pill:SetVisible(true)
end

-- hideContinue: a rejoin is under way, so no Continue next to its card.
local function updateMenuEntry(now, hideContinue)
	local visible = menuVisible()
	if visible and IsValid(pnlMainMenu) and pnlMainMenu.Call then
		if entry.menu ~= pnlMainMenu then
			entry.menu, entry.ok, entry.since, entry.doc = pnlMainMenu, false, now, nil   -- a new menu page
		end
		-- The code once a page (it puts the entries back itself when the page
		-- redraws), the Continue data when it changes (in game it's null: once).
		if now >= entry.nextCall then
			entry.nextCall = now + 1
			local doc, data = menuPage.doc or 0, continueData(hideContinue)
			if entry.doc ~= doc or entry.data ~= data then
				pnlMainMenu:Call(entryJS(data, entry.doc ~= doc))
				entry.doc, entry.data = doc, data
			end
		end
	end
	-- The pill only when the entry hasn't shown up within 6 s of the menu being
	-- there (our own page has its own Meowy settings link).
	updatePill(visible and not entry.ok and not menuPage.ours and (not IsValid(pnlMainMenu) or now - entry.since > 6))
end

if concommand then
	concommand.Add("meowy_settings", function() openSettings() end, nil, "Meowy Client Pack: settings")
end

-- Prompts -------------------------------------------------------------------------
local function askOptIn(after)
	UI.Prompt({
		icon = { "signal", "accent" },
		title = "Stay connected through drops?",
		body = "If your connection drops for a moment, the game keeps waiting instead of giving up, "
			.. "and if you're disconnected anyway, the pack brings you back to the server you were on by itself, "
			.. "on any server. Never after a kick or a ban, and you can cancel it. "
			.. "Back within 3 minutes on Meowy Network, you usually keep your job, and your weapons, health and armor "
			.. "too unless you were just in a fight, restrained or downed. Not after a server restart, and at most 3 times an hour.",
		note = "Change it any time in Meowy settings, in the main menu.",
		buttons = {
			{ "Not now", "ghost", function() setEnabled(false) if after then after() end end },
			{ "Stay connected", "primary", function() setEnabled(true) if after then after() end end },
		},
		onDismiss = after,   -- Escape: asked again next start
	})
end

-- The reconnect card: top centre, non-modal, clicks only (doesn't take the keyboard).
local overlay
local function hideOverlay()
	if IsValid(overlay) then overlay:Remove() end
	overlay = nil
end
-- buttons: { { text, kind, fn }, ... }, right-aligned; busy shows a spinner;
-- progress (0..1 or nil) is a thin bar along the bottom: time used of the cap.
local function showOverlay(titleText, subText, buttons, busy, progress)
	if not IsValid(overlay) then
		UI.fonts()
		overlay = vgui.Create("DPanel")
		overlay.meowyOverlay = true
		overlay.w = S(460)
		overlay.Paint = function(self, w, h)
			UI.shadow(S(12), 0, 0, w, h)
			UI.box(S(12), 0, 0, w, h, C.window, C.border)
			local bar = self.progress and S(10) or 0
			if self.busy then UI.spinner(S(32), math.floor((h - bar) / 2), S(10), C.accentHi) end
			if self.progress then
				local bw, bh, by = w - S(24), S(3), h - S(9)
				draw.RoundedBox(S(2), S(12), by, bw, bh, C.raised)
				draw.RoundedBox(S(2), S(12), by, math.max(bh, bw * math.Clamp(self.progress, 0, 1)), bh, C.accent)
			end
			return true
		end
		overlay.title = UI.Text(overlay, "", "MeowyPack.Heading", C.text)
		overlay.sub = UI.Text(overlay, "", "MeowyPack.Small", C.body)
		overlay.buttons = {}
		overlay:MakePopup()
		overlay:SetKeyboardInputEnabled(false)
		UI.fadeIn(overlay)
	end
	overlay.progress = progress
	-- The layout is rebuilt only when the title, buttons or bar change; the
	-- status line (a countdown) is just re-wrapped in place.
	local key = titleText .. "|" .. tostring(busy) .. "|" .. tostring(progress ~= nil)
	for _, spec in ipairs(buttons) do key = key .. "|" .. spec[1] end
	if overlay.key == key and overlay.sub.text ~= subText then
		overlay.sub.text = subText
		overlay.sub:Fit(overlay.sub:GetWide())
	end
	if overlay.key ~= key then
		overlay.key, overlay.busy = key, busy
		overlay.title.text, overlay.sub.text = titleText, subText
		for _, b in ipairs(overlay.buttons) do b:Remove() end
		overlay.buttons = {}
		local buttonsW = 0
		for _, spec in ipairs(buttons) do
			local b = UI.Button(overlay, spec[1], spec[2], spec[3])
			overlay.buttons[#overlay.buttons + 1] = b
			buttonsW = buttonsW + b.w + S(8)
		end
		local pad = S(18)
		local bar = progress and S(10) or 0
		local left = busy and pad + S(36) or pad
		local textW = overlay.w - left - pad - buttonsW - S(8)
		local y = UI.stack({ overlay.title, overlay.sub }, left, pad, textW, S(3))
		local h = math.max(y + pad, S(38) + pad * 2) + bar
		overlay:SetSize(overlay.w, h)
		UI.row(overlay.buttons, 0, math.floor((h - bar - S(38)) / 2), overlay.w - pad)
	else
		-- Same buttons, maybe new handlers.
		for i, spec in ipairs(buttons) do
			local fn = spec[3]
			if overlay.buttons[i] then overlay.buttons[i].DoClick = function() if fn then fn() end end end
		end
	end
	overlay:SetPos(math.floor((ScrW() - overlay.w) / 2), S(28))
	-- Above GMod's own "Disconnected" dialog, which the engine opens after the drop.
	overlay:MoveToFront()
end

-- Watching the connection ------------------------------------------------------
-- Every decision goes to the console, so a live test shows why it did (or didn't) rejoin.
local function log(fmt, ...)
	MsgN("[Meowy Client Pack] " .. string.format(fmt, ...))
end
local function show(v) if v == nil then return "nil" end return tostring(v) end

-- What the hook guard did at this start (hooks.lua: join speed-ups turned off
-- after crashed joins, or back on), said once, over nothing else of the pack's.
if meowy.HookNotice then
	local started = SysTime()
	hook.Add("Think", "MeowyClientPack.HookNotice", function()
		if SysTime() - started < 4 or not menuVisible() or IsInGame() or IsInLoading()
			or IsValid(overlay) or IsValid(UI.current) then return end
		hook.Remove("Think", "MeowyClientPack.HookNotice")
		local title, body = meowy.HookNotice()
		if not title then return end
		UI.Prompt({
			icon = { "alert", "amber" },
			title = title,
			body = body,
			closable = true,
			buttons = { { "OK", "primary" } },
		})
	end)
end
-- The Vulkan renderer's crash guard turned it off at this start (module.cpp,
-- src/dxvk.h), said once, the same way.
if meowy.DxvkTripped and meowy.DxvkTripped() then
	local started = SysTime()
	hook.Add("Think", "MeowyClientPack.DxvkNotice", function()
		if SysTime() - started < 4 or not menuVisible() or IsInGame() or IsInLoading()
			or IsValid(overlay) or IsValid(UI.current) then return end
		hook.Remove("Think", "MeowyClientPack.DxvkNotice")
		UI.Prompt({
			icon = { "alert", "amber" },
			title = "The Vulkan renderer is off",
			body = "Garry's Mod closed unexpectedly twice in a row while it ran on the Vulkan renderer (DXVK), so the pack "
				.. "turned it off: from the next start the game uses Direct3D 9 again. To try it again, turn on Vulkan "
				.. "renderer in Meowy settings, Performance.",
			closable = true,
			buttons = { { "OK", "primary" } },
		})
	end)
end
local function fmtNum(v) return isnumber(v) and string.format("%.1f", v) or "nil" end

-- Joins a server the way the menu's own server browser does (the engine's
-- JoinServer). After a Wi-Fi drop the engine kept refusing
-- RunConsoleCommand("connect", address) with "Bad server address" while
-- the same address entered in the console got straight in. Never a password.
local function join(address)
	if JoinServer then return JoinServer(address) end
	RunConsoleCommand("connect", address)
end

-- Continue, clicked (the menu page's lua.Run, or meowy_continue): joins the
-- last server, read again here (native checks its address again). Never on its own.
function MeowyClientPackContinue()
	if IsInGame() or IsInLoading() or not continueOn() or not meowy.LastServer then return end
	local address = meowy.LastServer()
	if not isstring(address) or address == "" then return end
	log("continue: joining %s", address)
	join(address)
end
if concommand then
	concommand.Add("meowy_continue", function() MeowyClientPackContinue() end, nil,
		"Meowy Client Pack: join the last server you played on (the main menu's Continue)")
end

local onOurs, ourAddress = false, nil
-- The server whose connection is being watched: ours or another public one.
local onTracked, trackedAddress, trackedKind = false, nil, nil
-- Automatic rejoins to a server that isn't ours: address -> { SysTime, ... }.
local OTHER_REJOINS, OTHER_WINDOW = 3, 3600
local otherRejoins = {}
local function otherRejoinsLeft(address, now)
	local kept = {}
	for _, at in ipairs(otherRejoins[address] or {}) do if now - at < OTHER_WINDOW then kept[#kept + 1] = at end end
	otherRejoins[address] = kept
	return #kept < OTHER_REJOINS
end
-- "Meowy Network" for our own server, "the server" for any other.
local function whereOf(e) return e and e.kind == "other" and "the server" or "Meowy Network" end
local onOther, markedName = false, nil   -- on another (public) server, and the name it was marked with
local continueMarked                     -- the name this connection was kept for Continue with
local armed = false      -- got into the game on our server since the last rejoin try
local last               -- { timingOut, silence, at }: the engine's latest sample of our connection
local episode            -- { s, address, phase = "waiting" | "probing" | "joining", ... }
local stoppedUntil = 0   -- how long the "couldn't reconnect" note stays
local probeId = 0

-- A join turned away because the server is still starting up (gluapack, after
-- a restart: Logic.startingUp) is tried again by itself, a few times. Not while
-- a rejoin is running: that has its own retries (classifyRefusal says "retry").
do
	local seenAt, streak, retryAt, retryTo
	hook.Add("Think", "MeowyClientPack.StartupRetry", function()
		if not meowy.ResilienceLastDisconnect then return end
		local now = SysTime()
		if retryAt then
			-- (Not IsInLoading: it stays true while the refusal's message is up.)
			if episode or IsInGame() then retryAt = nil return end   -- something else is joining, or in
			if now >= retryAt then
				retryAt = nil
				log("join: %s was still starting up: trying again (%d of %d)", retryTo, streak.count, Logic.STARTUP_RETRY_MAX)
				join(retryTo)
			end
			return
		end
		local reason, ago, address = meowy.ResilienceLastDisconnect()
		if not (isnumber(ago) and ago < 3 and Logic.startingUp(reason)) then return end
		local at = now - ago
		if seenAt and math.abs(at - seenAt) < 0.5 then return end   -- this one is handled
		seenAt = at
		if episode then return end
		local go
		streak, go = Logic.startupRetry(streak, address, now)
		if go then
			retryAt, retryTo = now + Logic.STARTUP_RETRY_DELAY, address
		else
			log("join: %s still starting up after %d tries: not trying again", show(address), streak and streak.count or 0)
		end
	end)
end

local function closeNote()
	stoppedUntil = 0
	hideOverlay()
end

local function finish(why, show)
	local e = episode
	if e then log("reconnect: stopped (%s)", why or "no longer needed") end
	episode = nil
	if show and why then
		local text = why:sub(1, 1):upper() .. why:sub(2) .. "."
		if e and Logic.offerRejoin(e.s) then
			-- Gave up (not a kick, ban, password or the player cancelling): the
			-- card stays, with one click to try once more.
			local address, other = e.address, e.kind == "other"
			showOverlay("Couldn't reconnect to " .. whereOf(e), text, {
				{ "Close", "secondary", closeNote },
				{ "Rejoin now", "primary", function()
					closeNote()
					-- The address is the engine's own, kept from the connection that
					-- ended (never text); another server's was a public one.
					if isstring(address) and (other or meowy.IsOurServer(address)) then
						log("reconnect: Rejoin now -> joining %s", address)
						join(address)
					end
				end },
			}, false)
			stoppedUntil = math.huge   -- until Close, or the player is on a server again
		else
			showOverlay("Couldn't reconnect to " .. whereOf(e), text, { { "Close", "secondary", closeNote } }, false)
			stoppedUntil = SysTime() + 10
		end
	else
		hideOverlay()
	end
end

local function cancel()
	if episode then Logic.stop(episode.s, "cancelled", "cancelled") end
	finish("cancelled", false)
end

local function steamOnline()
	if not meowy.ResilienceSteamOnline then return nil end
	return meowy.ResilienceSteamOnline()
end

local function steamOffline()
	if not meowy.ResilienceSteamOnline then return nil end
	local on = meowy.ResilienceSteamOnline()
	if on == nil then return nil end
	return not on
end

-- Asks the server whether it's up: the pack's own A2S query over plain UDP
-- (it works while Steam is offline), else GMod's serverlist.PingServer.
local function probe(now)
	probeId = probeId + 1
	local id = probeId
	episode.phase, episode.probeUntil = "probing", now + 9
	local function result(answered, locked)
		if not episode or episode.phase ~= "probing" or id ~= probeId then return end
		local t = SysTime()
		local offline = answered and steamOffline() or nil
		local act = Logic.onProbe(episode.s, answered, locked, t, math.random(), offline)
		if episode.s.waitingFor == "down" then
			log("reconnect: server still up %s s after the end (a restart joins only once it went down) -> asking again in %s s",
				fmtNum(t - episode.s.startedAt), fmtNum(episode.s.nextAt - t))
		else
			log("reconnect: attempt %d, server %s%s -> %s", episode.s.attempt,
				answered and "answered" or "didn't answer", offline and ", Steam offline" or "",
				act == "wait" and ("next try in " .. fmtNum(episode.s.nextAt - t) .. " s") or act)
		end
		-- No "is a join already under way?" check here: IsInLoading()/IsInGame()
		-- stay true through GMod's disconnect dialog and teardown, and fooled
		-- that check into waiting forever. A join of the player's own that
		-- already has a connection ends this rejoin through the engine state
		-- (tickEpisode); one that doesn't is replaced by this connect.
		if act == "join" then
			episode.phase, episode.joinAt, episode.sawLoading, episode.reachedOurs = "joining", t, false, false
			log("reconnect: joining %s", episode.address)
			join(episode.address)
		elseif act == "wait" then
			episode.phase = "waiting"
		elseif act == "steam" then
			-- The server is up; only Steam is still logging back on. Check it every
			-- second (no server query, not a try) and join as soon as it's back.
			episode.phase, episode.nextSteam = "steam", t + 1
			log("reconnect: waiting for Steam to reconnect (up to %d s from the drop)", Logic.capFor(episode.s))
		else
			finish(episode.s.stopped, Logic.announceStop(episode.s))
		end
	end
	episode.result = result
	episode.native = meowy.ResilienceProbe and meowy.ResilienceProbe(episode.address) or false
	if not episode.native then
		serverlist.PingServer(episode.address, function(ping, name, desc, map, players, maxplayers, bots, pass)
			result(isnumber(players), pass == true)
		end)
	end
end

local function tickEpisode(now, state, address)
	local e = episode
	if not settings.enabled then return cancel() end
	-- On the server this rejoin is for again (its engine address), or on another.
	local connected = state == "ours" or state == "other"
	local same = connected and address == e.address
	-- Only a real connection ends a rejoin early: the player is on our server
	-- again, or joined another one. Not IsInGame()/IsInLoading(): for a moment
	-- after the drop (GMod's disconnect dialog, the teardown) they still say
	-- "in game", which ended every rejoin the moment it started.
	if e.phase ~= "joining" then
		if same then return finish(e.kind == "other" and "back on the server" or "back on our server", false) end
		if connected then return finish("joined another server", false) end
	end
	if e.phase == "waiting" then
		if e.s.stopped then return finish(e.s.stopped, Logic.announceStop(e.s)) end
		if Logic.confirmingDown(e.s) then
			-- A restart notice, but the server hasn't gone down yet: it may be the
			-- player's own Disconnect, a kick or a join elsewhere. Nothing shown.
			hideOverlay()
		else
			local wait = math.max(0, math.ceil(e.s.nextAt - now))
			local status = e.s.attempt == 0 and "Starting..."
				or (e.s.mode == "restart" and "The server is restarting. " or "The server didn't answer. ")
					.. (wait > 0 and ("Trying again in %d s."):format(wait) or "Checking now...")
			showOverlay("Reconnecting to " .. whereOf(e), status, { { "Cancel", "secondary", cancel } }, true,
				(now - e.s.startedAt) / Logic.capFor(e.s))
		end
		if now >= e.s.nextAt then probe(now) end
	elseif e.phase == "steam" then
		showOverlay("Waiting for Steam to reconnect",
			"The server is up. Rejoining as soon as Steam is back.", { { "Cancel", "secondary", cancel } }, true,
			(now - e.s.startedAt) / Logic.capFor(e.s))
		if now >= e.nextSteam then
			e.nextSteam = now + 1
			local act = Logic.onSteamCheck(e.s, steamOnline(), now)
			if act == "probe" then
				log("reconnect: Steam is back; checking the server once more")
				probe(now)
			elseif act == "stop" then
				return finish(e.s.stopped, Logic.announceStop(e.s))
			end
		end
	elseif e.phase == "probing" then
		if e.native then
			local answered, locked = meowy.ResilienceProbeResult()
			if answered ~= nil then return e.result(answered, locked) end
		end
		if now > e.probeUntil then e.result(false, false) end
	elseif e.phase == "joining" then
		hideOverlay()   -- the loading screen shows the join
		if connected and not same then return finish(nil, false) end
		if same and IsInGame() and not IsInLoading() then return finish("back in the game", false) end
		if IsInLoading() then e.sawLoading = true end
		-- A join whose connection came up and then ended is judged where it
		-- ends (joinEnded). Here: one that never got a connection.
		if e.reachedOurs then return end
		local waited = now - e.joinAt
		-- The engine said why the join ended ("Disconnected: <reason>",
		-- since this join started): judged at once, not after JOIN_WAIT.
		local reason, ago
		if meowy.ResilienceLastDisconnect then reason, ago = meowy.ResilienceLastDisconnect() end
		if isstring(reason) and isnumber(ago) and ago < waited then
			local kind = Logic.classifyRefusal(reason)
			log("reconnect: join refused after %s s (%s) -> %s", fmtNum(waited), reason, kind)
			Logic.onJoinFailed(e.s, kind, now, math.random())
			if e.s.stopped then return finish(e.s.stopped, Logic.announceStop(e.s)) end
			e.phase = "waiting"
			return
		end
		local turnedAway = e.sawLoading and not IsInLoading() and not IsInGame()
		if turnedAway or waited >= Logic.JOIN_WAIT then
			if not turnedAway then RunConsoleCommand("disconnect") end   -- stop the engine's own retries
			local kind = Logic.classifyJoinEnd({ reachedOurs = false, waited = waited })
			log("reconnect: join got no connection (%s after %s s) -> %s", turnedAway and "turned away" or "no answer", fmtNum(waited), kind)
			Logic.onJoinFailed(e.s, kind, now, math.random())
			if e.s.stopped then return finish(e.s.stopped, Logic.announceStop(e.s)) end
			e.phase = "waiting"
			e.s.nextAt = math.max(e.s.nextAt, now + 1)   -- let the disconnect settle
		end
	end
end

-- A join's connection to our server came up, then ended before the player was in.
local function joinEnded(now, facts)
	local e = episode
	local kind = Logic.classifyJoinEnd({ reachedOurs = true, timingOut = facts.timingOut, silence = facts.silence })
	log("reconnect: the join's connection ended (timingOut=%s, silence=%s) -> %s", show(facts.timingOut), fmtNum(facts.silence), kind)
	Logic.onJoinFailed(e.s, kind, now, math.random())
	if e.s.stopped then return finish(e.s.stopped, Logic.announceStop(e.s)) end
	e.phase = "waiting"
end

-- Shown once at start-up (after a crash on a server), then the opt-in question.
local crashed, crashedName = meowy.ResilienceCrashedSession()
local startAt, startupDone, timeoutChecked = SysTime(), false, false

-- Once, a few seconds after start (config.cfg has run by then): staying
-- connected is on but cl_timeout lost our 60 (a crash before the engine saved
-- it at exit, or a config file): set it again, every start, so config.cfg is
-- never rewritten by the pack. A value the player chose since stays.
local function keepTimeout()
	if not settings.enabled then return end
	local current = clTimeout()
	if not Logic.reapplyTimeout(current, settings.saved_cl_timeout) then return end
	log("cl_timeout is %s again while staying connected is on; setting %s", tostring(current), Logic.TIMEOUT_CL)
	RunConsoleCommand("cl_timeout", Logic.TIMEOUT_CL)
end

-- The first start with the pack (and, once, the first on 1.8.1 for an install
-- that had it before): what it does, and the settings that are the
-- player's to decide rather than a default's. Shown once: "welcome_1" in
-- repairs.txt. Answered or dismissed, it doesn't come back.
local WELCOME_MARK = "welcome_1\n"
local function welcomeSeen()
	if not (meowy.MenuFileRead and meowy.MenuFileWrite) then return true end
	return string.find(meowy.MenuFileRead("repairs") or "", WELCOME_MARK, 1, true) ~= nil
end
local function askWelcome(after)
	if welcomeSeen() then if after then after() end return end
	local finished = false
	local function finish()
		if finished then return end
		finished = true
		local done = meowy.MenuFileRead("repairs") or ""
		if not string.find(done, WELCOME_MARK, 1, true) then meowy.MenuFileWrite("repairs", done .. WELCOME_MARK) end
		if after then after() end
	end
	local back, card = UI.Modal(600, finish)
	back.meowyWelcome = true
	local pad = S(28)
	local inner = card.w - pad * 2
	local blocks = { UI.Text(card, "Welcome to the Meowy Client Pack", "MeowyPack.Title", C.text) }
	local body = UI.Text(card, "It makes Garry's Mod join servers faster, adds this home screen, Find servers and a "
		.. "searchable console, turns on multicore rendering, and tells you when a server changed your settings. It "
		.. "works on every server. These are yours to decide:", "MeowyPack.Body", C.body)
	body.gapBefore = S(8)
	blocks[#blocks + 1] = body
	local function choice(name, title, text)
		local o = meowy.SettingOf and meowy.SettingOf(name)
		if not o then return end
		local t = UI.Toggle(card, title, text, o:GetBool(), function(on) RunConsoleCommand(name, on and "1" or "0") end)
		t.meowyToggle = "welcome_" .. name
		t.gapBefore = S(14)
		blocks[#blocks + 1] = t
	end
	choice("meowy_serverlist_reports", "Help check other servers' player counts",
		"After a while on another server, the pack tells Meowy Network who was really connected there (the other "
		.. "players' Steam IDs, pings and times). That is how servers with fake player counts are found. Off: "
		.. "nothing about the servers you play on is sent.")
	choice("meowy_data_sandbox", "A separate data folder for every server",
		"Any server can read everything in garrysmod/data, other servers' files included. On: each server gets a "
		.. "folder of its own, and your own files (PAC3 outfits, dupes) stay off servers too. Off: one folder, as "
		.. "the game does.")
	choice("meowy_hook_reports", "Tell Meowy Network when a speed-up stops working",
		"After a Garry's Mod update a speed-up may stop recognising the game. On: at most once a day the pack "
		.. "sends its version, the game's build and what each speed-up is doing. Nothing about you, your PC or "
		.. "your servers. Off: nothing is sent.")
	local note = UI.Text(card, "Every setting, each with what it does and sends, is in Meowy settings in the main menu.",
		"MeowyPack.Small", C.dim)
	note.gapBefore = S(14)
	blocks[#blocks + 1] = note
	local y = UI.stack(blocks, pad, pad, inner)
	local function close(fn)
		back.dismissed = true   -- answered: not a dismissal
		back:Remove()
		finish()
		if fn then fn() end
	end
	local buttons = {
		UI.Button(card, "All settings", "ghost", function() close(function() openSettings("privacy") end) end),
		UI.Button(card, "Done", "primary", function() close() end),
	}
	y = y + S(26)
	y = y + UI.row(buttons, pad, y, inner) + pad
	back:Open(y)
end

-- One prompt at a time: the crash card first, then the welcome, then the opt-in question.
local function startup()
	local function optIn()
		askWelcome(function() if not settings.asked then askOptIn() end end)
	end
	-- The crash explainer (crash.lua, a later chunk): what the crash was, in
	-- plain words. The rejoin cards get a button for it; a crash with no server
	-- to rejoin (the main menu, singleplayer) is offered on its own, once.
	local function whatHappened(rejoin)
		if not (meowy.CrashLast and meowy.CrashExplain and meowy.CrashLast()) then return nil end
		if meowy.CrashMarkSeen then meowy.CrashMarkSeen() end   -- offered here: not again at the next start
		return { "What happened?", "ghost", function() meowy.CrashExplain({ rejoin = rejoin, after = optIn }) end }
	end
	if crashed and meowy.IsOurServer(crashed) then
		local address = crashed
		local rejoin = function()
			if meowy.IsOurServer(address) then join(address) end
		end
		local buttons = { { "Not now", "ghost", optIn }, { "Rejoin", "primary", rejoin } }
		local details = whatHappened(rejoin)
		if details then table.insert(buttons, 1, details) end
		UI.Prompt({
			icon = { "signal", "accent" },
			title = "Rejoin Meowy Network?",
			body = "Garry's Mod closed unexpectedly while you were playing. Jump back in?",
			closable = true,
			buttons = buttons,
			onDismiss = optIn,
		})
		return
	end
	if crashed then
		-- Another server (native checked it's a public a.b.c.d:port): one click
		-- connects; nothing automatic.
		local address = crashed
		local name = isstring(crashedName) and crashedName ~= "" and crashedName or address
		-- JoinServer, as every other join: the engine refuses RunConsoleCommand("connect", address).
		local rejoin = function() join(address) end
		local buttons = { { "Not now", "ghost", optIn }, { "Rejoin", "primary", rejoin } }
		local details = whatHappened(rejoin)
		if details then table.insert(buttons, 1, details) end
		UI.Prompt({
			icon = { "signal", "accent" },
			title = "Rejoin the server?",
			body = "Garry's Mod closed unexpectedly while you were on " .. name .. " (" .. address .. "). Jump back in?",
			closable = true,
			buttons = buttons,
			onDismiss = optIn,
		})
		return
	end
	-- A crash in the last day with no server to rejoin: said once.
	if meowy.CrashUnseen and meowy.CrashExplain and meowy.CrashUnseen(86400) then
		meowy.CrashExplain({ after = optIn })
		return
	end
	optIn()
end

local nextLook, entryFailed = 0, false
hook.Add("Think", "MeowyClientPack.Resilience", function()
	local now = SysTime()

	-- Every frame: the engine's own view of our connection, and the moment it goes.
	local state, address, timingOut, quiet = meowy.ResilienceWatch()
	local ended
	-- The connection being watched ended: nothing connected any more, or the
	-- engine is on a different server now.
	local connected = state == "ours" or state == "other"
	local watchable = state == "ours" or (state == "other" and isstring(address) and address ~= "")
	if onTracked and (state == "none" or (connected and address ~= trackedAddress)) then
		local wasOurs = trackedKind == "ours"
		if wasOurs then
			onOurs = false
			meowy.ResilienceSession(false)
		end
		-- Only a sample from just before counts (the menu runs every frame;
		-- a few "unknown" frames while the engine tears the connection down are fine).
		local fresh = last and now - last.at < 3 or false
		-- A restart notice counts for the server that gave it (meowy.ExpectRestart:
		-- ours, or after 1.10.0 any public server the player was on).
		local expected, expectedOn = meowy.ResilienceRestartExpected()
		ended = { connectionEnded = state == "none", restartExpected = expected == true and (wasOurs or expectedOn == trackedAddress) or false }
		if fresh then ended.timingOut, ended.silence = last.timingOut, last.silence end   -- false stays false
		meowy.ResilienceClearRestart()   -- used (or not): either way it's spent, and never carried to another server
		ended.fresh, ended.state, ended.sampleAge = fresh, state, last and (now - last.at) or nil
		ended.address, ended.kind = trackedAddress, trackedKind
		onTracked, trackedAddress, trackedKind, last = false, nil, nil, nil
	end
	if watchable then
		if state == "ours" then
			if not onOurs then
				meowy.ResilienceSession(true, meowy.JoiningName or "")
				log("connected to our server %s; connection reading: timingOut=%s, silence=%s%s", show(address), show(timingOut),
					fmtNum(quiet), timingOut == nil and " (couldn't read it: a drop won't be recognised)" or "")
			end
			onOurs, ourAddress = true, address
		elseif not onTracked then
			log("connected to %s; connection reading: timingOut=%s, silence=%s%s", show(address), show(timingOut),
				fmtNum(quiet), timingOut == nil and " (couldn't read it: a drop won't be recognised)" or "")
		end
		onTracked, trackedAddress, trackedKind = true, address, state
		last = { timingOut = timingOut, silence = quiet, at = now }
		if episode and episode.phase == "joining" and episode.address == address then episode.reachedOurs = true end
		if IsInGame() and not IsInLoading() then armed = true end
	end

	-- Any other server: remembered too (the address is the engine's, and only a
	-- public one is kept), so a crash there can offer a rejoin. Marked again
	-- when its name arrives during the join.
	if state == "other" then
		local name = meowy.JoiningName or ""
		if not onOther or name ~= markedName then
			onOther, markedName = true, name
			meowy.ResilienceSession(true, name)
		end
	elseif onOther then
		onOther, markedName = false, nil
		if state == "none" then meowy.ResilienceSession(false) end
	end

	-- Continue: kept once the player is in the game on a server (again when its
	-- name arrives or changes); native keeps only ours or a public address.
	if state == "ours" or state == "other" then
		local name = meowy.JoiningName or ""
		if IsInGame() and not IsInLoading() and continueMarked ~= name and continueOn() and meowy.LastServerMark then
			continueMarked = name
			meowy.LastServerMark(name)
		end
	else
		continueMarked = nil
	end

	if ended then
		local mode, needDown = Logic.classifyEnd(ended)
		local decision
		if episode and episode.phase == "joining" then
			decision = "part of a rejoin attempt"
		elseif episode then
			decision = "no rejoin: one is already running"
		elseif not settings.enabled then
			decision = "no rejoin: staying connected is off"
		elseif not armed then
			decision = "no rejoin: not in the game since the last try"
		elseif not (isstring(ended.address) and ended.address ~= "") then
			decision = "no rejoin: no address"
		elseif ended.kind == "ours" and not meowy.IsOurServer(ended.address) then
			decision = "no rejoin: no address of ours"
		elseif ended.kind == "other" and mode and not otherRejoinsLeft(ended.address, now) then
			decision = "no rejoin: " .. OTHER_REJOINS .. " automatic rejoins to this server in the last hour"
		elseif not mode then
			decision = ended.connectionEnded and (ended.timingOut == nil and "no rejoin: no engine sample" or "no rejoin: packets were still arriving")
				or "no rejoin: joined another server"
		else
			decision = "rejoin (" .. mode .. ")"
		end
		log("connection ended: state=%s, fresh sample=%s (%s s old), timingOut=%s, silence=%s, restartExpected=%s, armed=%s, enabled=%s -> %s",
			show(ended.state), show(ended.fresh), fmtNum(ended.sampleAge), show(ended.timingOut), fmtNum(ended.silence),
			show(ended.restartExpected), show(armed), show(settings.enabled), decision)
		if episode and episode.phase == "joining" then
			local ok, err = pcall(joinEnded, now, ended)
			if not ok then ErrorNoHalt("[Meowy Client Pack] reconnect: " .. tostring(err) .. "\n") finish(nil, false) end
		elseif decision:sub(1, 6) == "rejoin" then
			armed = false   -- the next try needs the player in the game again
			episode = { s = Logic.start(mode, now, math.random(), needDown), address = ended.address, kind = ended.kind, phase = "waiting" }
			if ended.kind == "other" then
				local list = otherRejoins[ended.address] or {}
				list[#list + 1] = now
				otherRejoins[ended.address] = list
			end
			log("reconnect: %s, first try in %s s, giving up after %d s%s", mode, fmtNum(episode.s.nextAt - now), Logic.CAP[mode] or 0,
				episode.s.needDown and (", joining only once the server has gone down (still up after " .. Logic.UP_WAIT .. " s: not a restart)") or "")
		end
	end

	if now < nextLook then return end
	nextLook = now + 0.2

	local okEntry, entryErr = pcall(updateMenuEntry, now, episode ~= nil)
	if not okEntry and not entryFailed then
		entryFailed = true   -- report once, not five times a second
		ErrorNoHalt("[Meowy Client Pack] settings entry: " .. tostring(entryErr) .. "\n")
	end

	if not timeoutChecked and now - startAt > 3 then
		timeoutChecked = true
		local ok, err = pcall(keepTimeout)
		if not ok then ErrorNoHalt("[Meowy Client Pack] cl_timeout: " .. tostring(err) .. "\n") end
	end

	-- Started straight into a join (a Steam join link): no point offering one after.
	if not startupDone and (IsInGame() or IsInLoading()) then crashed = nil end
	if not startupDone and now - startAt > 3 and not IsInGame() and not IsInLoading() then
		startupDone = true
		local ok, err = pcall(startup)
		if not ok then ErrorNoHalt("[Meowy Client Pack] " .. tostring(err) .. "\n") end
	end

	if episode then
		local ok, err = pcall(tickEpisode, now, state, address)
		if not ok then
			ErrorNoHalt("[Meowy Client Pack] reconnect: " .. tostring(err) .. "\n")
			finish(nil, false)
		end
	elseif IsValid(overlay) and stoppedUntil > 0 and (now > stoppedUntil or state == "ours" or state == "other") then
		closeNote()   -- the note's time is up, or the player is on a server again
	end
end)

-- meowy_resilience_debug: the engine's live reading and what the pack would do,
-- to check the net-channel reads in game. Prints only; changes nothing.
if concommand then
	concommand.Add("meowy_resilience_debug", function()
		local state, address, timingOut, quiet = meowy.ResilienceWatch()
		log("debug: state=%s, address=%s, timingOut=%s, silence=%s (nil = couldn't read)",
			show(state), show(address), show(timingOut), fmtNum(quiet))
		log("debug: enabled=%s, armed=%s, on our server=%s, last sample %s, restartExpected=%s, Steam online=%s",
			show(settings.enabled), show(armed), show(onOurs),
			last and (fmtNum(SysTime() - last.at) .. " s ago") or "none",
			show(meowy.ResilienceRestartExpected()),
			show(meowy.ResilienceSteamOnline and meowy.ResilienceSteamOnline()))
		if episode then
			local s = episode.s
			log("debug: rejoin %s to %s: phase=%s, attempt=%d, failed joins=%d, next try in %s s, waiting for %s, %s s of %d",
				s.mode, show(episode.address), episode.phase, s.attempt, s.failedJoins, fmtNum(s.nextAt - SysTime()),
				show(s.waitingFor), fmtNum(SysTime() - s.startedAt), Logic.capFor(s))
		else
			log("debug: no rejoin running")
		end
	end, nil, "Meowy Client Pack: print the connection reading and the rejoin state")
end
