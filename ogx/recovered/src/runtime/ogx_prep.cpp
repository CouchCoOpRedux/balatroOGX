// First start on the original Xbox: game/ogx/ from the unpacked game (see
// ogx_prep.h). Formats are those device_nv2a.cpp and l_audio.cpp read, and
// that tools/ogx/*.py wrote before this ran on the console.
#if defined(B360_OGX_AUDIO)

#include "ogx_prep.h"
#include "../platform/platform.h"

#include <math.h>
#include <string.h>
#if defined(__SSE_MATH__)
#include <xmmintrin.h>
#endif
#include <algorithm>
#include <vector>

#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

namespace rt {
namespace ogxprep {

namespace {

const double kPi = 3.14159265358979323846;

std::string ogxPath(const char* name) { return plat::joinPath(plat::sourceRoot(), std::string("ogx/") + name); }
std::string soundPath(const std::string& name) {
    return plat::joinPath(plat::sourceRoot(), "resources/sounds/" + name + ".ogg");
}

std::string fmt(const char* f, int a, int b) {
    char buf[96];
    snprintf(buf, sizeof(buf), f, a, b);
    return buf;
}

void put32(u8* p, u32 v) {
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}
void putF(u8* p, float f) {
    u32 v;
    memcpy(&v, &f, 4);
    put32(p, v);
}

// A file written from the start, then appended to in large pieces.
class Writer {
public:
    bool start(const std::string& p, const void* head, size_t size) {
        path = p;
        buf.clear();
        return plat::fileWrite(path, head, size, false);
    }
    void add(const void* d, size_t n) { buf.insert(buf.end(), (const u8*)d, (const u8*)d + n); }
    bool flush(bool all) {
        if (buf.empty() || (!all && buf.size() < (1u << 19))) return true;
        bool ok = plat::fileWrite(path, &buf[0], buf.size(), true);
        buf.clear();
        return ok;
    }
    std::string path;

private:
    std::vector<u8> buf;
};

// An Ogg Vorbis file from the game, decoded a piece at a time.
class Ogg {
public:
    Ogg() : v(NULL), channels(0), frames(0) {}
    ~Ogg() { close(); }
    bool open(const std::string& path) {
        close();
        if (!plat::fileRead(path, data) || data.empty()) return false;
        int err = 0;
        v = stb_vorbis_open_memory(&data[0], (int)data.size(), &err, NULL);
        if (!v) return false;
        stb_vorbis_info info = stb_vorbis_get_info(v);
        channels = info.channels;
        frames = (int)stb_vorbis_stream_length_in_samples(v);
        return channels > 0;
    }
    void close() {
        if (v) stb_vorbis_close(v);
        v = NULL;
        std::vector<u8>().swap(data);
    }
    // Up to n stereo frames as int16 (0 at the end; a mono file in both).
    int shorts(short* out, int n) { return stb_vorbis_get_samples_short_interleaved(v, 2, out, n * 2); }
    // Up to n frames, the channels averaged (0 at the end).
    int mono(float* out, int n) {
        // (asked for two channels, stb_vorbis puts a mono file's sound in
        // the left one only)
        float tmp[2 * 1024];
        int ch = channels >= 2 ? 2 : 1;
        int done = 0;
        while (done < n) {
            int want = std::min(1024, n - done);
            int got = stb_vorbis_get_samples_float_interleaved(v, ch, tmp, want * ch);
            if (got <= 0) break;
            for (int i = 0; i < got; ++i) out[done + i] = ch == 2 ? 0.5f * (tmp[2 * i] + tmp[2 * i + 1]) : tmp[i];
            done += got;
        }
        return done;
    }
    stb_vorbis* v;
    int channels, frames;

private:
    std::vector<u8> data;
};

// Nearest whole number (the default rounding). nxdk's clang does float
// maths with SSE (the Pentium III has it for single precision) but calls a
// library lrintf instead of using the one instruction.
inline long roundNear(float x) {
#if defined(__SSE_MATH__)
    return _mm_cvtss_si32(_mm_set_ss(x));
#else
    return lrintf(x);
#endif
}

// Windowed-sinc (Kaiser) resampling of a whole mono buffer, polyphase for
// rational ratios: out[j] samples the input at j * inRate / outRate.
double besselI0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 30; ++k) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}
int gcd(int a, int b) { return b ? gcd(b, a % b) : a; }

void resample(const std::vector<float>& in, int inRate, int outRate, std::vector<short>& out) {
    int g = gcd(inRate, outRate), up = outRate / g, down = inRate / g;  // out j at input j*down/up
    double fc = 0.5 * 0.97 * std::min(1.0, (double)outRate / inRate);  // cycles per input sample
    int half = (int)ceil(16.0 / (2 * fc));
    int taps = 2 * half;
    const double beta = 8.0, norm = besselI0(beta);
    std::vector<float> table((size_t)up * taps);
    for (int ph = 0; ph < up; ++ph) {
        double frac = (double)ph / up;  // input position's fraction
        double sum = 0;
        for (int k = 0; k < taps; ++k) {
            double t = (k - half + 1) - frac;  // tap at input floor(x) + k - half + 1
            double s = t == 0 ? 2 * fc : sin(2 * kPi * fc * t) / (kPi * t);
            double r = t / (half + 1);
            double w = fabs(r) >= 1 ? 0 : besselI0(beta * sqrt(1 - r * r)) / norm;
            table[(size_t)ph * taps + k] = (float)(s * w);
            sum += s * w;
        }
        for (int k = 0; k < taps; ++k) table[(size_t)ph * taps + k] = (float)(table[(size_t)ph * taps + k] / sum);
    }
    size_t n = in.size();
    size_t m = (size_t)(((u64)n * up + down - 1) / down);
    out.resize(m);
    for (size_t j = 0; j < m; ++j) {
        u64 pos = (u64)j * down;
        long base = (long)(pos / up) - half + 1;
        const float* h = &table[(size_t)(pos % up) * taps];
        float acc = 0;
        if (base >= 0 && base + taps <= (long)n) {
            const float* x = &in[(size_t)base];
            for (int k = 0; k < taps; ++k) acc += x[k] * h[k];
        } else {
            for (int k = 0; k < taps; ++k) {
                long i = base + k;
                if (i >= 0 && i < (long)n) acc += in[(size_t)i] * h[k];
            }
        }
        float s = acc * 32768.0f;
        out[j] = (short)(s >= 32767.0f ? 32767 : (s <= -32768.0f ? -32768 : roundNear(s)));
    }
}

// IMA ADPCM as l_audio.cpp's decodeImaBlock reads it: per block of `align`
// bytes, the first sample and step index, then 4-bit codes, low nibble first.
// Each code is the one that brings the decoder closest to the sample.
const int kImaIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
const int kImaStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
    544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
    9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
const int kAlign = 1024, kPerBlock = 1 + (kAlign - 4) * 2;

void encodeIma(const std::vector<short>& s, std::vector<u8>& out) {
    size_t blocks = (s.size() + kPerBlock - 1) / kPerBlock;
    out.assign(blocks * kAlign, 0);
    int idx = 0;
    for (size_t b = 0; b < blocks; ++b) {
        u8* o = &out[b * kAlign];
        size_t first = b * kPerBlock;
        int pred = s[first];
        o[0] = (u8)pred;
        o[1] = (u8)(pred >> 8);
        o[2] = (u8)idx;
        for (int i = 1; i < kPerBlock && first + i < s.size(); ++i) {
            int target = s[first + i], step = kImaStep[idx];
            int best = 0, bestErr = 0x7fffffff, bestPred = pred;
            for (int code = 0; code < 16; ++code) {
                int diff = ((2 * (code & 7) + 1) * step) >> 3;
                int p = pred + ((code & 8) ? -diff : diff);
                p = p < -32768 ? -32768 : (p > 32767 ? 32767 : p);
                int err = abs(p - target);
                if (err < bestErr) {
                    bestErr = err;
                    best = code;
                    bestPred = p;
                }
            }
            pred = bestPred;
            idx += kImaIndex[best];
            idx = idx < 0 ? 0 : (idx > 88 ? 88 : idx);
            int at = 4 + (i - 1) / 2;
            o[at] |= (u8)((i - 1) & 1 ? best << 4 : best);
        }
    }
}

// sin and cos for the background and flames: reduced by whole multiples of
// pi to [-pi/2, pi/2], then a polynomial, with no branches (the paint loop's
// angles are random, so a branch would be mispredicted half the time). A
// good deal faster than the x87's fsin/fcos, and close enough: the PC bake
// used a graphics card's own sin and cos.
inline float fsin(float x) {
    long k = roundNear(x * 0.318309886f);  // x / pi
    float fk = (float)k;
    x = (x - fk * 3.140625f) - fk * 9.67653590e-4f;  // pi in two parts
    float x2 = x * x;
    float s = x * (1.0f + x2 * (-1.6666667e-1f + x2 * (8.3333310e-3f + x2 * (-1.9840874e-4f + x2 * 2.7525562e-6f))));
    return (k & 1) ? -s : s;
}
inline float fcos(float x) { return fsin(x + 1.57079633f); }

// Balatro's background paint loop (resources/shaders/background.fs) at two
// points of the square the swirl turns, before contrast and colour. Two at
// once: each point is a chain of 15 sines and cosines that wait on each
// other, and an out-of-order CPU (the Xbox's Pentium III is one) works on the
// second while the first waits.
void paintField2(float ux0, float ux1, float uy, float p1, float p2, float* out) {
    float x0 = ux0 * 30.0f, y0 = uy * 30.0f, x1 = ux1 * 30.0f, y1 = y0;
    float a0 = x0 + y0, b0 = a0, a1 = x1 + y1, b1 = a1;  // uv2
    for (int i = 0; i < 5; ++i) {
        float m0 = fsin(x0 > y0 ? x0 : y0), m1 = fsin(x1 > y1 ? x1 : y1);
        a0 += m0 + x0;
        b0 += m0 + y0;
        a1 += m1 + x1;
        b1 += m1 + y1;
        x0 += 0.5f * fcos(5.1123314f + 0.353f * b0 + p1);
        x1 += 0.5f * fcos(5.1123314f + 0.353f * b1 + p1);
        y0 += 0.5f * fsin(a0 - p2);
        y1 += 0.5f * fsin(a1 - p2);
        float c0 = fcos(x0 + y0) - fsin(x0 * 0.711f - y0);
        float c1 = fcos(x1 + y1) - fsin(x1 * 0.711f - y1);
        x0 -= c0;
        y0 -= c0;
        x1 -= c1;
        y1 -= c1;
    }
    out[0] = sqrtf(x0 * x0 + y0 * y0) * 0.035f;
    out[1] = sqrtf(x1 * x1 + y1 * y1) * 0.035f;
}

// Balatro's score flame noise (resources/shaders/flame.fs): the moving term
// B of one 60x60 frame at time t.
void flameNoise(float t, float id, float scale, float* out) {
    float upY = (float)(fmod(4.0 * t, 10000.0) - 5000.0 + fmod(1.781 * id, 1000.0));
    float speed = (float)(fmod(20.781 * id, 100.0) + sin(t + id) * cos(t * 0.151 + id));
    float sb = 0.931f * t;
    for (int py = 0; py < 60; ++py) {
        for (int px = 0; px < 60; ++px) {
            float fx = (px - 30) / 60.0f, fy = (py - 30) / 60.0f;  // floored uv
            float k = 0.01f * (fsin(-1.123f * fx + 0.2f * t) * fcos(5.3332f * fy + sb));
            float cx = fx + fx * k, cy = fy + fy * k;
            float sx = cx * scale, sy = cy * scale + upY;
            float s2x = 0, s2y = 0;
            for (int i = 0; i < 5; ++i) {
                float L = sqrtf(sx * sx + sy * sy);
                float q = 0.3f * (fcos(L * 0.411f) + 0.3344f * fsin(L) - 0.23f * fcos(L));
                float nx = s2x + sx + 0.05f * s2y + q, ny = s2y + sy + 0.05f * s2x + q;
                s2x = nx;
                s2y = ny;
                sx += 0.5f * fcos(fcos(s2y) + speed * 0.0812f) * fsin(3.22f + s2x - speed * 0.1531f);
                sy += 0.5f * fsin(-s2x * 1.21222f + 0.113785f * speed) * fcos(s2y * 0.91213f - 0.13582f * speed);
            }
            float dx = sx / scale * 5.0f, dy = (sy - upY) / scale * 5.0f;
            out[py * 60 + px] = sqrtf(dx * dx + dy * dy) + 0.1f * (sqrtf(cx * cx + cy * cy) - 0.5f);
        }
    }
}

// Background: 156 frames of 212x212 (a 26-second loop at 6 per second),
// each the average of 2x2 points (the PC bake used 4x4 of a finer grid).
const int kBgFrames = 156, kBgSize = 212, kBgSub = 2;
const float kBgFps = 6.0f, kBgLoop = 26.0f, kBgMax = 0.9f, kBgHalf = 0.61f;

// Flames: 480 frames at 30 per second, the last 60 faded into the first
// for a seamless 16-second loop; every other one kept (15 per second).
// The PC bake's id and time weren't kept; these give a loop of the same
// speed and brightness (frame-to-frame change 12.1 against its 11.8).
const int kFlLead = 60, kFlLoop = 480, kFlKeep = 2;
const float kFlFps = 30.0f, kFlMax = 4.0f;
const float kFlId = 2.0f, kFlScale = 8.0f, kFlT0 = 8.0f, kFlDt = 1.25f / 30.0f;

struct State {
    Step step;
    int index, count;
    Writer w;
    // music
    std::vector<Ogg*> stems;
    int frames, done;
    std::vector<std::string> names;
    // ambient and sfx
    Ogg ogg;
    std::vector<float> mono;
    std::vector<u8> sfxTable, sfxData;
    // flames
    std::vector<float> lead, frame, mixed;
    State() : step(MUSIC), index(0), count(0), frames(0), done(0) {}
    void freeStems() {
        for (size_t i = 0; i < stems.size(); ++i) delete stems[i];
        stems.clear();
    }
};

State g;

bool soundNames(const char* prefix, bool match, std::vector<std::string>& out, std::string& error) {
    std::vector<std::string> all;
    if (!plat::dirList(plat::joinPath(plat::sourceRoot(), "resources/sounds"), all)) {
        error = "The game's sounds are missing";
        return false;
    }
    out.clear();
    for (size_t i = 0; i < all.size(); ++i) {
        const std::string& n = all[i];
        if (n.size() < 5 || n.compare(n.size() - 4, 4, ".ogg") != 0) continue;
        std::string base = n.substr(0, n.size() - 4);
        bool music = base.compare(0, 5, "music") == 0, ambient = base.compare(0, 7, "ambient") == 0;
        bool is = prefix ? base.compare(0, strlen(prefix), prefix) == 0 : (!music && !ambient);
        if (is == match) out.push_back(base);
    }
    std::sort(out.begin(), out.end());
    return true;
}

bool writePcmHead(const std::string& path, u32 rate, u32 ch, u32 stems, u32 frames) {
    u8 head[32] = {'P', 'C', 'M', '2'};
    put32(head + 4, rate);
    put32(head + 8, ch);
    put32(head + 12, stems);
    put32(head + 16, frames);
    return g.w.start(path, head, sizeof(head));
}

bool beginMusic(std::string& error) {
    if (!soundNames("music", true, g.names, error)) return false;
    if (g.names.empty()) {
        error = "The game's music is missing";
        return false;
    }
    g.frames = 0;
    for (size_t i = 0; i < g.names.size(); ++i) {
        Ogg* o = new Ogg;
        g.stems.push_back(o);
        if (!o->open(soundPath(g.names[i]))) {
            error = "Couldn't read " + g.names[i] + ".ogg";
            return false;
        }
        g.frames = std::max(g.frames, o->frames);
    }
    g.done = 0;
    return writePcmHead(ogxPath("music.pcm"), 44100, 2, (u32)g.stems.size(), (u32)g.frames);
}

bool workMusic(std::string& error) {
    const int chunk = 8192;
    int stems = (int)g.stems.size();
    int n = std::min(chunk, g.frames - g.done);
    std::vector<short> one((size_t)n * 2), all((size_t)n * stems * 2, 0);
    for (int s = 0; s < stems; ++s) {
        int got = g.stems[s]->shorts(&one[0], n);
        for (int f = 0; f < got; ++f) {
            all[((size_t)f * stems + s) * 2] = one[(size_t)f * 2];
            all[((size_t)f * stems + s) * 2 + 1] = one[(size_t)f * 2 + 1];
        }
    }
    g.w.add(&all[0], all.size() * 2);
    g.done += n;
    bool last = g.done >= g.frames;
    if (!g.w.flush(last)) {
        error = "Couldn't write " + g.w.path;
        return false;
    }
    if (last) g.freeStems();
    return !last;
}

// Ambient loops: one file at a time, decoded, then halved to 22.05 kHz mono.
bool workAmbient(std::string& error) {
    if (g.index >= (int)g.names.size()) return false;
    const std::string& name = g.names[g.index];
    if (!g.ogg.v) {
        if (!g.ogg.open(soundPath(name))) {
            error = "Couldn't read " + name + ".ogg";
            return false;
        }
        g.mono.clear();
        g.mono.reserve((size_t)g.ogg.frames);
    }
    const int chunk = 44100;
    size_t at = g.mono.size();
    g.mono.resize(at + chunk);
    int got = g.ogg.mono(&g.mono[at], chunk);
    g.mono.resize(at + got);
    if (got > 0) return true;
    g.ogg.close();
    std::vector<short> pcm;
    resample(g.mono, 44100, 22050, pcm);
    std::vector<float>().swap(g.mono);
    if (!writePcmHead(ogxPath((name + ".pcm").c_str()), 22050, 1, 1, (u32)pcm.size())) {
        error = "Couldn't write ogx/" + name + ".pcm";
        return false;
    }
    if (!pcm.empty()) g.w.add(&pcm[0], pcm.size() * 2);
    if (!g.w.flush(true)) {
        error = "Couldn't write ogx/" + name + ".pcm";
        return false;
    }
    return ++g.index < (int)g.names.size();
}

// Sound effects: one per call, into memory, then sfx.bin at the end.
bool workSfx(std::string& error) {
    if (g.index < (int)g.names.size()) {
        const std::string& name = g.names[g.index];
        if (name.size() >= 32) {
            error = "A sound's name is too long: " + name;
            return false;
        }
        if (!g.ogg.open(soundPath(name))) {
            error = "Couldn't read " + name + ".ogg";
            return false;
        }
        std::vector<float> mono((size_t)std::max(0, g.ogg.frames));
        int got = mono.empty() ? 0 : g.ogg.mono(&mono[0], (int)mono.size());
        mono.resize(got);
        g.ogg.close();
        std::vector<short> pcm;
        resample(mono, 44100, 24000, pcm);
        std::vector<u8> blocks;
        encodeIma(pcm, blocks);
        u8 e[52] = {0};
        memcpy(e, name.c_str(), name.size());
        put32(e + 32, 24000);
        put32(e + 36, (u32)pcm.size());
        e[40] = (u8)kAlign;
        e[41] = (u8)(kAlign >> 8);
        e[42] = (u8)kPerBlock;
        e[43] = (u8)(kPerBlock >> 8);
        put32(e + 44, (u32)g.sfxData.size());  // made absolute below
        put32(e + 48, (u32)blocks.size());
        g.sfxTable.insert(g.sfxTable.end(), e, e + 52);
        g.sfxData.insert(g.sfxData.end(), blocks.begin(), blocks.end());
        ++g.index;
        return true;
    }
    u32 count = (u32)g.names.size();
    u32 base = 8 + 52 * count;
    for (u32 i = 0; i < count; ++i) {
        u8* off = &g.sfxTable[i * 52 + 44];
        u32 v = (u32)off[0] | ((u32)off[1] << 8) | ((u32)off[2] << 16) | ((u32)off[3] << 24);
        put32(off, v + base);
    }
    u8 head[8] = {'S', 'F', 'X', '1'};
    put32(head + 4, count);
    if (!g.w.start(ogxPath("sfx.bin"), head, 8)) {
        error = "Couldn't write ogx/sfx.bin";
        return false;
    }
    if (!g.sfxTable.empty()) g.w.add(&g.sfxTable[0], g.sfxTable.size());
    if (!g.sfxData.empty()) g.w.add(&g.sfxData[0], g.sfxData.size());
    std::vector<u8>().swap(g.sfxTable);
    std::vector<u8>().swap(g.sfxData);
    if (!g.w.flush(true)) {
        error = "Couldn't write ogx/sfx.bin";
        return false;
    }
    return false;
}

bool beginBackground(std::string& error) {
    u8 head[32] = {'B', 'G', 'F', '2'};
    put32(head + 4, kBgFrames);
    put32(head + 8, kBgSize);
    put32(head + 12, kBgSize);
    putF(head + 16, kBgFps);
    putF(head + 20, kBgLoop);
    putF(head + 24, kBgMax);
    putF(head + 28, kBgHalf);
    if (!g.w.start(ogxPath("bgfield2.bin"), head, sizeof(head))) {
        error = "Couldn't write ogx/bgfield2.bin";
        return false;
    }
    return true;
}

bool workBackground(std::string& error) {
    const int n = kBgSize * kBgSub;
    float t = g.index / kBgFps, phase = (float)(2 * kPi * t / kBgLoop);
    std::vector<u8> out((size_t)kBgSize * kBgSize);
    std::vector<float> row((size_t)kBgSize);
    for (int by = 0; by < kBgSize; ++by) {
        std::fill(row.begin(), row.end(), 0.0f);
        for (int sy = 0; sy < kBgSub; ++sy) {
            float uy = ((by * kBgSub + sy) + 0.5f) / n * (2 * kBgHalf) - kBgHalf;
            for (int px = 0; px < n; px += 2) {
                float f[2];
                paintField2((px + 0.5f) / n * (2 * kBgHalf) - kBgHalf, (px + 1.5f) / n * (2 * kBgHalf) - kBgHalf, uy,
                            phase, phase, f);
                for (int j = 0; j < 2; ++j) {
                    float v = f[j] / kBgMax * 255.0f;
                    row[(px + j) / kBgSub] += v < 0 ? 0 : (v > 255 ? 255 : v);
                }
            }
        }
        for (int bx = 0; bx < kBgSize; ++bx) {
            float q = row[bx] / (kBgSub * kBgSub);
            out[(size_t)by * kBgSize + bx] = (u8)roundNear(q);
        }
    }
    g.w.add(&out[0], out.size());
    bool last = ++g.index >= kBgFrames;
    if (!g.w.flush(last)) {
        error = "Couldn't write ogx/bgfield2.bin";
        return false;
    }
    return !last;
}

bool beginFlames(std::string& error) {
    u8 head[32] = {'F', 'L', 'M', '2'};
    put32(head + 4, kFlLoop / kFlKeep);
    put32(head + 8, 60);
    put32(head + 12, 60);
    putF(head + 16, kFlFps / kFlKeep);
    putF(head + 20, kFlMax);
    if (!g.w.start(ogxPath("flame.bin"), head, sizeof(head))) {
        error = "Couldn't write ogx/flame.bin";
        return false;
    }
    g.lead.assign((size_t)kFlLead * 3600, 0.0f);
    g.frame.assign(3600, 0.0f);
    return true;
}

bool workFlames(std::string& error) {
    int k = g.index;  // source frame, 0 to kFlLead + kFlLoop - 1
    flameNoise(kFlT0 + k * kFlDt, kFlId, kFlScale, &g.frame[0]);
    if (k < kFlLead) {
        memcpy(&g.lead[(size_t)k * 3600], &g.frame[0], 3600 * sizeof(float));
    } else {
        int i = k - kFlLead;  // loop frame
        if (i % kFlKeep == 0) {
            u8 out[3600];
            int fade = kFlLoop - kFlLead;
            float w = i >= fade ? (float)(i - fade) / kFlLead : 0.0f;
            const float* a = &g.lead[(size_t)(i >= fade ? i - fade : 0) * 3600];
            for (int p = 0; p < 3600; ++p) {
                float b = g.frame[p] * (1 - w) + (w > 0 ? a[p] * w : 0.0f);
                float q = b / kFlMax;
                q = q < 0 ? 0 : (q > 1 ? 1 : q);
                out[p] = (u8)roundNear(q * 255.0f);
            }
            g.w.add(out, sizeof(out));
        }
    }
    bool last = ++g.index >= kFlLead + kFlLoop;
    if (!g.w.flush(last)) {
        error = "Couldn't write ogx/flame.bin";
        return false;
    }
    if (last) {
        std::vector<float>().swap(g.lead);
        std::vector<float>().swap(g.frame);
    }
    return !last;
}

const char* const kOutputs[] = {"music.pcm", "sfx.bin", "bgfield2.bin", "flame.bin"};
const char* const kStamp = "prepared.txt";

}  // namespace

