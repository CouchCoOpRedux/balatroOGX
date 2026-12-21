// Software NV2A for the ogx-sim-nv2a test build (see nv2a_sim.h).
#include "nv2a_sim.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "stb_image_write.h"

namespace {

// ------------------------------------------------------------------ memory
// One 64 MB arena stands in for the console's RAM; GPU addresses are offsets.
const uint32_t kArena = 64u << 20;
uint8_t* g_ram = NULL;
std::map<uint32_t, uint32_t> g_used;  // offset -> size
std::map<uint32_t, uint32_t> g_free;  // offset -> size

void initRam() {
    if (g_ram) return;
    g_ram = (uint8_t*)calloc(kArena, 1);
    g_free[4096] = kArena - 4096;  // keep address 0 unused
}

uint32_t ramAlloc(uint32_t bytes) {
    initRam();
    bytes = (bytes + 4095) & ~4095u;
    for (std::map<uint32_t, uint32_t>::iterator it = g_free.begin(); it != g_free.end(); ++it) {
        if (it->second < bytes) continue;
        uint32_t off = it->first, size = it->second;
        g_free.erase(it);
        if (size > bytes) g_free[off + bytes] = size - bytes;
        g_used[off] = bytes;
        return off;
    }
    return 0;
}

void ramFree(uint32_t off) {
    std::map<uint32_t, uint32_t>::iterator it = g_used.find(off);
    if (it == g_used.end()) return;
    uint32_t size = it->second;
    g_used.erase(it);
    g_free[off] = size;
    // Merge with neighbours.
    std::map<uint32_t, uint32_t>::iterator f = g_free.find(off);
    std::map<uint32_t, uint32_t>::iterator n = f;
    ++n;
    if (n != g_free.end() && f->first + f->second == n->first) {
        f->second += n->second;
        g_free.erase(n);
    }
    if (f != g_free.begin()) {
        std::map<uint32_t, uint32_t>::iterator pr = f;
        --pr;
        if (pr->first + pr->second == f->first) {
            pr->second += f->second;
            g_free.erase(f);
        }
    }
}

// ------------------------------------------------------------------ errors
int g_errors = 0;
std::set<std::string> g_reported;

void problem(const char* what, uint32_t value = 0) {
    char key[160];
    snprintf(key, sizeof key, "%s", what);
    ++g_errors;
    if (g_reported.insert(key).second) fprintf(stderr, "[nv2asim] %s (0x%x)\n", what, value);
}

// ----------------------------------------------------------- frame buffers
const int kW = 640, kH = 480;
const uint32_t kPitch = kW * 4;
int g_extraCount = 0;
uint32_t g_pbSize = 512 * 1024;
uint32_t g_fb[3];         // front + two back buffers
uint32_t g_extra[4];
int g_back = 1, g_front = 0;
bool g_inited = false;
int g_frame = 0;
std::string g_shotDir;
int g_shotEvery = 60;

// Current surface.
uint32_t g_surf = 0;

// ------------------------------------------------------------- push buffer
std::vector<uint32_t> g_pb;
uint32_t g_put = 0;    // dword index
uint32_t g_begin = 0;  // dword index of the open block
bool g_open = false;

// ------------------------------------------------------------------- state
struct Vec4 {
    float r, g, b, a;
};

uint32_t g_regs[0x2000 / 4];  // last value written to each 3D method
std::vector<uint32_t> g_program;
uint32_t g_programLoad = 0;
bool g_inBegin = false;
std::vector<float> g_inline;

const uint32_t kExpectedProgram[] = {
    0x00000000, 0x0020001b, 0x0836106c, 0x2070f800,
    0x00000000, 0x0020061b, 0x0836106c, 0x2070f818,
    0x00000000, 0x0020121b, 0x0836106c, 0x2070f848,
    0x00000000, 0x0020141b, 0x0836106c, 0x2070f851,
};

inline uint32_t reg(uint32_t method) { return g_regs[method / 4]; }

Vec4 unpackArgb(uint32_t v) {
    Vec4 c = {((v >> 16) & 255) / 255.0f, ((v >> 8) & 255) / 255.0f, (v & 255) / 255.0f, (v >> 24) / 255.0f};
    return c;
}

float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
float clampS(float v) { return v < -1 ? -1 : (v > 1 ? 1 : v); }

// --------------------------------------------------------------- textures
Vec4 texel(uint32_t base, uint32_t pitch, uint32_t fmt, int x, int y) {
    bool wide = fmt != NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_A4R4G4B4;
    const uint8_t* p = g_ram + base + (size_t)y * pitch + (size_t)x * (wide ? 4 : 2);
    Vec4 c;
    switch (fmt) {
    case NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_A4R4G4B4: {
        unsigned v = p[0] | (p[1] << 8);
        c.b = (v & 15) / 15.0f; c.g = ((v >> 4) & 15) / 15.0f; c.r = ((v >> 8) & 15) / 15.0f; c.a = (v >> 12) / 15.0f;
        break;
    }
    case NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_A8B8G8R8:
        c.r = p[0] / 255.0f; c.g = p[1] / 255.0f; c.b = p[2] / 255.0f; c.a = p[3] / 255.0f;
        break;
    case NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_A8R8G8B8:
        c.b = p[0] / 255.0f; c.g = p[1] / 255.0f; c.r = p[2] / 255.0f; c.a = p[3] / 255.0f;
        break;
    case NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_X8R8G8B8:
        c.b = p[0] / 255.0f; c.g = p[1] / 255.0f; c.r = p[2] / 255.0f; c.a = 1.0f;
        break;
    default:
        problem("texture format not simulated", fmt);
        c.r = 1; c.g = 0; c.b = 1; c.a = 1;
        break;
    }
    return c;
}

// A swizzled 8-bit palettized texel (SZ_I8_A8R8G8B8): u in the even bits
// of the offset, v in the odd ones (square textures), each value an index
// into 256 A8R8G8B8 entries.
Vec4 texelI8(uint32_t base, uint32_t palette, int x, int y) {
    uint32_t off = 0;
    for (int b = 0; b < 12; ++b) {
        if (x & (1 << b)) off |= 1u << (2 * b);
        if (y & (1 << b)) off |= 1u << (2 * b + 1);
    }
    uint8_t i = g_ram[base + off];
    const uint8_t* p = g_ram + palette + (uint32_t)i * 4;
    Vec4 c;
    c.b = p[0] / 255.0f; c.g = p[1] / 255.0f; c.r = p[2] / 255.0f; c.a = p[3] / 255.0f;
    return c;
}

// Texture stage s's registers are 64 bytes apart.
Vec4 sampleTex(int s, float u, float v) {
    Vec4 none = {0, 0, 0, 0};
    uint32_t o = (uint32_t)s * 64;
    uint32_t ctl0 = reg(NV097_SET_TEXTURE_CONTROL0 + o);
    if (!(ctl0 & NV097_SET_TEXTURE_CONTROL0_ENABLE)) return none;
    uint32_t fmtReg = reg(NV097_SET_TEXTURE_FORMAT + o);
    uint32_t fmt = (fmtReg >> 8) & 0xFF;
    uint32_t dims = (fmtReg >> 4) & 0xF;
    if (dims != 2) problem("texture is not 2D", fmtReg);
    if ((fmtReg & 3) != 1 && (fmtReg & 3) != 2) problem("texture context DMA not A or B", fmtReg);
    uint32_t base = reg(NV097_SET_TEXTURE_OFFSET + o);
    if (fmt == NV097_SET_TEXTURE_FORMAT_COLOR_SZ_I8_A8R8G8B8) {
        uint32_t lu = (fmtReg >> 20) & 0xF, lv = (fmtReg >> 24) & 0xF;
        if (lu != lv) problem("swizzled texture not square", fmtReg);
        uint32_t pal = reg(NV097_SET_TEXTURE_PALETTE + o);
        if (pal & 1) problem("palette context DMA not A", pal);
        if (((pal >> 2) & 3) != NV097_SET_TEXTURE_PALETTE_LENGTH_256) problem("palette not 256 entries", pal);
        uint32_t palette = pal & 0xFFFFFFC0u;
        int n = 1 << lu;
        if (base + (size_t)n * n > kArena || palette + 1024 > kArena) {
            problem("palettized texture beyond memory", base);
            return none;
        }
        float fu = u * n - 0.5f, fv = v * n - 0.5f;   // 0-1 coordinates
        uint32_t filt = reg(NV097_SET_TEXTURE_FILTER + o);
        if (((filt >> 24) & 0xF) == 1) {
            int x = (int)floorf(u * n), y = (int)floorf(v * n);
            x = x < 0 ? 0 : (x >= n ? n - 1 : x);
            y = y < 0 ? 0 : (y >= n ? n - 1 : y);
            return texelI8(base, palette, x, y);
        }
        int x0 = (int)floorf(fu), y0 = (int)floorf(fv);
        float ax = fu - x0, ay = fv - y0;
        Vec4 acc = {0, 0, 0, 0};
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i) {
                int x = x0 + i, y = y0 + j;
                x = x < 0 ? 0 : (x >= n ? n - 1 : x);
                y = y < 0 ? 0 : (y >= n ? n - 1 : y);
                float wgt = (i ? ax : 1 - ax) * (j ? ay : 1 - ay);
                Vec4 t = texelI8(base, palette, x, y);
                acc.r += t.r * wgt; acc.g += t.g * wgt; acc.b += t.b * wgt; acc.a += t.a * wgt;
            }
        return acc;
    }
    uint32_t pitch = reg(NV097_SET_TEXTURE_CONTROL1 + o) >> 16;
    uint32_t rect = reg(NV097_SET_TEXTURE_IMAGE_RECT + o);
    int w = (int)(rect >> 16), h = (int)(rect & 0xFFFF);
    if (pitch & 63) problem("texture pitch not a multiple of 64", pitch);
    if (w <= 0 || h <= 0) { problem("texture size zero", rect); return none; }
    if (base + (size_t)(h - 1) * pitch + (size_t)w * 4 > kArena) { problem("texture beyond memory", base); return none; }
    if ((uint32_t)w * 4 > pitch) problem("texture wider than its pitch", rect);
    uint32_t addr = reg(NV097_SET_TEXTURE_ADDRESS + o);
    if ((addr & 0xF) != 3 || ((addr >> 8) & 0xF) != 3) problem("texture address mode not simulated", addr);
    uint32_t filt = reg(NV097_SET_TEXTURE_FILTER + o);
    uint32_t mag = (filt >> 24) & 0xF;  // same filter both ways in practice
    if (mag == 1) {
        int x = (int)floorf(u), y = (int)floorf(v);
        x = x < 0 ? 0 : (x >= w ? w - 1 : x);
        y = y < 0 ? 0 : (y >= h ? h - 1 : y);
        return texel(base, pitch, fmt, x, y);
    }
    float fu = u - 0.5f, fv = v - 0.5f;
    int x0 = (int)floorf(fu), y0 = (int)floorf(fv);
    float ax = fu - x0, ay = fv - y0;
    Vec4 acc = {0, 0, 0, 0};
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            int x = x0 + i, y = y0 + j;
            x = x < 0 ? 0 : (x >= w ? w - 1 : x);
            y = y < 0 ? 0 : (y >= h ? h - 1 : y);
            float wgt = (i ? ax : 1 - ax) * (j ? ay : 1 - ay);
            Vec4 t = texel(base, pitch, fmt, x, y);
            acc.r += t.r * wgt; acc.g += t.g * wgt; acc.b += t.b * wgt; acc.a += t.a * wgt;
        }
    return acc;
}

