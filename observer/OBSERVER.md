# The Meowy Network observer

If you run a Garry's Mod server and found a player that turned out to be us, this page is for you.

## What it is

Some servers show more players in the server list than are really playing: bots made to look like
people, or accounts that join and idle around the clock. The Meowy Client Pack's server list marks
those servers, so players can see the real count before they join. Most of that comes from public
data (the server list itself, and what each server answers to standard queries). When those numbers
look suspicious, the observer, a normal Garry's Mod client on our own machine, joins the server
for about ten minutes and counts how many players show any sign of a person.

It's the same idea as a mystery shopper: it doesn't announce itself in game, because a server
that fakes its players could otherwise act differently while it's there. It isn't secret, though.
This page says who it is, so anyone who wants to can check.

## How to recognise it

| | |
|---|---|
| Address it connects from | `138.201.62.52` |
| Steam account(s) | [76561198843746147](https://steamcommunity.com/profiles/76561198843746147). Server owners: allowlist this SteamID64 to let the observer check your server (see meowynetwork.com/observer) |

## When it visits

- Only servers the public checks flagged or showed a warning sign on (a block of players
  connected for six hours or more or online around the clock, or a count pinned at full for
  hours), or that we queued by hand to check a report.
- At most once every three hours per server, for about ten minutes, plus its download time.
- A server that refuses it (a kick, a VPN or region block, a lobby-only server) isn't visited
  again for a day. A refusal about our address counts for every server on that machine, and
  so do refusals from two of its servers.

## What it does on your server

- It joins as a player and stands still. It doesn't chat, move, buy or use anything.
- On most servers it runs a small Lua script in its own game that counts, every five seconds:
  - players who moved or turned (it can only see those near it, as with any player);
  - players whose ping, score, DarkRP job or money changed, or who chatted or spoke.

  This is everything any client receives.
- If your server's anticheat stops that script, later visits run no code in your server's Lua at
  all. They run the game's `status` command, which gives the scoreboard: pings and connection times.
  They also read, from the observer's own module and only what the game already received:
  - the player positions the engine holds for players in its view;
  - the footsteps and other sounds the server sent it (the server sends footsteps to every
    player who can hear them);
  - the scoreboard data every client gets: score, deaths, team and health.
- It downloads your content like any player, with low texture quality, and skips models,
  materials and sounds unless your map needs them.

## What it keeps

Counts only. For each visit:
- how many players were there, how many it could see, and how many stood still;
- how many showed any activity: seen moving, heard walking, or whose score, deaths, team or
  health changed;
- how many kept a flat ping under 15 ms the whole visit;
- the largest group that joined within the same two minutes, and how long after the earliest
  join that group arrived;
- how many connections had a SteamID no real client can have: the same ID twice, `STEAM_ID_LAN`,
  or `STEAM_ID_PENDING` for most of the visit;
- the server's own public player count before, during and after the visit.

- how many of the public Steam profiles connected for 10 minutes or more Steam showed playing
  Garry's Mod on this server, and how many it showed playing something else.

To check that last point, the SteamIDs of players connected for 10 minutes or more go to Meowy
Network's backend once per visit. The backend asks Steam's public profile API where each
account is playing and keeps only the two counts. The IDs aren't stored or logged anywhere.
No names, chat or positions leave the observer's machine. While a visit runs, the console log,
which holds the `status` tables, stays on that machine, and it is cleared before the next visit.

A visit labels the server in one of three ways:
- **Verified** only on positive evidence. The visit must check most of the listed players and
  see at least half of them doing something. The label lasts 48 hours.
- **Checked**, with no badge, when the visit found nothing wrong but couldn't confirm the count.
- **Fake** only on clear evidence. Examples:
  - The server lists more players than are connected.
  - SteamIDs that no real client can have.
  - The public count drops while the observer is in and comes back after it leaves.
  - A block of at least 6 players, and at least 30% of those it could judge, idle on a flat ping
    that never moved.
  - Standing still for ten minutes, but only together with another sign, such as a large group
    that joined together long after the server's other players.

What the observer measures is in this repository's `observer/`; the thresholds are in Meowy
Network's website backend.

## Opting out

On [meowynetwork.com/observer](https://meowynetwork.com/observer): enter your server's address, put
the code it gives you in your server's name for a moment, and press check. Only whoever runs a
server can change its name, so that's the proof it's yours. We keep only the address and the
date. From then on the observer never visits or queues it, even by hand, and you can opt back in
the same way. One address at a time: many servers share a machine. Your server can still be
marked from public data and from reports by players who use the Client Pack.

## Source

Everything the observer runs is in this repository's `observer/` folder: the game module
(`src/`), the Lua it runs (`lua/`), the supervisor that takes visits from our backend
(`supervisor/`), and the machine it runs on (`vm/`).
