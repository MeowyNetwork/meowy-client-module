-- Meowy home screen (U5 shell, preview; meowy_menu 1). Runs in its own function
-- at the end of resilience.lua's chunk (module.cpp), with its locals in scope:
-- log, menuOn, menuVisible, menuPage.
--
-- Our home lives inside Garry's Mod's own menu page (src/menu/shell.js): the
-- stock main screen's list and news are hidden by a style rule while it's on,
-- and its links are the page's own routes. Nothing is reloaded, so going to
-- Find servers and back is instant, and the stock page keeps everything its Lua
-- sent it (version, gamemodes, maps, the in-game state). In game the Escape menu
-- is the stock one, with the Escape card.
--
-- The page asks for actions through meowy.post(kind, value): a fixed table of
-- message types, each checking its value, and only while our home is on.
--
-- Also, on or off: the menu page's zoom (meowy_menu_scale, U1). Garry's Mod
-- draws the page at the same pixel size on any screen; a CSS zoom on the root
-- makes it readable at 1440p and 4K (auto: screen height / 1080).
local REFRESH = 1   -- seconds between MeowyShell(on) calls while our home shows

local zoomSent                -- the zoom this page has (nil after a reload)
local hatch = false           -- "Use Garry's Mod's menu": stock for the rest of this start
local bridged                 -- the menu's browser panel the bridge is on
local nextLook, sent, sentAt, wasOn, failedTick = 0, nil, 0, false, false
local loaded                  -- the script is in this page (shell.js; it stays until the page reloads): sent once a page
local wasAway = false         -- loading or in game, as of the last look
-- Bumped when a join starts (Find servers' join, the party's "Take the party
-- here", or any loading): work for the browser from before it is dropped.
local joinGen = 0

local js
local function shellJs()
	if js == nil then
		js = meowy.MenuShellJs and meowy.MenuShellJs() or ""
		if not isstring(js) then js = "" end
	end
	return js
end

-- Whether our home should show now.
local function wanted()
	return menuOn() and not hatch and menuVisible() and not IsInGame() and not IsInLoading()
		and IsValid(pnlMainMenu) and pnlMainMenu.Call ~= nil and shellJs() ~= ""
end

-- Find servers on the home screen (U6, src/menu/browser.js): every list Garry's
-- Mod's browser has (Internet, Favourites, History, Local network) and Friends,
-- sent to the page in batches as the servers answer. Internet and Friends come
-- straight from Steam (server_query.h; Internet with players first, then the
-- empty ones), the others from the game's own query. Servers on Garry's Mod's
-- blacklist (mainmenu.lua's IsServerBlacklisted) are left out, as its browser
-- leaves them out, and the honest server list's tags come along ([FAKE - 12
-- real] shows the real count). The page asks for a server by its number; the
-- addresses it's sent are only shown. Every server string goes to the page as
-- an escaped string and is shown as text.
local BROWSE_MAX = 30000
local BROWSE_TABS = { internet = true, favorite = true, history = true, lan = true, friends = true }
local BROWSE_CATS = { rp = true, pvp = true, pve = true, other = true, none = true }
local BROWSE_PREFS = "meowy_browser_prefs"
-- The browser's hide list (a JSON list of addresses) and filter presets (a
-- JSON list), kept as the page sent them and sent back with the first list.
local BROWSE_HIDDEN, BROWSE_PRESETS = "meowy_browser_hidden", "meowy_browser_presets"
-- Rows by number, across lists: { address, tab }. A new list of a tab drops that tab's old rows.
-- byAddr: this list's row numbers by address; fromIndex: rows the index gave
-- that Steam hasn't answered for yet; known: what each index row said last;
-- ping: { ms, hint kind } a row was last sent with.
local browse = { gen = 0, rows = {}, nextI = 0, seen = {}, ws = {}, pinged = {}, byAddr = {}, fromIndex = {}, known = {}, ping = {} }
local function tagValue(tags, key) return (" " .. (tags or "") .. " "):match(" " .. key .. ":(%S+)") end
local function ipv4(address) return isstring(address) and address:match("^%d+%.%d+%.%d+%.%d+:%d+$") ~= nil end

-- Meowy's server index (MR3: server_index.h, browse_logic.lua). The Internet
-- list fills from it at once; Steam's own list then updates those rows in
-- place (pings, counts) and adds any the index missed. Nothing is removed.
-- Switched off, unreachable or too old, the list is Steam's alone, as before.
-- Pings Steam measured are remembered per server network (/24) in
-- %LOCALAPPDATA%\MeowyClientPack\pings.json and shown as hints next time.
local indexSetting = meowy.Setting and meowy.Setting("meowy_server_index", "1",
	"Meowy Client Pack: Find servers starts from Meowy's server index, then asks Steam (0 = Steam alone)")
local INDEX_FRESH = 60   -- seconds: an index fetched this recently is used as it is
local idx = { rows = nil, at = 0, got = -math.huge, lat = nil, lon = nil, fetching = false, last = "not fetched yet" }
local HINT_SEEN, HINT_DISTANCE, HINT_NONE = 1, 2, 3   -- row.ph: where a ping that Steam hasn't measured came from
local pingMem, pingDirty
local function today() return math.floor(os.time() / 86400) end
local function indexWanted() return meowy.ServerIndexFetch ~= nil and (indexSetting == nil or indexSetting:GetBool()) end
Home.indexWanted = indexWanted   -- home.lua's shared Workshop lists ask only with the index allowed
local function indexAge() return math.max(0, os.time() - idx.at) end
local function indexFresh(now) return idx.rows ~= nil and now - idx.got < INDEX_FRESH and indexAge() <= BrowseLogic.MAX_AGE end

local function pings()
	if not pingMem then
		local json = meowy.PingMemoryLoad and meowy.PingMemoryLoad() or ""
		pingMem = BrowseLogic.loadPings(json ~= "" and util.JSONToTable(json) or nil, today())
	end
	return pingMem
end
-- Not while a join loads or plays: they wait for the menu (tick).
local function savePings()
	if not pingDirty or not pingMem or not meowy.PingMemorySave then return end
	if IsInLoading() or IsInGame() then return end
	pingDirty = false
	meowy.PingMemorySave(util.TableToJSON(BrowseLogic.prunePings(pingMem)))
end

local function indexFetch()
	if indexWanted() and not idx.fetching and not idx.parse and meowy.ServerIndexFetch() then
		idx.fetching, idx.fetchGen = true, joinGen
	end
end

-- Steam's list stopped (and the answers not worked through yet dropped).
-- `joining`: the pings are saved back at the menu, not now.
local function browseStop(joining)
	if browse.id and meowy.ServerQueryCancel then meowy.ServerQueryCancel(browse.id) end
	browse.id, browse.stock = nil, nil
	browse.pq, browse.pqAt, browse.pqDone = nil, nil, false
	if not joining then savePings() end
end

-- A join starting: the list's work stops, and an index fetched before it is
-- dropped when it's taken (back at the menu) instead of shown.
local function browseSuspend()
	joinGen = joinGen + 1
	browse.tab, browse.index, browse.job, browse.refresh = nil, nil, nil, nil
	idx.parse = nil
end

-- Internet stage 1: servers with players; 2: the empty ones. Friends: one list.
local function browseQuery(stage)
	browse.stage = stage
	if not meowy.ServerQueryStart then return false end
	if browse.tab == "friends" then
		browse.id = meowy.ServerQueryStart("friends", "gamedir", "garrysmod")
	else
		browse.id = meowy.ServerQueryStart("internet", "gamedir", "garrysmod", stage == 1 and "hasplayers" or "noplayers", "1")
	end
	return browse.id ~= nil
end

