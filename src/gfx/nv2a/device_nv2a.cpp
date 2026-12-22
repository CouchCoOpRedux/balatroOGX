// NV2A renderer for the original Xbox.
//
// Draws love.graphics' triangle lists (device.h) through nxdk's pbkit:
//
//  - Vertices go straight into the push buffer as inline arrays: position
//    (pixels), colour, texture coordinates (in texels: linear textures use
//    unnormalised coordinates). A four-instruction vertex program passes them
//    through; with a two-component position the GPU fills in z = 0 and w = 1,
//    so the position is already the screen position.
//  - Textures are linear (not swizzled) A8B8G8R8, which is the RGBA byte order
//    love.graphics hands over, so uploads are plain row copies.
//  - Register-combiner setups (Comb below) do the per-pixel arithmetic: for
//    ordinary drawing texture x vertex colour x C0.
//  - Canvases are pbkit's extra frame buffers (Balatro draws into one
//    screen-sized canvas, G.CANVAS). They are sampled as X8R8G8B8, i.e. opaque:
//    the NV2A has one blend function for colour and alpha, so a canvas's alpha
//    channel doesn't come out as LÖVE's would, and Balatro's canvas is opaque.
//
// Balatro's GLSL shaders are drawn by stand-ins (shaderKind(), docs/OGX.md):
// what a combiner can do it does per pixel; the rest is worked out on the CPU
// (nv2a_effects.h) for a few thousand points a frame and handed over as small
// textures, colour ramps and mesh coordinates. The swirling background and
// the score flames come from files made on first start (ogx_prep.cpp),
// streamed from disk by a reader thread.
#include "../device.h"
#include "nv2a_hw.h"
#include "nv2a_effects.h"
#include "nv2a_fastmath.h"
#include "../shader_translate.h"
#include "../../platform/platform.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <map>

namespace gfx {
namespace {

// MOV o[HPOS], v[0]; MOV o[COL0], v[3]; MOV o[TEX0], v[9]; MOV o[TEX1], v[10]
// (cgc -profile vp20 + nxdk's vp20compiler; source in docs/OGX.md).
const uint32_t kVertexProgram[] = {
    0x00000000, 0x0020001b, 0x0836106c, 0x2070f800,
    0x00000000, 0x0020061b, 0x0836106c, 0x2070f818,
    0x00000000, 0x0020121b, 0x0836106c, 0x2070f848,
    0x00000000, 0x0020141b, 0x0836106c, 0x2070f851,
};

// Vertex attribute slots (NV2A order) and the inline vertex layouts: without
// and with a second texture coordinate.
const int kAttrPosition = 0;
const int kAttrDiffuse = 3;
const int kAttrTex0 = 9;
const int kAttrTex1 = 10;
const int kDwordsPerVertex = 8;   // x y | r g b a | u v
const int kDwordsPerVertex2 = 10;  // ... | u1 v1

// Sizes of the textures made on the CPU.
const int kFieldSize = 212;  // ogx/bgfield2.bin's frames
const u32 kFlameSize = 60;   // ogx/flame.bin's frames
const int kPatternW = 24, kPatternH = 32;  // edition patterns (a card's shape)
const int kLoopFrames = 32;                // frames in each edition's loop

// Register combiner inputs (NV2A encoding): source, | kAlpha for its alpha,
// | a mapping.
const uint32_t kSrcZero = 0x0, kSrcC0 = 0x1, kSrcC1 = 0x2, kSrcDiffuse = 0x4, kSrcTex0 = 0x8, kSrcTex1 = 0x9,
               kSrcSpare0 = 0xC, kSrcSpare1 = 0xD;
const uint32_t kAlpha = 0x10;
const uint32_t kInvert = 1u << 5;  // unsigned invert: 1 - x
const uint32_t kExpand = 2u << 5;  // expand normal: 2x - 1
const uint32_t kOne = kSrcZero | kInvert;
// Output words: A*B, C*D and their sum to spare0, A.B as a dot product,
// shifted left one bit (x2).
const uint32_t kAbToSpare0 = 0xC0, kAbToSpare1 = 0xD0, kCdToSpare1 = 0xD, kSumToSpare0 = 0xC00, kDotAb = 1u << 13,
               kDotCd = 1u << 12, kTimes2 = 2u << 15, kTimes4 = 4u << 15;

inline uint32_t ins(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return (a << 24) | (b << 16) | (c << 8) | d; }

// One register-combiner setup: up to three general stages, then the final
// combiner writing spare0.
struct Comb {
    uint32_t stages;
    uint32_t colorIn[6], colorOut[6], alphaIn[6], alphaOut[6];
    // Constants for each stage (0xAARRGGBB); stages == 0 here: one C0 and C1
    // for all stages, set per draw.
    uint32_t factorStages;
    uint32_t factor0[6], factor1[6];
};

enum CombId { COMB_MODULATE, COMB_LERP, COMB_AFFINE, COMB_INVERT, COMB_LUMA, COMB_ADD_PATTERN, COMB_TINT, COMB_COUNT };

// texture x vertex colour x C0
const Comb kModulate = {2,
                        {ins(kSrcTex0, kSrcDiffuse, 0, 0), ins(kSrcSpare0, kSrcC0, 0, 0)},
                        {kAbToSpare0, kAbToSpare0},
                        {ins(kSrcTex0 | kAlpha, kSrcDiffuse | kAlpha, 0, 0), ins(kSrcSpare0 | kAlpha, kSrcC0 | kAlpha, 0, 0)},
                        {kAbToSpare0, kAbToSpare0}};
// (texture 0 x (1 - C0.a) + texture 1 x C0.a) x vertex colour: two frames of
// the background, crossfaded
const Comb kLerp = {2,
                    {ins(kSrcTex0, kSrcC0 | kAlpha | kInvert, kSrcTex1, kSrcC0 | kAlpha), ins(kSrcSpare0, kSrcDiffuse, 0, 0)},
                    {kSumToSpare0, kAbToSpare0},
                    {ins(kSrcDiffuse | kAlpha, kOne, 0, 0), ins(kSrcSpare0 | kAlpha, kOne, 0, 0)},
                    {kAbToSpare0, kAbToSpare0}};
// (texture x C0 + expand(C1)) x 2 x vertex colour: the CRT pass's tone curve
// (C0 holds half the scale, C1 half the bias) and dark edge
const Comb kAffine = {2,
                      {ins(kSrcTex0, kSrcC0, kOne, kSrcC1 | kExpand), ins(kSrcSpare0, kSrcDiffuse, 0, 0)},
                      {kSumToSpare0 | kTimes2, kAbToSpare0},
                      {ins(kSrcDiffuse | kAlpha, kOne, 0, 0), ins(kSrcSpare0 | kAlpha, kOne, 0, 0)},
                      {kAbToSpare0, kAbToSpare0}};
// Negative: negative.fs turns the lightness over (L -> 1 - L) and reflects
// the hue (h -> 0.2 - h), then adds 0.8 x (79, 99, 103) / 255. As colours
// that is M x (1 - c) + that grey, M being a reflection about the grey axis
// (within 0.05 of the shader for saturated colours, exact for greys). M's
// rows go in as dot products with expanded constants, then are put back
// together channel by channel.
#define NEG_ROW(a, b, c) (0xFF000000u | ((uint32_t)(((a) + 1) * 127.5f + 0.5f) << 16) | \
                          ((uint32_t)(((b) + 1) * 127.5f + 0.5f) << 8) | (uint32_t)(((c) + 1) * 127.5f + 0.5f))
const Comb kInvertComb = {
    6,
    {ins(kSrcTex0 | kInvert, kSrcC0 | kExpand, kSrcTex0 | kInvert, kSrcC1 | kExpand),
     ins(kSrcSpare0, kSrcC0, kSrcSpare1, kSrcC1), ins(kSrcTex0 | kInvert, kSrcC0 | kExpand, 0, 0),
     ins(kSrcSpare0, kOne, kSrcSpare1, kSrcC0), ins(kSrcSpare0, kOne, kSrcC0, kOne), ins(kSrcSpare0, kSrcDiffuse, 0, 0)},
    {kAbToSpare0 | kCdToSpare1 | kDotAb | kDotCd, kSumToSpare0, kAbToSpare1 | kDotAb, kSumToSpare0, kSumToSpare0,
     kAbToSpare0},
    {ins(kSrcTex0 | kAlpha, kSrcDiffuse | kAlpha, 0, 0), ins(kSrcSpare0 | kAlpha, kOne, 0, 0),
     ins(kSrcSpare0 | kAlpha, kOne, 0, 0), ins(kSrcSpare0 | kAlpha, kOne, 0, 0), ins(kSrcSpare0 | kAlpha, kOne, 0, 0),
     ins(kSrcSpare0 | kAlpha, kOne, 0, 0)},
    {kAbToSpare0, kAbToSpare0, kAbToSpare0, kAbToSpare0, kAbToSpare0, kAbToSpare0},
    6,
    {NEG_ROW(0.1273f, -0.1128f, 0.9854f), 0xFFFF0000u, NEG_ROW(0.9854f, 0.1273f, -0.1128f), 0xFF0000FFu,
     0xFF3F4F52u /* 0.8 x (79, 99, 103) */, 0},
    {NEG_ROW(-0.1128f, 0.9854f, 0.1273f), 0xFF00FF00u, 0, 0, 0, 0}};
#undef NEG_ROW
// Polychrome: L = texture . C0 (lightness), then (L + 4L(1 - L) x
// expand(texture 1)) x vertex colour (4L(1 - L) standing in for HSL's
// 1 - |2L - 1|)
const Comb kLuma = {4,
                    {ins(kSrcTex0, kSrcC0, 0, 0), ins(kSrcSpare0, kSrcSpare0 | kInvert, 0, 0),
                     ins(kSrcSpare1, kSrcTex1 | kExpand, kSrcSpare0, kOne), ins(kSrcSpare0, kSrcDiffuse, 0, 0)},
                    {kAbToSpare0 | kDotAb, kAbToSpare1 | kTimes4, kSumToSpare0, kAbToSpare0},
                    {ins(kSrcTex0 | kAlpha, kSrcDiffuse | kAlpha, 0, 0), ins(kSrcSpare0 | kAlpha, kOne, 0, 0),
                     ins(kSrcSpare0 | kAlpha, kOne, 0, 0), ins(kSrcSpare0 | kAlpha, kOne, 0, 0)},
                    {kAbToSpare0, kAbToSpare0, kAbToSpare0, kAbToSpare0}};
// (texture x C0 + expand(texture 1) x C1) x vertex colour, alpha texture x
// texture 1: an overlay from a pattern (Holographic, Foil, shine, debuff)
const Comb kAddPattern = {2,
                          {ins(kSrcTex0, kSrcC0, kSrcTex1 | kExpand, kSrcC1), ins(kSrcSpare0, kSrcDiffuse, 0, 0)},
                          {kSumToSpare0, kAbToSpare0},
                          {ins(kSrcTex0 | kAlpha, kSrcTex1 | kAlpha, 0, 0), ins(kSrcSpare0 | kAlpha, kSrcDiffuse | kAlpha, 0, 0)},
                          {kAbToSpare0, kAbToSpare0}};

// Debuff: (texture . C0) x texture 1 x 2 x vertex colour, alpha texture x
// texture 1 x vertex: the card's lightness in the pattern's colour.
const Comb kTint = {3,
                    {ins(kSrcTex0, kSrcC0, 0, 0), ins(kSrcSpare0, kSrcTex1, 0, 0), ins(kSrcSpare0, kSrcDiffuse, 0, 0)},
                    {kAbToSpare0 | kDotAb, kAbToSpare0 | kTimes2, kAbToSpare0},
                    {ins(kSrcTex0 | kAlpha, kSrcTex1 | kAlpha, 0, 0), ins(kSrcSpare0 | kAlpha, kSrcDiffuse | kAlpha, 0, 0),
                     ins(kSrcSpare0 | kAlpha, kOne, 0, 0)},
                    {kAbToSpare0, kAbToSpare0, kAbToSpare0}};

const Comb* const kCombs[COMB_COUNT] = {&kModulate, &kLerp, &kAffine, &kInvertComb, &kLuma, &kAddPattern, &kTint};

const uint32_t kExtraBuffers = 1;          // canvases: Balatro draws into one, G.CANVAS
const uint32_t kPushBufferSize = 1 << 20;  // power of two; a busy frame uses ~300 KB
// Reset to the push buffer's start mid-frame before it can overflow.
const uint32_t kPushBufferBudget = (kPushBufferSize / 4) - 32 * 1024;

uint32_t align(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

uint32_t packArgb(float r, float g, float b, float a) { return nv2afx::argb(r, g, b, a); }

inline uint32_t header(uint32_t method, uint32_t count) { return (count << 18) | method; }
inline uint32_t headerNonInc(uint32_t method, uint32_t count) { return 0x40000000u | (count << 18) | method; }

class NvTexture : public Texture {
public:
    u8* mem;          // GPU-visible pixels (NULL: out of memory, not drawn)
    uint32_t pitch;   // bytes per row
    uint32_t format;  // NV097_SET_TEXTURE_FORMAT_COLOR_*
    int extra;        // pbkit extra buffer index for canvases, else -1
    bool renderable;
    int bytes;        // per texel: 4, or 2 (A4R4G4B4)
    int log2Size;     // >0: swizzled, (1 << log2Size) square (the palettized field frames)
    uint32_t palette; // their palette's GPU address
    NvTexture() : mem(NULL), pitch(0), format(0), extra(-1), renderable(false), bytes(4), log2Size(0), palette(0) {}
};

class NvShader : public Shader {
public:
    enum Kind {
        UNKNOWN, PLAIN, DISSOLVE, BACKGROUND, SPLASH, FLASH, FLAME, CRT, NEGATIVE, POLYCHROME, HOLO, FOIL, SHINE,
        DEBUFF, PLAYED, HOLOGRAM, VORTEX, HIDDEN, KIND_COUNT
    };
    Kind kind;
    std::vector<std::vector<float> > values;  // per uniform
    NvShader() : kind(UNKNOWN) {}
    virtual void setUniform(int index, const float* v, int count) {
        if (index < 0) return;
        if ((size_t)index >= values.size()) values.resize(index + 1);
        values[index].assign(v, v + count);
    }
    virtual void setUniformTexture(int, Texture*) {}
    int find(const char* n) const {
        for (size_t i = 0; i < uniforms.size(); ++i)
            if (uniforms[i].name == n) return (int)i;
        return -1;
    }
    float get(const char* n, int comp, float def) const {
        int i = find(n);
        if (i < 0 || (size_t)i >= values.size() || (int)values[i].size() <= comp) return def;
        return values[i][comp];
    }
};

const char* const kKindNames[NvShader::KIND_COUNT] = {
    "?", "plain", "dissolve", "background swirl", "splash swirl", "white flash", "flame", "CRT", "negative",
    "polychrome", "holographic", "foil", "shine", "debuff", "played", "hologram", "vortex twist", "hidden"};

// How each of Balatro's shaders is drawn (docs/OGX.md has the details).
NvShader::Kind shaderKind(const NvShader* s) {
    const std::string& n = s->name;
    if (n == "background") return NvShader::BACKGROUND;
    if (n == "splash") return NvShader::SPLASH;
    if (n == "flash") return NvShader::FLASH;
    if (n == "flame") return NvShader::FLAME;
    // CRT.fs arrives as source (its bloom loop rewritten, hooks.lua), so
    // without a file name.
    if (n == "CRT" || s->find("crt_intensity") >= 0) return NvShader::CRT;
    if (n == "negative") return NvShader::NEGATIVE;
    if (n == "polychrome") return NvShader::POLYCHROME;
    if (n == "holo") return NvShader::HOLO;
    if (n == "foil") return NvShader::FOIL;
    if (n == "voucher" || n == "booster" || n == "negative_shine") return NvShader::SHINE;
    if (n == "debuff") return NvShader::DEBUFF;
    if (n == "played") return NvShader::PLAYED;
    if (n == "hologram") return NvShader::HOLOGRAM;
    if (n == "vortex" || s->find("vortex_amt") >= 0) return NvShader::VORTEX;
    // Cards share dissolve_mask(): shadows, burning away.
    if (s->find("shadow") >= 0) return NvShader::DISSOLVE;
    return NvShader::PLAIN;  // as without a shader
}

// ------------------------------------------------------------ file frames
// Fixed-size frames in a file after a header (the background's paint field,
// the flames' noise), read by a background thread into a few slots, so the
// renderer never waits on the disk: a frame that isn't there yet is NULL.
class FrameFile;
struct FrameRequest {
    FrameFile* file;
    int slot;
    int frame;
};
plat::Mutex& frameQueueMutex() {
    static plat::Mutex* m = new plat::Mutex;  // never destroyed: the thread waits on it at exit
    return *m;
}
plat::Cond& frameQueueCond() {
    static plat::Cond* c = new plat::Cond;
    return *c;
}
std::vector<FrameRequest> g_frameQueue;
plat::Thread* g_frameReader = NULL;
void frameReader(void*);

class FrameFile {
public:
    FrameFile() : header(0), frameBytes(0), count(0), tick(0) {}
    std::string path;
    u32 header, frameBytes;
    int count;

    void open(const std::string& p, u32 headerBytes, u32 bytes, int frames, int slotCount) {
        path = p;
        header = headerBytes;
        frameBytes = bytes;
        count = frames;
        slots.resize(slotCount);
    }
    // The frame's bytes, or NULL (then asked for).
    const u8* get(int frame) {
        plat::Lock lock(mu);
        ++tick;
        for (size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].frame == frame && slots[i].ready) {
                slots[i].used = tick;
                return &slots[i].data[0];
            }
        }
        requestLocked(frame);
        return NULL;
    }
    // Reads a frame now (the first one wanted, with nothing to stand in).
    bool readNow(int frame, std::vector<u8>& out) {
        if (frame < 0 || frame >= count) return false;
        return plat::fileReadAt(path, (i64)header + (i64)frame * frameBytes, frameBytes, out) && out.size() == frameBytes;
    }
    // Asks for a frame to be read ahead.
    void want(int frame) {
        plat::Lock lock(mu);
        requestLocked(frame);
    }
    void load(int slot, int frame) {
        std::vector<u8> bytes;
        bool ok = plat::fileReadAt(path, (i64)header + (i64)frame * frameBytes, frameBytes, bytes) &&
                  bytes.size() == frameBytes;
        plat::Lock lock(mu);
        Slot& s = slots[slot];
        if (s.frame != frame || s.ready) return;
        if (!ok) {
            s.frame = -1;
            return;
        }
        s.data.swap(bytes);
        s.ready = true;
    }

private:
    struct Slot {
        int frame;
        bool ready;
        u32 used;
        std::vector<u8> data;
        Slot() : frame(-1), ready(false), used(0) {}
    };
    std::vector<Slot> slots;
    plat::Mutex mu;
    u32 tick;

