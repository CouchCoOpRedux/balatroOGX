# Third-party code

Balatro360's own code is under the MIT licence ([LICENSE](LICENSE)). It
uses:

| Component | Location | License |
|---|---|---|
| Lua 5.1.5 | `third_party/lua` | MIT (see `third_party/lua/COPYRIGHT`) |
| LuaBitOp 1.0.2 | `third_party/luabitop` | MIT (header of `bit.c`) |
| stb_image, stb_image_write, stb_truetype, stb_vorbis | `third_party/stb` | MIT or public domain (see `third_party/stb/LICENSE`) |
| miniz 3.0.2 | `third_party/miniz` | MIT (see `third_party/miniz/LICENSE`) |
| [font8x8](https://github.com/dhepper/font8x8) `font8x8_basic`, the printable characters | `GLYPHS` in `src/lua/boot.lua` | public domain |
| [double-conversion](https://github.com/google/double-conversion) (commit in `VERSION.txt`) | `third_party/double-conversion`, original Xbox build | BSD-3-Clause (see its `LICENSE`) |
| [ARM optimized-routines](https://github.com/ARM-software/optimized-routines) `exp`, `log`, `pow` (commit in `VERSION.txt`) | `third_party/aor_math`, original Xbox build | MIT or Apache-2.0 WITH LLVM-exception (see its `LICENSE`) |
| FreeBSD msun `sin`, `cos`, via [openlibm](https://github.com/JuliaMath/openlibm) (commit in `VERSION.txt`) | `third_party/fdlibm_trig`, original Xbox build | Sun's fdlibm notice and openlibm's licences (see its `LICENSE` and the file's comments) |

The xSDK build also links code fetched at pinned revisions by
`tools/xsdk/bootstrap.sh` (none of it is in this repository); its
`build.sh` copies each licence next to the XEX (`licenses/`):

| Component | Use | License |
|---|---|---|
| [xsdk](https://github.com/xenosworks/xsdk) | runtime, kernel and GPU layer | MIT; parts from libxenon and Xenia, 3-clause BSD (its `THIRD_PARTY_NOTICES.md`) |
| [vulkan4xenon](https://github.com/xenosworks/vulkan4xenon) | Vulkan 1.0 on Xenos | MIT |
| [glslang-xenon](https://github.com/xenosworks/glslang-xenon) | GLSL to SPIR-V on the console | BSD-3-Clause and others (its `LICENSE.txt`) |
| [LuaJIT 2.0](https://luajit.org) | Lua VM | MIT |
| newlib, libgcc, libstdc++ (built by xsdk's toolchain script) | C and C++ runtime | newlib's licences; GPL-3.0 with the GCC Runtime Library Exception |

The original Xbox build links [nxdk](https://github.com/XboxDev/nxdk)
(tested with commit 848bc0e; none of it is in this repository). The release
zip carries these licences in its `licenses` folder
(`tools/ogx/package_release.sh` copies them from nxdk):

| Component | Use | License |
|---|---|---|
| nxdk's libraries (hal, pbkit, winapi, xboxkrnl, nxdk, xboxrt), parts from OpenXDK and pbkit | kernel, GPU push buffers, runtime | MIT; xboxrt's parts from LLVM compiler-rt: MIT or NCSA |
| [PDCLib](https://github.com/DevSolar/pdclib), nxdk's port | C library | CC0-1.0 |
| [libc++](https://libcxx.llvm.org), nxdk's port | C++ library | Apache-2.0 WITH LLVM-exception |
| [SDL2](https://www.libsdl.org), nxdk's port | controllers, sound output | zlib |
| libusbohci (nxdk's USB host stack) | controllers | Apache-2.0 |

## Local modifications

* `third_party/aor_math`: the files are as published; `math_entry.h`,
  `test_defs.h` and `test_sig.h` are small stand-ins for upstream's build
  machinery (they name the functions `b360_exp` etc. and drop test markers).
* `third_party/fdlibm_trig/b360_trig.c`: openlibm's `k_sin.c`, `k_cos.c`,
  `k_rem_pio2.c`, `e_rem_pio2.c`, `s_sin.c` and `s_cos.c` joined into one
  file with a small prelude in place of their headers, the kernels made
  static, shared constants defined once and the public functions named
  `b360_sin` and `b360_cos`. The arithmetic is unchanged.

* `third_party/lua/src/lvm.c`: computed-goto dispatch and inline fast
  paths for EQ, LT, LE, CALL and RETURN (original Xbox build; docs/OGX.md,
  Speed). Marked with `Balatro OGX` comments; other compilers keep the
  stock switch.

* `third_party/lua/src/loadlib.c`: `getenv` is not called on the Xbox 360
  (`_XBOX`), which has no process environment. Marked with a `Balatro360`
  comment.

The runtime's API design follows [LÖVE](https://love2d.org) (zlib license);
no LÖVE source code is included. `src/lua/boot.lua` mirrors the structure of
LÖVE's boot script (event handler table, error handler flow).
