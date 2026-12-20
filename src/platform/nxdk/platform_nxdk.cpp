// Original Xbox implementation of the platform layer (nxdk).
//
// Paths on the console:
//   D:\game\            game files (D: is the folder default.xbe is in;
//                       nxdk mounts it at start)
//   E:\BalatroOGX\save\    saves
//   E:\BalatroOGX\log.txt  this run's log (log_prev.txt: the run before)
//
// Controllers and sound output go through nxdk's SDL2 (its Xbox joystick
// and audio drivers). Until the game draws its first frame, each log line
// is also printed on screen with nxdk's debug text, so a start that fails
// early can still be read on the TV.
#include "../platform.h"

#include <windows.h>
#include <hal/debug.h>
#include <hal/video.h>
#include <hal/xbox.h>
#include <nxdk/path.h>
#include <nxdk/mount.h>
#include <xboxkrnl/xboxkrnl.h>
#include <SDL.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>

namespace plat {

namespace {

LARGE_INTEGER g_freq;
LARGE_INTEGER g_start;

// The log is written by a background thread, as on the 360: writing to the
// hard drive takes milliseconds per call, and Balatro prints on every slow
// frame.
HANDLE g_logFile = INVALID_HANDLE_VALUE;
CRITICAL_SECTION g_logLock;       // guards g_logPending
CRITICAL_SECTION g_logFileLock;   // keeps batches in order when flushing
std::string g_logPending;
HANDLE g_logEvent = NULL;
HANDLE g_logThread = NULL;
volatile LONG g_logRun = 0;
bool g_screenLog = false;         // debugPrint each line (until the first frame)

bool g_quit = false;
double g_quitComboStart = -1.0;

const char* kSourceRoot = "D:\\game";
const char* kDataRoot = "E:\\BalatroOGX";
const char* kSaveRoot = "E:\\BalatroOGX\\save";
const char* kLogPath = "E:\\BalatroOGX\\log.txt";
const char* kPrevLogPath = "E:\\BalatroOGX\\log_prev.txt";

std::string toNative(const std::string& p) {
    std::string out = p;
    for (size_t i = 0; i < out.size(); ++i)
        if (out[i] == '/') out[i] = '\\';
    return out;
}

void flushLog() {
    EnterCriticalSection(&g_logFileLock);
    std::string out;
    EnterCriticalSection(&g_logLock);
    out.swap(g_logPending);
    LeaveCriticalSection(&g_logLock);
    if (!out.empty() && g_logFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(g_logFile, out.data(), (DWORD)out.size(), &written, NULL);
        // nxdk has no FlushFileBuffers; its file handles are the kernel's
        IO_STATUS_BLOCK io;
        NtFlushBuffersFile(g_logFile, &io);
    }
    LeaveCriticalSection(&g_logFileLock);
}

DWORD WINAPI logWriter(LPVOID) {
#ifdef B360_LIBC_H
    b360_fpu_init();  // doubles rounded to 53 bits, as on a PC (src/exact/b360_libc.h)
#endif
    while (g_logRun) {
        WaitForSingleObject(g_logEvent, 250);
        flushLog();
    }
    flushLog();
    return 0;
}

// Controllers, by port: SDL's player index for the original Xbox driver.
SDL_GameController* g_pads[MAX_PADS] = {NULL, NULL, NULL, NULL};

void openPads() {
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (!SDL_IsGameController(i)) continue;
        SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(i);
        bool open = false;
        for (int p = 0; p < MAX_PADS; ++p)
            if (g_pads[p] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[p])) == id) open = true;
        if (open) continue;
        int port = SDL_JoystickGetDevicePlayerIndex(i);
        if (port < 0 || port >= MAX_PADS || g_pads[port]) {
            port = -1;
            for (int p = 0; p < MAX_PADS && port < 0; ++p)
                if (!g_pads[p]) port = p;
        }
        if (port < 0) continue;
        g_pads[port] = SDL_GameControllerOpen(i);
        if (g_pads[port])
            log("[ogx] controller %d connected: %s", port + 1, SDL_GameControllerName(g_pads[port]));
    }
}

void closeRemovedPads() {
    for (int p = 0; p < MAX_PADS; ++p) {
        if (g_pads[p] && !SDL_GameControllerGetAttached(g_pads[p])) {
            log("[ogx] controller %d disconnected", p + 1);
            SDL_GameControllerClose(g_pads[p]);
            g_pads[p] = NULL;
        }
    }
}

