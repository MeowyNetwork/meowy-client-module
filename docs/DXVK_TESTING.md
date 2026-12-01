# Testing the Vulkan renderer on your PC

The pack's **Vulkan renderer (DXVK)** switch (Meowy settings → Performance) runs Garry's Mod
through Vulkan instead of Direct3D 9. On the PC we measured it on (Ryzen 7 6800H, RTX 3070 Ti
Laptop), our server ran about 26% faster on average, with better lows and no long hitches. It was
slower in singleplayer, though, and we've only tried one PC. Before it can be on for everyone, we
need numbers from other PCs: AMD and Intel graphics especially, and older cards.

It takes about 10 minutes. Nothing is sent anywhere: you send us the file yourself.

## Steps

1. Start Garry's Mod and join Meowy Network.
2. Stand somewhere busy (the spawn is fine) and keep the game window in front.
3. Open the console and run:
   ```
   meowy_bench 60
   ```
   Play as you normally would (walk around, look around) for the minute. When it's done, the
   console prints one line and saves it.
4. Meowy settings → Performance → turn on **Vulkan renderer (DXVK)**. Close the game.
5. Start the game again, join, stand in the same kind of place, and run `meowy_bench 60` again.
6. Do steps 3 to 5 once more each way if you can (off, on, off, on): one run is noisy.
7. Send us the file `%LOCALAPPDATA%\MeowyClientPack\bench.txt` (paste the address into Explorer's
   address bar to find it). Each line has the date, the renderer, the frame numbers, your
   processor and graphics card, and the server.

If the game crashes or won't start with it on, that's worth telling us too. The pack turns the
renderer off by itself after two crashes in a row (even before the main menu) and tells you.

## Reading a line

`... | DXVK (the pack's) | 60 s, 11234 frames: average 187 fps, median 5.10 ms, 1% low 120 fps,
0.1% low 80 fps, 0 over 50 ms, longest 32 ms | <processor> | <graphics card> | <server>`

- **average**: frames per second over the minute.
- **1% low / 0.1% low**: how fast the slowest 1% / 0.1% of frames were (what stutter feels like).
- **over 50 ms / longest**: hitches.
- A line ending in **NOT VALID** had the game in the background for part of the run (the game
  slows itself down then): run it again with the game in front.
