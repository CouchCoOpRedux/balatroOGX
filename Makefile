# Host (Linux) build of the Balatro360 runtime, used for development and
# automated testing. The Xbox 360 builds use build/xsdk (xSDK) or
# build/xbox360/*.vcxproj (Microsoft XDK) instead.
#
#   make                 offscreen OpenGL build (needs libosmesa6-dev)  -> out/host/b360
#   make GFX=null        no rendering                                   -> out/host-null/b360
#   make GFX=vulkan      the console's Vulkan renderer, offscreen       -> out/host-vulkan/b360
#   make ppc             big-endian PowerPC build, run under qemu-ppc   -> out/ppc/b360
#   make LUA=luajit      link the system LuaJIT instead of PUC Lua 5.1  -> out/host-luajit/b360
#   make ogx-sim         the original Xbox build's code paths, settings and
#                        maths, 32-bit, no rendering (docs/OGX.md)        -> out/ogx-sim/b360
#   make ogx-sim-nv2a    ogx-sim with the Xbox's renderer on a software
#                        NV2A (needs nxdk's headers, NXDK_DIR)            -> out/ogx-sim-nv2a/b360
#   EXACT=1              any build: the Xbox's exact number formatting and
#                        maths (src/exact/b360_libc.h)
#
# The flags deliberately restrict the code to C++98 so that it also builds
# with the Visual Studio 2010-era Xbox 360 compiler.

GFX ?= gl
LUA ?= puc
CROSS ?=
OUT ?= out/host$(if $(filter-out gl,$(GFX)),-$(GFX),)$(if $(filter luajit,$(LUA)),-luajit,)

CXX := $(CROSS)g++
CC := $(CROSS)gcc

ifeq ($(LUA),luajit)
# System LuaJIT 2.1 (apt install libluajit-5.1-dev); the 360 uses LuaJIT's
# xedkbuild.bat instead, see docs/BUILDING_XDK.md.
LUAJIT_INC ?= -I/usr/include/luajit-2.1
LUAJIT_LIB ?= -lluajit-5.1
LUA_INC := $(LUAJIT_INC) -DB360_LUAJIT
LUA_LIB := $(LUAJIT_LIB)
else
LUA_INC := -Ithird_party/lua/src -Ithird_party/luabitop
LUA_LIB :=
endif
INCLUDES := $(LUA_INC) -Ithird_party/stb -Ithird_party/miniz -Isrc
WARN := -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
OPT ?= -O2 -g
# Source stamp for the first log line (see src/common/build_id.h).
GIT_COMMIT := $(shell git rev-parse --short HEAD 2>/dev/null)$(shell git status --porcelain --untracked-files=no 2>/dev/null | head -c1 | sed 's/./+/')
GIT_DATE := $(shell git log -1 --format=%cI 2>/dev/null)
STAMP := $(if $(GIT_COMMIT),-DB360_GIT_COMMIT='"$(GIT_COMMIT)"' -DB360_GIT_DATE='"$(GIT_DATE)"',)
STAMP += -DB360_VERSION='"$(shell cat tools/release/VERSION)"'
CXXFLAGS := $(OPT) -std=c++98 -fsigned-char $(WARN) $(INCLUDES) $(STAMP)
CFLAGS := $(OPT) -std=c99 -fsigned-char $(INCLUDES)

