// The original Xbox's prepared sounds (see ogx_sound.h). Formats as
// ogx_prep.cpp writes them:
//
//   music.pcm, <ambient>.pcm  "PCM2", rate, channels, stems, frames (u32 each,
//                             32-byte header), then frames of stems x
//                             channels int16 samples (music.pcm holds the five
//                             music tracks side by side, as Balatro plays
//                             them together and fades between them)
//   sfx.bin                   "SFX1", count, then per sound: name[32], rate,
//                             frames, block size (u16), samples per block
//                             (u16), offset, size; then the IMA ADPCM blocks
#include "ogx_sound.h"

#include <string.h>
#include <algorithm>
#include <deque>
#include <map>
#include <vector>

namespace rt {
namespace ogxsound {

namespace {

u32 rd32(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
u32 rd16(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8); }

std::string ogxPath(const std::string& name) { return plat::joinPath(plat::sourceRoot(), "ogx/" + name); }

// "resources/sounds/music3.ogg" -> "music3"; "" if it isn't one of those.
std::string soundName(const std::string& path) {
    const std::string dir = "resources/sounds/";
    std::string p = path;
    for (size_t i = 0; i < p.size(); ++i)
        if (p[i] == '\\') p[i] = '/';
    if (p.compare(0, dir.size(), dir) != 0 || p.size() < dir.size() + 5) return std::string();
    if (p.compare(p.size() - 4, 4, ".ogg") != 0) return std::string();
    return p.substr(dir.size(), p.size() - dir.size() - 4);
}

// ------------------------------------------------------------- PCM streams
const int kBlockFrames = 4096;

class PcmFile;

struct Request {
    PcmFile* file;
    int slot;
    i64 index;
};

// Made once and never destroyed: the reader thread still waits on them while
// the program exits.
plat::Mutex& queueMutex() {
    static plat::Mutex* m = new plat::Mutex;
    return *m;
}
plat::Cond& queueCond() {
    static plat::Cond* c = new plat::Cond;
    return *c;
}
std::deque<Request> g_queue;
plat::Thread* g_reader = NULL;

void readerThread(void*);

class PcmFile {
public:
    std::string path;
    int rate, channels, stems;
    u64 frames;
    int frameBytes;
    i64 blockCount;

    enum State { EMPTY, REQUESTED, READY };
    struct Block {
        i64 index;
        State state;
        u32 lastUse;
        std::vector<i16> data;
        Block() : index(-1), state(EMPTY), lastUse(0) {}
    };
    std::vector<Block> blocks;
    plat::Mutex mu;
    u32 tick;

    PcmFile() : rate(0), channels(0), stems(0), frames(0), frameBytes(0), blockCount(0), tick(0) {}

    bool open(const std::string& p, int slots) {
        path = p;
        std::vector<u8> head;
        if (!plat::fileReadAt(path, 0, 32, head) || head.size() != 32 || memcmp(&head[0], "PCM2", 4) != 0)
            return false;
        rate = (int)rd32(&head[4]);
        channels = (int)rd32(&head[8]);
        stems = (int)rd32(&head[12]);
        frames = rd32(&head[16]);
        if (rate <= 0 || channels < 1 || channels > 2 || stems < 1) return false;
        frameBytes = stems * channels * 2;
        blockCount = (i64)((frames + kBlockFrames - 1) / kBlockFrames);
        blocks.resize(slots);
        return true;
    }

    // Asks for a block to be read (mu held).
    void requestLocked(i64 index) {
        if (index < 0 || index >= blockCount) return;
        int victim = -1;
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (blocks[i].index == index && blocks[i].state != EMPTY) return;
            if (blocks[i].state == EMPTY && victim < 0) victim = (int)i;
        }
        if (victim < 0) {
            // The ready block used longest ago (one being read stays).
            u32 oldest = 0;
            for (size_t i = 0; i < blocks.size(); ++i) {
                if (blocks[i].state != READY) continue;
                u32 age = tick - blocks[i].lastUse;
                if (victim < 0 || age > oldest) {
                    victim = (int)i;
                    oldest = age;
                }
            }
        }
        if (victim < 0) return;  // all being read: ask again next time
        Block& b = blocks[victim];
        b.index = index;
        b.state = REQUESTED;
        b.lastUse = tick;
        Request r = {this, victim, index};
        plat::Lock lock(queueMutex());
        g_queue.push_back(r);
        if (!g_reader) g_reader = plat::threadCreate(readerThread, NULL, -1, 64 * 1024);
        queueCond().signal();
    }

