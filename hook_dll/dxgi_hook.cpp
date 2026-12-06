#include "dxgi_hook.h"
#include "x64_hook.h"
#include "frame_pacer.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <atomic>

namespace {

using PFN_Present = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using PFN_Present1 = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

X64Hook g_presentHook;
X64Hook g_present1Hook;
PFN_Present g_origPresent = nullptr;
PFN_Present1 g_origPresent1 = nullptr;

RtssLiteConfig* g_config = nullptr;
FramePacer g_pacer;
thread_local bool g_inPresent = false;

HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
    if (!g_inPresent) {
        g_inPresent = true;
        // Skip pacing for DXGI_PRESENT_TEST (dry run)
        if ((Flags & DXGI_PRESENT_TEST) == 0 && g_config) {
            g_pacer.Pace(g_config);
        }
        HRESULT hr = g_origPresent(pSwapChain, SyncInterval, Flags);
        g_inPresent = false;
        return hr;
    }
    return g_origPresent(pSwapChain, SyncInterval, Flags);
}

HRESULT STDMETHODCALLTYPE HookedPresent1(
    IDXGISwapChain1* pSwapChain,
    UINT SyncInterval,
    UINT PresentFlags,
    const DXGI_PRESENT_PARAMETERS* pPresentParameters) {
    if (!g_inPresent) {
        g_inPresent = true;
        if ((PresentFlags & DXGI_PRESENT_TEST) == 0 && g_config) {
            g_pacer.Pace(g_config);
        }
        HRESULT hr = g_origPresent1(pSwapChain, SyncInterval, PresentFlags, pPresentParameters);
        g_inPresent = false;
        return hr;
    }
    return g_origPresent1(pSwapChain, SyncInterval, PresentFlags, pPresentParameters);
}

bool GetSwapChainMethods(void** outPresent, void** outPresent1) {
    *outPresent = nullptr;
    *outPresent1 = nullptr;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"RTSSLiteDummyWndClass";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW,
        0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        return false;
    }

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    HMODULE d3d11Mod = LoadLibraryW(L"d3d11.dll");
    if (!d3d11Mod) {
        DestroyWindow(hwnd);
        return false;
    }

    auto pD3D11CreateDeviceAndSwapChain =
        reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(
            GetProcAddress(d3d11Mod, "D3D11CreateDeviceAndSwapChain"));

    if (!pD3D11CreateDeviceAndSwapChain) {
        DestroyWindow(hwnd);
        return false;
    }

    IDXGISwapChain* swapChain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = pD3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        &fl, 1, D3D11_SDK_VERSION, &sd,
        &swapChain, &device, nullptr, &context);

    if (FAILED(hr) || !swapChain) {
        // Retry with WARP if hardware device creation fails in headless/sandboxed session
        hr = pD3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
            &fl, 1, D3D11_SDK_VERSION, &sd,
            &swapChain, &device, nullptr, &context);
    }

    if (SUCCEEDED(hr) && swapChain) {
        void** vtable = *reinterpret_cast<void***>(swapChain);
        *outPresent = vtable[8]; // IDXGISwapChain::Present

        IDXGISwapChain1* swapChain1 = nullptr;
        if (SUCCEEDED(swapChain->QueryInterface(__uuidof(IDXGISwapChain1),
                                              reinterpret_cast<void**>(&swapChain1))) && swapChain1) {
            void** vtable1 = *reinterpret_cast<void***>(swapChain1);
            *outPresent1 = vtable1[22]; // IDXGISwapChain1::Present1
            swapChain1->Release();
        }
        swapChain->Release();
    }

    if (context) context->Release();
    if (device) device->Release();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    return (*outPresent != nullptr);
}

} // namespace

bool InstallDxgiHooks(RtssLiteConfig* sharedConfig) {
    g_config = sharedConfig;
    g_pacer.Reset();

    void* presentAddr = nullptr;
    void* present1Addr = nullptr;
    if (!GetSwapChainMethods(&presentAddr, &present1Addr)) {
        return false;
    }

    bool ok = X64HookInstall(&g_presentHook, presentAddr, reinterpret_cast<void*>(&HookedPresent));
    if (ok) {
        g_origPresent = reinterpret_cast<PFN_Present>(g_presentHook.trampoline);
    }

    if (present1Addr && present1Addr != presentAddr) {
        if (X64HookInstall(&g_present1Hook, present1Addr, reinterpret_cast<void*>(&HookedPresent1))) {
            g_origPresent1 = reinterpret_cast<PFN_Present1>(g_present1Hook.trampoline);
        }
    }

    return ok;
}

void RemoveDxgiHooks() {
    X64HookRemove(&g_present1Hook);
    X64HookRemove(&g_presentHook);
    g_origPresent = nullptr;
    g_origPresent1 = nullptr;
    g_config = nullptr;
}
