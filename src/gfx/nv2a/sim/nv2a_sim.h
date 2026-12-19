// A software NV2A behind pbkit's API, for testing the NV2A renderer on a PC
// (make ogx-sim-nv2a). It runs each push buffer block as the renderer writes
// it: the methods the renderer uses are carried out (surfaces, linear
// textures, register combiners, blending, window clip, inline arrays,
// clears), and anything else is reported once on stderr, as are malformed
// blocks. It is an interpreter of the documented behaviour, so it checks the
// renderer's bookkeeping (addresses, pitches, formats, state order, push
// buffer use), not how real hardware rounds.
//
// B360_NV2A_SHOTS=<folder> writes the shown frame as a PNG every
// B360_NV2A_SHOT_EVERY frames (default 60).
#ifndef B360_GFX_NV2A_SIM_H
#define B360_GFX_NV2A_SIM_H

#include <stddef.h>
#include <stdint.h>

typedef uint32_t DWORD;

#include "nv_regs.h"  // nxdk's lib/pbkit/nv_regs.h (the Makefile adds the path)

// pbkit (the subset the renderer uses).
void pb_extra_buffers(int n);
void pb_size(DWORD size);
int pb_init(void);
void pb_kill(void);
DWORD pb_back_buffer_width(void);
DWORD pb_back_buffer_height(void);
DWORD pb_back_buffer_pitch(void);
DWORD* pb_back_buffer(void);
DWORD* pb_extra_buffer(int n);
void pb_show_front_screen(void);
void pb_reset(void);
void pb_target_back_buffer(void);
void pb_target_extra_buffer(int n);
uint32_t* pb_begin(void);
void pb_end(uint32_t* p);
uint32_t* pb_push1(uint32_t* p, DWORD command, DWORD param1);
uint32_t* pb_push2(uint32_t* p, DWORD command, DWORD param1, DWORD param2);
int pb_finished(void);
int pb_busy(void);

namespace nv2asim {
void* alloc(size_t bytes);
void release(void* p);
uint32_t address(const void* p);
// Problems found so far (each kind is also logged once).
int errorCount();
// Writes the last shown frame as a PNG.
bool screenshot(const char* path);
}  // namespace nv2asim

#endif