void pumpSdl() {
    SDL_Event e;
    bool changed = false;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_CONTROLLERDEVICEADDED || e.type == SDL_CONTROLLERDEVICEREMOVED ||
            e.type == SDL_JOYDEVICEADDED || e.type == SDL_JOYDEVICEREMOVED)
            changed = true;
    }
    if (changed) {
        closeRemovedPads();
        openPads();
    }
}

}  // namespace

// ---------------------------------------------------------------- lifecycle
bool init(Config& cfg) {
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_start);
    InitializeCriticalSection(&g_logLock);
    InitializeCriticalSection(&g_logFileLock);

    // Debug text until the renderer takes the screen.
    XVideoSetMode(640, 480, 32, REFRESH_DEFAULT);
    g_screenLog = true;

    if (!nxIsDriveMounted('E') && !nxMountDrive('E', "\\Device\\Harddisk0\\Partition1\\"))
        debugPrint("Couldn't mount E: (logs and saves won't be written)\n");
    CreateDirectoryA(kDataRoot, NULL);
    DeleteFileA(kPrevLogPath);
    MoveFileA(kLogPath, kPrevLogPath);
    g_logFile = CreateFileA(kLogPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    g_logEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_logRun = 1;
    g_logThread = CreateThread(NULL, 64 * 1024, logWriter, NULL, 0, NULL);
    if (!g_logThread) g_logRun = 0;   // log() then writes directly

    if (SDL_Init(SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO) != 0)
        log("[ogx] SDL_Init failed: %s", SDL_GetError());
    openPads();

    MM_STATISTICS ms;
    ms.Length = sizeof(ms);
    if (MmQueryStatistics(&ms) >= 0)
        log("[ogx] free RAM at start: %.1f MB of %.1f MB", ms.AvailablePages * 4096.0 / 1048576.0,
            ms.TotalPhysicalPages * 4096.0 / 1048576.0);

    cfg.width = 640;
    cfg.height = 480;
    return true;
}

void shutdown() {
    log("[ogx] shutting down");
    for (int p = 0; p < MAX_PADS; ++p) {
        if (g_pads[p]) SDL_GameControllerClose(g_pads[p]);
        g_pads[p] = NULL;
    }
    if (g_logThread) {
        g_logRun = 0;
        SetEvent(g_logEvent);
        WaitForSingleObject(g_logThread, INFINITE);
        CloseHandle(g_logThread);
        g_logThread = NULL;
    }
    flushLog();
    if (g_logFile != INVALID_HANDLE_VALUE) {
        CloseHandle(g_logFile);
        g_logFile = INVALID_HANDLE_VALUE;
    }
}

const char* osName() { return "Xbox (nxdk)"; }

bool pump() {
    pumpSdl();
    // Hold BACK + START for one second to quit to the dashboard.
    bool combo = false;
    for (int p = 0; p < MAX_PADS; ++p) {
        if (g_pads[p] && SDL_GameControllerGetButton(g_pads[p], SDL_CONTROLLER_BUTTON_BACK) &&
            SDL_GameControllerGetButton(g_pads[p], SDL_CONTROLLER_BUTTON_START))
            combo = true;
    }
    double now = getTime();
    if (combo) {
        if (g_quitComboStart < 0) g_quitComboStart = now;
        else if (now - g_quitComboStart > 1.0) g_quit = true;
    } else {
        g_quitComboStart = -1.0;
    }
    return !g_quit;
}

void log(const char* fmt, ...) {
    char buf[2048];
    // Seconds since start, so the log shows load times and stalls.
    int pre = snprintf(buf, 32, "[%8.3f] ", getTime());
    if (pre < 0 || pre > 31) pre = 0;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + pre, sizeof(buf) - 2 - pre, fmt, ap);
    va_end(ap);
    if (n < 0 || n > (int)sizeof(buf) - 3 - pre) n = (int)strlen(buf + pre);
    n += pre;
    buf[n++] = '\r';
    buf[n++] = '\n';
    buf[n] = 0;
    if (g_screenLog) debugPrint("%s", buf + pre);
    EnterCriticalSection(&g_logLock);
    if (g_logPending.size() < 4 * 1024 * 1024) g_logPending.append(buf, n);
    LeaveCriticalSection(&g_logLock);
    if (g_logRun) SetEvent(g_logEvent);
    else flushLog();
}

// Set by the renderer once it owns the screen: shows the text screen again,
// so a fatal error can be read on the TV.
void (*g_showTextScreen)() = NULL;

// A quick reboot into this XBE (nxdk's XLaunchXBE), the log written out
// first.
bool restartSelf() {
    char path[MAX_PATH];
    nxGetCurrentXbeNtPath(path);
    log("restarting %s", path);
    flushLog();
    XLaunchXBE(path);
    return false;  // only if the launch couldn't be set up
}

