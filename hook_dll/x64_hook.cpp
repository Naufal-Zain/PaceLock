#include "x64_hook.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>

namespace {

// Allocate executable memory within +-2GB of `target` so 32-bit RIP-relative
// displacements can be relocated cleanly.
void* AllocNear(void* target, size_t size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t base = reinterpret_cast<uintptr_t>(target);
    const uintptr_t gran = si.dwAllocationGranularity;
    const uintptr_t minAddr = (base > 0x70000000ULL) ? (base - 0x70000000ULL) : gran;
    const uintptr_t maxAddr = base + 0x70000000ULL;

    // Search upward then downward
    for (uintptr_t addr = (base & ~(gran - 1)); addr < maxAddr; addr += gran) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)) == 0) {
            break;
        }
        if (mbi.State == MEM_FREE) {
            void* p = VirtualAlloc(reinterpret_cast<void*>(addr), size,
                                   MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (p) return p;
        } else {
            uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
            if (regionEnd > addr + gran) {
                addr = regionEnd - gran;
            }
        }
    }
    for (uintptr_t addr = (base & ~(gran - 1)); addr > minAddr; addr -= gran) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)) == 0) {
            break;
        }
        if (mbi.State == MEM_FREE) {
            void* p = VirtualAlloc(reinterpret_cast<void*>(addr), size,
                                   MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (p) return p;
        }
        if (addr <= gran) break;
    }
    return VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
}

struct DecodedInsn {
    size_t len = 0;
    bool hasRipDisp32 = false;
    size_t ripDispOffset = 0;
    bool isRel32Branch = false; // E8 call / E9 jmp
    size_t rel32Offset = 0;
    bool isUnsupported = false;
};

// Minimal x64 instruction length decoder for function prologues.
DecodedInsn DecodeX64Insn(const uint8_t* p) {
    DecodedInsn d{};
    size_t i = 0;
    bool rexW = false;
    bool op66 = false;

    // Legacy & REX prefixes
    while (true) {
        uint8_t b = p[i];
        if (b == 0x66) { op66 = true; i++; }
        else if (b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
                 b == 0x2E || b == 0x3E || b == 0x26 || b == 0x64 ||
                 b == 0x65 || b == 0x36) {
            i++;
        } else if ((b & 0xF0) == 0x40) {
            rexW = (b & 0x08) != 0;
            i++;
            break; // REX must be last prefix before opcode
        } else {
            break;
        }
    }

    uint8_t op = p[i++];
    bool hasModRm = false;
    size_t immSize = 0;

    if (op == 0x0F) {
        uint8_t op2 = p[i++];
        if (op2 >= 0x80 && op2 <= 0x8F) {
            // Jcc rel32
            d.isRel32Branch = true;
            d.rel32Offset = i;
            i += 4;
            d.len = i;
            return d;
        }
        // 0F 1F /0 (multi-byte nop), 0F 28/29/10/11, 0F B6/B7/BE/BF, 0F 40..4F (cmov)
        if (op2 == 0x1F || op2 == 0x28 || op2 == 0x29 || op2 == 0x10 || op2 == 0x11 ||
            op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF ||
            (op2 >= 0x40 && op2 <= 0x4F) || op2 == 0xAF) {
            hasModRm = true;
        } else {
            d.isUnsupported = true;
            return d;
        }
    } else if ((op >= 0x50 && op <= 0x5F) || op == 0x90 || op == 0xC3 || op == 0xCC || op == 0xC9) {
        d.len = i;
        return d;
    } else if (op == 0x68) {
        immSize = 4;
    } else if (op == 0x6A) {
        immSize = 1;
    } else if (op >= 0xB8 && op <= 0xBF) {
        immSize = rexW ? 8 : (op66 ? 2 : 4);
    } else if (op >= 0xB0 && op <= 0xB7) {
        immSize = 1;
    } else if (op == 0xE8 || op == 0xE9) {
        d.isRel32Branch = true;
        d.rel32Offset = i;
        i += 4;
        d.len = i;
        return d;
    } else if (op == 0xC2) {
        immSize = 2;
    } else if (op == 0xEB || (op >= 0x70 && op <= 0x7F)) {
        // Short rel8 branch: cannot trivially relocate if crossing >127 bytes
        d.isUnsupported = true;
        return d;
    } else if ((op <= 0x3B && (op & 0x07) <= 0x03) ||
               (op >= 0x84 && op <= 0x8B) || op == 0x8D || op == 0x8F ||
               op == 0x63 || op == 0xFF || op == 0xFE) {
        hasModRm = true;
    } else if (op == 0x80 || op == 0x82 || op == 0x83 || op == 0xC0 || op == 0xC1 || op == 0xC6) {
        hasModRm = true;
        immSize = 1;
    } else if (op == 0x81 || op == 0xC7 || op == 0x69) {
        hasModRm = true;
        immSize = op66 ? 2 : 4;
    } else if (op == 0x6B) {
        hasModRm = true;
        immSize = 1;
    } else if (op == 0xF6 || op == 0xF7) {
        hasModRm = true;
        uint8_t modrm = p[i];
        uint8_t reg = (modrm >> 3) & 7;
        if (reg == 0 || reg == 1) { // TEST r/m, imm
            immSize = (op == 0xF6) ? 1 : (op66 ? 2 : 4);
        }
    } else if (op == 0xD0 || op == 0xD1 || op == 0xD2 || op == 0xD3) {
        hasModRm = true;
    } else {
        d.isUnsupported = true;
        return d;
    }

    if (hasModRm) {
        uint8_t modrm = p[i++];
        uint8_t mod = (modrm >> 6) & 3;
        uint8_t rm = modrm & 7;
        if (mod != 3 && rm == 4) {
            uint8_t sib = p[i++];
            if (mod == 0 && (sib & 7) == 5) {
                i += 4;
            }
        } else if (mod == 0 && rm == 5) {
            d.hasRipDisp32 = true;
            d.ripDispOffset = i;
            i += 4;
        }
        if (mod == 1) {
            i += 1;
        } else if (mod == 2) {
            i += 4;
        }
    }

    i += immSize;
    d.len = i;
    return d;
}

