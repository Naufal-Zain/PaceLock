#pragma once

#include <stdint.h>
#include "../common/shared_config.h"

class FramePacer {
public:
    FramePacer();
    ~FramePacer();

    // Call right before or after Present() to pace frames to targetFps.
    // Updates frametime statistics in shared config if provided.
    void Pace(RtssLiteConfig* cfg);

    // Standalone pace method for unit testing without shared memory.
    double PaceTarget(uint32_t targetFps, uint32_t spinMarginUs = 2000);

    void Reset();

    int64_t GetQpcFrequency() const { return m_qpcFreq; }

private:
    void SleepWaitable(int64_t wait100ns);

    int64_t m_qpcFreq = 0;
    int64_t m_nextDeadline = 0;
    int64_t m_lastFrameTick = 0;
    uint32_t m_lastTargetFps = 0;
    void* m_waitableTimer = nullptr;
    bool m_timerPeriodSet = false;
    uint64_t m_statWindowCount = 0;
    double m_windowMinMs = 1e9;
    double m_windowMaxMs = 0.0;
};
