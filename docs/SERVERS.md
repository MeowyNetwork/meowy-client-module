# For server owners

What the Meowy Client Pack does on your server, and the one thing you can add so players with the
pack join faster. Nothing here needs an account, a key or contact with Meowy Network, and nothing
changes for players who don't have the pack.

## Have your Workshop content ready before a player joins

A first join downloads every Workshop item your server lists, one at a time, on the loading screen.
A player with the pack can have them downloaded at the main menu instead, so the join only checks
them. On Meowy's dev server a first join with about 600 MB of new content went from 58.9 s to 27.2 s
([measurements](CONTENT_PLATFORM.md#measured-dev-2026-11-07)).

The pack needs your list before the join. The `meowy_content` addon publishes it:

1. Copy [`sdk/meowy_content`](../sdk/meowy_content) into your server's `garrysmod/addons` folder.
2. Restart the server (or change the map).
3. In the server console, run `meowy_content_status`. It prints the list it published, for example
   `meowy_content = "1;ws=3791005669,3791005866,248302805" (3 items seen)`.

That is all. The addon is one Lua file, MIT licensed, and runs on the server only.

### What it does

- It records every `resource.AddWorkshop` call (each still reaches the game unchanged) and adds the
  gamemode's own Workshop item.
- Once the map has loaded it sets the convar `meowy_content` to `1;ws=<id>,<id>,...`. The convar is
  `FCVAR_NOTIFY`, so it is part of your server's public rules answer (`A2S_RULES`), which is where
  the pack reads it when a player looks at your server in the menu.
- If an addon adds items later, the list is published again two seconds after the last call.

Because the game announces a changed `FCVAR_NOTIFY` convar in chat, players who are on the server at
that moment see one line when the list changes after the map has loaded. The first publish happens
before anyone has joined.

### Items the game isn't told about

If your Lua downloads an item itself after spawn (`steamworks.DownloadUGC`), name it too:

```lua
if SERVER and MeowyContent then MeowyContent.Add("104607228") end
```

Pass big IDs as strings. `MeowyContent.Publish()` publishes at once and returns the text;
`MeowyContent.Build(ids)` returns the text for a list without publishing it.

### Limits

- 200 items and 4000 bytes. What doesn't fit is left out, in the order it was added, and downloads on
  the loading screen as it does today.
- Only decimal Workshop IDs. The pack ignores anything else in the value.
- Your server has to answer rules queries. If your host or a firewall drops `A2S_RULES`, the pack
  can't read the list (and Garry's Mod's own server browser can't show your settings either).

### What a player's pack does with it

- It downloads those Workshop items through Steam, as a join would, and nothing else. A wrong list
  only costs the player a download that the join then ignores.
- On a server the player has joined before, it does that by itself (up to 4 GB). On any other
  server it shows a **Get ready** button with the size, and downloads nothing until it's clicked.
- The player can turn it off: Meowy settings, *Update a server's Workshop items before you join*.

To check it from a client with the pack: point at your server in Find servers and look at its
details, which show a line like `36 items · 1.3 GB · 4 to download`. `meowy_prewarm_status` in the
client's console lists what was read and planned.

## What the pack does on any server, with no addon

Worth knowing when a player reports something:

- **Your public settings are shown.** A server's details in Find servers list a few settings players
  ask about (own scripts, cheats, noclip, god mode, PvP damage, prop limit), then every convar your
  server marks public. They come from the same `A2S_RULES` answer every server browser reads.
- **Setting changes are noticed.** If your server changes a player's saved settings (for example
  `cl_updaterate`, `rate` or the music volume), the pack lists them when the player leaves and offers to put them
  back. It never undoes anything while the player is on your server.
- **Reconnects after a drop.** A player who lost the connection (a timeout, not a kick or a ban) is
  reconnected by itself once your server answers again, if they left that setting on.
- **Player counts are checked.** Find servers marks a server whose player count is faked, and shows
  the real number. A server that hides its player list can't be checked: it's shown as not verified,
  which the pack states is not an accusation, and it ranks a little lower than one that could be
  checked. [HOW-IT-WORKS.md](HOW-IT-WORKS.md) says who checks and how.
- **A player's own files can be kept apart.** With *A separate data folder for every server* on, what your
  server's Lua writes to the player's `data` folder goes into a folder of its own, and your Lua
  doesn't see other servers' files.
- **Discord status.** A player can choose to show the server they're on (*Discord status on other servers*, off by default). Your server's name is shown
  as text; nothing your server sends reaches Discord.

## Tell the pack your server is about to restart

After version 1.10.0. When your server restarts on purpose, players with the pack can be brought back
by themselves once it's up again. Run this on each client shortly before the restart:

```lua
-- Client side, for example from a net message your restart script sends.
if util.IsBinaryModuleInstalled("meowy") and pcall(require, "meowy") and meowy.ExpectRestart then
	pcall(meowy.ExpectRestart, 120)   -- the server goes down within 120 s (30 to 600)
end
```

