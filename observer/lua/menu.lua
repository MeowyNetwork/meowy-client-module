--[[
	Meowy observer: the menu side. One visit at a time, driven by the
	supervisor through $MEOWY_OBSERVER_DIR:

	  job.json  { id, address }   written by the supervisor
	  done.json { id, address, players, observed, still, samples, ... } or { id, error }

	A visit: connect; the moment loading ends, start the sampler in the
	client state (it settles, samples for 10 minutes and reports to the
	module, in memory); read its counts, disconnect, write done.json.

	The menu state only ticks while the game menu is on screen (main menu,
	loading screen, console), not while the game itself is in front. So the
	in-game part runs entirely in the client state, started from the loading
	screen's OnDeactivate (called as loading ends, while the menu still
	ticks), and the sampler brings the menu back when it's done. The menu
	state has no timer library either, so everything here runs from one
	Think hook.
]]

local observer = observer
-- Joining includes downloading the server's Workshop content (2.5 GB on some
-- servers, the first time only), so it gets a long time. Sampling is 60 s of
-- settling plus 10 minutes.
local JOIN_TIMEOUT, SAMPLE_TIMEOUT = 40 * 60, 15 * 60

local job, phase, since, lastJobText = nil, "idle", 0, nil
local stage = nil -- the last loading status seen this visit ("Retrieving Lua files...", a download...)
-- The loading status when the visit began: it stays set after the last
-- connect, so a status equal to it isn't news from this join.
local startStage = nil

-- A loading status that says the server turned us away. After a kick or ban
-- while joining, the load screen stays up showing it (IsInLoading stays true),
-- so the "back on the menu" check below never sees us leave. This text is the
-- engine's own: the server's Lua can't set it.
local function refusedStatus(s)
	local l = string.lower(s)
	if string.find(l, "by user", 1, true) then return false end -- our own disconnect
	return string.find(l, "^disconnect") ~= nil
		or string.find(l, "^connection failed") ~= nil
		or string.find(l, "^couldn't connect") ~= nil
		or string.find(l, "^server is full") ~= nil
		or string.find(l, "rejected", 1, true) ~= nil
end

-- To observer.log only: the game's console is logged to console.log, which a
-- server's Lua can read.
local function note(msg) observer.Note(os.date("%H:%M:%S ") .. msg) end

-- What the loading screen shows; nil when not loading.
local function loadStatus()
	if not isfunction(GetLoadStatus) then return nil end
	local s = GetLoadStatus()
	if not isstring(s) then return nil end
	s = string.Trim(s)
	return s ~= "" and s or nil
end

