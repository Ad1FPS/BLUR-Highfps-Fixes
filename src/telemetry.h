#pragma once

#include <windows.h>

// All counters are updated with Interlocked* operations so they can be touched
// from the audio/game threads without any locks. The logger thread only reads
// them at 2 second intervals.
struct TelemetryStats
{
    volatile LONG gameAudioUpdates;
    volatile LONG audioRenderBlocks;
    volatile LONG audioRenderMaxUs;
    volatile LONG scratchCalls;
    volatile LONG scratchGe7;
    volatile LONG maxThreadIdx;      // initialised to -1
    volatile LONG cmdPushCalls;
    volatile LONG cmdPushDrops;
    volatile LONG ringDequeueCalls;
    volatile LONG ringUnderruns;
    volatile LONG dsWrites;
    volatile LONG dsHazardHits;
    volatile LONG dsHazardResyncs;
    volatile LONG waveNotReady;
    volatile LONG vehSuspend;
    volatile LONG vehResume;
    volatile LONG camVelValid;
    volatile LONG camVelZeroDt;
    volatile LONG camVelFixed;
    volatile LONG camMaxSpdX10;      // window max camera speed, tenths of m/s
    volatile LONG camUpdZeroDt;
    volatile LONG camUpdNonZeroDt;
    volatile LONG voicePitchCalls;
    volatile LONG pitchMinX1000;     // window min, reset to 0x7FFFFFFF every 2 s
    volatile LONG pitchMaxX1000;     // window max, reset to 0 every 2 s
    volatile LONG rpmSetCalls;
    volatile LONG rpmMinX10;         // window min, reset to 0x7FFFFFFF every 2 s
    volatile LONG rpmMaxX10;         // window max, reset to 0 every 2 s
};

extern TelemetryStats g_stats;

// Opens <dir>\blur_audiofix.log (truncating it) and starts the low-priority
// periodic logger. A disabled logger makes every Telemetry_Logf() a no-op.
void Telemetry_Init(const char* dir, bool enabled);

// Thread-safe printf-style logging. Flushes immediately.
void Telemetry_Logf(const char* fmt, ...);

// Atomic maximisation helper (lock-free compare/exchange loop).
void Telemetry_UpdateMax(volatile LONG* target, LONG val);

// Atomic minimisation helper (lock-free compare/exchange loop).
void Telemetry_UpdateMin(volatile LONG* target, LONG val);

// Writes the final summary line and closes the log file. This runs at process
// exit under loader lock, so it never waits for the logger thread and never
// deletes the log lock: it only tries the log lock once and writes/closes the
// log if it can be acquired, so a thread killed while holding the lock cannot
// deadlock the process.
void Telemetry_Shutdown();