double weight(Step s) {
    // seconds on an original Xbox, roughly
    static const double w[STEP_COUNT] = {50, 8, 10, 60, 6};
    return w[s];
}

bool begin(Step s, std::string& error) {
    g.freeStems();
    g.ogg.close();
    g.step = s;
    g.index = 0;
    plat::dirCreate(plat::joinPath(plat::sourceRoot(), "ogx"));
    switch (s) {
        case MUSIC: return beginMusic(error);
        case AMBIENT: return soundNames("ambient", true, g.names, error);
        case SFX:
            g.sfxTable.clear();
            g.sfxData.clear();
            return soundNames(NULL, true, g.names, error);
        case BACKGROUND: return beginBackground(error);
        case FLAMES: return beginFlames(error);
        default: return false;
    }
}

bool work(double seconds, double& progress, std::string& detail, std::string& error) {
    double until = plat::getTime() + seconds;
    bool more;
    do {
        switch (g.step) {
            case MUSIC: more = workMusic(error); break;
            case AMBIENT: more = workAmbient(error); break;
            case SFX: more = workSfx(error); break;
            case BACKGROUND: more = workBackground(error); break;
            case FLAMES: more = workFlames(error); break;
            default: more = false;
        }
    } while (more && error.empty() && plat::getTime() < until);
    if (!error.empty()) {
        g.freeStems();
        g.ogg.close();
        return false;
    }
    int n = (int)g.names.size();
    switch (g.step) {
        case MUSIC:
            progress = g.frames > 0 ? (double)g.done / g.frames : 1.0;
            detail = "Converting the music";
            break;
        case AMBIENT:
            progress = n ? (g.index + (g.ogg.frames > 0 ? (double)g.mono.size() / g.ogg.frames : 0)) / n : 1.0;
            detail = fmt("Converting the ambient sounds (%d of %d)", std::min(g.index + 1, n), n);
            break;
        case SFX:
            progress = n ? (double)g.index / n : 1.0;
            detail = fmt("Converting the sound effects (%d of %d)", std::min(g.index + 1, n), n);
            break;
        case BACKGROUND:
            progress = (double)g.index / kBgFrames;
            detail = fmt("Drawing the background (%d of %d)", std::min(g.index + 1, kBgFrames), kBgFrames);
            break;
        case FLAMES:
            progress = (double)g.index / (kFlLead + kFlLoop);
            detail = "Drawing the score flames";
            break;
        default: progress = 1.0;
    }
    if (!more) progress = 1.0;
    return more;
}

bool complete() {
    plat::PathInfo info;
    if (!plat::pathInfo(ogxPath(kStamp), info)) return false;
    for (size_t i = 0; i < sizeof(kOutputs) / sizeof(kOutputs[0]); ++i)
        if (!plat::pathInfo(ogxPath(kOutputs[i]), info) || info.size <= 0) return false;
    return true;
}

bool markComplete(bool done) {
    std::string path = ogxPath(kStamp);
    if (!done) {
        plat::PathInfo info;
        return !plat::pathInfo(path, info) || plat::fileRemove(path);
    }
    const char text[] = "Made on this console from Balatro.exe on first start.\r\n";
    return plat::fileWrite(path, text, sizeof(text) - 1, false);
}

}  // namespace ogxprep
}  // namespace rt

#endif  // B360_OGX_AUDIO
