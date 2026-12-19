# Notes: Quake III Arena for the Tanmatsu

## The human's answers

- Go for the whole port. The game data is their own Steam copy (`baseq3`, pak0 to pak8).
- The SD card can come in a USB reader for the copy: `/quake3/baseq3/` on the card.

## Decisions

- ioquake3 2d3151f, unchanged submodule; `patches/` go on a copy in the build folder.
- `renderergl1` draws through `components/softgl`, a software GL 1.1: the frame's
  triangles are collected, then drawn in bands of 16 rows in internal RAM by both cores.
- 400x240, RGB565, doubled by the PPA. Textures at most 256x256, `r_picmip 1`.
- cgame, qagame and ui are linked in (`q3_module.cmake`), no QVM.
- No network yet: only the loopback.
- Memory, of 33.5 MB PSRAM: about 7.2 MB static, 12 MB hunk, 3 MB zone, 1.6 MB sound,
  1.6 MB triangle lists, 2 MB pictures; the rest, about 5 MB, holds textures. With
  little left, softgl leaves out a texture's largest level.

## Badge protocol

- badgelink only. `badge_claim` with `sd_folders: ["/sd/quake3"]`; release after each test.
- AppFS is often full; the installed apps belong to other sessions. Do not delete them.

## Tests on a PC

- `host/`: the renderer as a library for a normal ioquake3, to compare with a real GL.
- `host/badge/`: the app's engine, 32 bit, headless. Its memory use is the badge's.
  All 36 maps with 4 bots: 34 load and draw. q3dm11 needs more hunk, q3ctf2 3.5 MB of zone
  for the bots' routes. The PC has more heap than the badge: what falls back to the heap must
  have a limit there too (HUNK_HEAP_MOST).

## Builds

- 1 (2026-12-19): started on the badge at the first try, q3dm17 with bots from `args.txt`.
  The human: "it plays !! 6 to 15 FPS". The log: 7.7 to 10.8 frames/s, both cores 97% busy,
  1.4 MB of PSRAM and 165 KB of internal RAM free, textures 1.9 MB (halved by the low-memory
  rule). About 40 s from start to the map.
  The human left by the menu (Exit Game, Yes) without trouble, and saw one light blue blink of
  the panel (video underflow) in play.
- From build 2 the measure is the demo `four` with `timedemo 1`: 1260 frames, the same each run.
- 2: 10.1 to 10.2 fps. The base line.
- 3: 11.9 fps. Fast loops for the usual blends; sound decoded from any point; no dropped triangles.
- 4: 12.5 fps. Two pixels at a time, an integer depth test.
- 5: 13.3 fps. Opaque triangles near to far.
- 6: 15.3 fps. The sound decoder's table is built once.
- 7: 15.9 fps. 403 busy functions (197 KB) run from PSRAM: the engine's part of a frame went from
  about 36 to 31 ms in the middle of the demo. PSRAM free in the demo: 0.5 MB (was 0.74 MB).
- 8: loops of their own for four common kinds of triangle (measured with build 10).
- 9: curves are stitched within their group only, for a shorter load (measured with build 10).
- 10: 16.2 fps. pk3 files are read without stdio, and the message tree is a table: play starts
  23 s after the start of the app (was 39 s). q3dm7 with bots: out of hunk.
- 11: the renderer reads a map in parts. q3dm7 plays with 4 bots, 17 fps, 0.54 MB of PSRAM free.
  q3dm12 loads, then a joining bot runs the zone out (the error screen, no crash).
- 12: not on the badge. 1.1 MB less in static tables.
- 13: 15.9 fps (noise: +-0.3). Shorter tokens for the bots' scripts. q3dm12 plays with 4 bots,
  8.3 fps in one heavy view (4000 triangles, a fifth of the time in the slow pixel loop).
- 14: fast loops for three more blends. q3dm12: 17.4 fps from another start point, 0.8 MB of
  PSRAM free. Benchmark not run. Waits for the human's playtest: menu, sound, keys, other maps.

## Lessons for the skill

- A headless 32-bit build of the app's own sources (`host/badge`, stubs of 40 lines) gives
  the badge's memory use and found two faults that would have stopped the first boot.
  Badge: no. Belongs: diagnostics.md.
- A game module that is linked in needs its .bss zeroed and its .data set back at each
  load: it counts on a fresh library (`q3_module.ld.in`, `q3_sys.c`). Badge: no.
  Belongs: scaffold/patching.md.
- libjpeg 9 starts with scale_num = scale_denom = 8, not 1. Badge: no. Belongs: storage-memory.md.
- Why build 1 ran at the first try: the engine's own sources had run for hours on a PC with
  the badge's limits (32 bits, 12 MB hunk, 3 MB zone, the same port files), the GL library
  was checked there picture by picture, and a file write, a missing file and a full heap each
  had a message on the card. Badge: yes. Belongs: diagnostics.md.
- What a software GL needs that a real GL hides: the engine's arrays may change after
  glDrawElements(), so a recorded frame copies them, and the texture's parameters too; a
  texture upload must wait for the frame that still reads it; EQUAL needs the same depth value
  from each pass, so every path must compute depth in one way. Badge: yes.
  Belongs: choosing.md.
- Quake III mixes the same 0.15 s of sound again in each frame, on purpose, and its ADPCM
  decoder starts at the head of a 4096-sample block for each sound: 13% of a core. The
  decoder's state stored for each 256 samples lets it start anywhere (patch 0011).
  Badge: yes. Belongs: symptoms/6-slow.md.
- A table "built at the first call" whose test read an entry that is 0 by right was built at
  every call: 31% of a core, and bit-exact, so the PC test passed. Only the profile on the
  badge showed it. Time a new fast path on the PC too. Badge: yes. Belongs: diagnostics.md.
- gcc -O3 made 49 KB of a rasteriser's triangle loop, three times the L1 instruction cache;
  -O2 with a separate set-up function: 19 KB. Badge: yes. Belongs: scaffold/toolchain.md.
- The bits of a float are linear in it while the exponent stays: a 4.12 float depth buffer can
  step as an integer along a piece with one exponent, bit for bit the same for each pass
  (`raster.c`, depth_test()). Belongs: symptoms/6-slow.md.
- `timedemo 1` with `demo four` and `nextdemo quit` in the command line is a benchmark with
  nobody at the badge (126 s at 10 fps). Badge: yes. Belongs: playtest.md.
- A start of 40 s that looks like the SD card can be locks: minizip reads a .pk3's directory
  byte by byte through fread(), and each fread() takes a recursive FreeRTOS lock. 45 to 50% of the
  first 16 s of samples; the card itself took 0.5 s. Read with a buffer of one's own
  (patch 0014). Profile the load too, in slices. Badge: yes (the profile). Belongs: symptoms/6-slow.md.
- A test of a memory budget must run until the last bot has joined and a match has ended: a
  map that played for 600 frames ran the zone out at frame 2000. The peak was in parsing (a 1 KB
  token for each word of each #define), not in what stays. Badge: yes. Belongs: storage-memory.md.
- Quake III's renderer holds the whole .bsp (up to 8 MB) while it fills the hunk. Read the lumps
  in parts, and load the textures before the largest lump. Badge: yes. Belongs: storage-memory.md.
