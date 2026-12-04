-- The content platform's rules (docs/CONTENT_PLATFORM.md), as pure functions
-- (no GMod API), so tests/content_logic_test.lua can run them with a plain Lua
-- interpreter. Lua 5.1 compatible: Garry's Mod runs LuaJIT.
--
-- A server's advert is its `meowy_content` rule in A2S_RULES (content_advert.h):
--   "1;ws=<id>,<id>,~<id>"
-- the Workshop items its join will ask for ("~": deferred, downloaded after
-- spawn by the server's own Lua; prepared here like the rest). It's the
-- server's own text: only decimal IDs are taken from it, and all it can make
-- the pack do is download Workshop items, which the join then checks itself.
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

M.MAX_ITEMS = 200                       -- items taken from one advert
M.MAX_VALUE = 4096                      -- bytes of an advert (content_advert.h)
M.CAP = 4 * 1024 * 1024 * 1024          -- bytes a server may need before "Get ready" is always asked
M.TTL = 600                             -- seconds an advert's answer is reused

local UINT64_MAX = "18446744073709551615"

-- A Workshop ID as a decimal string: 1 to 20 digits, no leading zero, at most 2^64-1.
function M.validId(id)
	if type(id) ~= "string" or not string.match(id, "^[1-9]%d*$") or #id > 20 then return false end
	return #id < 20 or id <= UINT64_MAX
end

-- An advert's value -> { ids = { "<id>", ... }, deferred = { ["<id>"] = true } },
-- or nil, reason. Fields are ';'-separated "key=value"; unknown keys are left
-- for later versions, entries that aren't IDs are skipped, duplicates count once.
function M.parseAdvert(value)
	if type(value) ~= "string" or value == "" then return nil, "empty" end
	if #value > M.MAX_VALUE then return nil, "too long" end
	local version, rest = string.match(value, "^(%d+)(.*)$")
	if version ~= "1" then return nil, "not version 1" end
	if rest ~= "" and string.sub(rest, 1, 1) ~= ";" then return nil, "not version 1" end
	local out, seen = { ids = {}, deferred = {} }, {}
	for field in string.gmatch(rest, "[^;]+") do
		local key, list = string.match(field, "^(%a+)=(.*)$")
		if key == "ws" then
			for item in string.gmatch(list, "[^,]+") do
				local tilde, id = string.match(item, "^(~?)(%d+)$")
				if id and M.validId(id) and not seen[id] and #out.ids < M.MAX_ITEMS then
					seen[id] = true
					out.ids[#out.ids + 1] = id
					if tilde == "~" then out.deferred[id] = true end
				end
			end
		end
	end
	if #out.ids == 0 then return nil, "no Workshop items" end
	return out
end

-- The lists' union, each ID once: `a`'s order first, then what only `b` has.
-- `own` (optional, id -> true) leaves those out of `b` only: `a` is the
-- server's advert, `b` what its last join opened, which also has the player's
-- own subscribed addons (mounted for every server, kept up to date by Steam).
function M.merge(a, b, own)
	local out, seen = {}, {}
	for n, list in ipairs({ a or {}, b or {} }) do
		for _, id in ipairs(list) do
			id = tostring(id)
			if M.validId(id) and not seen[id] and not (n == 2 and own and own[id]) then
				seen[id] = true
				out[#out + 1] = id
			end
		end
	end
	return out
end

-- Whether an item needs downloading or unpacking before a join, from what
-- Steam says (installed, needsUpdate, busy, legacy) and whether a legacy
-- item's unpacked copy (cache/workshop/<id>.gma) is there. nil: Steam can't
-- say (installed is nil), so it's left to the join.
function M.needs(installed, needsUpdate, busy, legacy, unpacked)
	if installed == nil then return nil end
	if not installed or needsUpdate or busy then return true end
	if legacy and unpacked == false then return true end
	return false
end

-- Whether the Workshop's version (steamworks.FileInfo's `updated`) is newer
-- than the installed one. FileInfo's time comes through a float: today's unix
-- times are rounded to 128 s either way, so newer means newer by more than `slack`.
function M.newer(remote, installed, slack)
	remote, installed = tonumber(remote), tonumber(installed) or 0
	return remote ~= nil and remote > installed + (tonumber(slack) or 256)
end

-- May a server's content be downloaded now? t = { known (joined before),
-- bytes (what it needs), asked ("Get ready" clicked) }. "go" or "ask".
-- Meowy Network's own server is no exception: nothing of it is downloaded
-- until you've joined it once (or clicked "Get ready").
function M.consent(t)
	if t.asked then return "go" end
	if (tonumber(t.bytes) or 0) > M.CAP then return "ask" end
	if t.known then return "go" end
	return "ask"
end

-- "8 MB", "412 MB", "1.3 GB" (1024-based, as Garry's Mod's own download box).
function M.size(bytes)
	bytes = tonumber(bytes) or 0
	if bytes ~= bytes or bytes <= 0 then return "0 MB" end
	local mb = bytes / 1048576
	if mb < 1000 then return math.max(1, math.ceil(mb)) .. " MB" end
	return string.format("%.1f GB", mb / 1024)
end

-- A server's row: what its content plan shows, and whether it's the button.
-- plan = { state = "checking" | "ask" | "going" | "ready" | "stopped",
--          bytes (needed), done (bytes so far), items (needing work),
--          failed (items Steam didn't download: the button stays, to try again),
--          failedRuns (how many tries in a row ended with some not downloaded:
--          from the second, the line says to restart Steam first: a Steam that
--          fails the same items again usually has a stale copy of the game's
--          Workshop info, which a restart of Steam rebuilds),
--          damaged (installed items whose file in Steam's Workshop folder is cut
--          short or broken: gma_check.h; the console says which folder to delete),
--          steamBroken (Steam's own log says it has been skipping the game's
--          Workshop items since it started: steam_health.h; only a restart of
--          Steam fixes that, so the line says so from the first try) }.
-- nil when there's nothing worth a line (checking, nothing needed, stopped).
function M.label(plan)
	if type(plan) ~= "table" then return nil end
	local items = tonumber(plan.items) or 0
	if plan.state == "ask" and items > 0 then
		return T("Get ready \194\183 {0}", M.size(plan.bytes)), true
	elseif plan.state == "going" then
		local bytes = tonumber(plan.bytes) or 0
		local done = math.min(tonumber(plan.done) or 0, bytes)
		return T("Getting ready \194\183 {0} of {1}", M.size(done), M.size(bytes)), false
	elseif plan.state == "ready" then
		local failed = math.min(tonumber(plan.failed) or 0, items)
		local damaged = math.floor(tonumber(plan.damaged) or 0)
		if failed > 0 and plan.steamBroken then
			return T("Not ready \194\183 Steam isn't downloading Workshop items \194\183 Restart Steam, then try again"), true
		elseif failed > 0 and (tonumber(plan.failedRuns) or 0) >= 2 then
			return T("Not ready \194\183 {0} didn't download again \194\183 Restart Steam, then try again",
				failed == 1 and T("1 item") or T("{0} items", failed)), true
		elseif failed > 0 then
			return T(failed == items and "Not ready \194\183 {0} didn't download \194\183 Try again" or "Partly ready \194\183 {0} didn't download \194\183 Try again",
				failed == 1 and T("1 item") or T("{0} items", failed)), true
		elseif damaged > 0 then
			return T("{0} damaged in Steam's Workshop folder \194\183 the console says which to delete",
				damaged == 1 and T("1 item") or T("{0} items", damaged)), false
		elseif items > 0 then
			return T("Ready \194\183 content downloaded"), false
		end
	end
	return nil
end

-- A server's Workshop content in one line, for its details in Find servers:
-- "45 items · 2.1 GB · you have all of it", or "... · 2 to download (310 MB)".
-- plan adds total (items the server uses), sizeAll (bytes of the `sized` items
-- the Workshop gave a size for). nil while it's being checked, or with no items.
function M.summary(plan)
	if type(plan) ~= "table" or plan.state == "checking" then return nil end
	local total = math.floor(tonumber(plan.total) or 0)
	if total <= 0 then return nil end
	local out = total == 1 and T("1 item") or T("{0} items", total)
	local all, sized = tonumber(plan.sizeAll) or 0, tonumber(plan.sized) or 0
	if all > 0 then out = out .. " \194\183 " .. (sized < total and T("at least {0}", M.size(all)) or M.size(all)) end
	local items = tonumber(plan.items)
	if not items then return out end   -- stopped before it was known what's needed
	local left = items
	if plan.state == "ready" then left = math.min(tonumber(plan.failed) or 0, items) end
	if left <= 0 then return out .. " \194\183 " .. T("you have all of it") end
	local bytes = tonumber(plan.bytes) or 0
	return out .. " \194\183 " .. T("{0} to download", left) .. (plan.state ~= "ready" and bytes > 0 and (" (" .. M.size(bytes) .. ")") or "")
end

-- Whether "Get ready" on a plan starts it over: none yet, it was stopped, or
-- some of its items didn't download.
function M.retry(plan)
	return type(plan) ~= "table" or plan.state == "stopped" or (plan.state == "ready" and (tonumber(plan.failed) or 0) > 0)
end

-- A join stuck on Steam: while it loads, the server's items Steam is busy with
-- (downloading or waiting to) are looked at every few seconds. When none of
-- them has had a byte for STALL seconds, the join is stuck on Steam, not slow.
-- track: { [id] = { done, at } }, kept between calls; items: { { id, done } }
-- for the busy items now (done: bytes so far, or nil when Steam reports none).
-- Returns the id that has waited longest and for how long, or nil.
M.STALL = 60
function M.stalled(track, items, now)
	local busy = {}
	local stuck, longest, any = nil, 0, false
	for _, it in ipairs(type(items) == "table" and items or {}) do
		local id, done = it.id, tonumber(it.done) or -1
		busy[id] = true
		local t = track[id]
		if not t or t.done ~= done then
			track[id] = { done = done, at = now }
			any = true   -- moved (or just seen): not stuck yet
		else
			local waited = now - t.at
			if waited < M.STALL then any = true
			elseif waited > longest then stuck, longest = id, waited end
		end
	end
	for id in pairs(track) do
		if not busy[id] then track[id] = nil end   -- done or no longer busy
	end
	if any or not stuck then return nil end
	return stuck, longest
end

return M
