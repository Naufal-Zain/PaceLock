#pragma once

#include <stdint.h>
#include <string>
#include <vector>

struct ProcessInfo {
    uint32_t pid = 0;
    std::wstring exeName;
    std::wstring windowTitle;
};

// Returns running 64-bit processes that have a visible top-level window.
std::vector<ProcessInfo> ListWindowed64Processes();

// Finds PIDs matching an executable name (case-insensitive, e.g., L"game.exe").
std::vector<uint32_t> FindProcessesByName(const std::wstring& exeName);

// Checks if the given PID is already running rtss_lite_hook64.dll.
bool IsDllLoadedInProcess(uint32_t pid, const std::wstring& dllName);

// Injects a 64-bit DLL into the target process using CreateRemoteThread + LoadLibraryW.
bool InjectDll(uint32_t pid, const std::wstring& dllFullPath, std::wstring& outError);
