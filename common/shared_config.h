#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RTSS_LITE_SHM_NAME L"Local\\RTSSLite_SharedConfig"
#define RTSS_LITE_MAGIC    0x52545353u // 'RTSS'
#define RTSS_LITE_VERSION  1u

#pragma pack(push, 8)
typedef struct RtssLiteConfig {
    uint32_t magic;
    uint32_t version;
    volatile uint32_t enabled;          // 1 = limit active, 0 = bypass
    volatile uint32_t targetFps;        // 0 = unlimited, >0 = target FPS
    volatile uint32_t spinWaitMarginUs; // microseconds to spin-wait (default 2000)
    volatile uint32_t hookedPid;        // PID of currently hooked process
    volatile uint64_t frameCount;       // Total presented frames
    volatile double   lastFrametimeMs;  // Last frame-to-frame interval in ms
    volatile double   avgFrametimeMs;   // Exponential moving average frametime in ms
    volatile double   minFrametimeMs;   // Min frametime in current window
    volatile double   maxFrametimeMs;   // Max frametime in current window
} RtssLiteConfig;
#pragma pack(pop)

#ifdef __cplusplus
}
#endif
