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

## What only Meowy Network's servers can do

The Lua functions in [DEVELOPERS.md](DEVELOPERS.md) (`meowy.DiscordSetActivity`, `meowy.Notify`,
`meowy.ExpectRestart` and the rest) answer `false, "only works on Meowy Network servers"` anywhere
else. They change what the player's PC does outside the game (notifications, Discord, an automatic
rejoin), so they stay closed until there is a way for a player to grant them per server. The content
list above is different: all it can make a PC do is download Workshop items that a join would
download anyway, after the player agreed.

## Questions and problems

Open an issue on [the repository](https://github.com/MeowyNetwork/meowy-client-module/issues) with
what `meowy_content_status` printed and your server's address.
