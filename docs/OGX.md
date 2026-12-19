# Original Xbox port (Balatro OGX)

Work in progress: the port is being rebuilt on top of Balatro360, in the
stages below. What was recovered from the first version is in
[ogx/recovered](../ogx/recovered/RECOVERY.md).

1. Build tools and the replay harness (done)
2. Boot on the console: the nxdk platform layer (done)
3. Exact maths and number formatting, so seeds and scores match the PC
   (number formatting, parsing and maths done; the rest of stage 3, the
   faster fixed-point paths the first port had, comes with stage 7)
4. NV2A renderer, basic (in testing: the game is drawn, Balatro's shaders
   approximated, see [Renderer](#renderer))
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
`bin/game` and makes an ISO for xemu. `GFX=null` builds without a
renderer (the default is `GFX=nv2a`).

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
| `E:\BalatroOGX\save\` | saves |
| `E:\BalatroOGX\log.txt` | this run's log; `log_prev.txt` the one before |

- Controllers and sound output use nxdk's SDL2; holding BACK + START for a
  second returns to the dashboard.
- Until the renderer takes the screen, every log line is also printed on
  screen (nxdk's debug text), so a start that fails early can be read on
  the TV; a fatal error later brings that text screen back.
- The game runs on a thread with a 4 MB stack (Lua and Balatro's UI
  recurse deeply), as on the 360.

What the build changes for 64 MB (`B360_OGX`; `src/lua/hooks.lua` and
`src/runtime/l_audio.cpp`; the renderer's own savings are under
[Renderer](#renderer)):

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

## Renderer

`src/gfx/nv2a/device_nv2a.cpp`, on nxdk's pbkit, at 640x480:

- Vertices go into the push buffer as inline arrays: position in pixels,
  colour, texture coordinate in texels (linear textures take unnormalised
  coordinates). A three-instruction vertex program passes them through;
  with a two-component position the GPU fills in z = 0 and w = 1, so the
  position is the screen position. Its source, compiled with nxdk's `cgc`
  and `vp20compiler` into the words in `kVertexProgram`:

  ```
  struct vIn  { float4 pos : POSITION; float4 col : COLOR; float4 tex : TEXCOORD0; };
  struct vOut { float4 pos : POSITION; float4 col : COLOR; float4 tex0 : TEXCOORD0; };
  vOut main(vIn I) { vOut o; o.pos = I.pos; o.col = I.col; o.tex0 = I.tex; return o; }
  ```
- Textures are linear A8B8G8R8, the RGBA byte order love.graphics hands
  over, so uploads are row copies (pitch padded to 64 bytes). Linear
  textures have no mipmaps and only clamp at their edges.
- Two register-combiner stages compute texture x vertex colour x C0. C0 is
  white for ordinary drawing and stands in for the simplest part of each of
  Balatro's shaders until stage 6:

  | Shader | Drawn as |
  |---|---|
  | `dissolve` and the editions (any shader with a `shadow` uniform) | the card; shadows black at 30%; burning cards fade out |
  | `background`, `splash` | a plain colour from their `colour_1`/`colour_2` |
  | `flash` | the splash's white-out at its end |
  | `flame` | not drawn |
  | the rest (`CRT`, `vortex`, `skew`, ...) | as without a shader |
- Canvases are pbkit's extra frame buffers (one: Balatro draws into one
  screen-sized canvas, `G.CANVAS`). They are read as X8R8G8B8, i.e. opaque:
  the NV2A has one blend function for colour and alpha, so a canvas's alpha
  channel doesn't come out as LÖVE's would, and Balatro's is opaque.
- The push buffer is 1 MB; a frame resets to its start part-way if it would
  outgrow it. Frames are triple-buffered and flipped at vblank (pbkit).

Memory: the two splash logos get quarter-size textures
(`love.graphics._b360_shrinkImage`, set in `hooks.lua`; they are drawn a
few hundred pixels across at most, and the shrinking keeps them drawn the
same way), font atlas pages are 512x512 instead of 1024x1024, and the
alternative sheets (the high-contrast deck and UI, the other title logo)
become textures only if drawn (`love.graphics._b360_lazyImage`). In the
simulated replay, through a shop and a boss blind, textures then peak at
about 19 MB instead of 34; with pbkit's buffers (three 640x480 frame
buffers, its depth buffer and the canvas, 6 MB) and the push buffer, the
renderer takes about 26 MB. `[nv2a] textures:` lines in the log show the
total, and free memory, as it grows.

## Testing without a console

`make ogx-sim` builds the host runtime with the original Xbox's code paths
and settings (`B360_OGX`, reported as "Xbox (nxdk)"), 32-bit, without
rendering: `out/ogx-sim/b360`, run like the host build
([HOST_TESTING.md](HOST_TESTING.md)).

`make ogx-sim-nv2a` is the same with the NV2A renderer on a software NV2A
(`src/gfx/nv2a/sim`, behind pbkit's API; needs nxdk's headers): it runs the
renderer's push buffer as written, reports on stderr anything it doesn't
expect (unknown methods, malformed blocks, overflows, depth test or culling
left on, the wrong vertex program), and `B360_NV2A_SHOTS=<folder>` saves
the shown frame as a PNG every `B360_NV2A_SHOT_EVERY` frames (60). It checks
the renderer's bookkeeping, not how real hardware rounds, and is slow (about
two frames a second).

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
