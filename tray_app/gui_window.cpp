#include "gui_window.h"
#include "injector.h"

#include <dwmapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include <deque>
#include <algorithm>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace {

constexpr int WIN_W = 420;
constexpr int WIN_H = 445;

enum CtrlId : int {
    IDC_BTN_TOGGLE = 3001,
    IDC_EDIT_FPS = 3002,
    IDC_BTN_APPLY = 3003,
    IDC_PRESET_30 = 3010,
    IDC_PRESET_60 = 3011,
    IDC_PRESET_90 = 3012,
    IDC_PRESET_120 = 3013,
    IDC_PRESET_144 = 3014,
    IDC_PRESET_UNLIM = 3015,
    IDC_COMBO_PROC = 3020,
    IDC_BTN_REFRESH = 3021,
    IDC_BTN_INJECT = 3022,
    IDC_CHK_AUTOINJECT = 3023,
    IDC_EDIT_SPIN = 3024
};

HINSTANCE g_hInst = nullptr;
HWND g_trayHwnd = nullptr;
HWND g_guiHwnd = nullptr;
RtssLiteConfig* g_cfg = nullptr;
GuiCallbacks g_cb{};

// Controls
HWND g_btnToggle = nullptr;
HWND g_editFps = nullptr;
HWND g_editSpin = nullptr;
HWND g_comboProc = nullptr;
HWND g_chkAuto = nullptr;

// Theme colors
constexpr COLORREF COL_BG      = RGB(20, 22, 27);
constexpr COLORREF COL_CARD    = RGB(29, 32, 40);
constexpr COLORREF COL_BORDER  = RGB(48, 53, 66);
constexpr COLORREF COL_TEXT    = RGB(236, 240, 248);
constexpr COLORREF COL_MUTED   = RGB(145, 154, 173);
constexpr COLORREF COL_ACCENT  = RGB(64, 156, 255);
constexpr COLORREF COL_GREEN   = RGB(52, 211, 153);
constexpr COLORREF COL_RED     = RGB(248, 113, 113);

HBRUSH g_brBg = nullptr;
HBRUSH g_brCard = nullptr;
HFONT g_fontUi = nullptr;
HFONT g_fontBold = nullptr;
HFONT g_fontBig = nullptr;
HFONT g_fontSmall = nullptr;

std::vector<ProcessInfo> g_procs;
std::deque<double> g_frametimes;
uint64_t g_lastFrameCount = 0;

