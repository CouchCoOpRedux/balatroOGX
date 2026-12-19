// What the NV2A renderer needs from the console: nxdk's pbkit (push buffer,
// frame buffers, page flipping) and physically contiguous memory the GPU can
// read. In the ogx-sim test build the same calls go to a software NV2A
// (sim/nv2a_sim.h), so the renderer's push buffer can be checked on a PC.
#ifndef B360_GFX_NV2A_HW_H
#define B360_GFX_NV2A_HW_H

#include <stddef.h>
#include <stdint.h>

#ifdef B360_NV2A_SIM
#include "sim/nv2a_sim.h"
#else
#include <pbkit/pbkit.h>
#endif

namespace gfx {
namespace nv2ahw {

// Contiguous, write-combined memory the GPU can use (textures). NULL if none.
void* alloc(size_t bytes);
void release(void* p);
// The address the GPU uses for p (DMA contexts cover all of memory).
uint32_t gpuAddress(const void* p);
// Hands the screen to the renderer (stops the platform's text log on it).
void takeScreen();

}  // namespace nv2ahw
}  // namespace gfx

#endif
