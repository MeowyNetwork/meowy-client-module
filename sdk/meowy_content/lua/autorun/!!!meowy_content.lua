--[[
	meowy_content: tell the Meowy Client Pack, before anyone joins, which
	Workshop items joining this server downloads.

	Drop the meowy_content folder into garrysmod/addons and restart the server.
	Nothing else to set up. Guide: docs/SERVERS.md in
	https://github.com/MeowyNetwork/meowy-client-module (MIT licence).

	Why
	A first join downloads every Workshop item the server lists, one at a
	time, on the loading screen. A player with the Meowy Client Pack can have
	them downloaded while still at the main menu, so the join only checks
	them. For that the pack needs the list before the join, and a server's
	public answer normally carries only the gamemode's item.

	How
	  * This file sorts first ("!!!") among lua/autorun files, so it wraps
	    resource.AddWorkshop before other addons and the gamemode call it,
	    and records each ID. Every call still reaches the engine unchanged.
	  * The gamemode's own Workshop item is added.
	  * Once the map has loaded, and again 2 s after any later call, the list
	    is published as the convar meowy_content:
	        "1;ws=<id>,<id>,..."
	    The convar is FCVAR_NOTIFY, which puts it in the server's public
	    rules answer (A2S_RULES), where the pack reads it.
	  * Players without the pack see no difference: a join asks for exactly
	    the same items as before.

	What a player's pack does with it
	It only ever downloads Workshop items through Steam, and only these
	IDs. On a server the player hasn't joined before it shows a "Get ready"
	button with the size first, and never downloads more than 4 GB for one
	server without a click.

	For server Lua
	  MeowyContent.Add(id)   an item clients need that isn't passed to
	                         resource.AddWorkshop (for example one your Lua
	                         downloads after spawn). Call it at any time.
	  MeowyContent.Publish() publish now; returns the advert.
	  MeowyContent.Build(ids) the advert text for a list of IDs.

	Console (server only): meowy_content_status prints the advert.

	Limits: 200 items and 4000 bytes (the pack reads at most 200 and 4096);
	what doesn't fit is left out, in call order, and downloads on the
	loading screen as it does today.
]]
if CLIENT then return end

MeowyContent = MeowyContent or {}
local M = MeowyContent

M.VERSION = 1
M.CVAR = "meowy_content"
M.MAX_ITEMS = 200
M.MAX_LEN = 4000

local UINT64_MAX = "18446744073709551615"

-- A Workshop ID as text: decimal, no leading zero, at most 2^64-1.
local function validId(id)
	if not string.match(id, "^[1-9]%d*$") or #id > 20 then return false end
	return #id < 20 or id <= UINT64_MAX
end

-- The advert for `ids`: "1;ws=" and the IDs in order, each once. "" for none.
function M.Build(ids)
	local out, seen, len = {}, {}, 5
	for _, id in ipairs(ids or {}) do
		id = tostring(id)
		-- A number that prints as 1.2e+09 isn't an ID; pass big IDs as strings.
		if validId(id) and not seen[id] then
			if #out >= M.MAX_ITEMS or len + #id + 1 > M.MAX_LEN then break end
			seen[id] = true
			out[#out + 1] = id
			len = len + #id + 1
		end
	end
	if #out == 0 then return "" end
	return "1;ws=" .. table.concat(out, ",")
end

-- Every ID seen, in order. Kept across a reload of this file.
M.ids = M.ids or {}

local function later()
	-- Calls after the first publish (addons that load late): once they stop.
	if M.published then timer.Create("MeowyContent.Republish", 2, 1, function() M.Publish() end) end
end

-- Wrapped once: a reload doesn't wrap the wrapper.
if not M.origAddWorkshop and resource and resource.AddWorkshop then
	M.origAddWorkshop = resource.AddWorkshop
	resource.AddWorkshop = function(id, ...)
		M.ids[#M.ids + 1] = tostring(id)
		later()
		return M.origAddWorkshop(id, ...)
	end
end

-- An item clients need that resource.AddWorkshop isn't told about.
function M.Add(id)
	M.ids[#M.ids + 1] = tostring(id)
	later()
end

-- The running gamemode's Workshop item, if it has one.
function M.GamemodeItem()
	local ok, list = pcall(engine.GetGamemodes)
	if not ok or type(list) ~= "table" then return nil end
	local active = engine.ActiveGamemode()
	for _, g in ipairs(list) do
		if g.name == active then
			local ws = tostring(g.workshopid or "")
			return ws ~= "" and ws ~= "0" and ws or nil
		end
	end
	return nil
end

local cvar = CreateConVar(M.CVAR, "", { FCVAR_NOTIFY, FCVAR_DONTRECORD },
	"Workshop items joining this server downloads, for the Meowy Client Pack to get ready before a join (set by the server).")

function M.Publish()
	local all = {}
	for _, id in ipairs(M.ids) do all[#all + 1] = id end
	all[#all + 1] = M.GamemodeItem()
	local value = M.Build(all)
	M.published = true
	-- FCVAR_NOTIFY announces a change in chat: only set it when it changed.
	if cvar:GetString() == value then return value end
	cvar:SetString(value)
	local count = value == "" and 0 or select(2, string.gsub(value, ",", ",")) + 1
	MsgN("[meowy_content] advert: ", count, " Workshop items, ", #value, " bytes")
	return value
end

-- On the next tick, so other InitPostEntity hooks have added theirs.
hook.Add("InitPostEntity", "MeowyContent.Publish", function()
	timer.Simple(0, function() M.Publish() end)
end)

concommand.Add("meowy_content_status", function(ply)
	if IsValid(ply) then return end   -- server console only
	MsgN("[meowy_content] ", M.CVAR, " = \"", cvar:GetString(), "\" (", #M.ids, " items seen)")
end, nil, "Print the content advert the Meowy Client Pack reads (server console).")