void WriteAbsJmp64(uint8_t* dst, void* targetAddr) {
    // FF 25 00 00 00 00 <8-byte addr> (14 bytes, clobbers no registers!)
    dst[0] = 0xFF;
    dst[1] = 0x25;
    dst[2] = 0x00;
    dst[3] = 0x00;
    dst[4] = 0x00;
    dst[5] = 0x00;
    uint64_t addr = reinterpret_cast<uint64_t>(targetAddr);
    memcpy(dst + 6, &addr, 8);
}

} // namespace

bool X64HookInstall(X64Hook* hook, void* target, void* detour) {
    if (!hook || !target || !detour || hook->installed) {
        return false;
    }

    // Follow existing hook jumps (E9 rel32 or FF 25 [rip+disp32]) so we chain
    // cleanly with overlays/hookers (Steam, Discord, RTSS) without clobbering
    // the +5 return address their trampolines jump back to.
    for (int hop = 0; hop < 4; ++hop) {
        const uint8_t* cur = reinterpret_cast<const uint8_t*>(target);
        if (cur[0] == 0xE9) {
            int32_t disp = 0;
            memcpy(&disp, cur + 1, 4);
            target = const_cast<uint8_t*>(cur + 5 + disp);
        } else if (cur[0] == 0xFF && cur[1] == 0x25) {
            int32_t disp = 0;
            memcpy(&disp, cur + 2, 4);
            const uint8_t* ptr = cur + 6 + disp;
            void* nextTarget = nullptr;
            memcpy(&nextTarget, ptr, 8);
            if (!nextTarget) break;
            target = nextTarget;
        } else {
            break;
        }
    }

    const uint8_t* src = reinterpret_cast<const uint8_t*>(target);
    constexpr size_t kJmpSize = 14;
    size_t stolen = 0;

    DecodedInsn insns[16];
    size_t insnCount = 0;

    while (stolen < kJmpSize && insnCount < 16) {
        DecodedInsn d = DecodeX64Insn(src + stolen);
        if (d.isUnsupported || d.len == 0 || stolen + d.len > sizeof(hook->originalBytes)) {
            return false;
        }
        insns[insnCount++] = d;
        stolen += d.len;
    }
    if (stolen < kJmpSize) {
        return false;
    }

    uint8_t* tramp = reinterpret_cast<uint8_t*>(AllocNear(target, 64));
    if (!tramp) {
        return false;
    }

    memcpy(hook->originalBytes, src, stolen);
    memcpy(tramp, src, stolen);

    // Relocate RIP-relative / rel32 instructions inside trampoline
    size_t offset = 0;
    for (size_t k = 0; k < insnCount; ++k) {
        const DecodedInsn& d = insns[k];
        const int64_t oldNextIp = reinterpret_cast<int64_t>(src + offset + d.len);
        const int64_t newNextIp = reinterpret_cast<int64_t>(tramp + offset + d.len);
        const int64_t delta = oldNextIp - newNextIp;

        if (d.hasRipDisp32 || d.isRel32Branch) {
            size_t dispOff = offset + (d.hasRipDisp32 ? d.ripDispOffset : d.rel32Offset);
            int32_t oldDisp = 0;
            memcpy(&oldDisp, tramp + dispOff, 4);
            int64_t newDisp = static_cast<int64_t>(oldDisp) + delta;
            if (newDisp < INT32_MIN || newDisp > INT32_MAX) {
                VirtualFree(tramp, 0, MEM_RELEASE);
                return false;
            }
            int32_t newDisp32 = static_cast<int32_t>(newDisp);
            memcpy(tramp + dispOff, &newDisp32, 4);
        }
        offset += d.len;
    }

    // Append jump back to target + stolen
    WriteAbsJmp64(tramp + stolen, const_cast<uint8_t*>(src + stolen));

    // Patch target with jump to detour
    DWORD oldProt = 0;
    if (!VirtualProtect(target, stolen, PAGE_EXECUTE_READWRITE, &oldProt)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        return false;
    }

    WriteAbsJmp64(reinterpret_cast<uint8_t*>(target), detour);
    for (size_t i = kJmpSize; i < stolen; ++i) {
        reinterpret_cast<uint8_t*>(target)[i] = 0x90; // NOP padding
    }

    DWORD tmp = 0;
    VirtualProtect(target, stolen, oldProt, &tmp);
    FlushInstructionCache(GetCurrentProcess(), target, stolen);

    hook->target = target;
    hook->detour = detour;
    hook->trampoline = tramp;
    hook->stolenLen = stolen;
    hook->installed = true;
    return true;
}

bool X64HookRemove(X64Hook* hook) {
    if (!hook || !hook->installed || !hook->target) {
        return false;
    }

    DWORD oldProt = 0;
    if (VirtualProtect(hook->target, hook->stolenLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
        memcpy(hook->target, hook->originalBytes, hook->stolenLen);
        DWORD tmp = 0;
        VirtualProtect(hook->target, hook->stolenLen, oldProt, &tmp);
        FlushInstructionCache(GetCurrentProcess(), hook->target, hook->stolenLen);
    }

    if (hook->trampoline) {
        VirtualFree(hook->trampoline, 0, MEM_RELEASE);
        hook->trampoline = nullptr;
    }
    hook->installed = false;
    return true;
}