// -------------------------------------------------------------- combiners
struct CombRegs {
    Vec4 r[16];
};

float mapIn(float x, uint32_t m) {
    switch (m) {
    case 0: return x < 0 ? 0 : x;                   // unsigned identity
    case 1: return 1 - (x < 0 ? 0 : x);             // unsigned invert
    case 2: return 2 * (x < 0 ? 0 : x) - 1;         // expand normal
    case 3: return 1 - 2 * (x < 0 ? 0 : x);         // expand negate
    case 4: return (x < 0 ? 0 : x) - 0.5f;          // half bias normal
    case 5: return 0.5f - (x < 0 ? 0 : x);          // half bias negate
    case 6: return x;                               // signed identity
    default: return -x;                             // signed negate
    }
}

// One input of a general combiner: 3 components for RGB, 1 for alpha.
void input(const CombRegs& R, uint32_t ch, bool rgbPortion, float out[3]) {
    uint32_t src = ch & 0xF, alpha = (ch >> 4) & 1, map = (ch >> 5) & 7;
    const Vec4& v = R.r[src];
    if (rgbPortion) {
        float a = alpha ? v.a : 0;
        out[0] = mapIn(alpha ? a : v.r, map);
        out[1] = mapIn(alpha ? a : v.g, map);
        out[2] = mapIn(alpha ? a : v.b, map);
    } else {
        out[0] = mapIn(alpha ? v.a : v.b, map);
    }
}

