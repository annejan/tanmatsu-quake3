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
- Memory, of 33.5 MB PSRAM: about 7.2 MB static, 11 MB hunk, 1.6 MB zone, 1.6 MB sound,
  1.6 MB triangle lists, 2 MB pictures; the rest, about 5 MB, holds textures. With
  little left, softgl leaves out a texture's largest level.

## Badge protocol

- badgelink only. `badge_claim` with `sd_folders: ["/sd/quake3"]`; release after each test.
- AppFS is often full; the installed apps belong to other sessions. Do not delete them.

## Tests on a PC

- `host/`: the renderer as a library for a normal ioquake3, to compare with a real GL.
- `host/badge/`: the app's engine, 32 bit, headless. Its memory use is the badge's.
  All 36 maps with 4 bots load and draw (34 until build 16). The PC has more heap than the badge: what falls back to the heap must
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
- 14: 16.2 fps. Fast loops for three more blends. 32 maps with 4 bots on the badge, one after
  the other from a .cfg file: no failed texture, at least 0.79 MB of PSRAM free (q3dm15).
- 15: 17.3 fps. The vector unit (PIE) draws pieces of 5 pixels and more, `raster_vec.h`; smoke
  and blood are no longer filtered. After a stall the app goes back to the launcher.
- 16: 17.3 fps. The mixer keeps decoded sound, but 16 places were too few for 21 sounds: no gain.
- 17: 17.6 fps, with 4.4 MB of textures (build 16: 2.5). All maps fit in the PC build with a hunk of 11 MB and a zone of 1.6 MB; a
  full one goes on in the heap. On the badge q3dm11 plays (15 to 17 fps) and q3dm15 has 5.0 MB of
  textures (was 3.1). Sound: 24 places, the decoded samples equal a fresh decode in three PC
  runs; at 17 fps the demo decodes 52% of what it mixes (32 places 44%, 40 places 39%, not
  worth 8 KB each). q3ctf2 is about 1 MB short on the badge ("Hunk_Alloc failed on 357984", back to
  the menu, the next map loads).
- Playtest of 17, q3dm0, 1.5 minutes: "it looked great and felt OK". 10 to 20 fps, once 6.9; no
  errors, at least 1.5 MB of PSRAM free in the map. Left by the menu. Sound smooth, no light blue blinks; the missing
  triangles below were not noticed.
- Open: the first 5 to 10 s of q3dm0 dropped 66316 triangles, none after. The frame in the log
  had 17999 vertices, the limit (MAX_POS, MAX_ATTR in `softgl_int.h`). Build 14 had it too.
- Release build of 17 (revision 18 on the badge), played before v0.1.0: the game, the cinematics
  and the demo from the menu work, and Exit goes to the launcher. The demo takes 64 s; a key,
  also one pressed while it loads, stops it, as in the original. Played with a USB mouse.
- 19 (branch network, debug build 2.2 MB, 34 AppFS pages): the badge plays on an unmodified ioq3
  server on a PC in the same network, 4 bots on the server: 16 to 38 fps, ping 11 ms in the
  game. Joining the Wi-Fi takes 7.3 s and 25 KB of internal RAM; linking Wi-Fi costs 58 KB more
  at the start (235 to 177 KB free). 43 KB free in a game, steady over 9 minutes. The human: smooth, shots
  hit. A match's end and the next match work; a change of map is tested in the PC build only.
- 20 (branch network): the server browser lists internet servers, and the human played on a public
  one: "going great". 9 to 20 fps, median 14; at least 33 KB of internal RAM and 1.7 MB of PSRAM
  free. A server with a map that is not on the card gives "Couldn't load maps/..." and the menu.
  Hosting works in the PC build (two badge engines, search and join), not tried on the badge.
- 29913 triangles were dropped in that game. Only `MAX_ATTR` (18000) was full: on 36 maps with
  8 bots, 85874 frames, the most was 20506 attributes, 12748 positions and 6199 vertices with a
  second texture. Limits now 24000, 15000 and 8000, for 40 KB more.
- 22 = 0.2.0 (release build 2021696 bytes, 31 pages): the human: no key screen with q3key copied, the
  Wi-Fi message shows, an internet game "played great", single player sounds great, exit works.
  Benchmark 17.5 fps, 0 triangles dropped. Hosting on the badge: a PC in the same network joined,
  21 to 24 fps with 3 players, 43 KB of internal RAM and 2.6 MB of PSRAM free.
- 0.2.1: the id logo at the start had sound and no picture, seen by the human. Patch 0005 left the
  video slots at FMV_EOF after it freed their memory, and CIN_SetExtents refuses such a slot: the
  video was drawn at 0x0. Videos after a map had it too. In the menu they worked, because the
  intro had reset the slot. Earlier checks used com_introplayed or a map and never saw the start.
- Network, open: servers with sv_pure 1 refuse the client (the game code is linked in, not read
  from pak8.pk3). The search for servers in the own network finds
  none here: the badge reports no send error, a PC in the same Wi-Fi gets its direct getinfo and
  the badge gets the answer, but none of its broadcasts arrive. The human says the router filters
  them; not proved. The same search works between two badge engines on a PC.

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
- The P4's vector instructions (PIE) work from C with inline assembly and GCC 15's default
  -march of ESP-IDF 6: addresses must be in x8 to x15 (constraint "cr"). 565 times a light for 8
  pixels: 6 cycles a pixel, C 29. Keep a twin in C and compare them on the badge
  (`vec_test.c`). esp_random() waits 14 us a word: not for such a test. Badge: yes.
  Belongs: symptoms/6-slow.md.
- A stall detector that restarts the app makes a loop when the stall is in the start. Note it in
  RTC memory from a shutdown handler, and go to the launcher in the next start (`main.c`,
  on_restart()). tanmatsu-port-kit could do this itself. Badge: yes. Belongs: diagnostics.md.
- A cache of the last N things that each frame walks in the same order is worth nothing when the
  frame has N + 1: the oldest place is the one needed next. Keep the places of the last frame.
  Badge: yes (no gain in the profile). Belongs: symptoms/6-slow.md.
- Quake III takes 32 commands from its command line and drops the rest, `+quit` too: use +exec.
  Badge: yes. Belongs: playtest.md.
- The bot library reserves 32 areas for each link between areas and a table of travel times:
  1 MB on most large maps, 3.4 MB on q3ctf2, for a few KB. Badge: yes. Belongs: storage-memory.md.
- A test with a smaller memory budget must print the budget it got: a minimum in the engine had
  raised it. Badge: no. Belongs: storage-memory.md.
- Wi-Fi power save makes a ping of 30 to 830 ms; after esp_wifi_set_ps(WIFI_PS_NONE) over
  ESP-Hosted it is 4 to 17 ms, with peaks of 90. Source: main/wifi.c. Badge: yes. Belongs:
  symptoms/4-hangs.md.
- badge_recover on a running game leaves a crash record (an assert in IDLE0): the next start only
  reports it and goes to the launcher. Start the app twice. Badge: yes. Belongs: diagnostics.md.
- One scan over ESP-Hosted can miss most networks (4 found where 16 were, the stored one missing):
  scan again until a stored network is found, at most 3 times. Source: main/wifi.c, find_network.
  Badge: yes. Belongs: symptoms.md.