What happens then, for a player who left *Stay connected through drops* on: when the connection
ends, the pack waits until your server has really gone down, then joins again as soon as it answers.
If the server never goes down (the player was kicked, or left), nothing happens. A server other than
Meowy Network's gets at most a few automatic rejoins an hour per player. No permission from the
player is needed for this one: it only returns them to the server they were on.

## Discord status, notifications and Steam Timeline

After version 1.10.0. Three things need the player to allow them, per server. All of this is client
Lua, and every call is safe to make on a client without the pack if you guard it as below.

```lua
local ok = util.IsBinaryModuleInstalled("meowy") and pcall(require, "meowy")
if not ok or not meowy.Capabilities then return end

local caps = meowy.Capabilities()
-- { version = "1.11.0", restart = true, discord = "none", notify = "none", timeline = "none" }
if caps and caps.notify == "none" then meowy.Request({ "notify", "timeline" }) end
```

### Asking

- `meowy.Capabilities()` says what this build offers and what this player allowed **your** server:
  `"granted"`, `"denied"` (they said never: don't ask again), `"asked"` (waiting for them) or `"none"`.
  It never says anything about other servers.
- `meowy.Request({ ... })` asks. Nothing is allowed by calling it. The next time the player opens the
  Escape menu, the pack's server card says what your server asks for in the pack's own words, with
  **Allow**, **Not now** and **Never**. There is no popup while playing, your server can't word the
  question, and the pack counts one request per server per game start.
- A player can turn asking off altogether (Meowy settings, Privacy, *Servers may ask to use the pack*).
  `meowy.Request` then answers `false, "the player turned requests off"`. The same page lists what they
  allowed each server, with Forget.
- A grant belongs to your server's address and port. It lapses when it hasn't been used for 90 days.
- Everything here answers `false, "only works on a public server"` in singleplayer and on LAN, and
  `false, "the player hasn't allowed this server"` without the grant.

### Notifications (`"notify"`)

A Windows notification while the game is **not** in front, so a player who alt-tabbed knows something
happened. You pick a line by name; the words are the pack's and can't be changed:

```lua
if not system.HasFocus() then pcall(meowy.Notify, "attacked") end
```

| Name | The player reads |
|---|---|
| `attention` | Something needs your attention. |
| `attacked` | You are under attack. |
| `property_attacked` | Your property is under attack. |
| `arrested` | You were arrested. |
| `released` | You were released. |
| `died` | You died. |
| `round_start` | A new round is starting. |
| `your_turn` | It's your turn. |
| `event_start` | An event is starting. |
| `server_restart` | The server is about to restart. |
| `message` | You have a new message. |
| `staff_message` | A staff member wants to talk to you. |

The notification's title is `Garry's Mod server <your address>`: the address, not your server's name,
because a name can be anything. At most one per name every 10 seconds and 20 an hour. Answers
`false, "focused"` while the game is in front, `"unknown kind"` for any other name, `"rate limited"`.

### Steam Timeline (`"timeline"`)

A marker on the timeline of the player's Steam game recording, so they can find the moment and clip it:

```lua
pcall(meowy.TimelineEvent, "round_won")
```

Names: `arrested`, `died`, `kill`, `round_start`, `round_won`, `round_lost`, `event`, `highlight`. Each
has the pack's own title, description and icon. At most one per name every 30 seconds and 60 an hour.
Answers `false, "timeline unavailable"` when the player's Steam is too old or isn't recording-capable.

### Discord status (`"discord"`)

What the player is doing on your server, on their Discord profile, under **your own** Discord
application (create one at Discord's developer portal; its name is what Discord shows as the game):

```lua
meowy.DiscordStart("<your Discord application id>")
meowy.DiscordSetActivity({
	details = "Police Officer",        -- first line
	state = "Downtown",                -- second line
	start = os.time(),                 -- shows time elapsed
	party_size = 14, party_max = 32,
})
-- meowy.DiscordClear() removes it; leaving your server does too.
```

On a server other than Meowy Network's, only those fields are used: images, buttons and links are left
out. Updates are sent at most once every 4 seconds. If the player turned *Discord status* off in Meowy
settings, the calls still return normally and nothing is shown. While your status is up, the pack's own
*Discord status on other servers* stands back.

## What only Meowy Network's servers can do

The other Lua functions in [DEVELOPERS.md](DEVELOPERS.md) (crash reports, the hardware profile, the
game patches, the notification switch and catalogue) answer `false, "only works on Meowy Network
servers"` anywhere else and stay that way: they read the player's data or change the game itself.

## Questions and problems

Open an issue on [the repository](https://github.com/MeowyNetwork/meowy-client-module/issues) with
what `meowy_content_status` printed and your server's address.
