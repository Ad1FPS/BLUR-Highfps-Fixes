#include "telemetry.h"

#include "config.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

TelemetryStats g_stats = {
    0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0x7FFFFFFF, 0, 0, 0x7FFFFFFF, 0
};

namespace
{
const uintptr_t kWorkersVa = 0x0113650Cu;       // g_numWorkers
const uintptr_t kCpuMinusOneVa = 0x01136520u;   // g_numCpuMinus1
const uintptr_t kScratchSizeVa = 0x0113FBCCu;   // g_scratchSize
const uintptr_t kScratchPoolVa = 0x0113FBD0u;   // g_scratchPool
const uintptr_t kBaseSampleRateVa = 0x01028C38u;// g_baseSampleRate
const uintptr_t kSampleRateVa = 0x0113F7ACu;    // g_sampleRate
const uintptr_t kSampleRateFVa = 0x0113F7B0u;   // g_sampleRateF
const uintptr_t kHalfSampleRateVa = 0x0113F7B4u;// g_halfSampleRate
const uintptr_t kInvSampleRateVa = 0x0113F7B8u; // g_invSampleRate
const uintptr_t kRatioVa = 0x01028C3Cu;         // g_sampleRateRatio
const uintptr_t kCvarSampleRateVa = 0x0113F810u;// Audio.System.SampleRate value
const uintptr_t kNumBuffersVa = 0x0113F8CCu;    // g_numberOfBuffers
const uintptr_t kAudioSleepVa = 0x0113FAA8u;    // Audio.PC.Engine.AudioSleep value
const uintptr_t kAudioEngineVa = 0x0113F7E4u;   // DirectSound engine object

FILE* g_logFile = nullptr;
CRITICAL_SECTION g_logLock;
bool g_lockInitialized = false;
bool g_loggingEnabled = false;
bool g_initialized = false;
HANDLE g_stopEvent = nullptr;
HANDLE g_logThread = nullptr;
DWORD g_startTick = 0;

bool IsReadableRange(const void* address, size_t size)
{
    if (address == nullptr || size == 0)
    {
        return false;
    }

    uintptr_t start = (uintptr_t)address;
    uintptr_t end = start + size;
    if (end < start)
    {
        return false;
    }

    while (start < end)
    {
        MEMORY_BASIC_INFORMATION info;
        if (VirtualQuery((LPCVOID)start, &info, sizeof(info)) != sizeof(info))
        {
            return false;
        }
        if (info.State != MEM_COMMIT)
        {
            return false;
        }
        if ((info.Protect & PAGE_NOACCESS) != 0 || (info.Protect & PAGE_GUARD) != 0)
        {
            return false;
        }

        uintptr_t regionEnd = (uintptr_t)info.BaseAddress + info.RegionSize;
        if (regionEnd <= start)
        {
            return false;
        }
        if (regionEnd >= end)
        {
            return true;
        }
        start = regionEnd;
    }

    return true;
}

bool ReadU32(uintptr_t va, uint32_t* out)
{
    if (out == nullptr || !IsReadableRange((const void*)va, sizeof(*out)))
    {
        return false;
    }
    *out = *reinterpret_cast<volatile uint32_t*>(va);
    return true;
}

bool ReadF32(uintptr_t va, float* out)
{
    if (out == nullptr || !IsReadableRange((const void*)va, sizeof(*out)))
    {
        return false;
    }
    *out = *reinterpret_cast<volatile float*>(va);
    return true;
}

bool ReadPtr(uintptr_t va, uintptr_t* out)
{
    if (out == nullptr || !IsReadableRange((const void*)va, sizeof(*out)))
    {
        return false;
    }
    *out = *reinterpret_cast<volatile uintptr_t*>(va);
    return true;
}

LONG ReadCounter(volatile LONG* counter)
{
    return InterlockedCompareExchange(counter, 0, 0);
}

void Appendf(char* buffer, size_t capacity, size_t* used, const char* fmt, ...)
{
    if (*used + 1 >= capacity)
    {
        return;
    }

    va_list args;
    va_start(args, fmt);
    int written = vsnprintf(buffer + *used, capacity - *used, fmt, args);
    va_end(args);

    if (written < 0)
    {
        return;
    }
    if ((size_t)written >= capacity - *used)
    {
        *used = capacity - 1;
    }
    else
    {
        *used += (size_t)written;
    }
}

void AppendU32Field(char* buffer, size_t capacity, size_t* used, const char* name, bool ok, uint32_t value)
{
    if (ok)
    {
        Appendf(buffer, capacity, used, " %s=%u", name, value);
    }
    else
    {
        Appendf(buffer, capacity, used, " %s=n/a", name);
    }
}

void AppendI32Field(char* buffer, size_t capacity, size_t* used, const char* name, bool ok, int value)
{
    if (ok)
    {
        Appendf(buffer, capacity, used, " %s=%d", name, value);
    }
    else
    {
        Appendf(buffer, capacity, used, " %s=n/a", name);
    }
}

void AppendF32Field(char* buffer, size_t capacity, size_t* used, const char* name, bool ok, float value)
{
    if (ok)
    {
        Appendf(buffer, capacity, used, " %s=%.4f", name, (double)value);
    }
    else
    {
        Appendf(buffer, capacity, used, " %s=n/a", name);
    }
}

void LogSnapshot(char* line, size_t lineSize, size_t* used)
{
    uint32_t workers = 0;
    uint32_t cpuMinusOne = 0;
    uint32_t scratchSize = 0;
    uint32_t scratchPool = 0;
    uint32_t baseSampleRate = 0;
    uint32_t sampleRate = 0;
    uint32_t cvarSampleRate = 0;
    uint32_t numBuffers = 0;
    uint32_t audioSleep = 0;
    float sampleRateF = 0.0f;
    float halfSampleRate = 0.0f;
    float invSampleRate = 0.0f;
    float ratio = 0.0f;
    uintptr_t audioEngine = 0;

    const bool okWorkers = ReadU32(kWorkersVa, &workers);
    const bool okCpuMinusOne = ReadU32(kCpuMinusOneVa, &cpuMinusOne);
    const bool okScratchSize = ReadU32(kScratchSizeVa, &scratchSize);
    const bool okScratchPool = ReadU32(kScratchPoolVa, &scratchPool);
    const bool okBaseSampleRate = ReadU32(kBaseSampleRateVa, &baseSampleRate);
    const bool okSampleRate = ReadU32(kSampleRateVa, &sampleRate);
    const bool okSampleRateF = ReadF32(kSampleRateFVa, &sampleRateF);
    const bool okHalfSampleRate = ReadF32(kHalfSampleRateVa, &halfSampleRate);
    const bool okInvSampleRate = ReadF32(kInvSampleRateVa, &invSampleRate);
    const bool okRatio = ReadF32(kRatioVa, &ratio);
    const bool okCvarSampleRate = ReadU32(kCvarSampleRateVa, &cvarSampleRate);
    const bool okNumBuffers = ReadU32(kNumBuffersVa, &numBuffers);
    const bool okAudioSleep = ReadU32(kAudioSleepVa, &audioSleep);
    const bool okAudioEngine = ReadPtr(kAudioEngineVa, &audioEngine);

    AppendI32Field(line, lineSize, used, "workers", okWorkers, (int)workers);
    AppendI32Field(line, lineSize, used, "cpuM1", okCpuMinusOne, (int)cpuMinusOne);
    AppendU32Field(line, lineSize, used, "scratchSize", okScratchSize, scratchSize);
    if (okScratchPool)
    {
        Appendf(line, lineSize, used, " scratchPool=0x%08X", scratchPool);
    }
    else
    {
        Appendf(line, lineSize, used, " scratchPool=n/a");
    }
    AppendU32Field(line, lineSize, used, "baseSR", okBaseSampleRate, baseSampleRate);
    AppendU32Field(line, lineSize, used, "gSR", okSampleRate, sampleRate);
    AppendF32Field(line, lineSize, used, "gSRF", okSampleRateF, sampleRateF);
    AppendF32Field(line, lineSize, used, "gHalfSR", okHalfSampleRate, halfSampleRate);
    AppendF32Field(line, lineSize, used, "gInvSR", okInvSampleRate, invSampleRate);
    AppendF32Field(line, lineSize, used, "ratio", okRatio, ratio);
    AppendU32Field(line, lineSize, used, "cvarSR", okCvarSampleRate, cvarSampleRate);
    AppendU32Field(line, lineSize, used, "numBufs", okNumBuffers, numBuffers);
    AppendU32Field(line, lineSize, used, "audioSleep", okAudioSleep, audioSleep);

    if (!okAudioEngine)
    {
        Appendf(line, lineSize, used, " pEngine=n/a");
        return;
    }

    Appendf(line, lineSize, used, " pEngine=0x%08X", (unsigned)audioEngine);
    if (audioEngine == 0)
    {
        return;
    }

    uint32_t dsSampleRate = 0;
    uint32_t dsBits = 0;
    uint32_t dsChannels = 0;
    uint32_t dsBufferSize = 0;
    const bool okDsSampleRate = ReadU32(audioEngine + 0xB4u, &dsSampleRate);
    const bool okDsBits = ReadU32(audioEngine + 0xB8u, &dsBits);
    const bool okDsChannels = ReadU32(audioEngine + 0xC0u, &dsChannels);
    const bool okDsBufferSize = ReadU32(audioEngine + 0x80u, &dsBufferSize);

    AppendU32Field(line, lineSize, used, "dsSR", okDsSampleRate, dsSampleRate);
    AppendU32Field(line, lineSize, used, "dsBits", okDsBits, dsBits);
    AppendU32Field(line, lineSize, used, "dsCh", okDsChannels, dsChannels);
    AppendU32Field(line, lineSize, used, "dsBufSz", okDsBufferSize, dsBufferSize);
}

// Writes the final counters line and flushes it. The caller must hold g_logLock
// if any other thread may still be writing to the log.
void WriteFinalSummaryLine(FILE* file)
{
    if (file == nullptr)
    {
        return;
    }

    const DWORD elapsedMs = GetTickCount() - g_startTick;
    fprintf(file,
            "[%8lu ms] final: upd=%ld blk=%ld maxblk=%ldus scratch=%ld ge7=%ld tidMax=%ld "
            "push=%ld drop=%ld deq=%ld under=%ld ds=%ld hz=%ld resync=%ld wave=%ld susp=%ld res=%ld "
            "camOk=%ld camZ=%ld camFix=%ld cuZ=%ld cuN=%ld pit=%ld rpm=%ld\n",
            (unsigned long)elapsedMs,
            ReadCounter(&g_stats.gameAudioUpdates),
            ReadCounter(&g_stats.audioRenderBlocks),
            ReadCounter(&g_stats.audioRenderMaxUs),
            ReadCounter(&g_stats.scratchCalls),
            ReadCounter(&g_stats.scratchGe7),
            ReadCounter(&g_stats.maxThreadIdx),
            ReadCounter(&g_stats.cmdPushCalls),
            ReadCounter(&g_stats.cmdPushDrops),
            ReadCounter(&g_stats.ringDequeueCalls),
            ReadCounter(&g_stats.ringUnderruns),
            ReadCounter(&g_stats.dsWrites),
            ReadCounter(&g_stats.dsHazardHits),
            ReadCounter(&g_stats.dsHazardResyncs),
            ReadCounter(&g_stats.waveNotReady),
            ReadCounter(&g_stats.vehSuspend),
            ReadCounter(&g_stats.vehResume),
            ReadCounter(&g_stats.camVelValid),
            ReadCounter(&g_stats.camVelZeroDt),
            ReadCounter(&g_stats.camVelFixed),
            ReadCounter(&g_stats.camUpdZeroDt),
            ReadCounter(&g_stats.camUpdNonZeroDt),
            ReadCounter(&g_stats.voicePitchCalls),
            ReadCounter(&g_stats.rpmSetCalls));
    fflush(file);
}

DWORD WINAPI TelemetryThreadProc(LPVOID)
{
    LONG previousGameAudioUpdates = 0;
    LONG previousAudioRenderBlocks = 0;
    LONG previousScratchCalls = 0;
    LONG previousScratchGe7 = 0;
    LONG previousCmdPushCalls = 0;
    LONG previousCmdPushDrops = 0;
    LONG previousRingDequeueCalls = 0;
    LONG previousRingUnderruns = 0;
    LONG previousDsWrites = 0;
    LONG previousDsHazardHits = 0;
    LONG previousDsHazardResyncs = 0;
    LONG previousWaveNotReady = 0;
    LONG previousVehSuspend = 0;
    LONG previousVehResume = 0;
    LONG previousCamVelValid = 0;
    LONG previousCamVelZeroDt = 0;
    LONG previousCamVelFixed = 0;
    LONG previousCamUpdZeroDt = 0;
    LONG previousCamUpdNonZeroDt = 0;
    LONG previousVoicePitchCalls = 0;
    LONG previousRpmSetCalls = 0;
    DWORD previousTick = GetTickCount();

    for (;;)
    {
        if (WaitForSingleObject(g_stopEvent, 2000) != WAIT_TIMEOUT)
        {
            break;
        }

        DWORD now = GetTickCount();
        DWORD elapsedMs = now - previousTick;
        if (elapsedMs == 0)
        {
            elapsedMs = 1;
        }

        const LONG gameAudioUpdates = ReadCounter(&g_stats.gameAudioUpdates);
        const LONG audioRenderBlocks = ReadCounter(&g_stats.audioRenderBlocks);
        const LONG audioRenderMaxUs = ReadCounter(&g_stats.audioRenderMaxUs);
        const LONG scratchCalls = ReadCounter(&g_stats.scratchCalls);
        const LONG scratchGe7 = ReadCounter(&g_stats.scratchGe7);
        const LONG maxThreadIdx = ReadCounter(&g_stats.maxThreadIdx);
        const LONG cmdPushCalls = ReadCounter(&g_stats.cmdPushCalls);
        const LONG cmdPushDrops = ReadCounter(&g_stats.cmdPushDrops);
        const LONG ringDequeueCalls = ReadCounter(&g_stats.ringDequeueCalls);
        const LONG ringUnderruns = ReadCounter(&g_stats.ringUnderruns);
        const LONG dsWrites = ReadCounter(&g_stats.dsWrites);
        const LONG dsHazardHits = ReadCounter(&g_stats.dsHazardHits);
        const LONG dsHazardResyncs = ReadCounter(&g_stats.dsHazardResyncs);
        const LONG waveNotReady = ReadCounter(&g_stats.waveNotReady);
        const LONG vehSuspend = ReadCounter(&g_stats.vehSuspend);
        const LONG vehResume = ReadCounter(&g_stats.vehResume);
        const LONG camVelValid = ReadCounter(&g_stats.camVelValid);
        const LONG camVelZeroDt = ReadCounter(&g_stats.camVelZeroDt);
        const LONG camVelFixed = ReadCounter(&g_stats.camVelFixed);
        const LONG camUpdZeroDt = ReadCounter(&g_stats.camUpdZeroDt);
        const LONG camUpdNonZeroDt = ReadCounter(&g_stats.camUpdNonZeroDt);
        const LONG voicePitchCalls = ReadCounter(&g_stats.voicePitchCalls);
        const LONG rpmSetCalls = ReadCounter(&g_stats.rpmSetCalls);

        // Windowed extremes: exchange resets the accumulator for the next window.
        const LONG camMaxSpdX10 = InterlockedExchange(&g_stats.camMaxSpdX10, 0);
        const LONG pitchMinX1000 = InterlockedExchange(&g_stats.pitchMinX1000, 0x7FFFFFFF);
        const LONG pitchMaxX1000 = InterlockedExchange(&g_stats.pitchMaxX1000, 0);
        const LONG rpmMinX10 = InterlockedExchange(&g_stats.rpmMinX10, 0x7FFFFFFF);
        const LONG rpmMaxX10 = InterlockedExchange(&g_stats.rpmMaxX10, 0);

        const LONGLONG elapsed = (LONGLONG)elapsedMs;
        const LONG rateGameAudioUpdates = (LONG)(((LONGLONG)(gameAudioUpdates - previousGameAudioUpdates) * 1000) / elapsed);
        const LONG rateAudioRenderBlocks = (LONG)(((LONGLONG)(audioRenderBlocks - previousAudioRenderBlocks) * 1000) / elapsed);

        char line[1200];
        size_t used = 0;
        line[0] = '\0';

        const DWORD uptimeMs = now - g_startTick;
        Appendf(line, sizeof(line), &used,
                "T+%lu.%03lus | upd/s=%ld blk/s=%ld maxblk=%ldus scratch/s=%ld ge7/s=%ld tidMax=%ld "
                "push/s=%ld drop/s=%ld deq/s=%ld under/s=%ld ds/s=%ld hz/s=%ld resync/s=%ld wave/s=%ld susp/s=%ld res/s=%ld",
                (unsigned long)(uptimeMs / 1000u),
                (unsigned long)(uptimeMs % 1000u),
                rateGameAudioUpdates,
                rateAudioRenderBlocks,
                audioRenderMaxUs,
                (LONG)(((LONGLONG)(scratchCalls - previousScratchCalls) * 1000) / elapsed),
                (LONG)(((LONGLONG)(scratchGe7 - previousScratchGe7) * 1000) / elapsed),
                maxThreadIdx,
                (LONG)(((LONGLONG)(cmdPushCalls - previousCmdPushCalls) * 1000) / elapsed),
                (LONG)(((LONGLONG)(cmdPushDrops - previousCmdPushDrops) * 1000) / elapsed),
                (LONG)(((LONGLONG)(ringDequeueCalls - previousRingDequeueCalls) * 1000) / elapsed),
                (LONG)(((LONGLONG)(ringUnderruns - previousRingUnderruns) * 1000) / elapsed),
                (LONG)(((LONGLONG)(dsWrites - previousDsWrites) * 1000) / elapsed),
                (LONG)(((LONGLONG)(dsHazardHits - previousDsHazardHits) * 1000) / elapsed),
                (LONG)(((LONGLONG)(dsHazardResyncs - previousDsHazardResyncs) * 1000) / elapsed),
                (LONG)(((LONGLONG)(waveNotReady - previousWaveNotReady) * 1000) / elapsed),
                (LONG)(((LONGLONG)(vehSuspend - previousVehSuspend) * 1000) / elapsed),
                (LONG)(((LONGLONG)(vehResume - previousVehResume) * 1000) / elapsed));

        Appendf(line, sizeof(line), &used, " |");
        LogSnapshot(line, sizeof(line), &used);

        const double camSpd = (double)camMaxSpdX10 / 10.0;
        const bool pitchValid = (pitchMinX1000 != 0x7FFFFFFF);
        const double pitchMin = pitchValid ? (double)pitchMinX1000 / 1000.0 : 0.0;
        const double pitchMax = pitchValid ? (double)pitchMaxX1000 / 1000.0 : 0.0;
        const bool rpmValid = (rpmMinX10 != 0x7FFFFFFF);
        const double rpmMin = rpmValid ? (double)rpmMinX10 / 10.0 : 0.0;
        const double rpmMax = rpmValid ? (double)rpmMaxX10 / 10.0 : 0.0;

        Appendf(line, sizeof(line), &used,
                " | camOk/s=%ld camZ/s=%ld camFix/s=%ld camSpd=%.1f | cuZ/s=%ld cuN/s=%ld "
                "| pit/s=%ld p=[%.3f..%.3f] rpm/s=%ld r=[%.1f..%.1f]",
                (LONG)(((LONGLONG)(camVelValid - previousCamVelValid) * 1000) / elapsed),
                (LONG)(((LONGLONG)(camVelZeroDt - previousCamVelZeroDt) * 1000) / elapsed),
                (LONG)(((LONGLONG)(camVelFixed - previousCamVelFixed) * 1000) / elapsed),
                camSpd,
                (LONG)(((LONGLONG)(camUpdZeroDt - previousCamUpdZeroDt) * 1000) / elapsed),
                (LONG)(((LONGLONG)(camUpdNonZeroDt - previousCamUpdNonZeroDt) * 1000) / elapsed),
                (LONG)(((LONGLONG)(voicePitchCalls - previousVoicePitchCalls) * 1000) / elapsed),
                pitchMin,
                pitchMax,
                (LONG)(((LONGLONG)(rpmSetCalls - previousRpmSetCalls) * 1000) / elapsed),
                rpmMin,
                rpmMax);

        Telemetry_Logf("%s", line);

        previousTick = now;
        previousGameAudioUpdates = gameAudioUpdates;
        previousAudioRenderBlocks = audioRenderBlocks;
        previousScratchCalls = scratchCalls;
        previousScratchGe7 = scratchGe7;
        previousCmdPushCalls = cmdPushCalls;
        previousCmdPushDrops = cmdPushDrops;
        previousRingDequeueCalls = ringDequeueCalls;
        previousRingUnderruns = ringUnderruns;
        previousDsWrites = dsWrites;
        previousDsHazardHits = dsHazardHits;
        previousDsHazardResyncs = dsHazardResyncs;
        previousWaveNotReady = waveNotReady;
        previousVehSuspend = vehSuspend;
        previousVehResume = vehResume;
        previousCamVelValid = camVelValid;
        previousCamVelZeroDt = camVelZeroDt;
        previousCamVelFixed = camVelFixed;
        previousCamUpdZeroDt = camUpdZeroDt;
        previousCamUpdNonZeroDt = camUpdNonZeroDt;
        previousVoicePitchCalls = voicePitchCalls;
        previousRpmSetCalls = rpmSetCalls;
    }

    return 0;
}
} // namespace