float outOp(float x, uint32_t op) {
    switch (op) {
    case 0: return x;
    case 1: return x - 0.5f;
    case 2: return x * 2;
    case 3: return (x - 0.5f) * 2;
    case 4: return x * 4;
    case 6: return x * 0.5f;
    default: problem("combiner output op not valid", op); return x;
    }
}

void generalStage(CombRegs& R, int stage) {
    uint32_t icwC = reg(NV097_SET_COMBINER_COLOR_ICW + stage * 4), ocwC = reg(NV097_SET_COMBINER_COLOR_OCW + stage * 4);
    uint32_t icwA = reg(NV097_SET_COMBINER_ALPHA_ICW + stage * 4), ocwA = reg(NV097_SET_COMBINER_ALPHA_OCW + stage * 4);
    uint32_t ctl = reg(NV097_SET_COMBINER_CONTROL);
    bool eachFactor0 = ((ctl >> 12) & 0xF) != 0, eachFactor1 = ((ctl >> 16) & 0xF) != 0;
    R.r[1] = unpackArgb(reg(NV097_SET_COMBINER_FACTOR0 + (eachFactor0 ? stage : 0) * 4));
    R.r[2] = unpackArgb(reg(NV097_SET_COMBINER_FACTOR1 + (eachFactor1 ? stage : 0) * 4));
    bool muxMsb = ((ctl >> 8) & 0xF) != 0;

    // RGB portion.
    float A[3], B[3], C[3], D[3];
    input(R, icwC >> 24, true, A);
    input(R, (icwC >> 16) & 0xFF, true, B);
    input(R, (icwC >> 8) & 0xFF, true, C);
    input(R, icwC & 0xFF, true, D);
    float ab[3], cd[3], sum[3];
    bool abDot = (ocwC >> 13) & 1, cdDot = (ocwC >> 12) & 1, mux = (ocwC >> 14) & 1;
    float abd = A[0] * B[0] + A[1] * B[1] + A[2] * B[2], cdd = C[0] * D[0] + C[1] * D[1] + C[2] * D[2];
    float sel = R.r[0xC].a;
    bool pickCd = muxMsb ? sel >= 0.5f : ((int)(sel * 255.0f + 0.5f) & 1) != 0;
    for (int i = 0; i < 3; ++i) {
        ab[i] = abDot ? abd : A[i] * B[i];
        cd[i] = cdDot ? cdd : C[i] * D[i];
        sum[i] = mux ? (pickCd ? cd[i] : ab[i]) : ab[i] + cd[i];
    }
    uint32_t opC = (ocwC >> 15) & 7;
    // Alpha portion.
    float a1[1], b1[1], c1[1], d1[1];
    input(R, icwA >> 24, false, a1);
    input(R, (icwA >> 16) & 0xFF, false, b1);
    input(R, (icwA >> 8) & 0xFF, false, c1);
    input(R, icwA & 0xFF, false, d1);
    float abA = a1[0] * b1[0], cdA = c1[0] * d1[0];
    bool muxA = (ocwA >> 14) & 1;
    float sumA = muxA ? (pickCd ? cdA : abA) : abA + cdA;
    uint32_t opA = (ocwA >> 15) & 7;

    // Write results (all inputs were read first).
    uint32_t dC[3] = {(ocwC >> 4) & 0xF, ocwC & 0xF, (ocwC >> 8) & 0xF};
    float* vC[3] = {ab, cd, sum};
    for (int k = 0; k < 3; ++k) {
        if (!dC[k]) continue;
        Vec4& d = R.r[dC[k]];
        d.r = clampS(outOp(vC[k][0], opC));
        d.g = clampS(outOp(vC[k][1], opC));
        d.b = clampS(outOp(vC[k][2], opC));
    }
    if (ocwC & (1u << 19)) problem("blue-to-alpha not simulated", ocwC);
    uint32_t dA[3] = {(ocwA >> 4) & 0xF, ocwA & 0xF, (ocwA >> 8) & 0xF};
    float vA[3] = {abA, cdA, sumA};
    for (int k = 0; k < 3; ++k)
        if (dA[k]) R.r[dA[k]].a = clampS(outOp(vA[k], opA));
}

