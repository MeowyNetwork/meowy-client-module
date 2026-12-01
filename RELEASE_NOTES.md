**Coming in the next release:**

- **Measure your own frame rate.** `meowy_bench 60` in the console measures a minute of play (average, 1% and 0.1% lows, hitches) and saves one line to `bench.txt` in the pack's folder, with your processor and graphics card. Handy for comparing a setting, such as the Vulkan renderer, on your own PC: docs/DXVK_TESTING.md explains how.
- **Less stutter when new things appear, now on by default.** The two Performance switches "Skip checks for files that aren't there" and "Faster model loading" are on for everyone. On our server, the freeze from 80 new models appearing at once was about 1.0 to 1.7 seconds with them off and 0.6 to 0.8 with them on (two fresh starts each). Either can still be turned off under Performance.

- **Vulkan renderer (to try).** A new switch under Performance, off by default, 64-bit Garry's Mod only: the game draws through Vulkan with DXVK 3.1.1 instead of Direct3D 9. On our server, on the PC we tested, it averaged 269 fps instead of 214 in a 10-minute run, with better 1% and 0.1% lows and no frame over 50 ms; in singleplayer the same PC was slower with it, so try it on yours. Needs a graphics driver with Vulkan 1.3, and takes effect the next time the game starts. If the game closes unexpectedly twice in a row with it on, even before the main menu appears, the pack turns it off and tells you. Turning it off, or uninstalling the pack, removes its files; your own d3d9.dll (ReShade, say) or dxvk.conf is never touched.

- **A join stuck on Steam says so.** If Steam stops sending a server's Workshop item for a minute while you join, the loading screen names the item and says that restarting Steam usually fixes it, instead of just sitting there.
- **Damaged Workshop files are found before you join.** When the pack gets a server ready at the menu, it checks that the server's installed Workshop files are whole. A damaged copy the game unpacked is removed so the join unpacks it again; a damaged file in Steam's own folder is named on the server's row and in the console, with the folder to delete.

- **No more "still starting up" dead end.** A server that just restarted turns joins away for a moment while it gets ready. The pack now tries again by itself every few seconds (up to 8 times) instead of leaving you at the error.
- **Clearing the game cache keeps your unpacked Workshop items.** They were being unpacked again on the next join, which took several seconds. The cache's other files still go.
- **When Steam keeps failing a download.** If "Get ready" fails for the same server twice in a row, the row now says to restart Steam first. A Steam with a stale copy of the game's Workshop info fails the same items every time, and a restart fixes it.

