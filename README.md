# Balatro OGX

Play [Balatro](https://www.playbalatro.com/) on the original Xbox.

Balatro OGX is an unofficial, fan-made port, built on
[Balatro360](https://github.com/dougieprishpreed/balatro360). It runs
Balatro's own game code, so scoring, jokers and seeds work exactly as on
the PC: every joker, deck, stake and challenge, with the music, sound and
Balatro's shader effects redrawn for the Xbox's GPU. **The game isn't
included:** you need your own copy of Balatro for PC.

It runs at about 15 frames a second in a round (faster in menus); making it
faster is the next step. How it works, building it and testing it are in
[docs/OGX.md](docs/OGX.md).

Balatro OGX isn't affiliated with or endorsed by LocalThunk, Playstack or
Microsoft. For the Xbox 360 version it's built on, see
[docs/BALATRO360.md](docs/BALATRO360.md).

## What you need

* An original Xbox that runs homebrew (softmod or modchip)
* Balatro for PC from Steam (Windows, or Mac)
* A way to copy files to the Xbox: FTP, or a dashboard's file manager
* About 250 MB free on the Xbox's hard drive

## Install

1. Download the latest `BalatroOGX-*.zip` from
   [Releases](https://github.com/CouchCoOpRedux/balatroOGX/releases) and
   extract it.
2. Make a folder for the game on the Xbox's hard drive (for example
   `E:\Games\BalatroOGX`) and copy `default.xbe` into it.
3. Copy `Balatro.exe` into the same folder, beside `default.xbe`. To find
   it, right-click Balatro in Steam and choose **Manage > Browse local
   files**. On a Mac, `Balatro.love` from inside `Balatro.app` works
   instead.
4. Start `default.xbe` from your dashboard.

The first start takes a few minutes: Balatro OGX takes the game's files out
of `Balatro.exe` into a `game` folder, converts the music, sounds,
background and flames into forms the Xbox can play, deletes `Balatro.exe`,
and restarts by itself. Later starts take a few seconds.

## Playing

* The game uses Balatro's own controller support: **A** to select, **B** to
  go back, and so on. The **white** and **black** buttons are Balatro's left
  and right shoulder buttons, and the game's button pictures show them that
  way.
* Hold **BACK + START** for a second to return to the dashboard.
* About 15 frames a second in a round, faster in menus. Card motion is
  steadied so cards don't wobble at that rate.
* Seeded runs play out the same as on PC.

## Saves

Your saves are in `E:\BalatroOGX\save`. They use the same format as the PC
version, so you can copy your profiles (the `1`, `2` and `3` folders)
between the two. On Windows, the PC saves are in `%AppData%\Balatro`.

## Updating

* **New Balatro OGX version:** copy the new `default.xbe` over the old one.
  Your game folder, settings and saves stay where they are.
* **New Balatro version:** copy the new `Balatro.exe` beside `default.xbe`
  and start Balatro OGX again; it prepares the game again.

## What's in 1.0.0

* The whole game: every joker, deck, stake, challenge and seed, from your
  own copy of Balatro.
* Music, ambience and sound effects, streamed from the hard drive.
* Balatro's look, redrawn for the Xbox's GPU: the swirling backgrounds,
  Foil / Holographic / Polychrome / Negative editions, debuffs, the score
  flames and the CRT curve.
* Button pictures for the Xbox controller (white, black, Start and Back).
* Steadied card motion and 1.4x description text, for TVs (both can be
  changed in `b360_config.lua`).
* Saves in the PC format, in `E:\BalatroOGX\save`.

## Known limits

* About 15 frames a second in a round (faster in menus); speed is the next
  thing being worked on.
* The CRT effect leaves out the scanlines and bloom glow.
* Mods haven't been tried on the Xbox.

## Settings

Most settings are in Balatro's own options menu. A few extras go in a text
file called `b360_config.lua` in the game folder:

* **Original Xbox:** the `game` folder beside `default.xbe`. The first start
  writes one with every setting listed and explained; remove the `--` in
  front of a setting to use it.
* **Xbox 360:** create it yourself in `balatro360\game`.

It returns a table of settings; keep only the lines you want, for example:

```lua
return {
    B360_SAFE_AREA = 0.92,  -- shrink the picture if your TV cuts off the edges
    F_RUMBLE = 1.0,         -- controller rumble strength; 0 turns it off
}
```

| Setting | What it does | Default | Consoles |
|---|---|---|---|
| `B360_SAFE_AREA = 0.92` | Shrinks the picture to this share of the screen, for TVs that cut off the edges (1 = all of it) | 1 | both |
| `F_RUMBLE = 1.0` | Controller rumble strength; 0 turns it off | 0.5 | both |
| `B360_STICK_DEADZONE = 0.4` | The analog sticks' dead zone, 0 to 0.9 of their travel, for a stick that drifts; `false` for none | about 0.25 | both |
| `B360_STICKS = false` | Analog sticks off; the d-pad still works | on | both |
| `B360_SHOW_FPS = true` | Frames per second in the top left corner | off | both |
| `B360_LOG_PERF = 10` | Writes frame times and memory to the log every 10 seconds | 10 on the original Xbox (in the file first start writes), off on the 360 | both |
| `B360_DESC_SCALE = 1.2` | Size of the description text in popups, the shop and the collection (0.5 to 2; 1 is Balatro's own size) | 1.4 on the original Xbox, 1 on the 360 | both |
| `B360_STEADY_CARDS = false` | Balatro's own card motion, which wobbles below about 25 frames a second; a number from 0.3 to 1 steadies it more or less (lower is steadier) | steadied (0.8) on the original Xbox, Balatro's own on the 360 | both |
| `B360_NATIVE_DRAW = false` | Draws cards, sprites and menus in Balatro's own Lua instead of the C++ copy (slower; the same picture, for checking) | C++ | both |
| `B360_NATIVE_MOVE = false` | Moves cards, text and menus in Balatro's own Lua instead of the C++ copy (slower; the same motion, for checking) | C++ | both |
| `B360_SOUND = false` | No sound: music, ambience and effects | on | original Xbox |
| `B360_TEXTURE_BITS = 32` | Balatro's pictures at full colour depth instead of 16-bit (uses about 10 MB more memory, which the Xbox doesn't have to spare) | 16 | original Xbox |
| `B360_GC_MS = 1.0` | Advanced: milliseconds a frame for Lua's garbage collector | 1.0 | original Xbox |
| `B360_GC_CEILING_MB = 16` | Advanced: Lua heap size (MB) above which it collects everything at once | 16 | original Xbox |
| `B360_MEMORY_RESERVE = 8` | Advanced: below this many MB free, collect in full when the heap has doubled | 8 on the original Xbox, 32 on the 360 | both |
| `B360_FPS = 30` | Frame rate: 60, 30, or `"auto"` (60 while the game keeps up, otherwise a steady 30) | `"auto"` | Xbox 360 |
| `B360_MODS = false` | Plays without mods (see [Mods](docs/BALATRO360.md#mods)) | on | Xbox 360 |
| `B360_MOD_SPEEDUPS = false` | Leaves out Balatro360's own patches to Steamodded | on | Xbox 360 |

Settings for testing and development (profiling, logging, replays) are in
[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) and, for the original Xbox,
[docs/OGX.md](docs/OGX.md).

## Problems?

* **"This needs your own copy of Balatro."** `Balatro.exe` isn't beside
  `default.xbe`, or it isn't Balatro's. Copy it there and start again.
* **The first start takes a few minutes, then the screen goes black.**
  That's normal: the Xbox prepares the game once, then restarts by itself.
* **The edges of the picture are cut off.** Set `B360_SAFE_AREA` (see
  [Settings](#settings)).
* **A cursor appears and drifts across the screen.** A worn analog stick is
  drifting. Set a bigger `B360_STICK_DEADZONE`, or turn the sticks off with
  `B360_STICKS = false` (see [Settings](#settings)).
* **The game stops with an error, or anything else:** please
  [open an issue](https://github.com/CouchCoOpRedux/balatroOGX/issues) and
  attach `log.txt` and `log_prev.txt` from `E:\BalatroOGX`. Errors are
  written there, with where they happened.

## Built with

**Original Xbox (Balatro OGX):**

* [nxdk](https://github.com/XboxDev/nxdk), the open original Xbox
  development kit: its clang/LLVM-based toolchain and lld linker, `cxbe`
  (makes the XBE), pbkit (the NV2A GPU's push buffers), PDCLib, libc++ and
  SDL2 (controllers and sound).
* NVIDIA's Cg compiler (`cgc`) and nxdk's `vp20compiler`, at development
  time only: they compiled the renderer's small vertex program, whose
  output is in the source.
* Python 3, for the build's helper scripts.
* Libraries in this repository: Lua 5.1.5, LuaBitOp, stb, miniz, and for
  exact numbers on the Xbox's CPU, Google's double-conversion, ARM's
  optimized-routines and FreeBSD's `sin`/`cos` via openlibm (see
  [THIRD_PARTY.md](THIRD_PARTY.md)).
* For testing: GCC (32-bit Pentium III-like builds of the game on a PC), a
  software NV2A simulator (in this repository, `make ogx-sim-nv2a`), the
  OpenGL PC build under Xvfb for side-by-side pictures, and Valgrind for
  instruction counts; then a softmodded Xbox on a CRT.

**Xbox 360 (Balatro360):** the open [xSDK](https://github.com/xenosworks/xsdk)
toolchain, [vulkan4xenon](https://github.com/xenosworks/vulkan4xenon),
[glslang-xenon](https://github.com/xenosworks/glslang-xenon) and
[LuaJIT](https://luajit.org).

## Credits

Balatro is made by LocalThunk and published by Playstack. Balatro OGX isn't
affiliated with or endorsed by LocalThunk, Playstack or Microsoft, and this
repository contains none of the game's files.

* Balatro OGX is built on [Balatro360](https://github.com/dougieprishpreed/balatro360)
  by dougieprishpreed, which does the hard part: running Balatro's own game
  code outside LÖVE.
* It builds on an earlier version of this port, whose design notes and
  measurements guided the rebuild ([ogx/recovered](ogx/recovered/RECOVERY.md)).
* It was developed with [Claude](https://claude.ai) (Anthropic's AI) as the
  coding assistant, and tested on a real Xbox.
* Its own code is under the [MIT licence](LICENSE); the other open-source
  code it uses is listed in [THIRD_PARTY.md](THIRD_PARTY.md).

**Developers:** building the original Xbox version, how it works and how
it's tested are in [docs/OGX.md](docs/OGX.md); the shared code and the 360
build are in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).
