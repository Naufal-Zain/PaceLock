#pragma once

#include <stdint.h>
#include <stddef.h>

struct X64Hook {
    void* target = nullptr;
    void* detour = nullptr;
    void* trampoline = nullptr;
    uint8_t originalBytes[32] = {};
    size_t stolenLen = 0;
    bool installed = false;
};

// Installs an x64 inline trampoline hook at `target` redirecting to `detour`.
// On success, `hook->trampoline` can be cast to the original function pointer.
bool X64HookInstall(X64Hook* hook, void* target, void* detour);

// Removes the hook and restores original bytes.
bool X64HookRemove(X64Hook* hook);