- **Workshop items checked faster when you join.** The game checks a server's installed Workshop items several per frame instead of one: about 0.7 s off the join on our server, more on servers with many items (64-bit; meowy_fast_workshop 0 turns it off).
- **Faster rejoins.** The small graphics buffers a map makes for its props are kept when you leave and given back when you join again, instead of being made from scratch each time (meowy_vb_recycle 0 turns it off).
- **The PC doctor knows about GModPatchTool.** Its report now says whether the game's built-in web browser is the stock one or GModPatchTool's replacement, with the Chromium version.
- **Free up disk space.** The PC doctor's storage list now has buttons to clear the game cache, server downloads and old crash dumps. Two clicks, never while you're on a server, and the game fetches what it needs again.
- **See how busy a server gets.** A server's details in Find servers now chart its players over the last two days, hour by hour, and say when it's busiest.
- **Search your settings.** Meowy settings has a search box: type "discord" or "loading" and see every setting about it, whichever tab it lives on.
- **Take your settings with you.** Copy all pack settings as text and paste them back on another PC or after a reinstall.
- **Put your settings and binds back with a click.** The copies the pack keeps of your game settings are now listed in Meowy settings, each with a Put back button. Until now that needed a console command.
- **Older settings copies last longer.** Besides the ten newest copies of your game settings, the pack now keeps one from each of the last 14 days it has, so a busy day can't push out last week's copy.
- **Video presets.** A new Video tab in Meowy settings: Performance, Balanced and Quality. It shows exactly what a preset would change on your PC before you apply it, and keeps a copy of your settings so one click puts them back.
- **See what every key does.** A new Binds tab lists your key and mouse binds in plain words, and the settings search finds them too: type "voice" to see which keys talk.
- **Forget this server.** A link in a server's details removes what the pack remembers about that server on your PC, and tells you what it was.
- **Bigger console text.** The Meowy console's text size is now a setting: Small, Normal, Large or Larger.
- **For server owners.** A guide (docs/SERVERS.md) and a one-file addon (sdk/meowy_content) that lets any server have its Workshop content ready before players with the pack join.
- **Back after a restart, on any server.** A server that says it's about to restart (other servers can now, not only Meowy Network) gets you back by itself once it's up, if you left Stay connected on.
- **Servers ask, you decide.** Other servers can now ask to use your Discord status, notifications or Steam timeline. You answer on the Escape menu's server card, per server, and Meowy settings, Privacy, lists and undoes your answers or stops servers asking. Nothing is allowed until you say so.
- **What a hitch was doing.** A new switch under Performance (off by default) has the pack look at what the game was busy with during each long frame: scripts, files, models, materials, the graphics driver or waiting. meowy_frames_status shows it.
- **Less stutter when new things appear (to try).** A new switch under Performance, off by default: while you play, the pack answers the game's checks for files that aren't there from each folder's list of files instead of asking Windows thousands of times.
- **Faster file checks.** When the game looks for one file in many folders that don't exist, the pack now asks Windows once for the whole group instead of once per folder.
- **The stutter switch does more.** With it on, the pack also answers for files missing from the game's `download` folder while you play, and notices at once when a download adds one. It also notices files other programs add to the game's folders while you play (a new Lua file saved from an editor, say). In our test a freeze from loading 18 new models went from about 2 seconds with the switch off to about 0.5 with it on.
- **Faster model loading (to try).** A new switch under Performance, off by default: the game writes a line to its own database every time a model loads, and with this on each of those writes is one small write instead of several. In our test 300 new models loaded in about 0.6 seconds instead of 1.0 to 1.3. It takes effect the next time the game starts; turning it off puts the database back.
- **Prepare shaders before you join (to try).** A new switch under Performance, off by default: the pack remembers the shaders your graphics driver had to compile while you played, and has it compile them again at the main menu the next time the game starts. In our test this removed the 0.2 to 0.4 second freeze that follows new things appearing. The menu runs slower for a second or two after the game starts.
- **Faster Lua start on joins.** The server's start-up Lua runs with a longer garbage collector pause and higher JIT thresholds, put back once you're in game: about 2 s off a join on our server (meowy_join_lua_tune 0 turns it off).
- **A faster map check.** The map check every join does reads its file 1 MB at a time instead of 1 KB: about 0.4 s off every join on our server (meowy_read_ahead 0 turns it off).
- **First joins after starting the game are faster.** Getting a server ready at the menu now opens all its files first, several at a time, so your antivirus checks them before the join instead of during it.
- **Where a join's time goes.** With "Find out what each hitch was doing" on, each join is profiled stage by stage into join_profile.txt.
- **Hitch reports say where the time really went.** Each sampled hitch now lists where the game was actually running, not only what was on its stack. When the game was waiting on another thread, it says what that thread was busy with.
- **For developers:** `meowy_shader_count 1` counts the shaders the game makes and the ones it draws with, and each sampled hitch says how many of each.
- **Fixed:** holding Shift in another program while Garry's Mod started in the background could start the pack in safe mode.
- **Fixed:** the frame recorder ignored freezes longer than 2 seconds, so the worst ones were never counted.

**New in 1.10.0:** Find servers grows up, and the pack looks after more of your PC.

