#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <vector>

#include "../common/shared_config.h"
#include "injector.h"
#include "gui_window.h"

namespace {

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT_PTR TIMER_UPDATE_TIP = 1;
constexpr UINT_PTR TIMER_AUTO_INJECT = 2;
constexpr UINT_PTR TIMER_GUI_STATS = 3;

enum MenuCmd : UINT {
    CMD_OPEN_GUI = 1000,
    CMD_TOGGLE = 1001,
    CMD_CUSTOM_FPS = 1002,
    CMD_AUTO_INJECT = 1003,
    CMD_EXIT = 1004,
    CMD_FPS_UNLIMITED = 1100,
    CMD_FPS_30 = 1130,
    CMD_FPS_45 = 1145,
    CMD_FPS_60 = 1160,
    CMD_FPS_75 = 1175,
    CMD_FPS_90 = 1190,
    CMD_FPS_120 = 1220,
    CMD_FPS_144 = 1244,
    CMD_FPS_165 = 1265,
    CMD_FPS_240 = 1340,
    CMD_PROC_BASE = 2000
};

enum HotkeyId : int {
    HK_TOGGLE = 1,
    HK_FPS_UP = 2,
    HK_FPS_DOWN = 3,
    HK_UNLIMITED = 4
};

HANDLE g_shmHandle = nullptr;
RtssLiteConfig* g_cfg = nullptr;
HWND g_hwnd = nullptr;
NOTIFYICONDATAW g_nid{};

std::wstring g_dllPath;
std::wstring g_iniPath;
std::wstring g_targetExe;
bool g_autoInject = false;
std::vector<ProcessInfo> g_lastProcs;

// Custom FPS dialog state
HWND g_dlgHwnd = nullptr;
HWND g_editFps = nullptr;
HWND g_editSpin = nullptr;
HWND g_editExe = nullptr;

std::wstring GetExeDir() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring path(buf);
    size_t pos = path.find_last_of(L"\\/");
    return (pos != std::wstring::npos) ? path.substr(0, pos) : L".";
}

void LoadIni() {
    if (!g_cfg) return;
    g_cfg->targetFps = GetPrivateProfileIntW(L"Settings", L"TargetFPS", 60, g_iniPath.c_str());
    g_cfg->enabled = GetPrivateProfileIntW(L"Settings", L"Enabled", 1, g_iniPath.c_str()) ? 1 : 0;
    g_cfg->spinWaitMarginUs = GetPrivateProfileIntW(L"Settings", L"SpinWaitUs", 2000, g_iniPath.c_str());
    g_autoInject = GetPrivateProfileIntW(L"Settings", L"AutoInject", 0, g_iniPath.c_str()) != 0;

    wchar_t exeBuf[260]{};
    GetPrivateProfileStringW(L"Settings", L"TargetExe", L"", exeBuf, 260, g_iniPath.c_str());
    g_targetExe = exeBuf;
}

void SaveIni() {
    if (!g_cfg) return;
    wchar_t buf[32];
    swprintf_s(buf, L"%u", g_cfg->targetFps);
    WritePrivateProfileStringW(L"Settings", L"TargetFPS", buf, g_iniPath.c_str());
    swprintf_s(buf, L"%u", g_cfg->enabled);
    WritePrivateProfileStringW(L"Settings", L"Enabled", buf, g_iniPath.c_str());
    swprintf_s(buf, L"%u", g_cfg->spinWaitMarginUs);
    WritePrivateProfileStringW(L"Settings", L"SpinWaitUs", buf, g_iniPath.c_str());
    WritePrivateProfileStringW(L"Settings", L"AutoInject", g_autoInject ? L"1" : L"0", g_iniPath.c_str());
    WritePrivateProfileStringW(L"Settings", L"TargetExe", g_targetExe.c_str(), g_iniPath.c_str());
}