    // Copies stem's frames [first, first + n) of one block into out (stereo);
    // silence if the block isn't read yet. Asks for the next blocks too.
    void copy(int stem, u64 first, int n, bool loop, i16* out) {
        i64 index = (i64)(first / kBlockFrames);
        int at = (int)(first % kBlockFrames);
        plat::Lock lock(mu);
        ++tick;
        const Block* found = NULL;
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (blocks[i].index == index && blocks[i].state == READY) {
                blocks[i].lastUse = tick;
                found = &blocks[i];
                break;
            }
        }
        if (!found) {
            requestLocked(index);
            memset(out, 0, (size_t)n * 4);
        } else {
            const i16* d = &found->data[0];
            size_t have = found->data.size() / (stems * channels);
            for (int k = 0; k < n; ++k) {
                size_t f = (size_t)(at + k);
                if (f >= have) {
                    out[2 * k] = out[2 * k + 1] = 0;
                    continue;
                }
                const i16* s = d + (f * stems + stem) * channels;
                out[2 * k] = s[0];
                out[2 * k + 1] = channels == 2 ? s[1] : s[0];
            }
        }
        // Read ahead: the next two blocks (wrapping for loops).
        for (int ahead = 1; ahead <= 2; ++ahead) {
            i64 next = index + ahead;
            if (next >= blockCount) {
                if (!loop) break;
                next %= blockCount;
            }
            requestLocked(next);
        }
    }

    // Called by the reader thread.
    void load(int slot, i64 index) {
        u64 first = (u64)index * kBlockFrames;
        u64 count = std::min<u64>(kBlockFrames, frames - first);
        std::vector<u8> bytes;
        bool ok = plat::fileReadAt(path, 32 + (i64)first * frameBytes, (size_t)(count * frameBytes), bytes);
        plat::Lock lock(mu);
        Block& b = blocks[slot];
        if (b.index != index || b.state != REQUESTED) return;
        if (!ok) {
            b.state = EMPTY;
            b.index = -1;
            return;
        }
        b.data.resize(bytes.size() / 2);
        if (!bytes.empty()) memcpy(&b.data[0], &bytes[0], b.data.size() * 2);
        b.state = READY;
    }
};

void readerThread(void*) {
    for (;;) {
        Request r;
        {
            plat::Lock lock(queueMutex());
            while (g_queue.empty()) queueCond().wait(queueMutex());
            r = g_queue.front();
            g_queue.pop_front();
        }
        r.file->load(r.slot, r.index);
    }
}

plat::Mutex& filesMutex() {
    static plat::Mutex* m = new plat::Mutex;
    return *m;
}
std::map<std::string, PcmFile*> g_files;  // kept for the whole run

PcmFile* pcmFile(const std::string& name, int slots) {
    plat::Lock lock(filesMutex());
    std::map<std::string, PcmFile*>::iterator it = g_files.find(name);
    if (it != g_files.end()) return it->second;
    PcmFile* f = new PcmFile;
    if (!f->open(ogxPath(name), slots)) {
        plat::log("[audio] can't read ogx/%s", name.c_str());
        delete f;
        f = NULL;
    }
    g_files[name] = f;
    return f;
}

class PcmVoice : public Voice {
public:
    PcmVoice(PcmFile* f, int s) : file(f), stem(s) {}
    virtual int rate() const { return file->rate; }
    virtual int channels() const { return file->channels; }
    virtual u64 frames() const { return file->frames; }
    virtual void fetch(u64 first, int count, bool loop, i16* out) {
        u64 total = file->frames;
        while (count > 0) {
            if (total == 0 || (!loop && first >= total)) {
                memset(out, 0, (size_t)count * 4);
                return;
            }
            if (loop) first %= total;
            int inBlock = kBlockFrames - (int)(first % kBlockFrames);
            u64 left = total - first;
            int n = std::min<int>(count, inBlock);
            if ((u64)n > left) n = (int)left;
            file->copy(stem, first, n, loop, out);
            out += 2 * n;
            first += n;
            count -= n;
        }
    }
    virtual Voice* clone() const { return new PcmVoice(file, stem); }

private:
    PcmFile* file;
    int stem;
};

// ------------------------------------------------------------ ADPCM effects
const int kImaIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
const int kImaStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
    544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
    9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

struct Effect {
    int rate;
    u32 frames;
    u32 align;
    u32 perBlock;
    const u8* data;
};

std::vector<u8> g_sfx;  // all of sfx.bin
std::map<std::string, Effect> g_effects;
bool g_sfxLoaded = false;

bool loadEffects() {
    if (g_sfxLoaded) return !g_effects.empty();
    g_sfxLoaded = true;
    std::string path = ogxPath("sfx.bin");
    if (!plat::fileRead(path, g_sfx) || g_sfx.size() < 8 || memcmp(&g_sfx[0], "SFX1", 4) != 0) {
        plat::log("[audio] can't read ogx/sfx.bin");
        return false;
    }
    u32 count = rd32(&g_sfx[4]);
    if (8 + (size_t)count * 52 > g_sfx.size()) return false;
    for (u32 i = 0; i < count; ++i) {
        const u8* e = &g_sfx[8 + i * 52];
        char name[33];
        memcpy(name, e, 32);
        name[32] = 0;
        Effect fx;
        fx.rate = (int)rd32(e + 32);
        fx.frames = rd32(e + 36);
        fx.align = rd16(e + 40);
        fx.perBlock = rd16(e + 42);
        u32 offset = rd32(e + 44), size = rd32(e + 48);
        if (!fx.align || !fx.perBlock || (size_t)offset + size > g_sfx.size()) continue;
        fx.data = &g_sfx[offset];
        g_effects[name] = fx;
    }
    plat::log("[audio] %u sound effects, %.1f MB (IMA ADPCM)", (unsigned)g_effects.size(), g_sfx.size() / 1048576.0);
    return true;
}

class AdpcmVoice : public Voice {
public:
    explicit AdpcmVoice(const Effect* e) : fx(e), block(-1), pcm(e->perBlock) {}
    virtual int rate() const { return fx->rate; }
    virtual int channels() const { return 1; }
    virtual u64 frames() const { return fx->frames; }
    virtual void fetch(u64 first, int count, bool loop, i16* out) {
        for (int k = 0; k < count; ++k) {
            u64 f = first + k;
            if (loop && fx->frames) f %= fx->frames;
            i16 v = 0;
            if (f < fx->frames) {
                i64 b = (i64)(f / fx->perBlock);
                if (b != block) decode(b);
                v = pcm[(size_t)(f % fx->perBlock)];
            }
            out[2 * k] = out[2 * k + 1] = v;
        }
    }
    virtual Voice* clone() const { return new AdpcmVoice(fx); }

private:
    const Effect* fx;
    i64 block;
    std::vector<i16> pcm;

