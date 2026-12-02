# How the Meowy Client Pack works

The [README](../README.md) says what the pack does in plain words. This page has the full detail:
how each feature works inside the game, exactly what it changes, what it reads and sends, and the
console setting that turns it off. It's for players who want to check, and for reviewers.

Developers: the Lua API and build steps are in [DEVELOPERS.md](DEVELOPERS.md).

## Installing, starting and uninstalling

The installer isn't code-signed yet, so Windows may show "Windows protected your PC". Click
**More info**, then **Run anyway**. You can check the files first: every release lists SHA256
hashes in `SHA256SUMS.txt`. `MeowyClientPack.exe`, the Meowy Launcher it installs and the four DLLs
(also the ones in the manual zip, once unzipped) carry a GitHub build attestation proving they were
built from this repository by its CI (`gh attestation verify MeowyClientPack.exe --repo MeowyNetwork/meowy-client-module`).
The zip itself and `SHA256SUMS.txt` have none: check the DLLs inside the zip, or the zip's hash in
`SHA256SUMS.txt`.

**Manual install:** unzip `meowy-client-module-manual.zip` into
`steamapps/common/GarrysMod/garrysmod/lua/bin/` (create `bin` if it doesn't exist). To have it
start with the game, also add this line at the end of `garrysmod/lua/includes/menu.lua`:
`pcall(require, "meowy_boot") -- meowy-client-pack v1`. Without that line the pack never updates
itself (see *Start with the game* below).

**Uninstall:** in Windows' Settings → Apps → Installed apps (or Programs and Features), uninstall
**Meowy Client Pack**; or run the installer and click **Uninstall** (or `MeowyClientPack.exe --uninstall`). It
first puts back the `garrysmod/data` files the pack kept apart (see *A separate `garrysmod/data` for
every server* below): your own files, from before the pack and from the main menu, go back into
`garrysmod/data`, never overwriting anything there (on a name clash both are kept, and the one coming
back gets a suffix such as `name.before-pack.txt`). Each server's own files go to
`Documents\Meowy Client Pack backup\<server>`, not into `data/`, where every server could read them.
Then it removes the pack's files, its start-up line, the launcher (its exe, its sign-in start, the
`meowy://` link handler and the Start-menu entry) and `%LOCALAPPDATA%\MeowyClientPack`; a vault
that couldn't be emptied is left in place and named. If the launcher had set the Workshop font
cache aside (below), it's put back.
- **Without Garry's Mod.** If Garry's Mod is gone, Uninstall still works: the launcher and the pack's
  own files go, and the vault is kept, since its files can't go back into a `garrysmod/data` that
  isn't there. The window says so before it starts. From the command line this needs
  `MeowyClientPack.exe --uninstall --without-game`, which refuses while a Garry's Mod that Steam knows
  still has the pack (run `--uninstall` without the flag then), so a mistyped path can't leave the pack
  in the real game. With Garry's Mod there but the pack's DLLs already deleted, Uninstall is still
  offered while the launcher or the pack's folder is left.
- **By hand:** deleting the four `gmcl_meowy_*` and `gmsv_meowy_boot_*` files from that folder and the
  `meowy-client-pack` line from `lua/includes/menu.lua` leaves the vault where it is, and
  `garrysmod/data` stays a link to the main menu's folder in it (it keeps working). To undo that too:
  with the game closed, delete the `garrysmod/data` link (deleting a link never deletes what it points
  to), make an empty `data` folder, and copy `vault\menu` into it (and `vault\before-sandbox`, if 1.7.0
  left one and no later version has started with the game since).
- **From Windows' list of apps.** Since 1.7.2 the installer adds **Meowy Client Pack** to Windows'
  installed apps, for your account only (`HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\MeowyClientPack`,
  no admin rights), and keeps a copy of itself in `%LOCALAPPDATA%\MeowyClientPack\uninstall`, since the
  one you downloaded may be gone. The entry shows the version that runs: the installer writes its own,
  and from 1.7.3 the pack writes its version there at every start, so an in-game update shows too (only
  when the entry exists; the pack never adds one). Uninstall there opens that copy's window and asks at once, with
  Garry's Mod or without it, as above; cancelled, the window stays so you can pick the `garrysmod`
  folder. Only running the installer adds the entry or updates the kept copy: in-game updates don't, so
  an install that only updated itself to 1.7.2 isn't listed until you run the 1.7.2 installer once. No
  version is shown there, as in-game updates would make it out of date. A program can't
  delete itself while it runs, so once the window closes a copy of it in `%TEMP%`
  (`MeowyClientPack-uninstall.exe`, left there for Windows to clean up) removes the `uninstall`
  folder, but only if the entry is gone: an uninstall that stopped partway keeps both, to try again.
  Every uninstall removes the entry. It also deletes a `garrysmod\cfg\meowy_restore.cfg` left
  by 1.7.0 or 1.7.1 (see *`config.cfg` backups*).

**Installing again** always makes the installer's own version the one that loads: versions the updater
downloaded, their pointers and both architectures' update floors (`state\release_seq_<arch>.txt`) are
cleared, so the updater can bring the current release back. An installer started with "Run as
administrator" doesn't start the launcher (it starts at your next sign-in, or from the Start menu), so
no elevated launcher is left in the tray; with UAC off, or on the built-in Administrator account,
nothing changes. The installer also replaces a running launcher: it asks it to quit, then writes the new
one. The pack's in-game updates never replace the launcher, so a launcher is as new as the last installer
you ran.

**`MeowyClientPack.exe --reset-policy`** (game closed) forgets the kept kill-switch policy
(`state\policy.txt`, `.sig` and `.bin`), so the pack and the launcher take whatever Meowy Network
publishes now, as on a fresh install. Only use it when Meowy Network tells you to: a bad policy that's
still published comes straight back.

**Start with the game** (on by default in the installer): the installer adds that one line to
`lua/includes/menu.lua`, so the pack is loaded at the main menu instead of only once a server's
Lua starts. This is what later join speed-ups, our own loading screen, the main menu's features and
**updates** need. Off, the pack loads only when a server's Lua asks for it (Meowy Network's does), and
that copy stays as installed: only the start-up stub that line loads switches to a downloaded version.
So with it off, the launcher downloads nothing (its Updates panel says why), and a pack loaded by a
join prints once per start that it can't update itself, naming any version that's waiting. Run the
installer again with it ticked to turn it back on. If the game ever fails to start
with it, hold **Shift** while Garry's Mod starts (or add `-meowy_safe` to its launch options) and the
pack isn't loaded at start-up. If the game closes while the pack is starting, the next start skips it
once by itself. A Steam "Verify integrity of game files" or a game update removes the line; the Meowy
Launcher puts it back (below), and so does running the installer again. The installer ticks "Start
with the game" from your own choice (`startup_off.txt`), not from whether the line is there right now,
so a line Steam removed shows ticked and Install puts it back.

## The Meowy Launcher

Source in `launcher/`, design in `launcher/DESIGN.md`. The installer also installs a
small tray app to `%LOCALAPPDATA%\MeowyClientPack\launcher` and, unless you untick it, starts it when
you sign in. Its version is the pack's (both come from `src/version.h`), and it's updated only by
running a newer installer, never by the pack's in-game updates. It never touches the running game's
memory. On disk it changes two things in the game's folder: the start-up line in
`lua/includes/menu.lua` (it puts it back after Steam removed it) and, for "lazy fonts", the name of the
Workshop font cache while the game starts (below). It starts Garry's Mod only through Steam, and not
at all while it runs elevated ("Run as administrator"; UAC off and the built-in Administrator account
are fine).
- **Play** and **Join Meowy Network** in the tray (and the Start-menu shortcut, the crash card's
  Rejoin and `meowy://` links) start Garry's Mod through Steam with `-disableluarefresh` and "lazy
  fonts". Both are on by default, and "Faster start" in its window turns both off. So a game started
  from the launcher has no Lua autorefresh (which only addon makers use); start the game from Steam,
  or turn "Faster start" off, to keep it. Lazy fonts: the extracted Workshop fonts in
  `cache\workshop\resource\fonts` are renamed to `fonts.meowy-lazy` while the game starts and put back
  as soon as the pack loads; the game registers them again at the first map load anyway. They're also
  put back when the launcher quits (tray Quit, `--quit`, the installer), and by Install and Uninstall.
  A second Play while the first one's are still aside keeps them aside for its own start.
- After a Steam update or Verify it puts the start-up line back, once Steam is done and the game is closed
  (never if you turned "Start with the game" off). A repair that can't add the line (start-up off, the
  pack's files missing) is tried once per change, not again and again.
- It finds the game by its folder both as configured and as Windows resolves it, so a game folder or
  Windows profile behind a junction works.
- If the game crashes, or is ended in Task Manager, while you're on a server, a small card offers
  **Rejoin**, and the pack doesn't ask again at the next start.
- `meowy://connect/<a.b.c.d>:<port>` links join a server: Meowy Network's directly, any other public
  server after you confirm. A link can't carry a password, launch options or commands.
- Its window lists Meowy Network, your Steam favourites and recent Garry's Mod servers with live players,
  map and ping, each with **Join**, and **Find servers** searches Meowy's server index (every Garry's Mod
  server Steam lists, with fake player counts marked). Optionally ("Tell me when Meowy Network is back up") it shows a card
  when our server answers again after a restart.
