#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include "../common/shared_config.h"

struct GuiCallbacks {
    void (*onConfigChanged)() = nullptr;
    void (*onInjectPid)(uint32_t pid, const std::wstring& exeName) = nullptr;
    void (*onSetAutoInject)(bool enabled, const std::wstring& exeName) = nullptr;
    std::wstring* targetExe = nullptr;
    bool* autoInject = nullptr;
};

void InitGuiWindow(HINSTANCE hInstance, HWND trayHwnd, RtssLiteConfig* cfg, const GuiCallbacks& cb);
void ShowGuiWindow();
void HideGuiWindow();
void DestroyGuiWindow();
void RefreshGuiStats();