// One input of the final combiner (unsigned, optionally inverted).
void finalInput(const CombRegs& R, uint32_t ch, bool rgb, float out[3]) {
    uint32_t src = ch & 0xF, alpha = (ch >> 4) & 1, inv = (ch >> 5) & 1;
    Vec4 v;
    if (src == 0xE) {  // spare0 + specular
        v.r = R.r[0xC].r + R.r[5].r; v.g = R.r[0xC].g + R.r[5].g; v.b = R.r[0xC].b + R.r[5].b; v.a = R.r[0xC].a;
    } else {
        v = R.r[src];
    }
    if (rgb) {
        out[0] = alpha ? v.a : v.r; out[1] = alpha ? v.a : v.g; out[2] = alpha ? v.a : v.b;
    } else {
        out[0] = alpha ? v.a : v.b;
    }
    int n = rgb ? 3 : 1;
    for (int i = 0; i < n; ++i) {
        out[i] = clamp01(out[i]);
        if (inv) out[i] = 1 - out[i];
    }
}

Vec4 finalCombiner(CombRegs& R) {
    uint32_t cw0 = reg(NV097_SET_COMBINER_SPECULAR_FOG_CW0), cw1 = reg(NV097_SET_COMBINER_SPECULAR_FOG_CW1);
    // E*F product, then the inputs.
    float E[3], F[3];
    finalInput(R, cw1 >> 24, true, E);
    finalInput(R, (cw1 >> 16) & 0xFF, true, F);
    R.r[0xF].r = E[0] * F[0]; R.r[0xF].g = E[1] * F[1]; R.r[0xF].b = E[2] * F[2];
    float A[3], B[3], C[3], D[3], G[1];
    finalInput(R, cw0 >> 24, true, A);
    finalInput(R, (cw0 >> 16) & 0xFF, true, B);
    finalInput(R, (cw0 >> 8) & 0xFF, true, C);
    finalInput(R, cw0 & 0xFF, true, D);
    finalInput(R, (cw1 >> 8) & 0xFF, false, G);
    Vec4 o;
    o.r = clamp01(A[0] * B[0] + (1 - A[0]) * C[0] + D[0]);
    o.g = clamp01(A[1] * B[1] + (1 - A[1]) * C[1] + D[1]);
    o.b = clamp01(A[2] * B[2] + (1 - A[2]) * C[2] + D[2]);
    o.a = clamp01(G[0]);
    return o;
}

Vec4 shade(const Vec4& diffuse, float u, float v, float u1, float v1) {
    CombRegs R;
    memset(&R, 0, sizeof R);
    R.r[4] = diffuse;
    uint32_t program = reg(NV097_SET_SHADER_STAGE_PROGRAM);
    if ((program & 0x1F) == NV097_SET_SHADER_STAGE_PROGRAM_STAGE0_2D_PROJECTIVE) R.r[8] = sampleTex(0, u, v);
    else if (program & 0x1F) problem("texture shader program not simulated", program);
    uint32_t p1 = (program >> 5) & 0x1F;
    if (p1 == NV097_SET_SHADER_STAGE_PROGRAM_STAGE1_2D_PROJECTIVE) R.r[9] = sampleTex(1, u1, v1);
    else if (p1) problem("texture shader program not simulated", program);
    if (program & ~0x3FFu) problem("texture stages 2-3 not simulated", program);
    R.r[0xC].a = R.r[8].a;  // spare0.a starts as texture 0's alpha
    uint32_t count = reg(NV097_SET_COMBINER_CONTROL) & 0xFF;
    if (count < 1 || count > 8) { problem("combiner count not 1-8", count); count = 1; }
    for (uint32_t s = 0; s < count; ++s) generalStage(R, (int)s);
    return finalCombiner(R);
}

// ------------------------------------------------------------- blending
float factor(uint32_t f, const Vec4& s, const Vec4& d, int comp) {
    float sc = comp == 0 ? s.r : comp == 1 ? s.g : comp == 2 ? s.b : s.a;
    float dc = comp == 0 ? d.r : comp == 1 ? d.g : comp == 2 ? d.b : d.a;
    switch (f) {
    case 0x0000: return 0;
    case 0x0001: return 1;
    case 0x0300: return sc;
    case 0x0301: return 1 - sc;
    case 0x0302: return s.a;
    case 0x0303: return 1 - s.a;
    case 0x0304: return d.a;
    case 0x0305: return 1 - d.a;
    case 0x0306: return dc;
    case 0x0307: return 1 - dc;
    default: problem("blend factor not simulated", f); return 1;
    }
}