void Telemetry_Init(const char* dir, bool enabled)
{
    if (g_initialized)
    {
        return;
    }
    g_initialized = true;
    g_startTick = GetTickCount();

    InitializeCriticalSection(&g_logLock);
    g_lockInitialized = true;

    if (!enabled)
    {
        return;
    }

    const char* baseDir = (dir != nullptr && dir[0] != '\0') ? dir : ".";
    char logPath[MAX_PATH * 2] = { 0 };
    if (snprintf(logPath, sizeof(logPath), "%s\\blur_audiofix.log", baseDir) < 0)
    {
        return;
    }

    if (fopen_s(&g_logFile, logPath, "w") != 0 || g_logFile == nullptr)
    {
        g_logFile = nullptr;
        return;
    }

    g_loggingEnabled = true;
    g_stopEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (g_stopEvent == nullptr)
    {
        g_loggingEnabled = false;
        fclose(g_logFile);
        g_logFile = nullptr;
        return;
    }

    const AudioFixConfig& config = Config_Get();
    Telemetry_Logf("=== Blur high-FPS audio fix - telemetry log ===");
    Telemetry_Logf("build: %s %s (Ad1FPS)", __DATE__, __TIME__);
    Telemetry_Logf("config: Enabled=%d LogTelemetry=%d FixScratchBuffer=%d FixTimerResolution=%d "
                   "AudioSleepMs=%d FixAudioClockFloat=%d "
                   "FixCameraVelocity=%d FixMenuRepeat=%d MenuRepeatHz=%d "
                   "FixVehicleSuspendDelay=%d MaxAudiblePerks=%d "
                   "FixHexEditCollateral=%d FixMotionBlur=%d FixDynObjCullDistance=%d "
                   "DynObjPoolSlots=%d",
                   config.enabled ? 1 : 0,
                   config.logTelemetry ? 1 : 0,
                   config.fixScratchBuffer ? 1 : 0,
                   config.fixTimerResolution ? 1 : 0,
                   config.audioSleepMs,
                   config.fixAudioClockFloat ? 1 : 0,
                   config.fixCameraVelocity ? 1 : 0,
                   config.fixMenuRepeat ? 1 : 0,
                   config.menuRepeatHz,
                   config.fixVehicleSuspendDelay ? 1 : 0,
                   config.maxAudiblePerks,
                   config.fixHexEditCollateral ? 1 : 0,
                   config.fixMotionBlur ? 1 : 0,
                   config.fixDynObjCullDistance ? 1 : 0,
                   config.dynObjPoolSlots);
    Telemetry_Logf("note: AudioSleepMs=-1 leaves the game's own CVar value untouched");

    g_logThread = CreateThread(nullptr, 0, TelemetryThreadProc, nullptr, 0, nullptr);
    if (g_logThread != nullptr)
    {
        SetThreadPriority(g_logThread, THREAD_PRIORITY_BELOW_NORMAL);
    }
    else
    {
        Telemetry_Logf("warning: telemetry thread could not be created");
    }
}