-- (Only the load screen says whether we're loading: the status text stays set
-- after a refused connect, so it's for the log only.)
local function loading()
	-- IsInLoading comes from GMod's own menu scripts (menu/loading.lua). When the
	-- main menu fails to load ("Menu failed to load") it can be missing: then the
	-- status text, while not in game, is the best there is.
	if isfunction(IsInLoading) then return IsInLoading() end
	return loadStatus() ~= nil and not IsInGame()
end

-- A failure, with where the join got to.
local function why(err)
	-- (On one line: a kick reason comes with blank lines around it.)
	return stage and (err .. " (last stage: " .. string.sub(string.gsub(stage, "%s+", " "), 1, 120) .. ")") or err
end

local function done(result)
	-- Older samplers wrote a file any server's client Lua can read: don't
	-- leave one lying around. (Results are never read from it.)
	file.Delete("ldr/result.json")
	result.id = job.id
	result.address = job.address
	observer.WriteDone(util.TableToJSON(result))
	note("done: " .. util.TableToJSON(result))
	if IsInGame() or loading() then RunConsoleCommand("disconnect") end
	job, phase = nil, "idle"
end

-- The module can read player positions natively (from the engine, not the
-- server's Lua), for status-only visits. It's trusted only after matching what
-- the Lua sampler saw at the end of a normal visit; a failed check, or a crash
-- during it (the module notes that on the next start), marks it bad. A bad
-- state lasts 7 days, then it's checked again (a visited server can cause
-- either, so it mustn't turn the native reads off for good).
-- "ok <position source> <yaw source>" once checked: vtable (GetAbsOrigin /
-- GetAbsAngles) or fields (m_vecOrigin / m_angEyeAngles[1], the networked values).
local function nativeUsable() return observer.NativeState():sub(1, 3) == "ok " end

local function yawDiff(a, b)
	local d = math.abs(a - b) % 360
	return d > 180 and 360 - d or d
end

local function fmt(x, y, z) return string.format("(%d %d %d)", x, y, z) end

local function checkNative(check)
	local state = observer.NativeState()
	if state:sub(1, 2) == "ok" or state:sub(1, 3) == "bad" or not istable(check) then return end
	observer.SetNativeState("pending")
	local players, why = observer.NativePlayers()
	if not players then
		-- The module refused to read (a layout check failed): nothing was trusted,
		-- so try again next time rather than give up for good.
		observer.SetNativeState("unknown")
		return note("native check: refused (" .. tostring(why) .. "), next time")
	end
	local byIndex = {}
	for _, p in ipairs(players) do byIndex[p.index] = p end
	-- Players can move a little between the two reads.
	local compared, vtable, fields, yaws, absYaw, eyeYaw, sample = 0, 0, 0, 0, 0, 0, nil
	for _, c in ipairs(check) do
		if not c.dormant then
			compared = compared + 1
			local p = byIndex[c.index]
			if p and not p.dormant then
				if p.x and math.sqrt((p.x - c.x) ^ 2 + (p.y - c.y) ^ 2 + (p.z - c.z) ^ 2) < 300 then vtable = vtable + 1 end
				if p.nx and math.sqrt((p.nx - c.x) ^ 2 + (p.ny - c.y) ^ 2 + (p.nz - c.z) ^ 2) < 300 then fields = fields + 1 end
				if c.yaw then
					yaws = yaws + 1
					if p.yaw and yawDiff(p.yaw, c.yaw) < 20 then absYaw = absYaw + 1 end
					if p.eyeYaw and yawDiff(p.eyeYaw, c.yaw) < 20 then eyeYaw = eyeYaw + 1 end
				end
			end
			if not sample and not c.localPlayer then
				sample = string.format("#%d Lua %s yaw %s; vtable %s yaw %s; fields %s yaw %s", c.index, fmt(c.x, c.y, c.z), tostring(c.yaw and math.floor(c.yaw)),
					p and (p.x and fmt(p.x, p.y, p.z) or "none") or "missing", p and p.yaw and tostring(math.floor(p.yaw)) or "-",
					p and p.nx and fmt(p.nx, p.ny, p.nz) or "none", p and p.eyeYaw and tostring(math.floor(p.eyeYaw)) or "none")
			end
		end
	end
	note("native check: read " .. observer.NativeInfo())
	if #players == 0 then
		observer.SetNativeState("unknown")
		return note("native check: no players read natively, next time")
	end
	note(string.format("native check: %d read natively, %d in view to Lua; positions matched vtable %d, fields %d; yaw matched abs %d, eye %d of %d; fields %s; e.g. %s",
		#players, compared, vtable, fields, absYaw, eyeYaw, yaws, observer.NativeSimTime(), tostring(sample)))
	if compared < 2 or yaws < 2 then
		observer.SetNativeState("unknown")
		return note("native check: too few to compare (" .. compared .. " in view, " .. yaws .. " with a yaw), next time")
	end
	local pos = vtable >= compared * 0.9 and "vtable" or fields >= compared * 0.9 and "fields" or nil
	local yaw = absYaw >= yaws * 0.9 and "absyaw" or eyeYaw >= yaws * 0.9 and "eyeyaw" or nil
	if pos and yaw then
		observer.SetNativeState("ok " .. pos .. " " .. yaw)
		note("native check: ok (" .. pos .. " positions, " .. yaw .. ")")
	else
		observer.SetNativeState(string.format("bad: positions vtable %d / fields %d, yaw abs %d / eye %d, of %d", vtable, fields, absYaw, eyeYaw, compared))
		note("native check: failed")
	end
end

-- A player's position and yaw from the source the check chose, or nil.
local function nativeRead(p)
	local state = observer.NativeState()
	local x, y, z = p.x, p.y, p.z
	if state:find(" fields", 1, true) then x, y, z = p.nx, p.ny, p.nz end
	local yaw = state:find(" eyeyaw", 1, true) and p.eyeYaw or p.yaw
	if not x or not yaw then return nil end
	return { x = x, y = y, z = z, yaw = yaw }
end

-- Native position samples during a status-only visit, per player index:
-- { n = reads present, seen = {{x,y,z,yaw}} from fresh reads, toggles = times it
-- went in or out of view, lastVis }.
--
-- A read is fresh when our own player's tick base moved on since the last
-- one: the server's updates are reaching us. Then a player in view (not
-- dormant) is in the current update, so what we hold for them is current and
-- an unchanged position means they didn't move. A read where our tick base
-- stood still is stale (the connection stalled): nothing in it is used.
-- Dormant players (out of view, or withheld by the server) give no position.
local nativeTracks, nativeReads, nativeWhy = {}, 0, nil
local visibleReads, staleReads, unprovenReads = 0, 0, 0
local selfFirst, selfMoved, lastTick = nil, false, nil

local function nativeReset()
	nativeTracks, nativeReads, nativeWhy = {}, 0, nil
	visibleReads, staleReads, unprovenReads = 0, 0, 0
	selfFirst, selfMoved, lastTick = nil, false, nil
end

local function apart(a, b) return math.sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2 + (a.z - b.z) ^ 2) end

local function nativeSample()
	if not nativeUsable() then return end
	local players, why = observer.NativePlayers()
	if not players then nativeWhy = why return end
	nativeReads = nativeReads + 1
	local myTick
	for _, p in ipairs(players) do if p.localPlayer then myTick, myIndex = p.tickBase, p.index end end
	local fresh -- nil: can't tell (no tick base)
	if myTick ~= nil then
		fresh = lastTick == nil or myTick > lastTick
		lastTick = myTick
	end
	-- Quick (test) visits: what each read saw of us and up to 12 others.
	if job and job.quick then
		local parts, others = { "tick " .. tostring(myTick) .. (fresh == false and " STALE" or "") }, 0
		for _, p in ipairs(players) do
			if not p.localPlayer and others < 12 then
				others = others + 1
				parts[#parts + 1] = string.format("#%d %s %s %s", p.index, p.dormant and "D" or "v",
					p.nx and string.format("%d,%d", p.nx, p.ny) or "-", tostring(p.eyeYaw and math.floor(p.eyeYaw)))
			end
		end
		note("read " .. nativeReads .. ": " .. table.concat(parts, "; "))
	end
	for _, p in ipairs(players) do
		if p.localPlayer then
			-- We never move on purpose; if we did (killed, moved by the server),
			-- players leaving our view no longer means they moved.
			local me = nativeRead(p)
			if me then
				if not selfFirst then selfFirst = me elseif apart(me, selfFirst) > 64 then selfMoved = true end
			end
		else
			local t = nativeTracks[p.index]
			if not t then t = { n = 0, seen = {}, toggles = 0 } nativeTracks[p.index] = t end
			t.n = t.n + 1
			local vis = not p.dormant
			if vis then
				visibleReads = visibleReads + 1
				if fresh == nil then unprovenReads = unprovenReads + 1 elseif not fresh then staleReads = staleReads + 1 end
			end
			if fresh ~= false then
				local at = vis and nativeRead(p)
				if at then t.seen[#t.seen + 1] = at end
				-- (A stale read's dormancy is stale too.)
				if t.lastVis ~= nil and t.lastVis ~= vis then t.toggles = t.toggles + 1 end
				t.lastVis = vis
			end
		end
	end
end

-- What reaches us about players we can't see (observer.cpp): their footsteps
-- and other sounds (the server sends them to whoever can hear but not see),
-- with positions; and the player resource (score, deaths, team, health), sent
-- to everyone wherever they stand. Per player index, over the whole visit:
--   activity[index] = { sounds, first = {x,y,z}, spread, changes, last = {score, deaths, team, health} }
local activity, activityWhy, myIndex = {}, nil, nil
local HEALTH_HIT = 15

local function activityReset() activity, activityWhy = {}, nil end

local function activityOf(i)
	local a = activity[i]
	if not a then a = { sounds = 0, spread = 0, changes = 0 } activity[i] = a end
	return a
end

-- Every frame: what the sound system holds now (each sound is recorded once).
local function pollSounds()
	if not observer.PollSounds then return end
	local n, why = observer.PollSounds()
	if not n then activityWhy = "sounds: " .. tostring(why) end
end

-- Every second: the sounds recorded since, and the player resource.
local function activitySample()
	if observer.TakeSounds then
		for _, h in ipairs(observer.TakeSounds()) do
			local a = activityOf(h.source)
			a.sounds = a.sounds + 1
			if not a.first then a.first = { x = h.x, y = h.y, z = h.z } end
			local dx, dy, dz = h.x - a.first.x, h.y - a.first.y, h.z - a.first.z
			a.spread = math.max(a.spread, math.sqrt(dx * dx + dy * dy + dz * dz))
		end
	end
	if observer.NativeResource then
		local res, why = observer.NativeResource()
		if not res then activityWhy = "resource: " .. tostring(why) return end
		for i, r in pairs(res) do
			local a = activityOf(i)
			local last = a.last
			if last then
				for _, k in ipairs({ "score", "deaths", "team" }) do
					if r[k] ~= nil and last[k] ~= nil and r[k] ~= last[k] then a.changes = a.changes + 1 end
				end
				-- Health only as damage: a drop of HEALTH_HIT or more within a second.
				-- Small drops are hunger ticks (DarkRP starves idle players too), and
				-- rises can be a regeneration addon: neither is anyone doing anything.
				if r.health ~= nil and last.health ~= nil and last.health - r.health >= HEALTH_HIT then a.changes = a.changes + 1 end
			end
			a.last = { score = r.score, deaths = r.deaths, team = r.team, health = r.health }
		end
	end
end

-- Counts for the result, never indices: heard (any sound), heardMoving (sounds
-- 64+ units apart: walking), changed (score, deaths, team or health moved),
-- and activeAny: heard moving, changed, or seen moving natively (`movedSet`).
local function activityCounts(movedSet)
	local out = { heard = 0, heardMoving = 0, changed = 0, activeAny = 0, tracked = 0 }
	local counted = {}
	for i, a in pairs(activity) do
		if i ~= myIndex then
			counted[i] = true
			out.tracked = out.tracked + 1
			if a.sounds > 0 then out.heard = out.heard + 1 end
			local moving = a.sounds >= 2 and a.spread >= 64
			if moving then out.heardMoving = out.heardMoving + 1 end
			if a.changes > 0 then out.changed = out.changed + 1 end
			if moving or a.changes > 0 or (movedSet and movedSet[i]) then out.activeAny = out.activeAny + 1 end
		end
	end
	for i in pairs(movedSet or {}) do
		if not counted[i] and i ~= myIndex then out.activeAny = out.activeAny + 1 end
	end
	if activityWhy then out.why = activityWhy end
	note(string.format("activity: %d tracked, %d heard (%d walking), %d changed score/deaths/team/health, %d active in any way%s",
		out.tracked, out.heard, out.heardMoving, out.changed, out.activeAny, activityWhy and (" (" .. activityWhy .. ")") or ""))
	return out
end

-- A few stale reads are dropped one by one (a player the server stopped
-- updating, a burst of loss); this many means the connection stalled.
local MOVE_UNITS, TURN_DEGREES, STALE_MAX = 32, 5, 0.3

local function nativeCounts()
	if nativeReads < 10 then return nil end
	local r = { players = 0, visible = 0, observed = 0, still = 0, moved = 0 }
	local movedSet = {}
	for index, t in pairs(nativeTracks) do
		r.players = r.players + 1
		if #t.seen > 0 then r.visible = r.visible + 1 end
		local f, dist, turned = t.seen[1], 0, 0
		for _, s in ipairs(t.seen) do
			dist = math.max(dist, apart(s, f))
			local a = math.abs(s.yaw - f.yaw) % 360
			turned = math.max(turned, a > 180 and 360 - a or a)
		end
		local movedInView = #t.seen >= 2 and (dist >= MOVE_UNITS or turned >= TURN_DEGREES)
		-- Went out of view (or came into it) while we stood still: they moved.
		local crossed = not selfMoved and t.toggles > 0 and #t.seen >= 1
		if #t.seen >= nativeReads * 0.8 and #t.seen >= 2 then
			r.observed = r.observed + 1
			if not movedInView and t.toggles == 0 then r.still = r.still + 1 end
		end
		if movedInView or crossed then
			r.moved = r.moved + 1
			movedSet[index] = true
		end
	end
	-- Proof the reads were fresh, or no "moved" (and so no AFK share): every
	-- read had our tick base, and hardly any found it standing still.
	local sim = unprovenReads == 0 and "ok" or "no tick base"
	local staleShare = visibleReads > 0 and staleReads / visibleReads or 1
	r.check = { sim = sim, visibleReads = visibleReads, staleReads = staleReads, unprovenReads = unprovenReads, selfMoved = selfMoved }
	note(string.format("native positions: %d players, %d seen, %d observed, %d still, %d moved; freshness %s, %d of %d reads stale, %d unproven%s",
		r.players, r.visible, r.observed, r.still, r.moved, sim, staleReads, visibleReads, unprovenReads, selfMoved and ", we moved" or ""))
	if unprovenReads > 0 or staleShare > STALE_MAX then
		note("native positions: not proven fresh, no AFK share from this visit")
		r.moved = nil
		movedSet = {}
	end
	return r, movedSet
end

-- Status-only visits (servers whose anticheat stops the sampler): no code in
-- the server's game at all. The in-game menu stays open so this state keeps
-- ticking, and `status` runs every STATUS_EVERY seconds; its tables land in the
-- console log, which the supervisor reads (pings of every player).
local STATUS_EVERY, STATUS_RUNS = 30, 20
-- Quick visits (local tests only, observer-queue --local --quick): 2 minutes
-- instead of 10, same counting.
local QUICK_STATUS_EVERY = 6
local QUICK_SAMPLER = {
	["local SETTLE = 60"] = "local SETTLE = 10",
	["local TICKS = 120"] = "local TICKS = 24",
	["local POSITION_EVERY = 6"] = "local POSITION_EVERY = 2",
}
local statusRuns, nextStatus = 0, 0

local function statusTick(now)
	if not IsInGame() then return done({ error = "left during the visit (status only)" }) end
	if now < nextStatus then return end
	if statusRuns >= STATUS_RUNS then
		local native, movedSet = nativeCounts()
		if not native then note("native positions: none (" .. tostring(nativeWhy or observer.NativeState()) .. ")") end
		return done({ statusOnly = true, runs = statusRuns, native = native, activity = activityCounts(movedSet) })
	end
	RunConsoleCommand("gameui_activate") -- keep the menu up: closing it would stop this state
	RunConsoleCommand("status")
	nativeSample()
	statusRuns, nextStatus = statusRuns + 1, now + STATUS_EVERY
end

-- Loading has ended: hand the visit to the client state now, while we still tick.
local function loaded(how)
	if phase ~= "joining" then return end
	-- The load screen also closes on a kick or a failed connect: that's the
	-- joining phase's business (and the supervisor's, from the console).
	if not IsInGame() then return note("load screen closed, not in game") end
	STATUS_EVERY = job.quick and QUICK_STATUS_EVERY or 30
	if job.mode == "status" then
		RunConsoleCommand("gameui_activate")
		note("in game (" .. how .. "), status only: " .. STATUS_RUNS .. " status runs, " .. STATUS_EVERY .. " s apart")
		-- Let the spawn settle first (spawn teleports, intro screens), as the
		-- sampler does: positions from the first seconds aren't where people stand.
		phase, since, statusRuns, nextStatus = "status", SysTime(), 0, SysTime() + (job.quick and 10 or 30)
		nativeReset()
		activityReset()
		return
	end
	file.Delete("ldr/result.json")
	local code = observer.SAMPLER
	if job.quick then
		for from, to in pairs(QUICK_SAMPLER) do code = code:gsub(from:gsub("%p", "%%%0"), to, 1) end
	end
	local ok, err = observer.RunClient(code)
	if not ok then return done({ error = "sampler: " .. tostring(err) }) end
	note("in game (" .. how .. "), sampler started")
	phase, since = "sampling", SysTime()
end

-- The loading screen's OnDeactivate, wrapped on the panel the engine uses.
local function hookLoadPanel()
	if not isfunction(GetLoadPanel) then return end
	local p = GetLoadPanel()
	if not IsValid(p) or p.MeowyObserverHooked then return end
	p.MeowyObserverHooked = true
	local original = p.OnDeactivate
	p.OnDeactivate = function(self, ...)
		if original then original(self, ...) end
		local ok, err = pcall(loaded, "load screen closed")
		if not ok then note("error: " .. tostring(err)) end
	end
end

local nextLook, step, errors, ticks = 0, nil, 0, 0
hook.Add("Think", "MeowyObserver", function()
	local now = SysTime()
	-- Sounds are short: the sound system is read every frame while in a server.
	if phase == "status" then
		local ok, err = pcall(pollSounds)
		if not ok and errors < 5 then errors = errors + 1 note("sound poll error: " .. tostring(err)) end
	end
	if now < nextLook then return end
	nextLook = now + 1
	if phase == "status" then
		local ok, err = pcall(activitySample)
		if not ok and errors < 5 then errors = errors + 1 note("activity error: " .. tostring(err)) end
	end
	ticks = ticks + 1
	if ticks == 1 then note("first check, job file: " .. (observer.ReadJob() and "present" or "missing")) end
	-- Errors here would only reach a console nobody watches: log the first few.
	local ok, err = pcall(step, now)
	if not ok and errors < 5 then
		errors = errors + 1
		note("error: " .. tostring(err))
	end
end)

step = function(now)
	-- A new job while busy: the supervisor gave up on this one (it saw the
	-- disconnect in the console log, or the game closed). Drop it and take the new one.
	if phase ~= "idle" then
		local text = observer.ReadJob()
		if text and text ~= lastJobText then
			note("new job while " .. phase .. ", dropping " .. job.address)
			if IsInGame() or loading() then RunConsoleCommand("disconnect") end
			job, phase = nil, "idle"
		end
	end

	if phase == "idle" then
		local text = observer.ReadJob()
		if not text or text == lastJobText then return end
		lastJobText = text
		local j = util.JSONToTable(text)
		if not istable(j) or not isstring(j.id) or not isstring(j.address) or not j.address:match("^%d+%.%d+%.%d+%.%d+:%d+$") then
			note("job rejected: " .. string.sub(text, 1, 120) .. " (parsed: " .. type(j) .. ")")
			return
		end
		job, phase, since, stage, startStage = j, "joining", now, nil, loadStatus()
		hookLoadPanel()
		note("visiting " .. j.address .. " (JoinServer " .. tostring(isfunction(JoinServer)) .. ")")
		-- Of a server's downloads (Workshop included), only maps by default; "all"
		-- for servers whose map comes inside an addon not tagged as a map.
		RunConsoleCommand("cl_downloadfilter", j.filter == "all" and "all" or "mapsonly")
		-- The way the server browser joins; Lua's RunConsoleCommand("connect") is blocked.
		if isfunction(JoinServer) then JoinServer(j.address) else RunConsoleCommand("connect", j.address) end

	elseif phase == "joining" then
		hookLoadPanel()
		local s = loadStatus()
		if s and s ~= stage then
			-- Each new stage in the observer's log: where a slow or failed join got to.
			stage = s
			note("stage: " .. string.sub(s, 1, 120))
			-- Turned away (banned, full, rejected): the visit is over now, not at
			-- the join timeout. The same words as below, which the backend reads
			-- as a refusal.
			if s ~= startStage and refusedStatus(s) then
				return done({ error = why("back on the menu while joining (refused or kicked)") })
			end
		end
		if IsInGame() and not loading() then
			-- Only if the load screen hook didn't fire (we woke up in game).
			loaded("noticed in game")
		elseif now - since > 45 and not loading() and not IsInGame() then
			-- Back on the menu: refused or kicked (full, whitelist, lobby-only...).
			done({ error = why("back on the menu while joining (refused or kicked)") })
		elseif now - since > JOIN_TIMEOUT then
			done({ error = why("still joining after " .. math.floor(JOIN_TIMEOUT / 60) .. " min") })
		end

	elseif phase == "status" then
		statusTick(now)

	elseif phase == "sampling" then
		-- The result first: the sampler brings the menu back once it's written.
		-- Only the module's memory (the sampler's report function): never
		-- data/ldr/result.json, which the server's own client Lua can write.
		local r = util.JSONToTable(observer.TakeClientResult() or "")
		if istable(r) and r.still ~= nil then
			local ok, err = pcall(checkNative, r.check)
			if not ok then note("native check error: " .. tostring(err)) end
			return done({
				players = r.players, observed = r.observed, still = r.still, samples = r.samples,
				visible = r.visible, selfAlive = r.selfAlive, judged = r.judged,
				active = r.active, quiet = r.quiet, flat = r.flat, idle = r.idle,
			})
		end
		if istable(r) and r.error then return done({ error = "sampler failed after " .. tostring(r.ticks) .. " ticks: " .. string.sub(tostring(r.error), 1, 150) }) end
		if not IsInGame() then return done({ error = "left during the visit (disconnected before the sampler finished)" }) end
		if now - since > SAMPLE_TIMEOUT then
			local progress = not istable(r) and "no report from the sampler"
				or r.loaded and "never started sampling (the 60 s wait didn't end)"
				or r.ticks and ("stopped at tick " .. tostring(r.ticks) .. " of " .. tostring(r.of))
				or "unknown state"
			done({ error = "sampler timed out: " .. progress })
		end
	end
end

note("ready")
