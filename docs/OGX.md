# Original Xbox port (Balatro OGX)

Release 1.0.0. The port was rebuilt on top of Balatro360 in the stages
below; what was recovered from the first version is in
[ogx/recovered](../ogx/recovered/RECOVERY.md). For players, the release's
`README.txt` (`tools/release/README_OGX.txt`) covers installing, playing and
settings.

1. Build tools and the replay harness
2. Boot on the console: the nxdk platform layer
3. Exact maths and number formatting, so seeds and scores match the PC
4. NV2A renderer, basic
5. First start (from Balatro.exe) and audio ([First start](#first-start),
   [Sound](#sound))
6. Renderer: background, editions, flames, CRT ([Renderer](#renderer))
7. Speed, first part: edition pattern loops and the interpreter
   ([Speed](#speed))

Stages 1-7 are in 1.0.0, tested on a softmodded console with a full winning
run (Black Deck, 38 minutes) without a fault. Next: the rest of stage 7
(card movement in C++, the background coloured on the GPU), then profiling.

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

A release: set `tools/release/VERSION_OGX`, commit, and run
`tools/ogx/package_release.sh`. It does a clean build (nxdk's libraries
too), checks the XBE names the commit, and makes in `out/release` the
player zip (`default.xbe`, `README.txt` from `tools/release/README_OGX.txt`,
`LICENSE.txt`, `THIRD_PARTY.txt` and a `licenses` folder), the source zip
(`git archive`) and `SHA256SUMS.txt`.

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
| `D:\game\ogx\` | the sound and effect files made on first start |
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
- Sound from the files made on first start (next sections) rather than
  Balatro's Ogg files: decoded effects and the music's encoded bytes would
  take ~26 MB; streamed from disk they take about 2.5 MB.

With those, the Lua and C heaps peak around 20 MB in the replay (28 MB taken
from the system), measured with `make ogx-sim`.

### First start

The player copies `Balatro.exe` (or `Balatro.love`) beside `default.xbe`;
there is no game folder to make on a PC. On the first start
(`src/runtime/prepare.cpp`, drawn as a loading screen by `boot.lua`):

1. The game's files are unpacked into `game\` (`game_unpack.cpp`, which
   reads the archive in pieces: the 56 MB file never has to fit in memory).
2. `src/runtime/ogx_prep.cpp` makes the files below in `game\ogx\` from the
   game's own, and writes a commented `b360_config.lua` if there is none.
3. `Balatro.exe` is deleted, last: if the power goes in between, the next
   start does it all again. A game folder from an earlier test build, with no
   `Balatro.exe` and no complete `ogx\` folder, has step 2 done again.
4. The program restarts itself (`plat::restartSelf`: nxdk's `XLaunchXBE`
   on its own path, a quick reboot). The conversion leaves the C heap in
   pieces, and the first thing the game does, decoding the 1417x1417
   Playstack logo, needs 8 MB in one piece: without the restart that ran
   out of memory on the console.

| File | What |
|---|---|
| `music.pcm` | the five music stems interleaved, 44.1 kHz stereo 16-bit (153 MB) |
| `ambient*.pcm` | the fire and organ loops, 22.05 kHz mono |
| `sfx.bin` | the 71 short effects, 24 kHz IMA ADPCM in 1024-byte blocks (1.5 MB) |
| `bgfield2.bin` | `background.fs`'s paint field: 156 frames of 212x212 (6 a second, a 26-second loop) |
| `flame.bin` | `flame.fs`'s moving noise: 240 frames of 60x60 (15 a second) |
| `prepared.txt` | written last: the folder is complete |

The sound is resampled with a windowed-sinc filter; the background and
flame files are the shaders' own loops worked out on the CPU. On `make ogx-sim` the
whole first start takes 8 seconds (the background field 4.6 of them). On the
console (1.0.0) it takes 2 minutes 23 seconds: unpacking 10.7 s, music 37.7 s,
ambient sounds 6.7 s, sound effects 9.1 s, background 69.9 s, flames 9.0 s,
then the restart.

### Sound

`src/runtime/ogx_sound.cpp`, mixed by `l_audio.cpp` as on the other builds:

- Music and ambience stream from their `.pcm` files: a reader thread fills
  4096-frame blocks two ahead of the mixer (12 blocks for the music, about
  1 MB, 6 for each ambient loop). A block that isn't read in time plays as
  silence rather than stalling the game.
- Effects are decoded from `sfx.bin` a block at a time as they play.
- Voices quieter than 1/65536 are skipped.
- `B360_SOUND = false` in `b360_config.lua` turns sound off. Without the
  `ogx\` files (`prepared.txt` missing) there is no sound.

Checked against the host build playing Balatro's own Ogg files: loudness
within 1–2%, frequency bands within 0.3 dB below 3 kHz and 2 dB above.

## Renderer

`src/gfx/nv2a/device_nv2a.cpp`, on nxdk's pbkit, at 640x480:

- Vertices go into the push buffer as inline arrays: position in pixels,
  colour, texture coordinates in texels (linear textures take unnormalised
  coordinates), and for some effects a second texture coordinate. A
  four-instruction vertex program passes them through; with a two-component
  position the GPU fills in z = 0 and w = 1, so the position is the screen
  position. Its source, compiled with nxdk's `cgc` and `vp20compiler` into
  the words in `kVertexProgram`:

  ```
  struct vIn  { float4 pos : POSITION; float4 col : COLOR; float4 t0 : TEXCOORD0; float4 t1 : TEXCOORD1; };
  struct vOut { float4 pos : POSITION; float4 col : COLOR; float4 t0 : TEXCOORD0; float4 t1 : TEXCOORD1; };
  vOut main(vIn I) { vOut o; o.pos = I.pos; o.col = I.col; o.t0 = I.t0; o.t1 = I.t1; return o; }
  ```
- Textures are linear A8B8G8R8, the RGBA byte order love.graphics hands
  over, so uploads are row copies (pitch padded to 64 bytes). Linear
  textures have no mipmaps and only clamp at their edges.
- Register-combiner setups (`Comb` in the source) do the per-pixel
  arithmetic, with up to two textures: texture x vertex colour x C0 for
  ordinary drawing, and one setup for each kind of effect below.
- Canvases are pbkit's extra frame buffers (one: Balatro draws into one
  screen-sized canvas, `G.CANVAS`). They are read as X8R8G8B8, i.e. opaque:
  the NV2A has one blend function for colour and alpha, so a canvas's alpha
  channel doesn't come out as LÖVE's would, and Balatro's is opaque.
- The push buffer is 1 MB; a frame resets to its start part-way if it would
  outgrow it. Frames are triple-buffered and flipped at vblank (pbkit).

Balatro's GLSL shaders can't run on the NV2A. Each is drawn by a stand-in:
what the combiners can do they do per pixel; the rest is worked out on the
CPU (`nv2a_effects.cpp`) for a few thousand points a frame and handed over as
small textures, 256-entry colour ramps and mesh coordinates.

| Shader | Drawn as |
|---|---|
| `background` | the paint field from `bgfield2.bin` (two frames crossfaded), coloured through a ramp made from the shader's colours, contrast and spin; drawn on a 24x18 mesh whose texture coordinates follow the swirl |
| `splash` | the same field and mesh with the splash's swirl, smoke ramp and flash |
| `CRT` | the bulge and dark edge on a mesh (dense at the edges); the tone curve (contrast, scanlines, noise and bloom at their average) as scale and bias in the combiners. The scanlines themselves and the bloom's glow are left out |
| `flame` | each flame coloured on the CPU from its `flame.bin` noise frame into a 60x60 texture |
| `polychrome` | the card's lightness with a rainbow from a pattern (a loop made once, see below) |
| `holo`, `foil` | the card plus a pattern laid over it in its own coordinates |
| `voucher`, `booster`, `negative_shine` | the shine pattern over the card |
| `negative` | lightness turned over and hue reflected, as one matrix (a reflection about the grey axis) applied to 1 − colour in the combiners, plus the shader's grey |
| `debuff` | the card's lightness in red: bright red on the cross (opaque), a dull red at 30% elsewhere, from a pattern at twice the others' resolution |
| `played`, `hologram` | the card tinted by a constant |
| `vortex` | the splash's incoming cards and the run-start card: each corner turned about the screen's centre as the vertex shader does (LÖVE 11 gives the shader sprite corners already in screen pixels) |
| `flash` | the splash's white-out at its end |
| `dissolve` (every card shader shares it) | shadows black at 30%; burning cards fade out instead of burning |
| the rest (`skew`, ...) | as without a shader |

The edition patterns are loops made once (`patternLoopFrame`), as in the
first port: Balatro sends each card's edition shader a value s (its
rotation, wobble and tilt plus time / 28) and the time, and the patterns
move mostly with s. Each edition's loop is 32 frames of 24x32 along s, over
2 pi / 2.612 (one turn of polychrome and holo), with the time held still;
frame i is blended with the pattern a loop earlier so it wraps without a
seam. A card draws the frame of its own s, so the colours still shift as it
turns. The loop is made a frame at a time, one per frame the edition is
drawn (until then cards use the nearest frame there is): 136 KB per
edition, made once. Before, every edition's pattern was worked out on the
CPU every frame, which on the console put 15–25 ms on each frame with
edition cards on screen. Each shader's stand-in is logged once
(`[nv2a] shader polychrome: drawn as polychrome`). Without the `ogx\` files
the background and splash are a plain colour and the flames aren't drawn,
as in stage 4.

The CPU-made textures come from a pool of up to 48 (`[nv2a] effect
textures:` in the log if it runs out), each reused once the GPU can no
longer be reading it (three frames later); a coloured background frame is
kept while its colours and frame number are unchanged, so the background
is recoloured about six times a second. The two files are streamed by a
reader thread into a few frame slots (eight of the background's 44 KB
frames, sixteen of the flames'), asking three frames ahead. A frame not read
in time is stood in for by the last one that was, coloured for the current
moment (the background's colours can change every frame, as in the splash's
white-out; an old colouring stood in for it at first and flickered). The
very first frame is read directly. `B360_NV2A_SLOW_DISK=<ms>` makes the
simulator's reads that slow, to test this.

Memory: Balatro's images become 16-bit A4R4G4B4 textures
(`love.graphics._b360_textureBits`, set in `hooks.lua`; `B360_TEXTURE_BITS =
32` in `b360_config.lua` keeps them at 32 bits). Colours and alpha go from 256
steps to 16 (rounded): across the Joker sheet a channel moves by 3 of 255 on
average, 17 at most, which in the pixel art is hard to see, and soft edges
and shadows keep 16 levels of transparency. Textures in a round drop from
about 21 MB to 11. The effects' own textures stay 32-bit.

The two splash logos get quarter-size textures
(`love.graphics._b360_shrinkImage`, set in `hooks.lua`; they are drawn a
few hundred pixels across at most, and the shrinking keeps them drawn the
same way), font atlas pages are 512x512 instead of 1024x1024, and the
alternative sheets (the high-contrast deck and UI, the other title logo)
become textures only if drawn (`love.graphics._b360_lazyImage`). In the
simulated replay, through a shop and a boss blind, textures then peak at
about 19 MB instead of 34; with pbkit's buffers (three 640x480 frame
buffers, its depth buffer and the canvas, 6 MB) and the push buffer, the
renderer takes about 26 MB. The effects add about 1.5 MB (a few coloured
background frames at 190 KB each, flames and patterns, and the streamed
frames). `[nv2a] textures:` lines in the log show the total, and free
memory, as it grows.

### Controller pips and card motion (`hooks.lua`)

- The controller's white and black buttons are SDL's left and right
  shoulder buttons, so Balatro shows its "Lb"/"Rb" pips for them. On the
  console those two pips are redrawn as a white and a black button, and the
  Start and Back pips as slate buttons with a triangle pointing right and
  left, all in Balatro's pip style. White and black are 66% of a face
  button's diameter and a little high in their cells (at full size they sat in
  the wrong place); Start and Back are full size, for clarity.
- Description text (popups, shop, collection) is 1.4 times Balatro's size
  on the console (from the first port): the font's DESCSCALE, which the
  popups size themselves to. `B360_DESC_SCALE` sets it (0.5 to 2; 1 is
  Balatro's size; the replay test uses 1).
- Steadier cards (from the first port): Balatro pulls a moving card toward
  its target by (1 - e^(-50 dt)) x 35 x dt of the gap each frame; below about
  25 frames a second that passes 1 and the card overshoots and swings back
  (the wobble). On the console the pull is capped at 0.8, which changes
  nothing at 30 frames a second and up. Only where cards are drawn changes,
  never the game state. `B360_STEADY_CARDS = false` turns it off (the
  replay test does, so its layout checksums stay comparable).

## Speed

Stage 7. What the first port did (ogx/recovered/RECOVERY.md) and what's
redone here:

- Edition patterns made once as loops instead of every frame (Renderer,
  above).
- The Lua interpreter (`third_party/lua/src/lvm.c`, marked "Balatro OGX"):
  - computed-goto dispatch: each instruction ends by fetching the next and
    jumping through a table of labels, so each opcode has its own indirect
    jump for the branch predictor. The table's last entry is the hook
    handler, picked branch-free while line or count hooks are set; the
    table pointer goes through an empty asm so clang keeps the table, and
    GCC gets `no-gcse`/`no-crossjumping` so it keeps each handler's own
    jump. `runtime_check` (SETLIST) moves on to the next instruction instead
    of `break`. Compilers without labels as values (and `-DB360_LUA_SWITCH`)
    keep the switch.
  - inline fast paths: EQ for anything but two different tables or
    userdata (which may have `__eq`), LT and LE for two numbers, CALL's
    setup for Lua functions without varargs and for C functions (when
    there's room for the call and no call hook; otherwise luaD_precall), and
    RETURN's luaD_poscall when there's no return hook. Each does what the
    function it stands in for does, in the same order.
  - Checked: both replays are identical. In valgrind over the replay's
    first 1000 frames (loading included), 6.9% fewer instructions (9.5% in
    the interpreter loop) and 17% fewer mispredicted indirect jumps. The
    first port measured 10.6% and 20% per frame in play, and 7-13% faster
    frames on the console.

On the console (release 1.0.0, a full Black Deck run against earlier runs
with similar boards): rounds run at 15-17 frames a second as before. With
edition jokers on screen, drawing takes 33-41 ms a frame instead of 40-55;
each edition's loop took 100-200 ms to make, once. Lua's own time in a round
("update") is 31-35 ms instead of 34-37, a smaller gain than the first
port's: most of each frame is still Balatro's Lua (its update, and most of
its draw).

Stage 8: native card movement (`src/runtime/l_move.cpp`, rewritten from
the first port's description). Moveable:move and every method it calls
(align_to_major, glue_to_major, move_with_major, move_xy/r/scale/wh/juice,
calculate_parrallax, lr_clamp, get_major) and prep_draw run in C++ for
every card, text and UI element each frame:

- Only for the files they were written from: hooks.lua checks FNV-1a hashes
  of engine/moveable.lua, EMPTY and prep_draw (misc_functions.lua);
  anything else, a mod, or a class with its own version of one of the
  methods keeps the game's Lua. `B360_NATIVE_MOVE = false` keeps it too.
- The same arithmetic in the same order on the same doubles (x87 at 53
  bits on the console, no fused multiply-adds), so positions match to the
  last bit. Table reads follow Lua's rules (`__index` chains); a write to a
  key already there is done in place with the GC barrier, anything else
  goes through the API, so tables even grow keys in the same order (a
  multiple assignment stores its last target first, as Lua does).
  align_to_major returns early natively and calls the game's own when an
  alignment changed. A call on another object (`role.major:move`) goes
  through the method it has, so Card:move and the others still run.
- Steady cards: the cap is applied in C++ with the same formula as the Lua
  version.
- Checked: both replays identical (layout checksums include every drawn
  position); the replay with steady cards gives the same checksums in Lua
  and C++; prep_draw against the game's Lua on every object every 100
  frames, four argument sets each (45,000 transforms, all identical). In
  valgrind over the replay's first 1000 frames, 20% fewer instructions
  overall (25.9 G to 20.7 G).

Stage 9: native card drawing (also `l_move.cpp`). Card:draw (which of a
card's layers, editions, seals and stickers to draw) and Sprite's
draw_shader, draw_self and draw_from (each layer: a dozen shader values,
the transform, the quad), with Node:draw_boundingrect and add_to_drawhash
that they call:

- Same rules as stage 8: FNV-1a checks of engine/sprite.lua, Card:draw,
  Node:draw_boundingrect and add_to_drawhash; mods or a replaced method
  keep the game's Lua; `B360_NATIVE_DRAW = false` keeps it too. A custom
  shader's draw (`draw_steps`), the vortex, AnimatedSprite's own methods and
  every other object a card draws (buttons, price tags, particles, popups)
  still go through their own Lua. The shader sends, setShader, setColor,
  draw and pop call the same C++ as the Lua functions.
- Checked with a hash of everything drawn each frame (`B360_DRAW_HASH=1` on
  the null renderer: vertices, textures, every shader value at each draw,
  blend modes, targets, scissors), compared between native and the game's
  Lua by `tools/ogx/drawcheck.sh` on the replay and on a coverage run
  (`tests/ogx/drawcheck/coverage_config.lua`: every edition, seals, glass
  and stone, stickers, Hologram, Caino, The Soul, a debuffed card), 10,000
  frames, identical on both the host and `ogx-sim` builds. Both replays
  still match.
- Valgrind, 2500 frames of the coverage run: 6.9% fewer instructions overall
  (60.8 G to 56.6 G); drawing cards costs about half what it did.

Memory: the 48 Friends of Jimbo face-card sheets (`collabs/`) are now made
into textures only when drawn, like the high-contrast sheets: 2.1 MB more
free (textures after loading 8.9 MB instead of 11.0).

Measuring (stage 9b): with the [perf] log on, each window also has
- `draw split`: time in the outermost Card:draw and UIBox:draw calls (their
  Lua, the C++ they run and any renderer work flushed meanwhile), and the
  rest of the game's draw;
- `renderer`: the NV2A renderer's own CPU time per kind of draw (no shader,
  dissolve, CRT, background swirl, flames, editions, shadows...) with draws
  per frame, its waits for the GPU (texture updates, freeing, a full push
  buffer) and the end-of-frame wait in present();
- and every 10 s (`B360_GPU_PROFILE`, on by default with the [perf] log on
  the Xbox for now) a `[gpu]` line: one frame with each draw run to
  completion alone, so each kind's GPU cost. That frame is slower.

Stage 10 (from the stage 9b measurements: the GPU idle most of each
frame; UI boxes 12-29 ms of drawing; the background's colouring 4.5-11 ms
of renderer CPU time):

- The background and splash swirls are coloured by the GPU (as in the
  first port). Each field frame is a swizzled 256x256 8-bit texture of the
  field's values (the 212x212 frame in its corner, last row and column
  repeated so filtering at the edge matches clamping), looked up in a
  256-entry A8R8G8B8 palette holding the current ramp
  (NV097_SET_TEXTURE_PALETTE, eight 1 KB slots reused after 3 frames). A
  new field frame is a byte copy; a new ramp, 1 KB. The software NV2A
  simulator now models SZ_I8_A8R8G8B8; its screenshots are identical to
  the CPU colouring's.
- UI drawing in C++ (l_move.cpp): UIBox:draw, UIElement:draw_self,
  draw_children and draw_pixellated_rect, for the engine/ui.lua it was
  written from (FNV-1a). The game's own still draws an element that is
  focused, has the "chosen" triangle, a progress or delay bar, or an
  object focused with it, and builds an outline that changed.
  `B360_NATIVE_DRAW = false` keeps it in Lua. Draw check identical on both
  builds; valgrind over 2500 frames of the coverage run: all drawing native
  13.5% fewer instructions than all in Lua (cards alone: 6.9%).

Stage 10b: the 10a console log showed the background at a steady 3.5 ms
(the 11 ms stretches gone) and UI drawing barely faster on the console
(12 ms calm, 20 ms scoring) though 7% fewer instructions on the PC: the
console seems bound by memory (touching many scattered Lua tables), not by
interpreting. Texture memory is write-combined, so the swizzled field frame
is now built in cached memory and copied in one sequential pass. The
sampling profiler (B360_PROFILE) is on by default with the [perf] log on
the Xbox in this build, to see on the hardware where update and drawing
time goes.

Stage 10c, from the 10b console profile (13,500 samples):
- The background stayed at ~4 ms: not the copy but the mesh: ~475 vertices
  a frame, each an atan2f, sinf and cosf, which are slow software routines
  in nxdk. The renderer's effects now use fast float versions
  (src/gfx/nv2a/nv2a_fastmath.h; ~4e-7 for sin/cos, ~2e-6 rad for atan2;
  simulator screenshots differ by at most 1/255 on a few pixels). The
  game's maths is untouched (exact library).
- Sprites with draw steps (Sprite:draw with custom shader sends: blind
  chips, tags, booster and deck art) still ran the game's Lua draw_shader
  (~12% of samples): the custom-shader and vortex branches and Sprite:draw
  are now native too.
- DynaText:draw (animated text, ~8%) in C++ (engine/text.lua, from
  "function DynaText:draw()" to the end, FNV-1a).
- darken() (~4%, from the UI's embossed buttons) done natively while it is
  the game's own.
Draw check identical on both builds; replays exact.

Not redone yet: the largest
remaining Lua cost in drawing is the UI (UIElement:draw_self and text),
then the per-frame update.

## Testing without a console

`make ogx-sim` builds the host runtime with the original Xbox's code paths
and settings (`B360_OGX`, reported as "Xbox (nxdk)"), 32-bit, without
rendering: `out/ogx-sim/b360`, run like the host build
([HOST_TESTING.md](HOST_TESTING.md)).

`make ogx-sim-nv2a` is the same with the NV2A renderer on a software NV2A
(`src/gfx/nv2a/sim`, behind pbkit's API; needs nxdk's headers): it runs the
renderer's push buffer as written, reports on stderr anything it doesn't
expect (unknown methods, malformed blocks, overflows, depth test or culling
left on, the wrong vertex program; texture stages 0 and 1, the general and
final combiners and blending are simulated), and `B360_NV2A_SHOTS=<folder>` saves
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
