-- Parties' rules (roadmap MR3, docs/server-index-and-parties.md), no game:
-- tests/party_logic_test.lua. party.lua has it as `PartyLogic`.
--
-- A party is a friends-only Steam lobby (party_steam.h). Its owner, the
-- leader, moves everyone by bumping the lobby's `go` ("<seq>|<address>");
-- each member's pack then counts down FOLLOW_SECONDS with a Stay button
-- (counting only while it's on screen) before joining, and never follows more
-- than once every MIN_GAP seconds, so a party can't bounce anyone around: a
-- move sooner than that waits for the gap. Members publish where they are
-- (`at`, `atname`) so everyone sees the party's servers.
local M = {}

-- Text for the page and the cards: the English is the key, {0} {1} are filled
-- in from what follows. party.lua puts the menu's lookup in M.T (Home.T);
-- until then, and in tests, it's the English as written.
function M.fill(s, ...)
	local a = { ... }
	return (string.gsub(s, "{(%d)}", function(n) local v = a[tonumber(n) + 1]; if v ~= nil then return tostring(v) end end))
end
M.T = M.fill
local function T(...) return M.T(...) end

M.FOLLOW_SECONDS = 10
M.MIN_GAP = 30
M.MAX_MEMBERS = 8

local function validAddress(a)
	if type(a) ~= "string" or #a > 21 then return false end
	local p1, p2, p3, p4, port = a:match("^(%d+)%.(%d+)%.(%d+)%.(%d+):(%d+)$")
	if not p1 then return false end
	for _, p in ipairs({ p1, p2, p3, p4 }) do if tonumber(p) > 255 then return false end end
	port = tonumber(port)
	return port >= 1 and port <= 65535
end
M.validAddress = validAddress

local function clean(s, max)
	if type(s) ~= "string" then return "" end
	s = s:gsub("[%c]", ""):gsub("^%s+", ""):gsub("%s+$", "")
	return #s > max and s:sub(1, max) or s
end
M.clean = clean

-- "<seq>|<address>" -> seq, address; nil for anything else.
function M.parseGo(text)
	if type(text) ~= "string" or #text > 40 then return nil end
	local seq, address = text:match("^(%d+)|(.+)$")
	seq = tonumber(seq)
	if not seq or seq < 1 or seq > 1e9 or not validAddress(address) then return nil end
	return seq, address
end

-- The leader's next `go` for `address`.
function M.nextGo(current, address)
	local seq = M.parseGo(current) or 0
	return (seq + 1) .. "|" .. address
end

-- Whether a member starts following. f = { go (the lobby's text), lastSeq
-- (the last one this member saw, nil before the first look), leader (this
-- member leads), mine (the server this member is on, "" in the menu), now,
-- lastFollowAt, allowed (address -> bool: public, not blacklisted) }.
-- Returns address or nil, the seq to remember, and the earliest time the
-- join may happen: a move within MIN_GAP of the last follow isn't dropped,
-- its countdown just can't end before the gap has passed (a newer move
-- replaces it).
function M.shouldFollow(f)
	local seq, address = M.parseGo(f.go)
	if not seq then return nil, f.lastSeq end
	-- The first look at a party (just joined): what was asked before isn't for us.
	if f.lastSeq == nil then return nil, seq end
	if seq <= f.lastSeq then return nil, f.lastSeq end
	if f.leader or address == f.mine then return nil, seq end
	if f.allowed and not f.allowed(address) then return nil, seq end
	return address, seq, (f.lastFollowAt or -math.huge) + M.MIN_GAP
end

-- A countdown: { address, name, by, notBefore, shown }. It only runs while
-- it's on screen (shown: seconds it was), so nobody is moved without having
-- seen it with Stay for FOLLOW_SECONDS, and never before notBefore.
function M.newFollow(address, name, by, notBefore)
	return { address = address, name = name, by = by, notBefore = notBefore or -math.huge, shown = 0 }
end

-- Seconds left on a countdown (never below 0).
function M.left(follow, now)
	local shownLeft = M.FOLLOW_SECONDS - (follow.shown or 0)
	local gapLeft = (follow.notBefore or -math.huge) - now
	return math.max(0, math.ceil(math.max(shownLeft, gapLeft)))
end

-- Whether its time is up: shown long enough, and past notBefore.
function M.due(follow, now)
	return (follow.shown or 0) >= M.FOLLOW_SECONDS and now >= (follow.notBefore or -math.huge)
end

-- What the home screen's party card and the Escape menu's card show.
-- state = party_steam's (PartyState), friends = PartyFriends' list, follow =
-- { address, name, by, at } or nil. Everything here is text the page shows as text.
function M.model(state, follow, now, friends, notice)
	local out = { notice = clean(notice, 120) }
	if state then
		local leaderName, members = "", {}
		for i, m in ipairs(state.members or {}) do
			if i > M.MAX_MEMBERS * 2 then break end
			local lead = m.id == state.owner
			local name = clean(m.name, 32)
			if name == "" then name = T("Someone") end
			if lead then leaderName = name end
			local where = validAddress(m.at) and (clean(m.atname, 64) ~= "" and clean(m.atname, 64) or m.at) or ""
			members[#members + 1] = { n = name, w = where, me = m.id == state.self, l = lead, k = m.pack ~= nil and m.pack ~= "",
				j = validAddress(m.at) and m.id ~= state.self }
		end
		local target = validAddress(state.srv) and (clean(state.srvname, 64) ~= "" and clean(state.srvname, 64) or state.srv) or ""
		out.party = { leader = state.owner == state.self, leaderName = leaderName, members = members, target = target }
		if follow then
			out.party.follow = { by = clean(follow.by, 32), to = clean(follow.name, 64) ~= "" and clean(follow.name, 64) or follow.address,
				left = M.left(follow, now) }
		end
	end
	out.friends = {}
	for _, f in ipairs(friends or {}) do
		if #out.friends >= 8 then break end
		if f.ingmod then out.friends[#out.friends + 1] = { n = clean(f.name, 32) ~= "" and clean(f.name, 32) or T("Someone"), p = f.pack == true } end
	end
	return out
end

-- The Escape menu's party line, or nil.
function M.escapeLine(model)
	local p = model and model.party
	if not p then return nil end
	if p.follow then
		return { text = T("Following {0} to {1} in {2} s", p.follow.by, p.follow.to, p.follow.left), stay = true }
	end
	return { text = (#p.members == 1 and T("1 member") or T("{0} members", #p.members)) .. " \194\183 " .. (p.leader and T("you lead") or T("led by {0}", p.leaderName)), stay = false }
end

return M
