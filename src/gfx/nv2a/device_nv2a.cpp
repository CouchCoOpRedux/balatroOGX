// NV2A renderer for the original Xbox (stage 4: the basics).
//
// Draws love.graphics' triangle lists (device.h) through nxdk's pbkit:
//
//  - Vertices go straight into the push buffer as inline arrays: position
//    (pixels), colour, texture coordinate (in texels: linear textures use
//    unnormalised coordinates). A three-instruction vertex program passes
//    them through; with a two-component position the GPU fills in z = 0 and
//    w = 1, so the position is already the screen position.
//  - Textures are linear (not swizzled) A8B8G8R8, which is the RGBA byte order
//    love.graphics hands over, so uploads are plain row copies.
//  - Two register-combiner stages compute texture * vertex colour * C0, where
//    C0 is white for ordinary drawing and stands in for the simplest parts of
//    Balatro's shaders (card shadows, the plain background colour).
//  - Canvases are pbkit's extra frame buffers (Balatro draws into one
//    screen-sized canvas, G.CANVAS). They are sampled as X8R8G8B8, i.e. opaque:
//    the NV2A has one blend function for colour and alpha, so a canvas's alpha
//    channel doesn't come out as LÖVE's would, and Balatro's canvas is opaque.
//
// Balatro's GLSL shaders (editions, the swirling background, the CRT pass,
// flames) are stage 6; until then each draws as described in shaderKind().
#include "../device.h"
#include "nv2a_hw.h"
#include "../shader_translate.h"
#include "../../platform/platform.h"

#include <math.h>
#include <string.h>
#include <vector>

