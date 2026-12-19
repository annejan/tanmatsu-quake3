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
  All 30 maps with 4 bots: 26 load and draw. q3dm11, q3dm12, q3ctf2 and q3ctf3 need more
  hunk or zone.

## Builds

- 1 (2026-12-19): started on the badge at the first try, q3dm17 with bots from `args.txt`.
  The human: "it plays !! 6 to 15 FPS". The log: 7.7 to 10.8 frames/s, both cores 97% busy,
  1.4 MB of PSRAM and 165 KB of internal RAM free, textures 1.9 MB (halved by the low-memory
  rule). About 40 s from start to the map.

## Lessons for the skill

- A headless 32-bit build of the app's own sources (`host/badge`, stubs of 40 lines) gives
  the badge's memory use and found two faults that would have stopped the first boot.
  Badge: no. Belongs: diagnostics.md.
- A game module that is linked in needs its .bss zeroed and its .data set back at each
  load: it counts on a fresh library (`q3_module.ld.in`, `q3_sys.c`). Badge: no.
  Belongs: scaffold/patching.md.
- libjpeg 9 starts with scale_num = scale_denom = 8, not 1. Badge: no. Belongs: storage-memory.md.
