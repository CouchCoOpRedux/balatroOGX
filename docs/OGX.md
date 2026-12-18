# Original Xbox port (Balatro OGX)

Work in progress: the port is being rebuilt on top of Balatro360, in the
stages below. What was recovered from the first version is in
[ogx/recovered](../ogx/recovered/RECOVERY.md).

1. Build tools and the replay harness (done)
2. Boot on the console: the nxdk platform layer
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
`bin/game` and makes an ISO for xemu.

Differences from the 360 build:

- Lua is compiled as C (`B360_LUA_C`): nxdk's C++ library is built without
  exceptions, so Lua errors longjmp, as with LuaJIT on the 360.
- `LUA_ANSI`: no dynamic library loading.
- The title ID is 0x494E0001 ("IN" 0001), written by
  `tools/ogx/set_titleid.py` after cxbe.

## Deterministic replay

```
make GFX=null
tools/ogx/replay.sh /tmp/replay 4000
cmp /tmp/replay/det.txt tests/ogx/replay/expected_1.0.1o.txt
```

Plays a run with a fixed seed and frame time (`tests/ogx/replay`), printing a
checksum of the game's state every 25 frames: the run's money, hands and
random state, and the exact position, size and rotation of every card and
HUD box. Two builds play identically if their checksums match; a change in
any arithmetic on the way shows up. `expected_1.0.1o.txt` is the host
build's result with Balatro 1.0.1o (from `tools/prepare_game.py`).
