Balatro OGX {VERSION}
=================
https://github.com/CouchCoOpRedux/balatroOGX

An unofficial port of Balatro to the original Xbox. It runs the game from
your own copy of Balatro for PC (Steam); no game files are included here.
It's built on Balatro360 (https://github.com/dougieprishpreed/balatro360)
and runs Balatro's own game code, so scoring, jokers and seeds work exactly
as on the PC.

Balatro OGX isn't affiliated with or endorsed by LocalThunk, Playstack or
Microsoft. Report its problems at the address above.

You need an original Xbox that runs homebrew (softmod or modchip) and a way
to copy files to it (FTP, or a dashboard's file manager). The game takes
about 250 MB on the hard drive once set up.


Install
-------
1. Make a folder for the game on the Xbox's hard drive, for example
   E:\Games\BalatroOGX, and copy default.xbe from this zip into it.

2. Copy Balatro.exe from your Balatro installation into the same folder,
   beside default.xbe. To find it, right-click Balatro in Steam and choose
   Manage > Browse local files. Balatro.love from the Mac version (inside
   Balatro.app) works too.

3. Start default.xbe from your dashboard.

The first start takes a few minutes: Balatro OGX takes the game's files out
of Balatro.exe into a "game" folder, converts the music, sounds, background
and flames into forms the Xbox can play, deletes Balatro.exe, and then
restarts by itself. Later starts take a few seconds.

After a Balatro update, copy the new Balatro.exe beside default.xbe and start
Balatro OGX again.


Playing
-------
* Balatro's own controller support is used: A select, B back, and so on.
  The white and black buttons are Balatro's left and right shoulder
  buttons, and the game's button pictures show them that way.
* Hold BACK + START for a second to return to the dashboard.
* Saves are in E:\BalatroOGX\save. They use the PC version's format, so you
  can copy your PC profiles (the 1, 2 and 3 folders in %AppData%\Balatro)
  there and back.
* The game runs at about 15 frames a second in a round (faster in menus).
  The card motion is steadied so cards don't wobble at that rate.
* E:\BalatroOGX\log.txt has the last run's log (log_prev.txt the one
  before); it's the most useful thing to include with a problem report.


Settings (optional)
-------------------
The first start writes b360_config.lua into the game folder, with every
setting explained. Open it with a text editor; remove the "--" in front of a
setting to use it. For example:

    B360_SAFE_AREA = 0.92,   -- shrink the picture if your TV cuts off the edges
    B360_SHOW_FPS = true,    -- frames per second in the corner
    B360_SOUND = false,      -- no sound
    B360_DESC_SCALE = 1,     -- descriptions at Balatro's own size (default 1.4)
    B360_TEXTURE_BITS = 32,  -- full colour depth for pictures (uses more memory)
    B360_STEADY_CARDS = false, -- Balatro's own card motion
    B360_NATIVE_MOVE = false,  -- card movement in Balatro's own Lua (slower)
    B360_NATIVE_DRAW = false,  -- card drawing in Balatro's own Lua (slower)


What's different from the PC version
------------------------------------
* The shaders (the swirling background, editions, flames, the CRT look)
  are redrawn for the Xbox's GPU. They look close to the PC's; the CRT
  effect keeps its curve and contrast but leaves out the scanlines (your TV
  has real ones) and the bloom glow.
* Pictures use 16-bit colour and the 1x textures, to fit in 64 MB.
* Description text is 1.4 times larger, for TVs.
* Mods (Lovely, Steamodded) haven't been tried on the Xbox; with 64 MB of
  memory, large ones are unlikely to fit.


Credits
-------
Balatro by LocalThunk, published by Playstack.
Balatro360 by dougieprishpreed; Balatro OGX by CouchCoOpRedux.
Built with nxdk (https://github.com/XboxDev/nxdk). LICENSE.txt is this
port's licence; THIRD_PARTY.txt and the licenses folder cover the libraries
in it.
