-- The main menu's Home card: its rules, as pure functions (no GMod API), so
-- tests/home_logic_test.lua can run them with a plain Lua interpreter.
-- Lua 5.1 compatible: Garry's Mod runs LuaJIT.
--
-- Gets `Logic` (resilience_logic.lua) as its argument, for ago and jsString.
--
-- Everything a server says about itself (its name, map, counts) is the
-- server's own text: cleaned here, then only ever shown as text on the page.
-- A row is joined by its number; the address stays on the Lua side.
local Logic = ...

local M = {}

-- Text for the page: the English is the key, {0} {1} are filled in from what
-- follows. menu_page.lua puts the language's lookup in M.T (its STRINGS);
-- until then, and in tests, it's the English as written.
function M.fill(s, ...)
	local a = { ... }
	return (string.gsub(s, "{(%d)}", function(n) local v = a[tonumber(n) + 1]; if v ~= nil then return tostring(v) end end))
end
M.T = M.fill
local function T(...) return M.T(...) end

M.FRIENDS = 3      -- rows each section shows before a search
M.FAVORITES = 5
M.RECENT = 5
M.KEEP = 60         -- servers read from one list at most
M.NAME_MAX = 80     -- bytes of a name or map kept

-- "a.b.c.d:port", each part in range.
function M.validAddress(a)
	if type(a) ~= "string" then return false end
	local o1, o2, o3, o4, port = string.match(a, "^(%d+)%.(%d+)%.(%d+)%.(%d+):(%d+)$")
	if not o1 then return false end
	for _, o in ipairs({ o1, o2, o3, o4 }) do
		if #o > 3 or tonumber(o) > 255 then return false end
	end
	port = tonumber(port)
	return port >= 1 and port <= 65535 and #a <= 21
end

-- A valid address on the public internet: not this-network, private, loopback,
-- link-local (Steam's relay addresses in the history list are 169.254.x.x),
-- carrier NAT, multicast or reserved.
function M.publicAddress(a)
	if not M.validAddress(a) then return false end
	local o1, o2 = string.match(a, "^(%d+)%.(%d+)%.")
	o1, o2 = tonumber(o1), tonumber(o2)
	if o1 == 0 or o1 == 10 or o1 == 127 or o1 >= 224 then return false end
	if o1 == 169 and o2 == 254 then return false end
	if o1 == 172 and o2 >= 16 and o2 <= 31 then return false end
	if o1 == 192 and o2 == 168 then return false end
	if o1 == 100 and o2 >= 64 and o2 <= 127 then return false end
	return true
end

-- A server's own text for showing: control characters dropped, spaces
-- trimmed, at most NAME_MAX bytes (not through a UTF-8 character).
function M.clean(s)
	if type(s) ~= "string" then return "" end
	s = string.gsub(s, "%c", "")
	s = string.match(s, "^%s*(.-)%s*$")
	if #s > M.NAME_MAX then
		local cut = M.NAME_MAX
		while cut > 0 do
			local b = string.byte(s, cut + 1)
			if not b or b < 128 or b >= 192 then break end   -- the next byte starts a character
			cut = cut - 1
		end
		s = string.sub(s, 1, cut)
	end
	return s
end

local function count(v)
	v = tonumber(v)
	if not v or v ~= v or v < 0 then return 0 end
	return math.floor(math.min(v, 65535))
end

-- One server from the game's query callback (ping, name, desc, map, players,
-- maxplayers, botplayers, pass, lastplayed, address), or nil when the address
-- isn't a public a.b.c.d:port. Players exclude bots, as the browser shows them.
function M.server(ping, name, desc, map, players, maxplayers, botplayers, pass, lastplayed, address)
	if not M.publicAddress(address) then return nil end
	local bots = count(botplayers)
	return {
		address = address,
		name = M.clean(name),
		map = M.clean(map),
		players = math.max(0, count(players) - bots),
		max = count(maxplayers),
		ping = count(ping),
		locked = pass == true,
		lastplayed = tonumber(lastplayed) and tonumber(lastplayed) > 0 and tonumber(lastplayed) or nil,
	}
end

-- A server that didn't answer.
function M.failed(address)
	if not M.publicAddress(address) then return nil end
	return { address = address, name = "", map = "", failed = true }
end

