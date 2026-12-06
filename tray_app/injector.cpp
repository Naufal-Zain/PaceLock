#include "injector.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <unordered_map>

namespace {

bool IsProcess64Bit(HANDLE hProc) {
    BOOL isWow64 = FALSE;
    if (!IsWow64Process(hProc, &isWow64)) {
        return false;
    }
    return !isWow64;
}

struct EnumCtx {
    std::unordered_map<DWORD, std::wstring> titles;
};

BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lParam) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return TRUE;

    auto* ctx = reinterpret_cast<EnumCtx*>(lParam);
    if (ctx->titles.find(pid) == ctx->titles.end()) {
        std::wstring title(static_cast<size_t>(len) + 1, L'\0');
        GetWindowTextW(hwnd, &title[0], len + 1);
        title.resize(static_cast<size_t>(len));
        ctx->titles[pid] = title;
    }
    return TRUE;
}

} // namespace

std::vector<ProcessInfo> ListWindowed64Processes() {
    EnumCtx ctx;
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&ctx));

    std::vector<ProcessInfo> result;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return result;
    }

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            auto it = ctx.titles.find(pe.th32ProcessID);
            if (it == ctx.titles.end()) continue;

            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (!hProc) continue;

            bool is64 = IsProcess64Bit(hProc);
            CloseHandle(hProc);

            if (is64) {
                ProcessInfo info;
                info.pid = pe.th32ProcessID;
                info.exeName = pe.szExeFile;
                info.windowTitle = it->second;
                result.push_back(std::move(info));
            }
        } while (Process32NextW(snap, &pe));
    }

    CloseHandle(snap);
    return result;
}

std::vector<uint32_t> FindProcessesByName(const std::wstring& exeName) {
    std::vector<uint32_t> pids;
    if (exeName.empty()) return pids;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName.c_str()) == 0) {
                pids.push_back(pe.th32ProcessID);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pids;
}

bool IsDllLoadedInProcess(uint32_t pid, const std::wstring& dllName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;

    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    bool found = false;
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, dllName.c_str()) == 0) {
                found = true;
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return found;
}

bool InjectDll(uint32_t pid, const std::wstring& dllFullPath, std::wstring& outError) {
    HANDLE hProc = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE, pid);

    if (!hProc) {
        outError = L"OpenProcess failed (coba jalankan sebagai Administrator jika game elevated).";
        return false;
    }

    if (!IsProcess64Bit(hProc)) {
        CloseHandle(hProc);
        outError = L"Target process adalah 32-bit; hanya 64-bit yang didukung.";
        return false;
    }

    size_t bytes = (dllFullPath.size() + 1) * sizeof(wchar_t);
    void* remoteMem = VirtualAllocEx(hProc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteMem) {
        CloseHandle(hProc);
        outError = L"VirtualAllocEx failed.";
        return false;
    }

    if (!WriteProcessMemory(hProc, remoteMem, dllFullPath.c_str(), bytes, nullptr)) {
        VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
        CloseHandle(hProc);
        outError = L"WriteProcessMemory failed.";
        return false;
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto pLoadLibraryW = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(k32, "LoadLibraryW"));

    HANDLE hThread = CreateRemoteThread(hProc, nullptr, 0, pLoadLibraryW, remoteMem, 0, nullptr);
    if (!hThread) {
        VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
        CloseHandle(hProc);
        outError = L"CreateRemoteThread failed (kemungkinan diblokir anti-cheat).";
        return false;
    }

    WaitForSingleObject(hThread, 5000);
    DWORD exitCode = 0;
    GetExitCodeThread(hThread, &exitCode);

    CloseHandle(hThread);
    VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
    CloseHandle(hProc);

    if (exitCode == 0) {
        outError = L"LoadLibraryW di target process gagal.";
        return false;
    }
    return true;
}