void writePixel(int x, int y, const Vec4& src) {
    uint8_t* p = g_ram + g_surf + (size_t)y * kPitch + (size_t)x * 4;
    Vec4 dst = {p[2] / 255.0f, p[1] / 255.0f, p[0] / 255.0f, p[3] / 255.0f};
    Vec4 out = src;
    if (reg(NV097_SET_BLEND_ENABLE)) {
        uint32_t sf = reg(NV097_SET_BLEND_FUNC_SFACTOR), df = reg(NV097_SET_BLEND_FUNC_DFACTOR);
        uint32_t eq = reg(NV097_SET_BLEND_EQUATION);
        float o[4];
        for (int c = 0; c < 4; ++c) {
            float sc = c == 0 ? src.r : c == 1 ? src.g : c == 2 ? src.b : src.a;
            float dc = c == 0 ? dst.r : c == 1 ? dst.g : c == 2 ? dst.b : dst.a;
            float a = sc * factor(sf, src, dst, c), b = dc * factor(df, src, dst, c);
            switch (eq) {
            case NV097_SET_BLEND_EQUATION_V_FUNC_ADD: o[c] = a + b; break;
            case NV097_SET_BLEND_EQUATION_V_FUNC_SUBTRACT: o[c] = a - b; break;
            case NV097_SET_BLEND_EQUATION_V_FUNC_REVERSE_SUBTRACT: o[c] = b - a; break;
            case NV097_SET_BLEND_EQUATION_V_MIN: o[c] = sc < dc ? sc : dc; break;
            case NV097_SET_BLEND_EQUATION_V_MAX: o[c] = sc > dc ? sc : dc; break;
            default: problem("blend equation not simulated", eq); o[c] = a + b; break;
            }
        }
        out.r = o[0]; out.g = o[1]; out.b = o[2]; out.a = o[3];
    }
    uint32_t mask = reg(NV097_SET_COLOR_MASK);
    if (mask & NV097_SET_COLOR_MASK_BLUE_WRITE_ENABLE) p[0] = (uint8_t)(clamp01(out.b) * 255.0f + 0.5f);
    if (mask & NV097_SET_COLOR_MASK_GREEN_WRITE_ENABLE) p[1] = (uint8_t)(clamp01(out.g) * 255.0f + 0.5f);
    if (mask & NV097_SET_COLOR_MASK_RED_WRITE_ENABLE) p[2] = (uint8_t)(clamp01(out.r) * 255.0f + 0.5f);
    if (mask & NV097_SET_COLOR_MASK_ALPHA_WRITE_ENABLE) p[3] = (uint8_t)(clamp01(out.a) * 255.0f + 0.5f);
}

bool insideClip(int x, int y) {
    if (reg(NV097_SET_WINDOW_CLIP_TYPE) != 0) problem("exclusive window clip not simulated");
    for (int i = 0; i < 8; ++i) {
        uint32_t hz = reg(NV097_SET_WINDOW_CLIP_HORIZONTAL + i * 4), vt = reg(NV097_SET_WINDOW_CLIP_VERTICAL + i * 4);
        int x0 = hz & 0xFFF, x1 = (hz >> 16) & 0xFFF, y0 = vt & 0xFFF, y1 = (vt >> 16) & 0xFFF;
        if (x >= x0 && x <= x1 && y >= y0 && y <= y1) return true;
    }
    return false;
}

// ----------------------------------------------------------- rasteriser
struct SimVertex {
    float x, y;
    Vec4 col;
    float u, v, u1, v1;
};

void checkDrawState() {
    if (g_program.size() < sizeof(kExpectedProgram) / 4 ||
        memcmp(&g_program[0], kExpectedProgram, sizeof kExpectedProgram) != 0)
        problem("vertex program is not the expected passthrough");
    uint32_t mode = reg(NV097_SET_TRANSFORM_EXECUTION_MODE);
    if ((mode & 3) != NV097_SET_TRANSFORM_EXECUTION_MODE_MODE_PROGRAM) problem("not in vertex program mode", mode);
    if (reg(NV097_SET_TRANSFORM_PROGRAM_START) != 0) problem("vertex program start not 0");
    if (reg(NV097_SET_DEPTH_TEST_ENABLE)) problem("depth test left on (draws would be lost)");
    if (reg(NV097_SET_STENCIL_TEST_ENABLE)) problem("stencil test left on");
    if (reg(NV097_SET_CULL_FACE_ENABLE)) problem("face culling left on (half the quads would vanish)");
    if (!g_surf) problem("drawing with no surface");
}

void triangle(const SimVertex& a, const SimVertex& b, const SimVertex& c) {
    // Screen positions are kept to 1/16 pixel, as on the NV2A.
    float ax = truncf(a.x * 16) / 16, ay = truncf(a.y * 16) / 16;
    float bx = truncf(b.x * 16) / 16, by = truncf(b.y * 16) / 16;
    float cx = truncf(c.x * 16) / 16, cy = truncf(c.y * 16) / 16;
    float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (area == 0) return;
    int minx = (int)floorf(fminf(ax, fminf(bx, cx))), maxx = (int)ceilf(fmaxf(ax, fmaxf(bx, cx)));
    int miny = (int)floorf(fminf(ay, fminf(by, cy))), maxy = (int)ceilf(fmaxf(ay, fmaxf(by, cy)));
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > kW) maxx = kW;
    if (maxy > kH) maxy = kH;
    float inv = 1.0f / area;
    for (int y = miny; y < maxy; ++y)
        for (int x = minx; x < maxx; ++x) {
            float px = x + 0.5f, py = y + 0.5f;
            float w0 = ((cx - bx) * (py - by) - (cy - by) * (px - bx)) * inv;
            float w1 = ((ax - cx) * (py - cy) - (ay - cy) * (px - cx)) * inv;
            float w2 = 1 - w0 - w1;
            // Pixel centres exactly on an edge go to one side only.
            if (w0 < 0 || w1 < 0 || w2 < 0) continue;
            if ((w0 == 0 && !(w1 > 0)) || (w1 == 0 && !(w2 > 0))) continue;
            if (!insideClip(x, y)) continue;
            Vec4 col = {a.col.r * w0 + b.col.r * w1 + c.col.r * w2, a.col.g * w0 + b.col.g * w1 + c.col.g * w2,
                        a.col.b * w0 + b.col.b * w1 + c.col.b * w2, a.col.a * w0 + b.col.a * w1 + c.col.a * w2};
            col.r = clamp01(col.r); col.g = clamp01(col.g); col.b = clamp01(col.b); col.a = clamp01(col.a);
            float u = a.u * w0 + b.u * w1 + c.u * w2, v = a.v * w0 + b.v * w1 + c.v * w2;
            float u1 = a.u1 * w0 + b.u1 * w1 + c.u1 * w2, v1 = a.v1 * w0 + b.v1 * w1 + c.v1 * w2;
            writePixel(x, y, shade(col, u, v, u1, v1));
        }
}

