// Fast float sine, cosine and atan2 for the NV2A renderer's effects (the
// background's mesh, flames, edition patterns, the vortex). nxdk's sinf,
// cosf and atan2f are slow software routines: ~2 us each on the console,
// ~500 vertices x 3 a frame for the background alone. These are accurate to
// ~1e-6 (sin, cos) and ~1e-5 rad (atan2), far below a pixel here. The game's
// own maths (Lua, scoring) is untouched: it uses the exact library
// (src/exact/b360_libc.h).
#pragma once

#include <math.h>

namespace gfx {
namespace fastmath {

// sin and cos of a together: reduced to [-pi/4, pi/4] (in double, so large
// angles keep their precision), then polynomials.
inline void sinCos(float a, float& s, float& c) {
    const double kTwoOverPi = 0.63661977236758134308, kHalfPi = 1.57079632679489661923;
    double k = floor((double)a * kTwoOverPi + 0.5);
    float r = (float)((double)a - k * kHalfPi);
    float r2 = r * r;
    float sr = r * (1.0f + r2 * (-1.0f / 6 + r2 * (1.0f / 120 + r2 * (-1.0f / 5040))));
    float cr = 1.0f + r2 * (-0.5f + r2 * (1.0f / 24 + r2 * (-1.0f / 720 + r2 * (1.0f / 40320))));
    int q = (int)((long long)k & 3);
    switch (q) {
        case 0: s = sr; c = cr; break;
        case 1: s = cr; c = -sr; break;
        case 2: s = -sr; c = -cr; break;
        default: s = -cr; c = sr; break;
    }
}
inline float fsin(float a) {
    float s, c;
    sinCos(a, s, c);
    return s;
}
inline float fcos(float a) {
    float s, c;
    sinCos(a, s, c);
    return c;
}
inline float fatan2(float y, float x) {
    float ax = fabsf(x), ay = fabsf(y);
    float mx = ax > ay ? ax : ay, mn = ax > ay ? ay : ax;
    if (mx == 0) return 0;
    float t = mn / mx, t2 = t * t;
    // atan on [0, 1] (minimax, ~1e-5)
    float r = t * (0.99997726f + t2 * (-0.33262347f + t2 * (0.19354346f + t2 * (-0.11643287f + t2 * (0.05265332f + t2 * -0.01172120f)))));
    if (ay > ax) r = 1.57079632679f - r;
    if (x < 0) r = 3.14159265359f - r;
    return y < 0 ? -r : r;
}

}  // namespace fastmath
}  // namespace gfx

// For the effect code below its include: the fast versions by their usual names.
#define sinf(a) ::gfx::fastmath::fsin(a)
#define cosf(a) ::gfx::fastmath::fcos(a)
#define atan2f(y, x) ::gfx::fastmath::fatan2(y, x)