-- Favourites, History and Local network: the game's own query (without the
-- honest list's changes: the tags are added here). Its answers wait in a queue
-- the pump empties.
local function browseStockQuery(tab)
	local query = meowy.StockServerQuery or (serverlist and serverlist.Query)
	if not isfunction(query) then return false end
	local run = { queue = {}, done = false }
	browse.stock, browse.stage = run, 1
	query({
		Type = tab, GameDir = "garrysmod", AppID = 4000,
		Callback = function(ping, name, desc, map, players, maxplayers, botplayers, pass, lastplayed, address, gm, workshopid, isAnon, netVersion, luaVersion, loc, gmcat)
			if browse.stock ~= run then return false end
			run.queue[#run.queue + 1] = { address = address, name = name, desc = desc, map = map, players = players, max = maxplayers,
				bots = botplayers, ping = ping, pass = pass == true, lastplayed = lastplayed, anon = isAnon == true, version = netVersion,
				gm = gm, ws = workshopid, loc = loc, cat = gmcat }
			return true
		end,
		CallbackFailed = function() return browse.stock == run end,
		Finished = function() run.done = true end,
	})
	return true
end

local function browsePrefs(name)
	return cookie and isfunction(cookie.GetString) and cookie.GetString(name or BROWSE_PREFS, "") or ""
end

