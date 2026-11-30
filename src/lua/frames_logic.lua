-- The frame recorder's rules, as pure functions (no GMod API), so they can be
-- tested with a plain Lua interpreter (tests/frames_logic_test.lua).
-- Lua 5.1 compatible: Garry's Mod runs LuaJIT.
--
-- While you play, the menu state sees every frame the game draws. The recorder
-- (frames.lua) hands each frame's time to M.add, which keeps:
--   * how many frames and how long, for the average;
--   * a histogram in half-millisecond steps up to 200 ms (longer frames are
--     counted in the last step, their time kept exact), for the median, the
--     99th percentile and the "1% low": the average frame rate of the slowest
--     1% of frames, which is what stutter feels like;
--   * hitches: a frame of 50 ms or more, or one of 25 ms or more that took four
--     times as long as the frames around it. The last ones are kept with when
--     they happened and the files the game opened during them, since a file
--     read on the game's own thread is the usual cause.
-- Nothing here is sent anywhere: the numbers go to the console
-- (meowy_frames_status) and the last sessions to frames.txt on this PC.

local M = {}

M.BIN_MS = 0.5
M.BINS = 400            -- 0.5 ms each: up to 200 ms
M.HITCH_MS = 50         -- always a hitch
M.HITCH_REL_MS = 25     -- a hitch when it's also HITCH_REL times the recent average
M.HITCH_REL = 4
M.KEEP_HITCHES = 20
M.KEEP_FILES = 6        -- files kept per hitch
M.SLOW_OPEN_MS = 1      -- an open at least this long is named; quicker ones are only counted
M.KEEP_SESSIONS = 10
M.KEEP_SITES = 5        -- code sites kept per hitch (the sampler's)
M.KEEP_SPOTS = 12       -- stretches of code it was running in, kept per hitch
M.DUMP_BYTES = 15000    -- hitches.txt: the newest hitches that fit
M.MIN_SECONDS = 30      -- a session shorter than this isn't kept

-- A file's path as it's shown: what follows the game's own folder
-- (...\GarrysMod\garrysmod\), forward slashes. Any other path whole.
function M.shortName(name)
	local s = string.gsub(tostring(name or ""), "\\", "/")
	local lower, at, from = string.lower(s), nil, 1
	while true do
		local a, b = string.find(lower, "/garrysmod/", from, true)
		if not a then break end
		at, from = b, a + 1
	end
	return at and string.sub(s, at + 1) or s
end

function M.new()
	local s = { frames = 0, ms = 0, bins = {}, over = 0, overMs = 0, worst = 0, avg = nil, hitches = {}, hitchCount = 0 }
	for i = 1, M.BINS do s.bins[i] = 0 end
	return s
end

-- Whether a frame of `ms` is a hitch, given the recent average (nil at first).
function M.isHitch(ms, avg)
	if ms >= M.HITCH_MS then return true end
	return ms >= M.HITCH_REL_MS and avg ~= nil and ms >= avg * M.HITCH_REL
end

-- What the sampler saw in a frame (meowy.HitchLast(): hitch_sampler.h), kept
-- small and with nothing but text and counts: { samples, kinds = { { name,
-- share }, ... }, sites = { { where, share }, ... } }. nil when it saw nothing.
function M.work(report)
	if type(report) ~= "table" then return nil end
	local samples = math.floor(tonumber(report.samples) or 0)
	if samples <= 0 then return nil end
	local out = { samples = samples, kinds = {}, sites = {}, leaves = {} }
	-- Samples that went through one of the pack's hooks while something else was
	-- working (counted under that, not under "this pack").
	-- Where the thread itself was running: by module, and the busiest stretches of code.
	out.running, out.spots = {}, {}
	for _, k in ipairs(type(report.running) == "table" and report.running or {}) do
		local n = tonumber(type(k) == "table" and k.samples or nil) or 0
		if n > 0 and type(k.name) == "string" and #out.running < 8 then
			out.running[#out.running + 1] = { name = string.sub(string.gsub(k.name, "[^%w%._%-%?]", ""), 1, 40), share = math.min(1, n / samples) }
		end
	end
	for _, spot in ipairs(type(report.spots) == "table" and report.spots or {}) do
		local n = tonumber(type(spot) == "table" and spot.samples or nil) or 0
		if n > 0 and type(spot.module) == "string" and #out.spots < M.KEEP_SPOTS then
			local where = string.gsub(spot.module, "[^%w%._%-]", "") .. string.format("+0x%x", math.max(0, math.floor(tonumber(spot.rva) or 0)))
			local label = type(spot.label) == "string" and string.gsub(spot.label, "[^%w%._%+@%?%$]", "") or ""
			if label ~= "" then where = where .. " " .. string.sub(label, 1, 60) end
			out.spots[#out.spots + 1] = { where = where, share = math.min(1, n / samples) }
		end
	end
	-- What the other threads were running while this one may have waited: a share
	-- of the looks taken (it can pass 100%: several threads at once).
	local rounds = math.floor(tonumber(report.otherRounds) or 0)
	if rounds > 0 then
		out.others = {}
		for _, k in ipairs(type(report.others) == "table" and report.others or {}) do
			local n = tonumber(type(k) == "table" and k.samples or nil) or 0
			if n > 0 and type(k.name) == "string" and #out.others < 6 then
				out.others[#out.others + 1] = { name = string.sub(string.gsub(k.name, "[^%w%._%-%?]", ""), 1, 40), share = n / rounds }
			end
		end
	end
	local through = math.floor(tonumber(report.through) or 0)
	if through > 0 then out.through = math.min(1, through / samples) end
	-- Which of Windows' own calls it was inside (reading, asking about a file, waiting).
	for _, k in ipairs(type(report.leaves) == "table" and report.leaves or {}) do
		local n = tonumber(type(k) == "table" and k.samples or nil) or 0
		if n > 0 and type(k.name) == "string" and #out.leaves < 4 then
			out.leaves[#out.leaves + 1] = { name = string.sub(string.gsub(k.name, "[^%w_@%?%$]", ""), 1, 48), share = math.min(1, n / samples) }
		end
	end
	for _, k in ipairs(type(report.kinds) == "table" and report.kinds or {}) do
		local n = tonumber(type(k) == "table" and k.samples or nil) or 0
		if n > 0 and type(k.name) == "string" and #out.kinds < 6 then
			out.kinds[#out.kinds + 1] = { name = string.sub(string.gsub(k.name, "[^%w %._%-]", ""), 1, 40), share = math.min(1, n / samples) }
		end
	end
	for _, site in ipairs(type(report.sites) == "table" and report.sites or {}) do
		local n = tonumber(type(site) == "table" and site.samples or nil) or 0
		if n > 0 and type(site.module) == "string" and #out.sites < M.KEEP_SITES then
			local where = string.gsub(site.module, "[^%w%._%-]", "") .. string.format("+0x%x", math.max(0, math.floor(tonumber(site.rva) or 0)))
			local label = type(site.label) == "string" and string.gsub(site.label, "[^%w%._%+@%?%$]", "") or ""
			if label ~= "" then where = where .. " " .. string.sub(label, 1, 60) end
			out.sites[#out.sites + 1] = { where = where, share = math.min(1, n / samples) }
		end
	end
	return out
end

-- One frame. ms: its time. at: seconds into the session. files: nil, or a
-- function giving the files opened during it ({ { name, ms }, ... }), asked
-- only for a hitch. work: nil, or a function giving the sampler's report for
-- it, asked only for a hitch too. probes: nil, or what the game asked Windows
-- about files in this frame (file_probes.h): { calls, missed, answered, ms }.
-- Returns whether it was one.
function M.add(s, ms, at, files, work, probes)
	if type(ms) ~= "number" or ms ~= ms or ms <= 0 then return false end
	s.frames = s.frames + 1
	s.ms = s.ms + ms
	local bin = math.floor(ms / M.BIN_MS) + 1
	if bin > M.BINS then
		s.over, s.overMs = s.over + 1, s.overMs + ms
	else
		s.bins[bin] = s.bins[bin] + 1
	end
	if ms > s.worst then s.worst = ms end
	local hitch = M.isHitch(ms, s.avg)
	if hitch then
		s.hitchCount = s.hitchCount + 1
		local h = { at = at or 0, ms = ms, files = {} }
		local list = files and files() or nil
		if type(list) == "table" then
			-- The slowest opens first: they are the likeliest cause. Only the ones
			-- that took time are named; a frame can probe dozens of search
			-- folders for one file, each in microseconds.
			table.sort(list, function(a, b) return (tonumber(a.ms) or 0) > (tonumber(b.ms) or 0) end)
			h.opened, h.openMs = #list, 0
			for _, f in ipairs(list) do
				local t = tonumber(f.ms) or 0
				h.openMs = h.openMs + t
				if t >= M.SLOW_OPEN_MS and #h.files < M.KEEP_FILES then
					h.files[#h.files + 1] = { name = M.shortName(f.name), ms = t }
				end
			end
		end
		if work then h.work = M.work(work()) end
		-- Checks other threads made while this frame ran (the main thread may be waiting for them).
		if type(probes) == "table" then
			local others = math.floor((tonumber(probes.allCalls) or 0) - (tonumber(probes.calls) or 0))
			if others > 0 then h.otherChecks = others end
			-- Opens the pack answered "not there" before the game tried them (fs_cache.h).
			local answered = math.floor(tonumber(probes.openAnswered) or 0)
			if answered > 0 then h.openAnswered = answered end
			-- Shaders the game made in this frame, and how many of them it had not made before (shader_count.h).
			local made = math.floor(tonumber(probes.shadersMade) or 0)
			-- And how many were drawn with for the first time: that is when the driver compiles one.
			local drawn = math.max(0, math.floor(tonumber(probes.shadersDrawn) or 0))
			if made > 0 or drawn > 0 then
				h.shaders = { made = math.max(0, made), new = math.max(0, math.floor(tonumber(probes.shadersNew) or 0)), drawn = drawn,
					warmed = math.max(0, math.floor(tonumber(probes.shadersWarmed) or 0)) }
			end
		end
		if type(probes) == "table" and (tonumber(probes.calls) or 0) > 0 then
			h.probes = { calls = math.floor(tonumber(probes.calls) or 0), missed = math.floor(tonumber(probes.missed) or 0),
				answered = math.floor(tonumber(probes.answered) or 0), ms = tonumber(probes.ms) or 0 }
		end
		-- What it read: how many reads and seeks, how much, and the time in Windows.
		if type(probes) == "table" and (tonumber(probes.reads) or 0) > 0 then
			h.io = { reads = math.floor(tonumber(probes.reads) or 0), bytes = math.floor(tonumber(probes.bytes) or 0),
				readMs = tonumber(probes.readMs) or 0, seeks = math.floor(tonumber(probes.seeks) or 0), seekMs = tonumber(probes.seekMs) or 0,
				sizeAsks = math.floor(tonumber(probes.sizeAsks) or 0), sizeAskMs = tonumber(probes.sizeAskMs) or 0 }
		end
		s.hitches[#s.hitches + 1] = h
		if #s.hitches > M.KEEP_HITCHES then table.remove(s.hitches, 1) end
	else
		-- The recent average follows ordinary frames only: a hitch doesn't make
		-- the next one look normal.
		s.avg = s.avg and (s.avg + (ms - s.avg) * 0.05) or ms
	end
	return hitch
end

-- The frame time below which `fraction` of the frames fall (0.5: the median).
function M.percentile(s, fraction)
	if s.frames == 0 then return 0 end
	local want, seen = s.frames * fraction, 0
	for i = 1, M.BINS do
		seen = seen + s.bins[i]
		if seen >= want then return (i - 0.5) * M.BIN_MS end
	end
	return s.over > 0 and s.overMs / s.over or M.BINS * M.BIN_MS
end

-- The average frame rate of the slowest `fraction` of frames (0.01: the 1% low).
function M.low(s, fraction)
	if s.frames == 0 then return 0 end
	local want = math.max(1, math.floor(s.frames * fraction + 0.5))
	local taken, ms = math.min(want, s.over), 0
	if taken > 0 then ms = s.overMs / s.over * taken end
	for i = M.BINS, 1, -1 do
		if taken >= want then break end
		local n = math.min(s.bins[i], want - taken)
		taken, ms = taken + n, ms + n * (i - 0.5) * M.BIN_MS
	end
	if ms <= 0 then return 0 end
	return taken * 1000 / ms
end

local function round(v, places)
	local m = 10 ^ (places or 0)
	return math.floor(v * m + 0.5) / m
end

-- What a session came to.
function M.summary(s)
	local seconds = s.ms / 1000
	return {
		frames = s.frames,
		seconds = round(seconds, 0),
		fps = s.ms > 0 and round(s.frames * 1000 / s.ms, 1) or 0,
		median = round(M.percentile(s, 0.5), 1),
		p99 = round(M.percentile(s, 0.99), 1),
		low1 = round(M.low(s, 0.01), 1),
		low01 = round(M.low(s, 0.001), 1),
		hitches = s.hitchCount,
		perMinute = seconds > 0 and round(s.hitchCount * 60 / seconds, 1) or 0,
		worst = round(s.worst, 0),
	}
end

-- One line of a summary.
function M.line(sum)
	return string.format("%d fps average, 1%% low %d fps, 0.1%% low %d fps, median frame %.1f ms, 99%% under %.1f ms, "
		.. "%d hitches (%.1f a minute), worst %d ms, over %d:%02d",
		math.floor(sum.fps + 0.5), math.floor(sum.low1 + 0.5), math.floor(sum.low01 + 0.5), sum.median, sum.p99,
		sum.hitches, sum.perMinute, sum.worst, math.floor(sum.seconds / 60), sum.seconds % 60)
end

-- One line of a hitch: when, how long, and what was opened.
-- What a hitch's time went on, as the sampler saw it: "lua 62%, materials 30%".
function M.workLine(w)
	if type(w) ~= "table" or #w.kinds == 0 then return nil end
	local parts = {}
	for i, k in ipairs(w.kinds) do parts[i] = string.format("%s %d%%", k.name, math.floor(k.share * 100 + 0.5)) end
	local text = table.concat(parts, ", ")
	if w.through then text = text .. string.format("; %d%% through the pack's hooks", math.floor(w.through * 100 + 0.5)) end
	return text
end

-- Where the thread itself was running, by module: "ntdll.dll 31%, tier0.dll 12%".
function M.runningLine(w)
	if type(w) ~= "table" or type(w.running) ~= "table" or #w.running == 0 then return nil end
	local parts = {}
	for i, k in ipairs(w.running) do parts[i] = string.format("%s %d%%", k.name, math.floor(k.share * 100 + 0.5)) end
	return table.concat(parts, ", ")
end

-- What the other threads were running: "shaderapidx9.dll 61%, nvd3dumx.dll 22%",
-- "nothing" when they were looked at and none had run.
function M.othersLine(w)
	if type(w) ~= "table" or type(w.others) ~= "table" then return nil end
	if #w.others == 0 then return "nothing" end
	local parts = {}
	for i, k in ipairs(w.others) do parts[i] = string.format("%s %d%%", k.name, math.floor(k.share * 100 + 0.5)) end
	return table.concat(parts, ", ")
end

-- Which of Windows' calls a hitch sat in: "NtReadFile 40%, NtQueryAttributesFile 12%".
function M.leafLine(w)
	if type(w) ~= "table" or type(w.leaves) ~= "table" or #w.leaves == 0 then return nil end
	local parts = {}
	for i, k in ipairs(w.leaves) do parts[i] = string.format("%s %d%%", k.name, math.floor(k.share * 100 + 0.5)) end
	return table.concat(parts, ", ")
end

function M.hitchLine(h)
	local text = string.format("%d:%02d  %d ms", math.floor(h.at / 60), math.floor(h.at % 60), math.floor(h.ms + 0.5))
	local doing = M.workLine(h.work)
	if doing then text = text .. "  [" .. doing .. "]" end
	local p = h.probes
	if p then
		text = text .. string.format("  %d file check%s (%d not there, %d answered by the pack), %.0f ms in Windows",
			p.calls, p.calls == 1 and "" or "s", p.missed, p.answered, p.ms)
	end
	if h.openAnswered then text = text .. string.format("  %d opens answered \"not there\" before they were tried", h.openAnswered) end
	if h.shaders then
		text = text .. string.format("  %d shader%s made (%d new), %d drawn with for the first time", h.shaders.made, h.shaders.made == 1 and "" or "s",
			h.shaders.new, h.shaders.drawn or 0)
		if (h.shaders.warmed or 0) > 0 then text = text .. string.format(" (%d warmed before)", h.shaders.warmed) end
	end
	if h.otherChecks then text = text .. string.format("  %d file checks on other threads", h.otherChecks) end
	local io = h.io
	if io then
		text = text .. string.format("  %d reads (%.1f MB, %.0f ms), %d seeks (%.0f ms)", io.reads, io.bytes / 1048576, io.readMs, io.seeks, io.seekMs)
		if io.sizeAsks > 0 then text = text .. string.format(", %d disk-size asks (%.0f ms)", io.sizeAsks, io.sizeAskMs) end
	end
	if h.opened == nil then return text end
	if h.opened == 0 then return text .. "  no file opened" end
	text = text .. string.format("  %d file%s opened, %.0f ms in all", h.opened, h.opened == 1 and "" or "s", h.openMs or 0)
	if #h.files == 0 then return text end
	local parts = {}
	for i, f in ipairs(h.files) do parts[i] = string.format("%s (%.0f ms)", f.name, f.ms) end
	return text .. ": " .. table.concat(parts, ", ")
end

-- hitches.txt: a session's sampled hitches as text, for reading after play.
-- A head line, then per hitch its line and the code sites seen most. `before`:
-- the file as it was; the newest sessions that fit DUMP_BYTES are kept.
function M.dump(s, at, server, pack, before)
	local lines = {}
	for _, h in ipairs(s.hitches or {}) do
		if h.work then
			lines[#lines + 1] = "  " .. M.hitchLine(h) .. string.format("  (%d samples)", h.work.samples)
			local inside = M.leafLine(h.work)
			if inside then lines[#lines + 1] = "      in Windows: " .. inside end
			local running = M.runningLine(h.work)
			if running then lines[#lines + 1] = "      running in: " .. running end
			local others = M.othersLine(h.work)
			if others then lines[#lines + 1] = "      other threads: " .. others end
			for _, spot in ipairs(h.work.spots or {}) do
				lines[#lines + 1] = string.format("      at %3d%%  %s", math.floor(spot.share * 100 + 0.5), spot.where)
			end
			for _, site in ipairs(h.work.sites) do
				lines[#lines + 1] = string.format("      %3d%%  %s", math.floor(site.share * 100 + 0.5), site.where)
			end
		end
	end
	before = type(before) == "string" and before or ""
	if #lines == 0 then return before end
	local head = string.format("session at=%d server=%s pack=%s hitches=%d", math.floor(tonumber(at) or 0),
		(string.gsub(tostring(server or ""), "[^%w%.:]", "")), (string.gsub(tostring(pack or ""), "[^%w%.%-]", "")), s.hitchCount or #lines)
	local text = head .. "\n" .. table.concat(lines, "\n") .. "\n" .. before
	if #text > M.DUMP_BYTES then
		-- Whole sessions only: cut at the last head line that still fits.
		local cut = M.DUMP_BYTES
		local keep = 0
		for pos in string.gmatch(text, "()session at=") do
			if pos > 1 and pos <= cut then keep = pos end
		end
		text = keep > 1 and string.sub(text, 1, keep - 1) or string.sub(text, 1, cut)
	end
	return text
end

-- --- The sessions kept (frames.txt) -----------------------------------------------
-- One line per session, the newest last: "key=value" pairs separated by spaces.
-- at: when it ended (unix time). server: its address. pack: the pack's version.
-- mcore: multicore rendering was on (0/1).

local FIELDS = { "at", "seconds", "frames", "fps", "low1", "low01", "median", "p99", "hitches", "worst", "mcore" }

local function word(v) return (string.gsub(tostring(v or ""), "[^%w%.:_/%-]", "")) end

function M.encodeSessions(list)
	local lines = {}
	for i = math.max(1, #list - M.KEEP_SESSIONS + 1), #list do
		local e, parts = list[i], {}
		for _, k in ipairs(FIELDS) do parts[#parts + 1] = k .. "=" .. string.format("%.10g", tonumber(e[k]) or 0) end
		parts[#parts + 1] = "server=" .. string.sub(word(e.server), 1, 48)
		parts[#parts + 1] = "pack=" .. string.sub(word(e.pack), 1, 24)
		lines[#lines + 1] = table.concat(parts, " ")
	end
	return #lines > 0 and table.concat(lines, "\n") .. "\n" or ""
end

function M.decodeSessions(text)
	local list = {}
	for line in string.gmatch((type(text) == "string" and text or "") .. "\n", "([^\n]*)\n") do
		local e, any = {}, false
		for k, v in string.gmatch(line, "([%w_]+)=(%S*)") do
			if k == "server" or k == "pack" then e[k] = word(v) else e[k] = tonumber(v) or 0 end
			any = true
		end
		if any and (e.frames or 0) > 0 then
			for _, k in ipairs(FIELDS) do e[k] = e[k] or 0 end
			e.server, e.pack = e.server or "", e.pack or ""
			list[#list + 1] = e
		end
	end
	while #list > M.KEEP_SESSIONS do table.remove(list, 1) end
	return list
end

-- A finished session as it's kept, or nil when it was too short to mean anything.
function M.session(s, at, server, pack, mcore)
	local sum = M.summary(s)
	if sum.seconds < M.MIN_SECONDS then return nil end
	return {
		at = math.floor(tonumber(at) or 0), seconds = sum.seconds, frames = sum.frames, fps = sum.fps, low1 = sum.low1,
		low01 = sum.low01, median = sum.median, p99 = sum.p99, hitches = sum.hitches, worst = sum.worst,
		mcore = mcore and 1 or 0, server = word(server), pack = word(pack),
	}
end

-- One line of a kept session.
function M.sessionLine(e)
	return string.format("%s  %d fps average, 1%% low %d, %d hitches, worst %d ms, %d min, multicore %s, pack %s",
		e.server ~= "" and e.server or "?", math.floor(e.fps + 0.5), math.floor(e.low1 + 0.5), e.hitches, e.worst,
		math.floor(e.seconds / 60 + 0.5), e.mcore == 1 and "on" or "off", e.pack ~= "" and e.pack or "?")
end

return M
