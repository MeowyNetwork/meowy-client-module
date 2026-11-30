-- The frame recorder (frames_logic.lua as `FramesLogic`): how smoothly the game
-- runs while you play, on any server, measured from the menu state (which sees
-- every frame), so no server's Lua is involved and nothing runs in the client
-- realm. A menu chunk of its own (module.cpp), after hooks.lua.
--
--   meowy_frame_recorder      1 = measure while in game (default), 0 = off
--   meowy_frames_status       this session's numbers, its last hitches with the
--                             files opened during them, and the sessions kept
--   meowy.FramesNow()         this session's summary (frames_logic.lua's), or nil
--   meowy_frames_unfocused    1 = count frames in the background too (for scripts)
--   meowy_hitch_sampler       1 = also find out what each hitch was doing
--                             (hitch_sampler.h: off by default, it pauses the
--                             game's main thread for an instant to look);
--                             hitches.txt in the pack's folder keeps them
--
-- Only while the game is in front and a server is being played: a loading
-- screen, the game in the background (Windows and fps_max_nofocus slow it
-- down) and the first seconds after spawning aren't counted, and a gap of
-- more than two seconds (a breakpoint, the PC asleep) starts the next frame
-- fresh instead of counting as one.
--
-- Hitches are tagged with the files the game opened during them when the fast
-- file checks' hook is in (fs_cache.h's watch): names and times, kept in memory
-- and printed by the status command. Nothing is sent anywhere. The last
-- sessions' totals are kept in frames.txt (meowy.MenuFileRead/Write).
local Logic = FramesLogic
local meowy = meowy

local function log(fmt, ...) print("[Meowy Client Pack] " .. string.format(fmt, ...)) end

local setting = meowy.Setting and meowy.Setting("meowy_frame_recorder", "1",
	"Meowy Client Pack: measure how smoothly the game runs while you play (frame times and hitches, kept on this PC; meowy_frames_status shows them) (0 = off)")
local function on() return setting == nil or setting:GetBool() end
local samplerSetting = meowy.Setting and meowy.Setting("meowy_hitch_sampler", "0",
	"Meowy Client Pack: find out what each hitch was doing (pauses the game's main thread for an instant during a long frame to read its stack; kept on this PC in hitches.txt) (1 = on)")
local function samplerOn() return samplerSetting ~= nil and samplerSetting:GetBool() and meowy.HitchSampler ~= nil end
local sampling = false
local function sample(want)
	if want == sampling or not meowy.HitchSampler then return end
	sampling = meowy.HitchSampler(want) == true
end

local SETTLE = 5      -- seconds after spawning before frames count
local MAX_GAP = 30    -- a longer gap isn't a frame (the PC slept, a debugger held the game). It was 2 s,
                      -- which threw away the freezes of a few seconds this is here to find

local rec            -- the session under way: { s = Logic state, started, server, last, opens }
local sessions = Logic.decodeSessions(meowy.MenuFileRead and meowy.MenuFileRead("frames") or "")
local watching = false

local function watch(want)
	if want == watching then return end
	if meowy.FileProbesWatch then meowy.FileProbesWatch(want) end
	if not meowy.FileOpenWatch then return end
	watching = want
	meowy.FileOpenWatch(want)
end
-- What the game asked Windows about files since the last frame (file_probes.h).
local function probesNow()
	if not meowy.FileProbesCount then return nil end
	local calls, missed, answered, ms, io = meowy.FileProbesCount()
	io = istable(io) and io or {}
	return { calls = calls or 0, missed = missed or 0, answered = answered or 0, ms = ms or 0,
		reads = io.reads or 0, bytes = io.bytes or 0, readMs = io.readMs or 0, seeks = io.seeks or 0, seekMs = io.seekMs or 0,
		sizeAsks = io.sizeAsks or 0, sizeAskMs = io.sizeAskMs or 0, allCalls = io.allCalls or 0, openAnswered = io.openAnswered or 0,
		shadersMade = io.shadersMade or 0, shadersNew = io.shadersNew or 0, shadersDrawn = io.shadersDrawn or 0, shadersWarmed = io.shadersWarmed or 0 }