void fatal(const char* msg) {
    if (g_showTextScreen) g_showTextScreen();
    g_screenLog = true;
    log("FATAL: %s", msg);
    flushLog();
}

// Stops printing the log on screen (the renderer calls it when it takes
// over the display); showTextScreen brings the text screen back for fatal().
void screenLogOff(void (*showTextScreen)()) {
    g_screenLog = false;
    g_showTextScreen = showTextScreen;
}

// --------------------------------------------------------------------- time
double getTime() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)(now.QuadPart - g_start.QuadPart) / (double)g_freq.QuadPart;
}

void sleep(double seconds) {
    if (seconds <= 0) return;
    Sleep((DWORD)(seconds * 1000.0 + 0.5));
}

double freeMemoryMB() {
    MM_STATISTICS ms;
    ms.Length = sizeof(ms);
    if (MmQueryStatistics(&ms) < 0) return -1;
    return ms.AvailablePages * 4096.0 / 1048576.0;
}

bool titleMemory(TitleMemory& out) {
    MM_STATISTICS ms;
    ms.Length = sizeof(ms);
    if (MmQueryStatistics(&ms) < 0) return false;
    const double mb = 4096.0 / 1048576.0;
    memset(&out, 0, sizeof(out));
    out.total = ms.TotalPhysicalPages * mb;
    out.available = ms.AvailablePages * mb;
    out.image = ms.ImagePagesCommitted * mb;
    out.stacks = ms.StackPagesCommitted * mb;
    out.pool = ms.PoolPagesCommitted * mb;
    out.cache = ms.CachePagesCommitted * mb;
    out.virt = ms.VirtualMemoryBytesCommitted / 1048576.0;
    return true;
}

