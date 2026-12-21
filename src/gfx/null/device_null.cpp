// Null rendering backend: accepts everything, draws nothing. Used for
// big-endian (PowerPC under qemu) test builds where no GPU API exists. It
// still runs the HLSL translator on every shader so translation problems
// show up in those builds.
#include "../device.h"

#include <stdlib.h>
#include <string.h>
#include "../shader_translate.h"
#include "../../platform/platform.h"

namespace gfx {

namespace {

// B360_DRAW_HASH=1: an FNV-1a hash of everything drawn each frame (vertices,
// textures, shaders with their uniform values, blend modes, targets,
// scissors, clears), logged as "[drawhash] frame hash draws" at present():
// for checking that native drawing code draws exactly what the game's Lua
// does.
bool g_hashOn = false;
unsigned g_hash = 2166136261u;
int g_draws = 0, g_frame = 0, g_serial = 0;
void hashBytes(const void* p, size_t n) {
    const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < n; ++i) g_hash = (g_hash ^ b[i]) * 16777619u;
}
void hashInt(int v) { hashBytes(&v, sizeof v); }

class NullTexture : public Texture {
public:
    int serial;
    NullTexture() : serial(++g_serial) {}
};

class NullShader : public Shader {
public:
    int serial;
    std::vector<std::vector<float> > vals;
    NullShader() : serial(++g_serial) {}
    virtual void setUniform(int i, const float* v, int n) {
        if (!g_hashOn) return;
        if ((int)vals.size() <= i) vals.resize(i + 1);
        vals[i].assign(v, v + n);
    }
    virtual void setUniformTexture(int i, Texture* t) {
        if (!g_hashOn) return;
        if ((int)vals.size() <= i) vals.resize(i + 1);
        vals[i].assign(1, (float)(t ? ((NullTexture*)t)->serial : 0));
    }
};

class NullDevice : public Device {
public:
    NullDevice() : w(0), h(0), interval(1), nextVblank(0), lastFlip(0) {
        const char* v = getenv("B360_NULL_VSYNC");
        vsync = v && strcmp(v, "1") == 0;
        const char* hv = getenv("B360_DRAW_HASH");
        g_hashOn = hv && strcmp(hv, "1") == 0;
    }
    virtual bool init(int width, int height) {
        w = width;
        h = height;
        return true;
    }
    virtual int width() const { return w; }
    virtual int height() const { return h; }
    virtual Texture* createTexture(int tw, int th, const u8*, bool) {
        NullTexture* t = new NullTexture;
        t->width = tw;
        t->height = th;
        return t;
    }
    virtual Texture* createRenderTarget(int tw, int th) {
        Texture* t = createTexture(tw, th, NULL, false);
        t->renderTarget = true;
        return t;
    }
    virtual void updateTexture(Texture*, int, int, int, int, const u8*) {}
    virtual void destroyTexture(Texture* t) { delete t; }
    virtual void setTextureParams(Texture* t, Filter mi, Filter ma, Wrap ws, Wrap wt) {
        t->minFilter = mi;
        t->magFilter = ma;
        t->wrapS = ws;
        t->wrapT = wt;
    }
    virtual Shader* createShader(const std::string& source, std::string& err) {
        (void)err;
        LoveShaderInfo info;
        analyzeLoveShader(source, info);
        std::vector<std::string> warnings;
        buildHLSLStage(source, info, true, &warnings);
        buildHLSLStage(source, info, false, &warnings);
        for (size_t i = 0; i < warnings.size(); ++i) plat::log("[null] shader warning: %s", warnings[i].c_str());
        NullShader* s = new NullShader;
        s->uniforms = info.uniforms;
        return s;
    }
    virtual void destroyShader(Shader* s) { delete s; }
    virtual void setRenderTarget(Texture* t) {
        if (!g_hashOn) return;
        hashInt(1);
        hashInt(t ? ((NullTexture*)t)->serial : 0);
    }
    virtual void clear(float r, float g, float b, float a) {
        if (!g_hashOn) return;
        float c[4] = {r, g, b, a};
        hashInt(2);
        hashBytes(c, sizeof c);
    }
    virtual void setScissor(bool on, int x, int y, int sw, int sh) {
        if (!g_hashOn) return;
        int v[6] = {3, on ? 1 : 0, x, y, sw, sh};
        hashBytes(v, sizeof v);
    }
    virtual void setColorMask(bool r, bool g, bool b, bool a) {
        if (!g_hashOn) return;
        int v[5] = {4, r, g, b, a};
        hashBytes(v, sizeof v);
    }
    virtual void drawTriangles(const Vertex* verts, int count, Texture* tex, Shader* sh, BlendMode blend) {
        if (!g_hashOn) return;
        ++g_draws;
        hashInt(5);
        hashInt(count);
        hashBytes(verts, sizeof(Vertex) * count);
        hashInt(tex ? ((NullTexture*)tex)->serial : 0);
        hashInt((int)blend);
        NullShader* ns = (NullShader*)sh;
        hashInt(ns ? ns->serial : 0);
        if (ns)
            for (size_t i = 0; i < ns->vals.size(); ++i) {
                hashInt((int)i);
                if (!ns->vals[i].empty()) hashBytes(&ns->vals[i][0], ns->vals[i].size() * sizeof(float));
            }
    }
    // B360_NULL_VSYNC=1 emulates a 60 Hz display (present() waits for the
    // next vblank, or the one after at interval 2), for testing frame pacing.
    virtual void present() {
        if (g_hashOn) {
            plat::log("[drawhash] %d %08x %d", ++g_frame, g_hash, g_draws);
            g_hash = 2166136261u;
            g_draws = 0;
        }
        if (!vsync) return;
        const double period = 1.0 / 60.0;
        double now = plat::getTime();
        if (nextVblank == 0) nextVblank = now;
        double target = lastFlip + interval * period;
        while (nextVblank < now || nextVblank < target - 0.0001) nextVblank += period;
        plat::sleep(nextVblank - now);
        lastFlip = nextVblank;
    }
    virtual bool setPresentInterval(int n) {
        interval = n;
        return vsync;
    }
    virtual const char* rendererName() const { return "null"; }

private:
    int w, h;
    bool vsync;
    int interval;
    double nextVblank, lastFlip;
};

}  // namespace

Device* createDevice() { return new NullDevice; }

}  // namespace gfx