void Telemetry_Logf(const char* fmt, ...)
{
    if (!g_loggingEnabled || g_logFile == nullptr || fmt == nullptr)
    {
        return;
    }

    const DWORD elapsedMs = GetTickCount() - g_startTick;
    if (g_lockInitialized)
    {
        EnterCriticalSection(&g_logLock);
    }

    fprintf(g_logFile, "[%8lu ms] ", (unsigned long)elapsedMs);
    va_list args;
    va_start(args, fmt);
    vfprintf(g_logFile, fmt, args);
    va_end(args);
    fputc('\n', g_logFile);
    fflush(g_logFile);

    if (g_lockInitialized)
    {
        LeaveCriticalSection(&g_logLock);
    }
}

void Telemetry_UpdateMax(volatile LONG* target, LONG val)
{
    if (target == nullptr)
    {
        return;
    }

    LONG current = *target;
    while (val > current)
    {
        LONG previous = InterlockedCompareExchange(target, val, current);
        if (previous == current)
        {
            return;
        }
        current = previous;
    }
}

void Telemetry_UpdateMin(volatile LONG* target, LONG val)
{
    if (target == nullptr)
    {
        return;
    }

    LONG current = *target;
    while (val < current)
    {
        LONG previous = InterlockedCompareExchange(target, val, current);
        if (previous == current)
        {
            return;
        }
        current = previous;
    }
}

void Telemetry_Shutdown()
{
    if (!g_initialized)
    {
        return;
    }

    // Process exit under loader lock: other threads may have been killed at any
    // point, including while holding g_logLock. Never wait for the logger thread;
    // try the lock once and give up cleanly if it is held.
    bool lockAcquired = false;
    if (g_lockInitialized)
    {
        lockAcquired = (TryEnterCriticalSection(&g_logLock) != FALSE);
    }

    if (lockAcquired)
    {
        WriteFinalSummaryLine(g_logFile);
        if (g_logFile != nullptr)
        {
            fclose(g_logFile);
            g_logFile = nullptr;
        }
        LeaveCriticalSection(&g_logLock);
    }

    g_loggingEnabled = false;
}