u64 unixTime() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    u64 t = ((u64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (t - 116444736000000000ULL) / 10000000ULL;
}

// ------------------------------------------------------------------ threads
struct Thread {
    HANDLE h;
    ThreadFunc fn;
    void* arg;
};

static DWORD WINAPI threadTrampoline(LPVOID p) {
    Thread* t = (Thread*)p;
#ifdef B360_LIBC_H
    b360_fpu_init();  // doubles rounded to 53 bits, as on a PC (src/exact/b360_libc.h)
#endif
    t->fn(t->arg);
    return 0;
}

Thread* threadCreate(ThreadFunc fn, void* arg, int preferredCore, size_t stackBytes) {
    (void)preferredCore;   // one core
    Thread* t = new Thread;
    t->fn = fn;
    t->arg = arg;
    t->h = CreateThread(NULL, stackBytes ? (SIZE_T)stackBytes : 1024 * 1024, threadTrampoline, t, 0, NULL);
    if (!t->h) {
        delete t;
        return NULL;
    }
    return t;
}

void threadJoin(Thread* t) {
    if (!t) return;
    WaitForSingleObject(t->h, INFINITE);
    CloseHandle(t->h);
    delete t;
}

Mutex::Mutex() {
    CRITICAL_SECTION* cs = new CRITICAL_SECTION;
    InitializeCriticalSection(cs);   // recursive
    h = cs;
}
Mutex::~Mutex() {
    DeleteCriticalSection((CRITICAL_SECTION*)h);
    delete (CRITICAL_SECTION*)h;
}
void Mutex::lock() { EnterCriticalSection((CRITICAL_SECTION*)h); }
void Mutex::unlock() { LeaveCriticalSection((CRITICAL_SECTION*)h); }

// nxdk has native condition variables (unlike the 360).
Cond::Cond() {
    CONDITION_VARIABLE* c = new CONDITION_VARIABLE;
    InitializeConditionVariable(c);
    h = c;
}
Cond::~Cond() { delete (CONDITION_VARIABLE*)h; }
void Cond::wait(Mutex& m) { SleepConditionVariableCS((CONDITION_VARIABLE*)h, (CRITICAL_SECTION*)m.handle(), INFINITE); }
bool Cond::waitTimeout(Mutex& m, double seconds) {
    DWORD ms = seconds <= 0 ? 0 : (DWORD)(seconds * 1000.0 + 0.5);
    return SleepConditionVariableCS((CONDITION_VARIABLE*)h, (CRITICAL_SECTION*)m.handle(), ms) != 0;
}
void Cond::signal() { WakeConditionVariable((CONDITION_VARIABLE*)h); }
void Cond::broadcast() { WakeAllConditionVariable((CONDITION_VARIABLE*)h); }

i32 atomicInc(volatile i32* v) { return __sync_add_and_fetch(v, 1); }
i32 atomicDec(volatile i32* v) { return __sync_sub_and_fetch(v, 1); }

// -------------------------------------------------------------- file system
std::string sourceRoot() { return kSourceRoot; }
std::string saveRoot() { return kSaveRoot; }

std::string joinPath(const std::string& base, const std::string& rel) {
    if (rel.empty()) return base;
    std::string r = toNative(rel);
    if (base.empty()) return r;
    if (base[base.size() - 1] == '\\') return base + r;
    return base + "\\" + r;
}

bool fileRead(const std::string& path, std::vector<u8>& out) {
    HANDLE f = CreateFileA(toNative(path).c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(f, NULL);
    if (size == INVALID_FILE_SIZE) {
        CloseHandle(f);
        return false;
    }
    out.resize(size);
    DWORD total = 0;
    while (total < size) {
        DWORD got = 0;
        if (!ReadFile(f, &out[total], size - total, &got, NULL) || got == 0) break;
        total += got;
    }
    CloseHandle(f);
    out.resize(total);
    return total == size;
}

bool fileReadAt(const std::string& path, i64 offset, size_t size, std::vector<u8>& out) {
    out.clear();
    HANDLE f = CreateFileA(toNative(path).c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    LONG high = (LONG)(offset >> 32);
    DWORD low = SetFilePointer(f, (LONG)(offset & 0xFFFFFFFF), &high, FILE_BEGIN);
    if (low == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR) {
        CloseHandle(f);
        return false;
    }
    out.resize(size);
    DWORD total = 0;
    while (total < size) {
        DWORD got = 0;
        if (!ReadFile(f, &out[total], (DWORD)size - total, &got, NULL) || got == 0) break;
        total += got;
    }
    CloseHandle(f);
    out.resize(total);
    return true;
}

bool fileWrite(const std::string& path, const void* data, size_t size, bool append) {
    HANDLE f = CreateFileA(toNative(path).c_str(), GENERIC_WRITE, 0, NULL, append ? OPEN_ALWAYS : CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    if (append) SetFilePointer(f, 0, NULL, FILE_END);
    DWORD written = 0;
    BOOL ok = size == 0 || WriteFile(f, data, (DWORD)size, &written, NULL);
    CloseHandle(f);
    return ok && written == (DWORD)size;
}

bool fileRemove(const std::string& path) {
    std::string p = toNative(path);
    if (DeleteFileA(p.c_str())) return true;
    return RemoveDirectoryA(p.c_str()) != 0;
}

bool dirCreate(const std::string& path) {
    std::string p = toNative(path);
    // Skip the drive ("E:\").
    size_t start = p.find(":\\");
    start = (start == std::string::npos) ? 0 : start + 2;
    for (size_t i = start; i <= p.size(); ++i) {
        if (i == p.size() || p[i] == '\\') {
            std::string sub = p.substr(0, i);
            if (sub.size() > start) CreateDirectoryA(sub.c_str(), NULL);
        }
    }
    DWORD attr = GetFileAttributesA(p.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool pathInfo(const std::string& path, PathInfo& info) {
    std::string p = toNative(path);
    while (p.size() > 1 && p[p.size() - 1] == '\\') p.erase(p.size() - 1);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(p.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        // Roots like "D:" can't be found with FindFirstFile.
        DWORD attr = GetFileAttributesA(p.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) return false;
        info.type = (attr & FILE_ATTRIBUTE_DIRECTORY) ? PATH_DIR : PATH_FILE;
        info.size = 0;
        info.modtime = 0;
        return true;
    }
    FindClose(h);
    info.type = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? PATH_DIR : PATH_FILE;
    info.size = ((i64)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    u64 t = ((u64)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
    info.modtime = t > 116444736000000000ULL ? (i64)((t - 116444736000000000ULL) / 10000000ULL) : 0;
    return true;
}

bool dirList(const std::string& path, std::vector<std::string>& names) {
    std::string pattern = toNative(path);
    if (!pattern.empty() && pattern[pattern.size() - 1] != '\\') pattern += "\\";
    pattern += "*";
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
        names.push_back(fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return true;
}

// ------------------------------------------------------------------- input
namespace {
// Raw; love.joystick applies the dead zones (l_joystick.cpp).
float stick(Sint16 v) { return v < 0 ? (float)v / 32768.0f : (float)v / 32767.0f; }
}  // namespace

void padPoll(PadState pads[MAX_PADS]) {
    static const SDL_GameControllerButton kButtons[PAD_BUTTON_COUNT] = {
        SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X,
        SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_GUIDE,
        SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK,
        SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_DPAD_UP,
        SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT};
    pumpSdl();
    for (int i = 0; i < MAX_PADS; ++i) {
        PadState& p = pads[i];
        memset(&p, 0, sizeof(p));
        SDL_GameController* c = g_pads[i];
        if (!c) continue;
        p.connected = true;
        for (int b = 0; b < PAD_BUTTON_COUNT; ++b) p.buttons[b] = SDL_GameControllerGetButton(c, kButtons[b]) != 0;
        // SDL already uses LÖVE's conventions: Y axes point down.
        p.axes[AXIS_LEFTX] = stick(SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX));
        p.axes[AXIS_LEFTY] = stick(SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY));
        p.axes[AXIS_RIGHTX] = stick(SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_RIGHTX));
        p.axes[AXIS_RIGHTY] = stick(SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_RIGHTY));
        // Triggers 0..1, with the 360's threshold (XINPUT_GAMEPAD_TRIGGER_THRESHOLD, 30 of 255)
        for (int a = 0; a < 2; ++a) {
            Sint16 v = SDL_GameControllerGetAxis(c, a ? SDL_CONTROLLER_AXIS_TRIGGERRIGHT : SDL_CONTROLLER_AXIS_TRIGGERLEFT);
            float f = v / 32767.0f;
            p.axes[a ? AXIS_TRIGGERRIGHT : AXIS_TRIGGERLEFT] = f > 30.0f / 255.0f ? f : 0.0f;
        }
    }
}

int padPollAll(PadState history[PAD_HISTORY][MAX_PADS]) {
    padPoll(history[0]);
    return 1;
}

void padVibrate(int pad, float left, float right) {
    // Balatro sets the vibration every frame; only talk to the controller
    // when the value actually changes.
    static Uint16 lastL[MAX_PADS] = {0, 0, 0, 0};
    static Uint16 lastR[MAX_PADS] = {0, 0, 0, 0};
    if (pad < 0 || pad >= MAX_PADS || !g_pads[pad]) return;
    Uint16 l = (Uint16)(left * 65535.0f), r = (Uint16)(right * 65535.0f);
    if (l == lastL[pad] && r == lastR[pad]) return;
    lastL[pad] = l;
    lastR[pad] = r;
    SDL_GameControllerRumble(g_pads[pad], l, r, 0);
}

void keyPoll(std::vector<KeyEvent>& out) { (void)out; }

bool mousePosition(float& x, float& y) {
    x = 0;
    y = 0;
    return false;
}

// ------------------------------------------------------------------- audio
//
// SDL's Xbox audio driver (the AC97 at 48 kHz, 16-bit stereo); its callback
// runs on SDL's audio thread and pulls blocks from the runtime's mixer.
namespace {
SDL_AudioDeviceID g_audioDev = 0;
AudioCallback g_audioCb = NULL;
void* g_audioUser = NULL;

void SDLCALL sdlAudio(void*, Uint8* stream, int len) { g_audioCb((i16*)stream, len / 4, g_audioUser); }
}  // namespace

bool audioStart(AudioCallback cb, void* user) {
    g_audioCb = cb;
    g_audioUser = user;
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = AUDIO_RATE;
    want.format = AUDIO_S16LSB;
    want.channels = 2;
    want.samples = 1024;
    want.callback = sdlAudio;
    g_audioDev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!g_audioDev) {
        log("[ogx] audio: %s", SDL_GetError());
        return false;
    }
    if (have.freq != AUDIO_RATE || have.format != AUDIO_S16LSB || have.channels != 2) {
        log("[ogx] audio: got %d Hz, format %x, %d channels", have.freq, have.format, have.channels);
        SDL_CloseAudioDevice(g_audioDev);
        g_audioDev = 0;
        return false;
    }
    log("[ogx] audio: %d Hz, %d-frame buffers", have.freq, have.samples);
    SDL_PauseAudioDevice(g_audioDev, 0);
    return true;
}

void audioStop() {
    if (!g_audioDev) return;
    SDL_CloseAudioDevice(g_audioDev);
    g_audioDev = 0;
}

// ------------------------------------------------------------------- system
bool userName(std::string& name) {
    (void)name;
    return false;
}

int processorCount() { return 1; }

double fixedTimestep() { return 0.0; }

void allowScreenshots(bool on) { (void)on; }

bool screenshotRequested(std::string& path) {
    (void)path;
    return false;
}

}  // namespace plat