    void requestLocked(int frame) {
        if (frame < 0 || frame >= count) return;
        int victim = -1;
        u32 oldest = 0;
        for (size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].frame == frame) return;  // there or on its way
            if (slots[i].frame >= 0 && !slots[i].ready) continue;  // being read
            u32 age = slots[i].frame < 0 ? 0xFFFFFFFFu : tick - slots[i].used;
            if (victim < 0 || age > oldest) {
                victim = (int)i;
                oldest = age;
            }
        }
        if (victim < 0) return;
        slots[victim].frame = frame;
        slots[victim].ready = false;
        slots[victim].used = tick;
        FrameRequest r = {this, victim, frame};
        plat::Lock lock(frameQueueMutex());
        g_frameQueue.push_back(r);
        if (!g_frameReader) g_frameReader = plat::threadCreate(frameReader, NULL, -1, 64 * 1024);
        frameQueueCond().signal();
    }
};

void frameReader(void*) {
    for (;;) {
        FrameRequest r;
        {
            plat::Lock lock(frameQueueMutex());
            while (g_frameQueue.empty()) frameQueueCond().wait(frameQueueMutex());
            r = g_frameQueue.front();
            g_frameQueue.erase(g_frameQueue.begin());
        }
#ifdef B360_NV2A_SIM
        // Testing: B360_NV2A_SLOW_DISK=ms makes each read that slow, as the
        // console's disk can be.
        static int slow = getenv("B360_NV2A_SLOW_DISK") ? atoi(getenv("B360_NV2A_SLOW_DISK")) : 0;
        if (slow > 0) plat::sleep(slow / 1000.0);
#endif
        r.file->load(r.slot, r.frame);
    }
}

