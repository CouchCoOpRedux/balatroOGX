// CPU halves of Balatro's shaders for the NV2A renderer (nv2a_effects.h).
// Each function follows its .fs file in resources/shaders; where it departs,
// the comment says how.
#include "nv2a_effects.h"

#include <math.h>

#include "nv2a_fastmath.h"

namespace gfx {
namespace nv2afx {

namespace {

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
float maxf(float a, float b) { return a > b ? a : b; }
float minf(float a, float b) { return a < b ? a : b; }
float smoothstep(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Balatro's shaders' HSL to RGB (hue 0 to 1).
float hue2rgb(float p, float q, float t) {
    t -= floorf(t);
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 0.5f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}
void hsl2rgb(float h, float s, float l, float rgb[3]) {
    if (s <= 0) {
        rgb[0] = rgb[1] = rgb[2] = l;
        return;
    }
    float q = l < 0.5f ? l * (1 + s) : l + s - l * s;
    float p = 2 * l - q;
    rgb[0] = hue2rgb(p, q, h + 1.0f / 3.0f);
    rgb[1] = hue2rgb(p, q, h);
    rgb[2] = hue2rgb(p, q, h - 1.0f / 3.0f);
}

// A colour that may be negative, stored as (c + 1) / 2.
uint32_t signedArgb(float r, float g, float b, float a) {
    return argb((clampf(r, -1, 1) + 1) * 0.5f, (clampf(g, -1, 1) + 1) * 0.5f, (clampf(b, -1, 1) + 1) * 0.5f, a);
}

// The wavy field polychrome.fs and holo.fs share.
float editionField(float u, float v, float scale, float t) {
    float x = (u - 0.5f) * scale, y = (v - 0.5f) * scale;
    float x1 = x + 50.0f * sinf(-t / 143.6340f), y1 = y + 50.0f * cosf(-t / 99.4324f);
    float x2 = x + 50.0f * cosf(t / 53.1532f), y2 = y + 50.0f * cosf(t / 61.4532f);
    float x3 = x + 50.0f * sinf(-t / 87.53218f), y3 = y + 50.0f * sinf(-t / 49.0f);
    return (1.0f + (cosf(sqrtf(x1 * x1 + y1 * y1) / 19.483f) +
                    sinf(sqrtf(x2 * x2 + y2 * y2) / 33.155f) * cosf(y2 / 15.73f) +
                    cosf(sqrtf(x3 * x3 + y3 * y3) / 27.193f) * sinf(x3 / 21.92f))) /
           2.0f;
}

}  // namespace

uint32_t argb(float r, float g, float b, float a) {
    float c[4] = {a, r, g, b};
    uint32_t out = 0;
    for (int i = 0; i < 4; ++i) out = (out << 8) | (uint32_t)(clampf(c[i], 0, 1) * 255.0f + 0.5f);
    return out;
}

// ------------------------------------------------------------------ paint
void backgroundRamp(const float c1[4], const float c2[4], const float c3[4], float contrast, float spinAmount,
                    float fieldMax, uint32_t out[256]) {
    if (contrast < 0.01f) contrast = 0.01f;
    float cm = 0.25f * contrast + 0.5f * spinAmount + 1.2f;
    float k = 0.3f / contrast;
    for (int i = 0; i < 256; ++i) {
        float field = i / 255.0f * fieldMax;  // length(uv) * 0.035
        float paint = minf(2.0f, maxf(0.0f, field * cm));
        float c1p = maxf(0.0f, 1.0f - cm * fabsf(1.0f - paint));
        float c2p = maxf(0.0f, 1.0f - cm * fabsf(paint));
        float c3p = 1.0f - minf(1.0f, c1p + c2p);
        float col[4];
        for (int ch = 0; ch < 3; ++ch) col[ch] = k * c1[ch] + (1 - k) * (c1[ch] * c1p + c2[ch] * c2p + c3[ch] * c3p);
        col[3] = k * c1[3] + (1 - k) * (c1[3] * c1p + c2[3] * c2p + c3p * c1[3]);
        out[i] = argb(col[0], col[1], col[2], col[3]);
    }
}

void splashRamp(const float c1[4], const float c2[4], float time, float midFlash, float fieldMax, uint32_t out[256]) {
    static const float kBlack[4] = {0.6f * 79 / 255.0f, 0.6f * 99 / 255.0f, 0.6f * 103 / 255.0f, 1.0f};
    for (int i = 0; i < 256; ++i) {
        float len = i / 255.0f * fieldMax / 0.035f;  // length(sv)
        float smoke = minf(2.0f, maxf(-2.0f, 1.5f + len * 0.12f - 0.17f * minf(10.0f, time * 1.2f - 4.0f)));
        if (smoke < 0.2f) smoke = (smoke - 0.2f) * 0.6f + 0.2f;
        float c1p = maxf(0.0f, 1.0f - 2.0f * fabsf(1.0f - smoke));
        float c2p = maxf(0.0f, 1.0f - 2.0f * smoke);
        float cb = 1.0f - minf(1.0f, c1p + c2p);
        float col[4];
        for (int ch = 0; ch < 3; ++ch) col[ch] = c1[ch] * c1p + c2[ch] * c2p + kBlack[ch] * cb;
        col[3] = c1[3] * c1p + c2[3] * c2p + cb * c1[3];
        float m = maxf(c1p, c2p);
        float flash = maxf(midFlash * 0.8f, m * 5.0f - 4.4f) + midFlash * m;
        for (int ch = 0; ch < 4; ++ch) col[ch] = col[ch] * (1 - flash) + flash;
        out[i] = argb(col[0], col[1], col[2], col[3]);
    }
}

// The shaders' uv: centred, divided by the screen's diagonal.
static void screenUv(float x, float y, float w, float h, float& ux, float& uy) {
    float d = sqrtf(w * w + h * h);
    ux = (x - 0.5f * w) / d;
    uy = (y - 0.5f * h) / d;
}

void backgroundSwirl(float x, float y, float w, float h, float spinTime, float spinAmount, float half, float& u,
                     float& v) {
    float ux, uy;
    screenUv(x, y, w, h, ux, uy);
    ux -= 0.12f;
    float len = sqrtf(ux * ux + uy * uy);
    float speed = spinTime * 0.5f * 0.2f + 302.2f;
    float angle = atan2f(uy, ux) + speed - 0.5f * 20.0f * (spinAmount * len + (1.0f - spinAmount));
    float sx = len * cosf(angle), sy = len * sinf(angle);
    u = (sx + half) / (2 * half);
    v = (sy + half) / (2 * half);
}

void splashSwirl(float x, float y, float w, float h, float time, float vortSpeed, float vortOffset, float half,
                 float& u, float& v) {
    float ux, uy;
    screenUv(x, y, w, h, ux, uy);
    float len = sqrtf(ux * ux + uy * uy);
    float speed = time * vortSpeed;
    float s6 = minf(6.0f, speed);
    float angle = atan2f(uy, ux) + (2.2f + 0.4f * s6) * len - 1.0f - speed * 0.05f - s6 * speed * 0.02f + vortOffset;
    float sx = len * cosf(angle), sy = len * sinf(angle);
    u = (sx + half) / (2 * half);
    v = (sy + half) / (2 * half);
}

// --------------------------------------------------------------------- CRT
void crtPoint(const Crt& c, float s, float t, float& u, float& v, float& mask) {
    float x = (s * 2 - 1) * c.scale[0], y = (t * 2 - 1) * c.scale[1];
    float bx = x + y * y * x * (c.distortion[0] - 1), by = y + x * x * y * (c.distortion[1] - 1);
    const float kBuff = 0.01f;
    mask = (1 - smoothstep(1 - c.feather, 1, fabsf(bx) - kBuff)) * (1 - smoothstep(1 - c.feather, 1, fabsf(by) - kBuff));
    u = (bx + 1) / 2;
    v = (by + 1) / 2;
}

void crtTone(const Crt& c, float scale[3], float bias[3]) {
    // The scanline overlay's average per channel (over its period).
    static const float kScan[3] = {-0.2240f, -0.1153f, -0.1166f};
    float ci = c.crtIntensity;
    float adj = maxf(0.0f, ci / (0.16f * 0.3f));
    float noise = clampf(c.noise, 0, 1);
    float m = 1.0f + 0.14f + adj * (0.012f - c.bloom * 0.12f);
    float bloom = (c.bloom > 0.00001f && ci > 0.000001f) ? 0.03f * adj : 0.0f;
    for (int ch = 0; ch < 3; ++ch) {
        float k = (1.0f - ci + ci * kScan[ch]) * (1 - noise);  // colour kept
        float b = 0.5f * noise;                                // noise at its average
        float lift = 0.55f + 0.02f * adj * c.bloom * 0.7f;
        // ((colour * k + b) - lift) * m + 0.5, then the bloom's share
        scale[ch] = k * m * (1 - bloom);
        bias[ch] = ((b - lift) * m + 0.5f) * (1 - bloom);
    }
}

// ---------------------------------------------------------------- editions
void pattern(Pattern p, const float args[4], float time, int w, int h, uint32_t* out) {
    for (int py = 0; py < h; ++py) {
        float v = (py + 0.5f) / h;
        for (int px = 0; px < w; ++px) {
            float u = (px + 0.5f) / w;
            uint32_t c = 0;
            switch (p) {
            case POLYCHROME: {
                // polychrome.fs keeps the card's lightness L, turns its hue
                // by res and sets the saturation to about 0.55: the colour is
                // L + (1 - |2L - 1|) x 0.55 x (pure hue - 0.5). This is the
                // last factor (the card's own hue is left out); the
                // combiners do the rest.
                float t = args[1] * 2.221f + time;
                float field = editionField(u, v, 50.0f, t);
                float res = 0.5f + 0.5f * cosf(args[0] * 2.612f + (field - 0.5f) * 3.14f);
                float rgb[3];
                hsl2rgb(res + args[1] * 0.04f, 1.0f, 0.5f, rgb);
                c = signedArgb(0.55f * (rgb[0] - 0.5f), 0.55f * (rgb[1] - 0.5f), 0.55f * (rgb[2] - 0.5f), 1);
                break;
            }
            case HOLO: {
                float t = args[1] * 7.221f + time;
                float field = editionField(u, v, 250.0f, t);
                float res = 0.5f + 0.5f * cosf(args[0] * 2.612f + (field - 0.5f) * 3.14f);
                const float g = 0.79f;
                float fac = 0.5f * maxf(maxf(maxf(0.0f, 7.0f * fabsf(cosf(u * g * 20.0f)) - 6.0f),
                                             maxf(0.0f, 7.0f * cosf(v * g * 45.0f + u * g * 20.0f) - 6.0f)),
                                        maxf(0.0f, 7.0f * cosf(v * g * 45.0f - u * g * 20.0f) - 6.0f));
                // holo.fs mixes about a third of a pale, tinted rainbow into
                // the card: this is that third (the combiners add the other
                // two thirds of the card); the hue starts from the blue the
                // shader mixes in
                float rgb[3];
                hsl2rgb(0.65f + res + fac, 1.0f, 0.78f, rgb);
                c = signedArgb(0.35f * rgb[0] * 0.9f, 0.35f * rgb[1] * 0.8f, 0.35f * rgb[2] * 1.2f, 1);
                break;
            }
            case FOIL: {
                float ax = (u - 0.5f) * (71.0f / 95.0f), ay = v - 0.5f;  // a card's shape
                float r = args[0], g = args[1];
                float l90 = 90.0f * sqrtf(ax * ax + ay * ay);
                float l113 = 113.1121f * sqrtf(ax * ax + ay * ay);
                float fac = clampf(2.0f * sinf(l90 + r * 2.0f + 3.0f * (1.0f + 0.8f * cosf(l113 - r * 3.121f))) - 1.0f -
                                       maxf(5.0f - l90, 0.0f),
                                   0, 1);
                float rx = cosf(r * 0.1221f), ry = sinf(r * 0.3512f);
                float la = sqrtf(ax * ax + ay * ay), lr = sqrtf(rx * rx + ry * ry);
                float angle = la > 0 ? (rx * ax + ry * ay) / (lr * la) : 0.0f;
                float fac2 = clampf(5.0f * cosf(g * 0.3f + angle * 3.14f * (2.2f + 0.9f * sinf(r * 1.65f + 0.2f * g))) -
                                        4.0f - maxf(2.0f - 20.0f * la, 0.0f),
                                    0, 1);
                float fac3 = 0.3f * clampf(2.0f * sinf(r * 5.0f + u * 3.0f + 3.0f * (1.0f + 0.5f * cosf(r * 7.0f))) - 1.0f, -1, 1);
                float fac4 =
                    0.3f * clampf(2.0f * sinf(r * 6.66f + v * 3.8f + 3.0f * (1.0f + 0.5f * cosf(r * 3.414f))) - 1.0f, -1, 1);
                float m = maxf(maxf(fac, maxf(fac2, maxf(fac3, maxf(fac4, 0.0f)))) + 2.2f * (fac + fac2 + fac3 + fac4), 0.0f);
                // foil.fs with the card's colour spread taken as 0.6
                const float delta = 0.6f;
                c = signedArgb(-delta + delta * m * 0.3f, -delta + delta * m * 0.3f, delta * m * 1.9f,
                               0.3f + 0.9f * minf(0.5f, m * 0.1f));
                break;
            }
            case SHINE: {
                float r = args[0];
                float fac = 0.8f + 0.9f * sinf(13.0f * u + 5.32f * v + r * 12.0f + cosf(r * 5.3f + v * 4.2f - u * 4.0f));
                float fac2 = 0.5f + 0.5f * sinf(10.0f * u + 2.32f * v + r * 5.0f - cosf(r * 2.3f + u * 8.2f));
                float fac3 = 0.5f + 0.5f * sinf(12.0f * u + 6.32f * v + r * 6.111f + sinf(r * 5.3f + v * 3.2f));
                float fac4 = 0.5f + 0.5f * sinf(4.0f * u + 2.32f * v + r * 8.111f + sinf(r * 1.3f + v * 13.2f));
                float fac5 = sinf(8.0f * u + 5.32f * v + r * 12.0f + cosf(r * 5.3f + v * 4.2f - u * 4.0f));
                float m = 0.6f * maxf(maxf(fac, maxf(fac2, maxf(fac3, 0.0f))) + (fac + fac2 + fac3 * fac4), 0.0f);
                // voucher.fs / booster.fs with the card's colour spread taken as
                // 0.25 and its darkest channel as 0.3
                const float delta = 0.25f, low = 0.3f;
                float a = 0.8f * clampf(0.3f * maxf(low * 0.2f, delta) + minf(maxf(m * 0.1f, 0.0f), 0.4f), 0, 1) +
                          0.15f * m * (0.1f + delta);
                c = signedArgb(0.4f - delta + delta * m * (0.7f + fac5 * 0.07f) - 0.1f,
                               0.4f - delta + delta * m * (0.7f - fac5 * 0.17f) - 0.1f,
                               0.8f - delta + delta * m * 0.7f - 0.1f, a);
                break;
            }
            case DEBUFF: {
                // debuff.fs replaces the card's colour: on the cross red
                // (saturation 0.7) at 0.8 of the card's lightness, opaque;
                // elsewhere a dull red (saturation 0.25) at 0.7 of it, at 30%.
                // As lightness x this colour x 2 (the combiners), unsigned.
                float wdt = (args[1] != 0.0f) ? 0.1f : 0.0f;
                bool cross = (u + v > 1 - wdt && u + v < 1 + wdt) || ((1 - u) + v > 1 - wdt && (1 - u) + v < 1 + wdt);
                c = cross ? argb(0.8f, 0.24f, 0.24f, 1.0f) : argb(0.44f, 0.14f, 0.14f, 0.3f);  // matched to the PC
                break;
            }
            default:
                break;
            }
            out[py * w + px] = c;
        }
    }
}

void patternLoopFrame(Pattern p, int i, int n, int w, int h, uint32_t* out, uint32_t* scratch) {
    // Held still: the clock (args[1]) and time, at values in a typical run.
    const float kTime = 120.0f;
    float s = (float)i / (float)n * kLoopRange;
    float a[4] = {s, kTime, 0, 0}, b[4] = {s - kLoopRange, kTime, 0, 0};
    pattern(p, a, kTime, w, h, out);
    if (p == DEBUFF) return;  // doesn't move
    pattern(p, b, kTime, w, h, scratch);
    // out = (1 - k) x P(s) + k x P(s - range), k = s / range: a frame n
    // would be P(range - range) = P(0) = frame 0, so the loop wraps without
    // a jump.
    unsigned k = (unsigned)((float)i / (float)n * 256.0f + 0.5f);
    for (int j = 0; j < w * h; ++j) {
        uint32_t x = out[j], y = scratch[j], r = 0;
        for (int c = 0; c < 32; c += 8) {
            unsigned xa = (x >> c) & 255, ya = (y >> c) & 255;
            r |= (uint32_t)((xa * (256 - k) + ya * k + 128) >> 8) << c;
        }
        out[j] = r;
    }
}

int loopFrame(float s, int n) {
    float f = fmodf(s, kLoopRange);
    if (f < 0) f += kLoopRange;
    int i = (int)(f / kLoopRange * (float)n + 0.5f);
    return i >= n ? 0 : i;
}

// ------------------------------------------------------------------ flames
void flame(const uint8_t* noise, int nw, int nh, float noiseMax, float amount, const float c1[4], const float c2[4],
           int w, int h, uint32_t* out) {
    float intensity = minf(10.0f, amount);
    for (int py = 0; py < h; ++py) {
        for (int px = 0; px < w; ++px) {
            uint32_t col = 0;
            if (intensity >= 0.1f) {
                float ux = (px + 0.5f) / w - 0.5f, uy = (py + 0.5f) / h - 0.5f;
                int nx = px * nw / w, ny = py * nh / h;
                // the moving noise and the 0.1 * (length(uv) - 0.5) term, as
                // ogx_prep.cpp stored them
                float b = noise[ny * nw + nx] / 255.0f * noiseMax;
                float smoke = maxf(0.0f, b * (2.0f / (2.0f + intensity * 0.2f)));
                smoke += maxf(0.0f, 2.0f - 0.3f * intensity) * maxf(0.0f, 2.0f * (uy - 0.5f) * (uy - 0.5f));
                if (fabsf(ux) > 0.4f) smoke += 10.0f * (fabsf(ux) - 0.4f);
                float ex = ux * 0.19f, ey = uy - 0.1f;
                float el = sqrtf(ex * ex + ey * ey);
                if (el < minf(0.1f, intensity * 0.5f) && smoke > 1.0f) smoke += minf(8.5f, intensity * 10.0f) * (el - 0.1f);
                if (smoke <= 1.0f) {
                    float c[4] = {c1[0], c1[1], c1[2], 1.0f};
                    if (uy < 0.12f) {
                        float d = 0.12f - uy;
                        for (int ch = 0; ch < 3; ++ch) {
                            c[ch] = c[ch] * (1.0f - 0.5f * d) + 2.5f * d * c2[ch];
                            c[ch] += c[ch] * (-2.0f + 0.5f * intensity * smoke) * d;
                        }
                    }
                    col = argb(c[0], c[1], c[2], 1.0f);
                }
            }
            out[py * w + px] = col;
        }
    }
}

}  // namespace nv2afx
}  // namespace gfx
