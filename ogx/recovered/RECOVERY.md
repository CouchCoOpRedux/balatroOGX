# Balatro OGX: what was recovered after the workspace reset (Dec 18, 2026)

Layout mirrors the repository (src/, tools/); nothing here is built yet.

The working tree (a copy of Balatro360 with the original Xbox port added) was
lost with the workspace. This folder holds what could be recovered exactly,
and notes on the rest, for rebuilding the port as a fork.

## Recovered exactly (in this folder)

- `src/runtime/prepare.h`, `prepare.cpp`: first-start sequence (unpack,
  Xbox conversions, default b360_config.lua, then delete Balatro.exe).
- `src/runtime/ogx_prep.h`, `ogx_prep.cpp`: the conversions run on the
  console (music/ambient PCM, sound effects as IMA ADPCM, background paint
  field, flame noise loop). Final versions, as in test release 1.
- `tools/set_titleid.py`: writes title ID 0x494E0001 ("IN" 0001) into an XBE.
- `release/README.txt`: the test release's readme.
- `release/b360_config_headless_test.lua`: the headless soak-test settings.

## Extracted from test release 1's default.xbe (embedded as text)

- `src/lua/boot.lua`: with the first-start loading screen and error screens.
- `src/lua/hooks.lua`: native movement hookups, B360_DESC_SCALE, steady
  cards, perf logging, and the rest of the port's game adjustments.
- `src/lua/default_config.txt`: the settings file written on first start
  (matches the text in prepare.cpp byte for byte).

These are the port's versions, based on an older Balatro360; Balatro360's
own src/lua has moved on since (mod support), so they need merging, not
copying over.

## Changes to describe and redo (small, fully known)

- platform.h: `fileReadAt(path, offset, size, out)`, implemented in the
  posix (fopen/fseeko), nxdk and x360 (CreateFileA/SetFilePointer/ReadFile)
  and xsdk (open/lseek/read) layers.
- game_unpack.cpp: read Balatro.exe in pieces (last 64 KB + 22 for the end
  record, then the central directory, then each file), font
  (resources/fonts/m6x11plus.ttf) first and main.lua last, backslash paths
  (parentOf and the directory split use find_last_of("/\\")), errors as
  sentences ("Balatro.exe holds no game archive"), and findSource(),
  keepSource(), removeSource(), currentFile().
- l_filesystem.cpp: `love.filesystem._b360_prepare(seconds)` returning
  "working", progress, label, detail / "done" / "nothing" / "failed", error;
  `love.filesystem._b360_exe` = "default.xbe" (OGX) or "default.xex".
- Makefile.nxdk: no GAME needed (optional, for test folders); default.xbe
  recipe runs set_titleid.py after cxbe; runtime.obj rebuilt every build so
  the log's "built" date is right; tools/gen_vcxproj.py rerun for new files.
- lvm.c (Lua 5.1 interpreter):
  - computed-goto dispatch: table of NUM_OPCODES + 1 labels, the last one
    the hook handler, picked branch-free with
    `dt[(L->hookmask & (LUA_MASKLINE | LUA_MASKCOUNT)) ? NUM_OPCODES : op]`;
    the table pointer passed through an empty asm so clang doesn't turn it
    back into a switch; enabled for `__GNUC__ || __clang__` (nxdk's clang
    defines no __GNUC__); GCC needs `#pragma GCC optimize("no-gcse",
    "no-crossjumping")`; SETLIST's runtime_check replaced with a vmbreak.
  - inline fast paths for EQ/LT/LE on numbers (and EQ on all non-table types),
    Lua-to-Lua and C-function CALL setup, and RETURN to a Lua caller.
  - b360_inline (always_inline) also for clang, so the table-lookup helpers
    are really inlined on the Xbox.
  - result: about 10.6% fewer instructions and 20% fewer dispatch
    mispredictions per frame; on the console about 7-13% faster frames.

## Lost (to be rebuilt), with what they did

- NV2A renderer (src/gfx/nv2a/device_nv2a.cpp, about 2,700 lines): pbkit,
  4-stage texture shader (2D, dependent AR, 2D, dependent AR) and a register
  combiner palette mode for the background; streamed background keyframes
  (BgStream, condition-variable wait) with exact and cpu modes; editions
  and shine patterns made at start; flames from flame.bin; timing scopes.
- nxdk platform layer (about 700 lines): threads, files, controller,
  audio output, thread CPU accounting (KTHREAD KernelTime, idle thread via
  fs:0x30), log to E:\b360ogx, saves in E:\b360ogx\save.
- xfloat (about 1,900 lines): exact number formatting and maths so seeds
  and scores match the PC.
- l_move.cpp (about 900 lines): native Moveable move/align/glue/juice and
  prep_draw, checked against FNV hashes of Balatro's Lua functions
  (MOVEABLE_FNV = 95889503, PREP_DRAW_FNV = 527899493), falling back to the
  Lua when they differ.
- l_audio.cpp mixer: streamed PCM music/ambient, IMA ADPCM sound effects
  (block decode, 23 cycles per sample), silence below 1/65536.
- calltimer.cpp, cpustat.h, profiler count mode: the [perf] log lines.
- tools/nv2asim: software NV2A for testing in the simulator.
- Test harnesses: deterministic replay (checksums every 25 frames), fuzz
  scripts, callgrind tooling.

## Reference numbers (from the console logs)

- Build 14 to 15 (interpreter work): like-for-like Lua time down 7% (light
  scenes) to 13% (busy scenes); 20.0 -> 21.4 fps and 15.9 -> 18.0 fps.
- Typical in-round play about 18-20 fps; boss blinds spend about 3.7 ms per
  frame on the swirl background.
- Lowest free RAM about 7 MB in long sessions.