u32 rd32(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
float rdF(const u8* p) {
    u32 v = rd32(p);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

// A mesh vertex (the layout with two texture coordinates).
struct MeshVertex {
    float x, y, r, g, b, a, u, v, u1, v1;
};

class NV2ADevice : public Device {
public:
    NV2ADevice()
        : w(0), h(0), fbPitch(0), target(NULL), applied(NULL), targetApplied(false), boundTex(NULL),
          texDirty(true), blend(-1), c0(0), c0Valid(false), scissorOn(false), sx(0), sy(0), sw(0), sh(0),
          frameDwords(0), white(NULL), noCanvasLogged(false), texBytes(0), texPeak(0),
          texLogged(0), texCount(0), comb(-1), boundTex1(NULL), tex1Dirty(true),
          stages(0), layout(0), c1(0), c1Valid(false), frameNo(0), dynFullLogged(false), textureBits(32), makingEffect(false), effectsState(0),
          fieldMax(0), fieldHalf(0), fieldFps(0), fieldLoop(0), flameFps(0), flameMax(0) {
        for (uint32_t i = 0; i < kExtraBuffers; ++i) extraUsed[i] = false;
        lastFieldFrame[0] = lastFieldFrame[1] = -1;
        palMem = NULL;
        palCur = -1;
        swzReady = false;
        profKind = 0;
        for (int k = 0; k < PROF_KINDS; ++k) {
            profDraw[k] = gpuDraw[k] = 0;
            profDraws[k] = gpuDraws[k] = 0;
            profShown[k] = false;
        }
        profWait = profEnd = 0;
        profWaits = 0;
        gpuEvery = gpuNext = 0;
        gpuThisFrame = false;
    }

    virtual bool init(int width, int height) {
        pb_extra_buffers((int)kExtraBuffers);
        pb_size(kPushBufferSize);
        int err = pb_init();
        if (err) {
            plat::log("[nv2a] pb_init failed (%d)", err);
            return false;
        }
        w = (int)pb_back_buffer_width();
        h = (int)pb_back_buffer_height();
        fbPitch = pb_back_buffer_pitch();
        if (w != width || h != height)
            plat::log("[nv2a] screen is %dx%d (asked for %dx%d)", w, h, width, height);
        plat::log("[nv2a] %dx%d, pitch %u, %u canvas buffer, %u KB push buffer, %.1f MB free", w, h, fbPitch,
                  kExtraBuffers, kPushBufferSize / 1024, plat::freeMemoryMB());
        pb_show_front_screen();
        nv2ahw::takeScreen();

        pb_reset();
        pb_target_back_buffer();
        targetApplied = true;
        applied = NULL;
        setupFixedState();
        u8 px[4] = {255, 255, 255, 255};
        white = (NvTexture*)createTexture(1, 1, px, false);
        clear(0, 0, 0, 1);
        return true;
    }
    virtual int width() const { return w; }
    virtual int height() const { return h; }

    // ------------------------------------------------------------ textures
    // RGBA bytes to A4R4G4B4, rounded.
    static void pack4444(u8* dst, const u8* src, int n) {
        for (int i = 0; i < n; ++i, src += 4, dst += 2) {
            unsigned r = (src[0] * 15u + 127) / 255, g = (src[1] * 15u + 127) / 255, b = (src[2] * 15u + 127) / 255,
                     a = (src[3] * 15u + 127) / 255;
            unsigned v = (a << 12) | (r << 8) | (g << 4) | b;
            dst[0] = (u8)v;
            dst[1] = (u8)(v >> 8);
        }
    }
    virtual void setTextureBits(int bits) {
        textureBits = bits == 16 ? 16 : 32;
        plat::log("[nv2a] new textures: %d-bit", textureBits);
    }

    virtual Texture* createTexture(int tw, int th, const u8* pixels, bool mipmaps) {
        (void)mipmaps;  // linear textures have no mipmaps
        NvTexture* t = new NvTexture;
        t->width = tw;
        t->height = th;
        // Images in 16 bits a texel when asked (B360_TEXTURE_BITS): half the
        // memory, colours and alpha in 16 steps (docs/OGX.md). The textures
        // made here for effects stay 32-bit.
        t->bytes = textureBits == 16 && !makingEffect ? 2 : 4;
        t->format = t->bytes == 2 ? NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_A4R4G4B4
                                  : NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_A8B8G8R8;
        t->pitch = align((uint32_t)tw * t->bytes, 64);
        t->mem = (u8*)nv2ahw::alloc((size_t)t->pitch * (th > 0 ? th : 1));
        if (t->mem) noteTexture((size_t)t->pitch * (th > 0 ? th : 1), tw, th);
        if (!t->mem) {
            // The core frees what it can and tries again, then reports it.
            plat::log("[nv2a] no memory for a %dx%d texture (%.1f MB of textures in use)", tw, th,
                      texBytes / 1048576.0);
            delete t;
            return NULL;
        }
        if (pixels && t->bytes == 2) {
            for (int y = 0; y < th; ++y) pack4444(t->mem + (size_t)y * t->pitch, pixels + (size_t)y * tw * 4, tw);
        } else if (pixels) {
            for (int y = 0; y < th; ++y) memcpy(t->mem + (size_t)y * t->pitch, pixels + (size_t)y * tw * 4, (size_t)tw * 4);
        } else {
            memset(t->mem, 0, (size_t)t->pitch * th);
        }
        return t;
    }

    virtual Texture* createRenderTarget(int tw, int th) {
        int slot = -1;
        if (tw <= w && th <= h)
            for (uint32_t i = 0; i < kExtraBuffers; ++i)
                if (!extraUsed[i]) { slot = (int)i; break; }
        if (slot < 0) {
            if (!noCanvasLogged)
                plat::log("[nv2a] canvas %dx%d: no free screen buffer; drawing into it is skipped", tw, th);
            noCanvasLogged = true;
            NvTexture* t = (NvTexture*)createTexture(tw, th, NULL, false);
            if (t) t->renderTarget = true;
            return t;
        }
        extraUsed[slot] = true;
        NvTexture* t = new NvTexture;
        t->width = tw;
        t->height = th;
        t->renderTarget = true;
        t->renderable = true;
        t->extra = slot;
        t->mem = (u8*)pb_extra_buffer(slot);
        t->pitch = fbPitch;
        t->format = NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_X8R8G8B8;
        // Like a new LÖVE canvas: transparent black (drawn opaque, see top).
        Texture* prev = target;
        setRenderTarget(t);
        clear(0, 0, 0, 0);
        setRenderTarget(prev);
        return t;
    }

    virtual void updateTexture(Texture* tex, int x, int y, int tw, int th, const u8* pixels) {
        NvTexture* t = (NvTexture*)tex;
        if (!t || !t->mem || t->extra >= 0 || !pixels) return;
        waitIdle();  // the GPU may still be reading the old pixels
        for (int r = 0; r < th; ++r) {
            u8* row = t->mem + (size_t)(y + r) * t->pitch + (size_t)x * t->bytes;
            if (t->bytes == 2) pack4444(row, pixels + (size_t)r * tw * 4, tw);
            else memcpy(row, pixels + (size_t)r * tw * 4, (size_t)tw * 4);
        }
        if (boundTex == t) texDirty = true;
    }

    virtual void destroyTexture(Texture* tex) {
        NvTexture* t = (NvTexture*)tex;
        if (!t) return;
        if (target == t) setRenderTarget(NULL);
        if (applied == t) targetApplied = false;
        if (boundTex == t) { boundTex = NULL; texDirty = true; }
        if (boundTex1 == t) { boundTex1 = NULL; tex1Dirty = true; }
        if (t->extra >= 0) {
            extraUsed[t->extra] = false;
            delete t;
            return;
        }
        if (t->mem) {
            pendingFree.push_back(t->mem);  // freed once the GPU is done
            texBytes -= (size_t)t->pitch * (t->height > 0 ? t->height : 1);
            --texCount;
        }
        delete t;
    }

    virtual bool freeTexturesNow(Texture* const* list, int count) {
        waitIdle();
        for (int i = 0; i < count; ++i) {
            NvTexture* t = (NvTexture*)list[i];
            if (!t || t->extra >= 0 || !t->mem) continue;
            nv2ahw::release(t->mem);
            texBytes -= (size_t)t->pitch * (t->height > 0 ? t->height : 1);
            --texCount;
            t->mem = NULL;
            if (boundTex == t) texDirty = true;
            if (boundTex1 == t) tex1Dirty = true;
        }
        return true;
    }

    virtual void collectGarbage() {
        if (pendingFree.empty()) return;
        waitIdle();
        for (size_t i = 0; i < pendingFree.size(); ++i) nv2ahw::release(pendingFree[i]);
        pendingFree.clear();
    }

    virtual void setTextureParams(Texture* t, Filter minF, Filter magF, Wrap ws, Wrap wt) {
        t->minFilter = minF;
        t->magFilter = magF;
        t->wrapS = ws;  // linear textures only clamp; repeat is stage 6
        t->wrapT = wt;
        if (boundTex == t) texDirty = true;
    }

    // ------------------------------------------------------------- shaders
    virtual Shader* createShader(const std::string& source, std::string& err) {
        (void)err;
        // Only the uniforms are needed (the core sets values by their index).
        LoveShaderInfo info;
        analyzeLoveShader(source, info);
        NvShader* s = new NvShader;
        s->uniforms = info.uniforms;
        s->mainStandIn = info.mainStandIn;
        return s;
    }
    virtual void destroyShader(Shader* s) { delete (NvShader*)s; }

    // -------------------------------------------------------------- targets
    virtual void setRenderTarget(Texture* rt) {
        target = (NvTexture*)rt;
    }

    virtual void clear(float r, float g, float b, float a) {
        if (!applyTarget()) return;
        int x0 = 0, y0 = 0, x1 = targetWidth(), y1 = targetHeight();
        if (scissorOn) {
            if (sx > x0) x0 = sx;
            if (sy > y0) y0 = sy;
            if (sx + sw < x1) x1 = sx + sw;
            if (sy + sh < y1) y1 = sy + sh;
        }
        if (x1 <= x0 || y1 <= y0) return;
        uint32_t* p = begin(8);
        p = pb_push1(p, NV097_SET_CLEAR_RECT_HORIZONTAL, ((uint32_t)(x1 - 1) << 16) | (uint32_t)x0);
        p = pb_push1(p, NV097_SET_CLEAR_RECT_VERTICAL, ((uint32_t)(y1 - 1) << 16) | (uint32_t)y0);
        p = pb_push1(p, NV097_SET_COLOR_CLEAR_VALUE, packArgb(r, g, b, a));
        p = pb_push1(p, NV097_CLEAR_SURFACE, NV097_CLEAR_SURFACE_COLOR);
        end(p);
    }

    virtual void setScissor(bool enabled, int x, int y, int sw_, int sh_) {
        scissorOn = enabled;
        sx = x; sy = y; sw = sw_; sh = sh_;
        int x0 = 0, y0 = 0, x1 = 4095, y1 = 4095;  // inclusive
        if (enabled) {
            x0 = x < 0 ? 0 : x;
            y0 = y < 0 ? 0 : y;
            x1 = x + sw_ - 1;
            y1 = y + sh_ - 1;
            if (x1 < x0 || y1 < y0) return;  // empty: draws are skipped (scissorEmpty())
        }
        // All eight inclusive regions the same: a pixel is drawn if it is in any.
        uint32_t hv = ((uint32_t)x1 << 16) | (uint32_t)x0;
        uint32_t vv = ((uint32_t)y1 << 16) | (uint32_t)y0;
        uint32_t* p = begin(20);
        *p++ = header(NV097_SET_WINDOW_CLIP_HORIZONTAL, 8);
        for (int i = 0; i < 8; ++i) *p++ = hv;
        *p++ = header(NV097_SET_WINDOW_CLIP_VERTICAL, 8);
        for (int i = 0; i < 8; ++i) *p++ = vv;
        end(p);
    }

    virtual void setColorMask(bool r, bool g, bool b, bool a) {
        uint32_t m = (r ? NV097_SET_COLOR_MASK_RED_WRITE_ENABLE : 0) |
                     (g ? NV097_SET_COLOR_MASK_GREEN_WRITE_ENABLE : 0) |
                     (b ? NV097_SET_COLOR_MASK_BLUE_WRITE_ENABLE : 0) |
                     (a ? NV097_SET_COLOR_MASK_ALPHA_WRITE_ENABLE : 0);
        uint32_t* p = begin(2);
        p = pb_push1(p, NV097_SET_COLOR_MASK, m);
        end(p);
    }

    // ---------------------------------------------------------------- draw
    // Timing for the [perf] log (perfReport) and the one-frame GPU profile
    // (setGpuProfile): the renderer's time per kind of draw, its waits for
    // the GPU, and on a profiled frame each draw run to completion alone.
    enum { PROF_NOSHADER = NvShader::KIND_COUNT, PROF_SHADOW, PROF_KINDS };
    virtual void drawTriangles(const Vertex* verts, int count, Texture* tex, Shader* shader, BlendMode bm) {
        NvShader* s = (NvShader*)shader;
        profKind = s ? (int)s->kind : PROF_NOSHADER;
        bool gpuFrame = gpuEvery > 0 && gpuThisFrame;
        if (gpuFrame) waitIdleUntimed();
        double t0 = plat::getTime();
        drawTrianglesImpl(verts, count, tex, shader, bm);
        int k = (s && profKind != PROF_SHADOW) ? (int)s->kind : profKind;   // kind known after the first draw
        double t1 = plat::getTime();
        profDraw[k] += t1 - t0;
        ++profDraws[k];
        if (gpuFrame) {
            waitIdleUntimed();
            gpuDraw[k] += plat::getTime() - t0;
            ++gpuDraws[k];
        }
    }
    virtual bool setGpuProfile(double seconds) {
        gpuEvery = seconds;
        gpuNext = plat::getTime() + 3;
        return true;
    }
    virtual bool perfReport(char* buf, int size, int frames) {
        if (frames < 1) frames = 1;
        double total = 0;
        for (int k = 0; k < PROF_KINDS; ++k) total += profDraw[k];
        int n = snprintf(buf, size, "renderer %.1f ms in draws (", total * 1000 / frames);
        bool first = true;
        for (int pass = 0; pass < PROF_KINDS; ++pass) {   // largest first
            int best = -1;
            for (int k = 0; k < PROF_KINDS; ++k)
                if (profDraws[k] && !profShown[k] && (best < 0 || profDraw[k] > profDraw[best])) best = k;
            if (best < 0 || n >= size) break;
            profShown[best] = true;
            n += snprintf(buf + n, size - n, "%s%s %.1f ms/%d", first ? "" : ", ", profName(best),
                          profDraw[best] * 1000 / frames, (profDraws[best] + frames / 2) / frames);
            first = false;
        }
        if (n < size)
            snprintf(buf + n, size - n, "), waits for the GPU %.1f ms (%d), end of frame %.1f ms",
                     profWait * 1000 / frames, (profWaits + frames / 2) / frames, profEnd * 1000 / frames);
        for (int k = 0; k < PROF_KINDS; ++k) profDraw[k] = 0, profDraws[k] = 0, profShown[k] = false;
        profWait = profEnd = 0;
        profWaits = 0;
        return true;
    }

    void drawTrianglesImpl(const Vertex* verts, int count, Texture* tex, Shader* shader, BlendMode bm) {
        if (count < 3 || scissorEmpty()) return;
        if (!applyTarget()) return;
        NvTexture* t = (NvTexture*)tex;
        NvShader* s = (NvShader*)shader;
        if (!s) {
            drawPlain(verts, count, t, bm, 0xFFFFFFFFu, COMB_MODULATE);
            return;
        }
        if (s->kind == NvShader::UNKNOWN) {
            s->kind = shaderKind(s);
            plat::log("[nv2a] shader %s: drawn as %s", s->name.c_str(), kKindNames[s->kind]);
        }
        // Every card shader starts with dissolve_mask(): the shadow, and
        // burning away (drawn as a fade).
        float fade = 1.0f;
        if (s->find("dissolve") >= 0) {
            float d = s->get("dissolve", 0, 0.0f);
            fade = d > 0.01f ? 1.0f - d : 1.0f;
            if (fade <= 0.001f) return;
            if (s->get("shadow", 0, 0.0f) != 0.0f) {
                profKind = PROF_SHADOW;
                drawPlain(verts, count, t, bm, packArgb(0, 0, 0, 0.3f * fade), COMB_MODULATE);
                return;
            }
        }
        switch (s->kind) {
        case NvShader::HIDDEN:
            return;
        case NvShader::BACKGROUND:
        case NvShader::SPLASH:
            if (!drawSwirl(s, verts, count, bm)) drawSwirlColour(s, verts, count, bm);
            return;
        case NvShader::FLASH: {
            // flash.fs's white-out at the end of the splash, taken a third
            // of the way out from the centre (its small early glow at the
            // very centre is left out).
            float time = s->get("time", 0, 0.0f), mid = s->get("mid_flash", 0, 0.0f);
            float glow = time > 11.0f ? (time - 11.0f) * (time - 11.0f) - 1.5f : 0.0f;
            float a = mid * (glow < 1.0f ? glow : 1.0f);
            if (a <= 0.001f) return;
            drawPlain(verts, count, white, bm, packArgb(1, 1, 1, a), COMB_MODULATE);
            return;
        }
        case NvShader::FLAME:
            drawFlame(s, verts, count, bm);
            return;
        case NvShader::CRT:
            if (!drawCrt(s, verts, count, t, bm)) drawPlain(verts, count, t, bm, 0xFFFFFFFFu, COMB_MODULATE);
            return;
        case NvShader::NEGATIVE:
            drawNegative(verts, count, t, bm, fade);
            return;
        case NvShader::PLAYED:
            drawPlain(verts, count, t, bm, packArgb(0.8f, 0.8f, 0.8f, 0.5f), COMB_MODULATE, fade);
            return;
        case NvShader::VORTEX:
            drawVortex(s, verts, count, t, bm, fade);
            return;
        case NvShader::HOLOGRAM:
            drawPlain(verts, count, t, bm, packArgb(0.7f, 1.0f, 1.0f, 0.85f), COMB_MODULATE, fade);
            return;
        case NvShader::POLYCHROME:
        case NvShader::HOLO:
        case NvShader::FOIL:
        case NvShader::SHINE:
        case NvShader::DEBUFF:
            drawEdition(s, verts, count, t, bm, fade);
            return;
        default:
            drawPlain(verts, count, t, bm, 0xFFFFFFFFu, COMB_MODULATE, fade);
            return;
        }
    }

    virtual void present() {
        double t0 = plat::getTime();
        if (targetApplied && applied && applied->renderable) flushTarget();
        while (pb_finished()) {
        }
        pb_reset();
        if (gpuThisFrame) logGpuFrame();
        gpuThisFrame = false;
        if (gpuEvery > 0 && t0 >= gpuNext) {
            gpuThisFrame = true;
            gpuNext = t0 + gpuEvery;
        }
        frameDwords = 0;
        ++frameNo;
        // pb_finished() points drawing at the next back buffer.
        applied = NULL;
        targetApplied = true;
        reapplyAfterTarget();
        collectGarbage();
        profEnd += plat::getTime() - t0;
    }

    const char* profName(int k) const {
        if (k == PROF_NOSHADER) return "no shader";
        if (k == PROF_SHADOW) return "shadows";
        return kKindNames[k];
    }
    void logGpuFrame() {
        double total = 0;
        for (int k = 0; k < PROF_KINDS; ++k) total += gpuDraw[k];
        char buf[640];
        int n = snprintf(buf, sizeof buf, "[gpu] one frame, each draw run alone: %.1f ms (", total * 1000);
        bool shown[PROF_KINDS] = {false};
        bool first = true;
        for (int pass = 0; pass < PROF_KINDS; ++pass) {
            int best = -1;
            for (int k = 0; k < PROF_KINDS; ++k)
                if (gpuDraws[k] && !shown[k] && (best < 0 || gpuDraw[k] > gpuDraw[best])) best = k;
            if (best < 0 || n >= (int)sizeof buf) break;
            shown[best] = true;
            n += snprintf(buf + n, sizeof buf - n, "%s%s %.1f ms/%d", first ? "" : ", ", profName(best),
                          gpuDraw[best] * 1000, gpuDraws[best]);
            first = false;
        }
        if (n < (int)sizeof buf) snprintf(buf + n, sizeof buf - n, ")");
        plat::log("%s", buf);
        for (int k = 0; k < PROF_KINDS; ++k) gpuDraw[k] = 0, gpuDraws[k] = 0;
    }

    virtual const char* rendererName() const { return "NV2A (pbkit)"; }
    virtual double textureBytes() const { return (double)texBytes; }

private:
    int w, h;
    uint32_t fbPitch;
    NvTexture* target;   // what the core wants (NULL = back buffer)
    NvTexture* applied;  // what the GPU draws into
    bool targetApplied;
    NvTexture* boundTex;
    bool texDirty;
    int blend;
    uint32_t c0;
    bool c0Valid;
    bool scissorOn;
    int sx, sy, sw, sh;
    uint32_t frameDwords;
    NvTexture* white;
    bool extraUsed[kExtraBuffers];
    std::vector<void*> pendingFree;
    bool noCanvasLogged;
    size_t texBytes, texPeak, texLogged;
    int texCount;

    // Stage 6 state: the combiner setup, texture stage 1, vertex layout, C1.
    int comb;
    NvTexture* boundTex1;
    bool tex1Dirty;
    int stages;  // texture stages in use: 1 or 2
    int layout;  // dwords per vertex: 8 or 10
    uint32_t c1;
    bool c1Valid;
    u32 frameNo;
    // perfReport / setGpuProfile
    int profKind;
    double profDraw[PROF_KINDS];
    int profDraws[PROF_KINDS];
    bool profShown[PROF_KINDS];
    double profWait, profEnd;
    int profWaits;
    double gpuEvery, gpuNext;
    bool gpuThisFrame;
    double gpuDraw[PROF_KINDS];
    int gpuDraws[PROF_KINDS];

    // Small textures made on the CPU each frame (colourings of the
    // background's field, flames, edition patterns), reused once the GPU
    // can no longer be reading them.
    struct DynTex {
        NvTexture* tex;
        u64 key;
        u32 used;  // frame it was last drawn in
    };
    std::vector<DynTex> dyn;
    bool dynFullLogged;
    int textureBits;    // for images: 32, or 16 (setTextureBits)
    bool makingEffect;  // createTexture for dynTexture: always 32-bit

    // The files made on first start; 0 not looked at yet, 1 there, -1 not.
    int effectsState;
    FrameFile field, flames;
    float fieldMax, fieldHalf, fieldFps, fieldLoop, flameFps, flameMax;
    std::vector<MeshVertex> mesh;
    std::vector<uint32_t> pixels;
    uint32_t ramp[256];
    std::vector<u8> lastField[2];  // the last field frames read, to stand in for one not read yet
    int lastFieldFrame[2];
    std::map<int, std::vector<u8> > lastNoise;  // likewise for each flame (by id)
    std::map<int, int> lastNoiseFrame;
    // Each edition's pattern loop (loopPattern).
    struct LoopPattern {
        NvTexture* tex;
        int frames, made, w, h;
        u32 builtIn;
        bool failed;
        double buildSeconds;
        LoopPattern() : tex(NULL), frames(0), made(0), w(0), h(0), builtIn(0xFFFFFFFFu), failed(false), buildSeconds(0) {}
    };
    LoopPattern loops[nv2afx::PATTERN_COUNT];

    // Texture memory in the log: each new peak 2 MB past the last one logged.
    void noteTexture(size_t bytes, int tw, int th) {
        texBytes += bytes;
        ++texCount;
        if (texBytes > texPeak) texPeak = texBytes;
        if (texPeak >= texLogged + (2u << 20)) {
            texLogged = texPeak;
            plat::log("[nv2a] textures: %.1f MB in %d (latest %dx%d), %.1f MB free", texBytes / 1048576.0, texCount, tw,
                      th, plat::freeMemoryMB());
        }
    }

    int targetWidth() const { return applied ? applied->width : w; }
    int targetHeight() const { return applied ? applied->height : h; }
    bool scissorEmpty() const { return scissorOn && (sw <= 0 || sh <= 0); }

    // Room for n dwords in this frame's push buffer, resetting to its start
    // first if a frame is about to outgrow it.
    uint32_t* begin(uint32_t n) {
        if (frameDwords + n > kPushBufferBudget) {
            double t0 = plat::getTime();
            pb_reset();
            profWait += plat::getTime() - t0;
            ++profWaits;
            frameDwords = 0;
        }
        frameDwords += n;
        return pb_begin();
    }
    void end(uint32_t* p) { pb_end(p); }

    void waitIdle() {
        double t0 = plat::getTime();
        while (pb_busy()) {
        }
        profWait += plat::getTime() - t0;
        ++profWaits;
    }
    void waitIdleUntimed() {
        while (pb_busy()) {
        }
    }

    // Finish drawing into a canvas before it is read as a texture.
    void flushTarget() {
        uint32_t* p = begin(4);
        p = pb_push1(p, NV097_NO_OPERATION, 0);
        p = pb_push1(p, NV097_WAIT_FOR_IDLE, 0);
        end(p);
    }

    bool applyTarget() {
        if (!targetApplied || applied != target) {
            if (targetApplied && applied && applied->renderable) flushTarget();
            if (target && !target->renderable) {
                applied = target;
                targetApplied = true;
                return false;
            }
            if (target) pb_target_extra_buffer(target->extra);
            else pb_target_back_buffer();
            applied = target;
            targetApplied = true;
            reapplyAfterTarget();
            texDirty = true;  // a canvas may now be the texture
            tex1Dirty = true;
        }
        return !applied || applied->renderable;
    }

    // pbkit's target switch turns depth and stencil tests back on.
    void reapplyAfterTarget() {
        uint32_t* p = begin(8);
        p = pb_push1(p, NV097_SET_DEPTH_TEST_ENABLE, 0);
        p = pb_push1(p, NV097_SET_STENCIL_TEST_ENABLE, 0);
        p = pb_push1(p, NV097_SET_DEPTH_MASK, 0);
        p = pb_push1(p, NV097_SET_CULL_FACE_ENABLE, 0);
        end(p);
    }

    void setupFixedState() {
        uint32_t* p;
        // Vertex program.
        p = begin(8);
        p = pb_push1(p, NV097_SET_TRANSFORM_EXECUTION_MODE,
                     NV097_SET_TRANSFORM_EXECUTION_MODE_MODE_PROGRAM |
                         (NV097_SET_TRANSFORM_EXECUTION_MODE_RANGE_MODE_PRIV << 2));
        p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_CXT_WRITE_EN, 0);
        p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_START, 0);
        p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_LOAD, 0);
        end(p);
        p = begin(1 + sizeof(kVertexProgram) / 4);
        *p++ = header(NV097_SET_TRANSFORM_PROGRAM, sizeof(kVertexProgram) / 4);
        for (size_t i = 0; i < sizeof(kVertexProgram) / 4; ++i) *p++ = kVertexProgram[i];
        end(p);

        // Fixed-function bits that would get in the way.
        p = begin(24);
        p = pb_push1(p, NV097_SET_LIGHTING_ENABLE, 0);
        p = pb_push1(p, NV097_SET_SPECULAR_ENABLE, 0);
        p = pb_push1(p, NV097_SET_FOG_ENABLE, 0);
        p = pb_push1(p, NV097_SET_ALPHA_TEST_ENABLE, 0);
        p = pb_push1(p, NV097_SET_ZMIN_MAX_CONTROL, NV097_SET_ZMIN_MAX_CONTROL_ZCLAMP_CLAMP);
        p = pb_push1(p, NV097_SET_WINDOW_CLIP_TYPE, 0);  // inclusive
        p = pb_push1(p, NV097_SET_COLOR_MASK,
                     NV097_SET_COLOR_MASK_RED_WRITE_ENABLE | NV097_SET_COLOR_MASK_GREEN_WRITE_ENABLE |
                         NV097_SET_COLOR_MASK_BLUE_WRITE_ENABLE | NV097_SET_COLOR_MASK_ALPHA_WRITE_ENABLE);
        p = pb_push1(p, NV097_SET_BLEND_ENABLE, 0);
        end(p);
        reapplyAfterTarget();
        setScissor(false, 0, 0, 0, 0);

        // Stages 2 and 3 are never used.
        p = begin(4);
        p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0 + 2 * 64, 0);
        p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0 + 3 * 64, 0);
        end(p);
        layout = 0;
        stages = 0;
        comb = -1;
        setLayout(kDwordsPerVertex);
        setStages(1);
        setComb(COMB_MODULATE);
        c0Valid = false;
        c1Valid = false;
        blend = -1;
        texDirty = true;
        tex1Dirty = true;
    }

    // The inline vertex layout: position, colour, texture 0 and, with 10
    // dwords, texture 1.
    void setLayout(int dwords) {
        if (dwords == layout) return;
        layout = dwords;
        uint32_t* p = begin(17);
        *p++ = header(NV097_SET_VERTEX_DATA_ARRAY_FORMAT, 16);
        for (int i = 0; i < 16; ++i) {
            uint32_t size = i == kAttrPosition ? 2 : i == kAttrDiffuse ? 4 : i == kAttrTex0 ? 2 :
                            (i == kAttrTex1 && dwords == kDwordsPerVertex2) ? 2 : 0;
            uint32_t stride = size ? (uint32_t)dwords * 4 : 0;
            *p++ = NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F | (size << 4) | (stride << 8);
        }
        end(p);
    }

    // Texture stages sampling 2D textures: stage 0, or stages 0 and 1.
    void setStages(int n) {
        if (n == stages) return;
        stages = n;
        uint32_t* p = begin(4);
        p = pb_push1(p, NV097_SET_SHADER_STAGE_PROGRAM,
                     NV097_SET_SHADER_STAGE_PROGRAM_STAGE0_2D_PROJECTIVE |
                         (n > 1 ? NV097_SET_SHADER_STAGE_PROGRAM_STAGE1_2D_PROJECTIVE << 5 : 0));
        if (n < 2) p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0 + 1 * 64, 0);
        end(p);
        if (n > 1) tex1Dirty = true;
    }

    void setComb(int id) {
        if (id == comb) return;
        comb = id;
        const Comb& c = *kCombs[id];
        uint32_t n = c.stages;
        uint32_t* p = begin(48);
        uint32_t control = n;  // one C0 and C1 for all stages, set per draw
        if (c.factorStages) control |= (1u << 12) | (1u << 16);
        p = pb_push1(p, NV097_SET_COMBINER_CONTROL, control);
        if (c.factorStages) {
            *p++ = header(NV097_SET_COMBINER_FACTOR0, c.factorStages);
            for (uint32_t i = 0; i < c.factorStages; ++i) *p++ = c.factor0[i];
            *p++ = header(NV097_SET_COMBINER_FACTOR1, c.factorStages);
            for (uint32_t i = 0; i < c.factorStages; ++i) *p++ = c.factor1[i];
            c0Valid = c1Valid = false;
        }
        *p++ = header(NV097_SET_COMBINER_COLOR_ICW, n);
        for (uint32_t i = 0; i < n; ++i) *p++ = c.colorIn[i];
        *p++ = header(NV097_SET_COMBINER_ALPHA_ICW, n);
        for (uint32_t i = 0; i < n; ++i) *p++ = c.alphaIn[i];
        *p++ = header(NV097_SET_COMBINER_COLOR_OCW, n);
        for (uint32_t i = 0; i < n; ++i) *p++ = c.colorOut[i];
        *p++ = header(NV097_SET_COMBINER_ALPHA_OCW, n);
        for (uint32_t i = 0; i < n; ++i) *p++ = c.alphaOut[i];
        // Final combiner: out.rgb = D = spare0, out.a = G = spare0.a.
        p = pb_push1(p, NV097_SET_COMBINER_SPECULAR_FOG_CW0, kSrcSpare0);
        p = pb_push1(p, NV097_SET_COMBINER_SPECULAR_FOG_CW1, (kSrcSpare0 | kAlpha) << 8);
        end(p);
    }

    void bindTexture(NvTexture* t) {
        if (t == boundTex && !texDirty) return;
        boundTex = t;
        texDirty = false;
        bindStage(0, t);
    }
    void bindTexture1(NvTexture* t) {
        if (t == boundTex1 && !tex1Dirty) return;
        boundTex1 = t;
        tex1Dirty = false;
        bindStage(1, t);
    }
    void bindStage(uint32_t stage, NvTexture* t) {
        uint32_t o = stage * 64;
        uint32_t format = 1 /* context DMA A */ | NV097_SET_TEXTURE_FORMAT_BORDER_SOURCE |
                          (2u << 4) /* 2D */ | (t->format << 8) | (1u << 16) /* one level */;
        if (t->log2Size) format |= ((uint32_t)t->log2Size << 20) | ((uint32_t)t->log2Size << 24);
        uint32_t filterMin = t->minFilter == FILTER_NEAREST ? 1 : 2;
        uint32_t filterMag = t->magFilter == FILTER_NEAREST ? 1 : 2;
        uint32_t* p = begin(18);
        p = pb_push1(p, NV097_SET_TEXTURE_OFFSET + o, nv2ahw::gpuAddress(t->mem));
        p = pb_push1(p, NV097_SET_TEXTURE_FORMAT + o, format);
        if (t->palette)  // 256 entries, context DMA A
            p = pb_push1(p, NV097_SET_TEXTURE_PALETTE + o, t->palette | (NV097_SET_TEXTURE_PALETTE_LENGTH_256 << 2));
        p = pb_push1(p, NV097_SET_TEXTURE_ADDRESS + o, 0x00030303);  // clamp to edge
        p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0 + o, NV097_SET_TEXTURE_CONTROL0_ENABLE | NV097_SET_TEXTURE_CONTROL0_MAX_LOD_CLAMP);
        p = pb_push1(p, NV097_SET_TEXTURE_CONTROL1 + o, t->pitch << 16);
        p = pb_push1(p, NV097_SET_TEXTURE_FILTER + o, (filterMag << 24) | (filterMin << 16) | 0x2000);
        p = pb_push1(p, NV097_SET_TEXTURE_IMAGE_RECT + o, ((uint32_t)t->width << 16) | (uint32_t)t->height);
        end(p);
    }

    void setBlend(int b) {
        if (b == blend) return;
        blend = b;
        uint32_t eq = NV097_SET_BLEND_EQUATION_V_FUNC_ADD, sf = 0, df = 0;
        bool on = true;
        switch (b) {
        case BLEND_ALPHA:
            sf = NV097_SET_BLEND_FUNC_SFACTOR_V_SRC_ALPHA;
            df = NV097_SET_BLEND_FUNC_SFACTOR_V_ONE_MINUS_SRC_ALPHA;
            break;
        case BLEND_ALPHA_PREMUL:
            sf = NV097_SET_BLEND_FUNC_SFACTOR_V_ONE;
            df = NV097_SET_BLEND_FUNC_SFACTOR_V_ONE_MINUS_SRC_ALPHA;
            break;
        case BLEND_ADD:
            sf = NV097_SET_BLEND_FUNC_SFACTOR_V_SRC_ALPHA;
            df = NV097_SET_BLEND_FUNC_SFACTOR_V_ONE;
            break;
        case BLEND_SUBTRACT:
            eq = NV097_SET_BLEND_EQUATION_V_FUNC_REVERSE_SUBTRACT;
            sf = NV097_SET_BLEND_FUNC_SFACTOR_V_SRC_ALPHA;
            df = NV097_SET_BLEND_FUNC_SFACTOR_V_ONE;
            break;
        case BLEND_MULTIPLY:
            sf = NV097_SET_BLEND_FUNC_SFACTOR_V_DST_COLOR;
            df = NV097_SET_BLEND_FUNC_SFACTOR_V_ZERO;
            break;
        case BLEND_SCREEN:
            sf = NV097_SET_BLEND_FUNC_SFACTOR_V_ONE;
            df = NV097_SET_BLEND_FUNC_SFACTOR_V_ONE_MINUS_SRC_COLOR;
            break;
        default:  // BLEND_REPLACE
            on = false;
            break;
        }
        uint32_t* p = begin(8);
        p = pb_push1(p, NV097_SET_BLEND_ENABLE, on ? 1 : 0);
        if (on) {
            p = pb_push1(p, NV097_SET_BLEND_EQUATION, eq);
            p = pb_push1(p, NV097_SET_BLEND_FUNC_SFACTOR, sf);
            p = pb_push1(p, NV097_SET_BLEND_FUNC_DFACTOR, df);
        }
        end(p);
    }

    void setC0(uint32_t v) {
        if (c0Valid && v == c0) return;
        c0 = v;
        c0Valid = true;
        uint32_t* p = begin(2);
        p = pb_push1(p, NV097_SET_COMBINER_FACTOR0, v);
        end(p);
    }

    void setC1(uint32_t v) {
        if (c1Valid && v == c1) return;
        c1 = v;
        c1Valid = true;
        uint32_t* p = begin(2);
        p = pb_push1(p, NV097_SET_COMBINER_FACTOR1, v);
        end(p);
    }

    // One texture, one combiner setup, the game's vertices (their alpha times
    // fade).
    void drawPlain(const Vertex* verts, int count, NvTexture* t, BlendMode bm, uint32_t k, int combId,
                   float fade = 1.0f) {
        if (!t || !t->mem) return;
        setStages(1);
        setLayout(kDwordsPerVertex);
        setComb(combId);
        bindTexture(t);
        setBlend((int)bm);
        setC0(k);
        emit(verts, count, (float)t->width, (float)t->height, fade);
    }

    // ------------------------------------------------------ CPU-made textures
    // A texture for key (made earlier and still there: fresh = false), or a
    // free one to fill (fresh = true), or NULL.
    NvTexture* dynTexture(int tw, int th, u64 key, bool& fresh) {
        int best = -1;
        for (size_t i = 0; i < dyn.size(); ++i) {
            DynTex& d = dyn[i];
            if (d.tex->width != tw || d.tex->height != th) continue;
            if (d.key == key) {
                d.used = frameNo;
                fresh = false;
                return d.tex;
            }
            if (frameNo - d.used >= 3 && (best < 0 || d.used < dyn[best].used)) best = (int)i;
        }
        if (best < 0) {
            if (dyn.size() >= 48) {
                if (!dynFullLogged) plat::log("[nv2a] effect textures: all 48 in use, an effect is skipped");
                dynFullLogged = true;
                return NULL;
            }
            makingEffect = true;
            NvTexture* t = (NvTexture*)createTexture(tw, th, NULL, false);
            makingEffect = false;
            if (!t) return NULL;
            t->format = NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_A8R8G8B8;
            t->minFilter = t->magFilter = FILTER_LINEAR;
            DynTex d = {t, 0, 0};
            dyn.push_back(d);
            best = (int)dyn.size() - 1;
        }
        DynTex& d = dyn[best];
        d.key = key;
        d.used = frameNo;
        fresh = true;
        if (boundTex == d.tex) texDirty = true;
        if (boundTex1 == d.tex) tex1Dirty = true;
        return d.tex;
    }
    // Rows of 0xAARRGGBB into a dynamic texture.
    void fillTexture(NvTexture* t, const uint32_t* px) {
        for (int y = 0; y < t->height; ++y)
            memcpy(t->mem + (size_t)y * t->pitch, px + (size_t)y * t->width, (size_t)t->width * 4);
    }
    static u64 mixKey(u64 h, float v) {
        u32 b;
        memcpy(&b, &v, 4);
        h ^= b;
        return h * 0x100000001B3ull;
    }

    // ------------------------------------------------------------ effects
    // The files made on first start: there and as expected?
    bool haveEffects() {
        if (effectsState) return effectsState > 0;
        effectsState = -1;
        std::string dir = plat::joinPath(plat::sourceRoot(), "ogx/");
        std::vector<u8> h;
        if (plat::fileReadAt(dir + "bgfield2.bin", 0, 32, h) && h.size() == 32 && !memcmp(&h[0], "BGF2", 4)) {
            int frames = (int)rd32(&h[4]), fw = (int)rd32(&h[8]), fh = (int)rd32(&h[12]);
            fieldFps = rdF(&h[16]);
            fieldLoop = rdF(&h[20]);
            fieldMax = rdF(&h[24]);
            fieldHalf = rdF(&h[28]);
            if (frames > 1 && fw == kFieldSize && fh == kFieldSize && fieldFps > 0 && fieldLoop > 0) {
                field.open(dir + "bgfield2.bin", 32, (u32)(fw * fh), frames, 8);
                effectsState = 1;
            }
        }
        if (plat::fileReadAt(dir + "flame.bin", 0, 32, h) && h.size() == 32 && !memcmp(&h[0], "FLM2", 4)) {
            int frames = (int)rd32(&h[4]);
            flameFps = rdF(&h[16]);
            flameMax = rdF(&h[20]);
            if (frames > 0 && rd32(&h[8]) == kFlameSize && rd32(&h[12]) == kFlameSize && flameFps > 0)
                flames.open(dir + "flame.bin", 32, kFlameSize * kFlameSize, frames, 16);
        }
        plat::log("[nv2a] effects: background field %s, flames %s", effectsState > 0 ? "streamed" : "missing (plain colour)",
                  flames.count ? "streamed" : "missing (not drawn)");
        return effectsState > 0;
    }

    // The draw's bounding box, in pixels and in its texture's 0-1 coordinates
    // (u at the left edge u0, at the right u1; v likewise).
    struct Box {
        float x0, y0, x1, y1, u0, v0, u1, v1;
        float r, g, b, a;
    };
    static Box boxOf(const Vertex* v, int count) {
        Box b;
        int il = 0, ir = 0, it = 0, ib = 0;
        for (int i = 1; i < count; ++i) {
            if (v[i].x < v[il].x) il = i;
            if (v[i].x > v[ir].x) ir = i;
            if (v[i].y < v[it].y) it = i;
            if (v[i].y > v[ib].y) ib = i;
        }
        b.x0 = v[il].x; b.x1 = v[ir].x; b.y0 = v[it].y; b.y1 = v[ib].y;
        b.u0 = v[il].u; b.u1 = v[ir].u; b.v0 = v[it].v; b.v1 = v[ib].v;
        b.r = v[0].r; b.g = v[0].g; b.b = v[0].b; b.a = v[0].a;
        return b;
    }

    // Grid lines at 0, 1/n, ..., 1; with edges, also close to 0 and 1 (for
    // the CRT's dark edge, a few pixels wide).
    static std::vector<float> gridLines(int n, bool edges) {
        std::vector<float> v;
        if (edges) {
            static const float kNear[] = {0.0f, 0.003f, 0.008f, 0.016f};
            for (int i = 0; i < 4; ++i) v.push_back(kNear[i]);
            for (int i = 1; i < n; ++i) v.push_back((float)i / n);
            for (int i = 3; i >= 0; --i) v.push_back(1.0f - kNear[i]);
        } else {
            for (int i = 0; i <= n; ++i) v.push_back((float)i / n);
        }
        return v;
    }

    // A grid of quads over the box (lines at xs and ys, 0 to 1) as triangles
    // in mesh; fn(s, t, vertex) fills in each corner's colour and texture
    // coordinates.
    template <class F>
    void buildGrid(const Box& b, const std::vector<float>& xs, const std::vector<float>& ys, F& fn) {
        int gx = (int)xs.size() - 1, gy = (int)ys.size() - 1;
        std::vector<MeshVertex> corners((size_t)(gx + 1) * (gy + 1));
        for (int j = 0; j <= gy; ++j)
            for (int i = 0; i <= gx; ++i) {
                MeshVertex& m = corners[(size_t)j * (gx + 1) + i];
                float s = xs[i], tt = ys[j];
                m.x = b.x0 + (b.x1 - b.x0) * s;
                m.y = b.y0 + (b.y1 - b.y0) * tt;
                m.r = b.r; m.g = b.g; m.b = b.b; m.a = b.a;
                m.u = m.v = m.u1 = m.v1 = 0;
                fn(s, tt, m);
            }
        mesh.clear();
        mesh.reserve((size_t)gx * gy * 6);
        for (int j = 0; j < gy; ++j)
            for (int i = 0; i < gx; ++i) {
                const MeshVertex& a = corners[(size_t)j * (gx + 1) + i];
                const MeshVertex& c = corners[(size_t)j * (gx + 1) + i + 1];
                const MeshVertex& d = corners[(size_t)(j + 1) * (gx + 1) + i];
                const MeshVertex& e = corners[(size_t)(j + 1) * (gx + 1) + i + 1];
                mesh.push_back(a); mesh.push_back(c); mesh.push_back(d);
                mesh.push_back(c); mesh.push_back(e); mesh.push_back(d);
            }
    }

    // background.fs and splash.fs: the paint field (streamed frames) is
    // coloured through a ramp on the CPU, two frames crossfaded, and drawn on
    // a mesh whose texture coordinates follow the swirl.
    struct SwirlFn {
        bool splash;
        float w, h, spinTime, spinAmount, time, vortSpeed, vortOffset, half, size;
        void operator()(float, float, MeshVertex& m) {
            float u, v;
            if (splash) nv2afx::splashSwirl(m.x, m.y, w, h, time, vortSpeed, vortOffset, half, u, v);
            else nv2afx::backgroundSwirl(m.x, m.y, w, h, spinTime, spinAmount, half, u, v);
            m.u = m.u1 = u * size;
            m.v = m.v1 = v * size;
        }
    };
    // The background's colouring is done by the GPU: each field frame is a
    // swizzled 8-bit texture of the field's own values (256x256, the 212x212
    // frame in its corner with its last row and column repeated to the edge,
    // so filtering there matches clamping), looked up in a 256-entry palette
    // that holds the current ramp. A new frame is a copy of its bytes; a new
    // ramp, 1 KB. (The CPU used to colour 2 x 45,000 texels a frame.)
    struct FieldTex {
        NvTexture* tex;
        int frame;
        u32 used;
    };
    std::vector<FieldTex> fieldTex;
    u8* palMem;            // kPalSlots palettes of 256 A8R8G8B8 entries
    u64 palKey[8];
    u32 palUsed[8];
    int palCur;
    static const int kPalSlots = 8;
    u32 swzX[256], swzY[256];
    bool swzReady;
    std::vector<u8> swzScratch;

    void makeSwizzle() {
        for (u32 i = 0; i < 256; ++i) {
            u32 x = 0, y = 0;
            for (int b = 0; b < 8; ++b) {
                if (i & (1u << b)) {
                    x |= 1u << (2 * b);       // u in the even bits
                    y |= 1u << (2 * b + 1);   // v in the odd bits
                }
            }
            swzX[i] = x;
            swzY[i] = y;
        }
        swzReady = true;
    }
    // The palette holding this ramp (GPU address), or 0.
    uint32_t paletteFor(u64 key) {
        if (!palMem) {
            palMem = (u8*)nv2ahw::alloc(1024 * kPalSlots);
            if (!palMem) return 0;
            for (int i = 0; i < kPalSlots; ++i) palKey[i] = 0, palUsed[i] = 0xFFFFFFF0u;
            palCur = -1;
        }
        if (palCur >= 0 && palKey[palCur] == key) {
            palUsed[palCur] = frameNo;
            return nv2ahw::gpuAddress(palMem + 1024 * palCur);
        }
        int slot = -1;
        for (int i = 0; i < kPalSlots; ++i)   // one the GPU can no longer be reading
            if (frameNo - palUsed[i] >= 3 || palUsed[i] == 0xFFFFFFF0u) { slot = i; break; }
        if (slot < 0) {
            waitIdle();
            slot = (palCur + 1) % kPalSlots;
        }
        memcpy(palMem + 1024 * slot, ramp, 1024);
        palKey[slot] = key;
        palUsed[slot] = frameNo;
        palCur = slot;
        return nv2ahw::gpuAddress(palMem + 1024 * slot);
    }
    // A field frame's palettized texture. A frame not read from disk yet is
    // stood in for by the last one that was (kept here).
    NvTexture* fieldTexture(int frame, uint32_t palette, int which) {
        const u8* f = field.get(frame);
        if (f) {
            lastField[which].assign(f, f + (size_t)kFieldSize * kFieldSize);
            lastFieldFrame[which] = frame;
        } else if (!lastField[which].empty() || field.readNow(frame, lastField[which])) {
            if (lastFieldFrame[which] < 0) lastFieldFrame[which] = frame;
            f = &lastField[which][0];
            frame = lastFieldFrame[which];
        } else {
            return NULL;
        }
        int best = -1;
        for (size_t i = 0; i < fieldTex.size(); ++i) {
            FieldTex& e = fieldTex[i];
            if (e.frame == frame) {
                e.used = frameNo;
                if (e.tex->palette != palette) {   // a new ramp: bind it again
                    e.tex->palette = palette;
                    if (boundTex == e.tex) texDirty = true;
                    if (boundTex1 == e.tex) tex1Dirty = true;
                }
                return e.tex;
            }
            if (frameNo - e.used >= 3 && (best < 0 || e.used < fieldTex[best].used)) best = (int)i;
        }
        if (best < 0) {
            if (fieldTex.size() >= 6) return NULL;
            NvTexture* t = new NvTexture;
            t->width = t->height = 256;
            t->bytes = 1;
            t->pitch = 256;
            t->log2Size = 8;
            t->format = NV097_SET_TEXTURE_FORMAT_COLOR_SZ_I8_A8R8G8B8;
            t->minFilter = t->magFilter = FILTER_LINEAR;
            t->mem = (u8*)nv2ahw::alloc(256 * 256);
            if (!t->mem) {
                delete t;
                return NULL;
            }
            noteTexture(256 * 256, 256, 256);
            FieldTex e = {t, -1, 0};
            fieldTex.push_back(e);
            best = (int)fieldTex.size() - 1;
        }
        FieldTex& e = fieldTex[best];
        if (!swzReady) makeSwizzle();
        // Texture memory is write-combined: fast written in order, slow in
        // the swizzle's scattered order. So the frame is swizzled in normal
        // (cached) memory and copied across in one pass.
        if (swzScratch.size() != 256 * 256) swzScratch.resize(256 * 256);
        u8* m = &swzScratch[0];
        const int n = kFieldSize;
        for (int y = 0; y < 256; ++y) {
            const u8* row = f + (size_t)(y < n ? y : n - 1) * n;
            u32 sy = swzY[y];
            for (int x = 0; x < n; ++x) m[swzX[x] | sy] = row[x];
            u8 edge = row[n - 1];
            for (int x = n; x < 256; ++x) m[swzX[x] | sy] = edge;
        }
        memcpy(e.tex->mem, m, 256 * 256);
        e.frame = frame;
        e.used = frameNo;
        e.tex->palette = palette;
        if (boundTex == e.tex) texDirty = true;
        if (boundTex1 == e.tex) tex1Dirty = true;
        return e.tex;
    }
    bool drawSwirl(NvShader* s, const Vertex* verts, int count, BlendMode bm) {
        if (!haveEffects()) return false;
        bool splash = s->kind == NvShader::SPLASH;
        float c1[4], c2[4], c3[4];
        for (int i = 0; i < 4; ++i) {
            c1[i] = s->get("colour_1", i, 0.0f);
            c2[i] = s->get("colour_2", i, 0.0f);
            c3[i] = s->get("colour_3", i, 0.0f);
        }
        float time = s->get("time", 0, 0.0f);
        float fieldTime;
        u64 rampKey = splash ? 0x5B1A5Bull : 0xBAC6ull;
        for (int i = 0; i < 4; ++i) {
            rampKey = mixKey(rampKey, c1[i]);
            rampKey = mixKey(rampKey, c2[i]);
            if (!splash) rampKey = mixKey(rampKey, c3[i]);
        }
        SwirlFn fn;
        fn.splash = splash;
        fn.w = (float)targetWidth();
        fn.h = (float)targetHeight();
        fn.half = fieldHalf;
        fn.size = (float)kFieldSize / 256.0f;   // swizzled textures take 0-1 coordinates
        fn.time = time;
        fn.spinTime = s->get("spin_time", 0, 0.0f);
        fn.spinAmount = s->get("spin_amount", 0, 0.0f);
        fn.vortSpeed = s->get("vort_speed", 0, 0.0f);
        fn.vortOffset = s->get("vort_offset", 0, 0.0f);
        if (splash) {
            float mid = s->get("mid_flash", 0, 0.0f);
            // the smoke's phase: speed = time x 6 x vort_speed + offset +
            // 1033, and a field frame t has phase about t x 2
            fieldTime = (time * 6.0f * fn.vortSpeed + fn.vortOffset + 1033.0f) * 0.5f;
            rampKey = mixKey(mixKey(rampKey, floorf(time * 20.0f)), mid);  // the ramp moves with time
            nv2afx::splashRamp(c1, c2, time, mid, fieldMax, ramp);
        } else {
            float contrast = s->get("contrast", 0, 1.0f);
            rampKey = mixKey(mixKey(rampKey, contrast), fn.spinAmount);
            nv2afx::backgroundRamp(c1, c2, c3, contrast, fn.spinAmount, fieldMax, ramp);
            fieldTime = time;  // speed = time x 2
        }
        float pos = fmodf(fieldTime, fieldLoop);
        if (pos < 0) pos += fieldLoop;
        pos *= fieldFps;
        int f0 = (int)pos % field.count, f1 = (f0 + 1) % field.count;
        float frac = pos - floorf(pos);
        for (int k = 1; k <= 3; ++k) field.want((f1 + k) % field.count);
        uint32_t palette = paletteFor(rampKey);
        if (!palette) return false;
        NvTexture* ta = fieldTexture(f0, palette, 0);
        NvTexture* tb = fieldTexture(f1, palette, 1);
        if (!ta) return false;
        if (!tb) {
            tb = ta;
            frac = 0;
        }
        Box b = boxOf(verts, count);
        buildGrid(b, gridLines(24, false), gridLines(18, false), fn);
        setStages(2);
        setLayout(kDwordsPerVertex2);
        setComb(COMB_LERP);
        bindTexture(ta);
        bindTexture1(tb);
        setBlend((int)bm);
        setC0(packArgb(0, 0, 0, frac));
        emitMesh(&mesh[0], (int)mesh.size());
        return true;
    }
    // Without the files: stage 4's plain colour.
    void drawSwirlColour(NvShader* s, const Vertex* verts, int count, BlendMode bm) {
        float c[3];
        for (int i = 0; i < 3; ++i) {
            float c1 = s->get("colour_1", i, 0.0f), c2 = s->get("colour_2", i, 0.0f);
            c[i] = s->kind == NvShader::BACKGROUND ? 0.7f * c1 + 0.3f * c2 : 0.5f * (c1 + c2);
        }
        drawPlain(verts, count, white, bm, packArgb(c[0], c[1], c[2], 1.0f), COMB_MODULATE);
    }

    // Local 0-1 coordinates in a sprite from its atlas coordinates, as the
    // card shaders work them out (texture_details: the sprite's cell and its
    // size in pixels; image_details: the atlas size).
    struct Local {
        bool ok;
        float sx, sy, ox, oy;  // local = atlas uv x (sx, sy) - (ox, oy)
    };
    static Local localOf(const NvShader* s) {
        Local l;
        float iw = s->get("image_details", 0, 0.0f), ih = s->get("image_details", 1, 0.0f);
        float tx = s->get("texture_details", 0, 0.0f), ty = s->get("texture_details", 1, 0.0f);
        float tw = s->get("texture_details", 2, 0.0f), th = s->get("texture_details", 3, 0.0f);
        l.ok = iw > 0 && ih > 0 && tw > 0 && th > 0;
        if (!l.ok) {
            l.sx = l.sy = 1;
            l.ox = l.oy = 0;
            return l;
        }
        l.sx = iw / tw;
        l.sy = ih / th;
        l.ox = tx;
        l.oy = ty;
        return l;
    }

    // flame.fs: each flame coloured on the CPU from its streamed noise frame.
    void drawFlame(NvShader* s, const Vertex* verts, int count, BlendMode bm) {
        haveEffects();
        if (!flames.count) return;
        float amount = s->get("amount", 0, 0.0f);
        if (amount < 0.1f) return;
        float time = s->get("time", 0, 0.0f), id = s->get("id", 0, 0.0f);
        int frame = (int)floorf(time * flameFps + id * 37.0f) % flames.count;
        if (frame < 0) frame += flames.count;
        for (int k = 1; k <= 3; ++k) flames.want((frame + k) % flames.count);
        // A noise frame not read yet: the last one read for this flame (the
        // flame was skipped before, and flickered).
        int key_id = (int)floorf(id * 16.0f + 0.5f);
        const u8* noise = flames.get(frame);
        if (noise) {
            lastNoise[key_id].assign(noise, noise + kFlameSize * kFlameSize);
            lastNoiseFrame[key_id] = frame;
        } else if (!lastNoise[key_id].empty() || flames.readNow(frame, lastNoise[key_id])) {
            if (!lastNoiseFrame.count(key_id)) lastNoiseFrame[key_id] = frame;
            noise = &lastNoise[key_id][0];
            frame = lastNoiseFrame[key_id];
        }
        float c1[4], c2[4];
        for (int i = 0; i < 4; ++i) {
            c1[i] = s->get("colour_1", i, 1.0f);
            c2[i] = s->get("colour_2", i, 1.0f);
        }
        u64 key = mixKey(mixKey(mixKey(0xF1A3Eull, (float)frame), amount), id);
        for (int i = 0; i < 3; ++i) key = mixKey(mixKey(key, c1[i]), c2[i]);
        bool fresh;
        NvTexture* t = NULL;
        if (noise) {
            t = dynTexture(kFlameSize, kFlameSize, key, fresh);
            if (t && fresh) {
                pixels.resize(kFlameSize * kFlameSize);
                nv2afx::flame(noise, kFlameSize, kFlameSize, flameMax, amount, c1, c2, kFlameSize, kFlameSize, &pixels[0]);
                fillTexture(t, &pixels[0]);
            }
        }
        if (!t) return;  // its noise isn't read yet: skipped this frame
        t->minFilter = t->magFilter = FILTER_NEAREST;
        Local l = localOf(s);
        std::vector<Vertex> v(verts, verts + count);
        for (int i = 0; i < count; ++i) {
            v[i].u = v[i].u * l.sx - l.ox;
            v[i].v = v[i].v * l.sy - l.oy;
        }
        drawPlain(&v[0], count, t, bm, 0xFFFFFFFFu, COMB_MODULATE);
    }

    // CRT.fs on the canvas: the bulge and dark edge on a mesh, the tone curve
    // (contrast, scanlines and noise at their averages) in the combiners.
    struct CrtFn {
        nv2afx::Crt c;
        Box b;
        void operator()(float s, float t, MeshVertex& m) {
            float u, v, mask;
            nv2afx::crtPoint(c, s, t, u, v, mask);
            m.u = b.u0 + (b.u1 - b.u0) * u;
            m.v = b.v0 + (b.v1 - b.v0) * v;
            m.r *= mask;
            m.g *= mask;
            m.b *= mask;
        }
    };
    bool drawCrt(NvShader* s, const Vertex* verts, int count, NvTexture* t, BlendMode bm) {
        if (!t || !t->mem) return false;
        CrtFn fn;
        fn.c.distortion[0] = s->get("distortion_fac", 0, 1.0f);
        fn.c.distortion[1] = s->get("distortion_fac", 1, 1.0f);
        fn.c.scale[0] = s->get("scale_fac", 0, 1.0f);
        fn.c.scale[1] = s->get("scale_fac", 1, 1.0f);
        fn.c.feather = s->get("feather_fac", 0, 0.01f);
        fn.c.crtIntensity = s->get("crt_intensity", 0, 0.0f);
        fn.c.bloom = s->get("bloom_fac", 0, 0.0f);
        fn.c.noise = s->get("noise_fac", 0, 0.0f);
        float scale[3], bias[3];
        nv2afx::crtTone(fn.c, scale, bias);
        fn.b = boxOf(verts, count);
        buildGrid(fn.b, gridLines(16, true), gridLines(12, true), fn);
        float tw = (float)t->width, th = (float)t->height;
        for (size_t i = 0; i < mesh.size(); ++i) {
            mesh[i].u *= tw;
            mesh[i].v *= th;
            mesh[i].u1 = mesh[i].v1 = 0;
        }
        setStages(1);
        setLayout(kDwordsPerVertex2);
        setComb(COMB_AFFINE);
        bindTexture(t);
        setBlend((int)bm);
        // out = 2 x (texture x C0 + expand(C1)): C0 = scale / 2, C1 = (bias / 2 + 1) / 2
        setC0(packArgb(scale[0] * 0.5f, scale[1] * 0.5f, scale[2] * 0.5f, 1));
        setC1(packArgb((bias[0] * 0.5f + 1) * 0.5f, (bias[1] * 0.5f + 1) * 0.5f, (bias[2] * 0.5f + 1) * 0.5f, 1));
        emitMesh(&mesh[0], (int)mesh.size());
        return true;
    }

    // The edition shaders: a pattern made on the CPU once a frame per edition
    // (from the first card's settings that frame), laid over each card in
    // its own 0-1 coordinates by the combiners.
    void drawEdition(NvShader* s, const Vertex* verts, int count, NvTexture* t, BlendMode bm, float fade) {
        if (!t || !t->mem) return;
        nv2afx::Pattern pat;
        const char* arg;
        switch (s->kind) {
        case NvShader::POLYCHROME: pat = nv2afx::POLYCHROME; arg = "polychrome"; break;
        case NvShader::HOLO: pat = nv2afx::HOLO; arg = "holo"; break;
        case NvShader::FOIL: pat = nv2afx::FOIL; arg = "foil"; break;
        case NvShader::DEBUFF: pat = nv2afx::DEBUFF; arg = "debuff"; break;
        default: pat = nv2afx::SHINE; arg = s->name.c_str(); break;
        }
        // The pattern's loop (made over the first frames it's drawn in), at
        // this card's own value.
        LoopPattern& lp = loopPattern(pat);
        if (!lp.tex || lp.made == 0) {
            drawPlain(verts, count, t, bm, 0xFFFFFFFFu, COMB_MODULATE, fade);
            return;
        }
        int frame = nv2afx::loopFrame(s->get(arg, 0, 0.0f), lp.frames);
        if (frame >= lp.made) frame = lp.made - 1;
        NvTexture* p = lp.tex;
        int pw = lp.w, ph = lp.h;
        float rowOffset = (float)(frame * (ph + 2) + 1);
        Local l = localOf(s);
        mesh.resize(count);
        for (int i = 0; i < count; ++i) {
            const Vertex& q = verts[i];
            MeshVertex& m = mesh[i];
            m.x = q.x; m.y = q.y;
            m.r = q.r; m.g = q.g; m.b = q.b; m.a = q.a * fade;
            m.u = q.u * t->width;
            m.v = q.v * t->height;
            m.u1 = (q.u * l.sx - l.ox) * pw;
            m.v1 = (q.v * l.sy - l.oy) * ph + rowOffset;
        }
        setStages(2);
        setLayout(kDwordsPerVertex2);
        bindTexture(t);
        bindTexture1(p);
        setBlend((int)bm);
        if (pat == nv2afx::POLYCHROME) {
            setComb(COMB_LUMA);
            setC0(packArgb(0.30f, 0.59f, 0.11f, 1));
        } else if (pat == nv2afx::DEBUFF) {
            setComb(COMB_TINT);
            setC0(packArgb(0.30f, 0.59f, 0.11f, 1));
        } else {
            setComb(COMB_ADD_PATTERN);
            setC0(pat == nv2afx::HOLO ? packArgb(0.65f, 0.65f, 0.65f, 1) : 0xFFFFFFFFu);
            setC1(0xFFFFFFFFu);
        }
        emitMesh(&mesh[0], count);
    }

    // The negative setup brings its own constants (kInvertComb).
    void drawNegative(const Vertex* verts, int count, NvTexture* t, BlendMode bm, float fade) {
        if (!t || !t->mem) return;
        setStages(1);
        setLayout(kDwordsPerVertex);
        setComb(COMB_INVERT);
        bindTexture(t);
        setBlend((int)bm);
        emit(verts, count, (float)t->width, (float)t->height, fade);
    }

    // vortex.fs (a vertex shader: the cards drawn into the swirl at the
    // start, and the card that grows to fill the screen when a run starts)
    // turns each corner about the screen's centre, more the nearer it is.
    // LÖVE 11 hands sprites' corners to the shader already in screen
    // pixels (it batches them), so the twist is worked out on those.
    void drawVortex(NvShader* s, const Vertex* verts, int count, NvTexture* t, BlendMode bm, float fade) {
        if (!t || !t->mem || count < 3) return;
        float amt = s->get("vortex_amt", 0, 0.0f);
        float sw = (float)targetWidth(), sh = (float)targetHeight(), diag = sqrtf(sw * sw + sh * sh);
        float radius0 = 1.6f - 0.05f * amt, turn = 0.5f + 0.15f * amt, aspect = sw / sh;
        std::vector<Vertex> v(verts, verts + count);
        for (int i = 0; i < count; ++i) {
            float ux = (verts[i].x - 0.5f * sw) / diag, uy = (verts[i].y - 0.5f * sh) / diag;
            float len = sqrtf(ux * ux * aspect * aspect + uy * uy);
            // smoothstep(radius0, 0, len)
            float k = radius0 > 0 ? 1.0f - len / radius0 : (len <= 0 ? 1.0f : 0.0f);
            k = k < 0 ? 0 : (k > 1 ? 1 : k);
            float sm = k * k * (3 - 2 * k);
            float angle = atan2f(uy, ux) + turn * sm, r = sqrtf(ux * ux + uy * uy);
            v[i].x = r * cosf(angle) * diag + 0.5f * sw;
            v[i].y = r * sinf(angle) * diag + 0.5f * sh;
        }
        drawPlain(&v[0], count, t, bm, 0xFFFFFFFFu, COMB_MODULATE, fade);
    }

    // An edition's pattern loop: nv2afx::patternLoopFrame's frames stacked in
    // one texture, each with a copy of its first and last rows around it
    // (so filtering at a card's top and bottom edges doesn't reach the next
    // frame). Made a frame at a time, one each frame the edition is drawn;
    // until it's done the cards use the nearest frame there is.
    LoopPattern& loopPattern(nv2afx::Pattern pat) {
        LoopPattern& lp = loops[pat];
        if (!lp.tex && !lp.failed) {
            lp.frames = pat == nv2afx::DEBUFF ? 1 : kLoopFrames;
            lp.w = pat == nv2afx::DEBUFF ? kPatternW * 2 : kPatternW;  // the cross is a thin line
            lp.h = pat == nv2afx::DEBUFF ? kPatternH * 2 : kPatternH;
            makingEffect = true;
            lp.tex = (NvTexture*)createTexture(lp.w, lp.frames * (lp.h + 2), NULL, false);
            makingEffect = false;
            if (!lp.tex) {
                lp.failed = true;
                plat::log("[nv2a] no memory for an edition pattern loop: drawn without it");
                return lp;
            }
            lp.tex->format = NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_A8R8G8B8;
            lp.tex->minFilter = lp.tex->magFilter = FILTER_LINEAR;
        }
        if (lp.tex && lp.made < lp.frames && lp.builtIn != frameNo) {
            lp.builtIn = frameNo;
            double t0 = plat::getTime();
            size_t n = (size_t)lp.w * lp.h;
            pixels.resize(n * 2);
            nv2afx::patternLoopFrame(pat, lp.made, lp.frames, lp.w, lp.h, &pixels[0], &pixels[n]);
            u8* base = lp.tex->mem + (size_t)lp.made * (lp.h + 2) * lp.tex->pitch;
            size_t row = (size_t)lp.w * 4;
            memcpy(base, &pixels[0], row);
            for (int y = 0; y < lp.h; ++y) memcpy(base + (size_t)(y + 1) * lp.tex->pitch, &pixels[(size_t)y * lp.w], row);
            memcpy(base + (size_t)(lp.h + 1) * lp.tex->pitch, &pixels[(size_t)(lp.h - 1) * lp.w], row);
            lp.buildSeconds += plat::getTime() - t0;
            if (boundTex1 == lp.tex) tex1Dirty = true;
            if (++lp.made == lp.frames)
                plat::log("[nv2a] edition pattern %d: %d frames made in %.0f ms, %.0f KB", (int)pat, lp.frames,
                          lp.buildSeconds * 1000.0, lp.tex->pitch * (double)lp.tex->height / 1024.0);
        }
        return lp;
    }

    // Mesh vertices (texture coordinates already in texels).
    void emitMesh(const MeshVertex* v, int count) {
        const int kChunk = 204;  // 2040 dwords a method
        uint32_t* p = begin(2);
        p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_TRIANGLES);
        end(p);
        for (int i = 0; i < count; i += kChunk) {
            int n = count - i < kChunk ? count - i : kChunk;
            p = begin(1 + n * kDwordsPerVertex2);
            *p++ = headerNonInc(NV097_INLINE_ARRAY, (uint32_t)(n * kDwordsPerVertex2));
            float* f = (float*)p;
            for (int j = 0; j < n; ++j) {
                const MeshVertex& q = v[i + j];
                f[0] = q.x; f[1] = q.y;
                f[2] = q.r; f[3] = q.g; f[4] = q.b; f[5] = q.a;
                f[6] = q.u; f[7] = q.v; f[8] = q.u1; f[9] = q.v1;
                f += kDwordsPerVertex2;
            }
            end(p + n * kDwordsPerVertex2);
        }
        p = begin(2);
        p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_END);
        end(p);
    }

    // The triangles, as inline vertex data between BEGIN and END.
    void emit(const Vertex* v, int count, float tw, float th, float fade) {
        const int kChunk = 252;  // vertices per method (2016 dwords; the limit is 2047)
        uint32_t* p = begin(2);
        p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_TRIANGLES);
        end(p);
        for (int i = 0; i < count; i += kChunk) {
            int n = count - i < kChunk ? count - i : kChunk;
            p = begin(1 + n * kDwordsPerVertex);
            *p++ = headerNonInc(NV097_INLINE_ARRAY, (uint32_t)(n * kDwordsPerVertex));
            float* f = (float*)p;
            for (int j = 0; j < n; ++j) {
                const Vertex& q = v[i + j];
                f[0] = q.x;
                f[1] = q.y;
                f[2] = q.r;
                f[3] = q.g;
                f[4] = q.b;
                f[5] = q.a * fade;
                f[6] = q.u * tw;
                f[7] = q.v * th;
                f += kDwordsPerVertex;
            }
            end(p + n * kDwordsPerVertex);
        }
        p = begin(2);
        p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_END);
        end(p);
    }
};

}  // namespace

Device* createDevice() { return new NV2ADevice; }

}  // namespace gfx

// ------------------------------------------------------------------ console
#ifndef B360_NV2A_SIM
#include <xboxkrnl/xboxkrnl.h>

namespace plat {
void screenLogOff(void (*showTextScreen)());
}

namespace gfx {
namespace nv2ahw {
void* alloc(size_t bytes) {
    return MmAllocateContiguousMemoryEx(bytes, 0, 0x03FFAFFF, 0, PAGE_READWRITE | PAGE_WRITECOMBINE);
}
void release(void* p) {
    if (p) MmFreeContiguousMemory(p);
}
uint32_t gpuAddress(const void* p) { return (uint32_t)(uintptr_t)p & 0x03FFFFFF; }
void takeScreen() { plat::screenLogOff(pb_show_debug_screen); }
}  // namespace nv2ahw
}  // namespace gfx
#endif