namespace gfx {
namespace {

// MOV o[HPOS], v[0]; MOV o[COL0], v[3]; MOV o[TEX0], v[9]
// (cgc -profile vp20 + nxdk's vp20compiler; source in docs/OGX.md).
const uint32_t kVertexProgram[] = {
    0x00000000, 0x0020001b, 0x0836106c, 0x2070f800,
    0x00000000, 0x0020061b, 0x0836106c, 0x2070f818,
    0x00000000, 0x0020121b, 0x0836106c, 0x2070f849,
};

// Vertex attribute slots (NV2A order) and the inline vertex layout.
const int kAttrPosition = 0;
const int kAttrDiffuse = 3;
const int kAttrTex0 = 9;
const int kDwordsPerVertex = 8;  // x y | r g b a | u v

// Register combiner sources (NV2A encoding).
const uint32_t kSrcZero = 0x0, kSrcC0 = 0x1, kSrcDiffuse = 0x4, kSrcTex0 = 0x8, kSrcSpare0 = 0xC;
const uint32_t kAlpha = 0x10;  // take the alpha channel

const uint32_t kExtraBuffers = 1;          // canvases: Balatro draws into one, G.CANVAS
const uint32_t kPushBufferSize = 1 << 20;  // power of two; a busy frame uses ~300 KB
// Reset to the push buffer's start mid-frame before it can overflow.
const uint32_t kPushBufferBudget = (kPushBufferSize / 4) - 32 * 1024;

uint32_t align(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

uint32_t packArgb(float r, float g, float b, float a) {
    float c[4] = {a, r, g, b};
    uint32_t out = 0;
    for (int i = 0; i < 4; ++i) {
        float v = c[i] < 0 ? 0 : (c[i] > 1 ? 1 : c[i]);
        out = (out << 8) | (uint32_t)(v * 255.0f + 0.5f);
    }
    return out;
}

inline uint32_t header(uint32_t method, uint32_t count) { return (count << 18) | method; }
inline uint32_t headerNonInc(uint32_t method, uint32_t count) { return 0x40000000u | (count << 18) | method; }

class NvTexture : public Texture {
public:
    u8* mem;          // GPU-visible pixels (NULL: out of memory, not drawn)
    uint32_t pitch;   // bytes per row
    uint32_t format;  // NV097_SET_TEXTURE_FORMAT_COLOR_*
    int extra;        // pbkit extra buffer index for canvases, else -1
    bool renderable;
    NvTexture() : mem(NULL), pitch(0), format(0), extra(-1), renderable(false) {}
};

class NvShader : public Shader {
public:
    enum Kind { UNKNOWN, PLAIN, DISSOLVE, BACKGROUND, SPLASH, FLASH, HIDDEN };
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

// How a Balatro shader draws until stage 6.
NvShader::Kind shaderKind(const NvShader* s) {
    const std::string& n = s->name;
    if (n == "background") return NvShader::BACKGROUND;  // the plain colour
    if (n == "splash") return NvShader::SPLASH;          // the plain colour
    if (n == "flash") return NvShader::FLASH;            // white, fading in and out
    if (n == "flame") return NvShader::HIDDEN;           // not drawn
    // Cards and their editions share dissolve_mask(): shadows, burning away.
    if (s->find("shadow") >= 0) return NvShader::DISSOLVE;
    return NvShader::PLAIN;                              // as without a shader
}

class NV2ADevice : public Device {
public:
    NV2ADevice()
        : w(0), h(0), fbPitch(0), target(NULL), applied(NULL), targetApplied(false), boundTex(NULL),
          texDirty(true), blend(-1), c0(0), c0Valid(false), scissorOn(false), sx(0), sy(0), sw(0), sh(0),
          frameDwords(0), white(NULL), noCanvasLogged(false), texBytes(0), texPeak(0),
          texLogged(0), texCount(0) {
        for (uint32_t i = 0; i < kExtraBuffers; ++i) extraUsed[i] = false;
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
    virtual Texture* createTexture(int tw, int th, const u8* pixels, bool mipmaps) {
        (void)mipmaps;  // linear textures have no mipmaps
        NvTexture* t = new NvTexture;
        t->width = tw;
        t->height = th;
        t->format = NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_A8B8G8R8;
        t->pitch = align((uint32_t)tw * 4, 64);
        t->mem = (u8*)nv2ahw::alloc((size_t)t->pitch * (th > 0 ? th : 1));
        if (t->mem) noteTexture((size_t)t->pitch * (th > 0 ? th : 1), tw, th);
        if (!t->mem) {
            // The core frees what it can and tries again, then reports it.
            plat::log("[nv2a] no memory for a %dx%d texture (%.1f MB of textures in use)", tw, th,
                      texBytes / 1048576.0);
            delete t;
            return NULL;
        }
        if (pixels) {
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
        for (int r = 0; r < th; ++r)
            memcpy(t->mem + (size_t)(y + r) * t->pitch + (size_t)x * 4, pixels + (size_t)r * tw * 4, (size_t)tw * 4);
        if (boundTex == t) texDirty = true;
    }

    virtual void destroyTexture(Texture* tex) {
        NvTexture* t = (NvTexture*)tex;
        if (!t) return;
        if (target == t) setRenderTarget(NULL);
        if (applied == t) targetApplied = false;
        if (boundTex == t) { boundTex = NULL; texDirty = true; }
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
    virtual void drawTriangles(const Vertex* verts, int count, Texture* tex, Shader* shader, BlendMode bm) {
        if (count < 3 || scissorEmpty()) return;
        if (!applyTarget()) return;
        NvTexture* t = (NvTexture*)tex;
        uint32_t k = 0xFFFFFFFFu;  // C0
        if (shader) {
            NvShader* s = (NvShader*)shader;
            if (s->kind == NvShader::UNKNOWN) {
                s->kind = shaderKind(s);
                static const char* const kKinds[] = {"?", "plain", "dissolve", "background colour", "splash colour", "white flash", "hidden"};
                plat::log("[nv2a] shader %s: drawn as %s (stage 4)", s->name.c_str(), kKinds[s->kind]);
            }
            switch (s->kind) {
            case NvShader::HIDDEN:
                return;
            case NvShader::DISSOLVE: {
                float d = s->get("dissolve", 0, 0.0f);
                bool shadow = s->get("shadow", 0, 0.0f) != 0.0f;
                float fade = d > 0.01f ? 1.0f - d : 1.0f;
                if (fade <= 0.001f) return;
                k = shadow ? packArgb(0, 0, 0, 0.3f * fade) : packArgb(1, 1, 1, fade);
                break;
            }
            case NvShader::BACKGROUND:
            case NvShader::SPLASH: {
                float c[3];
                for (int i = 0; i < 3; ++i) {
                    float c1 = s->get("colour_1", i, 0.0f), c2 = s->get("colour_2", i, 0.0f);
                    c[i] = s->kind == NvShader::BACKGROUND ? 0.7f * c1 + 0.3f * c2 : 0.5f * (c1 + c2);
                }
                k = packArgb(c[0], c[1], c[2], 1.0f);
                t = white;
                break;
            }
            case NvShader::FLASH: {
                // flash.fs's white-out at the end of the splash, taken a third
                // of the way out from the centre (its small early glow at the
                // very centre is left out).
                float time = s->get("time", 0, 0.0f), mid = s->get("mid_flash", 0, 0.0f);
                float glow = time > 11.0f ? (time - 11.0f) * (time - 11.0f) - 1.5f : 0.0f;
                float a = mid * (glow < 1.0f ? glow : 1.0f);
                if (a <= 0.001f) return;
                k = packArgb(1, 1, 1, a);
                t = white;
                break;
            }
            default:
                break;
            }
        }
        if (!t || !t->mem) return;
        bindTexture(t);
        setBlend((int)bm);
        setC0(k);
        emit(verts, count, (float)t->width, (float)t->height);
    }

    virtual void present() {
        if (targetApplied && applied && applied->renderable) flushTarget();
        while (pb_finished()) {
        }
        pb_reset();
        frameDwords = 0;
        // pb_finished() points drawing at the next back buffer.
        applied = NULL;
        targetApplied = true;
        reapplyAfterTarget();
        collectGarbage();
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
            pb_reset();
            frameDwords = 0;
        }
        frameDwords += n;
        return pb_begin();
    }
    void end(uint32_t* p) { pb_end(p); }

    void waitIdle() {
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

        // Vertex layout: only position, diffuse and texture 0.
        p = begin(17);
        *p++ = header(NV097_SET_VERTEX_DATA_ARRAY_FORMAT, 16);
        for (int i = 0; i < 16; ++i) {
            uint32_t size = i == kAttrPosition ? 2 : i == kAttrDiffuse ? 4 : i == kAttrTex0 ? 2 : 0;
            uint32_t stride = size ? kDwordsPerVertex * 4 : 0;
            *p++ = NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F | (size << 4) | (stride << 8);
        }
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

        // Texture stage 0 samples a 2D texture; stages 1-3 are off.
        p = begin(10);
        p = pb_push1(p, NV097_SET_SHADER_STAGE_PROGRAM, NV097_SET_SHADER_STAGE_PROGRAM_STAGE0_2D_PROJECTIVE);
        p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0 + 1 * 64, 0);
        p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0 + 2 * 64, 0);
        p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0 + 3 * 64, 0);
        end(p);

        // Combiners. Stage 0: spare0 = tex0 * diffuse. Stage 1: spare0 *= C0.
        // Final: out.rgb = spare0.rgb, out.a = spare0.a.
        uint32_t ab = kSrcZero;  // C and D inputs: zero
        uint32_t icwColor0 = (kSrcTex0 << 24) | (kSrcDiffuse << 16) | (ab << 8) | ab;
        uint32_t icwAlpha0 = ((kSrcTex0 | kAlpha) << 24) | ((kSrcDiffuse | kAlpha) << 16);
        uint32_t icwColor1 = (kSrcSpare0 << 24) | (kSrcC0 << 16);
        uint32_t icwAlpha1 = ((kSrcSpare0 | kAlpha) << 24) | ((kSrcC0 | kAlpha) << 16);
        uint32_t ocw = kSrcSpare0 << 4;  // A*B -> spare0
        p = begin(24);
        p = pb_push1(p, NV097_SET_COMBINER_CONTROL, 2);  // two stages, one C0 for all
        p = pb_push2(p, NV097_SET_COMBINER_COLOR_ICW, icwColor0, icwColor1);
        p = pb_push2(p, NV097_SET_COMBINER_ALPHA_ICW, icwAlpha0, icwAlpha1);
        p = pb_push2(p, NV097_SET_COMBINER_COLOR_OCW, ocw, ocw);
        p = pb_push2(p, NV097_SET_COMBINER_ALPHA_OCW, ocw, ocw);
        p = pb_push1(p, NV097_SET_COMBINER_SPECULAR_FOG_CW0, kSrcSpare0);  // A=B=C=0, D=spare0
        p = pb_push1(p, NV097_SET_COMBINER_SPECULAR_FOG_CW1, (kSrcSpare0 | kAlpha) << 8);  // G=spare0.a
        end(p);
        c0Valid = false;
        blend = -1;
        texDirty = true;
    }

    void bindTexture(NvTexture* t) {
        if (t == boundTex && !texDirty) return;
        boundTex = t;
        texDirty = false;
        uint32_t format = 1 /* context DMA A */ | NV097_SET_TEXTURE_FORMAT_BORDER_SOURCE |
                          (2u << 4) /* 2D */ | (t->format << 8) | (1u << 16) /* one level */;
        uint32_t filterMin = t->minFilter == FILTER_NEAREST ? 1 : 2;
        uint32_t filterMag = t->magFilter == FILTER_NEAREST ? 1 : 2;
        uint32_t* p = begin(16);
        p = pb_push1(p, NV097_SET_TEXTURE_OFFSET, nv2ahw::gpuAddress(t->mem));
        p = pb_push1(p, NV097_SET_TEXTURE_FORMAT, format);
        p = pb_push1(p, NV097_SET_TEXTURE_ADDRESS, 0x00030303);  // clamp to edge
        p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0, NV097_SET_TEXTURE_CONTROL0_ENABLE | NV097_SET_TEXTURE_CONTROL0_MAX_LOD_CLAMP);
        p = pb_push1(p, NV097_SET_TEXTURE_CONTROL1, t->pitch << 16);
        p = pb_push1(p, NV097_SET_TEXTURE_FILTER, (filterMag << 24) | (filterMin << 16) | 0x2000);
        p = pb_push1(p, NV097_SET_TEXTURE_IMAGE_RECT, ((uint32_t)t->width << 16) | (uint32_t)t->height);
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

    // The triangles, as inline vertex data between BEGIN and END.
    void emit(const Vertex* v, int count, float tw, float th) {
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
                f[5] = q.a;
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