end
-- For measuring by script, with the game left in the background: frames count
-- there too (they're slower: Windows and fps_max_nofocus hold the game back).
local unfocusedSetting = meowy.Setting and meowy.Setting("meowy_frames_unfocused", "0",
	"Meowy Client Pack: the frame recorder also counts frames while the game is in the background (for measuring by script; 1 = on)")
local function focused()
	if unfocusedSetting and unfocusedSetting:GetBool() then return true end
	return not (system and system.HasFocus) or system.HasFocus()
end
local function mcoreOn()
	return tonumber(GetConVarString and GetConVarString("gmod_mcore_test") or "") == 1
end

local function finish()
	if not rec then return end
	local done = rec
	rec = nil
	watch(false)
	-- What the sampler saw, kept as text for reading later (hitches.txt).
	if meowy.MenuFileWrite and meowy.MenuFileRead then
		local before = meowy.MenuFileRead("hitches")
		local text = Logic.dump(done.s, os.time(), done.server, meowy.VERSION, before)
		if text ~= before then meowy.MenuFileWrite("hitches", text) end
	end
	local kept = Logic.session(done.s, os.time(), done.server, meowy.VERSION, done.mcore)
	if not kept then return end
	log("frames on %s: %s", done.server ~= "" and done.server or "this server", Logic.line(Logic.summary(done.s)))
	sessions[#sessions + 1] = kept
	while #sessions > Logic.KEEP_SESSIONS do table.remove(sessions, 1) end
	if meowy.MenuFileWrite then meowy.MenuFileWrite("frames", Logic.encodeSessions(sessions)) end
end

function meowy.FramesNow()
	return rec and Logic.summary(rec.s) or nil
end

hook.Add("Think", "MeowyClientPack.Frames", function()
	local playing = IsInGame() and not IsInLoading()
	if not playing or not on() then
		if rec then finish() end
		-- The sampler stays on with its setting, from the menu on: a join is
		-- profiled from its first moment (hitch_sampler.h, "Joins"). No frame is
		-- timed here, so nothing else is sampled.
		sample(samplerOn())
		if sampling and meowy.HitchIdle then meowy.HitchIdle() end
		return
	end
	local now = SysTime()
	-- The sampler's frame ends here too, before anything else is looked at.
	sample(samplerOn())
	if sampling then meowy.HitchBeat() end
	if not rec then
		local address = meowy.ServerNow and meowy.ServerNow() or nil
		rec = { s = Logic.new(), started = now, server = isstring(address) and address or "", mcore = mcoreOn() }
		watch(true)
		return
	end
	local last = rec.last
	-- In the background no frame counts, and the first one back only starts the clock.
	rec.last = focused() and now or nil
	local probes, probesBefore = probesNow(), rec.probes
	rec.probes = probes
	local inFrame
	if probes and probesBefore then
		inFrame = {}
		for k, v in pairs(probes) do inFrame[k] = v - (probesBefore[k] or 0) end
	end
	local opens = meowy.FileOpenCount and meowy.FileOpenCount() or nil
	local opensBefore = rec.opens
	rec.opens = opens
	if not last or not rec.last or now - rec.started < SETTLE then return end
	local dt = now - last
	if dt > MAX_GAP then return end   -- not a frame; the next one counts from here
	Logic.add(rec.s, dt * 1000, now - rec.started, opens and opensBefore and meowy.FileOpenRecent and function()
		return meowy.FileOpenRecent(opensBefore)
	end or nil, sampling and meowy.HitchLast or nil, inFrame)
end)

concommand.Add("meowy_frames_status", function()
	if not on() then
		print("[Meowy Client Pack] frames: off (meowy_frame_recorder 0)")
	elseif rec and rec.s.frames > 0 then
		print("[Meowy Client Pack] frames, this session: " .. Logic.line(Logic.summary(rec.s)))
		if #rec.s.hitches > 0 then
			print("  the last hitches (time into the session, length"
				.. (meowy.FileOpenRecent and ", files the game opened during it):" or "):"))
			for _, h in ipairs(rec.s.hitches) do
				print("    " .. Logic.hitchLine(h))
				local inside = Logic.leafLine(h.work)
				if inside then print("        in Windows: " .. inside) end
				local running = Logic.runningLine(h.work)
				if running then print("        running in: " .. running) end
				local others = Logic.othersLine(h.work)
				if others then print("        other threads: " .. others) end
				for _, spot in ipairs(h.work and h.work.spots or {}) do
					print(string.format("        at %3d%%  %s", math.floor(spot.share * 100 + 0.5), spot.where))
				end
				for _, site in ipairs(h.work and h.work.sites or {}) do
					print(string.format("        %3d%%  %s", math.floor(site.share * 100 + 0.5), site.where))
				end
			end
		end
	else
		print("[Meowy Client Pack] frames: nothing measured yet (it measures while you play, with the game in front)")
	end
	if #sessions > 0 then
		print("  earlier sessions, newest last:")
		for _, e in ipairs(sessions) do print("    " .. Logic.sessionLine(e)) end
	end
end)
