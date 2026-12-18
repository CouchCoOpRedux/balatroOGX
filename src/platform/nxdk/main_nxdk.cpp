// Original Xbox entry point (nxdk).
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

#include "../../runtime/runtime.h"
#include "../platform.h"

namespace {

int g_exitCode = 0;

// Lua and Balatro's UI code recurse deeply, so the game runs on a thread
// with a large stack instead of nxdk's main thread.
DWORD WINAPI gameThread(LPVOID) {
    char arg0[] = "D:\\default.xbe";
    char* argv[] = {arg0, NULL};
    g_exitCode = rt::run(1, argv);
    return 0;
}

}  // namespace

int main() {
    HANDLE h = CreateThread(NULL, 4 * 1024 * 1024, gameThread, NULL, 0, NULL);
    if (h) {
        WaitForSingleObject(h, INFINITE);
        CloseHandle(h);
    } else {
        plat::Config cfg;
        plat::init(cfg);
        plat::fatal("Couldn't start the game thread");
        plat::shutdown();
        Sleep(10000);
    }
    // Back to the dashboard.
    HalReturnToFirmware(HalQuickRebootRoutine);
    return g_exitCode;
}