void PopulateProcesses() {
    if (!g_comboProc) return;
    SendMessageW(g_comboProc, CB_RESETCONTENT, 0, 0);
    g_procs = ListWindowed64Processes();

    int selectIdx = -1;
    for (size_t i = 0; i < g_procs.size(); ++i) {
        wchar_t label[180]{};
        swprintf_s(label, L"%s  (PID %u)", g_procs[i].exeName.c_str(), g_procs[i].pid);
        SendMessageW(g_comboProc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        if (g_cb.targetExe && !g_cb.targetExe->empty() &&
            _wcsicmp(g_procs[i].exeName.c_str(), g_cb.targetExe->c_str()) == 0) {
            selectIdx = static_cast<int>(i);
        }
    }
    if (selectIdx >= 0) {
        SendMessageW(g_comboProc, CB_SETCURSEL, selectIdx, 0);
    } else if (!g_procs.empty()) {
        SendMessageW(g_comboProc, CB_SETCURSEL, 0, 0);
    }
}

void SyncControlsFromConfig() {
    if (!g_guiHwnd || !g_cfg) return;
    wchar_t buf[32]{};
    swprintf_s(buf, L"%u", g_cfg->targetFps);
    SetWindowTextW(g_editFps, buf);

    swprintf_s(buf, L"%u", g_cfg->spinWaitMarginUs);
    SetWindowTextW(g_editSpin, buf);

    SetWindowTextW(g_btnToggle, g_cfg->enabled ? L"Limiter: ON" : L"Limiter: OFF");
    if (g_chkAuto && g_cb.autoInject) {
        SendMessageW(g_chkAuto, BM_SETCHECK, *g_cb.autoInject ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

void DrawFrametimeGraph(HDC hdc, RECT rc) {
    // Card background + border
    FillRect(hdc, &rc, g_brCard);
    HPEN penBorder = CreatePen(PS_SOLID, 1, COL_BORDER);
    HGDIOBJ oldPen = SelectObject(hdc, penBorder);
    HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, 8, 8);

    // Graph area padding
    RECT gr{rc.left + 12, rc.top + 26, rc.right - 12, rc.bottom - 12};
    int gw = gr.right - gr.left;
    int gh = gr.bottom - gr.top;

    // Header text inside graph card
    SetBkMode(hdc, TRANSPARENT);
    SelectObject(hdc, g_fontSmall);
    SetTextColor(hdc, COL_MUTED);
    TextOutW(hdc, rc.left + 12, rc.top + 6, L"FRAMETIME GRAPH (ms)", 20);

    double targetMs = (g_cfg && g_cfg->enabled && g_cfg->targetFps > 0)
        ? (1000.0 / static_cast<double>(g_cfg->targetFps))
        : 16.67;
    double maxScale = (std::max)(33.33, targetMs * 2.0);

    wchar_t scaleTxt[64]{};
    swprintf_s(scaleTxt, L"Target: %.2f ms", targetMs);
    SIZE sz{};
    GetTextExtentPoint32W(hdc, scaleTxt, static_cast<int>(wcslen(scaleTxt)), &sz);
    TextOutW(hdc, rc.right - 12 - sz.cx, rc.top + 6, scaleTxt, static_cast<int>(wcslen(scaleTxt)));

    // Target dashed line
    int targetY = gr.bottom - static_cast<int>((targetMs / maxScale) * gh);
    targetY = (std::max)(static_cast<int>(gr.top), (std::min)(static_cast<int>(gr.bottom), targetY));
    HPEN penTarget = CreatePen(PS_DOT, 1, RGB(75, 85, 105));
    SelectObject(hdc, penTarget);
    MoveToEx(hdc, gr.left, targetY, nullptr);
    LineTo(hdc, gr.right, targetY);

    // Frametime polyline
    if (g_frametimes.size() >= 2 && gw > 0 && gh > 0) {
        HPEN penLine = CreatePen(PS_SOLID, 2, COL_GREEN);
        SelectObject(hdc, penLine);
        const size_t n = g_frametimes.size();
        for (size_t i = 0; i < n; ++i) {
            int x = gr.left + static_cast<int>((static_cast<double>(i) / 119.0) * gw);
            double v = (std::min)(maxScale, (std::max)(0.0, g_frametimes[i]));
            int y = gr.bottom - static_cast<int>((v / maxScale) * gh);
            if (i == 0) {
                MoveToEx(hdc, x, y, nullptr);
            } else {
                LineTo(hdc, x, y);
            }
        }
        SelectObject(hdc, oldPen);
        DeleteObject(penLine);
    }

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(penTarget);
    DeleteObject(penBorder);
}

void PaintGui(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT client{};
    GetClientRect(hwnd, &client);

    // Double buffer
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    FillRect(mem, &client, g_brBg);
    SetBkMode(mem, TRANSPARENT);

    // Top status card
    RECT statusCard{14, 12, WIN_W - 14, 86};
    FillRect(mem, &statusCard, g_brCard);
    HPEN penB = CreatePen(PS_SOLID, 1, COL_BORDER);
    HGDIOBJ oldP = SelectObject(mem, penB);
    HGDIOBJ oldBr = SelectObject(mem, GetStockObject(NULL_BRUSH));
    RoundRect(mem, statusCard.left, statusCard.top, statusCard.right, statusCard.bottom, 8, 8);
    SelectObject(mem, oldP);
    SelectObject(mem, oldBr);
    DeleteObject(penB);

    // Live FPS readout
    wchar_t fpsStr[64] = L"--.- FPS";
    wchar_t subStr[96] = L"Waiting for hooked DX11/DX12 game...";
    COLORREF fpsCol = COL_MUTED;

    if (g_cfg) {
        if (g_cfg->hookedPid != 0 && g_cfg->avgFrametimeMs > 0.01) {
            double fps = 1000.0 / g_cfg->avgFrametimeMs;
            swprintf_s(fpsStr, L"%.1f FPS", fps);
            swprintf_s(subStr, L"Avg %.2f ms  |  Min %.2f  |  Max %.2f ms",
                       g_cfg->avgFrametimeMs, g_cfg->minFrametimeMs, g_cfg->maxFrametimeMs);
            fpsCol = g_cfg->enabled ? COL_GREEN : COL_ACCENT;
        } else {
            swprintf_s(fpsStr, L"%u FPS Limit", g_cfg->targetFps);
            swprintf_s(subStr, L"%s  |  Inject ke game 64-bit di bawah",
                       g_cfg->enabled ? L"Active" : L"Bypassed");
            fpsCol = g_cfg->enabled ? COL_TEXT : COL_RED;
        }
    }

    SelectObject(mem, g_fontBig);
    SetTextColor(mem, fpsCol);
    TextOutW(mem, 26, 20, fpsStr, static_cast<int>(wcslen(fpsStr)));

    SelectObject(mem, g_fontSmall);
    SetTextColor(mem, COL_MUTED);
    TextOutW(mem, 26, 56, subStr, static_cast<int>(wcslen(subStr)));

    // Labels for sections
    SelectObject(mem, g_fontBold);
    SetTextColor(mem, COL_TEXT);
    TextOutW(mem, 16, 98, L"FPS Limit", 9);
    TextOutW(mem, 16, 276, L"Target Process (64-bit DX11/DX12)", 33);

    SelectObject(mem, g_fontSmall);
    SetTextColor(mem, COL_MUTED);
    TextOutW(mem, 16, 356, L"Spin-Wait (us):", 15);
    TextOutW(mem, 16, 386, L"Hotkeys: Ctrl+Alt+F12 Toggle  |  Ctrl+Alt+Up/Down +/-5  |  Ctrl+Alt+0 Unlim", 76);

    // Frametime graph card
    RECT graphCard{14, 174, WIN_W - 14, 266};
    DrawFrametimeGraph(mem, graphCard);

    BitBlt(hdc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK GuiWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

        auto mkBtn = [&](const wchar_t* txt, int x, int y, int w, int h, int id) {
            HWND b = CreateWindowW(L"BUTTON", txt, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   g_hInst, nullptr);
            SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUi), TRUE);
            return b;
        };

        g_btnToggle = mkBtn(L"Limiter: ON", WIN_W - 126, 26, 100, 30, IDC_BTN_TOGGLE);

        // FPS input + Apply + Presets
        g_editFps = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"60",
                                    WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER,
                                    16, 120, 68, 24, hwnd,
                                    reinterpret_cast<HMENU>(IDC_EDIT_FPS), g_hInst, nullptr);
        SendMessageW(g_editFps, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUi), TRUE);

        mkBtn(L"Apply", 90, 119, 58, 26, IDC_BTN_APPLY);

        // Quick preset buttons
        int px = 158;
        mkBtn(L"30",  px,       119, 36, 26, IDC_PRESET_30);
        mkBtn(L"60",  px + 40,  119, 36, 26, IDC_PRESET_60);
        mkBtn(L"90",  px + 80,  119, 36, 26, IDC_PRESET_90);
        mkBtn(L"120", px + 120, 119, 40, 26, IDC_PRESET_120);
        mkBtn(L"144", px + 164, 119, 40, 26, IDC_PRESET_144);
        mkBtn(L"Unl", px + 208, 119, 40, 26, IDC_PRESET_UNLIM);

        // Process selector + Refresh + Inject
        g_comboProc = CreateWindowW(L"COMBOBOX", L"",
                                    WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                    16, 298, 244, 220, hwnd,
                                    reinterpret_cast<HMENU>(IDC_COMBO_PROC), g_hInst, nullptr);
        SendMessageW(g_comboProc, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUi), TRUE);

        mkBtn(L"Refresh", 268, 297, 66, 25, IDC_BTN_REFRESH);
        mkBtn(L"Inject",  340, 297, 64, 25, IDC_BTN_INJECT);

        g_chkAuto = CreateWindowW(L"BUTTON", L"Auto-Inject saat game dibuka",
                                  WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                  16, 330, 220, 20, hwnd,
                                  reinterpret_cast<HMENU>(IDC_CHK_AUTOINJECT), g_hInst, nullptr);
        SendMessageW(g_chkAuto, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUi), TRUE);

        g_editSpin = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"2000",
                                     WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER,
                                     112, 353, 60, 22, hwnd,
                                     reinterpret_cast<HMENU>(IDC_EDIT_SPIN), g_hInst, nullptr);
        SendMessageW(g_editSpin, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontUi), TRUE);

        PopulateProcesses();
        SyncControlsFromConfig();
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, COL_TEXT);
        SetBkColor(hdc, COL_BG);
        return reinterpret_cast<LRESULT>(g_brBg);
    }

    case WM_PAINT:
        PaintGui(hwnd);
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        auto setFps = [&](uint32_t fps) {
            if (!g_cfg) return;
            g_cfg->targetFps = fps;
            wchar_t b[16]{};
            swprintf_s(b, L"%u", fps);
            SetWindowTextW(g_editFps, b);
            if (g_cb.onConfigChanged) g_cb.onConfigChanged();
            InvalidateRect(hwnd, nullptr, FALSE);
        };

        if (id == IDC_BTN_TOGGLE && g_cfg) {
            g_cfg->enabled = g_cfg->enabled ? 0 : 1;
            SyncControlsFromConfig();
            if (g_cb.onConfigChanged) g_cb.onConfigChanged();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (id == IDC_BTN_APPLY && g_cfg) {
            wchar_t buf[32]{};
            GetWindowTextW(g_editFps, buf, 32);
            uint32_t fps = static_cast<uint32_t>(_wtoi(buf));
            GetWindowTextW(g_editSpin, buf, 32);
            uint32_t spin = static_cast<uint32_t>(_wtoi(buf));
            if (spin < 200) spin = 200;
            if (spin > 8000) spin = 8000;
            g_cfg->targetFps = fps;
            g_cfg->spinWaitMarginUs = spin;
            SyncControlsFromConfig();
            if (g_cb.onConfigChanged) g_cb.onConfigChanged();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (id == IDC_PRESET_30) setFps(30);
        else if (id == IDC_PRESET_60) setFps(60);
        else if (id == IDC_PRESET_90) setFps(90);
        else if (id == IDC_PRESET_120) setFps(120);
        else if (id == IDC_PRESET_144) setFps(144);
        else if (id == IDC_PRESET_UNLIM) setFps(0);
        else if (id == IDC_BTN_REFRESH) {
            PopulateProcesses();
        } else if (id == IDC_BTN_INJECT) {
            int sel = static_cast<int>(SendMessageW(g_comboProc, CB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(g_procs.size())) {
                if (g_cb.onInjectPid) {
                    g_cb.onInjectPid(g_procs[sel].pid, g_procs[sel].exeName);
                }
            }
        } else if (id == IDC_CHK_AUTOINJECT) {
            bool chk = (SendMessageW(g_chkAuto, BM_GETCHECK, 0, 0) == BST_CHECKED);
            std::wstring exe;
            int sel = static_cast<int>(SendMessageW(g_comboProc, CB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < static_cast<int>(g_procs.size())) {
                exe = g_procs[sel].exeName;
            } else if (g_cb.targetExe) {
                exe = *g_cb.targetExe;
            }
            if (g_cb.onSetAutoInject) g_cb.onSetAutoInject(chk, exe);
        }
        return 0;
    }

    case WM_CLOSE:
        // Minimize to tray instead of exiting
        HideGuiWindow();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

void InitGuiWindow(HINSTANCE hInstance, HWND trayHwnd, RtssLiteConfig* cfg, const GuiCallbacks& cb) {
    g_hInst = hInstance;
    g_trayHwnd = trayHwnd;
    g_cfg = cfg;
    g_cb = cb;

    g_brBg = CreateSolidBrush(COL_BG);
    g_brCard = CreateSolidBrush(COL_CARD);
    g_fontUi = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_fontBold = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_fontBig = CreateFontW(26, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_fontSmall = CreateFontW(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = GuiWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = g_brBg;
    wc.lpszClassName = L"RTSSLiteMainGuiWnd";
    RegisterClassExW(&wc);

    int sx = (GetSystemMetrics(SM_CXSCREEN) - WIN_W) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - WIN_H) / 2;
    g_guiHwnd = CreateWindowExW(
        0, wc.lpszClassName, L"PaceLock  •  Frame Limiter",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        sx, sy, WIN_W, WIN_H, nullptr, nullptr, hInstance, nullptr);
}

void ShowGuiWindow() {
    if (!g_guiHwnd) return;
    PopulateProcesses();
    SyncControlsFromConfig();
    ShowWindow(g_guiHwnd, SW_SHOW);
    SetForegroundWindow(g_guiHwnd);
}

void HideGuiWindow() {
    if (g_guiHwnd) ShowWindow(g_guiHwnd, SW_HIDE);
}

void DestroyGuiWindow() {
    if (g_guiHwnd) {
        DestroyWindow(g_guiHwnd);
        g_guiHwnd = nullptr;
    }
    if (g_brBg) { DeleteObject(g_brBg); g_brBg = nullptr; }
    if (g_brCard) { DeleteObject(g_brCard); g_brCard = nullptr; }
    if (g_fontUi) { DeleteObject(g_fontUi); g_fontUi = nullptr; }
    if (g_fontBold) { DeleteObject(g_fontBold); g_fontBold = nullptr; }
    if (g_fontBig) { DeleteObject(g_fontBig); g_fontBig = nullptr; }
    if (g_fontSmall) { DeleteObject(g_fontSmall); g_fontSmall = nullptr; }
}

void RefreshGuiStats() {
    if (!g_guiHwnd || !g_cfg) return;
    if (g_cfg->frameCount != g_lastFrameCount && g_cfg->lastFrametimeMs > 0.01) {
        g_lastFrameCount = g_cfg->frameCount;
        double ft = g_cfg->lastFrametimeMs;
        g_frametimes.push_back(ft);
        while (g_frametimes.size() > 120) {
            g_frametimes.pop_front();
        }
    }
    if (IsWindowVisible(g_guiHwnd)) {
        // Refresh only the status card + graph area (no flicker on controls!)
        RECT r1{14, 12, WIN_W - 14, 86};
        RECT r2{14, 174, WIN_W - 14, 266};
        InvalidateRect(g_guiHwnd, &r1, FALSE);
        InvalidateRect(g_guiHwnd, &r2, FALSE);
    }
}
