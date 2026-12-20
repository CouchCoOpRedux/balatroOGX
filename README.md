# BalatroOGX

Play [Balatro](https://www.playbalatro.com/) on your Original Xbox.

BalatroOGX is an unofficial, fan-made port.
**The game isn't included:** you need your own copy of Balatro for PC.

Balatro360 is built with the open [xSDK](https://github.com/xenosworks/xsdk)
toolchain and [vulkan4xenon](https://github.com/xenosworks/vulkan4xenon).

## What you need

* An Xbox that can run homebrew
* Balatro for PC from Steam (Windows, or Mac)
* A way to copy files to the console: FTP, or a USB drive
* About 250 MB free on the console's hard drive or the USB drive

## Install

1. Copy default.xbe from BalatroOGX-1.0.0.zip into a folder on your Xbox's hard drive (for example E:\Games\BalatroOGX).
2. Copy Balatro.exe from your Steam installation (right-click Balatro, Manage > Browse local files) into the same folder. Balatro.love from the Mac version works too.
3. Start default.xbe. The first start takes a few minutes: it unpacks the game, converts the music, sounds and effects for the Xbox, deletes Balatro.exe and restarts by itself.
4. On the console, start `default.xex`.

## Playing

* The game uses Balatro's own controller support: **A** to select, **B** to go
  back, and so on.
* Hold **BACK + START** for a second to quit to the dashboard.
* Seeded runs play out the same as on PC.

## What's in 1.0.0
 
* The whole game: every joker, deck, stake, challenge and seed, from your own copy of Balatro.
* Music, ambience and sound effects, streamed from the hard drive.
* Balatro's look, redrawn for the Xbox's GPU: the swirling backgrounds, Foil / Holographic / Polychrome / Negative editions, debuffs, the score flames and the CRT curve.
* Button pictures for the Xbox controller (white, black, Start and Back).
* Steadied card motion and 1.4x description text, for TVs (both can be changed in `b360_config.lua`).
* Saves in the PC format, in `E:\BalatroOGX\save`.
 
## Known limits
 
* About 15 frames a second in a round (faster in menus); speed is the next thing being worked on.
* The CRT effect leaves out the scanlines and bloom glow.
* Mods haven't been tried on the Xbox.

## Settings

NEED RELEVANT EXISTING AND ADDED LUA CONFIG SETTINGS

## Problems?
Please and open an issue and attach `log.txt` from the `BalatroOGX` folder.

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