- Updates: while the game is closed, the launcher downloads a new pack version from the pack's own signed
  release (the same document and checks the pack uses in the game) and sets it up for the next start; the
  start-up stub switches to it. Only with "Start with the game" on: off, it downloads nothing and its
  Updates panel says updates need it. If the game starts while it downloads, it keeps the download but
  sets nothing up and removes no older version until the game is closed again. Its window shows the
  version you run and what's ready. It also follows Meowy Network's signed policy (the kill switch),
  and when it starts it rewrites `state\policy.bin` from the kept policy if that file differs (see
  *Meowy Network's kill switch*).
- While the game runs, the launcher runs in Windows' efficiency mode (EcoQoS) and only waits for the game
  to exit; it doesn't look for processes again after the game's first minute. Its window, tray and
  game connection don't wait on file reads or the network.

## Settings

**Meowy settings** (the main menu's list, after Options, or `meowy_settings` in the console) has
switches for: Stay connected through drops, Start with the game, Get servers ready before you join
(`meowy_prewarm`), Update a server's Workshop items before you join (`meowy_prewarm_workshop`), Garry's
Mod's server list: only servers with players (`meowy_fast_serverlist`), The console key opens the Meowy
console (`meowy_console_key`), Menu text size (`meowy_menu_scale`), Continue where you left off
(`meowy_menu_continue`), Your servers on the main menu (`meowy_menu_home`), Server card in the Escape menu
(`meowy_menu_escape`), Meowy home screen (`meowy_menu`), Discord status on Meowy Network
(`meowy_discord`), the settings guard (`meowy_settings_guard`, with the servers whose changes are
always put back), and Multicore rendering (`meowy_multicore`, see *Multicore rendering on by default*).
Its other tab is the PC doctor.

**Finding a setting.** The settings window has a search box in its header. Type a word or two and the
page becomes every switch and choice from General, Privacy and Performance whose title or description
has all of them, under its tab's name, and the binds that match. Picking a tab or emptying the box
ends the search.

**Video presets.** The Video tab has three presets of the game's own graphics settings: Performance,
Balanced and Quality. Picking one only shows what it would change on this PC, in words ("Anti-aliasing:
off to 4x"); nothing happens until **Apply**. Applying first has the game save your settings and copies
them (the newest copy under Settings guard, so Put back undoes it), then sets each one through the
console and has the game save again. Only at the main menu: on a server the tab says to leave first.
The settings are anti-aliasing, texture filtering, texture detail, model detail, shadows, HDR, water
reflections, reflections on surfaces, colour correction and, for Performance only, motion blur. The
pack's own multicore setting, the frame limit and the resolution are never touched. The game may
pause for a few seconds while it reloads its materials.

**Skip checks for files that aren't there, while you play (after 1.10.0, off by default).** The
first time something new is shown, the game looks for each of its files in every search folder, and
every folder that doesn't have it costs a failed question to Windows. Most of those questions never
reach the fast file checks' hook: the filesystem asks whether a file exists (its C runtime's stat opens
the file to look) and opens files through its own calls. With `meowy_fast_file_probes 1` (Meowy
settings, Performance), the four file calls `filesystem_stdio.dll` imports from Windows (`CreateFileW`,
`CreateFileA`, `GetFileAttributesExW`, `GetFileAttributesExA`) go through the pack, by that DLL's import
table (no code is changed). A read of something that must already exist is answered from the folder's
listing first, the same listings the fast file checks keep: a name the folder doesn't have is "not
found" without asking Windows. Anything that may create or change a file drops the listings of its
folder and those above it, before and after. The folders the game writes to while you play (`data`,
`download`, `cache`, `cfg`, Steam's workshop folder) are never answered. It answers only while a server
loads or is being played. Measured on one PC in singleplayer, 160 materials first used in one frame:
7,826 file checks of which 7,774 were for files that aren't there, 381 ms in Windows, in a hitch of
1,029 ms; with it on, 7,762 answered, 10 ms in Windows, and the hitch 618 ms. A warm join of Meowy's
dev server took 15.5 s with it on and 16.6 s off (one run each). The same PC and map, 18 models first shown
in one frame: 47,350 file checks, 47,310 for files that aren't there (the same texture and shader
asked for in a dozen search folders, twice each, every one in a folder that doesn't exist), 2,301 ms
in Windows and a freeze of 3,174 ms; with it on, 45,016 answered and the frame 619 to 833 ms over
three runs. A missing folder is answered "path not found" and a missing file "file not found", as
Windows says them. The hooks are in place whether it is on or not, so the frame recorder can count:
each hitch says how many file checks it made, how many were misses, what it read (reads, megabytes,
seeks, time in Windows), and how many checks other threads made meanwhile.
`meowy_fast_file_probes_status` prints the totals and `meowy_fast_file_probes_recent` the last 96
checks with how each ended. What it can get wrong: a file another
program puts into the game's folders while you play isn't seen until the next join.

**Safe mode only from the game's own window (after 1.10.0).** Holding Shift while the game starts
skips the pack for that start. The key's state is the whole keyboard's, so Shift held in another
program while Garry's Mod started in the background (sprinting in another game) used to count; now
the game's window has to be in front.

**Freezes of a few seconds count (after 1.10.0).** The frame recorder used to treat any gap over
2 seconds as "not a frame" (a sleeping PC, a debugger), which threw away exactly the worst freezes: a
3.2 second one was measured that it had never reported. The cut-off is now 30 seconds.

**"This pack" means the pack's own code (after 1.10.0).** The sampler names who was working by the
innermost module on the stack that isn't Windows. The pack's file hooks sit between the game and
Windows, so every sample of the game's own `CreateFile` or `ReadFile` was counted as "this pack":
39% of a model frame, when the pack's own code was 11%. A pack frame further out than where the
thread was running is now a call on its way through: it counts for whoever called the hook, and the
line says how much went through ("26% through the pack's hooks").

**Where a hitch was really running (after 1.10.0).** The sampler's list of code sites comes from
return addresses found on the stack, and a stack keeps old ones: a site can show 30% and cost
nothing. Each hitch now also says where the thread itself was at each sample, by module and by the
busiest stretches of code ("running in: ntdll.dll 58%, filesystem_stdio.dll 15%", "at 18%
ntdll.dll+0x166e94 ZwCreateFile+0x14"). That count is exact. For the 18-model frame (547 ms) it says
58% inside Windows' own calls: opening files 18%, reading 12%, waiting 9%, writing 6%; the game's
file code 15%; this pack 4%.

**Missing files answered before the game tries them (after 1.10.0, with the stutter switch).** For
each search folder the game tried a missing file twice: a Windows open, then the C runtime's. With
the switch on, the pack's open hook (the one used while a join loads) now answers in game too, so
neither try happens: the same 18 models made 2,334 file checks instead of 47,350. The frame did not
get measurably shorter (547, 583 and 665 ms over three runs against 648 to 666 before): those
checks were already answered in a microsecond or two each. What is left of the misses, 2,294 of
them and about 100 ms, is all in `garrysmod\download`, a folder the pack never answered for because
downloads write to it.

**The download folder, under a change watch (after 1.10.0, with the stutter switch).** While a
server is played (never while one loads, which is when downloads land) the pack now answers for
`garrysmod\download` too. It asks Windows to watch the whole folder for any name added, removed or
renamed, and it asks that watch, with one call that doesn't wait, before every answer. A folder list
made under the watch is used only while the watch has seen nothing since; any change, a watch that
can't be kept, or a write the pack's own hooks see throws every such list away. If the folder can't
be watched it is not answered for, as before. The 18 models again: 40 file checks instead of 2,334,
opening files 2% of the frame instead of 18%, and the frame 446 and 454 ms (547 to 665 before). A
test that has one thread make a file and another ask for it the instant the first says so got the
right answer 40,000 times out of 40,000 (`fs_cache_watch_race`).

**Files a server never delivers (after 1.11.0, `meowy_skip_missing_downloads`, on by default).** A
server's download list (`resource.AddFile`) can name files its FastDL host doesn't have. The game asks
for each one on every join, the `.bz2` and then the plain file, both fail, nothing is saved, and the
next join asks again. A public server's warm join spent 14.8 of its 29 s on 152 such files. The engine
queues a listed file unless it exists and its size isn't 0 (`CDownloadManager::Queue`, engine.dll
x64 at +0x1911A0: `FileExists`, then `Size`, which opens it). So (`src/fastdl_misses.cpp`):
  - Every join that gets through its downloads, each file the loading screen said "is downloading"
    is looked for afterwards in `garrysmod\download`. Not there is one more miss for that file, kept
    per server address in the pack's folder (`fastdl_misses\<address>.txt`).
  - From two misses in a row, the next joins answer the game's check for exactly that path under
    `garrysmod\download` as there: `GetFileAttributesEx` says a one-byte file, and a read-only open
    gets a handle to a one-byte file of the pack's own (`fastdl_standin.bin`). The answers are armed
    by the engine's own "Connecting to" line (the download list is checked within that long frame,
    before the menu's Lua runs again), and switched off at "Loading the map...". In game nothing
    changes: the file is missing, as it always was. Nothing is written to the game's folders.
  - Every tenth such join, the file is asked for once more, so a server that fixes its host gets the
    file to the player again; a file that arrives is forgotten.
Measured on the dev server with three listed files its FastDL host doesn't have: about 1.3 s of
download attempts per join before, none after (`meowy_skip_missing_downloads_status` says what was
skipped and how many checks were answered).

**Every answer in game is under a change watch (after 1.10.0, with the stutter switch).** A bug
found while testing: with the switch on, a Lua file another program made in `garrysmod\lua` while
the game ran was "not found" until the switch went off. While a join loads, the pack sees every
write because the game makes them; while you play, an editor or a download makes files the pack's
hooks never see. So in game the rule above now holds for everything, not only the download folder:
an answer comes only from a folder list made under a watch that has seen nothing since. Under a
Steam library's `steamapps\common`, each folder three levels down (`GarrysMod\garrysmod\addons`,
`...\lua`, `...\materials`) is watched with everything in it, so the folders the game writes to all
the time (`data`, `cache`) disturb nothing else; the two folders above are each watched for their own
names. A list made while the join loaded is made again under the watch before it is used in game.
What can't be watched (a folder outside a Steam library, more than 64 trees) isn't answered for in
game. The download folder's watch is asked before every answer; the others at most once a
millisecond, because asking is a system call and one frame can ask 20,000 times. The 18 models with
all of this: 492 and 505 ms (446 and 454 before the fix, 1,989 ms with the switch off).

**What the other threads were doing (after 1.10.0).** A frame can be long because the game's main
thread waits for another thread. Once a frame is 50 ms old, the sampler looks at the process's other
threads every 10 ms: which have used the processor since the last look, and where each of those is
(stopped only for the one call that reads that). The list of threads is made ahead of time, between hitches. A hitch then says, for example, "other threads:
nvgpucomp64.dll 88%". That is what it says for the 0.33 to 0.40 second frame that follows a frame
in which new models first appear: the main thread waits (`WaitForMultipleObjects`, 96% of its
samples) while the graphics driver's shader compiler works. It is there with or without the pack's
test tools. The share is of the looks taken, and passes 100% when several threads are busy.

**What the graphics driver reuses (an experiment, after 1.10.0).** Could that compiling be done
earlier, while a server loads? Only if the driver reuses its work when the game later makes its own
shader from the same code. `shader_warm_experiment` (a manual tool, not part of the pack) asks a
Direct3D 9 driver directly, with 40 made-up pairs of shaders. On one PC (GeForce RTX 3070 Ti Laptop,
driver 32.0.16.2140, 64 and 32 bit):
  - Making a shader costs half a millisecond. The compile happens at its first draw: about 20 ms a
    pair, 780 to 970 ms for 40.
  - A second pair of shaders made from the same code and drawn: 10 to 22 ms for all 40. The driver
    keeps compiled shaders by their code, within one run of a program.
  - A new run of the program compiles everything again. Nothing is kept on disk for Direct3D 9 here.
  - Another render state costs nothing more. Another vertex layout costs about half a millisecond a
    pair.
  - A vertex shader first drawn with a stand-in pixel shader, and the other way round, is enough:
    the real pair then costs 8 ms for all 40. The compile is per shader, not per pair.

So a shader drawn once, with anything, is paid for until the game closes. Nothing in the pack uses
this yet.

**How many shaders the game makes (after 1.10.0, off by default).** `meowy_shader_count 1` (it takes
effect at the main menu) puts two hooks on the game's Direct3D device, on the calls that make a
vertex shader and a pixel shader. They change nothing: the call goes to Direct3D as the game made
it, and the pack hashes the shader's code on the way back, so it knows how many were made and how
many were different. To find the device, the pack makes a throwaway device of its own on a window
that is never shown, learns from it what a device's first nine calls are, and looks in
`shaderapidx9.dll`'s data for a pointer to an object that starts with those; nothing is called on an
object before it is known to be a device. On current Windows each device has its own table of calls
in its own memory, which Direct3D itself rewrites, so the two entries are replaced there; on older
Windows, where devices share `d3d9.dll`'s table, the device is pointed at a copy and the shared one
is left alone. No code bytes and no DLL data change. `meowy_shader_count_status` prints the totals,
and each hitch says how many shaders were made in it and how many of those were new.

One PC, singleplayer, gm_construct: by the time the map had been up for twenty seconds the game had
made 1,927 shaders, 832 of them different (233 vertex, 599 pixel; 1.5 MB of code), in 202 ms of its
own calls. The frame in which 18 new models first appear made 371 more, 85 of them new, and the
frame after it is the driver compiling (above). In all: 2,298 made, 917 different, 1.76 MB. The
game makes many more shaders than it draws with (every variant of a material's shader at once), and
only the ones drawn are compiled: at the 20 ms a pair the experiment above found, the 0.3 to 0.4
second frame is 15 to 20 of those 85. So warming every shader the game makes would cost about as
many seconds as there are hundreds of them, and warming only the ones drawn needs the pack to know
which those are.

**Which shaders are drawn with (after 1.10.0, with the count on).** The count also follows each
shader from the object it became to the first draw with it: the calls that set the vertex and the
pixel shader and the four that draw go through the pack as well, again changing nothing. A draw
with a shader nothing was drawn with before is its first, and that is when the driver compiles it.
Direct3D puts its own calls back into a device's table when the device's state changes kind; the
pack looks once a frame and replaces any entry that is no longer its own.

The same run: of the 832 different shaders made by the time the map was up, 48 had been drawn with
(17 vertex, 31 pixel; 59 KB of code). The frame the 18 models appear in made 371 shaders and drew
with none of them. The frame after it made none and drew with 26 for the first time, and took
364 ms: 14 ms a shader, the driver's compiler at 92% of the other threads' time. In all 917 made,
75 drawn with, 109 KB. The first draws themselves took no measurable time: the draw call returns
and the driver compiles on its own thread, and the game waits at the end of the frame. So what a
session needs warmed is a few dozen shaders and a hundred kilobytes, not the nine hundred it makes.

**Shaders prepared before you join (after 1.10.0, off by default).** With `meowy_shader_warm 1` ("Prepare
shaders before you join" under Performance; it takes effect at the main menu) the pack keeps the code
of every shader the game draws with, and each first draw as the pair of shaders it used, in
`shader_warm.bin` in its folder: when the player is back at the menu, and every two minutes in a
server. At the next start, from the main menu on and while a server loads (never in a server), it
draws each saved pair once on the game's own device, two pairs every 33 ms, so the driver compiles
them then. The draws are made inside the game's own frame, just before it ends, and write nothing:
colour writes off, depth and stencil off, an empty scissor rectangle; every state the game had is
captured before (a state block) and put back after. The menu runs slower for the second or two this
takes.

What the experiments found on the way (`shader_warm_experiment`, one NVIDIA driver):
  - A compile is per device: warming on a second device of the pack's own does nothing for the
    game's (modes 3 and 4). So it has to be the game's device.
  - A draw that writes nothing compiles in full (modes 5 and 6).
  - Textures, sampler and render states, sRGB, alpha test, fog, the vertex layout, boolean and integer
    constants, the render target's format and multisampling: none makes the driver compile again
    (modes 7 to 10).
  - Two things do. A device Reset throws every compiled shader away; the pack warms again after one.
    And a user clip plane: a shader drawn with one is compiled again. Source draws a third of its
    first draws with a clip plane on (27 of 77 here), so each first draw is kept with the clip planes
    that were on, and warmed with the same ones.

The same PC, map and 18 models, with the switch on: the 0.2 to 0.4 second frame after the models
appear is gone (two starts in a row; the start just before, recording, had it at 235 ms). Warming the
68 saved pairs (77 shaders) took the pack 120 ms of its own time at the menu. The model frame itself
(about 0.3 s: reading the models and making their shaders) is not changed by this.

**On by default, with the stutter switch (2026-12-01).** Both `meowy_fast_file_probes` and
`meowy_fast_client_db` (below) are now on unless turned off. Measured together on the dev server: 80
models the game hadn't drawn that start (HL2 lab and wasteland props), made in one frame in front of
the camera, two fresh starts each, alternating off/on/off/on: the freeze was 1,055 and 1,740 ms with
both off, 836 and 624 ms with both on. No Lua errors; `cl.db` went to WAL and back to its default
mode cleanly when the setting was turned off again.

**Faster model loading: the game's database in WAL mode (after 1.10.0, on by default since 2026-12-01).** Every time
a model loads, the game writes a row about it to the `modelinfo` table of its own client database,
`garrysmod\cl.db`, one transaction each. In SQLite's default journal mode each of those creates a
journal file, writes it, locks the database and deletes the journal again: in the hitch sampler that
was `WriteFile`, `LockFile` and `CreateFile` from inside the game's `ClientsideModel`, about a tenth
of the frame. In WAL mode a transaction is one append to `cl.db-wal`. One PC, 300 of the game's own
models loaded at once, the files already in Windows' cache, two runs each, alternating: 1,307 and
1,038 ms in the default mode, 624 and 632 ms in WAL. Eighteen models in one frame: 297 and 262 ms.

SQLite keeps WAL mode in the database file, so once switched the game opens `cl.db` that way from
then on. The game's own SQLite can't be asked from the menu (the menu has its own database, and that
SQLite has no `ATTACH`), so the pack carries SQLite 3.54.1 itself (public domain, downloaded at build
time and pinned by the SHA3-256 sqlite.org publishes; about 1.1 MB per DLL) and uses it for this one
thing, at the main menu: only when nothing has `cl.db` open (true at the menu of a fresh start; after
a game the game keeps it open, and it is done at the next start), only for a database SQLite's
`quick_check` finds whole, and only between the game's default mode and WAL. Going back, SQLite
first writes in what `cl.db-wal` still holds: the game never closes `cl.db`, so a WAL is always
left after a game. A marker file records that the pack switched it, and only then is it switched
back. `meowy_fast_client_db_status` says what mode `cl.db` is in.

**Vulkan renderer: DXVK (after 1.10.0, off by default, 64-bit Garry's Mod only).** DXVK turns the
game's Direct3D 9 calls into Vulkan. Measured on one PC (Ryzen 7 6800H, RTX 3070 Ti Laptop) on our
dev server, rp_downtown_meowy, 2026-12-01: at the spawn, four sessions alternating stock, DXVK, DXVK,
stock, about 320 against 280 fps and a 1% low of about 200 against 182; a 10-minute camera flythrough
per renderer (a fixed route through the map's doors, about 20 laps) averaged 269 fps on DXVK and 214
on Direct3D 9, 1% low 82 against 73, 0.1% low 46 against 35, and no frame over 50 ms against five
(the longest 43 ms against 102). A singleplayer bench on the same PC a month earlier had DXVK slower
(-6% to -31%), so it is a switch, not a default.

The game loads `d3d9.dll` from `gmod.exe`'s own folder before Windows' own, so the switch is a file.
The pack carries DXVK 3.1.1's x64 `d3d9.dll` (zlib licence): `dxvk-3.1.1.tar.gz` from DXVK's GitHub
release is downloaded at build time, pinned by its SHA-256, and the one DLL in it is pinned by its own
(`c126316f…`); the build packs it with Windows' LZMS compression (7.3 MB as a file, 2.6 MB inside
`gmcl_meowy_win64.dll`). Nothing is downloaded on players' PCs. Turned on at the main menu, the pack
first makes a Vulkan instance to check for a Vulkan 1.3 device (DXVK 3's minimum), unpacks the DLL,
checks it against the pinned SHA-256 again, and writes it to `GarrysMod\bin\win64\dxvk_d3d9.dll`;
then, as `d3d9.dll` beside it, a small shim of the pack's own (`src/dxvk_shim`, 140 KB, carried in
the pack DLL as built). The shim is there because nothing else of the pack runs before the game makes
its Direct3D device: the start-up stub and the pack load from `menu.lua`, after the engine is up, and
the Meowy Launcher isn't on Steam's start path. At the game's first Direct3D call (`shaderapidx9.dll`'s
`D3DPERF_SetOptions` / `Direct3DCreate9`, or `libcef.dll`'s `Direct3DCreate9Ex`) the shim reads
`dxvk_boot.txt` in the pack's folder, counts this start as one on DXVK that hasn't reached the menu
yet (written and flushed before DXVK loads), loads `dxvk_d3d9.dll`, and hands every call to it. The
pack sets the count back to zero when it reaches the main menu. After two starts in a row that never
got there (DXVK crashing the game while the device is made, a driver fault), the third start's shim
loads Windows' own `d3d9.dll` instead and notes that it did; at that start's menu the pack takes its
files out, turns the switch's guard off and tells the player, the same as below. The shim draws and
changes nothing itself. The in-game browser's helper processes are `gmod.exe` too, started from the
same folder (`--type=renderer`, `--type=utility`, ...), so they load the shim as well: a process with
Chromium's `--type=` switch never reads or writes the count and always gets Windows' `d3d9.dll`. Helpers
start and restart at any time, after the menu has reset the count, and counting them would turn the
switch off for crashes that never happened; Chromium also keeps the Direct3D it was built for, without a
Vulkan device in every helper. A start without the pack (safe mode, the stub skipping it once) never resets
the count, so two of those in a row also put the game back on Direct3D 9 until the pack runs again.
Beside them, `GarrysMod\dxvk.conf` (the folder Steam starts the game in, where DXVK looks):
`d3d9.maxFrameLatency = 1` (one frame queued, not three: less input lag) and
`dxvk.hideIntegratedGraphics = True` (a laptop with a graphics card and integrated graphics draws on
the card; it hides nothing on a PC with one GPU). Both take effect the next time the game starts:
`d3d9.dll` is loaded long before the pack. Turned off, the pack removes them; a DLL the running game
has loaded can't be deleted, so it is renamed (`d3d9.meowy-off`, `dxvk_d3d9.meowy-off`) and deleted
at the next start. Only the pack's own files are ever removed or replaced: DXVK byte for byte, the
shim by the mark it carries (so a newer pack replaces an older pack's shim), and the conf byte for
byte; a `d3d9.dll` of the player's own
(ReShade, a DXVK of their own) means the switch says so and does nothing, and a `dxvk.conf` of their
own is kept and used. 32-bit Garry's Mod has no switch: the 32-bit DLL wasn't measured, and DXVK
needs more of a 32-bit process's address space. Uninstalling the pack removes the same files
(`Installer.cs`, `RemoveDxvk`).

Besides the shim's count of starts that never reached the menu, its crash guard (`dxvk_guard.txt`
in the pack's folder) counts starts that ran on the pack's DXVK past the menu and during which
Garry's Mod's crash handler wrote a report (the same evidence as multicore
rendering's guard). Two in a row: the files are taken out (the setting stays as the player left it;
the guard's "off" is its own), the next start runs on Direct3D 9 and the player is told at the menu.
Turning the switch on again starts the guard over. Under DXVK the pack's Direct3D hooks find DXVK's
device as they do Windows' (vertex buffer recycling was measured working: 3,375 buffers recyclable in
a join). DXVK's device table is a C++ class's, in its DLL, which can't be written, so the hooks
point the device at a copy; that copy now carries the words around the COM interface too (two before,
64 past the last slot): DXVK reads type information before the table and deletes its device and
buffers through calls past the interface's slots, and with only the interface copied the game crashed
at quit from the main menu (3 of 3 tries; 0 of 5 after). Recycled vertex buffers' copied tables carry
the same window. The shader count's throwaway device is made once instead of twice (each is a whole Vulkan
device), and shader warming doesn't run: DXVK turns a shader into Vulkan's when the game makes it,
not at its first draw. A `d3d9.dll` counts as DXVK when it carries DXVK's own config names
(`DXVK_CONFIG_FILE`, `dxvk.conf`): Windows' `d3d9.dll` has neither, and DXVK has no export of its own.
`meowy_dxvk_status` says what this start runs on, which files are there and whose, and the guard's
count. DXVK writes its own log to `GarrysMod\gmod_d3d9.log`.

**Where a join's time goes (after 1.10.0, with the hitch sampler on).** While a server loads, the
game's main thread is in one long frame for seconds at a time, and the frame recorder only counts
frames in game. With *Find out what each hitch was doing* on, each join is profiled: from the start
of the join until the player is in game, the main thread is sampled every 2 ms (at most 40 s of it),
each sample filed under the loading screen's status at the time (the Workshop item lines as one).
`join_profile.txt` in the pack's folder then has, per phase, its time and what the main thread was
doing, running in, and waiting in. It also has how many loading frames each phase took (and, for
the Workshop items, the time and frames from one item's line to the next), and the main thread's
file work per phase: checks and opens (how many weren't there, time in Windows), reads (how many
were small, how many MB), the folders asked about most and the files read most. Those are counted
by the file probes' hooks on filesystem_stdio.dll and by three more on engine.dll's own imports
(CreateFileA/W and ReadFile), which only count, and only during a profiled join. Nothing is
sampled or counted when the sampler is off. The profile ends with the client Lua by file: LuaJIT's
own sampling profiler (exported by `lua_shared.dll`) runs on the client state from the first file
it opens once it's set up until you're in game, once every millisecond, and each sample notes the
file at the top of the Lua stack and whether that was Lua work (interpreted, compiled, garbage
collection, the JIT compiler) or C (a C function the file called, or the game outside Lua, which
LuaJIT charges to the next Lua to run). Per phase, per addon or gamemode, and the files with the most
Lua work. lua_shared's `CloseLuaInterface` is wrapped so the profiler always stops before the state
it samples goes. Per phase it also says how many reads were overlapped
and how many began where the file's last read ended. With the shader count on (`meowy_shader_count
1`), it also has the game's Direct3D work per phase: frames, draws, first draws with a new shader
(the driver compiling), shaders made, and the textures, cube textures, vertex and index buffers
created, each timed (CreateTexture, CreateCubeTexture, CreateVertexBuffer and CreateIndexBuffer go
through the same device hooks, counted only), plus the join's vertex buffers by how they were asked
for. On 64-bit it also lists the Steam Workshop calls the join made (ISteamUGC, by slot in its call
table, in order with their times and the thread when not the main one): the game's ISteamUGC object
is pointed at a copy of its call table whose entries note the call and jump on to Steam's own, with
every argument as it came (only that object's table pointer changes). `tests/steam_slots.py` names
the slots from `steam_api64.dll`'s flat exports. What it showed on our dev server: one batch query
for all 31 items' details (~215-240 ms, the only request that leaves the PC), then per item
`GetItemState` and `GetItemInstallInfo` twice, all under a millisecond, with the items ~27 ms apart
on the main thread: the time per item is `client.dll`'s own pacing, not Steam.

**Recycling the map's small vertex buffers (after 1.10.0, on by default: `meowy_vb_recycle 0` turns it off).**
Every join of our map makes the same 1,409 small vertex buffers in "Fully connected!" (one per static
prop; write-only, in video memory, 1.6 MB in all), ~0.25-0.3 ms each, and frees them when you leave.
With this on, such a buffer made on the game's device (`D3DUSAGE_WRITEONLY`, `D3DPOOL_DEFAULT`, no
FVF, 64 KB or less, not shared) gets its own copy of the vertex buffer call table with `Release`
replaced: when the game lets go of its last reference, the pack keeps the buffer (at most 8,192, 32
MB) instead of letting it be destroyed, and the next request for exactly that size gets it back, a
valid buffer the game fills as it would a new one. Only that object's table pointer changes, never
`d3d9.dll`'s data. Measured on the dev server: from the second join on, all 1,409 were reused and
none made, and "Fully connected!" took ~1.78 s instead of ~1.97 s. The first join after the game
starts makes them as before. Turned off, the kept buffers are released. Needs the device hooks (it
puts them in itself); `meowy_vb_recycle_status` says what it kept and reused.

**Workshop items several per frame (after 1.10.0, 64-bit, on by default: `meowy_fast_workshop 0` turns it off).**
With every item installed, a join's "Workshop items" step took ~30 ms per item (31 items: ~1-1.5 s on
our dev server; 200 items would be 5+ s). The Steam trace above showed why: `client.dll`'s Workshop
manager (`CServerAddons`) does at most one item per frame. Once the batch details request is back,
all items wait in its queue; each frame it takes one, checks it (~2.7 ms of the main thread's own
work) and stops. With this on, its per-frame method (one entry in its call table) goes through the
pack: after the game's own call, while items are waiting, nothing is pending, the items keep getting
done (at most two calls in a row may finish nothing) and less than 30 ms have passed this frame, the
method is called again. An item that needs time (a download, an update) is left to later frames as
before. The entry and the fields read are those of the `client.dll` build they were read from: on any
other build it isn't put in, and says so. Measured: "Workshop items" 364 ms instead of 1,063 ms on
average (8 pairs of joins, every time), in game ~0.5 s sooner. `meowy_fast_workshop_status` says how
many items it did early.

**Tuning the server's start-up Lua (after 1.10.0, on by default as `3`: `meowy_join_lua_tune 0` turns it off).** The
profile above showed LuaJIT spending ~530 ms compiling traces and ~290 ms collecting garbage while a
server's start-up Lua runs, most of it for code that runs once. With this on, at the client state's
first file (as for the profiler) the pack raises the state's garbage collector pause from 200 to 400
(`lua_gc`, 64-bit only: the heap may grow to ~4x what's live before a cycle) and LuaJIT's hot
thresholds (`jit.opt.start("hotloop=300", "hotexit=60")`, from 56 and 10, run in the state with its
stack left as found). Both go back to the defaults once you're in game; a state that's closed first
takes them with it. Measured on the dev server, alternating: in game after 14.8 s instead of 17.0 s
(6 pairs, with the profiler) and 14.3 s instead of 16.3 s (8 pairs, without), and "Lua Started!" 2.0
s instead of 3.5 s every time. `1` is the GC pause alone, `2` the thresholds alone.

**Reading the map check ahead (after 1.10.0, on by default: `meowy_read_ahead 0` turns it off).** On every join
the game checks the map by reading its file in 1 KB pieces: 68,638 reads of the map's 70 MB `.gma`
on our dev server, all overlapped and in order. With this on, the game's main thread's small
overlapped reads (4 KB or less) that run in order are answered from 1 MB of the same file read
ahead with one real read: the map check took 306 ms instead of 734 ms (4 joins each). An answered
read is finished the way Windows finishes a read from its cache at once (the read says done with
its byte count, and its event is set). It uses the file probes' hook on `filesystem_stdio.dll`'s
`ReadFile`, plus one on its `CloseHandle`, so a file's window is dropped when the game closes it;
without that second hook nothing is answered. At most four files are read ahead at a time (4 MB).
Big reads, reads out of order, other threads' reads and anything that fails go to Windows as
before.

**What a hitch was doing (after 1.10.0, off by default).** The frame recorder knows a frame took
300 ms and which files were opened in it, not what the rest of the time went on. With *Find out what
each hitch was doing* on (`meowy_hitch_sampler`, Meowy settings, Performance), a watchdog thread of the
pack watches the frame under way. When it is older than 16 ms, every 2 ms it pauses the game's main
thread, copies the top of its stack, and lets it go on; nothing else happens while it is paused. The
copy is then read for return addresses (every word that points just after a call in a loaded DLL),
which needs no debug information and works on both 32-bit and 64-bit. For each hitch the recorder then
has what share of it was Lua, files, models, materials, the graphics driver, sound, the interface, a
DLL it doesn't know (named), or waiting on another thread, and the code sites seen most, as DLL and
offset. `meowy_frames_status` prints them, and `hitches.txt` in the pack's folder keeps the newest
sessions. Frames on time are never sampled, so it costs nothing until a frame runs long. It is off by
default because pausing a thread from outside is what debuggers do, and anti-cheat software may object
to it; it changes nothing in the game. On one PC, in singleplayer: a Lua stall read as 98% Lua; 160
materials loaded in one frame read as 52% file reading and 27% materials, though the files' opens took
3 ms; 18 models loaded in one frame read as the main thread waiting. `meowy_frames_unfocused 1` makes
the recorder count frames while the game is in the background, for measuring by script.

**What other servers may do (after 1.10.0).** A server that isn't Meowy Network's can ask the pack
for three things: showing what you do there in your Discord status, Windows notifications while the
game is in the background, and markers in your Steam recordings. Asking allows nothing. When a server
has asked, the Escape menu's server card says so in the pack's own words, with Allow, Not now (asked
again after the next game start) and Never; there is no popup while you play, and a server gets one
request per game start. Your answer is kept per server address in `server_grants.txt` in the pack's
folder, where no server's Lua can read it, and lapses when it hasn't been used for 90 days. Meowy
settings, Privacy, lists each server you answered with Forget, and *Servers may ask to use the pack*
(`meowy_server_requests`) stops the asking altogether. What an allowed server can then do is narrow.
A notification is one of twelve lines the pack wrote ("You are under attack.", "It's your turn."),
titled with the server's address and never its name, and only while the game isn't in front. A
timeline marker is one of eight the pack wrote. A Discord status is two lines of text, the time and
the party size under that server's own Discord application, with no images, buttons or links; while
it shows, *Discord status on other servers* stands back. Each keeps the rate limits Meowy Network's
own server has. One thing needs no answer: a server may say
it's about to restart, and you're brought back when it's up again, if Stay connected is on.

**Languages (groundwork; English only so far).** The home screen's own text (its menu entries, the
search box, News, Maps, Addons, the party card, the slot banner) and all of Find servers (`browser.js`:
tabs, filters, columns, the details, status lines) go through one function, `T`, in `src/menu/shell.js`
(`window.MeowyT`; `browser.js` has a small `T` that hands over to it). The English text is the key:
`T('Find servers')`, `T('{0} days ago', days)`. Words counted with a number are looked up on their own
("player", "players"), then placed in a sentence like `{0} on {1}`. The menu tells the page the game's
language (`gmod_language`) and that language's table, and a text without a translation stays English,
so a table can be partial. When the language changes, the home is drawn again and Find servers redraws
itself (`MeowyBrowser.relang`). No table ships yet, so every language reads as English and nothing
looks different. To add one: a `STRINGS["de"] = { ["Find servers"] = "..." }` table in
`src/lua/menu_page.lua`. `meowy_menu_english 1` keeps the page in English whatever the game's language
is (no switch in Meowy settings until a translation exists).
The text the menu's Lua writes for the page uses the same table from the Lua
side: the Home card's section titles, notes and row details (`home_logic.lua`), a server's content
line and Workshop summary (`content_logic.lua`), why a server is marked (`browse_logic.lua`) and what
"Forget this server" removed. Each of those modules has `M.T` (English with the places filled, until
`menu_page.lua` puts its `pageText` there, which reads `STRINGS` in the language the page was last
told). A server's own text (names, evidence) is never a key and never has places filled. Text made in
Lua changes at its next refresh after a language change, not at once. Parties use it too
(`party.lua`, `party_logic.lua`): the card's notices ("You joined the party"), a member with no name,
the Escape menu's line, and the countdown card and banner shown in game. The pack's own
windows (Meowy settings, its prompts) get their fixed texts from the UI kit: `UI.Text`, `Label`,
`Button`, `Toggle`, `Choice` and `Details` look up what they're given (`UI.tr`, with `UI.T` put there
by `menu_page.lua`), so a setting's name and description translate with no change where the setting
is made. Texts Meowy settings builds from parts are templates through
`T` in `resilience.lua` ("{0} would change {1} settings", "Apply {0}", what a paste or a video preset
said, the Binds intro, the search's "nothing matches"). The settings search reads the texts as shown,
so it works in the language on screen. The PC doctor's findings, storage rows and clean-up lines go
through `M.T` in `doctor_logic.lua` (put there by `doctor.lua`); its report, which is copied into a
support message, stays English whatever the language. The settings guard's prompts and its
section (`settings_guard.lua`) and what a bind does in words (`bindRow(b, T)`) use it as well, which
covers every window the pack draws. Not through the table: the Meowy console, and what the console
commands print (kept English: they're pasted into support messages). Tests run the menu with a
made-up table (`world({ strings = ... })` in `tests/resilience_menu_test.lua`).

**Console text size.** Under Console on General: Small, Normal, Large or Larger (`meowy_console_text`
13, 15, 18 or 21; any whole number from 11 to 24 works in the console). It sizes the Meowy console's
text and the lines shown over the game, and takes effect the next time the console opens.

**Binds.** The Binds tab lists every key and mouse button with something bound to it, as the game
has it now, with what the usual commands do in words ("Voice chat (hold)  (+voicerecord)"). It's a
list to look things up in: the game's own Options, Keyboard still changes them. The search box in the
header finds binds as well, by key, by command or by those words, so "voice" shows which keys talk.
Nothing is changed and nothing is sent.

**Copies of your settings and binds.** Under "Settings guard" on General, the five newest copies of
`config.cfg` (one is kept per start, when it changed) are listed with the time each was
made and a **Put back** button. It asks first, copies the settings and binds you have now, and then
puts that copy back, the same as `meowy_settings_restore` in the console. Only at the main menu: on a
server it says to leave first. `meowy_settings_backups` lists every copy kept: the ten newest, and
the newest copy of each of up to 14 earlier days, so a day of many starts doesn't push out last
week's.

**Your settings as text.** At the bottom of General, **Copy all settings** puts every pack setting on
the clipboard as plain `name=value` lines under a `meowy-settings 1` header, to keep in a file or move
to another PC. **Paste settings** opens a box to paste such a copy into; **Use these settings** applies
the lines that name a setting this version has and whose value differs, and says how many changed and
how many lines it skipped. Values are checked the way the console's are (no quotes, semicolons or
control characters). The copy holds settings only: no account, no addresses of yours beyond what you
typed into a setting yourself (the settings guard's server list, if you use it).

At the first start (and once on 1.8.1 for an install that had the pack before) a welcome window says what
the pack does and shows two switches, as they are: the server-list reports and the data folder per
server. It is shown once (`welcome_1` in `repairs.txt`), whether you answer it or press Escape.

From 1.8.1 every setting has a switch there. **Privacy** holds what the pack sends and what servers can
see and do: `meowy_serverlist_reports`, `meowy_server_index`, `meowy_honest_serverlist`,
`meowy_hook_reports` (1.9.0), `meowy_updates`,
`meowy_data_sandbox` and `meowy_party`. **Performance** holds every speed-up, each with what it changes:
`meowy_fast_file_checks`, `meowy_fast_lua_lookup`, `meowy_fast_lua_find`, `meowy_fast_fonts`,
`meowy_pak_cache`, `meowy_join_boost`, `meowy_skipmatreload_anyserver` and `meowy_idle_savings`. General
has the rest: `meowy_menu_featured` (Meowy Network's own row on the home screen), `meowy_loadingscreen`, `meowy_loadingscreen_everywhere`, `meowy_mouse_confine`,
`meowy_audio_follow`, `meowy_console_badge` and `meowy_console_overlay`. The same names still work in
the console. (`meowy_skipmatreload` is
made by Meowy Network's own server Lua, so it exists once you've joined us.) To type one, Garry's Mod's
console has to be on: **Options → Keyboard → Advanced → Enable developer console**. Then the console key
(under Esc) opens the Meowy console, or the game's own with `meowy_console_key 0`.

- **Where they're kept.** The game doesn't save the main menu's settings itself, so the pack keeps them in
  `%LOCALAPPDATA%\MeowyClientPack\menu_settings.txt`, one `name=value` line each, written within a second
  of a change. Only whole lines count (the first one for a name), and no value is saved with a control
  character in it, so one value can't hide a second setting.
- **Servers can't read them.** Every pack setting is created hidden (`FCVAR_HIDDEN`): a server's Lua can't
  read its value or tell it exists (`GetConVar`, `GetConVarString` and `ConVarExists` don't see it). They
  don't show in the game's `find`, `cvarlist` or its console's completion either; the Meowy console still
  completes them, and typing a name still shows or sets it. (Like any binary module, a server's Lua can
  still ask whether the pack's DLL is installed.)
- **Servers can't change the ones that guard you.** A server's Lua can run console commands on your game
  (`RunConsoleCommand`; Garry's Mod blocks only a fixed list of names). So for `meowy_data_sandbox`,
  `meowy_updates`, `meowy_settings_guard`, `meowy_party`, `meowy_serverlist_reports`, `meowy_discord`,
  `meowy_honest_serverlist`, `meowy_server_index`, `meowy_menu`, `meowy_menu_version`,
  `meowy_multicore` and `meowy_hook_reports`, the pack keeps
  the value it approved and puts any other change back through the console, within a quarter of a
  second. Until then the setting reads as its approved value (also on the same frame), and only approved
  values are saved. The console
  says so once per setting per join. A change is approved when Meowy settings, the Meowy console or one
  of the pack's prompts makes it, or when it's made before you've joined any server in that start (your
  config files, launch options and the game's own console count then). After the first join, a change
  from anywhere else is put back, the game's console included: a server can queue commands behind a
  `disconnect`, so "typed at the main menu" can't be told apart from a server's leftovers. Use the Meowy
  console then. Only numbers are kept for these; a saved value with anything else in it starts from the
  default.
- **Meowy Network's kill switch** (below) can turn a setting off for everyone. It then reads as off,
  whatever you chose, and your own value comes back when the policy lets it.

## Feature by feature

Roughly in the order they were added. The first few (Discord status, crash reports, hardware) only work
on Meowy Network's servers.

- **Discord status.** It talks only to the Discord app on your PC, over Discord's local connection
  (`\\.\pipe\discord-ipc-N`), on its own thread so the game never waits on it. Our server sets your job,
  the player count, how long you've played and a Join button; Discord shows that to everyone who can see
  your Discord activity (people in servers you share, too), not only friends. Meowy settings →
  **Discord status on Meowy Network** (`meowy_discord 0`) turns it off: what Discord shows is cleared at
  once, and nothing the server asks for reaches Discord until it's back on (then the server's latest
  status shows again). Servers can't turn it back on (see *Settings*). Without "Start with the game" the
  pack reads the saved setting when you join. Discord's own activity setting turns it off too, for every game.
  - **On other servers: off unless you turn it on.** Meowy settings → **Discord status on other servers**
    (`meowy_discord_anywhere 1`, protected like the other one). Then, on any other public server, the
    pack itself (no server's Lua) shows the server's name, its map, the player count (asked of the
    server once a minute) and how long you've been there, through a neutral Discord application, so it
    never says "Meowy Network" on someone else's server. No address and no Join button are sent. It's
    cleared when you leave, on LAN and listen servers, and with Discord status off. It needs "Start
    with the game" (the menu sets it).
  Leaving a server (or switching it off) waits at most about a second for that thread, even when the
  Discord app hangs and stops reading: a write stuck on its pipe is cancelled, and a thread that still
  doesn't stop is left to finish on its own.
- Since 1.1 it also reads the game's own crash reports (`GarrysMod/crashes/*.txt`), so the
  server can see which addon crashed your game. Only the "Lua Stack Traces" section is read
  (at most 3 reports per join, 4 KB each, any `C:\...` paths masked). The rest of the report,
  which names your install path, never leaves your PC. Since 1.7.1 only reports of crashes that
  happened on Meowy Network are sent: at the next start the pack notes which reports were written
  while the game was on our server (`meowy_crashes.txt`, the newest 50; this needs "Start with the
  game"). Crashes on other servers, at the menu, in singleplayer or from before 1.7.1 are never sent.
  The pack lists the crash folder first, keeps only the reports noted as ours, and opens them
  newest first until it has enough, so a folder of hundreds of old reports costs nothing at a
  join, and newer crashes on other servers can't push ours out of the list.
- Since 1.2 each crash report also says where the game crashed, e.g.
  `engine.dll+0x200660 (0xC0000005)`, read from the game's own crash dump. Only the module's file
  name and the offset are used; the dump itself never leaves your PC.
- Since 1.2 it can describe your hardware: CPU and GPU model, thread count, RAM, video memory and
  Windows version. No serial numbers or user names. The server stores it with your Steam account
  ID, next to your frame-time stats, to see what players' machines struggle with. It's worked out
  once per game and reused at later joins.
- Since 1.3 it can make joins faster. At the end of loading a server's Lua, Garry's Mod throws
  away every material it has loaded and loads them all again; on a large map that is 5-15
  seconds of every join. When the server asks for it, the module skips the "throw away" step
  (anything new still loads). The game's materials stay exactly as they were loaded seconds
  earlier.
  - It changes 6 bytes of `client.dll`, in memory, for that session only. Nothing on disk
    changes, and no other game is affected.
  - It finds that code by an exact byte pattern and does nothing if anything differs (a
    Garry's Mod update, for example). The search runs once per game: later joins check that
    `client.dll` and those bytes are still the same, then change them without searching again.
  - Turn it off with `meowy_skipmatreload 0` in the console. A server can also turn it off for
    everyone.
  - It's switched on only while you join a Meowy Network server and put back as soon as you're
    in game, so other servers you visit in the same session are never affected.
  - With "Start with the game" on, `meowy_skipmatreload_anyserver 1` skips it on every server you
    join (off by default). On our map that's ~14 s of every join. The catch: a server whose
    downloads replace a material that's already loaded shows the old one until the next map.
- The join speed-ups below each change the game in memory, so they're kept in one list, the hook
  registry (from 1.9.0). `meowy_hooks_status` shows every one of them with what it's doing: on, turned
  off by you, switched off by Meowy Network, turned off after crashed joins, or not running because it
  doesn't recognise this version of Garry's Mod (with the reason it gave). Meowy settings, Performance,
  shows the same on each switch, and the tab counts the ones that should be running and aren't.
  - Each speed-up checks the game's code before it changes anything and steps aside when it doesn't
    match, so after a Garry's Mod update the game does that part its own way until the pack is updated.
  - As a join starts loading, the pack writes down which speed-ups are on (`hook_guard.txt` in
    `%LOCALAPPDATA%\MeowyClientPack`) and clears that when the join gets in or ends back at the menu.
    A note left behind counts as a crashed join only if Garry's Mod's crash handler wrote a report
    after it; a game closed or killed while loading isn't one.
  - Two crashed joins in a row, with no join that got in between: the speed-ups that were on in the
    last one are turned off and you're told. A crash can't say which one it was, so all of them go.
    If a join then crashes without them too, they weren't the cause and come back; after a second
    round they stay off. A new version of the pack or of Garry's Mod starts this over, and turning a
    switch on in Meowy settings brings that speed-up back. Your settings are never changed by this.
  - Not covered: a crash once you're in the game, and the material reload skip a server of ours asks
    for (only the every-server setting is in the list).
  - **Telling Meowy Network, if you turn it on** (`meowy_hook_reports`, off by default; the welcome
    window asks, and Meowy settings, Privacy, has the switch). When a Garry's Mod update makes a
    speed-up step aside, nobody at Meowy Network knows until someone writes in. With this on, the pack
    sends `meowynetwork.com/api/pack/hooks` its own version, the game's build (`261112/x86-64/x64`),
    each speed-up's state and, for one that isn't running, the technical reason it gave. Nothing else
    is in it: no SteamID, no install id, nothing about your PC or the servers you play on. It goes once
    the states are known (after a join, or two minutes at the menu), at most once a day for the same
    content. The backend keeps a count per day, version, build and reason for 180 days, and its web
    server logs these requests without your IP address. The console says when one was sent.
- **A status strip over a server's own loading page** (`meowy_loading_strip`, on by default, from
  1.9.1). A server that shows a loading page of its own keeps it: the pack's loading screen only takes
  over where there is none. But that page, and the game's own panel, freeze for most of the join, and
  during the Lua start-up Windows calls the game "Not Responding", which looks like a crash. So on those
  servers a small pill at the top of the window keeps moving: the stage in words, the time so far, the
  time left once this PC has joined that server before, and during the Lua start-up that the game is
  working.
  - It is drawn by the same separate thread as the pack's loading screen, so it moves while the game
    doesn't. Clicks go through it to the game: the server's page and the game's own Cancel work as
    before. It sits at the top because the game's Cancel is at the bottom.
  - Only in a window (borderless or windowed), like the pack's loading screen, and never on a server
    whose page the pack replaces (the loading screen setting on "Every server").
- **A join's progress on the taskbar** (from 1.9.1). While the pack's loading screen or strip is up, the
  game's taskbar button fills as the join goes on, from the same stage times as the screen's own
  estimate, so a join can be followed with the game minimised or behind another window. On a server
  this PC hasn't timed yet, the button shows activity instead of a length. It's cleared when the join ends.
- **What a crash was, in plain words** (from 1.9.1). Garry's Mod writes a report when it crashes, and
  it says little to anyone who hasn't read many. The pack reads the last one on this PC (where the game
  stopped, Windows' error code, and what Lua was running) and says what kind of stop it was, what most
  likely caused it, and what to try, cheapest first: a graphics driver, an overlay, the game's built-in
  browser, a binary module, the 32-bit game running out of memory, or the pack itself, which it names
  plainly. It is a reading of the evidence, worded as "most likely" and "while": where a program stops
  is often not where the mistake was made.
  - **Copy report** gives a short text for whoever is helping: the module and offset, the code, the
    game's build, the pack's version, and the Lua frames. File paths are left out.
  - It's on the rejoin card after a crash (**What happened?**), shown once after a crash with no server
    to rejoin, in the PC doctor for a week, and under `meowy_crash_status` in the console.
  - Nothing is sent anywhere. (Separately, on Meowy Network only, crash reports go to its server as
    before; see *What the pack sends*.)
  - The PC doctor also says when the `-dxlevel` or `-autoconfig` launch option is still set: each one
    puts your video settings back at every start.
- **How smoothly the game runs, measured** (`meowy_frame_recorder`, on by default, from 1.9.0). While
  you play, with the game in front, the pack times every frame from the main menu's side of the game,
  so it works on every server and nothing runs in a server's Lua. `meowy_frames_status` shows the
  session: the average frame rate, the 1% and 0.1% lows (the frame rate of the slowest frames, which
  is what stutter feels like), the median and 99th-percentile frame, and the hitches.
  - A hitch is a frame of 50 ms or more, or one of 25 ms or more that took four times as long as the
    frames around it. The last 20 are listed with the files the game opened on its main thread during
    that frame and how long each open took, slowest first: a file read in the middle of play is the
    usual cause. That list needs the fast file checks in place (their hook sees the opens).
  - Not counted: loading screens, the first five seconds after spawning, the game in the background,
    and a gap of more than two seconds.
  - When you leave a server after at least 30 seconds of play, the session's totals go to the console
    and to `frames.txt` in `%LOCALAPPDATA%\MeowyClientPack` (the last 10, with the server's address,
    the pack's version and whether multicore rendering was on), so two sessions can be compared.
    Nothing of this is sent anywhere.
- With "Start with the game" on, the first join of a session is much faster, on any server. While
  a server loads, Garry's Mod looks for each model and material in every search folder in turn, and
  most of those looks are for files that aren't there (91% of ~110,000 on our server). The pack reads
  each folder's list of files once and answers "not there" from it, without asking Windows to open the
  file. On our server the first join went from 70.6 s to 29-32 s; later joins are unchanged.
  - It points the file system object (`filesystem_stdio`) at a copy of its table of functions with one
    entry replaced, in memory; no code bytes change. The copy goes in at the main menu and stays for
    the session, but it answers from its lists only while a join loads; the rest of the time it passes
    every call straight on. Folders other things write to during a join (`data`, `download`, `cache`,
    `cfg`, Steam's workshop folder) are never listed, a write drops the lists of that folder and every
    folder above it, and a list kept from an earlier join is used again only if the folder hasn't
    changed since. Lists no join used in the last three are dropped.
  - A folder whose parent was already read this join, and doesn't have it, is answered "not there"
    without asking Windows at all; any other folder that isn't there costs one call. After that
    call the pack also reads up to three folders above the missing one (only ones that exist, top
    down, stopping where the next name is missing), so the next missing folder beside it is answered
    without a call. The game asks for one texture in a dozen search folders, each time in a model
    folder that search folder doesn't have: 2,280 such folders cost 333 ms in a benchmark of that
    shape before this and 61 ms after (45,600 checks, `file_probes_bench`). In the game's own
    18-model test the frame did not get shorter (648 and 650 ms, inside the 619 to 833 ms measured
    before): there the folders were already answered from the folder above. A folder it
    can't read is asked about once per join, and a list read while the game was writing a file is
    not kept. An answer for a folder it already knows costs no memory allocation.
  - If the pack itself runs out of memory while reading a folder (32-bit, mostly), nothing reaches
    the game: that file opens as it always did, the checks stop for the rest of that join, and the
    next join starts them again. `meowy_fast_file_checks_status` says when that happened (1.8.0).
  - Turn it off with `meowy_fast_file_checks 0` (at the main menu it puts the game's own table back;
    `1` puts the copy back in, also in the same session). `meowy_fast_file_checks_status` shows the
    counts.
- The pack's own settings are kept in `%LOCALAPPDATA%\MeowyClientPack\menu_settings.txt`, hidden from
  servers, and the ones that guard you can't be changed by a server (1.7.1): see *Settings* above.
- With "Start with the game" on, every server's Lua loads faster, on any server. For each Lua
  file a server's code loads, Garry's Mod searches the server's file list once per search folder,
  comparing every name in it. That is ~4,000 searches per join, and on our server it was 16 s of
  every join. The pack has each search ask the list's own index instead. The answer is the same
  name, compared byte for byte, so every file resolves exactly as before.
  - It changes 15 bytes (64-bit) or 5 bytes (32-bit) of `client.dll` in memory, from the moment
    the game starts. Nothing on disk changes.
  - It does nothing unless the game's code, the list's type and the index all check out exactly;
    otherwise the game's own search runs.
  - Turn it off with `meowy_fast_lua_lookup 0` (it switches back at your next disconnect).
    `meowy_fast_lua_lookup_status` shows how many files it found.
- With "Start with the game" on, `file.Find` on a server's Lua is 35–90 times faster, on any server.
  Addon loaders call it a few hundred times while a server's Lua starts. For every search folder,
  Garry's Mod copies each name in the server's file list into a new string, tests it against the
  pattern and throws it away: 13–17 ms per call, even for a folder that doesn't exist. Only names that
  start with the pattern's fixed part (everything before the first `*` or `?`) can pass that test. So
  the pack hands the game's loop just those names, from a sorted copy of the list, in the same order,
  and the game's own code does the rest.
  - Measured on our dev server with its own Lua-find cache switched off (as on any other server): a
    call went from 14.4 to 0.38 ms, and a join from 21.7–22.1 s to 13.1–15.5 s. The results of 30
    patterns were identical byte for byte, with and without it.
  - It changes 31 + 34 bytes (64-bit) or 23 + 29 bytes (32-bit) of `client.dll` in memory. It does
    nothing unless the loop, its wildcard test and the matcher behind it are exactly the expected
    code and the list is the engine's own; otherwise the game's own loop runs.
  - The sorted copy follows the list: names added while you join are merged in, and every name is
    compared with the copy again only when a join or map change starts or the list is a new one.
  - Turn it off with `meowy_fast_lua_find 0` (it switches at your next disconnect).
    `meowy_fast_lua_find_status` shows the walks, the names skipped, and the names checked against
    the copy next to what checking every name at every search would have been.
- With "Start with the game" on, the font pass on every join is about twice as fast, on any
  server. At each map load Garry's Mod registers all ~400 custom font files again, and loads
  and frees `gdi32.dll` (through the Steam overlay) for every single one, although it's loaded
  the whole time. The pack hands it the `gdi32.dll` that's already loaded instead: 739-803 ms
  became 384-386 ms here. Every font is still registered exactly as before.
  - It changes two entries in `vguimatsurface.dll`'s import table, in memory. No code changes.
  - Turn it off with `meowy_fast_fonts 0`. `meowy_fast_fonts_status` shows the loads saved and
    how long the last font pass took.
- With "Start with the game" on, the pack gets a server ready before you join, on any server. A join
  reads the same big files every time (the map, its content, the biggest addons). If Windows has thrown
  them out of memory since, it reads them from disk while you wait on the loading screen. So:
  - **While you join,** the pack writes down which files of 1 MB or more the game opens, with their sizes
    (`%LOCALAPPDATA%\MeowyClientPack\joins\<address>.txt`, the last 60 servers). Nothing about the files
    themselves is kept.
  - **When you're likely to join that server again,** it reads them into Windows' memory in the background,
    at low priority: 3 s after the menu shows your Continue server, or when you hold the mouse over a
    server for 0.4 s on the home card or home screen. It reads at most 4 GB, stops the moment a join
    starts, and only on an SSD (on a hard drive the reads would get in the way of everything else).
    What it reads stays in Windows' memory like any other file data: its low priority is for the disk
    and the processor only, so it isn't the first data Windows throws out when the join needs memory.
  - Measured on our dev server, from a fresh start of the game with Windows' memory cleared: in game after
    46.2 s without it and 30.0 s with it. It had read 1,516 MB in 42 files, in 2.7 s, before the join.
  - **It opens every file first** (after 1.10.0), several at a time, before reading any. The first open of
    a file in a while is slow when an antivirus checks it (Windows Defender here: 6.6 ms a file, 18 s for
    one addon's 2,642 small files), and the antivirus then remembers it for a while, for every program. A
    join that came before the warming got that far spent about 3.4 s of its map and cache steps opening
    files; with them opened at the menu first, 0.26 s. Opening them 8 at a time is about six times faster
    than one by one. Nothing is read in this pass, and it stops the moment a join starts, like the rest.
  - The warming only reads files, and the game opens the same files as before. To see what a join reads,
    the pack changes two entries in `filesystem_stdio.dll`'s import table in memory (`ReadFile`, and
    `CloseHandle` to drop a closed file), no code. They go in at the first join with pre-warm on and
    stay for the session, but note anything only while a join loads. With both pre-warm switches off
    (or off by Meowy Network's policy), they're never put in and no `joins\<address>.txt` is written. A
    join you cancel keeps nothing.
  - Noting stays cheap for the game: each file's name is looked up once, on its first read, from the
    disk's own name and a table of drive letters made when the join starts (asking Windows for each
    file's `C:\...` name was most of the cost). Once you're in game, merging the list with what earlier
    joins learned, checking those files are still there and writing it happen on a background thread,
    not in the first frame you see. The menu reads each server's list once, until it changes.
  - It needs the fast file checks (`meowy_fast_file_checks`, on by default) to see which files a join
    opens. Turn it off in Meowy settings ("Get servers ready before you join") or with `meowy_prewarm 0`.
    `meowy_prewarm_status` shows what it has written down and read.
  - **Workshop items, too.** The same join notes which Workshop items the server had you mount (from the
    `.gma` files it opens, any size). At the same moments, the menu checks them, and an item that needs it
    downloads or unpacks on the main menu instead of on the loading screen.
    - **What needs it:** an item Steam says isn't installed, has an update or is mid-download (read
      through the game's own `steam_api`), a legacy item whose unpacked copy in `cache\workshop` is gone,
      or an item whose Workshop version (`steamworks.FileInfo`) is newer than the one installed.
    - **What happens:** only those go to the menu's own `steamworks.DownloadUGC`, one at a time, so Garry's
      Mod's download box shows only for real work. It stops asking when a join starts; anything already
      downloading carries on, and the join uses it.
    - **Servers you've never joined** (the content platform, `docs/CONTENT_PLATFORM.md`): a server can say
      which Workshop items its join will ask for, in a `meowy_content` rule the game's standard server query
      returns (Meowy Network's servers do). The pack reads it at the same moments, for any server, and adds
      what the last join learned.
      - Servers you've joined before are got ready without asking, up to 4 GB each (Meowy Network's own
        a few seconds after the menu opens, once you've joined it; an install that never plays there
        asks it nothing and downloads nothing of it, from 1.8.1): a first join
        then only checks the items instead of downloading them on the loading screen. Measured on our dev
        server with ~600 MB of Workshop content this PC didn't have: in game after 27.2 s instead of ~51.9 s.
        The content had downloaded at the main menu in 14.6 s, and each prepared item cost the join 0.03 s.
      - Any other server's row (the home card, the Meowy home screen's lists, and the server picked in
        Find servers) shows **Get ready · 1.3 GB** instead; nothing downloads until you click it. Over 4 GB
        always waits for the click. On the home screen, Get ready is its own button and doesn't join.
      - While it downloads, the row shows **Getting ready · 412 MB of 1.3 GB**. If Steam didn't download
        some items, it reads **Partly ready · 2 items didn't download · Try again** ("Not ready" if none
        did), and a click checks and asks the server again. `meowy_content_get_ready <address>` does the
        same from the console. When a second try in a row ends with items not downloaded, it reads **Not
        ready · 2 items didn't download again · Restart Steam, then try again**: a Steam that fails the same
        items every time usually has a stale copy of the game's Workshop info, which a restart rebuilds.
      - **Whole files** (`gma_check`). Once per server and game start, the items its check found installed
        and up to date are checked on a worker thread: each `.gma`'s header and file index (only those are
        read) against its length. A cut-short or broken unpacked copy of a legacy item
        (`garrysmod\cache\workshop\<id>.gma`) is deleted, and the next join unpacks it again. A damaged
        `.gma` in Steam's Workshop folder is only reported: the row reads **1 item damaged in Steam's
        Workshop folder · the console says which to delete**, and the console names the folder. The pack
        never deletes anything there. On this PC all 491 real `.gma` files read as whole; a copy cut to
        2 MB of 4.2 MB was found and removed at the menu, and the join unpacked it again, byte-identical.
      - **A join stuck on Steam.** While a join loads, the server's items Steam is busy with are looked at
        every 2 s. When none of them has had a byte for a minute, the loading screen says "Steam hasn't
        sent any of “<item>” for a minute. If it stays stuck, restart Steam.", once per join (also in the
        join log). Read-only: nothing is asked of Steam.
      - A server's answer is reused for 10 minutes and kept in memory only. A party's next server isn't
        asked before you follow it (see *Parties*).
      - The rule is only a list of Workshop IDs: all it can make the pack do is download Workshop items, which
        Steam checks and the join checks again. The query is the one the server browser already makes.
    - **Measured** on our dev server, fresh start, with one 94 MB legacy item's unpacked copy deleted: the
      loading screen's Workshop step took 4.7 s without the check and 2.1 s with it (it unpacked the item
      at the menu; checking all 29 items took 3.0 s). An update day's downloads move the same way.
    - **Switch:** its own, in Meowy settings ("Update a server's Workshop items before you join",
      `meowy_prewarm_workshop`, on by default). Turning it off (or Meowy Network's policy turning it off)
      stops what's queued at once. `meowy_prewarm_status` shows the last check.
- With "Start with the game" on, joins to a Meowy Network server get the pack's own loading
  screen instead of Garry's Mod's. It's a separate window over the game, drawn on its own thread,
  so it keeps moving while the game is busy (Garry's Mod's own screen freezes for most of a join).
  - It is our web page (meowynetwork.com/pack-loading.html) shown with WebView2, the browser engine
    built into Windows, in its own processes. It has the join's stages, a clock time for when
    you'll be in, games to play while you wait, a map of the city, and **Cancel** and **Game's
    screen** buttons. If WebView2 or the site isn't available, a simpler built-in screen is shown.
  - The page is loaded, hidden, when the game starts, so a join shows it at once. Between joins
    it waits hidden (WebView2's processes use some memory, outside the game).
    - A page a join showed is loaded again fresh for the next one: at once if you're back at the menu,
      but if you're in game only when the next join starts, so it never reloads as you spawn. A page
      that never showed (another server's join, or one cancelled before it was ready) isn't reloaded.
    - If the hidden page fails at the menu (its browser closed, or it couldn't load), it's started
      again after 10 seconds, then a minute, at most three times per visit to the menu. A page that
      fails during a join (the built-in screen takes over) is started again the same way after that
      join ends, if it's still wanted. A new browser waits up to 3 seconds for the old one to finish
      closing, since both use the same profile folder.
    - While the game is minimised, the page is hidden too, so it stops drawing and its games pause.
    - Clicks on the page count only while it's on screen, and each one counts, so a **Cancel** in the
      last moment of a fade-out can't cancel the next join. The built-in screen's buttons count only
      for the join they were drawn for, in the same way.
  - Its thread costs next to nothing outside a join: between joins it sleeps until a join starts or
    the menu loads or unloads the page. During a join it runs up to 30 times a second (60 while the web
    page shows; the page draws itself). The built-in screen keeps the parts that don't move in a bitmap and
    redraws only the bottom strip (spinner, progress, clock); the time that takes is in `last_join.txt`.
    All of it is drawn again whenever what it shows changes, and when the window is shown (at a join's
    start, or the game is restored after being minimised) or Windows asks for it.
  - It does its own file work (`last_join.txt`, the stage times) on its thread, so the game never
    waits on a disk for it. A join that starts while the last one's screen is still up (a retry or map
    change right after spawning) keeps the screen up.
  - It starts the moment the game says it's connecting to one of our servers, so Garry's Mod's own
    page never shows. The server's name, the map and your SteamID64 are passed to the page only once
    the game's real connection is confirmed to be ours. The page then sends your SteamID64 to
    meowynetwork.com (`/api/player-loading-info`) to show your name and Steam avatar. For any other
    server it doesn't appear, or closes.
  - Only when the game is windowed or borderless. It stays until the game runs smoothly after you
    spawn. `meowy_loadingscreen 0` turns it off; so does Meowy Network's kill switch, which then also
    keeps the hidden page from loading.
- **Honest server list.** Some servers fake their player count to climb Garry's Mod's server list: a
  rewritten query reply, bots hidden from the bot count, or idle accounts made only to sit there.
  The pack checks the counts in the in-game server list (Find Multiplayer Game):
  - It reads each populated server's player list twice, 45 seconds apart, the same query the
    browser makes when you click a server. A count far above the list, players whose time doesn't
    grow, or the same player joined at the same moment on two servers mark the server
    `[FAKE - N real]`; it then shows and ranks by N. A server that won't give its list shows
    `[LIST HIDDEN]`, with its count untouched. A list that comes in several packets is put together
    only from packets of the same reply (Source's split ID), so a late reply to the first ask can't
    mix with the answer to the second.
  - It also downloads Meowy Network's own verdicts (`meowynetwork.com/api/pack/servers`), from a
    crawler that adds Steam's own count and the count's history, and from an observer that joins
    servers:
    - `[VERIFIED]` means that in the last 48 hours it judged at least 80% of the listed players and saw
      at least half of them active. A crawl verdict since then removes it.
    - A visit that found nothing fake but couldn't confirm the count is "checked": no tag, with the
      reason in the server's details.
    - `[SUSPICIOUS]` means the visit saw signs of padding (a large group that joined together long
      after the server's other players) that weren't enough for `FAKE`.
    - `[UNVERIFIED]` means the server refused the observer (a VPN or hosting block). This isn't an
      accusation. A server that doesn't answer at all isn't labelled.
    - Being full, or having a password, doesn't count as refusing when the crawler had seen the
      server near full or with a password, unless it turns the observer away like that three times
      since it last got in.
    - Servers marked `[UNVERIFIED]`, `[SUSPICIOUS]` or `[LIST HIDDEN]` sit slightly lower in the list
      than otherwise-equal ones. None are hidden.
  - The tags and rank changes reach the list together, in one call to its page a frame. No check
    starts while a join loads or while you're in game; the rest wait for the main menu. A server
    whose second read falls due then is judged on its first read alone, and a second read that
    comes in much more than 45 seconds after the first isn't compared with it.
  - **What it sends:** on a server you join that isn't ours, it runs the game's `status` command
    twice, about 90 seconds in and four minutes later. It sends meowynetwork.com the server's
    address, its advertised count, the number of bots `status` lists, and for each other account
    its SteamID, ping, packet loss, state and connected time. Your own row is left out (if the pack
    can't tell which row is yours, it sends nothing). The backend turns the SteamIDs into salted
    hashes as they arrive, never stores or logs them readable, and keeps the hashes 14 days (the day
    they arrive and 13 more, UTC), to spot the same accounts on a server around the clock. Older
    hashes are deleted every hour, whether or not new reports come in. It judges behaviour only:
    hidden bots, flat pings, players stuck connecting, one account on two servers at once.
  - **Who sent it (1.7.2+):** each report also carries a Steam ticket the pack asks the Steam client
    for, made for Meowy Network only (`GetAuthTicketForWebApi`, identity `meowynetwork`). The backend
    asks Steam whose account it is (`AuthenticateUserTicket`), so one account counts once however many
    networks it reports from (with Family Sharing, the copy's owner). It keeps only a salted hash of that
    account, in memory, for the 6 hours below, never the ticket or the SteamID, and hashed differently
    from the rows, so it can't be matched with them. The pack cancels the ticket once the report is
    sent. Without a ticket (Steam didn't give one within 10 s), the report goes as 1.7.1 sent it.
  - **What reports can do:** never mark a server, and never back or change a verdict. When at least
    three voices within 6 hours mostly say a server looks fake, they only queue a visit by Meowy
    Network's observer, after the crawler's own suspects. A voice is a Steam account (a report whose
    ticket Steam vouched for), or a network (IPv4 /24, IPv6 /64) for a report without one: from 1.7.0
    or 1.7.1, or with a ticket Steam couldn't check. A network one of the accounts reported from adds
    no voice of its own. Meowy Network can stop counting reports without an account once 1.7.0 and
    1.7.1 are rare. Verdicts come only from the crawler's and the observer's own checks. A server the observer visits only because
    reports asked for it is never labelled `[UNVERIFIED]` if it refuses. The website doesn't log the
    pack's requests with your IP address.
  - `meowy_honest_serverlist 0` turns the whole check off; `meowy_serverlist_reports 0` keeps the
    checks but stops the reports. Our own servers are never checked. What each report did (counts and
    the HTTP result, never SteamIDs) goes to `%LOCALAPPDATA%\MeowyClientPack\serverlist.log`.
- **The Meowy console.** The game's console in the pack's look, at the main menu or over the game. The
  console key opens it anywhere. `meowy_console` opens it only at the main menu, with no join running and
  none ended in the last 2 seconds: any server's Lua can run that command, even right after a
  `disconnect` it queued.
  - **Lines:** the last 50,000 console lines with their time and colour, kept from the moment the game
    starts, and no more than 16 MB of text (6 MB in the 32-bit game): a server printing long lines in a loop
    pushes the oldest out sooner instead of filling memory. Warnings show in amber and errors in red, and
    text that isn't valid UTF-8 is cleaned. The pack keeps them outside the game's Lua; the window reads them
    all when it opens and lets them go when it closes, so a join never copies its thousands of lines into
    Lua while the window is shut.
  - **Finding things:**
    - **Search** as you type (Ctrl+F) shows only the lines with it. With "Mark, don't filter", every line
      stays and the matches are marked; Enter (or F3) goes to the next, Shift+Enter to the previous.
      "Lua pattern" searches with a Lua pattern.
    - **Chips** for errors, warnings, network (connects, drops, timeouts), Workshop and the pack's own lines
      show how many there are of each and narrow the log to the ones picked.
    - **Collapse repeats** folds the same line into a count, also when it comes back within a few lines and
      10 seconds, so spam ("x512 in 10 s") doesn't bury the rest.
  - **Dividers** mark where a join starts, where you're in game and where you leave, in their place among
    the lines even if the window opens much later. While you're scrolled up, a pill says how many lines
    came in below and takes you back down.
  - **Copying:** drag over lines (Shift+click extends) and Ctrl+C or Copy copies them; Copy with nothing
    selected takes everything shown. Right-click a line to copy it, search for it, show only lines like it,
    or, for a Lua file, ask the game which addon it's from (`whereis`).
  - **Typing:** as you type a command's name, the matches show with their current values and what they do
    (from the engine's own command list, read once in the background), and Tab completes. Once a setting is
    typed, its value, default, flags and help show above the line, with "Reset to default" (only for a
    plain default, without `"`, `;` or a line break; it sets the default as one value). Ctrl+R searches
    what you typed before, and that history is kept between starts (`console_history.txt`).
  - **Pinned commands:** "+ Pin a command" keeps what's typed (or the last command) as a one-click chip;
    right-click a chip to unpin it. Kept between starts (`console_pins.txt`).
  - **Secrets:** a line with `password`, `rcon_password`, `sv_password`, `rcon`, `sv_setsteamaccount` or
    `cl_steamauth_token` in any of its `;` parts (any case), or a `bind`, `bindtoggle`, `bind_mac` or
    `alias` holding one, still runs, but isn't kept in the history or the pins, and its echo in the window
    hides the secret (`password ********`). Such lines saved by 1.7.0 are dropped at the next start.
  - **Commands:** a typed line runs exactly as if typed into the game's console, through the engine.
    The menu's `RunConsoleCommand` refuses some commands, the console doesn't. Up and Down go through what
    you typed. The commands for the game's console window act on this one: `clear` empties it (what ran
    before it in the line goes, what runs after stays), `showconsole` leaves it open, and `hideconsole` and
    `toggleconsole` close it. `con_filter_enable 1` with `con_filter_text` / `con_filter_text_out` filters
    its lines as it does the game's console ("con_filter on" in the header). The marks the window uses to
    find a `clear` it ran and the command list it asked for are made new at each start and count only while
    it's waiting for them, so a server printing them just prints a line.
  - **Window:** drag it by the title, resize it from the corner; the console key or Esc closes it. The header
    shows the frame rate and, in game, ping, loss and the server. Save writes the lines shown to
    `%LOCALAPPDATA%\MeowyClientPack\logs\console_<date>.txt` (paths hidden; the newest 20 kept) and copies
    that file's full path to the clipboard.
  - **Errors tab:** every Lua error since the game started, grouped by the addon it came from (with its
    Workshop ID and when it was last updated): the error, how often, first and last time, the realm, the
    server you were on, and the stack.
    - **Copy report** puts a ready-made bug report on the clipboard, with paths hidden.
    - **Open on Workshop** goes to the addon. At the main menu, **Disable addon** (asked first) turns it off.
  - **Error badge:** in place of Garry's Mod's error notices, a small pill says how many errors and from
    which addon. Garry's Mod's other two notices (a serious problem; the pause menu blocked) show the same
    way. `meowy_console_badge 0` brings Garry's Mod's notices back.
  - **Overlay:** `meowy_console_overlay 1` shows the newest warnings and errors over the game (2: every line),
    see-through, click-through and fading; off (0) by default. It keeps only the last 8 lines it can show,
    read a few times a second.
  - **The console key:** when Garry's Mod's console shows, it's hidden at once and this one opens. Off in Meowy
    settings ("The console key opens the Meowy console", `meowy_console_key 0`) for the game's console.
  - It reads tier0's output through its own listener (the logging system or the spew function, whichever
    this build has). `meowy_console_status` says which, and how many lines are kept.
- **Find servers, faster.** Find servers' Internet list comes straight from Steam, and Steam's master server
  leaves out empty servers before anything is pinged. Steam pings at most about 5,000 servers a minute, so
  the full list of ~4,800 took 88 s here. The servers with players (964) are complete in 20 s, and the first
  hundred show within a second.
  - Each server reaches Garry's Mod's own page through the game's own code, with the same values the game's
    query gives (its tags read the same way). So the gamemode list, categories, blacklist and the count
    checks above work as before. Favourites, History and LAN are the game's own, complete lists.
  - It reads Steam's server list through the game's own `steam_api`, `ISteamMatchmakingServers`.
  - The page gets at most 50 servers a frame. A join started while the list is still filling stops it
    (the browser asks again the next time it's opened), so it doesn't compete with the join.
  - Off in Meowy settings ("Garry's Mod's server list: only servers with players") or with
    `meowy_fast_serverlist 0` for every server, the game's way. It only affects Garry's Mod's own server
    list: the Meowy home screen's Find servers always lists every server, the empty ones last.
    `meowy_fast_serverlist_status` shows the lists open.
  - **A Friends tab**, after Local Network: the servers your Steam friends are on (the game's own friends
    list: servers only, no names), shown like the other tabs. It's there with the home screen on or off.
  - **Friends' names** in the home screen's Find servers, on every tab: a server a Steam friend is on
    carries a tag with their name ("Dee", or "Dee +2"), and its details list them. It's read from
    Steam's own friends list in the game (who is playing Garry's Mod, and on which server, as Steam
    shows it to you), every few seconds while the home screen shows. Nothing of it leaves this PC. A
    friend whose server Steam doesn't give (a private profile, a listen server) gets no tag. The home
    screen's own rows say it too ("rp_downtown · with Dee and Al"), so the server under "Friends are
    playing on" names the friend, with **Join** beside it.
  - **A hide list and filter presets** in the home screen's Find servers. **Hide this server** in a
    server's details keeps it out of the Internet list from then on (Favourites and History still show
    it); "Hidden servers" in the side column shows them again, dimmed, to unhide one. Up to 300, by
    address. **Save these filters** keeps the filters and regions as they are under a name (up to 8); a
    click on a preset puts them back. Both are kept on this PC only (the game's cookies,
    `meowy_browser_hidden` and `meowy_browser_presets`).
  - **Colour-blind-safe colours** (Meowy settings, General; `meowy_menu_colourblind 1`; off by default).
    Blue and orange take the place of green and red in Find servers: VERIFIED and FAKE or outdated
    tags, the ranking bars, the Join button, filters set to leave something out, and maps you don't
    have. With it on or off, a map you don't have also carries an arrow (↓) and a tooltip, so it never
    depends on colour alone.
  - **The keyboard works without clicking into a box first.** On the gamemodes page the arrows move a
    marked tile and Enter opens it. In a list of servers, Up and Down move through it, Page Up and Page
    Down ten at a time, Home and End to its ends, Enter joins the picked server, and Esc closes the
    details, then goes back, then closes Find servers. Typing a letter goes to the search box, and `/`
    still focuses it.
  - **A server's settings in its details.** Picking a public server asks it for its rules (A2S_RULES,
    the same query that reads a content advert: one UDP question to the server, nothing to Meowy). The
    details show the few a player asks about in words (own scripts, cheats, noclip, god mode, PvP
    damage, prop limit) and, on request, every setting the server shows. Names and values are the
    server's text, shown as text only: printable ASCII, 256 rules of 64 + 256 bytes at most. Asked at
    most every 2 minutes per server.
  - **Forget this server.** A link at the bottom of a server's details removes what the pack keeps
    about that one server on this PC: the list of files its joins taught the pack to load early (and
    the Workshop items among them), what it was found to need from the Workshop, Continue if it was
    your last server, its place on the settings guard's always-put-back list, and a wait for a slot on
    it. The details then say what went, or that nothing was kept. Steam's own History and Favourites
    aren't the pack's and stay; so does the hide list, which is its own choice. Nothing is sent
    anywhere. The next join there is simply a first join again.
  - **How busy a server has been.** A server's details show its last two days as a small chart: a bar
    an hour (the most players on it in that hour) and when it was busiest, in your own time. The counts
    come from Meowy's server index, which notes every listed server's count each minute. The pack
    downloads the whole list of them (`/api/pack/history`, a few tens of kilobytes, at most every half
    hour, and only once you've picked a server), never one server's line, so which server you look at
    isn't sent anywhere. Off with Meowy's index (`meowy_server_index 0`). A server marked fake is
    charted with its real count. Servers nobody was on in those two days have no chart.
  - **A server's Workshop content in its details**: "45 items · 2.1 GB · you have all of it", or
    "· 2 to download (310 MB)". It's the content plan the "Get ready" button already uses (the server's
    `meowy_content` advert plus what your last join there mounted, sized by the Workshop), so it shows
    for servers that publish an advert or that you've joined before, and not for others.
- **Find servers from Meowy's index** (MR3, `docs/server-index-and-parties.md`). On the home screen,
  the Internet list fills in about a second from Meowy's own index of every Garry's Mod server. Then
  Steam's own list updates those rows in place (pings, counts) and adds any the index missed. Nothing is
  removed.
  - The index is `https://meowynetwork.com/api/pack/index`: Steam's master list, refreshed each minute,
    with the honest list's verdicts and no player names. The pack fetches it off the game's thread (gzip,
    no redirects, 4 MB at most, 20 seconds at most), and fetches it again each minute while the list stays
    open. A download cut off midway counts as failed, and its version tag isn't kept, so the next fetch
    asks for the whole index again instead of being told nothing changed. Its rows are read and listed a
    slice a frame, never all in one frame, and only at the main menu: an answer that arrives during a join
    waits, and one asked for before the join is dropped unread.
  - Pings Steam hasn't measured yet show as `~45`, greyed. That's either your last ping to that server's
    network or an estimate from the distance (IP Geolocation by DB-IP). The pings Steam measures are kept in
    `%LOCALAPPDATA%\MeowyClientPack\pings.json` (per /24 network, 30 days), never in `garrysmod/data`.
  - If the index can't be reached, is older than 10 minutes, or is off (`meowy_server_index 0`), the list
    is Steam's alone, as before. `meowy_server_index_status` shows the last fetch.
- **Parties** (MR3). Friends who move between servers together. The home screen has a party card: **Start a
  party**, **Invite friends** (Steam's own invite window), and the friends playing Garry's Mod, each with
  an **Invite**. It lists who's in the party and which server each one is on, with **Join** next to each.
  - A party is a friends-only Steam lobby of up to 8, through the game's own `steam_api`
    (`ISteamMatchmaking`). Steam's friends list shows the members together, and any friend can join from
    there.
  - **Whose party you join:** an invite from someone who isn't your Steam friend is ignored. A party you
    enter (from an invite, Steam's friends list, a `steam://joinlobby` link or `+connect_lobby`) is kept
    only if it's a Meowy party led by you or a Steam friend; otherwise the pack leaves it before
    anything about you is published there. Your current party is left only once the new one has passed
    that check.
  - The leader picks a server in Find servers and chooses **Take the party here**. The leader joins it.
    Each member's pack then shows a 10-second countdown, "Following Ann to Big RP", with **Stay** and
    **Go now**: as a card wherever the menu is up (the home screen and Garry's Mod's own main screen, Find
    servers and the other screens, and the Escape menu in game, with or without its server card) and, in
    game, as a banner over play. It counts down only while one of them is on screen, so it waits while a
    join loads. **Stay** (or `meowy_party_stay`) keeps a member where they are.
  - A member never follows a move made before they joined, or to a server on Garry's Mod's blacklist,
    and follows at most once every 30 seconds: a move sooner than that isn't dropped, its countdown just
    can't end before the 30 seconds are up, and a newer move replaces it.
  - The party's next server isn't contacted before a member follows: no pre-warm and no content query
    for it, so a leader can't make members' PCs talk to a server they haven't agreed to join.
  - A friend without the pack gets Steam's ordinary invite to the party's server instead.
  - Rich Presence: `steam_player_group` (the party) and `meowy_pack` (so friends' packs know who has it).
    Steam shows these to friends only. `meowy_party 0` turns parties off, along with both keys.
    Only friends playing Garry's Mod are read, and the pack asks Steam for a friend's Rich Presence at
    most once per game, only while it shows no `meowy_pack` (Steam keeps friends' up to date itself).
    `meowy_party_status` shows the party.
- **Its own files** are in `%LOCALAPPDATA%\MeowyClientPack`, never in `garrysmod/data`, which any
  server's Lua can read, so the pack leaves no files there for other servers to find. (Like any binary
  module, a server's Lua can still ask whether it's installed.) Before 1.4.1 these files were in
  `garrysmod/data/meowy/`; the pack moves them on first start. Every file it writes, and everything it
  sends over the network, is listed in *Everything it sends and writes* at the end of this page.
- **A separate `garrysmod/data` for every server, if you turn it on.** Off by default from 1.8.1
  (`meowy_data_sandbox 1` turns it on; an install that had it on keeps it): with it, a server doesn't
  see your own PAC3 outfits, dupes or addon settings either, which most players expect to follow them.
  Any server's Lua can list and read all of
  `garrysmod/data`: other servers' files (their names alone say where you've played) and anything else
  kept there. With the pack started with the game, `garrysmod/data` is a link (a directory junction) to a
  folder of its own for each server: `%LOCALAPPDATA%\MeowyClientPack\vault\<server>` while you're on that
  server, `vault\menu` at the main menu. If the game is on another drive the vault is
  `steamapps\MeowyClientPackVault`. A server only ever sees its own folder: every file path GMod gives Lua
  reaches `data/` through the link, and the vault itself is out of reach of all of them. Joining or
  leaving re-points the link in one step, and no file is moved while the game runs, so a file the game
  keeps open (a `.gma` a server mounted from `data/`, say) can't hold a switch up. If you look in
  `garrysmod/data` in Explorer, you see the folder it points to right now; the others are in the vault.
  The first time, your existing `data/` (PAC3 outfits, AdvDupe2 dupes, addon settings) becomes the main
  menu's folder, `vault\menu`, so the main menu, singleplayer and games you host still see it, and no
  server does; each server starts with an empty folder of its own. (1.7.0 kept it apart instead, in
  `vault\before-sandbox`, where nothing saw it. On a 1.7.0 install, 1.7.1 merges that into `vault\menu`
  once at start, never overwriting: on a name clash both are kept, and the copy from before the pack
  becomes `name.before-pack.ext`. The console says so.) Uninstalling puts your files back. A connection that isn't a plain
  `a.b.c.d:port` (a Steam P2P game, say) gets a shared folder of its own (`vault\p2p`, `vault\other`),
  never the main menu's files; singleplayer and hosting a game yourself use the main menu's. The folder is
  chosen from the game engine's own connection, never from anything a server prints. After a crash, the
  next start points the link back at the main menu's folder, even when the pack itself is skipped (safe
  mode, or the skip after a crash at start-up): the start-up stub does that part on its own. The switching
  only runs while the pack is started with the game, though: in a session where it isn't (safe mode, the
  skip after a crash), every server sees the main menu's folder, and after a Steam "Verify integrity of
  game files" removed the start-up line, whichever folder the link last pointed to. Links need an NTFS
  drive; on another kind (FAT32, exFAT) the pack puts your own files back in a plain `data/` and every
  server shares it. `meowy_data_sandbox 0` turns it off (every server sees the main menu's folder, with
  your own files), and `meowy_data_sandbox_status` says where `data/` points. Servers can't switch it off
  for you (see *Settings*).
  - **What it doesn't separate:** only `garrysmod/data` is per server. A server's Lua can still read
    what other servers left in places the game shares between them: the client `sql` database and
    cookies (`garrysmod/cl.db`), and maps and files downloaded from other servers (`garrysmod/download`).
    So it stops servers reading each other's `data/` files, not every trace of where you've played.
- **A server still starting up.** A server that just restarted turns joins away for a moment while it
  builds its Lua pack ("The server is still starting up. Please try again in a moment.", from gluapack).
  Whatever started the join, the pack joins that address again 5 s later, at most 8 times in a row
  (a streak older than 2 minutes starts over), and says so in the console. Not while a rejoin (below)
  is running: that retries by itself.
- **Stay connected through drops** (1.6+). Once, at the main menu, the pack asks "Stay connected through
  drops?". Nothing changes unless you say yes. Then:
  - Garry's Mod waits 60 seconds for a dropped connection to come back instead of 30 (`cl_timeout 60`).
    Your previous value is saved and put back when you turn it off (unless you changed it yourself since).
    The game saves it to `config.cfg` when it closes normally; if it's lost (a crash, a config file), the
    pack sets 60 again at the next start, unless you've set a value of your own. The pack never rewrites
    `config.cfg` itself.
  - If you're disconnected anyway, the pack rejoins the server you were on: "Reconnecting to the server..."
    (or "to Meowy Network"), with **Cancel**. From 1.8.1 that is any server whose address is a public
    `a.b.c.d:port`, never a LAN, loopback or P2P one. On a server that isn't ours it rejoins by itself at
    most 3 times an hour; after that the card only offers **Rejoin now**. A restart notice counts only from
    our own server. On Meowy Network, what the server gives back is its own rule: after a real
    drop (it saw you frozen for 10 seconds or more) while you were alive, and only if you're back within
    3 minutes, at most 3 times an hour and 10 a day. Your job comes back through the normal job limits
    (vote and mayor jobs never do). Your weapons, health and armor come back only if you weren't in a
    fight in the last 20 seconds and weren't restrained or downed. Jail and wanted time are always kept.
    Nothing comes back after a server restart (the pack still rejoins).
  - Only to the server the game was really connected to (the engine's own connection, as everywhere else in
    the pack), never to an address from a message or a server's Lua. Whether to rejoin is decided only from
    the game engine's own view of the connection, checked every frame: if the engine says the server had
    gone silent (timing out, nothing received for 10 seconds or more) when the connection ended, it was a
    drop. If packets were still arriving (a kick, a ban, quitting, a map change), it never rejoins. No
    message or console text is read for this.
  - A planned restart: just before restarting, our server tells the pack (`meowy.ExpectRestart`, which only
    works while you're on our server). If the connection then ends within that time and the server goes
    down (stops answering), the pack waits for it to come back and rejoins. If it's still answering 15
    seconds after you left, it wasn't the restart (you disconnected, were kicked or joined another server):
    nothing is rejoined, shown or offered.
  - Before each join it asks the server whether it's up (the same query as the server list). Tries come
    at about 2, 4, 8, 15 and 30 seconds (+-30%), then every 30; it gives up after 3 minutes (5 when the
    server is restarting) or after 3 joins in a row that failed, and doesn't try again until you've been
    back in the game. It never stores or sends a server password.
  - The server check is the pack's own query, not Steam's, so it works while Steam is still logging back on
    after the same drop. If the server is up but Steam isn't yet, the card says "Waiting for Steam to
    reconnect" and it joins the moment Steam is back (up to 5 minutes from the drop).
  - If it gives up (no answer in time, or joins that kept failing), the card stays with **Rejoin now** for one
    more try by hand. Not after a kick, a ban, a password or your own Cancel.
  - After a crash while you were on Meowy Network, the next start shows "Rejoin Meowy Network?". It
    only joins when you click **Rejoin**.
  - After a crash on any other public server, the next start shows "Rejoin the server?" with its name
    and address, also only on a click. The address is the game's own connection (never a LAN, loopback
    or Steam P2P one) and is kept in `%LOCALAPPDATA%\MeowyClientPack\on_server.txt` only while you're
    on that server. Automatic rejoin stays for Meowy Network.
  - **Meowy settings** in the main menu's list, after Options (or `meowy_settings` in the console)
    opens the pack's settings to change your answer.
- **Continue where you left off.** The main menu's list gets **Continue** above Start New Game, with the
  last server you got into the game on (any server) and how long ago. One click joins it (or
  `meowy_continue` in the console); nothing joins on its own, and it isn't shown while you're in a game.
  The address is the game's own connection, kept only for a public `a.b.c.d:port` (never a LAN,
  loopback or Steam P2P one), in `%LOCALAPPDATA%\MeowyClientPack\last_server.txt`; the server's name is
  only ever shown as text. Turning it off in Meowy settings (or `meowy_menu_continue 0`) also forgets the
  server, and none is kept while it's off.
- **Your servers on the main menu.** A card at the bottom right of the main menu, out of game only:
  - Meowy Network's live player count and map;
  - servers your Steam friends are playing on (the game's own friends server list: servers only, no
    friend's name is read);
  - your favourites, busiest first;
  - the servers you played on lately, newest first, with when.

  **Search** at the top of the card looks through every server in those lists (name or map), not just
  the ones shown; the search happens on the page, so nothing you type is sent anywhere. `/` jumps to it,
  the arrow keys move, Enter joins the marked server, Esc clears.

  Each row is the server's own answer (name, map, players without bots, ping); one click joins it, and
  nothing joins on its own. `meowy_home` lists the rows numbered, and `meowy_home_join <n>` joins one.
  - **Lists:** the game's own favourites and history, asked with the game's own server query, at most
    once a minute while the card shows. The server list's player-count checks aren't run for it.
  - **What's left out:** only public `a.b.c.d:port` addresses are shown, never LAN, loopback or Steam
    relay (`169.254.x.x`) entries. Favourites that don't answer are counted under the list, not listed.
  - **Safety:** names are only ever shown as text; a click sends the page's row number, and the
    address comes from the pack's own list.
  - **Turning it off:** in Meowy settings, or `meowy_menu_home 0`.
- **Menu text size.** Garry's Mod draws its menu at the same pixel size on any screen, so it's small at 1440p
  and tiny at 4K. The pack zooms the whole menu page: Auto is the screen height over 1080, so 100% at
  1080p, 133% at 1440p and 200% at 4K. Or pick 100–200% in Meowy settings (`meowy_menu_scale`, 0 =
  auto). It covers the main and Escape menus and every screen in them (Find servers, New game,
  Addons and the rest). The pack's own windows already scale with the screen. The zoom is set when it
  changes and when the page reloads (a language change does), out of game.
- **What the pack sends the menu page.** Its scripts (the home screen, the Home and Escape cards, the menu
  entries) go into the page once each time it loads, and after that only what changed: the home lists
  when they change, Continue when it changes, and the Escape card's ping, loss and time on their own at
  most every 2 seconds (ping to the nearest 5 ms), so the card isn't redrawn for them.
- **Meowy home screen (on by default).** The pack's home in place of Garry's Mod's main screen ("Meowy home
  screen" in Meowy settings, `meowy_menu`). It has:
  - **Continue**, and your servers, as on the card below;
  - **one search box** (`/` to get to it) for your servers, installed maps, subscribed addons and settings.
    A map opens Start new game with that map chosen, an addon opens Addons, and a setting (by its name or
    what it covers, like "volume") opens Options or Meowy settings;
  - **Garry's Mod's news**, the latest three, from its own feed, opened the way Garry's Mod opens them;
  - **Find servers, the pack's own:** everything Garry's Mod's server browser does, faster, and more.
    - **Lists:** Internet (straight from Steam, as in Find servers above: the servers with players
      first, then the empty ones), Favourites, History (the last visit first), Local network and
      Friends (servers your Steam friends are on). Each list is kept while you look at another.
    - **Gamemodes first** (Internet): each with its players and servers, sorted by players, servers or
      name, filtered by category (click once: only it, twice: hide it), with a search, **Install** for
      a gamemode you don't have, and **Every gamemode** for all the servers in one list.
    - **Servers in columns:** name, map, players, ping and ranking (and the gamemode in a list of
      every gamemode). Click a header to sort by it, again to turn it around; the default is Garry's
      Mod's own ranking. Rows show the favourite star (a click adds or removes it), region flag,
      password, an outdated or newer version, your last visit, missing maps in red, and the honest
      server list's `VERIFIED` / `FAKE - 12 real` / `UNVERIFIED` (a fake shows its real count).
    - **Filters,** kept between starts: not full, has players, no password, not outdated, players from
      and to, ping at most, and regions (each flag: only these, never these, or either).
    - **A server picked** (a click): its details, the map's picture if you have it, and its players
      with their score and time, asked again every 10 seconds (the honest list's own query, which
      also reads lists some servers hide from Garry's Mod's). **Join**, its password, **Join when a
      slot opens** for a full one (asked every 5 seconds), the favourite, **Copy address** and the
      gamemode's **Workshop page**.
    - A double-click or Enter joins, right-click copies the address, Up and Down move, Esc goes back.
      Favourites has **Add a server**: an address, with or without its port. Servers on Garry's Mod's
      blacklist are left out, as its own browser leaves them out. "Garry's Mod's list" opens the
      game's own browser.
  - **the usual links:** Start new game, Addons, Dupes, Saves and Demos are Garry's Mod's own screens.
    Options, Meowy settings and Quit work as usual, and Garry's Mod's bottom bar (Problems, games,
    language, gamemode) stays.

  How it works:
  - **Inside Garry's Mod's own menu page:** nothing is reloaded. While it's on, a style rule hides the
    main screen's list and news, the pack's home takes their place, and the links are the page's own
    screens, so going there and back is instant. When the page has just loaded (the game starting, a
    language change), the home goes in on the next frame, so Garry's Mod's own list doesn't flash first.
  - **In game:** the Escape menu is Garry's Mod's, with the server card.
  - **What it can do:** every server's text is shown as text. The home asks the pack for anything only
    through `meowy.post(kind, value)`, a fixed list of message types (join a row, Continue, Options,
    Meowy settings, Quit), each with its value checked.

  **Use Garry's Mod's menu** at the bottom switches back for the rest of that start; `meowy_menu 0`
  turns it off. `meowy_menu_status` says which is showing, and why. While it was a preview most players got
  `meowy_menu=0` saved without choosing it (every setting is saved when any one changes), so it's turned on
  once for everyone when this version first starts; turning it off after that sticks.
- **Server card in the Escape menu.** In game, the same spot in the Escape menu shows the server you're
  on, any server, plus three quick settings:
  - **The server:** its name, map and players (its own answer, asked at most every 30 seconds while
    the menu is open).
  - **The connection:** ping, packet loss and time here, read from the game engine's own connection.
    Ping is shown the way `net_graph` shows it.
  - **Buttons:** **Reconnect** (`retry`), and **Copy** for the address.
  - **Quick settings:** sliders for master volume (`volume`), voice volume (`voice_scale`) and field of
    view (`fov_desired`, 75 to 100).

  The address and the server section show only for ours or a public `a.b.c.d:port` (LAN, Steam P2P and
  singleplayer get the sliders alone). The page can only send a slider's row number and a number back;
  which convar, and its range, is the pack's own list. `meowy_server_now` prints the engine's reading.
  Off in Meowy settings, or `meowy_menu_escape 0`.
- **PC doctor** (1.6+). A tab in the pack's settings (and `meowy_doctor` in the console) with tips for
  the usual reasons the game runs slowly. It changes no Windows or game setting and nothing it finds
  leaves your PC; the only thing it can delete is what the Clear buttons under Storage say.
  - **Which web browser the game has.** The report says whether the game's built-in browser is the one
    Garry's Mod ships or GModPatchTool's replacement (the other widely used client tool), with its
    Chromium version. It's told apart the way GModPatchTool's own example does: the page is asked
    whether it can play H.264 video, which the stock browser can't. Nothing is changed either way.
  - **Storage.** What the game's folders take on disk, at the bottom of the tab and under
    `meowy_storage`: Steam's Workshop items for the game, the game's cache (`garrysmod\cache`), what
    servers sent (`download`, `downloads`), the `addons` folder, addons' saved data, crash dumps and
    the pack's own folder, each with its size and file count and whether it comes back by itself; then
    the free space on the game's drive. File sizes are added up on a background thread (under a second
    for tens of gigabytes; links and junctions aren't followed), at most once a minute. The block fills in
    by itself when the measuring is done. Nothing is
    opened, moved or deleted by the measuring: it only tells you where the space went.
  - **Clearing what refills by itself.** Under the storage list, a button each for the game cache,
    server downloads (`download` and `downloads`) and old crash dumps (all but the three newest crashes, each a dump and its report, in `crashes` next to `garrysmod`), with
    the size it would free. The first click only arms the button ("Click again to delete 8.3 GB", for
    eight seconds); the second deletes. Files go for good, not to the recycle bin. A file the game has
    open stays and is counted, links and junctions are never followed or removed, and nothing outside
    those three folders of the game's own `garrysmod` folder is touched. It refuses while you're on a
    server or joining one. Afterwards the tab says what went and measures again. The game and its
    servers fetch these files again when needed, so the next join to each server is slower once.
    The game cache's `workshop` folder (the game's unpacked copies of legacy Workshop items) is neither
    counted in the cache's size nor cleared: unpacking them again cost 1.5–7 s on the next join.
  - **Which GPU draws the game.** It lists your graphics adapters (with Windows' own "high performance"
    and "power saving" ranking) and reads how much GPU time Windows has charged to the game on each one,
    the same numbers Task Manager shows per process. If the game is on the integrated GPU while a
    stronger one is there, it says so and offers a button to Windows' Graphics settings, with the steps.
    The pack doesn't set the per-app GPU preference itself: that's your Windows setting.
  - **Power:** on battery, battery saver, and Windows' power mode ("Best power efficiency").
  - **Multicore:** `gmod_mcore_test` and `mat_queue_mode`, with the command to type if it's off. Since
    1.8.0, when it's the pack's (see *Multicore rendering on by default*), the tip points to Meowy
    settings instead: turned off there, turned off by its crash guard, or turned off since by a server or
    a config file.
  - **32-bit game:** how to switch to the 64-bit branch (Steam, Properties, Betas).
- **Windows notifications while you're alt-tabbed** (1.5+). When something happens to you in the city
  and the game isn't the window in front, Windows shows a notification ("Your printer is under
  attack.", "Staff replied to your ticket."), the game's taskbar button gets a small badge and flashes
  until you're back, and clicking the notification brings the game to the front.
  - The words are the pack's own, built into it for each kind of event. The server only says which
    kind; nothing it sends is shown, so a notification never has names, amounts or links in it (they
    can appear on your lock screen).
  - At most one of each kind every 10 seconds and 20 an hour. Windows' Do Not Disturb and its
    per-app notification settings apply as to any other app.
  - The installer adds **Meowy Client Pack** to your Start menu (it starts Garry's Mod through
    Steam): Windows only shows notifications from an app it has a Start-menu entry for. Without it
    (say, a manual install) they show as a tray balloon instead. Uninstalling removes it.
  - Only while you're on a Meowy Network server. Our server can switch them off for you
    (`meowy.SetNotifyEnabled(false)`, kept in `notify.txt`); a switch for it in the game's settings
    comes later.
  - New kinds of notification don't need a new pack (1.6+). Our server hands the pack a list of
    kinds and their words, signed with Meowy Network's own key. The list is signed on our own PC; the
    key isn't in any repository or on the game server, which only has the signed list. The pack
    checks that signature against the key built into it and never takes an older list, so no other
    server or addon can change what a notification says. The list is kept as `notify_catalogue.txt`
    and checked again each time it's read.
- **Markers on Steam's game recording.** If you record with Steam (Steam settings, Game Recording), the
  pack adds a marker to the recording's timeline when you're arrested or released, your printer is
  destroyed, you complete a contract, or you become wanted, so you can jump straight to the moment
  and clip it in Steam. While the pack's loading screen is up, the join shows as loading on the
  timeline.
  - **On any server**, the bar is coloured by what you're doing: the main menu, a join (loading) and
    playing. A recording's "Playing" parts are then the ones spent in a game, whichever server it was.
  - It uses Steam's own Timeline API from the Steam files Garry's Mod already loads; the pack adds
    no Steam files and nothing leaves your PC. Without recording on, Steam just ignores the markers.
  - The marker titles ("Arrested", "Contract complete") and icons are the pack's own. The server only
    says which kind; nothing it sends is shown.
  - At most one of each kind every 30 seconds and 60 an hour, and only while you're on a Meowy
    Network server.
- What a server's Lua can call (Discord status, crash reports, hardware, skipping the material reload,
  notifications, Timeline markers, `meowy.ExpectRestart`) only works on Meowy Network servers. The DLL
  asks the game itself which server it's connected to and compares that with the addresses built into
  it, so another server can't use it or read anything from it, even by faking its name or address in
  Lua. In singleplayer or on any other server every such call returns `false` and a reason. Everything
  else on this page (the main menu, the server browser, joins, the console and the rest) runs in the
  main menu's own Lua and in the DLL, which no server's Lua can call; servers can reach only the console
  commands and settings described with each feature.
- Windows only for now (32-bit and 64-bit Garry's Mod).

## Added in 1.7.0

- **Settings guard.** When a server changes your saved graphics, network, movement or HUD settings (which
  would follow you to every server), you're asked when you leave: **Keep**, **Put back** or **Always put
  back here**. Changes you made yourself in Options while you were there show too; that's what Keep is
  for. Meowy Network's own servers are never second-guessed (what changes there is your own choice in its
  FPS Booster). `meowy_settings_guard 0`, or its switch in Meowy settings, turns it off.
  - **Each server answers for itself.** A session starts with a join (the snapshot is taken before any
    server Lua runs) and ends a few seconds after you're back at the main menu. Joining another server
    without the menu in between (a party follow, the in-game browser) ends the last server's part: kept
    if it's ours, put back at once if it's on your always list, otherwise asked about later. Parts are
    asked about newest first, each checked for what's still in place only after the newer one is
    answered, so two servers that changed the same setting each answer for their own step.
  - **When the game closes on a server** (a quit or a crash), the game has already saved that server's
    changes to `config.cfg`. The next start asks about them ("3 settings changed while you were on X"),
    8 seconds after start (once `config.cfg` has run) or when a join starts, whichever is first. Then
    only saved settings count, and nothing is put back without asking, even for a server on your always
    list. Putting it back saves `config.cfg` again (`host_writeconfig`). A prompt you didn't answer before
    quitting comes back the same way. Anything over a week old is dropped. The session and the parts
    waiting are kept in `settings_guard_session.txt`.
  - **The always list** is kept in `settings_guard_always.txt`, not in a setting, so no server can read
    which other servers you play on (1.7.0's list is moved there once). Remove a server under Meowy
    settings → Settings guard, or with `meowy_settings_guard_forget <address>`, which works only at the
    main menu and after you confirm in a prompt.
- **`config.cfg` backups.** One copy of your `config.cfg` per start (when it changed), the newest 10 plus one per earlier day
  (14 days at most), in
  `%LOCALAPPDATA%\MeowyClientPack\config_backups`. `meowy_settings_backups` lists them and
  `meowy_settings_restore <n>` puts one back, but only at the main menu (up at least 2 seconds, no join
  running) and only after you confirm in a prompt there: any server's Lua can run the command, but not
  click. Put back first saves your current settings (`host_writeconfig`), writes the chosen copy to
  `garrysmod\cfg\meowy_restore.cfg`, then makes a backup of your current `config.cfg`, then runs the
  copy. `meowy_restore.cfg` ends with `meowy_restore_done`, and is deleted as soon as the game has run
  that line, so after the rest; or after 30 seconds if it hasn't, or at the next start if the game
  closed in between.
- **Sound follows the default device.** Plug in headphones mid-game and the game's sound moves to Windows'
  new default device (the pack runs `snd_restart` when Windows says the default changed).
  `meowy_audio_follow 0` turns it off. The PC doctor also has a microphone section (Bluetooth hands-free
  mode, two microphones). Watching starts on a thread of its own without holding up the menu, so a slow
  Windows audio service at start no longer turns it off for the session.
- **The mouse stays in the game while you aim.** In windowed or borderless mode, while the game is in front
  and the cursor is hidden, the cursor is kept inside the game window (Windows' `ClipCursor`), so a fast
  flick can't click another window. It's free whenever a cursor shows and on alt-tab.
  `meowy_mouse_confine 0` turns it off. It checks 40 times a second only while the game is in front, 4 times
  a second while another window is, and not at all while it's off.
- **The loading screen on other servers.** Servers without a loading page of their own get a neutral
  version of the pack's screen: the server's name and map, each stage's time, and an estimate from your
  earlier joins there (kept per server on your PC). Servers with their own loading page keep it.
  `meowy_loadingscreen_everywhere 0` keeps it to Meowy Network, `2` shows it on every server.
- **Join priority and idle savings.** While a join loads, Windows is asked not to slow the game down even
  when it's in the background (`meowy_join_boost 0`). At the main menu, the loading screen's page is
  unloaded after two minutes in the background or once you're in game, and the menu's frame rate is capped
  while the game isn't in front (`meowy_idle_savings 0`). The pack changes `fps_max_menu` and
  `fps_max_nofocus` only for a while; your own values are kept in `cvar_restore.txt` and put back at the
  next start, and again for 30 seconds after it if `config.cfg` runs later and changes them, until they
  hold. Where 1.7.0 left `fps_max_menu` at its cap of 15 with nothing kept, 1.7.1 puts the game's
  default back once (noted in `repairs.txt`); a fresh install never touches a 15 of your own.
- **A map's compressed files, unpacked once.** The pack unpacks a map's compressed files ahead, on spare
  cores, instead of on every read. `meowy_pak_cache 0` turns it off.
  - Garry's Mod's `CZipPackFile::ReadFromPack` (in `filesystem_stdio.dll`) unpacks a whole LZMA entry on
    every read. The pack points that one call at its own cache: it changes the call's 4-byte target in
    memory, and on 64-bit adds a 14-byte jump to the cache within reach of it. It finds the call by its exact
    instructions and changes nothing if anything differs. The patch goes in at the first join and stays
    for the session; outside a join it passes every read straight through, and the cache (256 MB on
    64-bit, 64 MB on 32-bit) is emptied when the join ends.
  - Worker threads read ahead from the map's pak (`garrysmod\cache\map_pack.bsp`). An entry whose sizes
    can't be real is skipped, and if memory runs out the workers stop and the join goes on.
  - There's one worker per physical core beyond two (at most 6, 3 on 32-bit), so they don't run on the
    main thread's own core. The game's reads never wait while a worker copies or frees an entry, and
    the cache's memory is freed on a background thread when the join ends.
- **Signed updates.** The pack checks `meowynetwork.com/pack/v1/release-stable.txt` a minute after start and
  every 6 hours. A new version is used only if Meowy Network's release key signed the document and the
  file's SHA-256 matches, and only while the document hasn't expired, Meowy Network's policy allows that
  version and this install is in its rollout (picked with a random token that never leaves your PC).
  Only this architecture's DLL is downloaded, into `%LOCALAPPDATA%\MeowyClientPack\bin\<version>`, and
  the start-up stub starts it the next time the game opens, never mid-session. **Updates need "Start with
  the game"** (see above): only that stub switches versions.
  - **The way back:** if the game closes while a new version is starting (before the pack has finished
    loading), in its first two starts, the version is marked bad and the previous one loads. A crash
    later in a session (during a join, say) doesn't count: that version stays until Meowy Network
    revokes it with the kill switch, and then the stub loads the one before.
  - **No downgrades or replays:** every release document has a seq, and each architecture keeps the
    highest it took (`state\release_seq_<arch>.txt`), so the 32-bit and 64-bit game update on their own.
    1.7.0's shared `release_seq.txt` isn't read any more. The same document is taken again only when this
    architecture's copy of its version is missing or doesn't match its hash (the 1.7.0 launcher could
    delete it); an older one never is. Clean-up keeps both architectures' versions.
  - The Meowy Launcher does the same checks while the game is closed. Only installs made with 1.7.0's
    installer or later can update. Running the installer always makes its own version the one that loads
    (see *Installing again*).
  - **Out of the way of the game:** a check due while a join is loading waits until it has loaded
    (looked at every 30 seconds). The check runs below normal priority, and the download, its write and
    its SHA-256 at Windows' background disk priority. A download that doesn't arrive whole, or takes
    more than 10 minutes, is dropped and tried at the next check.
  - `meowy_updates 0` turns updates off everywhere. Every check (the pack's, mid-session too, and the
    launcher's) reads it first, also when the running version is revoked or too old, so after it's set
    nothing contacts the site or downloads. A version already downloaded waits: the stub starts no
    downloaded version it hasn't started before while updates are off. A version already running stays.
- **Meowy Network's kill switch.** At start and every 30 minutes the pack fetches a policy signed by Meowy
  Network (`meowynetwork.com/pack/v1/policy.txt` and `.sig`), and the launcher does the same. It can switch
  off one feature, one version (or every version below a minimum) or the whole pack, for example while a
  crash is fixed. From 1.9.0 it can also switch a feature off on one build of Garry's Mod only
  (`off_build 261112/x86-64 meowy_fast_fonts`), so a speed-up a game update broke can be parked for the
  players on that build while everyone else keeps it; older versions of the pack skip that line. Your
  own settings are kept and come back afterwards. `meowy_policy_status` shows the
  policy in effect. The 30-minute check waits while a join is loading, and the `.txt` and the `.sig`
  are fetched back to back over one connection.
  - **Without "Start with the game"** the pack is loaded only when you join Meowy Network, and the game
    frees it again when you leave. Then each join fetches the policy once, with no 30-minute repeat, on a
    thread that keeps the pack loaded until that fetch is done.
  - **Each join** also reads the kept policy again (the launcher may have kept a newer one meanwhile), but
    only when `policy.txt` or `policy.sig` changed since it was last read; otherwise the policy in memory
    is used without touching the files. If the launcher is busy with them, the join doesn't wait more
    than 100 ms: it keeps the policy in memory and reads the files at the next join.
  - **Three signing keys.** The release key is in a TPM chip on Meowy Network's PC: it can't be copied off
    it and needs a PIN on every use. It may sign any policy. The ops key (meant for automatic pauses by
    our backend) and the recovery key are password-protected key files, so a copy could still be stolen.
    From those two, the pack and the launcher take only a stricter policy: the pack switched off, more
    features off or versions revoked, a higher minimum version. Their seq must stay below 10^15 (that range is the
    release key's alone) and at most 1000 above the policy you have, and they can't set a notice (only
    keep or drop the one you have). So a stolen copy of either can only switch things off, and the
    release key can always undo that with a higher seq.
  - A policy replaces the kept one only with a higher seq, so an old one can't be replayed.
  - **Before anything loads**, the start-up stub obeys `state\policy.bin` (the pack on or off, the minimum
    version and the revoked versions), written from the verified kept policy. The pack at start and the
    launcher when it starts both rewrite it when it differs, so one an older launcher wrote without the
    minimum version or the revoked list heals. They take a shared lock (`Local\MeowyClientPack.Policy`)
    around it and never write one with a lower seq than the one there.
  - **The way back from a bad policy** is `MeowyClientPack.exe --reset-policy` (see *Installing, starting
    and uninstalling*), only when Meowy Network says to.

## Multicore rendering on by default

Since 1.8.0 the pack turns on Garry's Mod's multicore rendering (`gmod_mcore_test 1`) at every start.
It moves part of the game's drawing work off its main thread, which is what holds most PCs back: on
Meowy Network's map a frame took 2.65 ms with it on and 5.30 ms with it off. The game doesn't save this
setting and starts with it off, so without the pack it's off at the main menu, on every other server,
and on Meowy Network until our server's FPS Booster turns it on.

**This changes an engine setting on every server you join, not only on Meowy Network.** It's the same
setting as typing `gmod_mcore_test 1` in the console, and it stays on until the game closes (or a server
changes it).

- **To opt out:** Meowy settings → **Multicore rendering** off (or `meowy_multicore 0` in the Meowy
  console). The pack then sets it back to 0 at once, if it had turned it on, and leaves it alone from
  then on. Servers can't turn the setting back on or off for you (see *Settings*); Meowy Network's kill
  switch can turn it off for everyone.
- **Your own choice wins.** If `mat_queue_mode` is 0 or 1 (you set it yourself; the game's default is
  -1), the pack leaves multicore alone, at start and whenever `mat_queue_mode` changes to one of those
  (Options, a config file). If a config file of yours (`autoexec.cfg`) turns `gmod_mcore_test` off again
  in the first 30 seconds after start, that start keeps it off.
- **It's set at the main menu, before any join,** the menu's own way, so the settings guard counts it as
  your own value, not a server's change. A server that changes it later isn't fought; the settings guard
  and the PC doctor see that as usual.
- **Crash guard,** the same as Meowy Network's FPS Booster's. `multicore_guard.txt` keeps a "running"
  marker with whether multicore was on (the game's own value, whoever set it) and when that start began,
  written at start and cleared when the game closes normally. A session counts as a crash only when its
  marker is still there at the next start **and** Garry's Mod's own crash handler wrote a report
  (`crashes\*.txt` in the game's folder, next to its `.dmp`) after that session began. A marker left
  without such a report counts as a clean session: nothing is counted, and the console says so
  (`multicore: the last session didn't record a clean exit, but Garry's Mod wrote no crash report in it`).
  So a normal quit is never taken for a crash, even if the pack missed it; a game killed while frozen,
  which leaves no report, isn't counted either. Two crashes in a row with multicore on: the pack turns it
  off and tells you at the main menu. If the game then crashes again with it off, multicore wasn't the cause and it goes back on (you're
  told that too). After a second round of two crashes with it on, it stays off. Turning the switch on or
  off yourself starts the guard over. The guard never changes your setting: its "off" is its own, and the
  switch shows off while it lasts.
  - The main menu's Lua gets no dependable "the game is closing" call, so the marker is cleared by the
    pack's DLL as Windows ends the game's process normally (it stays loaded for the menu until then), and
    by the menu's `ShutDown` hook should the game send one. A crash ends the process without that step,
    and the DLL doesn't clear it if the game wrote a crash report during that run. Should neither step
    run on a normal quit, the crash report rule above still keeps it from counting.
- **Meowy Network's FPS Booster** (our server's Lua) used to turn multicore on itself, with its own crash
  guard. On a pack that turned it on at start it now leaves multicore to the pack: the pack tells our
  server's Lua so with `meowy.MulticoreManaged()` (see DEVELOPERS.md). Ticking or unticking it in the
  booster's menu still works as before, and if you unticked it there before, it's turned off again on
  Meowy Network; the pack doesn't turn it back on while you're there (it only acts when its own switch,
  its guard or `mat_queue_mode` changes, never against a server). Without the pack, or when the pack
  left multicore alone (switch off, crash guard, `mat_queue_mode`), the booster does what it did before.
- **PC doctor:** when it's the pack's, its multicore tip points to Meowy settings, not the console.

## Everything it sends and writes

**Over the network** (the pack and the launcher):
- **meowynetwork.com, over HTTPS.** Like any website it sees your IP address. It doesn't log the pack's
  requests with it, and the server index uses it only to guess your rough location for ping estimates.
  The pack's requests share one connection where they can (kept open between requests, HTTP/2 where
  Windows has it), ask for gzip, never follow a redirect, and use only an answer that arrived whole.
  - `/pack/v1/policy.txt` and `.sig` (the kill switch): from the pack at start and every 30 minutes
    (without "Start with the game": once each time you join Meowy Network), and from the launcher every
    30 minutes while the game is closed.
  - `/pack/v1/release-stable.txt`, `.sig` and a new version's DLL (updates): a minute after start and every
    6 hours, and from the launcher while the game is closed; never with `meowy_updates 0` or with "Start
    with the game" off.
  - `/api/pack/index` (Meowy's server index): while Find servers is open, in the game or in the launcher.
  - `/api/pack/servers` (the honest list's verdicts) and `/api/pack/servers/report` (the reports from
    other servers described under *Honest server list*; `meowy_serverlist_reports 0` stops them). Since
    1.7.2 each report also carries a Steam ticket made for Meowy Network, so the site can ask Steam which
    account sent it and count each account once; it keeps only a salted hash of the account, in memory,
    for 6 hours.
  - The loading page (`pack-loading.html` and its files, through WebView2): loaded at start and kept
    hidden. On Meowy Network it sends your SteamID64 to `/api/player-loading-info` for your name and
    avatar.
- **Game servers,** with the game's standard server queries (the ones the server browser makes): server
  details for the home card, the home screen's lists, the Escape menu's card and the launcher's window,
  player lists for the honest server list, the `meowy_content` rule of a server you point at or pick, and,
  before a rejoin, whether the server is up.
- **Steam,** through the game's own `steam_api`: the server list, parties (a lobby and two Rich Presence
  keys), Workshop downloads, Timeline markers, and a ticket for Meowy Network with each server-list
  report (Meowy Network then asks Steam whose account it is; see *Honest server list*).
- **Discord,** only the Discord app on your PC, over its local pipe, while you're on Meowy Network. Discord
  then shows your job, the player count and how long you've played to everyone who can see your Discord
  activity, not only friends. Meowy settings → Discord status on Meowy Network (`meowy_discord 0`) turns
  it off and clears what Discord shows at once.
- **Meowy Network's game server,** over the game's own connection, when you join it: the Lua part of
  crash reports from crashes on Meowy Network only, and your hardware description (see the top of
  *Feature by feature*).

**On disk:**
- **In `%LOCALAPPDATA%\MeowyClientPack`:**
  - settings: `menu_settings.txt`, `settings_guard_session.txt`, `settings_guard_always.txt`,
    `cvar_restore.txt` (values the pack changes for a while), `repairs.txt`, `startup_off.txt`,
    `multicore_guard.txt` (multicore rendering's crash guard), `dxvk_guard.txt` and `dxvk_boot.txt` (the Vulkan renderer's),
    `config_backups\`;
  - start-up: `boot.lock` and `recover.lock` (for a moment), `state\` (the kept policy, `policy.bin`, the
    update pointers and floors, `install_token`), `bin\<version>` (downloaded versions);
  - loading screen: `join_times.txt`, `join_times_servers.txt`, `last_join.txt`, `css_scale.txt` and
    WebView2's profile;
  - staying connected and Continue: `resilience.txt`, `on_server.txt`, `last_server.txt`,
    `meowy_crashes.txt`. These, `menu_settings.txt`, the settings guard's two files, `repairs.txt`,
    `multicore_guard.txt`,
    `cvar_restore.txt` and the console's history and pins are written whole (a temporary file, then renamed over the old one) but not forced to the
    disk at once: they survive the game crashing, and many are written while a join loads. The
    policy, the update pointers and the `config.cfg` backups are still flushed to the disk;
  - notifications: `notify.txt`, `notify_icon.png`, `notify_catalogue.txt`;
  - joins and servers: `joins\` (pre-warm), `pings.json`, `serverlist.log`;
  - the console: `console_history.txt`, `console_pins.txt`, `logs\`;
  - `vault\` (each server's `garrysmod/data`, unless the game is on another drive), `launcher\` (the
    launcher, its settings and log) and `uninstall\` (a copy of the installer, for Windows' list of apps).
- **In the game's folder:** the start-up line in `lua/includes/menu.lua`; `garrysmod/data` as a link
  into the vault; `garrysmod\cfg\meowy_restore.cfg`, only for the moment `meowy_settings_restore` puts a
  copy back; the game's own `config.cfg`, saved (`host_writeconfig`) when a settings-guard
  put-back from an earlier run or a restore needs it; from the launcher, the Workshop font cache
  renamed while the game starts; and, with the Vulkan renderer on, the pack's `bin\win64\d3d9.dll`
  shim and DXVK's `bin\win64\dxvk_d3d9.dll` (for a moment after it's turned off, `*.meowy-off`) and
  `dxvk.conf`.
- **In Windows' settings for your account:** the **Meowy Client Pack** entry in installed apps (see
  *From Windows' list of apps*), the launcher's start at sign-in (if chosen), the `meowy://`
  link handler, and the **Meowy Client Pack** Start-menu entry.
- Uninstalling removes all of it, except your `config.cfg`. Each server's
  `data/` files go to `Documents\Meowy Client Pack backup`, and a vault it can't empty, or can't put back
  because Garry's Mod is gone, is kept (see *Uninstall*).
