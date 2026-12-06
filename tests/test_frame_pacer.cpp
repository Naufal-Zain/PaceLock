#include "../hook_dll/frame_pacer.h"
#include "../hook_dll/x64_hook.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <math.h>
#include <vector>
#include <algorithm>

namespace {

int __attribute__((noinline)) TargetAdd(int a, int b) {
    volatile int x = a;
    volatile int y = b;
    return x + y + 1;
}

using PFN_TargetAdd = int(*)(int, int);
PFN_TargetAdd g_origAdd = nullptr;

int DetourAdd(int a, int b) {
    return g_origAdd(a, b) + 100;
}

bool TestX64Hook() {
    printf("[Test 1] X64HookInstall / X64HookRemove...\n");
    int before = TargetAdd(2, 3);
    if (before != 6) {
        printf("  FAIL: unexpected baseline %d\n", before);
        return false;
    }

    X64Hook hook{};
    if (!X64HookInstall(&hook, reinterpret_cast<void*>(&TargetAdd), reinterpret_cast<void*>(&DetourAdd))) {
        printf("  FAIL: X64HookInstall returned false\n");
        return false;
    }
    g_origAdd = reinterpret_cast<PFN_TargetAdd>(hook.trampoline);

    int hooked = TargetAdd(2, 3);
    if (hooked != 106) {
        printf("  FAIL: expected 106 while hooked, got %d\n", hooked);
        X64HookRemove(&hook);
        return false;
    }

    if (!X64HookRemove(&hook)) {
        printf("  FAIL: X64HookRemove returned false\n");
        return false;
    }

    int restored = TargetAdd(2, 3);
    if (restored != 6) {
        printf("  FAIL: expected 6 after remove, got %d\n", restored);
        return false;
    }

    printf("  PASS: hook & restore verified (6 -> 106 -> 6)\n");
    return true;
}

bool TestFramePacer(uint32_t fps, int frames) {
    printf("[Test 2] FramePacer @ %u FPS (%d frames)...\n", fps, frames);
    FramePacer pacer;
    std::vector<double> samples;
    samples.reserve(frames);

    // Warm up 2 frames
    pacer.PaceTarget(fps, 2000);
    pacer.PaceTarget(fps, 2000);

    for (int i = 0; i < frames; ++i) {
        double dt = pacer.PaceTarget(fps, 2000);
        samples.push_back(dt);
    }

    double sum = 0.0;
    double minMs = 1e9, maxMs = 0.0;
    for (double v : samples) {
        sum += v;
        if (v < minMs) minMs = v;
        if (v > maxMs) maxMs = v;
    }
    double avg = sum / static_cast<double>(samples.size());
    double var = 0.0;
    for (double v : samples) {
        double d = v - avg;
        var += d * d;
    }
    double stddev = sqrt(var / static_cast<double>(samples.size()));
    double expected = 1000.0 / static_cast<double>(fps);

    printf("  Target: %.4f ms | Avg: %.4f ms | Min: %.4f ms | Max: %.4f ms | StdDev: %.4f ms\n",
           expected, avg, minMs, maxMs, stddev);

    if (fabs(avg - expected) > 0.5) {
        printf("  FAIL: avg frametime off by > 0.5ms\n");
        return false;
    }
    printf("  PASS\n");
    return true;
}

} // namespace

int main() {
    int failures = 0;
    if (!TestX64Hook()) failures++;
    if (!TestFramePacer(60, 40)) failures++;
    if (!TestFramePacer(120, 60)) failures++;
    return failures == 0 ? 0 : 1;
}
