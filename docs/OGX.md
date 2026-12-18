# Original Xbox port (Balatro OGX)

Work in progress: the port is being rebuilt on top of Balatro360, in the
stages below. What was recovered from the first version is in
[ogx/recovered](../ogx/recovered/RECOVERY.md).

1. Build tools and the replay harness (done)
2. Boot on the console: the nxdk platform layer (done; no picture or sound
   yet, see below)
3. Exact maths and number formatting, so seeds and scores match the PC
4. NV2A renderer, basic
5. First start (from Balatro.exe) and audio
6. Renderer: background, editions, flames
7. Speed: interpreter, native movement, memory
8. Profiling and release

## Building

Needs [nxdk](https://github.com/XboxDev/nxdk) (tested with commit 848bc0e)
and Python 3.

```
git clone --recursive https://github.com/XboxDev/nxdk.git ../xbox/nxdk
eval "$(../xbox/nxdk/bin/activate -s)"
make -f Makefile.nxdk -j
```

`NXDK_DIR` points at nxdk if it isn't at `../xbox/nxdk`. The output is
`bin/default.xbe`; `GAME=<prepared game folder>` also copies one into
`bin/game` and makes an ISO for xemu. `GFX=null` (the default for now)
builds without a renderer.

Differences from the 360 build:

- Lua is compiled as C (`B360_LUA_C`): nxdk's C++ library is built without
  exceptions, so Lua errors longjmp, as with LuaJIT on the 360.
- `LUA_ANSI`: no dynamic library loading.
- The title ID is 0x494E0001 ("IN" 0001), written by
  `tools/ogx/set_titleid.py` after cxbe.

## On the console

`src/platform/nxdk/`:

| Path | What |
|---|---|
| `D:\game\` | the game's files (D: is default.xbe's folder) |
| `E:\b360ogx\save\` | saves |
| `E:\b360ogx\log.txt` | this run's log; `log_prev.txt` the one before |

- Controllers and sound output use nxdk's SDL2; holding BACK + START for a
  second returns to the dashboard.
- Until a renderer draws, every log line is also printed on screen (nxdk's
  debug text), so a start that fails early can be read on the TV.
- The game runs on a thread with a 4 MB stack (Lua and Balatro's UI
  recurse deeply), as on the 360.

What the build changes for 64 MB (`B360_OGX`; `src/lua/hooks.lua` and
`src/runtime/l_audio.cpp`):

- Always the 1x textures (the 2x set decodes to 105 MB; 1x to 26 MB).
- Balatro360's paced garbage collector, which it otherwise uses only with
  mods: 1 ms a frame, a full collection past 16 MB of Lua heap, an 8 MB
  free-memory reserve (`B360_GC_MS`, `B360_GC_CEILING_MB`,
  `B360_MEMORY_RESERVE`).
- The game's long sounds (fire loops, organ, intro) stream as its music
  does, saving 32 MB.
- For now, no sound at all (`B360_SOUND = true` in `b360_config.lua` turns
  it on to try): the short effects decoded and the music's encoded bytes
  still take ~26 MB. Stage 5 brings the formats the first port used (ADPCM
  effects, music streamed from disk).

With those, the Lua and C heaps peak around 20 MB in the replay (28 MB taken
from the system), measured with `make ogx-sim`.

## Testing without a console

`make ogx-sim` builds the host runtime with the original Xbox's code paths
and settings (`B360_OGX`, reported as "Xbox (nxdk)"), 32-bit, without
rendering: `out/ogx-sim/b360`, run like the host build
([HOST_TESTING.md](HOST_TESTING.md)).

Like the console, a 32-bit GCC build does double arithmetic on the x87 FPU,
with 80-bit intermediates (the Pentium III has no SSE2). That changes
results: the replay below diverges from the host's from the first hands.
Built with SSE2 doubles instead, everything else the Xbox build does (1x
textures, the collector, no sound, 32-bit) plays exactly like the host.
Stage 3 makes the x87 arithmetic match.

## Deterministic replay

```
make GFX=null
tools/ogx/replay.sh /tmp/replay 4000
cmp /tmp/replay/det.txt tests/ogx/replay/expected_1.0.1o.txt
```

Plays a run with a fixed seed and frame time (`tests/ogx/replay`), with the
1x textures as on the Xbox (the 2x set gives the same checksums), printing a checksum of the game's state every 25 frames: the
run's money, hands and random state, and the exact position, size and
rotation of every card and HUD box. Two builds play identically if their
checksums match; a change in any arithmetic on the way shows up.
`expected_1.0.1o.txt` is the host build's result with Balatro 1.0.1o (from
`tools/prepare_game.py`); the null and OpenGL builds match it.
`tools/ogx/replay.sh OUT FRAMES out/ogx-sim/b360` replays with the Xbox's
code paths.