    void decode(i64 b) {
        block = b;
        const u8* src = fx->data + (size_t)b * fx->align;
        int pred = (i16)(src[0] | (src[1] << 8));
        int idx = src[2] > 88 ? 88 : src[2];
        pcm[0] = (i16)pred;
        u32 n = std::min<u32>(fx->perBlock, fx->frames - (u32)b * fx->perBlock);
        for (u32 i = 1; i < n; ++i) {
            u8 byte = src[4 + (i - 1) / 2];
            int code = ((i - 1) & 1) ? byte >> 4 : byte & 15;
            int step = kImaStep[idx];
            int diff = ((2 * (code & 7) + 1) * step) >> 3;
            pred += (code & 8) ? -diff : diff;
            pred = pred < -32768 ? -32768 : (pred > 32767 ? 32767 : pred);
            idx += kImaIndex[code];
            idx = idx < 0 ? 0 : (idx > 88 ? 88 : idx);
            pcm[i] = (i16)pred;
        }
    }
};

// Music track names in the order they sit in music.pcm (as ogx_prep.cpp
// writes them: the sorted names of the music files).
int musicStem(const std::string& name) {
    static std::vector<std::string> names;
    if (names.empty()) {
        std::vector<std::string> all;
        plat::dirList(plat::joinPath(plat::sourceRoot(), "resources/sounds"), all);
        for (size_t i = 0; i < all.size(); ++i) {
            const std::string& n = all[i];
            if (n.size() > 4 && n.compare(n.size() - 4, 4, ".ogg") == 0 && n.compare(0, 5, "music") == 0)
                names.push_back(n.substr(0, n.size() - 4));
        }
        std::sort(names.begin(), names.end());
    }
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == name) return (int)i;
    return -1;
}

}  // namespace

bool available() {
    static int have = -1;
    if (have < 0) {
        plat::PathInfo info;
        have = plat::pathInfo(ogxPath("prepared.txt"), info) ? 1 : 0;
    }
    return have == 1;
}

Voice* open(const std::string& gamePath) {
    if (!available()) return NULL;
    std::string name = soundName(gamePath);
    if (name.empty()) return NULL;
    if (name.compare(0, 5, "music") == 0) {
        int stem = musicStem(name);
        // 12 blocks: about a second of all five tracks
        PcmFile* f = stem >= 0 ? pcmFile("music.pcm", 12) : NULL;
        return f && stem < f->stems ? new PcmVoice(f, stem) : NULL;
    }
    if (name.compare(0, 7, "ambient") == 0) {
        PcmFile* f = pcmFile(name + ".pcm", 6);
        return f ? new PcmVoice(f, 0) : NULL;
    }
    if (!loadEffects()) return NULL;
    std::map<std::string, Effect>::const_iterator it = g_effects.find(name);
    return it == g_effects.end() ? NULL : new AdpcmVoice(&it->second);
}

size_t memoryBytes() {
    size_t n = g_sfx.size();
    plat::Lock lock(filesMutex());
    for (std::map<std::string, PcmFile*>::iterator it = g_files.begin(); it != g_files.end(); ++it) {
        if (!it->second) continue;
        plat::Lock l2(it->second->mu);
        for (size_t i = 0; i < it->second->blocks.size(); ++i) n += it->second->blocks[i].data.capacity() * 2;
    }
    return n;
}

}  // namespace ogxsound
}  // namespace rt
