#include "frame_pacer.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <timeapi.h>
#include <emmintrin.h> // _mm_pause

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

typedef HANDLE (WINAPI *PFN_CreateWaitableTimerExW)(
    LPSECURITY_ATTRIBUTES lpTimerAttributes,
    LPCWSTR lpTimerName,
    DWORD dwFlags,
    DWORD dwDesiredAccess
);

static int64_t QueryQpc() {
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

FramePacer::FramePacer() {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    m_qpcFreq = freq.QuadPart;

    // Try high-resolution waitable timer (Windows 10 1803+)
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (k32) {
        auto pCreateTimerEx = reinterpret_cast<PFN_CreateWaitableTimerExW>(
            GetProcAddress(k32, "CreateWaitableTimerExW"));
        if (pCreateTimerEx) {
            m_waitableTimer = pCreateTimerEx(
                nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        }
    }
    if (!m_waitableTimer) {
        // Fallback to standard waitable timer + 1ms multimedia timer resolution
        m_waitableTimer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
        if (timeBeginPeriod(1) == TIMERR_NOERROR) {
            m_timerPeriodSet = true;
        }
    }
}

FramePacer::~FramePacer() {
    if (m_waitableTimer) {
        CloseHandle(static_cast<HANDLE>(m_waitableTimer));
        m_waitableTimer = nullptr;
    }
    if (m_timerPeriodSet) {
        timeEndPeriod(1);
        m_timerPeriodSet = false;
    }
}

void FramePacer::Reset() {
    m_nextDeadline = 0;
    m_lastFrameTick = 0;
    m_lastTargetFps = 0;
    m_statWindowCount = 0;
    m_windowMinMs = 1e9;
    m_windowMaxMs = 0.0;
}

void FramePacer::SleepWaitable(int64_t wait100ns) {
    if (!m_waitableTimer || wait100ns <= 0) {
        return;
    }
    LARGE_INTEGER due;
    due.QuadPart = -wait100ns; // negative = relative time in 100ns intervals
    if (SetWaitableTimer(static_cast<HANDLE>(m_waitableTimer), &due, 0, nullptr, nullptr, FALSE)) {
        WaitForSingleObject(static_cast<HANDLE>(m_waitableTimer), INFINITE);
    }
}

double FramePacer::PaceTarget(uint32_t targetFps, uint32_t spinMarginUs) {
    int64_t now = QueryQpc();

    if (targetFps == 0) {
        double dtMs = (m_lastFrameTick != 0)
            ? (static_cast<double>(now - m_lastFrameTick) * 1000.0 / static_cast<double>(m_qpcFreq))
            : 0.0;
        m_lastFrameTick = now;
        m_nextDeadline = 0;
        m_lastTargetFps = 0;
        return dtMs;
    }

    if (targetFps != m_lastTargetFps || m_nextDeadline == 0) {
        m_lastTargetFps = targetFps;
        m_nextDeadline = now;
    }

    const int64_t targetTicks = m_qpcFreq / static_cast<int64_t>(targetFps);
    // Advance deadline by exact frame interval to prevent cumulative drift
    m_nextDeadline += targetTicks;

    // If we fell behind by more than 2 frames (e.g., loading screen / alt-tab),
    // re-anchor so we don't burst-render catch-up frames.
    if (now > m_nextDeadline + targetTicks * 2) {
        m_nextDeadline = now + targetTicks;
    }

    const int64_t spinMarginTicks =
        (m_qpcFreq * static_cast<int64_t>(spinMarginUs)) / 1000000LL;

    // Phase 1: OS-friendly sleep until we enter the spin-wait margin
    int64_t remaining = m_nextDeadline - now;
    if (remaining > spinMarginTicks) {
        int64_t sleepTicks = remaining - spinMarginTicks;
        // Convert QPC ticks to 100-nanosecond units
        int64_t sleep100ns = (sleepTicks * 10000000LL) / m_qpcFreq;
        // Leave a tiny safety buffer for timer wakeup overshoot (~300us)
        if (sleep100ns > 3000) {
            SleepWaitable(sleep100ns - 3000);
        }
    }

    // Phase 2: Sub-microsecond spin-wait for rock-solid flat frametime
    while (QueryQpc() < m_nextDeadline) {
        _mm_pause();
    }

    int64_t endTick = QueryQpc();
    double dtMs = (m_lastFrameTick != 0)
        ? (static_cast<double>(endTick - m_lastFrameTick) * 1000.0 / static_cast<double>(m_qpcFreq))
        : (1000.0 / static_cast<double>(targetFps));
    m_lastFrameTick = endTick;
    return dtMs;
}

void FramePacer::Pace(RtssLiteConfig* cfg) {
    if (!cfg) {
        return;
    }

    uint32_t enabled = cfg->enabled;
    uint32_t targetFps = enabled ? cfg->targetFps : 0;
    uint32_t spinUs = cfg->spinWaitMarginUs;
    if (spinUs < 200 || spinUs > 8000) {
        spinUs = 2000;
    }

    double dtMs = PaceTarget(targetFps, spinUs);
    if (dtMs <= 0.0 || dtMs > 2000.0) {
        return;
    }

    cfg->frameCount = cfg->frameCount + 1;
    cfg->lastFrametimeMs = dtMs;

    double prevAvg = cfg->avgFrametimeMs;
    if (prevAvg <= 0.0 || prevAvg > 2000.0) {
        cfg->avgFrametimeMs = dtMs;
    } else {
        cfg->avgFrametimeMs = prevAvg * 0.95 + dtMs * 0.05;
    }

    if (dtMs < m_windowMinMs) m_windowMinMs = dtMs;
    if (dtMs > m_windowMaxMs) m_windowMaxMs = dtMs;
    m_statWindowCount++;

    // Refresh min/max every ~60 frames
    if (m_statWindowCount >= 60) {
        cfg->minFrametimeMs = m_windowMinMs;
        cfg->maxFrametimeMs = m_windowMaxMs;
        m_windowMinMs = 1e9;
        m_windowMaxMs = 0.0;
        m_statWindowCount = 0;
    }
}
