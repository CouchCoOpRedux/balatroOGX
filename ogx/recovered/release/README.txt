Balatro OGX - test release 1
============================

An unofficial port of Balatro to the original Xbox, built on Balatro360.
It runs the game's own code, so it needs your own copy of Balatro for PC.
No part of Balatro is included here.

What you need
-------------
* A softmodded original Xbox.
* Balatro for PC from Steam (Windows). In Steam, right-click Balatro and
  choose Manage > Browse local files to find Balatro.exe.
* About 300 MB free on the drive you install to.

Installing
----------
1. Copy this BalatroOGX folder to your Xbox's hard drive, for example to
   E:\Apps\BalatroOGX (over FTP).
2. Copy Balatro.exe into that folder, beside default.xbe.
3. Start default.xbe from your dashboard.

The first start prepares the game: it takes the game's files out of
Balatro.exe, converts the music and sounds, and draws the background and
score flames for the Xbox. That takes a few minutes and only happens once.
Leave the Xbox on until it's done; if it's interrupted, the next start
does it again. Balatro.exe is deleted at the end.

Playing
-------
* Balatro's own controller support: A to select, B to go back, and so on.
* Hold BACK + START for one second to return to the dashboard.

Saves and settings
------------------
* Saves: E:\b360ogx\save (the same format as the PC version's).
* Log: E:\b360ogx\log.txt (the previous run's is log_prev.txt).
* Settings: game\b360_config.lua in the BalatroOGX folder, made on the first
  start. Each setting is explained in the file.

New Balatro version
-------------------
Copy the new Balatro.exe beside default.xbe and start it again: the game is
prepared again from it. Your saves and settings stay as they are.

Credits
-------
Balatro is by LocalThunk, published by Playstack. This port is not
affiliated with or endorsed by them.
Built on Balatro360 (MIT licence), with nxdk, Lua 5.1, LuaBitOp, stb_vorbis,
stb_truetype, stb_image and miniz.