void drawInline() {
    checkDrawState();
    // Attribute sizes (float components) in slot order.
    int size[16], total = 0;
    for (int i = 0; i < 16; ++i) {
        uint32_t f = reg(NV097_SET_VERTEX_DATA_ARRAY_FORMAT + i * 4);
        size[i] = (f >> 4) & 0xF;
        if (size[i] && (f & 0xF) != NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F) problem("vertex attribute not float", f);
        total += size[i];
    }
    if (!total) { problem("inline array with no attributes"); return; }
    if (g_inline.size() % total) problem("inline array is not a whole number of vertices", (uint32_t)g_inline.size());
    if (size[0] < 2) problem("no position attribute");
    size_t n = g_inline.size() / total;
    if (n % 3) problem("triangle list vertex count not a multiple of 3", (uint32_t)n);
    std::vector<SimVertex> vs(n);
    for (size_t k = 0; k < n; ++k) {
        const float* f = &g_inline[k * total];
        SimVertex v;
        memset(&v, 0, sizeof v);
        v.col.r = v.col.g = v.col.b = v.col.a = 1;
        for (int i = 0; i < 16; ++i) {
            if (!size[i]) continue;
            if (i == 0) { v.x = f[0]; v.y = f[1]; }
            else if (i == 3) { v.col.r = f[0]; v.col.g = size[i] > 1 ? f[1] : 0; v.col.b = size[i] > 2 ? f[2] : 0; v.col.a = size[i] > 3 ? f[3] : 1; }
            else if (i == 9) { v.u = f[0]; v.v = size[i] > 1 ? f[1] : 0; }
            else if (i == 10) { v.u1 = f[0]; v.v1 = size[i] > 1 ? f[1] : 0; }
            else problem("vertex attribute slot not used by the passthrough program", i);
            f += size[i];
        }
        vs[k] = v;
    }
    for (size_t k = 0; k + 2 < n; k += 3) triangle(vs[k], vs[k + 1], vs[k + 2]);
}

void clearSurface() {
    uint32_t flags = reg(NV097_CLEAR_SURFACE);
    if (flags & ~NV097_CLEAR_SURFACE_COLOR) problem("depth/stencil clear (no depth buffer simulated)", flags);
    if (!(flags & NV097_CLEAR_SURFACE_COLOR)) return;
    uint32_t hz = reg(NV097_SET_CLEAR_RECT_HORIZONTAL), vt = reg(NV097_SET_CLEAR_RECT_VERTICAL);
    int x0 = hz & 0xFFFF, x1 = (hz >> 16) & 0xFFFF, y0 = vt & 0xFFFF, y1 = (vt >> 16) & 0xFFFF;
    if (x1 >= kW) x1 = kW - 1;
    if (y1 >= kH) y1 = kH - 1;
    uint32_t v = reg(NV097_SET_COLOR_CLEAR_VALUE);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            uint8_t* p = g_ram + g_surf + (size_t)y * kPitch + (size_t)x * 4;
            p[0] = v & 255; p[1] = (v >> 8) & 255; p[2] = (v >> 16) & 255; p[3] = v >> 24;
        }
}

