# Original Xbox port (Balatro OGX)

Work in progress: the port is being rebuilt on top of Balatro360, in the
stages below. What was recovered from the first version is in
[ogx/recovered](../ogx/recovered/RECOVERY.md).

1. Build tools and the replay harness (done)
2. Boot on the console: the nxdk platform layer (done; no picture or sound
   yet, see below)
3. Exact maths and number formatting, so seeds and scores match the PC
   (number formatting, parsing and maths done; the rest of stage 3, the
   faster fixed-point paths the first port had, comes with stage 7)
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
- Exact number parsing, formatting and maths (`src/exact`, next section).

## Exact maths

nxdk's C library gets numbers wrong in ways Balatro notices: `strtod` is a
stub that stops the program (every number in the game's Lua goes through
it), `printf` prints nothing for `%f`, `%e` and `%g` (`tostring`,
`string.format`, the seed code's `%.13f`), and `pow` goes through a float,
so blind sizes past ante 8 would come out wrong. `src/exact/b360_libc.h` is
force-included into every source of the Xbox build and maps these names onto
exact versions:

| Functions | From |
|---|---|
| `strtod`, `atof`, `strtof` | `src/exact/b360_format.cpp`: correctly rounded, using Google's [double-conversion](https://github.com/google/double-conversion) |
| `snprintf`, `sprintf`, `vsnprintf`, `vsprintf` | `src/exact/b360_format.cpp`: `%f %e %g` worked out from the double's exact value, halfway cases to even (as glibc); the other conversions go to nxdk's one at a time |
| `pow`, `exp`, `log` | `third_party/aor_math`: [ARM's routines](https://github.com/ARM-software/optimized-routines), the ones glibc uses |
| `log10` | `src/exact/b360_math.c`: glibc's formula on top of that `log` |
| `sin`, `cos` | `third_party/fdlibm_trig`: FreeBSD's, via [openlibm](https://github.com/JuliaMath/openlibm) |

The Pentium III does double arithmetic on the x87 FPU (it has SSE, used for
floats, but not SSE2). The x87 normally keeps 64-bit mantissas, which
changes results; every game thread sets it to round doubles to 53 bits
(`b360_fpu_init()`, control word 0x027F), which makes x87 arithmetic give the
same results as SSE2. ARM's routines are built without fused multiply-adds
(nxdk's `math.h` claims a fast `fma`, but its `fma` is a stub).

Checked on the host (`tests/ogx/exact/run.sh` reruns the first two):

- Formatting and parsing: 11.2 million formats and parses of random,
  integer, tie-prone and seed-like values, 27 formats, against glibc, 64-bit
  and 32-bit x87: no differences.
- Maths: 6 million calls, 32-bit x87 against 64-bit SSE2: identical. Against
  the host's glibc, `pow`/`exp`/`log`/`log10` differ in the last bit for
  0.002–0.07% of inputs (glibc uses fused multiply-adds on CPUs that have
  them; built that way, ARM's routines match it exactly), and `sin`/`cos`
  for 3% (glibc's are correctly rounded, FreeBSD's within one unit).
- The replay below: game state and the blind-size/number-format line are
  identical to the host's for all 4000 frames.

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

It is built like the Pentium III (`-march=pentium3 -mfpmath=sse`: floats in
SSE, doubles on the x87) with the exact maths (`EXACT=1`, which any host
build can also use) and sets the x87 to 53 bits as the console does. Without
the 53-bit setting its replay diverged from the host's within the first
hands.

## Deterministic replay

```
make GFX=null
tools/ogx/replay.sh /tmp/replay 4000
cmp /tmp/replay/det.txt tests/ogx/replay/expected_1.0.1o.txt
```

Plays a run with a fixed seed and frame time (`tests/ogx/replay`), with the
1x textures as on the Xbox (the 2x set gives the same checksums). Every 25
frames it prints two checksums: the game state (money, hands, the seed's
random state, which cards are where) and the layout (the exact position,
size and rotation of every card and HUD box). When the run starts, a
`[detmath]` line checks blind sizes for antes 1–40 at every stake scaling
and `number_format` of a range of scores. Two builds play identically if
their checksums match; a change in any arithmetic on the way shows up.

With Balatro 1.0.1o (from `tools/prepare_game.py`):

- `expected_1.0.1o.txt`: the host build (the C library's maths); the null
  and OpenGL builds match it.
- `expected_1.0.1o_exact.txt`: `make ogx-sim` and any `EXACT=1` host build
  (the Xbox's maths): `tools/ogx/replay.sh OUT 4000 out/ogx-sim/b360`.

The two have the same game state and `[detmath]` line; 9 of the 159 layout
checksums differ, all from `sin`/`cos` differing in the last bit (cards move
by far less than a pixel), and the game state never does.