-- Where this list's rows come from, for the page's status line: the index
-- ("waiting", "shown", "failed", "off") and its age.
-- `first`: script to run before it, in the same call (the list's reset).
local function browseSource(first)
	if not (IsValid(pnlMainMenu) and pnlMainMenu.Call) then return end
	local info = { idx = browse.index or "off", age = browse.index == "shown" and indexAge() or -1,
		geo = idx.lat ~= nil, n = browse.indexCount or 0 }
	pnlMainMenu:Call((first or "") .. "if (window.MeowyBrowse && window.MeowyBrowse.source) window.MeowyBrowse.source("
		.. browse.gen .. ", " .. Home.encode(info) .. ");")
end

local function browseStart(tab)
	tab = BROWSE_TABS[tab] and tab or "internet"
	browseStop()
	browse.gen = browse.gen + 1
	browse.tab = tab
	for i, r in pairs(browse.rows) do if r.tab == tab then browse.rows[i] = nil end end
	browse.count, browse.seen, browse.blocked, browse.full, browse.started = 0, {}, 0, false, SysTime()
	browse.byAddr, browse.fromIndex, browse.known, browse.ping, browse.indexCount, browse.job = {}, {}, {}, {}, 0, nil
	browse.refresh = nil
	if meowy.FetchServerRep then meowy.FetchServerRep() end
	-- The index first (the Internet list only): shown as soon as it's here.
	browse.index = nil
	if tab == "internet" then
		if indexWanted() then
			browse.index = "waiting"
			if not indexFresh(browse.started) then indexFetch() end
		else
			browse.index = "off"
		end
	end
	local ok
	if tab == "internet" or tab == "friends" then ok = browseQuery(1) else ok = browseStockQuery(tab) end
	browseSource("if (window.MeowyBrowse) window.MeowyBrowse.reset(" .. browse.gen .. ", " .. tostring(ok or browse.index == "waiting") .. ", "
		.. Home.encode(tab) .. ", " .. Home.encode(browsePrefs())
		.. ", " .. Home.encode(browsePrefs(BROWSE_HIDDEN)) .. ", " .. Home.encode(browsePrefs(BROWSE_PRESETS)) .. ");\n")
	log("browse: %s%s", ok and ("listing " .. tab) or "Steam's server list isn't available",
		browse.index == "waiting" and (idx.fetching and ", asking Meowy's index" or ", from Meowy's index") or "")
end

-- Garry's Mod's own check, its answers kept for the session by what it reads
-- (it costs ~0.6 ms a server; the index's 5,000+ come back every minute).
local blackCache, blackCount = {}, 0
local function blacklisted(s)
	if not isfunction(IsServerBlacklisted) then return false end
	local name, desc, gm, map = s.name or "", s.desc or "", s.gm or "", s.map or ""
	local key = table.concat({ s.address or "", name, desc, gm, map }, "\0")
	local hit = blackCache[key]
	if hit == nil then
		local ok, r = pcall(IsServerBlacklisted, s.address, name, desc, gm, map)
		hit = ok and r ~= nil
		if blackCount >= 50000 then blackCache, blackCount = {}, 0 end
		blackCache[key], blackCount = hit, blackCount + 1
	end
	return hit
end

-- The native list's server, in the stock query's terms.
local function fromNative(s)
	local tags = s.tags
	return { address = s.address, name = s.name, desc = s.desc, map = s.map, players = s.players, max = s.max, bots = s.bots,
		ping = s.ping, pass = s.pass == true, lastplayed = s.lastplayed, anon = s.anon == true, version = s.version,
		gm = tagValue(tags, "gm") or "", ws = tagValue(tags, "gmws") or "", loc = tagValue(tags, "loc") or "", cat = tagValue(tags, "gmc") or "" }
end

-- A server as the page reads it (browser.js's server()), numbered: a new
-- number, or `i` again for a row the page already has (an update).
local function browseRow(s, tab, i, keep)
	if not i then
		browse.nextI = browse.nextI + 1
		i = browse.nextI
	end
	browse.rows[i] = { address = s.address, tab = tab, name = s.name }
	local bots = math.max(0, tonumber(s.bots) or 0)
	local players = math.max(0, (tonumber(s.players) or 0) - bots)
	local ws = tostring(s.ws or "")
	ws = #ws <= 20 and ws:match("^%d+$") and ws ~= "0" and ws or ""
	if ws ~= "" then browse.ws[ws] = true end
	local cat = tostring(s.cat or "")
	local isFav = serverlist and serverlist.IsServerFavorite
	local row = {
		i = i, a = s.address, n = Home.clean(s.name), d = Home.clean(s.desc), m = Home.clean(s.map), g = Home.clean(s.gm),
		c = BROWSE_CATS[cat] and cat or "", ws = ws, f = tostring(s.loc or ""):match("^%a+$") or "",
		v = math.floor(tonumber(s.version) or 0),   -- the network version, as the game's list compares it
		p = players, x = math.max(0, (tonumber(s.max) or 0) - bots), b = bots,
		ms = tonumber(s.ping) or 0, pw = s.pass == true, an = s.anon == true, lp = tonumber(s.lastplayed) or 0,
		fv = isfunction(isFav) and isFav(s.address) == true or false,
	}
	-- The honest list's verdict: its tag, the real count of a fake, unverified a little lower.
	local tag, v = nil, nil
	if meowy.ServerTag then tag, v = meowy.ServerTag(s.address) end
	-- Until the pack's own verdicts have arrived (a moment after the list
	-- opens), the index's: the same backend's, without this PC's checks.
	if not isstring(tag) and s.h then
		tag, v = BrowseLogic.indexTag(s), { verdict = s.h, real = s.real, source = "index" }
	end
	if isstring(tag) then
		row.h = Home.clean(tag:gsub("[%[%]]", ""))
		-- Why it carries that mark, for the details pane (browser.js).
		local why = BrowseLogic.why(v)
		-- Not Home.clean: that caps at a server name's length, and this is a paragraph
		-- (BrowseLogic.why caps it itself).
		if why then row.hw = (string.gsub(why, "%c", " ")) end
		if istable(v) and v.verdict == "fake" and tonumber(v.real) then row.p = math.min(row.p, math.max(0, math.floor(tonumber(v.real)))) row.hr = row.p end
		if istable(v) and v.verdict == "unverified" then row.hp = 40 end
	end
	-- The ping: Steam's measurement (s.ping), else the one the row had (keep:
	-- { ms, kind }), else a hint (an index row).
	if keep then
		row.ms, row.ph = keep[1], keep[2]
	elseif s.ping == nil then
		local ms, from = BrowseLogic.pingHint(pings(), s, today(), idx.lat, idx.lon)
		row.ms = ms or BrowseLogic.UNKNOWN_PING
		row.ph = from == "seen" and HINT_SEEN or from == "distance" and HINT_DISTANCE or HINT_NONE
	end
	if tab == browse.tab then browse.ping[s.address] = { row.ms, row.ph } end
	return row
end

local function browseSend(batch, done, now)
	pnlMainMenu:Call("if (window.MeowyBrowse) window.MeowyBrowse.add(" .. browse.gen .. ", "
		.. (#batch > 0 and Home.encode(batch) or "[]") .. ", " .. tostring(done == true) .. ", "
		.. string.format("%.1f", now - browse.started) .. ", " .. browse.stage .. ");")
end

-- Rows the page already has, sent again with new numbers (same row numbers).
local function browseUpdate(rows)
	pnlMainMenu:Call("if (window.MeowyBrowse && window.MeowyBrowse.update) window.MeowyBrowse.update(" .. browse.gen .. ", " .. Home.encode(rows) .. ");")
end

-- The index's rows, the most players first, a slice each frame: Garry's
-- Mod's blacklist check costs ~0.6 ms a server (3.5 s for the whole index,
-- measured), so a batch at once would freeze the game. The first slice is a
-- screenful (INDEX_FIRST_SLICE); then INDEX_BUSY_SLICE of work a frame while
-- servers with players remain (~1,300: listed in about 2 s, a menu at ~30
-- fps), and INDEX_SLICE for the empty ones after them. Servers that didn't
-- answer the index's own queries lately are left for Steam to list if they
-- answer it.
local INDEX_FIRST_SLICE, INDEX_BUSY_SLICE, INDEX_SLICE = 0.06, 0.025, 0.008   -- seconds of work
local function browseFromIndex(now)
	browse.index = "shown"
	browse.job = { rows = idx.rows, at = 1, first = true, gen = browse.gen }
	browse.indexCount = 0
end

-- One slice of the index's rows (every frame, from its own Think hook).
local function indexSlice()
	local job = browse.job
	if not job then return end
	if job.gen ~= browse.gen or browse.tab ~= "internet" then browse.job = nil return end
	local next = job.rows[job.at]
	local busy = next ~= nil and (next.players or 0) - (next.bots or 0) > 0
	local stop = SysTime() + (job.first and INDEX_FIRST_SLICE or busy and INDEX_BUSY_SLICE or INDEX_SLICE)
	job.first = false
	local batch, rows = {}, job.rows
	while job.at <= #rows and SysTime() < stop do
		local s = rows[job.at]
		job.at = job.at + 1
		if browse.count >= BROWSE_MAX then browse.full = true job.at = #rows + 1 break end
		local address = s.address
		if not s.quiet and Home.publicAddress(address) and not browse.seen[address] then
			browse.seen[address] = true
			if blacklisted(s) then
				browse.blocked = browse.blocked + 1
			else
				browse.count = browse.count + 1
				local row = browseRow(s, "internet")
				batch[#batch + 1] = row
				browse.byAddr[address], browse.fromIndex[address], browse.known[address] = row.i, true, s
			end
		end
	end
	browse.indexCount = browse.indexCount + #batch
	local now = SysTime()
	local last = job.at > #rows
	-- Complete once the last slice is out, if Steam has already finished (it's the slower one).
	if #batch > 0 or last then browseSend(batch, last and not browse.id and not browse.stock, now) end
	if job.firstSent == nil then
		job.firstSent = now
		browseSource()
	end
	if last then
		browse.job = nil
		browseSource()
		log("browse: %d servers from Meowy's index (%d s old): the first in %.2f s, all in %.2f s", browse.indexCount, indexAge(),
			job.firstSent - browse.started, now - browse.started)
	end
end

-- A newer index while the list is open: rows whose numbers changed are sent
-- again with the ping they have (Steam's or a hint), new servers are added.
-- A slice a frame (refreshSlice), like the first listing.
local function browseIndexRefresh()
	browse.refresh = { rows = idx.rows, at = 1, gen = browse.gen, changed = 0, new = 0 }
end

local function refreshSlice()
	local job = browse.refresh
	if job.gen ~= browse.gen or browse.tab ~= "internet" or browse.index ~= "shown" then browse.refresh = nil return end
	local updates, added, rows = {}, {}, job.rows
	local stop = SysTime() + INDEX_SLICE
	while job.at <= #rows and SysTime() < stop do
		local s = rows[job.at]
		job.at = job.at + 1
		local address = s.address
		local i, old = browse.byAddr[address], browse.known[address]
		if i and old then
			if BrowseLogic.changed(old, s) then
				updates[#updates + 1] = browseRow(s, "internet", i, browse.ping[address])
				browse.known[address] = s
			end
		elseif not i and not s.quiet and not browse.seen[address] and Home.publicAddress(address) and browse.count < BROWSE_MAX then
			browse.seen[address] = true
			if not blacklisted(s) then
				browse.count = browse.count + 1
				local row = browseRow(s, "internet")
				added[#added + 1] = row
				browse.byAddr[address], browse.fromIndex[address], browse.known[address] = row.i, true, s
			end
		end
	end
	local now = SysTime()
	if #updates > 0 then browseUpdate(updates) end
	if #added > 0 then browseSend(added, false, now) end
	job.changed, job.new = job.changed + #updates, job.new + #added
	if job.at > #rows then
		browse.refresh = nil
		browseSource()
		log("browse: index refreshed, %d changed, %d new", job.changed, job.new)
	end
end

-- Steam's answers since the last look go in a queue (a few times a second,
-- from tick); browsePumpSlice works through it a slice a frame.
local function browsePump()
	if not browse.id and not browse.stock then return end
	if browse.pqDone then return end   -- all in; the rest of the queue is being worked through
	local list, finished = browse.pq or {}, nil
	if browse.id then
		local got
		got, finished = meowy.ServerQueryTake(browse.id)
		for _, s in ipairs(istable(got) and got or {}) do list[#list + 1] = fromNative(s) end
	else
		for _, s in ipairs(browse.stock.queue) do list[#list + 1] = s end
		finished = browse.stock.done
		browse.stock.queue = {}
	end
	browse.pq, browse.pqAt, browse.pqDone = list, browse.pqAt or 1, finished == true
end

local function browsePumpSlice(now)
	local list = browse.pq
	if not list then return end
	-- The servers with players get more of a frame (Internet's first stage), as for the index.
	local stop = SysTime() + ((browse.tab ~= "internet" or browse.stage == 1) and INDEX_BUSY_SLICE or INDEX_SLICE)
	local batch, updates, lan, day = {}, {}, browse.tab == "lan", today()
	local at = browse.pqAt or 1
	while at <= #list and SysTime() < stop do
		local s = list[at]
		at = at + 1
		local address = s.address
		local fits = lan and ipv4(address) or (not lan and Home.publicAddress(address))
		local ms = tonumber(s.ping)
		if fits and not lan and ms and ms > 0 then
			BrowseLogic.remember(pings(), address, ms, day)
			pingDirty = true
		end
		if fits and browse.fromIndex[address] then
			-- Steam's answer for a row the index gave: the same row, Steam's numbers.
			browse.fromIndex[address] = nil
			updates[#updates + 1] = browseRow(s, browse.tab, browse.byAddr[address])
		elseif browse.count >= BROWSE_MAX then
			browse.pqDone, browse.full = true, true
			at = #list + 1
			break
		elseif fits and not browse.seen[address] then
			browse.seen[address] = true
			if blacklisted(s) then
				browse.blocked = browse.blocked + 1
			else
				browse.count = browse.count + 1
				local row = browseRow(s, browse.tab)
				batch[#batch + 1] = row
				browse.byAddr[address] = row.i
			end
		end
	end
	browse.pqAt = at
	if at > #list then browse.pq, browse.pqAt = nil, nil end
	-- Finished: Steam's list is complete and every answer is worked through.
	local finished = browse.pqDone and browse.pq == nil
	-- Internet: the servers with players, then the empty ones; with the index
	-- shown, it already listed the empty ones, so Steam's first stage is enough.
	local twoStages = browse.tab == "internet" and browse.index ~= "shown"
	local done = finished and (not twoStages or browse.stage == 2 or browse.full)
	if finished and not done then
		browseStop()
		if not browseQuery(2) then done = true end
	end
	if #updates > 0 then browseUpdate(updates) end
	if #batch > 0 or finished then browseSend(batch, done, now) end
	if done then
		local answered = browse.indexCount
		for _ in pairs(browse.fromIndex) do answered = answered - 1 end
		log("browse: %d %s servers in %.1f s (%d on Garry's Mod's blacklist%s)", browse.count, browse.tab, now - browse.started, browse.blocked,
			browse.index == "shown" and string.format("; %d from the index, %d of them answered Steam", browse.indexCount, answered) or "")
		browseStop()
	end
end

-- The rest of a fetch's handling, once its rows are read (or it brought none).
local function indexDone(status, rows, at, geo, secs, now)
	if status == "ok" then
		if rows then
			idx.rows, idx.at, idx.got = rows, at, now
		else
			status = "error: " .. tostring(at)
		end
	elseif status == "same" and idx.rows then
		idx.got = now
	end
	local lat, lon = BrowseLogic.parseGeo(geo)
	if lat then idx.lat, idx.lon = lat, lon end
	idx.last = string.format("%s in %.2f s%s", status, tonumber(secs) or 0, idx.rows and string.format(", %d servers, %d s old", #idx.rows, indexAge()) or "")
	log("browse: Meowy's index: %s", idx.last)
	local usable = (status == "ok" or status == "same") and indexFresh(now)
	if browse.tab ~= "internet" or not (IsValid(pnlMainMenu) and pnlMainMenu.Call) then return end
	if browse.index == "waiting" then
		if usable then
			browseFromIndex(now)
		else
			browse.index = "failed"
			browseSource()
			-- Steam's list wasn't available either: nothing more is coming.
			if not browse.id and not browse.stock then browseSend({}, true, now) end
		end
	elseif browse.index == "shown" and usable and status == "ok" and not browse.job then
		browseIndexRefresh()
	end
end

-- The index's fetch, when it finishes (only at the main menu with our home
-- showing: server_index keeps the answer until it's taken). Its rows are read
-- a slice a frame (indexParseSlice), then the list waiting for it gets them
-- (or goes on with Steam alone), or an open list gets the changes. An answer
-- to a fetch from before a join is dropped (and asked again if a list waits).
local indexParseSlice
local function indexTake(now)
	if not idx.fetching then return end
	local status, body, geo, secs = meowy.ServerIndexTake()
	if not status then return end
	idx.fetching = false
	if idx.fetchGen ~= joinGen then
		log("browse: Meowy's index from before a join: dropped")
		if browse.index == "waiting" then indexFetch() end
		return
	end
	if status == "ok" then
		local job, why = BrowseLogic.indexRowsBegin(util.JSONToTable(body))
		if job then
			idx.parse = { job = job, geo = geo, secs = secs, gen = joinGen, started = now, frames = 0 }
			return indexParseSlice()   -- the first slice now (a small index is done at once)
		end
		return indexDone(status, nil, why, geo, secs, now)
	end
	indexDone(status, nil, nil, geo, secs, now)
end

local INDEX_PARSE_STEP = 64   -- rows between looks at the clock
function indexParseSlice()
	local p = idx.parse
	if p.gen ~= joinGen then idx.parse = nil return end
	p.frames = p.frames + 1
	local stop = SysTime() + INDEX_SLICE
	repeat
		if BrowseLogic.indexRowsStep(p.job, INDEX_PARSE_STEP) then
			idx.parse = nil
			local now = SysTime()
			log("browse: Meowy's index read: %d servers over %d frames (%.2f s)", #p.job.out, p.frames, now - p.started)
			indexDone("ok", p.job.out, p.job.at, p.geo, p.secs, now)
			return
		end
	until SysTime() >= stop
end

local function browseAddress(v)
	local r = browse.rows[math.floor(tonumber(v) or 0)]
	if not r then return nil end
	if r.tab == "lan" or r.tab == "found" then return ipv4(r.address) and r.address or nil end
	return Home.publicAddress(r.address) and r.address or nil
end

-- Find by address (Favourites): "host" (its usual ports, as Garry's Mod's own
-- find does) or "host:port", each asked once; what answers goes to the page.
local function browseFind(text)
	text = tostring(text or ""):match("^%s*(.-)%s*$")
	local host, port = text:match("^([%w%.%-]+):(%d+)$")
	local candidates = {}
	if host then
		candidates[1] = host .. ":" .. port
	elseif text:match("^[%w%.%-]+$") then
		for k = 0, 5 do candidates[#candidates + 1] = text .. ":" .. (27015 + k) candidates[#candidates + 1] = text .. ":" .. (26900 + k) end
	end
	browse.findGen = (browse.findGen or 0) + 1
	local gen, left, found = browse.findGen, #candidates, {}
	local function send()
		if gen ~= browse.findGen or not IsValid(pnlMainMenu) then return end
		pnlMainMenu:Call("if (window.MeowyBrowse) window.MeowyBrowse.found(" .. gen .. ", " .. (#found > 0 and Home.encode(found) or "[]")
			.. ", " .. tostring(left <= 0) .. ");")
	end
	if #candidates == 0 or not (serverlist and isfunction(serverlist.PingServer)) then left = 0 send() return end
	for _, address in ipairs(candidates) do
		serverlist.PingServer(address, function(ping, name, desc, map, players, maxplayers, botplayers, pass, lastplayed, addr, gm, workshopid, isAnon, netVersion, luaVersion, loc, gmcat)
			left = left - 1
			if name and ipv4(addr) and gen == browse.findGen then
				found[#found + 1] = browseRow({ address = addr, name = name, desc = desc, map = map, players = players, max = maxplayers,
					bots = botplayers, ping = ping, pass = pass == true, lastplayed = lastplayed, anon = isAnon == true, version = netVersion,
					gm = gm, ws = workshopid, loc = loc, cat = gmcat }, "found")
			end
			send()
		end)
	end
end

local browsePassword   -- { i, password } for the next join of that row (never logged)

-- The slot queue: one full server waited for. The page's "Join when a slot
-- opens" starts it; from then on it lives here, so it goes on with Find
-- servers closed or another list open. Every QUEUE_EVERY seconds the server
-- is asked (the game's own ping); the moment it has room, it's joined, the
-- way a click on Join is. It ends when the player joins anything, cancels, or
-- QUEUE_MAX has passed. The page is told (window.MeowyQueue) so the home
-- screen shows a banner with Cancel and the server's details show the state.
local QUEUE_EVERY, QUEUE_MAX = 5, 45 * 60
-- A picked server's settings: every rule of its A2S_RULES answer (meowy.RulesAsk,
-- content_advert.h; public servers only), asked when it's picked and at most
-- every RULES_AGAIN seconds; the page keeps what it was sent and shows it in
-- the server's details, as text.
local RULES_AGAIN = 120
-- Steam friends by the server they're on, for the rows and details: names
-- only, from Steam's own friends list (party.lua's look, every few seconds).
-- Nothing of it leaves this PC. Sent to the page when it changes.
local FRIENDS_SERVERS, FRIENDS_NAMES = 100, 8
local friendsSent
local function browseFriends()
	if not MeowyClientPackFriendsPlaying then return end
	local by, order = {}, {}
	for _, f in ipairs(MeowyClientPackFriendsPlaying() or {}) do
		local at = istable(f) and f.at
		if isstring(at) and (Home.publicAddress(at) or ipv4(at)) then
			local name = Home.clean and Home.clean(isstring(f.name) and f.name or "") or ""
			if name == "" then name = "A friend" end
			if not by[at] and #order < FRIENDS_SERVERS then by[at] = {} order[#order + 1] = at end
			if by[at] and #by[at] < FRIENDS_NAMES then by[at][#by[at] + 1] = name end
		end
	end
	table.sort(order)
	local parts = {}
	for _, at in ipairs(order) do
		table.sort(by[at])
		parts[#parts + 1] = Home.encode(at) .. ":" .. Home.encode(by[at])
	end
	local text = "{" .. table.concat(parts, ",") .. "}"
	if text == friendsSent then return end
	friendsSent = text
	pnlMainMenu:Call("if (window.MeowyBrowse && window.MeowyBrowse.friends) window.MeowyBrowse.friends(" .. text .. ");\n")
end
local rulesAsked = {}
local queue        -- { address, name, since, next, password }
local queueSent    -- what the page was last told (an address, or false)
local function queueTell()
	if not (IsValid(pnlMainMenu) and pnlMainMenu.Call) then return end
	local key = queue and queue.address or false
	if key == queueSent then return end
	queueSent = key
	pnlMainMenu:Call("window.MeowyQueue = " .. (queue and Home.encode({ a = queue.address, n = queue.name }) or "null")
		.. ";\nif (window.MeowyShellQueue) window.MeowyShellQueue();\nif (window.MeowyBrowse && window.MeowyBrowse.queue) window.MeowyBrowse.queue();\n")
end
local function queueStop(why)
	if not queue then return end
	log("slot queue: stopped waiting for %s (%s)", queue.address, why)
	queue = nil
end

-- Why the last join or game ended: Garry's Mod hides its menu page (our home)
-- while its own message is up, so after Close the home says it again, with
-- Retry, Copy and Dismiss. Taken from the engine's "Disconnected: <reason>"
-- line when the player is back at the menu. Not for leaving on purpose; gone
-- when the next join starts or it's dismissed. The reason is shown as text.
-- Only a reason from this trip away: leaving with `disconnect` prints no
-- "Disconnected:" line, so the one before would come back otherwise.
--
-- "Missing map" (Home.discMap): Steam's log is read first (a Steam skipping
-- Workshop items needs a restart, nothing else helps); otherwise, when the
-- server index is allowed (the map's name goes to Meowy Network's backend),
-- the map is looked up on the Workshop and offered to subscribe to. The page
-- only posts which button was clicked; the item comes from this side.
local disc             -- { reason, address, map, steam, search, item, sub, ready } or nil
local discSent         -- what the page was last told (its text, or false)
local awayAt = -math.huge   -- when the last join (loading) or game began
local MAP_WAIT = 15         -- seconds a map search may take
local function discTake(now)
	if not meowy.ResilienceLastDisconnect then return end
	local reason, ago, address = meowy.ResilienceLastDisconnect()
	if not (isstring(reason) and reason ~= "" and isnumber(ago) and now - ago >= awayAt) then return end
	if reason:lower():find("^disconnect by user") then return end
	disc = { reason = reason:sub(1, 128), address = ipv4(address) and address or nil }
	log("menu page: last disconnect shown (%s)", disc.reason)
	disc.map = Home.missingMap(disc.reason)
	if not disc.map then return end
	disc.steam = Home.steamWorkshopBroken and Home.steamWorkshopBroken() == true or false
	if disc.steam then return end
	if meowy.MapSearchFetch and meowy.MapSearchTake and indexWanted() then
		-- An answer left from before is dropped; a search still running is let
		-- finish, and this one is asked when it has (discPump).
		meowy.MapSearchTake()
		disc.search, disc.searchAt = "asking", now
		disc.asked = meowy.MapSearchFetch(disc.map)
	else
		disc.search = "off"
	end
end
-- The map search's answer, and whether a subscribed map has arrived (every 2 s).
local function discPump(now)
	local d = disc
	if not (d and d.map) then return end
	if d.search == "asking" then
		local status, body = meowy.MapSearchTake()
		if not d.asked then
			d.asked = meowy.MapSearchFetch(d.map)   -- once the one before has finished (its answer dropped)
		elseif status then
			d.search = "done"
			local answer = status == "ok" and util and util.JSONToTable and util.JSONToTable(body or "") or nil
			if istable(answer) and answer.map == d.map:lower() then
				d.item = Home.mapItem(answer)
				log("menu page: map search for %s: %s", d.map, d.item and ("Workshop item " .. d.item.id) or "nothing named so")
			else
				log("menu page: map search for %s: %s", d.map, status == "ok" and "not an answer for it" or status)
			end
		end
		if d.search == "asking" and now - d.searchAt > MAP_WAIT then d.search = "done" end
	elseif d.sub and not d.ready and d.item and now >= (d.next or 0) then
		d.next = now + 2
		local installed = meowy.WorkshopItemState and meowy.WorkshopItemState(d.item.id)
		if installed then
			d.ready = true
			log("menu page: subscribed map %s (%s) is installed", d.map, d.item.id)
		end
	end
end
local function discTell()
	if not (IsValid(pnlMainMenu) and pnlMainMenu.Call) then return end
	local text = "null"
	if disc then
		local hint, buttons = Home.discMap(disc)
		hint = hint or Home.discNext(disc.reason)
		text = Home.encode({ r = disc.reason, a = disc.address or "", h = hint or "", b = buttons })
	end
	if text == discSent or (text == "null" and discSent == false) then return end
	discSent = disc and text or false
	pnlMainMenu:Call("window.MeowyDisconnect = " .. text .. ";\nif (window.MeowyShellDisconnect) window.MeowyShellDisconnect();\n")
end
local function workshopPage(id)
	if gui and isfunction(gui.OpenURL) then gui.OpenURL("https://steamcommunity.com/sharedfiles/filedetails/?id=" .. id) end
end

-- The page's messages: kind -> handler(value). Anything else is ignored.
local handlers = {
	-- The disconnect card's buttons (shell.js).
	disc_retry = function()
		local d = disc
		disc = nil
		if d and d.address and not (IsInGame() or IsInLoading()) then
			log("menu page: retrying %s after the disconnect card", d.address)
			join(d.address)
		end
	end,
	disc_copy = function()
		if disc and SetClipboardText then SetClipboardText(disc.reason .. (disc.address and " (" .. disc.address .. ")" or "")) end
	end,
	disc_dismiss = function() disc = nil end,
	-- "Missing map" (discPump): the item the search found, never one the page names.
	disc_map_sub = function()
		local d = disc
		if not (d and d.item and not d.sub and not d.steam and steamworks and isfunction(steamworks.Subscribe)) then return end
		log("menu page: subscribing to map %s (Workshop item %s) from the disconnect card", d.map, d.item.id)
		steamworks.Subscribe(d.item.id)
		d.sub, d.next = true, 0
	end,
	disc_map_page = function()
		if disc and disc.item then workshopPage(disc.item.id) end
	end,
	disc_map_search = function()
		local url = disc and Home.mapSearchURL(disc.map)
		if url and gui and isfunction(gui.OpenURL) then gui.OpenURL(url) end
	end,
	-- Find servers' details: a server's map on the Workshop's own search (the
	-- page's map name, checked to be one), and one of its Workshop items by row.
	browse_map_search = function(v)
		local url = Home.mapSearchURL(isstring(v) and v:gsub("%.bsp$", "") or nil)
		if url and gui and isfunction(gui.OpenURL) then gui.OpenURL(url) end
	end,
	browse_ws_item = function(v)
		local i, n = string.match(tostring(v or ""), "^(%d+):(%d+)$")
		local address = i and browseAddress(tonumber(i))
		if address and MeowyClientPackContentItemPage then MeowyClientPackContentItemPage(address, tonumber(n)) end
	end,
	browse = function(v) browseStart(v) end,
	browse_stop = function() browseStop() end,
	-- Parties (party.lua): "create", "leave", "invite" (Steam's dialog), "stay".
	party = function(v)
		if MeowyClientPackParty and (v == "create" or v == "leave" or v == "invite" or v == "stay") then MeowyClientPackParty.action(v) end
	end,
	-- A friend from the party card's list, by number: invited.
	party_friend = function(v) if MeowyClientPackParty then MeowyClientPackParty.inviteFriend(v) end end,
	-- A member's server, by number: joined (the player's click).
	party_member = function(v) if MeowyClientPackParty then MeowyClientPackParty.joinMember(v) end end,
	-- The leader's "Take the party here" on a server's details: the row's server.
	party_go = function(v)
		local address = browseAddress(v)
		local r = browse.rows[math.floor(tonumber(v) or 0)]
		if address and Home.publicAddress(address) and MeowyClientPackParty then
			browseStop(true)
			browseSuspend()
			MeowyClientPackParty.go(address, r and r.name or "")
		end
	end,
	-- The page, once a minute while the Internet list from the index is open: a newer index.
	browse_refresh = function()
		if browse.tab == "internet" and browse.index == "shown" then indexFetch() end
	end,
	-- The page's script is missing (the page reloaded without our knowing): sent again.
	need_shell = function() loaded, nextLook = nil, 0 end,
	browse_join = function(v)
		local address = browseAddress(v)
		if not address then return end
		log("browse: joining %s", address)
		browseStop(true)
		browseSuspend()
		if browsePassword and browsePassword.i == math.floor(tonumber(v) or 0) then
			RunConsoleCommand("password", browsePassword.password)
		end
		browsePassword = nil
		join(address)
	end,
	-- "Join when a slot opens" on a full server's details: the row's server is
	-- waited for (its password, if one was typed for it, kept for that join).
	browse_wait = function(v)
		local address = browseAddress(v)
		local i = math.floor(tonumber(v) or 0)
		local r = browse.rows[i]
		if not address or not r or not (serverlist and isfunction(serverlist.PingServer)) then return end
		queue = { address = address, name = Home.clean and Home.clean(r.name or "") or tostring(r.name or ""), since = SysTime(), next = 0,
			password = browsePassword and browsePassword.i == i and browsePassword.password or nil }
		log("slot queue: waiting for a slot on %s", address)
	end,
	wait_cancel = function() queueStop("cancelled") end,
	-- "12:secret": the password for row 12's next join.
	browse_pass = function(v)
		local i, password = tostring(v or ""):match("^(%d+):(.*)$")
		if not i or #password > 64 or password:find("[%c\"]") then return end
		browsePassword = { i = tonumber(i), password = password }
	end,
	browse_intent = function(v)
		local address = browseAddress(v)
		if address and Home.publicAddress(address) and MeowyClientPackWarm then MeowyClientPackWarm(address, "pointer on its row in Find servers") end
	end,
	-- A server picked: its players (the honest list's own query, which reads
	-- lists some servers hide from Garry's Mod's) and its numbers again. The
	-- page asks every 10 seconds while it stays picked; at most every 2 here.
	browse_select = function(v)
		local address = browseAddress(v)
		if not address then return end
		browse.selI = math.floor(tonumber(v) or 0)   -- its content line follows it (browsePrep)
		local now = SysTime()
		if browse.pinged[address] and now - browse.pinged[address] < 2 then return end
		browse.pinged[address] = now
		if isfunction(GetPlayerList) then GetPlayerList(address) end
		if isfunction(PingServer) then PingServer(address) end
		if meowy.RulesAsk and Home.publicAddress(address) and now - (rulesAsked[address] or -math.huge) >= RULES_AGAIN
			and meowy.RulesAsk(address) then
			rulesAsked[address] = now
		end
		if Home.publicAddress(address) and MeowyClientPackWarm then MeowyClientPackWarm(address, "picked in Find servers") end
	end,
	-- The star: a Steam favourite (Garry's Mod's Favourites list), on or off.
	browse_fav = function(v)
		local address = browseAddress(v)
		if not address or not serverlist or not isfunction(serverlist.IsServerFavorite) then return end
		if serverlist.IsServerFavorite(address) then serverlist.RemoveServerFromFavorites(address) else serverlist.AddServerToFavorites(address) end
	end,
	-- Right-click or Copy: the address.
	browse_copy = function(v)
		local address = browseAddress(v)
		if address and SetClipboardText then SetClipboardText(address) end
	end,
	-- Install: subscribe to a gamemode's Workshop item, only one a listed server named.
	browse_install = function(v)
		local ws = tostring(v or "")
		if not browse.ws[ws] or not steamworks or not isfunction(steamworks.Subscribe) then return end
		log("browse: subscribing to gamemode %s", ws)
		steamworks.Subscribe(ws)
	end,
	-- A gamemode's Workshop page, only one a listed server named.
	browse_workshop = function(v)
		local ws = tostring(v or "")
		if browse.ws[ws] and gui and isfunction(gui.OpenURL) then gui.OpenURL("https://steamcommunity.com/sharedfiles/filedetails/?id=" .. ws) end
	end,
	browse_find = function(v) browseFind(v) end,
	-- "How servers are checked" under a mark's explanation: Meowy Network's own
	-- page (what is checked, what counts as fake, the owners' opt-out).
	browse_why = function()
		if gui and isfunction(gui.OpenURL) and isstring(meowy.SITE) then gui.OpenURL(meowy.SITE .. "/observer") end
	end,
	-- "Get ready" on the picked server: download its Workshop content now (home.lua).
	browse_prepare = function(v)
		local address = browseAddress(v)
		if address and MeowyClientPackPrepare then MeowyClientPackPrepare(address) end
	end,
	-- "Forget this server" in its details: what the pack keeps about it on this PC goes
	-- (home.lua's MeowyClientPackForget), a wait for a slot on it too. The page is told what went.
	browse_forget = function(v)
		local address = browseAddress(v)
		if not address then return end
		local i = math.floor(tonumber(v) or 0)
		local gone = MeowyClientPackForget and MeowyClientPackForget(address) or {}
		if queue and queue.address == address then
			queueStop("the server was forgotten")
			gone[#gone + 1] = "waiting for a slot on it"
		end
		for k = 1, #gone do gone[k] = Home.T(gone[k]) end   -- the log has them in English
		browse.prepSent, browse.itemsSent, browse.histSentFor = nil, nil, nil
		pnlMainMenu:Call("if (window.MeowyBrowse && window.MeowyBrowse.forgot) window.MeowyBrowse.forgot(" .. i .. ", " .. Home.encode(gone) .. ");")
	end,
	-- The browser's sort, categories and filters, kept between starts (JSON the page reads back).
	browse_prefs = function(v)
		if isstring(v) and v:sub(1, 1) == "{" and not v:find("[%c]") and cookie and isfunction(cookie.Set) then cookie.Set(BROWSE_PREFS, v) end
	end,
	-- The hide list and the filter presets, the same way: a JSON list each.
	browse_hidden = function(v)
		if isstring(v) and v:sub(1, 1) == "[" and not v:find("[%c]") and cookie and isfunction(cookie.Set) then cookie.Set(BROWSE_HIDDEN, v) end
	end,
	browse_presets = function(v)
		if isstring(v) and v:sub(1, 1) == "[" and not v:find("[%c]") and cookie and isfunction(cookie.Set) then cookie.Set(BROWSE_PRESETS, v) end
	end,
	-- The game's web browser, as the page itself reports it (asked once per
	-- page, below): Chromium's major version times two, plus one when it plays
	-- H.264 video. Stock Garry's Mod doesn't; GModPatchTool's replacement does
	-- (the tool's own way of detecting itself). For the PC doctor's report.
	cef = function(v)
		v = math.floor(tonumber(v) or -1)
		if v < 0 or v > 2000 then return end
		browse.cefChrome, browse.cefH264 = math.floor(v / 2), v % 2 == 1
	end,
	join = function(v) MeowyClientPackHomeJoin(tonumber(v)) end,
	intent = function(v) MeowyClientPackHomeIntent(tonumber(v)) end,
	-- A home row's "Get ready" (its content line, shell.js).
	prepare = function(v) MeowyClientPackHomePrepare(tonumber(v)) end,
	-- A quoted key: Garry's Mod's Lua has `continue` as a keyword.
	["continue"] = function() MeowyClientPackContinue() end,
	options = function() if RunGameUICommand then RunGameUICommand("OpenOptionsDialog") end end,
	settings = function() MeowyClientPackOpenSettings() end,
	quit = function() if RunGameUICommand then RunGameUICommand("QuitNoConfirm") end end,
	stock = function()
		hatch = true
		log("menu page: Garry's Mod's menu for the rest of this start")
	end,
}

-- Values are short, but for these: a password, an address to find, the browser's settings.
local LONG_VALUES = { browse_pass = 90, browse_find = 64, browse_prefs = 600, browse_hidden = 8000, browse_presets = 2400 }

-- Player-count history (BrowseLogic.parseHistory): fetched with the index's
-- setting, the whole body at most every HISTORY_EVERY seconds and only once a
-- server is picked; that server's two days of counts go to the page for
-- its chart. Which server is picked stays here: only the whole body is asked.
local HISTORY_EVERY, HISTORY_RETRY = 30 * 60, 5 * 60
local function browseHistory(now)
	if not (meowy.ServerHistoryFetch and meowy.ServerHistoryTake and indexWanted()) then return end
	-- Only once a server is picked: nobody who never opens a server's details downloads it.
	local i = browse.selI
	local address = i and browseAddress(i)
	if address and not browse.histFetching and now - (browse.histGot or -math.huge) >= HISTORY_EVERY and meowy.ServerHistoryFetch() then
		browse.histFetching = true
	end
	if browse.histFetching then
		local status, body = meowy.ServerHistoryTake()
		if status then
			browse.histFetching, browse.histGot = false, now
			if status == "ok" then
				local parsed = BrowseLogic.parseHistory(body)
				if parsed then
					browse.hist, browse.histSentFor = parsed, nil
					log("browse: player history for %d servers", parsed.count)
				else
					log("browse: the player history wasn't readable")
				end
			elseif status ~= "same" then
				browse.histGot = now - HISTORY_EVERY + HISTORY_RETRY   -- sooner than a whole half hour
			end
		end
	end
	if not address or not browse.hist or browse.histSentFor == address then return end
	browse.histSentFor = address
	local series = BrowseLogic.historySeries(browse.hist, address)
	pnlMainMenu:Call("if (window.MeowyBrowse && window.MeowyBrowse.history) window.MeowyBrowse.history(" .. Home.encode(address) .. ", "
		.. string.format("%d", browse.hist.from) .. ", " .. (series and Home.encode(series) or "null") .. ");")
end

-- The page's language (shell.js's T): the game's own (gmod_language), or
-- English when meowy_menu_english is set. STRINGS holds a table per language
-- code, { ["English text"] = "translation" }; none ships yet, so every
-- language reads as English. Sent with the script and again when it changes.
local STRINGS = {}
local englishSetting = meowy.Setting and meowy.Setting("meowy_menu_english", "0",
	"Meowy Client Pack: the Meowy home screen in English whatever the game's language is (1 = on)")
local function menuLanguage()
	if englishSetting and englishSetting:GetBool() then return "en" end
	local l = GetConVarString("gmod_language")
	if not isstring(l) or not l:match("^[%a%-]+$") or #l > 12 then return "en" end
	return l:lower()
end
-- The same table for the text the Lua writes: for the page (the Home card's
-- sections and rows, a content line, why a server is marked) and for the
-- pack's own windows. The language is looked at twice a second at most (a
-- list of servers asks for hundreds of texts in one go).
local langNow = { v = "en", at = -math.huge }
local function pageText(s, ...)
	local now = SysTime()
	if now - langNow.at > 0.5 or now < langNow.at then langNow.v, langNow.at = menuLanguage(), now end
	local t = STRINGS[langNow.v]
	local to = istable(t) and t[s] or nil
	return Home.fill(isstring(to) and to ~= "" and to or s, ...)
end
Home.T, Content.T, BrowseLogic.T = pageText, pageText, pageText
UI.T = pageText   -- the pack's own windows (Meowy settings, its prompts): their fixed texts
local function stringsJs(lang)
	local t = STRINGS[lang]
	return "if (window.MeowyStrings) window.MeowyStrings(" .. Home.encode(lang) .. ", " .. (istable(t) and next(t) ~= nil and Home.encode(t) or "{}") .. ");\n"
end

-- The game's web browser: Chromium's major version (0: unknown) and whether it
-- plays H.264, or nil while the page hasn't said.
function MeowyClientPackCef()
	if browse.cefChrome == nil then return nil end
	return browse.cefChrome, browse.cefH264
end

local function post(kind, value)
	if not menuPage.ours then return end   -- only while our home shows
	if not isstring(kind) or #kind > 16 then return end
	local h = handlers[kind]
	if not h then return end
	if value ~= nil and not isnumber(value) and not (isstring(value) and #value <= (LONG_VALUES[kind] or 16)) then return end
	h(value)
end

-- The subscribed addons, for the home's search (shell.js): titles and IDs as
-- JSON, sent when the list changes or the page has reloaded, not every second.
local ADDONS_MAX, ADDONS_LOOK = 2000, 10   -- addons, seconds between looks
local addonsSent, addonsAt, addonsText = nil, -math.huge, nil
local function sendAddons(now)
	if now - addonsAt >= ADDONS_LOOK or not addonsText then
		addonsAt = now
		local list = {}
		local ok, addons = pcall(engine and engine.GetAddons or function() return {} end)
		for _, a in ipairs(ok and istable(addons) and addons or {}) do
			if #list >= ADDONS_MAX then break end
			if isstring(a.title) and a.title ~= "" then
				list[#list + 1] = { t = a.title:sub(1, 120), w = tostring(a.wsid or ""), m = a.mounted == true }
			end
		end
		addonsText = #list > 0 and Home.encode(list) or "[]"   -- a JavaScript literal, strings escaped
	end
	if addonsText == addonsSent then return end
	pnlMainMenu:Call("window.MeowyAddons = " .. addonsText .. ";\nif (window.MeowyShellLists) window.MeowyShellLists();\n")
	addonsSent = addonsText
end

-- The picked server's content line in Find servers (home.lua's
-- MeowyClientPackPrepLabel: "Get ready · 1.3 GB", or progress), sent when it changes.
local function browsePrep()
	local i = browse.selI
	local address = i and browseAddress(i)
	if not address or not MeowyClientPackPrepLabel then return end
	local text, button = MeowyClientPackPrepLabel(address)
	-- ... and its Workshop content in a line ("45 items · 2.1 GB · you have all of it").
	local facts = MeowyClientPackContentSummary and MeowyClientPackContentSummary(address) or nil
	local key = (text or facts) and (i .. "|" .. (text or "") .. "|" .. tostring(button == true) .. "|" .. (facts or "")) or nil
	if key ~= browse.prepSent then   -- (nothing to show, and nothing shown: no call)
		browse.prepSent = key
		pnlMainMenu:Call("if (window.MeowyBrowse && window.MeowyBrowse.prep) window.MeowyBrowse.prep(" .. i .. ", "
			.. Home.encode(text or "") .. ", " .. tostring(button == true) .. ", " .. Home.encode(facts or "") .. ");")
	end
	-- ... and the items themselves, each with a link (MeowyClientPackContentItems).
	local items = MeowyClientPackContentItems and MeowyClientPackContentItems(address) or nil
	local itemsKey = items and (i .. "|" .. Home.encode(items)) or nil
	if itemsKey == browse.itemsSent then return end
	browse.itemsSent = itemsKey
	pnlMainMenu:Call("if (window.MeowyBrowse && window.MeowyBrowse.items) window.MeowyBrowse.items(" .. i .. ", "
		.. (items and Home.encode(items) or "null") .. ");")
end

local function tick()
	local now = SysTime()
	if now < nextLook then return end
	nextLook = now + 0.25
	local html = IsValid(pnlMainMenu) and pnlMainMenu.HTML or nil
	if html and html ~= bridged and IsValid(html) and html.AddFunction then
		bridged = html   -- a new menu panel: the bridge goes on it once
		html:AddFunction("meowy", "post", post)
		-- A page that's just (re)loaded (the game starting, a language change) is
		-- Garry's Mod's own until the script arrives: send it on the next frame,
		-- not up to a second later, so the stock list and news don't flash.
		local ready = html.OnDocumentReady
		html.OnDocumentReady = function(self, url, ...)
			sent, zoomSent, nextLook, addonsSent, loaded = nil, nil, 0, nil, nil
			browse.prepSent, browse.itemsSent = nil, nil
			browse.colourSent = nil
			browse.cefAsked = nil
			browse.langSent = nil
			browse.histSentFor = nil
			queueSent = nil   -- the new page is told again
			discSent = nil
			rulesAsked = {}   -- and has no server's settings yet
			friendsSent = nil
			-- A new document: every script put in once a page (home.lua's, resilience.lua's) goes in again.
			menuPage.doc = (menuPage.doc or 0) + 1
			if ready then return ready(self, url, ...) end
		end
		loaded = nil
	end
	-- Turned on again: try again, even after "Use Garry's Mod's menu".
	local on = menuOn()
	if on and not wasOn then hatch = false end
	wasOn = on

	-- A join starting drops the browser's work; back at the menu, the pings Steam
	-- measured are saved (never during a join).
	local away = IsInLoading() or IsInGame()
	if away and not wasAway then browseSuspend() disc = nil awayAt = now - 0.5 end
	if wasAway and not away then discTake(now) end
	-- Servers' settings that arrived (asked in browse_select): to the page.
	if meowy.RulesTake then
		for _, a in ipairs(meowy.RulesTake() or {}) do
			if isstring(a.address) and IsValid(pnlMainMenu) and pnlMainMenu.Call then
				local list = {}
				for _, r in ipairs(istable(a.rules) and a.rules or {}) do
					if istable(r) and isstring(r[1]) and isstring(r[2]) then list[#list + 1] = { r[1], r[2] } end
				end
				pnlMainMenu:Call("if (window.MeowyBrowse && window.MeowyBrowse.rules) window.MeowyBrowse.rules("
					.. Home.encode(a.address) .. ", " .. Home.encode(list) .. ");\n")
			end
		end
	end
	-- The slot queue: over once the player is joining anything (this join too).
	if queue then
		if away then
			queueStop("a join started")
		elseif now - queue.since > QUEUE_MAX then
			queueStop("no slot in 45 minutes")
		elseif now >= queue.next and serverlist and isfunction(serverlist.PingServer) then
			queue.next = now + QUEUE_EVERY
			local q = queue
			serverlist.PingServer(q.address, function(_, name, _, _, players, maxplayers)
				-- An answer for a queue that's gone, or no answer: nothing.
				if queue ~= q or not name or not tonumber(players) or not tonumber(maxplayers) then return end
				if tonumber(players) >= tonumber(maxplayers) then return end
				if IsInLoading() or IsInGame() then return end
				log("slot queue: %s has room (%d of %d), joining", q.address, players, maxplayers)
				queue = nil
				browseStop(true)
				browseSuspend()
				if q.password then RunConsoleCommand("password", q.password) end
				join(q.address)
			end)
		end
	end
	if wasAway and not away then savePings() end
	wasAway = away

	local want = wanted()
	menuPage.ours = want
	if not (IsValid(pnlMainMenu) and pnlMainMenu.Call) then return end
	-- The index's answer is only taken (and read) at the main menu with our home showing.
	if want then indexTake(now) end
	if browse.index == "waiting" and not idx.fetching and not idx.parse and want then
		-- Fetched recently enough to use as it is (nothing was asked), or the ask didn't start.
		if indexFresh(now) then browseFromIndex(now) else browse.index = "failed" browseSource() end
	end
	if browse.id or browse.stock then
		if want then browsePump() else browseStop(away) end   -- in game or switched off: stop asking Steam
	end
	if want then browsePrep() browseFriends() browseHistory(now) end
	if want or queueSent then queueTell() end
	if disc and not away then discPump(now) end
	if want or discSent then discTell() end

	-- The page's zoom (meowy_menu_scale), on whatever it shows: sent when it
	-- changes or the page has reloaded (a language change does), and only while
	-- the page is on screen out of game.
	local zoom = Home.menuZoom(menuScale(), ScrH())
	if zoom ~= zoomSent and not away and menuVisible() then
		if zoom ~= 1 or zoomSent then
			pnlMainMenu:Call("document.documentElement.style.zoom = '" .. string.format("%.2f", zoom) .. "';")
		end
		if zoom ~= zoomSent then log("menu page: zoom %s", string.format("%.2f", zoom)) end
		zoomSent = zoom
	end
	-- Which web browser the game has (the "cef" handler): asked of our page once.
	if menuPage.ours and not browse.cefAsked and not away and menuVisible() then
		browse.cefAsked = true
		pnlMainMenu:Call("(function () { try { var m = /Chrome.([0-9]+)/.exec(navigator.userAgent); "
			.. "var h = document.createElement('video').canPlayType('video/mp4; codecs=\"avc1.42E01E, mp4a.40.2\"') === 'probably'; "
			.. "meowy.post('cef', (m ? parseInt(m[1], 10) : 0) * 2 + (h ? 1 : 0)); } catch (e) {} })();")
	end
	-- Colour-blind-safe colours (meowy_menu_colourblind): a class on the page,
	-- sent the same way (when it changes or the page has reloaded).
	local safe = colourSafeOn()
	if safe ~= browse.colourSent and not away and menuVisible() then
		if safe or browse.colourSent ~= nil then
			pnlMainMenu:Call("document.documentElement.classList." .. (safe and "add" or "remove") .. "('meowy-cb');")
		end
		browse.colourSent = safe
	end
	-- The language changed (the setting; the game's own language reloads the page): told again.
	if loaded and browse.langSent ~= nil and menuLanguage() ~= browse.langSent and not away and menuVisible() then
		browse.langSent = menuLanguage()
		pnlMainMenu:Call(stringsJs(browse.langSent))
	end
	if want ~= sent or (want and now - sentAt >= REFRESH) or (not loaded and shellJs() ~= "") then
		-- Sent to every page once, the home off too: the script also adds Find
		-- servers' Friends tab. After that, while off, there's nothing to send.
		-- The script (~90 KB) goes in once a page; then only the call, and a
		-- page that has lost it asks for it again (need_shell).
		if want or sent or (not loaded and shellJs() ~= "") then
			if loaded then
				pnlMainMenu:Call("if (!window.MeowyShell && window.meowy && window.meowy.post) window.meowy.post('need_shell');\n"
					.. "window.MeowyShell && window.MeowyShell(" .. tostring(want) .. ");\n")
			else
				-- The language first, so the home is built in it.
				browse.langSent = menuLanguage()
				pnlMainMenu:Call(shellJs() .. "\n" .. stringsJs(browse.langSent) .. "window.MeowyShell(" .. tostring(want) .. ");\n")
				loaded = shellJs() ~= ""
			end
		end
		if want then sendAddons(now) end
		if want ~= sent then log("menu page: %s", want and "our home is on" or "Garry's Mod's main screen") end
		sent, sentAt = want, now
	end
end

-- Find servers' work, a slice a frame while our home shows: reading a fetched
-- index (indexParseSlice), then listing it (indexSlice) or a newer one's
-- changes (refreshSlice); and Steam's answers (browsePumpSlice).
local function browseWork()
	if idx.parse then indexParseSlice()
	elseif browse.refresh then refreshSlice()
	elseif browse.job then indexSlice() end
	if browse.pq then browsePumpSlice(SysTime()) end
end
hook.Add("Think", "MeowyClientPack.MenuPageIndex", function()
	if not (idx.parse or browse.job or browse.refresh or browse.pq) or not menuPage.ours then return end
	local ok, err = pcall(browseWork)
	if not ok then
		browse.job, browse.refresh, browse.pq, idx.parse = nil, nil, nil, nil
		ErrorNoHalt("[Meowy Client Pack] menu page (index): " .. tostring(err) .. "\n")
	end
end)

hook.Add("Think", "MeowyClientPack.MenuPage", function()
	local ok, err = pcall(tick)
	if not ok and not failedTick then
		failedTick = true
		ErrorNoHalt("[Meowy Client Pack] menu page: " .. tostring(err) .. "\n")
	end
end)

if concommand then
	concommand.Add("meowy_menu_status", function()
		log("menu page: %s, switch %s%s", menuPage.ours and "our home" or "Garry's Mod's main screen",
			menuOn() and "on" or "off", hatch and " (Garry's Mod's menu chosen for this start)" or "")
	end, nil, "Meowy Client Pack: which main menu is showing, and why")
	concommand.Add("meowy_server_index_status", function()
		local n = 0
		for _ in pairs(pings()) do n = n + 1 end
		log("server index: %s; last: %s; %s; %d networks with a remembered ping%s",
			indexWanted() and "on" or "off", idx.last, meowy.ServerIndexState and meowy.ServerIndexState() or "unavailable", n,
			idx.lat and string.format("; located near %.1f, %.1f (IP Geolocation by DB-IP)", idx.lat, idx.lon) or "")
	end, nil, "Meowy Client Pack: Meowy's server index for Find servers, and the ping hints")
end
