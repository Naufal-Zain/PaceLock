#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <stdio.h>
#include <string.h>

#include "../common/shared_config.h"

int main(int argc, char** argv) {
    bool selfHook = (argc > 1 && strcmp(argv[1], "--self-hook") == 0);
    int maxFrames = (argc > 2) ? atoi(argv[2]) : 180;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"RTSSLiteDX11TestWnd";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"RTSS-Lite DX11 Test", WS_OVERLAPPEDWINDOW,
        100, 100, 320, 240, nullptr, nullptr, wc.hInstance, nullptr);

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = 320;
    sd.BufferDesc.Height = 240;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        &fl, 1, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
            &fl, 1, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
    }
    if (FAILED(hr) || !sc) {
        printf("Failed to create D3D11 swapchain: 0x%08lx\n", hr);
        return 1;
    }

    HMODULE hookDll = nullptr;
    if (selfHook) {
        hookDll = LoadLibraryW(L"rtss_lite_hook64.dll");
        if (!hookDll) {
            printf("Failed to load rtss_lite_hook64.dll\n");
            return 1;
        }
        Sleep(150); // Let InitThread install DXGI hooks
    }

    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);

    for (int i = 0; i < maxFrames; ++i) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        sc->Present(0, 0);
    }

    QueryPerformanceCounter(&t1);
    double totalSec = static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(freq.QuadPart);
    double actualFps = static_cast<double>(maxFrames) / totalSec;
    printf("Presented %d frames in %.3f s -> %.2f FPS (avg %.3f ms)\n",
           maxFrames, totalSec, actualFps, (totalSec * 1000.0) / maxFrames);

    if (hookDll) FreeLibrary(hookDll);
    ctx->Release();
    dev->Release();
    sc->Release();
    DestroyWindow(hwnd);
    return 0;
}
