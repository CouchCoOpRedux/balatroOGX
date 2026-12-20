// The CPU half of the NV2A renderer's stand-ins for Balatro's shaders: the
// arithmetic of each .fs file (resources/shaders) that the register
// combiners can't do, done for a few thousand points a frame instead of for
// every pixel. The renderer (device_nv2a.cpp) feeds the results to the GPU as
// small textures, colour ramps and mesh coordinates; docs/OGX.md says how
// each shader is drawn.
//
// Colours out are 0xAARRGGBB (the NV2A's A8R8G8B8 in memory).
#ifndef B360_GFX_NV2A_EFFECTS_H
#define B360_GFX_NV2A_EFFECTS_H

#include <stdint.h>

namespace gfx {
namespace nv2afx {

uint32_t argb(float r, float g, float b, float a);

// ------------------------------------------------- paint (background, splash)
// The prepared paint field (ogx/bgfield2.bin, ogx_prep.cpp): per frame, for a
// square of the swirled uv from -half to half, length(uv after the paint
// loop) * 0.035 stored as 0-255 over 0 to fieldMax.

// background.fs's colouring for each stored value.
void backgroundRamp(const float c1[4], const float c2[4], const float c3[4], float contrast, float spinAmount,
                    float fieldMax, uint32_t out[256]);
// splash.fs's colouring for each stored value.
void splashRamp(const float c1[4], const float c2[4], float time, float midFlash, float fieldMax, uint32_t out[256]);

// Where screen point (x, y) of a w x h target reads the field, 0 to 1 across
// its square (half: the field's half-width in uv).
void backgroundSwirl(float x, float y, float w, float h, float spinTime, float spinAmount, float half, float& u,
                     float& v);
void splashSwirl(float x, float y, float w, float h, float time, float vortSpeed, float vortOffset, float half,
                 float& u, float& v);

// ------------------------------------------------------------------- CRT
struct Crt {
    float distortion[2], scale[2], feather, crtIntensity, bloom, noise;
};
// Where point (s, t) (0 to 1 across the canvas) reads it, and how much of it
// shows (the dark edge).
void crtPoint(const Crt& c, float s, float t, float& u, float& v, float& mask);
// CRT.fs's brightness and contrast with its scanlines, noise and bloom taken
// at their averages: out = colour * scale + bias, per channel.
void crtTone(const Crt& c, float scale[3], float bias[3]);

// ------------------------------------------------------------- editions
enum Pattern { POLYCHROME, HOLO, FOIL, SHINE, DEBUFF, PATTERN_COUNT };
// A card-sized pattern (uv 0 to 1 over the card), w x h, for the edition's
// overlay at the shader's values (args: its vec2/vec4 uniform; time).
// Colours are stored as (c + 1) / 2 so they can be negative (the combiners
// expand them back).
void pattern(Pattern p, const float args[4], float time, int w, int h, uint32_t* out);

// Edition patterns as a loop (made once, then only looked up): Balatro sends
// each card's edition shader a value s (its rotation, wobble and tilt plus
// time / 28) and the time; the patterns move mostly with s. Frame i of n is
// the pattern at s = i/n x kLoopRange with the time held still, blended with
// the one a range earlier so the loop has no seam; a card shows the frame of
// its own s (loopFrame).
const float kLoopRange = 2.4052f;  // 2 pi / 2.612: one turn of polychrome and holo
void patternLoopFrame(Pattern p, int i, int n, int w, int h, uint32_t* out, uint32_t* scratch);
int loopFrame(float s, int n);

// ------------------------------------------------------------------ flames
// flame.fs for one flame, w x h, from the prepared noise frame (60x60, 0-255
// over 0 to noiseMax).
void flame(const uint8_t* noise, int nw, int nh, float noiseMax, float amount, const float c1[4], const float c2[4],
           int w, int h, uint32_t* out);

}  // namespace nv2afx
}  // namespace gfx

#endif