- **Hide servers, and save your filters.** In Find servers, **Hide this server** keeps a server out of the Internet list for good (Favourites and History still show it, and "Hidden servers" in the side column brings them back to unhide one). **Save these filters** keeps your filters and regions under a name, so "Evening RP" or "Low ping only" is one click.
- **See a server's settings before you join.** A server's details in Find servers now say whether your own scripts, cheats, noclip and god mode are allowed, whether players can hurt each other and the prop limit, with the full list of settings the server shows one click away.
- **How much Workshop content a server uses.** For a server you've joined before (or one that publishes its list), the details show the number of Workshop items, their size, and how much of it you still have to download.
- **See which friends are where.** In Find servers, a server one of your Steam friends is playing on shows their name on its row ("Dee", or "Dee +2" for more), and its details list them. The home screen's "Friends are playing on" rows name them too, so joining a friend is one click. Read from Steam on your PC; nothing is sent anywhere.
- **Discord status on other servers, if you want it.** A new switch in Meowy settings (off by default) shows the server you're on in your Discord status: its name, map, player count and how long you've been there. It never shows an address or a Join button, and it's cleared the moment you leave.
- **Where your disk space went.** The PC doctor now lists what Garry's Mod's folders take: Workshop content, the game's cache, server downloads, addons, crash dumps, with the free space on the drive. It only measures; nothing is deleted.
- **Cleaner Steam recordings.** If you use Steam's game recording, the timeline now shows the main menu, joins and playing as separate parts on every server, not only on Meowy Network.
- **Find servers by keyboard.** Arrow keys, Page Up and Down, Home, End, Enter and Esc now work in Find servers without clicking the search box first, and the gamemode tiles can be walked with the arrows.
- **Colour-blind-safe colours.** A new switch in Meowy settings swaps green and red for blue and orange in Find servers. Maps you don't have now carry a small arrow as well as a colour.

**New in 1.9.1:** crashes explained, and a join that never looks frozen.