LUA_SRC := $(filter-out %/lua.c %/luac.c %/print.c %/linit.c %/loslib.c %/liolib.c,$(wildcard third_party/lua/src/*.c))
MINIZ_SRC := third_party/miniz/miniz.c third_party/miniz/miniz_tdef.c third_party/miniz/miniz_tinfl.c

RUNTIME_SRC := $(wildcard src/runtime/*.cpp) src/gfx/shader_translate.cpp src/third_party_impl.cpp \
	src/platform/posix/platform_posix.cpp src/platform/posix/main_posix.cpp

# The render thread (src/gfx/threaded_device.h), used when B360_RENDER_THREAD=1.
RUNTIME_SRC += src/gfx/threaded_device.cpp
CXXFLAGS += -DB360_RENDER_THREAD

ifeq ($(GFX),gl)
RUNTIME_SRC += src/gfx/gl/device_gl.cpp
LIBS := -lOSMesa -lpthread -lm
else ifeq ($(GFX),vulkan)
# The console's renderer (vulkan4xenon there), offscreen on any Vulkan driver
# (Mesa's lavapipe will do), with glslang-xenon built for the host:
#   make GFX=vulkan GLSLANG_SRC=/path/to/glslang-xenon GLSLANG_BUILD=/path/to/its/build
RUNTIME_SRC += src/gfx/vulkan/device_vk.cpp
GLSLANG_SRC ?= build-xsdk/deps/glslang-xenon
GLSLANG_BUILD ?= build-xsdk/deps/glslang-host
GLSLANG_LIBS := $(GLSLANG_BUILD)/glslang/libglslang.a $(GLSLANG_BUILD)/glslang/libMachineIndependent.a \
	$(GLSLANG_BUILD)/glslang/libGenericCodeGen.a $(GLSLANG_BUILD)/glslang/OSDependent/Unix/libOSDependent.a \
	$(GLSLANG_BUILD)/glslang/libglslang-default-resource-limits.a \
	$(wildcard $(GLSLANG_BUILD)/External/spirv-tools/source/opt/libSPIRV-Tools-opt.a \
	$(GLSLANG_BUILD)/External/spirv-tools/source/libSPIRV-Tools.a)
LIBS := $(GLSLANG_LIBS) -lvulkan -lpthread -lm
else ifeq ($(GFX),nv2a)
# The original Xbox's renderer on a software NV2A (src/gfx/nv2a/sim), for
# checking it on a PC. Needs nxdk's register names (lib/pbkit/nv_regs.h).
NXDK_DIR ?= ../xbox/nxdk
RUNTIME_SRC += src/gfx/nv2a/device_nv2a.cpp src/gfx/nv2a/nv2a_effects.cpp src/gfx/nv2a/sim/nv2a_sim.cpp
CXXFLAGS += -DB360_NV2A_SIM -I$(NXDK_DIR)/lib/pbkit
LIBS := -lpthread -lm
else
RUNTIME_SRC += src/gfx/null/device_null.cpp
LIBS := -lpthread -lm
endif

OBJS := $(patsubst %.c,$(OUT)/%.o,$(MINIZ_SRC)) \
	$(patsubst %.cpp,$(OUT)/%.o,$(RUNTIME_SRC))
ifeq ($(GFX),vulkan)
OBJS += $(OUT)/src/gfx/vulkan/glsl_spirv.o
endif
ifneq ($(LUA),luajit)
OBJS += $(patsubst %.c,$(OUT)/%.o,$(LUA_SRC)) $(OUT)/third_party/luabitop/bit.o
endif

# EXACT=1: exact number parsing/formatting and maths (src/exact/b360_libc.h),
# force-included everywhere. The Xbox build always uses it; ogx-sim turns it on
# so the console's maths can be tested here.
EXACT_CC_SRC := $(wildcard third_party/double-conversion/*.cc)
EXACT_C_SRC := src/exact/b360_math.c third_party/fdlibm_trig/b360_trig.c \
	$(addprefix third_party/aor_math/,exp.c log.c pow.c exp_data.c log_data.c pow_log_data.c math_err.c)
ifeq ($(EXACT),1)
CXXFLAGS += -include src/exact/b360_libc.h
CFLAGS += -include src/exact/b360_libc.h
EXACT_OBJS := $(OUT)/src/exact/b360_format.o $(patsubst %.cc,$(OUT)/%.o,$(EXACT_CC_SRC)) $(patsubst %.c,$(OUT)/%.o,$(EXACT_C_SRC))
OBJS += $(EXACT_OBJS)
endif

all: $(OUT)/b360 $(OUT)/b360-shadertool

# Header dependencies: each object's .d file (gcc -MMD), so changing a header
# rebuilds what includes it.
CXXFLAGS += -MMD -MP
CFLAGS += -MMD -MP
-include $(OBJS:.o=.d)

$(OUT)/b360: $(OBJS)
	$(CXX) -o $@ $^ $(LUA_LIB) $(LIBS) $(LDFLAGS)

$(OUT)/b360-shadertool: $(OUT)/src/tools/shadertool.o $(OUT)/src/gfx/shader_translate.o $(EXACT_OBJS)
	$(CXX) -o $@ $^ $(LDFLAGS)

src/runtime/embedded_lua.h: $(wildcard src/lua/*.lua) tools/embed_lua.py
	python3 tools/embed_lua.py

$(OUT)/src/runtime/runtime.o $(OUT)/src/runtime/lovely.o: src/runtime/embedded_lua.h

# Lua (and LuaBitOp) are compiled as C++ so Lua errors unwind C++ frames.
$(OUT)/third_party/lua/%.o: third_party/lua/%.c
	@mkdir -p $(dir $@)
	$(CXX) -x c++ $(filter-out -Wextra -Wall,$(CXXFLAGS)) -c $< -o $@

$(OUT)/third_party/luabitop/bit.o: third_party/luabitop/bit.c
	@mkdir -p $(dir $@)
	$(CXX) -x c++ $(filter-out -Wextra -Wall,$(CXXFLAGS)) -c $< -o $@

$(OUT)/third_party/miniz/%.o: third_party/miniz/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# The exact-maths libraries are built as they come, without the forced header.
$(OUT)/third_party/double-conversion/%.o: third_party/double-conversion/%.cc
	@mkdir -p $(dir $@)
	$(CXX) $(OPT) -Ithird_party -w -c $< -o $@

$(OUT)/src/exact/b360_format.o: src/exact/b360_format.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(OPT) -Isrc/exact -Ithird_party -c $< -o $@

$(patsubst %.c,$(OUT)/%.o,$(EXACT_C_SRC)): $(OUT)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(OPT) -std=c99 -Ithird_party/aor_math -DHAVE_FAST_FMA=0 -w -c $< -o $@

# glslang's C++ API needs C++17; glsl_spirv.h keeps the rest C++98.
$(OUT)/src/gfx/vulkan/glsl_spirv.o: src/gfx/vulkan/glsl_spirv.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(filter-out -std=c++98,$(CXXFLAGS)) -std=c++17 -I$(GLSLANG_SRC) -c $< -o $@

$(OUT)/src/third_party_impl.o: src/third_party_impl.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(filter-out -Wextra -Wall -std=c++98,$(CXXFLAGS)) -std=c++98 -w -c $< -o $@

$(OUT)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

ppc:
	$(MAKE) GFX=null CROSS=powerpc-linux-gnu- OUT=out/ppc LDFLAGS=-static

# The original Xbox's code paths (B360_OGX: settings, memory use, the Lua
# hooks for it) and its exact maths (EXACT=1, x87 doubles rounded to 53 bits)
# on a 32-bit host build, for testing without a console.
ogx-sim:
	$(MAKE) GFX=null EXACT=1 OUT=out/ogx-sim OPT="$(OPT) -m32 -march=pentium3 -mfpmath=sse -DB360_OGX" LDFLAGS=-m32

# The same with the Xbox's NV2A renderer on a software NV2A (B360_NV2A_SHOTS
# saves frames as PNGs; docs/OGX.md).
ogx-sim-nv2a:
	$(MAKE) GFX=nv2a EXACT=1 OUT=out/ogx-sim-nv2a OPT="$(OPT) -m32 -march=pentium3 -mfpmath=sse -DB360_OGX" LDFLAGS=-m32

# Big-endian PowerPC + LuaJIT interpreter, the closest match to the 360's
# "Release LuaJIT" build. LJ points at a LuaJIT 2.0 tree (the branch the 360
# uses) cross-built with:
#   make HOST_CC="gcc -m32" CROSS=powerpc-linux-gnu- TARGET_SYS=Linux BUILDMODE=static \
#        XCFLAGS="-DLUAJIT_DISABLE_JIT -DLUAJIT_NUMMODE=2 -DLUAJIT_USE_SYSMALLOC -ffp-contract=off"
# (-ffp-contract=off matches /fp:strict in tools/xbox360/build_luajit.bat; without it
# fused multiply-adds change math.randomseed results.)
LJ ?= third_party/luajit
ppc-luajit:
	$(MAKE) GFX=null LUA=luajit CROSS=powerpc-linux-gnu- OUT=out/ppc-luajit LDFLAGS=-static \
		LUAJIT_INC=-I$(LJ)/src LUAJIT_LIB="$(LJ)/src/libluajit.a -ldl"

clean:
	rm -rf out

.PHONY: ogx-sim-nv2a all ppc ppc-luajit ogx-sim clean