// Methods the renderer may use; anything else is reported.
bool known(uint32_t m) {
    static const uint32_t list[] = {
        NV097_SET_TRANSFORM_EXECUTION_MODE, NV097_SET_TRANSFORM_PROGRAM_CXT_WRITE_EN,
        NV097_SET_TRANSFORM_PROGRAM_START, NV097_SET_TRANSFORM_PROGRAM_LOAD, NV097_SET_LIGHTING_ENABLE,
        NV097_SET_SPECULAR_ENABLE, NV097_SET_FOG_ENABLE, NV097_SET_ALPHA_TEST_ENABLE, NV097_SET_ZMIN_MAX_CONTROL,
        NV097_SET_WINDOW_CLIP_TYPE, NV097_SET_COLOR_MASK, NV097_SET_BLEND_ENABLE, NV097_SET_BLEND_EQUATION,
        NV097_SET_BLEND_FUNC_SFACTOR, NV097_SET_BLEND_FUNC_DFACTOR, NV097_SET_DEPTH_TEST_ENABLE,
        NV097_SET_STENCIL_TEST_ENABLE, NV097_SET_DEPTH_MASK, NV097_SET_CULL_FACE_ENABLE,
        NV097_SET_SHADER_STAGE_PROGRAM, NV097_SET_COMBINER_CONTROL, NV097_SET_COMBINER_SPECULAR_FOG_CW0,
        NV097_SET_COMBINER_SPECULAR_FOG_CW1, NV097_SET_CLEAR_RECT_HORIZONTAL, NV097_SET_CLEAR_RECT_VERTICAL,
        NV097_SET_COLOR_CLEAR_VALUE, NV097_CLEAR_SURFACE, NV097_SET_BEGIN_END, NV097_INLINE_ARRAY,
        NV097_NO_OPERATION, NV097_WAIT_FOR_IDLE,
    };
    for (size_t i = 0; i < sizeof list / sizeof list[0]; ++i)
        if (list[i] == m) return true;
    if (m >= NV097_SET_TRANSFORM_PROGRAM && m < NV097_SET_TRANSFORM_PROGRAM + 32 * 4) return true;
    if (m >= NV097_SET_VERTEX_DATA_ARRAY_FORMAT && m < NV097_SET_VERTEX_DATA_ARRAY_FORMAT + 16 * 4) return true;
    if (m >= NV097_SET_WINDOW_CLIP_HORIZONTAL && m < NV097_SET_WINDOW_CLIP_HORIZONTAL + 8 * 4) return true;
    if (m >= NV097_SET_WINDOW_CLIP_VERTICAL && m < NV097_SET_WINDOW_CLIP_VERTICAL + 8 * 4) return true;
    if (m >= NV097_SET_COMBINER_COLOR_ICW && m < NV097_SET_COMBINER_COLOR_ICW + 8 * 4) return true;
    if (m >= NV097_SET_COMBINER_ALPHA_ICW && m < NV097_SET_COMBINER_ALPHA_ICW + 8 * 4) return true;
    if (m >= NV097_SET_COMBINER_COLOR_OCW && m < NV097_SET_COMBINER_COLOR_OCW + 8 * 4) return true;
    if (m >= NV097_SET_COMBINER_ALPHA_OCW && m < NV097_SET_COMBINER_ALPHA_OCW + 8 * 4) return true;
    if (m >= NV097_SET_COMBINER_FACTOR0 && m < NV097_SET_COMBINER_FACTOR0 + 8 * 4) return true;
    if (m >= NV097_SET_COMBINER_FACTOR1 && m < NV097_SET_COMBINER_FACTOR1 + 8 * 4) return true;
    if (m >= NV097_SET_TEXTURE_OFFSET && m < NV097_SET_TEXTURE_OFFSET + 4 * 64) return true;  // 4 stages
    return false;
}

void method(uint32_t m, uint32_t v) {
    if (!known(m)) {
        char what[64];
        snprintf(what, sizeof what, "method 0x%04x not simulated", m);
        problem(what, v);
    }
    if (m >= NV097_SET_TRANSFORM_PROGRAM && m < NV097_SET_TRANSFORM_PROGRAM + 32 * 4) {
        // Each write stores the next dword of the program at the load cursor.
        size_t at = g_programLoad * 4 + (m - NV097_SET_TRANSFORM_PROGRAM) / 4;
        if (g_program.size() <= at) g_program.resize(at + 1);
        g_program[at] = v;
        return;
    }
    if (m == NV097_INLINE_ARRAY) {
        if (!g_inBegin) problem("inline array outside BEGIN/END");
        float f;
        memcpy(&f, &v, 4);
        g_inline.push_back(f);
        return;
    }
    g_regs[m / 4] = v;
    switch (m) {
    case NV097_SET_TRANSFORM_PROGRAM_LOAD:
        g_programLoad = v;
        break;
    case NV097_SET_BEGIN_END:
        if (v == NV097_SET_BEGIN_END_OP_END) {
            if (!g_inBegin) problem("END without BEGIN");
            drawInline();
            g_inline.clear();
            g_inBegin = false;
        } else {
            if (g_inBegin) problem("BEGIN inside BEGIN");
            if (v != NV097_SET_BEGIN_END_OP_TRIANGLES) problem("primitive not simulated", v);
            g_inBegin = true;
            g_inline.clear();
        }
        break;
    case NV097_CLEAR_SURFACE:
        clearSurface();
        break;
    default:
        break;
    }
}

void runBlock(uint32_t from, uint32_t to) {
    uint32_t i = from;
    while (i < to) {
        uint32_t h = g_pb[i++];
        if (h & 3) { problem("push buffer jump/call inside a block", h); return; }
        uint32_t count = (h >> 18) & 0x7FF, sub = (h >> 13) & 7, m = h & 0x1FFC;
        bool nonInc = (h & 0x40000000u) != 0;
        if (h & 0xA0000000u) problem("unknown bits in method header", h);
        if (sub != 0) problem("method on a subchannel other than 3D", h);
        if (count == 0) problem("method with no data", h);
        if (i + count > to) { problem("method data runs past the block end", h); return; }
        for (uint32_t k = 0; k < count; ++k) method(nonInc ? m : m + 4 * k, g_pb[i++]);
    }
}

uint32_t ramOffset(const void* p) {
    if (!p) return 0;
    return (uint32_t)((const uint8_t*)p - g_ram);
}

void writeShot(const std::string& path, uint32_t buffer) {
    std::vector<uint8_t> rgb((size_t)kW * kH * 3);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const uint8_t* p = g_ram + buffer + (size_t)y * kPitch + (size_t)x * 4;
            uint8_t* o = &rgb[((size_t)y * kW + x) * 3];
            o[0] = p[2]; o[1] = p[1]; o[2] = p[0];
        }
    stbi_write_png(path.c_str(), kW, kH, 3, &rgb[0], kW * 3);
}

}  // namespace

