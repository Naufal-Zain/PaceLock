#include "../common/shared_config.h"
#include "dxgi_hook.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {

HANDLE g_shmHandle = nullptr;
RtssLiteConfig* g_sharedCfg = nullptr;
HMODULE g_selfModule = nullptr;

bool OpenOrCreateSharedConfig() {
    g_shmHandle = CreateFileMappingW(
        INVALID_HANDLE_VALUE,
        nullptr,
        PAGE_READWRITE,
        0,
        sizeof(RtssLiteConfig),
        RTSS_LITE_SHM_NAME);

    if (!g_shmHandle) {
        return false;
    }

    bool alreadyExists = (GetLastError() == ERROR_ALREADY_EXISTS);
    g_sharedCfg = static_cast<RtssLiteConfig*>(
        MapViewOfFile(g_shmHandle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(RtssLiteConfig)));

    if (!g_sharedCfg) {
        CloseHandle(g_shmHandle);
        g_shmHandle = nullptr;
        return false;
    }

    if (!alreadyExists || g_sharedCfg->magic != RTSS_LITE_MAGIC) {
        g_sharedCfg->magic = RTSS_LITE_MAGIC;
        g_sharedCfg->version = RTSS_LITE_VERSION;
        g_sharedCfg->enabled = 1;
        g_sharedCfg->targetFps = 60;
        g_sharedCfg->spinWaitMarginUs = 2000;
        g_sharedCfg->frameCount = 0;
        g_sharedCfg->lastFrametimeMs = 0.0;
        g_sharedCfg->avgFrametimeMs = 0.0;
        g_sharedCfg->minFrametimeMs = 0.0;
        g_sharedCfg->maxFrametimeMs = 0.0;
    }
    g_sharedCfg->hookedPid = GetCurrentProcessId();
    return true;
}

DWORD WINAPI InitThread(LPVOID) {
    if (OpenOrCreateSharedConfig()) {
        InstallDxgiHooks(g_sharedCfg);
    }
    return 0;
}

void Cleanup() {
    RemoveDxgiHooks();
    if (g_sharedCfg) {
        if (g_sharedCfg->hookedPid == GetCurrentProcessId()) {
            g_sharedCfg->hookedPid = 0;
        }
        UnmapViewOfFile(g_sharedCfg);
        g_sharedCfg = nullptr;
    }
    if (g_shmHandle) {
        CloseHandle(g_shmHandle);
        g_shmHandle = nullptr;
    }
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_selfModule = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE th = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (th) {
            CloseHandle(th);
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        Cleanup();
    }
    return TRUE;
}
