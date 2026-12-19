# Quake III Arena for Tanmatsu

Quake III Arena (1999) on the [Tanmatsu](https://tanmatsu.cloud), the
ESP32-P4 badge of badge.team: the whole game with bots, sound and menus, at
400x240, scaled by 2 to the 800x480 panel.

The badge has no GPU. The engine is [ioquake3](https://github.com/ioquake/ioq3),
as an unchanged git submodule, and its OpenGL renderer draws through
`components/softgl`: a small OpenGL 1.1 in software, for both cores and the
ESP32-P4's vector instructions. The changes to the engine are in `patches/`;
the build applies them to a copy.

Status: plays on the Tanmatsu, with sound, at 10 to 20 frames a second. A fixed
demo runs at 17 on average, heavy views at 7 to 10. A map takes about 20 s to load. On the badge, 33 of
the 36 maps were played with bots; q3ctf2 is too large. Multiplayer works
over the badge's Wi-Fi.

## Game data

Bring your own: the app has no game data. Copy `pak0.pk3` to `pak8.pk3` from
the `baseq3` folder of an installed game (Steam, GOG or the CD with the 1.32
patch) to the SD card, in `/quake3/baseq3/`.

## Keys

| Key | In the game |
|---|---|
| W, S, A, D | Move |
| Arrow keys | Look and turn |
| Space | Jump |
| C | Crouch |
| Ctrl, Enter | Fire |
| Alt | Zoom |
| Shift | Walk |
| Q, E | Previous, next weapon |
| F | Use the item |
| Tab | Scores |

A USB mouse works too: look, the left button fires, the right button zooms. A USB
keyboard is not tested in this game yet. Every key can be changed in Setup, Controls.

## Multiplayer

Set up the Wi-Fi in the launcher's settings first. The game joins the strongest
network that is stored there when you open Multiplayer; that takes about 7
seconds. Then choose a server from the list, or type an address with Specify.
On a public server it ran at 9 to 20 frames a second.

- Servers with `sv_pure 1` refuse the badge ("Unpure Client"), because its game
  code is built into the app and not read from `pak8.pk3`.
- The server's map must be on the SD card: the app downloads nothing. Maps made
  for other mods give "Couldn't load maps/...".
- The Local list depends on the router: some do not pass on the search. Use
  Specify then.
- A game that you start with Create is open to others in the same network.
- New servers may ask for the CD key. Type it in the game, or copy the file
  `q3key` from your own installed game to `/quake3/baseq3/`.

## Building

```
git submodule update --init --recursive
make build DEVICE=tanmatsu           # debug build: log in /quake3/log.txt
make install DEVICE=tanmatsu         # upload over badgelink
make run DEVICE=tanmatsu
```

For tests, the app reads these files in `/quake3` on the card. `volume.txt` works
in debug builds only:

| File | What |
|---|---|
| `args.txt` | More of the engine's command line, for a run with nobody at the badge: `+map q3dm17`, or `+set timedemo 1 +set nextdemo quit +demo four` for the benchmark. The engine takes 32 commands: put more in a `.cfg` file and use `+exec` |
| `volume.txt` | The speaker's volume, 0 to 100 |
| `profile.on` | `0` or `1`: sample that core, and write `profile.bin` at the end |

`host/badge` builds the app's engine for a PC, 32 bits and without a window,
to test maps and memory. `host` has the software renderer as a library for a
normal ioquake3, to compare it with a real OpenGL.

## Licence

The engine is under the GPL version 2 or later, and so is the port. Parts of
tanmatsu-port-kit are under the GPL version 3 or later, and so is the app as a
whole. Quake III Arena is a trademark of id Software; this is not an official
product.