-- The Discord status on a server that isn't ours (opt-in): its name, then its
-- map and player count, and since when. s = { name, map, players, max, since
-- (unix time) }. The fields meowy.DiscordAnywhere takes.
function M.discordActivity(s)
	s = type(s) == "table" and s or {}
	local name = M.clean(type(s.name) == "string" and s.name or "")
	if #name < 2 then name = "A Garry's Mod server" end
	local parts = {}
	local map = M.clean(type(s.map) == "string" and s.map or "")
	if map ~= "" then parts[#parts + 1] = map end
	local players, max = tonumber(s.players), tonumber(s.max)
	if players and max and max > 0 and players >= 0 then
		parts[#parts + 1] = math.floor(players) .. " of " .. math.floor(max) .. " players"
	end
	local out = { details = name }
	if #parts > 0 then out.state = table.concat(parts, " \194\183 ") end
	if tonumber(s.since) and tonumber(s.since) > 0 then out.start = math.floor(tonumber(s.since)) end
	return out
end

-- "with Dee", "with Dee and Al", "with Dee +2": the Steam friends on a server.
function M.withFriends(names)
	if type(names) ~= "table" or type(names[1]) ~= "string" then return nil end
	if #names == 1 then return T("with {0}", names[1]) end
	if #names == 2 and type(names[2]) == "string" then return T("with {0} and {1}", names[1], names[2]) end
	return T("with {0} +{1}", names[1], #names - 1)
end

-- The row a server shows as. id: its number on the page. friends: the names of
-- the Steam friends on it, if any.
local function row(id, s, now, withAgo, friends)
	local name = s.name ~= "" and s.name or s.address
	local detail = {}
	if s.failed then
		detail[#detail + 1] = T("no answer")
	elseif s.map ~= "" then
		detail[#detail + 1] = s.map
	end
	if withAgo and s.lastplayed and now then
		local ago = Logic.ago(now - s.lastplayed, T)
		if ago then detail[#detail + 1] = ago end
	end
	local with = M.withFriends(friends)
	if with then detail[#detail + 1] = with end
	local stats = ""
	if not s.failed and s.max then
		stats = (s.locked and "password \194\183 " or "") .. s.players .. "/" .. s.max .. " \194\183 " .. s.ping .. " ms"
	end
	return {
		id = id,
		name = name,
		detail = table.concat(detail, " \194\183 "),
		stats = stats,
		dim = s.failed == true,
	}
end

local function byPlayers(a, b)
	if (a.failed and 1 or 0) ~= (b.failed and 1 or 0) then return not a.failed end
	if (a.players or 0) ~= (b.players or 0) then return (a.players or 0) > (b.players or 0) end
	return (a.name or "") < (b.name or "")
end

local function byLastPlayed(a, b)
	local ta, tb = a.lastplayed or 0, b.lastplayed or 0
	if ta ~= tb then return ta > tb end
	return a.address < b.address
end

-- What the card shows. st = { oursAddress, ours (a server, failed, or nil while
-- asking), favorite = {servers} or nil, history = {servers} or nil,
-- friendNames = { [address] = { names } } or nil (Steam friends by server) }.
-- Returns { sections = { { title, rows = {...}, note } }, addresses = { [id] = address } }.
function M.model(st, now)
	local sections, addresses, seen = {}, {}, {}
	local function add(s, withAgo)
		local id = #addresses + 1
		addresses[id] = s.address
		seen[s.address] = true
		return row(id, s, now, withAgo, type(st.friendNames) == "table" and st.friendNames[s.address] or nil)
	end

	if M.validAddress(st.oursAddress) then
		local ours = st.ours
		local sec = { title = "Meowy Network", rows = {} }
		local sec = { title = "Meowy Network", rows = {}, show = 1 }
		if ours then
			local r = add(ours, false)
			if ours.failed or ours.name == "" then r.name = "Meowy Network" end
			sec.rows[1] = r
		else
			seen[st.oursAddress] = true
			sec.note = T("Checking...")
		end
		sections[#sections + 1] = sec
	end

	-- Every server that answered is a row (the page shows the first `show`, and
	-- searches them all); those that didn't are only counted (a favourite
	-- that's down is worth a line, not a row each). A server is listed once, in
	-- the first section that has it.
	local function list(title, servers, limit, sort, withAgo, countSilent, checking)
		if not servers then
			if checking then sections[#sections + 1] = { title = title, rows = {}, show = 0, note = T("Checking...") } end
			return
		end
		local pick, silent = {}, 0
		for _, s in ipairs(servers) do
			if not seen[s.address] then
				seen[s.address] = true
				if s.failed then silent = silent + 1 else pick[#pick + 1] = s end
			end
		end
		table.sort(pick, sort)
		local sec = { title = title, rows = {}, show = limit }
		for i = 1, #pick do sec.rows[i] = add(pick[i], withAgo) end
		if countSilent and silent > 0 then
			local more = #sec.rows > 0
			sec.note = T(silent == 1 and (more and "{0} more isn't answering" or "{0} isn't answering")
				or (more and "{0} more aren't answering" or "{0} aren't answering"), silent)
		end
		if #sec.rows > 0 or sec.note then sections[#sections + 1] = sec end
	end
	-- Servers Steam friends are on: the game's own "friends" list. Who is on
	-- which (st.friendNames, from Steam's friends list) is added to any row.
	list(T("Friends are playing on"), st.friends, M.FRIENDS, byPlayers, false, false, false)
	list(T("Favourites"), st.favorite, M.FAVORITES, byPlayers, false, true, true)
	list(T("Recent"), st.history, M.RECENT, byLastPlayed, true, false, true)

	return { sections = sections, addresses = addresses }
end

-- The Escape menu's card -----------------------------------------------------------

-- Quick settings: only these convars, only in these ranges. The page sends a
-- row number and a number; nothing else crosses back.
M.SETTINGS = {
	{ key = "volume", label = "Master volume", min = 0, max = 1, step = 0.05, percent = true },
	{ key = "voice_scale", label = "Voice volume", min = 0, max = 1, step = 0.05, percent = true },
	{ key = "fov_desired", label = "Field of view", min = 75, max = 100, step = 1 },
}

-- Setting `i` with `value` clamped and snapped to its step, as the string to
-- set; nil for an unknown row or a value that isn't a number.
function M.settingValue(i, value)
	local s = M.SETTINGS[tonumber(i) or 0]
	value = tonumber(value)
	if not s or not value or value ~= value then return nil end
	value = math.max(s.min, math.min(s.max, value))
	value = s.min + math.floor((value - s.min) / s.step + 0.5) * s.step
	value = math.max(s.min, math.min(s.max, value))
	return s.key, s.step < 1 and string.format("%.2f", value) or string.format("%d", value)
end

-- "45 s", "12 min", "1 h 12 min".
function M.duration(seconds)
	seconds = tonumber(seconds)
	if not seconds or seconds ~= seconds or seconds < 0 then return nil end
	if seconds < 60 then return math.floor(seconds) .. " s" end
	local minutes = math.floor(seconds / 60)
	if minutes < 60 then return minutes .. " min" end
	return math.floor(minutes / 60) .. " h " .. (minutes % 60) .. " min"
end

-- What the card shows. info = { address (public or ours, else nil), name, map,
-- players, max (from the server's answer, may be nil), latency (ms), loss
-- (0..1), connected (s), values = { [key] = number } }.
function M.escapeModel(info)
	local out = { settings = {} }
	if M.validAddress(info.address) then
		local name = M.clean(info.name)
		local line1 = {}
		local map = M.clean(info.map)
		if map ~= "" then line1[#line1 + 1] = map end
		if tonumber(info.players) and tonumber(info.max) then
			line1[#line1 + 1] = count(info.players) .. "/" .. count(info.max) .. " players"
		end
		local line2 = {}
		local latency = tonumber(info.latency)
		if latency then
			-- As net_graph shows it: less half an update interval (cl_updaterate).
			local rate = tonumber(info.updaterate)
			if rate and rate > 0 then latency = math.max(0, latency - 500 / rate) end
			line2[#line2 + 1] = "ping " .. math.floor(latency + 0.5) .. " ms"
		end
		if tonumber(info.loss) then line2[#line2 + 1] = "loss " .. math.floor(tonumber(info.loss) * 100 + 0.5) .. "%" end
		local here = M.duration(info.connected)
		if here then line2[#line2 + 1] = here .. " here" end
		out.server = {
			name = name ~= "" and name or info.address,
			line1 = table.concat(line1, " \194\183 "),
			line2 = table.concat(line2, " \194\183 "),
			address = info.address,
		}
	end
	-- What this server asked to be allowed (home.lua, from meowy.ServerGrants): the
	-- card asks, with Allow, Not now and Never.
	local asks = out.server and M.grantAsk(info.grant) or nil
	if asks then
		out.grant = { title = T("This server asks to"), items = asks, allow = T("Allow"), later = T("Not now"), never = T("Never"),
			note = T("For this server only. Meowy settings, Privacy, lists what you allowed and can undo it.") }
	end
	-- The party (party.lua): its line, and Stay while it counts down to follow the leader.
	if type(info.party) == "table" and type(info.party.text) == "string" then
		out.party = { text = M.clean(info.party.text), stay = info.party.stay == true }
	end
	for i, s in ipairs(M.SETTINGS) do
		local v = tonumber(info.values and info.values[s.key])
		if v and v == v then
			v = math.max(s.min, math.min(s.max, v))
			out.settings[#out.settings + 1] = {
				id = i, label = s.label, min = s.min, max = s.max, step = s.step, value = v,
				percent = s.percent == true,
			}
		end
	end
	return out
end

-- What a server asked the player to allow (meowy.Request; server_grants.h), in
-- words. Only the capabilities the pack knows, each once, in this order.
M.GRANT_ORDER = { "discord", "notify", "timeline" }
M.GRANT_WORDS = {
	discord = "show what you're doing here in your Discord status",
	notify = "send you Windows notifications while the game is in the background",
	timeline = "add markers to your Steam recordings",
}
function M.grantAsk(asked)
	if type(asked) ~= "table" then return nil end
	local want = {}
	for i = 1, math.min(#asked, 8) do if type(asked[i]) == "string" then want[asked[i]] = true end end
	local out = {}
	for _, cap in ipairs(M.GRANT_ORDER) do
		if want[cap] then out[#out + 1] = T(M.GRANT_WORDS[cap]) end
	end
	return #out > 0 and out or nil
end

-- The menu page's zoom ---------------------------------------------------------------

-- Garry's Mod draws its menu page at the same pixel size on any screen, so it
-- shrinks as the screen grows. setting: "0" (auto) or a percentage; scrH: the
-- screen's height. Auto is the height over 1080 (1440p: 1.33, 4K: 2), never
-- below 1. Returns the zoom (0.75..2.5, two decimals).
M.MENU_SIZES = { 0, 100, 125, 150, 175, 200 }
function M.menuZoom(setting, scrH)
	local pct = tonumber(setting)
	local z
	if pct and pct > 0 then
		z = pct / 100
	else
		z = math.max(1, (tonumber(scrH) or 1080) / 1080)
	end
	if z ~= z then z = 1 end
	z = math.max(0.75, math.min(2.5, z))
	return math.floor(z * 100 + 0.5) / 100
end

-- "Missing map" on the disconnect card -------------------------------------------------

-- The map's name in Garry's Mod's "Missing map 'maps/<name>.bsp', disconnecting"
-- (or "Host Error: Map maps/<name>.bsp is missing"), or nil. Only names the
-- map search takes (1-64 of A-Z a-z 0-9 _ . -).
function M.missingMap(reason)
	if type(reason) ~= "string" then return nil end
	local name = string.match(reason, "^Missing map '?maps/([%w_%.%-]+)%.bsp")
		or string.match(reason, "^Host Error: Map maps/([%w_%.%-]+)%.bsp is missing")
	if name and #name <= 64 then return name end
	return nil
end

-- The Workshop's own search for a map (Steam's page, nothing of ours), or nil
-- for anything but a map's name.
function M.mapSearchURL(name)
	if type(name) ~= "string" or #name < 1 or #name > 64 or not string.match(name, "^[%w_%.%-]+$") then return nil end
	return "https://steamcommunity.com/workshop/browse/?appid=4000&requiredtags%5B%5D=Map&searchtext=" .. name
end

-- What to do about the other reasons the card sees most, or nil.
function M.discNext(reason)
	if type(reason) ~= "string" then return nil end
	local differs = string.match(reason, "^Your map %[maps/([%w_%.%-]+)%.bsp%] differs")
		or string.match(reason, "^Host Error: Client's map %[maps/([%w_%.%-]+)%.bsp%] differs")
	if differs then
		return T("Your copy of {0} isn't the one the server runs. If another server's download put it in garrysmod\\download\\maps, delete it there; if it's a Workshop map, let Steam update it. Then Retry.", differs)
	elseif reason == "Bad password." then
		return T("Type the server's password in Find servers (its details), then join.")
	elseif string.find(reason, "^The server is still starting up") then
		return T("Give it a minute, then Retry.")
	elseif string.find(reason, "^Connection failed after %d+ retries") then
		return T("The server didn't answer. It may be down, restarting, or out of reach from here; try again later.")
	end
	return nil
end

-- The map search's answer (/api/pack/map, decoded): the item to offer, only
-- one whose title is the map's name, as { id, title, size }. nil otherwise.
function M.mapItem(body)
	if type(body) ~= "table" or type(body.items) ~= "table" then return nil end
	for i = 1, math.min(#body.items, 5) do
		local it = body.items[i]
		if type(it) == "table" and it.exact == true and type(it.id) == "string" and #it.id <= 20 and string.match(it.id, "^%d+$") then
			local size = tonumber(it.size) or 0
			return { id = it.id, title = M.clean(it.title), size = (size == size and size > 0) and size or 0 }
		end
	end
	return nil
end

local function mb(bytes)
	local m = bytes / 1048576
	if m < 1000 then return math.max(1, math.ceil(m)) .. " MB" end
	return string.format("%.1f GB", m / 1024)
end

-- The card's line under the reason, and its extra buttons ({ label, message }),
-- for a map the server didn't send. d = { map, steam (Steam's log says it has
-- been skipping the game's Workshop items: steam_health.h), search ("asking",
-- "done" or "off"), item (M.mapItem), sub (subscribed from the card), ready
-- (Steam has it installed) }. nil and no buttons for any other reason.
-- Subscribing is what works: a map the server didn't list is never mounted for
-- the join, but the player's own subscriptions always are.
function M.discMap(d)
	if type(d) ~= "table" or type(d.map) ~= "string" then return nil, {} end
	if d.steam then
		return T("Steam isn't downloading Workshop items, so the map couldn't arrive. Restart Steam, then Retry."), {}
	end
	local item = type(d.item) == "table" and d.item or nil
	if item and d.ready then
		return T("{0} is installed. Retry to join.", d.map), {}
	elseif item and d.sub then
		return T("Steam is downloading {0}. Retry once it's done.", d.map), { { T("Open on Workshop"), "disc_map_page" } }
	elseif item then
		local title = item.title ~= "" and item.title or d.map
		return T("The server didn't send {0}. It's on the Workshop: \226\128\156{1}\226\128\157{2}.", d.map, title,
				(tonumber(item.size) or 0) > 0 and (" (" .. mb(item.size) .. ")") or ""),
			{ { T("Subscribe to the map"), "disc_map_sub" }, { T("Open on Workshop"), "disc_map_page" } }
	elseif d.search == "asking" then
		return T("Looking for {0} on the Workshop\226\128\166", d.map), {}
	end
	return T("The server didn't send {0}. Find it on the Workshop, subscribe, then Retry.", d.map),
		{ { T("Search the Workshop"), "disc_map_search" } }
end

-- A Lua value as a JavaScript literal: strings through Logic.jsString, numbers,
-- booleans, nil as null; a table with [1] as an array, otherwise an object
-- (keys sorted, so the same model always reads the same).
function M.encode(v)
	local t = type(v)
	if t == "string" then return Logic.jsString(v) end
	if t == "number" then
		if v ~= v or v == math.huge or v == -math.huge then return "0" end
		return string.format("%.14g", v)
	end
	if t == "boolean" then return v and "true" or "false" end
	if t ~= "table" then return "null" end
	local out = {}
	if v[1] ~= nil or next(v) == nil then
		for i = 1, #v do out[i] = M.encode(v[i]) end
		return "[" .. table.concat(out, ",") .. "]"
	end
	local keys = {}
	for k in pairs(v) do if type(k) == "string" then keys[#keys + 1] = k end end
	table.sort(keys)
	for _, k in ipairs(keys) do out[#out + 1] = Logic.jsString(k) .. ":" .. M.encode(v[k]) end
	return "{" .. table.concat(out, ",") .. "}"
end

return M