// ------------------------------------------------------------------- pbkit
void pb_extra_buffers(int n) { g_extraCount = n; }
void pb_size(DWORD size) {
    if (size < 65536 || (size & (size - 1))) problem("pb_size not a power of two >= 64 KB", size);
    g_pbSize = size;
}

int pb_init(void) {
    initRam();
    for (int i = 0; i < 3; ++i) g_fb[i] = ramAlloc(kPitch * kH);
    for (int i = 0; i < g_extraCount && i < 4; ++i) g_extra[i] = ramAlloc(kPitch * kH);
    g_pb.assign(g_pbSize / 4 + 1024, 0);
    g_put = 0;
    g_inited = true;
    const char* dir = getenv("B360_NV2A_SHOTS");
    if (dir && *dir) g_shotDir = dir;
    const char* every = getenv("B360_NV2A_SHOT_EVERY");
    if (every && atoi(every) > 0) g_shotEvery = atoi(every);
    // pbkit's start state: depth and stencil tests on.
    g_regs[NV097_SET_DEPTH_TEST_ENABLE / 4] = 1;
    g_regs[NV097_SET_STENCIL_TEST_ENABLE / 4] = 1;
    g_regs[NV097_SET_COLOR_MASK / 4] = 0x01010101;
    fprintf(stderr, "[nv2asim] software NV2A: %dx%d, %u KB push buffer, %d extra buffers\n", kW, kH,
            g_pbSize / 1024, g_extraCount);
    return 0;
}

void pb_kill(void) {}
DWORD pb_back_buffer_width(void) { return kW; }
DWORD pb_back_buffer_height(void) { return kH; }
DWORD pb_back_buffer_pitch(void) { return kPitch; }
DWORD* pb_back_buffer(void) { return (DWORD*)(g_ram + g_fb[g_back]); }
DWORD* pb_extra_buffer(int n) {
    if (n < 0 || n >= g_extraCount) { problem("extra buffer index out of range", n); return NULL; }
    return (DWORD*)(g_ram + g_extra[n]);
}
void pb_show_front_screen(void) {}

void pb_reset(void) {
    if (g_open) problem("pb_reset inside a begin/end block");
    g_put = 0;
}

void pb_target_back_buffer(void) {
    if (g_open) problem("target switch inside a begin/end block");
    g_surf = g_fb[g_back];
    g_regs[NV097_SET_DEPTH_TEST_ENABLE / 4] = 1;  // as set_draw_buffer() leaves it
    g_regs[NV097_SET_STENCIL_TEST_ENABLE / 4] = 1;
}

void pb_target_extra_buffer(int n) {
    if (n < 0 || n >= g_extraCount) { problem("extra buffer index out of range", n); return; }
    g_surf = g_extra[n];
    g_regs[NV097_SET_DEPTH_TEST_ENABLE / 4] = 1;
    g_regs[NV097_SET_STENCIL_TEST_ENABLE / 4] = 1;
}

uint32_t* pb_begin(void) {
    if (!g_inited) problem("pb_begin before pb_init");
    if (g_open) problem("pb_begin without pb_end");
    g_open = true;
    g_begin = g_put;
    if (g_put >= g_pbSize / 4) problem("push buffer overflow (frame wrote more than pb_size)", g_put);
    return &g_pb[g_put < g_pb.size() ? g_put : 0];
}

void pb_end(uint32_t* p) {
    if (!g_open) problem("pb_end without pb_begin");
    g_open = false;
    uint32_t end = (uint32_t)(p - &g_pb[0]);
    if (end < g_begin || end > g_pb.size()) { problem("pb_end pointer outside the push buffer", end); return; }
    if (end > g_pbSize / 4) problem("push buffer overflow (frame wrote more than pb_size)", end);
    runBlock(g_begin, end);
    g_put = end;
}

uint32_t* pb_push1(uint32_t* p, DWORD command, DWORD param1) {
    p[0] = (1u << 18) | command;
    p[1] = param1;
    return p + 2;
}

uint32_t* pb_push2(uint32_t* p, DWORD command, DWORD param1, DWORD param2) {
    p[0] = (2u << 18) | command;
    p[1] = param1;
    p[2] = param2;
    return p + 3;
}

int pb_finished(void) {
    if (g_open) problem("pb_finished inside a begin/end block");
    if (g_inBegin) problem("frame ended inside BEGIN/END");
    g_front = g_back;
    g_back = g_back == 1 ? 2 : 1;
    ++g_frame;
    if (!g_shotDir.empty() && g_frame % g_shotEvery == 0) {
        char name[64];
        snprintf(name, sizeof name, "/frame_%05d.png", g_frame);
        writeShot(g_shotDir + name, g_fb[g_front]);
    }
    pb_target_back_buffer();
    return 0;
}

int pb_busy(void) { return 0; }

namespace nv2asim {
void* alloc(size_t bytes) {
    uint32_t off = ramAlloc((uint32_t)bytes);
    return off ? g_ram + off : NULL;
}
void release(void* p) {
    if (p) ramFree(ramOffset(p));
}
uint32_t address(const void* p) { return ramOffset(p); }
int errorCount() { return g_errors; }
bool screenshot(const char* path) {
    if (!g_inited) return false;
    writeShot(path, g_fb[g_front]);
    return true;
}
}  // namespace nv2asim

// The renderer's hardware hooks, on the simulator.
namespace gfx {
namespace nv2ahw {
void* alloc(size_t bytes) { return nv2asim::alloc(bytes); }
void release(void* p) { nv2asim::release(p); }
uint32_t gpuAddress(const void* p) { return nv2asim::address(p); }
void takeScreen() {}
}  // namespace nv2ahw
}  // namespace gfx
