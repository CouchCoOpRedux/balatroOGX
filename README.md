# Balatro OGX

Play [Balatro](https://www.playbalatro.com/) on the original Xbox.

Balatro OGX is an unofficial, fan-made port, built on Balatro360 (below).
It runs Balatro's own game code, so scoring, jokers and seeds work exactly
as on the PC. **The game isn't included:** you need your own copy of
Balatro for PC.

* **Download:** the latest `BalatroOGX-*.zip` from
  [Releases](https://github.com/CouchCoOpRedux/balatroOGX/releases). Its
  `README.txt` covers installing (copy `default.xbe` and your `Balatro.exe`
  into a folder on the Xbox and start it), playing and settings.
* **You need:** an original Xbox that runs homebrew, Balatro for PC
  (`Balatro.exe` from Steam, or `Balatro.love` from the Mac version), and
  about 250 MB on the Xbox's hard drive.
* **How it works, building it, and testing it:**
  [docs/OGX.md](docs/OGX.md).
* **Speed:** about 15 frames a second in a round, faster in menus. Making
  it faster is the next step.

Balatro OGX isn't affiliated with or endorsed by LocalThunk, Playstack or
Microsoft. Everything below is Balatro360's own README.

# Balatro360

Play [Balatro](https://www.playbalatro.com/) on your Xbox 360.

Balatro360 is an unofficial, fan-made port.
**The game isn't included:** you need your own copy of Balatro for PC.

Balatro360 is built with the open [xSDK](https://github.com/xenosworks/xsdk)
toolchain and [vulkan4xenon](https://github.com/xenosworks/vulkan4xenon).

## What you need

* An Xbox 360 that can run homebrew (RGH or ABadAvatar)
* Balatro for PC from Steam (Windows, or Mac)
* A way to copy files to the console: FTP, or a USB drive
* About 150 MB free on the console's hard drive or the USB drive

## Install

1. Download the latest `Balatro360-Xbox360-*.zip` from
   [Releases](https://github.com/dougieprishpreed/balatro360/releases) and
   extract it.
2. Copy its `apps` folder to the root of the console's hard drive (`Hdd1`
   over FTP). If there's an `apps` folder there already, copy `balatro360`
   into it instead. A USB drive works too: copy the `balatro360` folder
   anywhere on it.
3. Copy `Balatro.exe` into that `balatro360` folder, beside `default.xex`.
   To find it, right-click Balatro in Steam and choose
   **Manage > Browse local files**. On a Mac, `Balatro.love` from inside
   `Balatro.app` works instead.
4. On the console, start `default.xex`.

The first start takes longer: Balatro360 takes the game's files out of
`Balatro.exe`, deletes it, and prepares the game's graphics. Later starts are
quicker.

## Playing

* The game uses Balatro's own controller support: **A** to select, **B** to go
  back, and so on.
* Hold **BACK + START** for a second to quit to the dashboard.
* The game plays at a steady 30 fps.
* Seeded runs play out the same as on PC.

## Saves

Your saves are in `balatro360\save` on the console. They use the same format
as the PC version, so you can copy your profiles (the `1`, `2` and `3`
folders) between the two. On Windows, the PC saves are in `%AppData%\Balatro`.

## Updating

* **New Balatro360 version:** copy the new `balatro360` folder over the old
  one on the console. Your game files and saves stay where they are.
* **New Balatro version:** copy the new `Balatro.exe` beside `default.xex`
  and start Balatro360 again.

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
| `B360_SOUND = false` | No sound: music, ambience and effects | on | original Xbox |
| `B360_TEXTURE_BITS = 32` | Balatro's pictures at full colour depth instead of 16-bit (uses about 10 MB more memory, which the Xbox doesn't have to spare) | 16 | original Xbox |
| `B360_GC_MS = 1.0` | Advanced: milliseconds a frame for Lua's garbage collector | 1.0 | original Xbox |
| `B360_GC_CEILING_MB = 16` | Advanced: Lua heap size (MB) above which it collects everything at once | 16 | original Xbox |
| `B360_MEMORY_RESERVE = 8` | Advanced: below this many MB free, collect in full when the heap has doubled | 8 on the original Xbox, 32 on the 360 | both |
| `B360_FPS = 30` | Frame rate: 60, 30, or `"auto"` (60 while the game keeps up, otherwise a steady 30) | `"auto"` | Xbox 360 |
| `B360_MODS = false` | Plays without mods (see [Mods](#mods)) | on | Xbox 360 |
| `B360_MOD_SPEEDUPS = false` | Leaves out Balatro360's own patches to Steamodded | on | Xbox 360 |

Settings for testing and development (profiling, logging, replays) are in
[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) and, for the original Xbox,
[docs/OGX.md](docs/OGX.md).

## Mods

Balatro360 loads Lovely and Steamodded mods, like Balatro on PC. Make a
folder called `Mods` in the `balatro360` folder (beside `default.xex`) and
copy each mod's folder into it, unzipped:

```
balatro360\Mods\Steamodded-...\
balatro360\Mods\JokerDisplay-...\
```

Lovely itself is built in: don't copy Lovely's `version.dll`. Most Steamodded
mods need Steamodded in the folder too. Tested with Steamodded 26.1002.0,
Lost Edition 1.2.2 and JokerDisplay 2.0.9.

* The first start with mods is slower: the console applies every mod's
  changes to the game while it loads.
* Mods use memory the console doesn't have much of. Steamodded with one
  big content mod (Lost Edition, say) fits; several big mods together may
  not. If the console runs out, the game stops with a message naming the
  file it couldn't load: remove some mods.
* To play without mods, rename the `Mods` folder, or add
  `B360_MODS = false,` to `b360_config.lua`.
* Balatro360 makes Steamodded do less work each frame (the same picture
  and game). It also turns on Steamodded's own Run Select Performance Mode
  (thinner deck stacks on the New Run screen), which you can turn off in
  Steamodded's settings. If a mod misbehaves, add
  `B360_MOD_SPEEDUPS = false,` to `b360_config.lua` to rule these out.

## Problems?

* **"Balatro360 needs your own copy of Balatro."** `Balatro.exe` isn't beside
  `default.xex`, or it isn't Balatro's. Copy it there and start again.
* **The first start is slow.** That's normal: the console is preparing the
  game, and it only does this once.
* **The edges of the picture are cut off.** Set `B360_SAFE_AREA` (see
  [Settings](#settings)).
* **A cursor appears and drifts across the screen.** A worn analog stick is
  drifting. Set a bigger `B360_STICK_DEADZONE`, or turn the sticks off with
  `B360_STICKS = false` (see [Settings](#settings)).
* **It doesn't run in Xenia.** Balatro360 only runs on a real console.
* **Anything else:** please
  [open an issue](https://github.com/dougieprishpreed/balatro360/issues) and
  attach `b360.log` and `default.log` from the `balatro360` folder.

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

Balatro is made by LocalThunk and published by Playstack. Balatro360 isn't
affiliated with or endorsed by LocalThunk, Playstack or Microsoft, and this
repository contains none of the game's files.

Balatro360 is built with the open [xSDK](https://github.com/xenosworks/xsdk)
toolchain and [vulkan4xenon](https://github.com/xenosworks/vulkan4xenon).
Its own code is under the [MIT licence](LICENSE); the other open-source code
it uses is listed in [THIRD_PARTY.md](THIRD_PARTY.md).

**Developers:** building, how the port works and all the testing options are
in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).