- **A live status strip on servers with their own loading page.** Their page freezes for most of a join and Windows calls the game "Not Responding", which looks like a crash. A small strip at the top of the window now keeps moving: the stage, the time so far (and the time left on a server you've joined before), and that "Not Responding" is normal there. The server's page stays as it is and clicks go through the strip. Meowy settings, General, turns it off.
- **What happened?** After Garry's Mod closes unexpectedly, the pack reads the game's own crash report on your PC and says in plain words what kind of crash it was, what most likely caused it (a graphics driver, an overlay, the game's browser, a binary module, running out of memory on the 32-bit game, or the pack itself) and what to try first. **Copy report** gives a short text to paste when you ask for help, with no file paths. It's on the rejoin card, in the PC doctor, and under `meowy_crash_status`. Nothing is sent.
- **PC doctor: launch options that undo your settings.** It now says when `-dxlevel` or `-autoconfig` is still set; each one resets your video settings at every start.
- **A switch for the game's sound in the background.** Garry's Mod goes silent when you alt-tab. Meowy settings, General, now has a switch for that (the game's own `snd_mute_losefocus`), so you can keep hearing voice chat or a round starting.
- **A join's progress on the taskbar.** The game's taskbar button fills while a join loads, so you can alt-tab away and see when you're nearly in.
- **Waiting for a slot goes on when you leave Find servers.** "Join when a slot opens" on a full server used to stop the moment you closed Find servers or picked another list. Now the pack keeps asking that server every few seconds from the main menu, shows a banner with Cancel, and joins the moment there's room. It stops when you join anything else, cancel, or 45 minutes pass.

**New in 1.9.0:** the join speed-ups look after themselves.

- **One list of what the pack changes in the game, and what each is doing.** `meowy_hooks_status` in the console lists every join speed-up: on, turned off by you, switched off by Meowy Network, or not running because it doesn't recognise this version of Garry's Mod, with the reason. Until now each had its own command.
- **A speed-up that isn't running says so in Meowy settings.** After a Garry's Mod update, a speed-up that no longer recognises the game steps aside and the game does that part its own way. Performance now shows that on the switch and on the tab, instead of one line in the console.
- **Joins that keep crashing turn the speed-ups off.** If Garry's Mod closes with a crash report twice in a row while joining a server, the speed-ups that were on are turned off and you're told. If a join crashes without them too, they weren't the cause and come back. A new version of the pack or of the game starts this over, and each switch in Meowy settings turns its speed-up back on.
- **You can tell Meowy Network when a speed-up stops working. Off unless you turn it on.** The welcome window asks new installs, and Meowy settings, Privacy, has the switch (`meowy_hook_reports`). On, the pack sends at most once a day its version, the build of Garry's Mod and what each speed-up is doing, with the reason when one isn't running. No SteamID, no install id, nothing about your PC or your servers.
- **A broken speed-up can be parked for one game version only.** Meowy Network's signed kill switch could turn a feature off for everyone. Now it can turn one off just for the build of Garry's Mod it breaks on (`off_build`), and everyone else keeps it.
- **The pack measures how smoothly the game runs.** While you play, it times every frame, on any server. `meowy_frames_status` in the console shows the average frame rate, the 1% low, and each hitch with the files the game opened during it. Your last 10 sessions are kept on this PC so you can compare, for example with multicore rendering on and off. Nothing is sent. Meowy settings, Performance, turns it off.

**New in 1.8.1:** the pack treats Meowy Network like any other server.

- **Nothing of Meowy Network is fetched until you've joined it.** Its Workshop content and its loading page were prepared at the main menu on every install. Now that starts after your first join there.
- **The separate `data` folder per server is opt-in.** New installs get Garry's Mod's own behaviour, so PAC3 outfits, dupes and addon settings follow you onto servers. `meowy_data_sandbox 1` turns the separation on; an install that already had it keeps it.
- **Meowy Network gets no pass in the server list.** The pack no longer skips its own server when it tags servers or takes part in reports.
- **"Is it safe?"** A new page, [docs/TRUST.md](https://github.com/MeowyNetwork/meowy-client-module/blob/main/docs/TRUST.md), lists every change the pack makes to the game, what that means for VAC, who can update it, and how to check the files.
- **Staying connected works on every server.** After a real drop (the server went silent), the pack rejoins the server you were on, wherever that was. Never after a kick or a ban, never to an address a server names, at most 3 times an hour on a server that isn't Meowy Network, and always with Cancel. The question about it is asked of everyone again.
- **Find servers says why a server is marked.** Pick a server marked FAKE, VERIFIED, UNVERIFIED or LIST HIDDEN and its details say what the mark means, who found it and what they saw, with a link to the page on how servers are checked. Until now there was only a one-line tooltip.
- **A welcome at the first start.** One window says what the pack does and asks the two things that are yours to decide: whether it reports who was really on the servers you play on, and whether each server gets its own data folder. Installs that had the pack before see it once too.
- **Meowy Network's row on the home screen can be taken off.** Meowy settings, General: **Meowy Network on the home screen**. Off, it isn't shown and isn't asked for its player count.
- **Every setting has a switch.** Meowy settings gains **Privacy** (what the pack sends, the data folder per server, parties, updates) and **Performance** (each join speed-up, with what it changes). Until now 19 of them could only be typed into the console.

**New in 1.8.0:** multicore rendering on by default, lighter joins, and crash fixes. **Run the 1.8.0 installer once**, even if the pack already updated itself in the game: the in-game update doesn't replace the Meowy Launcher, which changed too.

- **Multicore rendering on by default.** The pack turns on Garry's Mod's multicore rendering at every start, on every server and at the main menu. On Meowy Network's map a frame took 2.65 ms with it on and 5.30 ms with it off.
  - Meowy settings → **Multicore rendering** turns it off. If you set `mat_queue_mode` to 0 or 1 yourself, the pack leaves it alone.
  - If the game crashes twice in a row with it on, the pack turns it off and tells you at the main menu.
- **Lighter joins.** The pack's own work during a join moved off the game's main thread: its file checks, the pre-warm list, the server index and its downloads. Updates and policy checks wait until a join has finished.
  - A game started straight into a server (a Steam or Discord join link, the launcher's **Join**) now gets the faster join too. Until now that first join went without the fast Lua lookup, file checks, `file.Find` and fonts.
- **Crash and freeze fixes.**
  - A crash when the game unloaded the pack while one of its threads was still running.
  - The fast file checks could keep a stale answer when a file was written during a join.
  - If the pack runs out of memory during a join (32-bit, mostly), the game now carries on without the fast file checks instead of crashing.
  - Server answers that arrive in several packets are read correctly in the server list.
  - Closing the game no longer waits on Discord or on a notification.
- **Loading screen.** Fixes a loading screen that stayed invisible, and buttons that acted on an earlier join. It no longer redraws while nothing changes.
- **Launcher.** Disk work is off its window's thread, and it reuses one connection to the game.

Everything in detail: [How it works](https://github.com/MeowyNetwork/meowy-client-module/blob/main/docs/HOW-IT-WORKS.md).

**New in 1.7.2:** a Discord switch, uninstalling from Windows, and fixes. **Run the 1.7.2 installer once** to get the pack listed in Windows' installed apps: the in-game update can't add it.

- **Discord status switch.** Meowy settings → **Discord status on Meowy Network** turns it off. What Discord shows is cleared at once, and servers can't turn it back on.
- **Uninstall from Windows.** The installer adds **Meowy Client Pack** to Settings → Apps → Installed apps. Uninstall works there too, even after Garry's Mod is removed.
- **Fairer server-list reports.** Each report from another server now carries a Steam ticket, so Meowy Network counts each Steam account once, however many networks it reports from. Meowy Network asks Steam which account sent it and keeps only a scrambled form of it, for 6 hours.
- **Fixes.**
  - On installs that updated themselves, the `config.cfg` backups work again, and **Start with the game** shows the right setting in Meowy settings.
  - Putting back a `config.cfg` backup no longer leaves `meowy_restore.cfg` in the game's `cfg` folder.

**New in 1.7.1:** fixes from a full review of 1.7.0. **Run the 1.7.1 installer once**, even if the pack already updated itself in the game: the in-game update doesn't replace the Meowy Launcher from 1.7.0.

- **Safer against servers.**
  - Servers can no longer read the pack's settings, or switch off the ones that protect you: the data sandbox, updates, the settings guard, parties and the server-list reports.
  - Only crashes that happened on Meowy Network are sent to Meowy Network, never crashes on other servers.
  - You only join parties led by your Steam friends, and the party's next server isn't contacted until you follow.
  - The Meowy console no longer saves passwords you type, and a server can't blank it.
  - Putting back an old `config.cfg` works only at the main menu, after you confirm.
- **Fixes.**
  - Your own `garrysmod/data` files stay with the main menu, singleplayer and your own games, instead of being hidden on the first start. Files 1.7.0 set aside come back.
  - The settings guard asks about each server you were on. If the game closes while you're on a server, it asks at the next start.
  - The frame-rate limit the pack sets at the menu no longer sticks, and one 1.7.0 left behind is undone once.
  - "Rejoin the server?" after a crash on another server works.
  - The party countdown shows wherever the menu is, and a quick second move waits instead of being lost.
  - "Get ready" says when downloads failed, with **Try again**, and the home screen's server lists show it too.
  - The stay-connected prompt now says exactly what comes back after a drop.
- **Updates.**
  - Updates need **Start with the game**. If it's off, the launcher and the console now say so.
  - `meowy_updates 0` stops updates straight away.
  - The 32-bit and 64-bit game no longer hold each other's updates back.
  - Uninstall works after Garry's Mod is removed, and running the installer as administrator no longer leaves an administrator launcher in the tray.
  - The launcher shows the right version and puts the Workshop fonts back when you quit it.

Everything in detail: [How it works](https://github.com/MeowyNetwork/meowy-client-module/blob/main/docs/HOW-IT-WORKS.md).

**New in 1.7.0:** faster joins on every server, a new main menu and server browser, and a pack that keeps itself up to date. 1.6.0 was never released, so its changes are included here. Install this version once by hand; after that, new versions arrive on their own while "Start with the game" is on.

- **Faster joins, on any server.** Garry's Mod spends much of a join looking for files that aren't there and searching the same lists again and again. The pack cuts most of that out: in our tests, the first join to Meowy Network after starting the game went from over a minute to about 30 seconds. For servers you've played on (and Meowy Network), files and Workshop content are made ready at the main menu, before you click Join.
- **A new main menu.** A home screen with **Continue** (your last server), your friends' servers, your favourites and recent servers, and one search box for servers, maps, addons and settings. The menu is bigger on large screens, and in game the Escape menu shows the server you're on, with **Reconnect**.
- **A better server browser.** Find servers fills in within about a second and marks servers that fake their player count. It also adds a Friends tab, filters that are remembered, and **Join when a slot opens**. Servers Meowy Network has checked show **VERIFIED**.
- **Parties.** Start a party with your Steam friends. When the leader takes the party to a server, everyone follows after a short countdown, unless they click **Stay**.
- **Staying connected.** If your connection drops on Meowy Network, the pack can rejoin for you, and your job and jail time come back. It asks once whether you want this. After a crash, the next start offers to rejoin the server you were on, on any server.
- **The Meowy console.** A readable console, with search, autocomplete and an Errors tab that shows which addon is breaking.
- **Handy tools.**
  - **Settings guard:** asks before a server's changes to your settings stick.
  - Backups of your `config.cfg`.
  - **PC doctor:** finds the usual reasons the game runs slowly.
  - Sound follows your headphones when you plug them in.
  - The mouse stays inside the game window while you aim.
- **Our loading screen on other servers.** Servers without a loading page of their own get a simpler version of ours.
- **The Meowy Launcher.** The installer adds a small tray app. It starts the game a little faster, puts the pack back after a Steam update and offers to rejoin after a crash.
- **Updates and safety.**
  - The pack updates itself, only with versions Meowy Network has signed. A new version starts the next time you open the game.
  - If the game closes while a new version is starting, the pack goes back to the previous one.
  - `meowy_updates 0` turns updates off.
  - Meowy Network can switch a feature off for everyone while a bug is fixed.
- **Privacy.** Your Steam friends can see your party and that you have the pack (`meowy_party 0` turns that off). The new downloads from meowynetwork.com (the server list, updates and the kill switch) carry nothing about you; like any website, it sees your IP address, which the server list uses for rough ping estimates.

**Meowy settings**, in the main menu after Options, has switches for the menu, joins and staying connected; the rest are console settings.

**New in 1.5.2:** the pack's loading screen now shows on every join. Before, it only appeared the first time you joined after starting Garry's Mod; reconnecting or joining another server showed the game's default loading screen instead.

**New in 1.5.1:** Steam Timeline markers. If you use Steam's game recording, being arrested or released, losing a printer, finishing a contract and becoming wanted on Meowy Network now get a marker on the recording's timeline, so you can jump straight to those moments; joining one of our servers shows as loading, then playing. The markers' titles are the pack's own, at most one of each kind every 30 seconds. It uses the Steam that Garry's Mod already runs and only works on Meowy Network servers.

**New in 1.5:** three things.
- **Windows notifications while you're alt-tabbed.** When something happens to you in the city (your printer is under attack, you're wanted, staff replied to your ticket, the server restarts in 5 minutes) and the game isn't in front, Windows shows a notification, the game's taskbar button gets a badge and flashes, and clicking the notification brings the game back. The words are built into the pack, so a notification never shows names, amounts or links (it can appear on your lock screen). At most one of each kind every 10 seconds and 20 an hour; Windows' Do Not Disturb applies. The installer adds **Meowy Client Pack** to your Start menu, because Windows only shows notifications from apps listed there.
- **A separate `garrysmod/data` for every server.** Any server's Lua can read all of `garrysmod/data`, including other servers' files, whose names alone say where you've played. Now `data/` holds only the files of the server you're on; the rest wait in `%LOCALAPPDATA%\MeowyClientPack\vault`, out of reach of every server. Your existing files move to `vault\before-sandbox` the first time, and uninstalling puts them back (each server's own files go to `Documents\Meowy Client Pack backup`). `meowy_data_sandbox 0` turns it off.
- **An honest server list.** Some servers fake their player count to climb the server list. In Find Multiplayer Game the pack now checks each server's real player list and marks fakes as `[FAKE - N real]`, ranked by the real number, together with Meowy Network's own checks. On other servers you join it reports what `status` shows (other players' SteamIDs, pings and connection state, never your own row) so fakes can be spotted; the backend keeps only salted hashes, for 14 days. `meowy_serverlist_reports 0` stops the reports and `meowy_honest_serverlist 0` turns the whole check off.

Also: fixes from a security review of the pack (tighter limits on what server replies the pack reads, and a safer uninstall that never deletes your files).

**New in 1.4.1:** when you launch the game straight into the server (Steam join links), the screen you see for the first second while the loading page starts now looks just like the page, so there's no jump from a different-looking screen. The pack's own files (join times and the start-up check) moved from `garrysmod/data/meowy` to `%LOCALAPPDATA%\MeowyClientPack`: any server's Lua can read `garrysmod/data`, so other servers could tell you have the pack.

**New in 1.4:** our own loading screen. When you join a Meowy Network server, the pack shows its own screen instead of Garry's Mod's. It never freezes (Garry's Mod's own screen does for most of a join), shows each stage and a clock time for when you'll be in, and has things to do while you wait: *Where in Downtown?* (find where a photo was taken on the city map), *Rooftop run* (a cat running over the city's real rooftops that arrives when your game is ready) and *the city cat*. There's also a map of the city to explore, and Cancel works even while the game is busy. It's our web page from meowynetwork.com, shown with WebView2 (the browser built into Windows), and it appears only for joins to our servers and only in windowed or borderless mode; `meowy_loadingscreen 0` in the console turns it off. To make this possible the pack now **starts with the game**: the installer adds one line to `lua/includes/menu.lua` (removed on uninstall), and holding Shift while the game starts skips it once.

**New in 1.3:** faster joins. At the end of loading a server's Lua, Garry's Mod throws away every material and loads them all again; on Meowy Network's map that is 5-15 seconds of every join. The pack now skips that second load (the materials stay as they were loaded seconds earlier). It's an in-memory change to the game that is only active while you join a Meowy Network server, it switches itself off if Garry's Mod updates that code, and `meowy_skipmatreload 0` in the console turns it off. It also now only works on Meowy Network servers. It checks which server the game is really connected to (inside the DLL, not in Lua, so a server can't fake it). Before this, any server could have read your recent crash reports and hardware description, or changed your Discord status. Discord buttons now only accept https links.

**New in 1.2:** crash reports also say where the game crashed (the module and offset, e.g. `engine.dll+0x200660`), and the pack can describe your hardware (CPU, GPU, RAM, Windows version) so the server can see what players' machines struggle with. No serial numbers or user names are collected; the description is stored on our server with your Steam account ID so it can be matched with performance stats.

**New in 1.1:** when you join, the server receives the Lua part of any game crash reports since your last visit, so crashes caused by addons can be found and fixed. Only the "Lua Stack Traces" section is sent; nothing else from the report leaves your PC.

Download **MeowyClientPack.exe**, close Garry's Mod, run it and click **Install**.

The installer isn't code-signed yet: if Windows shows "Windows protected your PC", click **More info** → **Run anyway**.
File hashes are in `SHA256SUMS.txt`. `MeowyClientPack.exe` and the four DLLs inside the zip have a GitHub build attestation
(`gh attestation verify <file> --repo MeowyNetwork/meowy-client-module`); the zip itself and `SHA256SUMS.txt` don't.

Manual install: unzip `meowy-client-module-manual.zip` into `garrysmod/lua/bin/`.