bool InitSharedConfig() {
    g_shmHandle = CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
        sizeof(RtssLiteConfig), RTSS_LITE_SHM_NAME);
    if (!g_shmHandle) return false;

    bool exists = (GetLastError() == ERROR_ALREADY_EXISTS);
    g_cfg = static_cast<RtssLiteConfig*>(
        MapViewOfFile(g_shmHandle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(RtssLiteConfig)));
    if (!g_cfg) {
        CloseHandle(g_shmHandle);
        g_shmHandle = nullptr;
        return false;
    }

    if (!exists || g_cfg->magic != RTSS_LITE_MAGIC) {
        g_cfg->magic = RTSS_LITE_MAGIC;
        g_cfg->version = RTSS_LITE_VERSION;
        g_cfg->enabled = 1;
        g_cfg->targetFps = 60;
        g_cfg->spinWaitMarginUs = 2000;
        g_cfg->hookedPid = 0;
        g_cfg->frameCount = 0;
        g_cfg->lastFrametimeMs = 0.0;
        g_cfg->avgFrametimeMs = 0.0;
        g_cfg->minFrametimeMs = 0.0;
        g_cfg->maxFrametimeMs = 0.0;
    }
    return true;
}

void UpdateTrayTooltip() {
    if (!g_cfg) return;
    wchar_t tip[128]{};
    const wchar_t* state = g_cfg->enabled ? L"ON" : L"OFF";

    if (g_cfg->hookedPid != 0 && g_cfg->avgFrametimeMs > 0.01) {
        double fps = 1000.0 / g_cfg->avgFrametimeMs;
        swprintf_s(tip, L"PaceLock [%s] Limit:%u | %.1f FPS (%.2f ms)",
                   state, g_cfg->targetFps, fps, g_cfg->avgFrametimeMs);
    } else if (g_cfg->targetFps == 0) {
        swprintf_s(tip, L"PaceLock [%s] Limit: Unlimited", state);
    } else {
        swprintf_s(tip, L"PaceLock [%s] Limit: %u FPS", state, g_cfg->targetFps);
    }

    wcsncpy_s(g_nid.szTip, tip, _TRUNCATE);
    g_nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void ShowBalloon(const wchar_t* title, const wchar_t* msg) {
    g_nid.uFlags = NIF_INFO;
    wcsncpy_s(g_nid.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(g_nid.szInfo, msg, _TRUNCATE);
    g_nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void TryInjectIntoPid(uint32_t pid, const std::wstring& exeName, bool silentIfLoaded) {
    if (IsDllLoadedInProcess(pid, L"pacelock_hook64.dll")) {
        if (!silentIfLoaded) {
            ShowBalloon(L"PaceLock", L"Game sudah ter-hook.");
        }
        return;
    }
    std::wstring err;
    if (InjectDll(pid, g_dllPath, err)) {
        wchar_t msg[200]{};
        swprintf_s(msg, L"Hook aktif di %s (PID %u)", exeName.c_str(), pid);
        ShowBalloon(L"PaceLock", msg);
    } else if (!silentIfLoaded) {
        ShowBalloon(L"PaceLock Inject Gagal", err.c_str());
    }
}

void RunAutoInjectCheck() {
    if (!g_autoInject || g_targetExe.empty()) return;
    auto pids = FindProcessesByName(g_targetExe);
    for (uint32_t pid : pids) {
        TryInjectIntoPid(pid, g_targetExe, true);
    }
}

LRESULT CALLBACK CustomDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        HFONT hFont = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

        auto makeLabel = [&](const wchar_t* txt, int x, int y, int w, int h) {
            HWND lbl = CreateWindowW(L"STATIC", txt, WS_CHILD | WS_VISIBLE,
                                     x, y, w, h, hwnd, nullptr, nullptr, nullptr);
            SendMessageW(lbl, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
        };
        auto makeEdit = [&](const wchar_t* txt, int x, int y, int w, int h, DWORD style = 0) {
            HWND ed = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", txt,
                                      WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | style,
                                      x, y, w, h, hwnd, nullptr, nullptr, nullptr);
            SendMessageW(ed, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
            return ed;
        };

        wchar_t fpsBuf[16], spinBuf[16];
        swprintf_s(fpsBuf, L"%u", g_cfg ? g_cfg->targetFps : 60);
        swprintf_s(spinBuf, L"%u", g_cfg ? g_cfg->spinWaitMarginUs : 2000);

        makeLabel(L"Target FPS (0 = Unlimited):", 16, 16, 170, 20);
        g_editFps = makeEdit(fpsBuf, 195, 14, 110, 22, ES_NUMBER);

        makeLabel(L"Spin-Wait Margin (us):", 16, 48, 170, 20);
        g_editSpin = makeEdit(spinBuf, 195, 46, 110, 22, ES_NUMBER);

        makeLabel(L"Auto-Inject EXE (opsional):", 16, 80, 170, 20);
        g_editExe = makeEdit(g_targetExe.c_str(), 195, 78, 110, 22);

        HWND btnOk = CreateWindowW(L"BUTTON", L"Apply",
                                   WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                   135, 118, 80, 26, hwnd,
                                   reinterpret_cast<HMENU>(IDOK), nullptr, nullptr);
        SendMessageW(btnOk, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);

        HWND btnCancel = CreateWindowW(L"BUTTON", L"Cancel",
                                       WS_CHILD | WS_VISIBLE,
                                       225, 118, 80, 26, hwnd,
                                       reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);
        SendMessageW(btnCancel, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK) {
            wchar_t buf[260]{};
            GetWindowTextW(g_editFps, buf, 32);
            uint32_t fps = static_cast<uint32_t>(_wtoi(buf));

            GetWindowTextW(g_editSpin, buf, 32);
            uint32_t spin = static_cast<uint32_t>(_wtoi(buf));
            if (spin < 200) spin = 200;
            if (spin > 8000) spin = 8000;

            GetWindowTextW(g_editExe, buf, 260);
            g_targetExe = buf;

            if (g_cfg) {
                g_cfg->targetFps = fps;
                g_cfg->spinWaitMarginUs = spin;
            }
            SaveIni();
            UpdateTrayTooltip();
            DestroyWindow(hwnd);
            g_dlgHwnd = nullptr;
            return 0;
        } else if (LOWORD(wParam) == IDCANCEL) {
            DestroyWindow(hwnd);
            g_dlgHwnd = nullptr;
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        g_dlgHwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void OpenCustomDialog() {
    if (g_dlgHwnd && IsWindow(g_dlgHwnd)) {
        SetForegroundWindow(g_dlgHwnd);
        return;
    }

    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = CustomDlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"RTSSLiteSettingsDlg";
        RegisterClassExW(&wc);
        registered = true;
    }

    int sx = (GetSystemMetrics(SM_CXSCREEN) - 330) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - 190) / 2;
    g_dlgHwnd = CreateWindowExW(
        WS_EX_TOPMOST, L"RTSSLiteSettingsDlg", L"PaceLock Settings",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        sx, sy, 330, 190, g_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    ShowWindow(g_dlgHwnd, SW_SHOW);
    SetForegroundWindow(g_dlgHwnd);
}

void ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();

    wchar_t statusLine[128]{};
    if (g_cfg && g_cfg->hookedPid != 0 && g_cfg->avgFrametimeMs > 0.01) {
        swprintf_s(statusLine, L"Live: %.1f FPS | Avg %.2fms (%.2f-%.2f)",
                   1000.0 / g_cfg->avgFrametimeMs,
                   g_cfg->avgFrametimeMs, g_cfg->minFrametimeMs, g_cfg->maxFrametimeMs);
    } else {
        swprintf_s(statusLine, L"Status: %s (%u FPS)",
                   (g_cfg && g_cfg->enabled) ? L"Active" : L"Bypassed",
                   g_cfg ? g_cfg->targetFps : 0);
    }
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, statusLine);
    AppendMenuW(menu, MF_STRING, CMD_OPEN_GUI, L"Open Control Panel");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    UINT toggleFlags = MF_STRING | ((g_cfg && g_cfg->enabled) ? MF_CHECKED : 0);
    AppendMenuW(menu, toggleFlags, CMD_TOGGLE, L"Enable Limiter\tCtrl+Alt+F12");

    HMENU fpsMenu = CreatePopupMenu();
    auto addPreset = [&](UINT cmd, uint32_t fps, const wchar_t* label) {
        UINT f = MF_STRING | ((g_cfg && g_cfg->targetFps == fps) ? MF_CHECKED : 0);
        AppendMenuW(fpsMenu, f, cmd, label);
    };
    addPreset(CMD_FPS_30, 30, L"30 FPS");
    addPreset(CMD_FPS_45, 45, L"45 FPS");
    addPreset(CMD_FPS_60, 60, L"60 FPS");
    addPreset(CMD_FPS_75, 75, L"75 FPS");
    addPreset(CMD_FPS_90, 90, L"90 FPS");
    addPreset(CMD_FPS_120, 120, L"120 FPS");
    addPreset(CMD_FPS_144, 144, L"144 FPS");
    addPreset(CMD_FPS_165, 165, L"165 FPS");
    addPreset(CMD_FPS_240, 240, L"240 FPS");
    AppendMenuW(fpsMenu, MF_SEPARATOR, 0, nullptr);
    addPreset(CMD_FPS_UNLIMITED, 0, L"Unlimited (0)\tCtrl+Alt+0");

    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(fpsMenu), L"FPS Limit");
    AppendMenuW(menu, MF_STRING, CMD_CUSTOM_FPS, L"Custom FPS && Settings...");

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    // Process list submenu
    g_lastProcs = ListWindowed64Processes();
    HMENU procMenu = CreatePopupMenu();
    if (g_lastProcs.empty()) {
        AppendMenuW(procMenu, MF_STRING | MF_GRAYED, 0, L"(Tidak ada app 64-bit ditemukan)");
    } else {
        for (size_t i = 0; i < g_lastProcs.size() && i < 30; ++i) {
            wchar_t item[160]{};
            swprintf_s(item, L"%s (PID %u)", g_lastProcs[i].exeName.c_str(), g_lastProcs[i].pid);
            AppendMenuW(procMenu, MF_STRING, CMD_PROC_BASE + static_cast<UINT>(i), item);
        }
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(procMenu), L"Inject into Running Game");

    wchar_t autoLabel[128]{};
    if (g_targetExe.empty()) {
        wcscpy_s(autoLabel, L"Auto-Inject Watch (belum pilih exe)");
    } else {
        swprintf_s(autoLabel, L"Auto-Inject Watch (%s)", g_targetExe.c_str());
    }
    AppendMenuW(menu, MF_STRING | (g_autoInject ? MF_CHECKED : 0), CMD_AUTO_INJECT, autoLabel);

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_EXIT, L"Exit");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g_hwnd, nullptr);
    PostMessageW(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_TRAYICON:
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
            ShowTrayMenu();
        } else if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
            ShowGuiWindow();
        }
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_UPDATE_TIP) {
            UpdateTrayTooltip();
        } else if (wParam == TIMER_AUTO_INJECT) {
            RunAutoInjectCheck();
        } else if (wParam == TIMER_GUI_STATS) {
            RefreshGuiStats();
        }
        return 0;

    case WM_HOTKEY:
        if (!g_cfg) break;
        if (wParam == HK_TOGGLE) {
            g_cfg->enabled = g_cfg->enabled ? 0 : 1;
        } else if (wParam == HK_FPS_UP) {
            g_cfg->targetFps = (g_cfg->targetFps == 0) ? 60 : (g_cfg->targetFps + 5);
        } else if (wParam == HK_FPS_DOWN) {
            if (g_cfg->targetFps > 15) g_cfg->targetFps -= 5;
        } else if (wParam == HK_UNLIMITED) {
            g_cfg->targetFps = 0;
        }
        SaveIni();
        UpdateTrayTooltip();
        return 0;

    case WM_COMMAND: {
        UINT cmd = LOWORD(wParam);
        if (cmd == CMD_OPEN_GUI) {
            ShowGuiWindow();
        } else if (cmd == CMD_TOGGLE && g_cfg) {
            g_cfg->enabled = g_cfg->enabled ? 0 : 1;
            SaveIni();
            UpdateTrayTooltip();
        } else if (cmd == CMD_CUSTOM_FPS) {
            OpenCustomDialog();
        } else if (cmd == CMD_AUTO_INJECT) {
            g_autoInject = !g_autoInject;
            SaveIni();
        } else if (cmd == CMD_EXIT) {
            DestroyWindow(hwnd);
        } else if (cmd >= CMD_FPS_UNLIMITED && cmd <= CMD_FPS_240 && g_cfg) {
            switch (cmd) {
            case CMD_FPS_UNLIMITED: g_cfg->targetFps = 0; break;
            case CMD_FPS_30:  g_cfg->targetFps = 30; break;
            case CMD_FPS_45:  g_cfg->targetFps = 45; break;
            case CMD_FPS_60:  g_cfg->targetFps = 60; break;
            case CMD_FPS_75:  g_cfg->targetFps = 75; break;
            case CMD_FPS_90:  g_cfg->targetFps = 90; break;
            case CMD_FPS_120: g_cfg->targetFps = 120; break;
            case CMD_FPS_144: g_cfg->targetFps = 144; break;
            case CMD_FPS_165: g_cfg->targetFps = 165; break;
            case CMD_FPS_240: g_cfg->targetFps = 240; break;
            }
            SaveIni();
            UpdateTrayTooltip();
        } else if (cmd >= CMD_PROC_BASE && cmd < CMD_PROC_BASE + 100) {
            size_t idx = cmd - CMD_PROC_BASE;
            if (idx < g_lastProcs.size()) {
                g_targetExe = g_lastProcs[idx].exeName;
                SaveIni();
                TryInjectIntoPid(g_lastProcs[idx].pid, g_lastProcs[idx].exeName, false);
            }
        }
        return 0;
    }

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_UPDATE_TIP);
        KillTimer(hwnd, TIMER_AUTO_INJECT);
        KillTimer(hwnd, TIMER_GUI_STATS);
        DestroyGuiWindow();
        UnregisterHotKey(hwnd, HK_TOGGLE);
        UnregisterHotKey(hwnd, HK_FPS_UP);
        UnregisterHotKey(hwnd, HK_FPS_DOWN);
        UnregisterHotKey(hwnd, HK_UNLIMITED);
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\RTSSLite_TrayMutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    std::wstring dir = GetExeDir();
    g_dllPath = dir + L"\\pacelock_hook64.dll";
    g_iniPath = dir + L"\\pacelock.ini";

    if (!InitSharedConfig()) {
        MessageBoxW(nullptr, L"Gagal membuat Shared Memory.", L"PaceLock", MB_ICONERROR);
        return 1;
    }
    LoadIni();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"RTSSLiteTrayWnd";
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"PaceLock", 0,
                             0, 0, 0, 0, HWND_MESSAGE, nullptr, hInstance, nullptr);

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_nid.szTip, L"PaceLock");
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    UpdateTrayTooltip();

    RegisterHotKey(g_hwnd, HK_TOGGLE, MOD_CONTROL | MOD_ALT, VK_F12);
    RegisterHotKey(g_hwnd, HK_FPS_UP, MOD_CONTROL | MOD_ALT, VK_UP);
    RegisterHotKey(g_hwnd, HK_FPS_DOWN, MOD_CONTROL | MOD_ALT, VK_DOWN);
    RegisterHotKey(g_hwnd, HK_UNLIMITED, MOD_CONTROL | MOD_ALT, '0');

    SetTimer(g_hwnd, TIMER_UPDATE_TIP, 500, nullptr);
    SetTimer(g_hwnd, TIMER_AUTO_INJECT, 2000, nullptr);
    SetTimer(g_hwnd, TIMER_GUI_STATS, 100, nullptr);

    GuiCallbacks cb{};
    cb.targetExe = &g_targetExe;
    cb.autoInject = &g_autoInject;
    cb.onConfigChanged = []() {
        SaveIni();
        UpdateTrayTooltip();
    };
    cb.onInjectPid = [](uint32_t pid, const std::wstring& exeName) {
        g_targetExe = exeName;
        SaveIni();
        TryInjectIntoPid(pid, exeName, false);
    };
    cb.onSetAutoInject = [](bool enabled, const std::wstring& exeName) {
        g_autoInject = enabled;
        if (!exeName.empty()) g_targetExe = exeName;
        SaveIni();
    };
    InitGuiWindow(hInstance, g_hwnd, g_cfg, cb);
    ShowGuiWindow();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_cfg) UnmapViewOfFile(g_cfg);
    if (g_shmHandle) CloseHandle(g_shmHandle);
    if (mutex) CloseHandle(mutex);
    return 0;
}
