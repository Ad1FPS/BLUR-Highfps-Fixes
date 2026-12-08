#include "hooks.h"

#include "config.h"
#include "signatures.h"
#include "telemetry.h"

#include <windows.h>
#include <mmsystem.h>

#include <math.h>
#include <cmath>
#include <float.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace
{
// ---------------------------------------------------------------------------
// Game globals used by the fixes (32-bit Blur.exe, Patch 1.2).
// ---------------------------------------------------------------------------
const uintptr_t kWorkerThreadIndexVa = 0x005112C0u;  // GetWorkerThreadIndex()
const uintptr_t kScratchSizeVa = 0x0113FBCCu;        // g_scratchSize
const uintptr_t kScratchPoolVa = 0x0113FBD0u;        // g_scratchPool
const uintptr_t kBaseSampleRateVa = 0x01028C38u;     // g_baseSampleRate
const uintptr_t kSampleRateVa = 0x0113F7ACu;         // g_sampleRate
const uintptr_t kSampleRateFVa = 0x0113F7B0u;        // g_sampleRateF
const uintptr_t kHalfSampleRateVa = 0x0113F7B4u;     // g_halfSampleRate
const uintptr_t kInvSampleRateVa = 0x0113F7B8u;      // g_invSampleRate
const uintptr_t kSampleRateRatioVa = 0x01028C3Cu;    // g_sampleRateRatio
const uintptr_t kCvarSampleRateVa = 0x0113F810u;     // Audio.System.SampleRate
const uintptr_t kNumBuffersVa = 0x0113F8CCu;         // g_numberOfBuffers
const uintptr_t kAudioSleepVa = 0x0113FAA8u;         // Audio.PC.Engine.AudioSleep
const uintptr_t kAudioEngineVa = 0x0113F7E4u;        // DirectSound engine object
const uintptr_t kNumWorkersVa = 0x0113650Cu;         // g_numWorkers
const uintptr_t kNumCpuMinusOneVa = 0x01136520u;     // g_numCpuMinus1
const uintptr_t kThunkNumWorkersVa = 0x01EF7F48u;    // thunk target used by 0x00547910
const uintptr_t kThunkNumCpuMinusOneVa = 0x01EF7FE4u; // thunk target used by 0x0055F980
const uintptr_t kVehSuspendDelayVa = 0x0124740Cu;    // Audio.MessageHandler.Vehicles.DistanceScalingSuspendDelay (value)
const uintptr_t kMaxAudiblePerksVa = 0x01247810u;    // Audio.Subsystem.Pickups.MaxAudiblePerks (value)
const uintptr_t kDynObjPoolVa = 0x01246A88u;         // dynamic-object sound pool (int count + 8 slots)
const uintptr_t kDynObjFreeKeyVa = 0x00E65920u;      // float written to free dynamic-object pool slots
const uintptr_t kDynObjCullCvarVa = 0x01246FD4u;     // Audio.MessageHandler.DynamicObjects.CullDistance (value)
const uintptr_t kTickRateConstVa = 0x00E648B8u;   // float 60.0 (stock), changed by the PCGW hex edit
const uintptr_t kInvTickRateConstVa = 0x00E65A2Cu; // float 1/60 (stock), changed by the PCGW hex edit
const uint32_t kVehSuspendDelayBaseFrames = 30u;     // game default, tuned for 60 FPS

const size_t kMaxPatchRecords = 96;
const size_t kTrampolinePageSize = 4096;
const size_t kTrampolineAlignment = 32;
const size_t kScratchSlotCount = 64;
const uint32_t kScratchSlotFallbackSize = 0x10000u;

// ---------------------------------------------------------------------------
// Small safe-memory and logging helpers.
// ---------------------------------------------------------------------------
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

uint32_t LoadU32(uintptr_t va)
{
    return *reinterpret_cast<volatile uint32_t*>(va);
}

void StoreU32(uintptr_t va, uint32_t value)
{
    *reinterpret_cast<volatile uint32_t*>(va) = value;
}

float LoadF32(uintptr_t va)
{
    return *reinterpret_cast<volatile float*>(va);
}

void StoreF32(uintptr_t va, float value)
{
    *reinterpret_cast<volatile float*>(va) = value;
}

void BytesToHex(const uint8_t* bytes, size_t length, char* out, size_t outSize)
{
    if (outSize == 0)
    {
        return;
    }
    out[0] = '\0';

    size_t used = 0;
    for (size_t i = 0; i < length && used + 3 < outSize; ++i)
    {
        int written = snprintf(out + used, outSize - used, "%02X ", (unsigned)bytes[i]);
        if (written <= 0)
        {
            break;
        }
        used += (size_t)written;
    }
}

bool VerifySignature(const PatchSignature& signature)
{
    if (!IsReadableRange((const void*)signature.va, signature.len))
    {
        Telemetry_Logf("[sig] MISMATCH %-38s at 0x%08X (memory not readable)",
                       signature.name, (unsigned)signature.va);
        return false;
    }

    if (memcmp((const void*)signature.va, signature.bytes, signature.len) == 0)
    {
        Telemetry_Logf("[sig] OK       %-38s at 0x%08X", signature.name, (unsigned)signature.va);
        return true;
    }

    char expected[128];
    char actual[128];
    BytesToHex(signature.bytes, signature.len, expected, sizeof(expected));
    BytesToHex((const uint8_t*)signature.va, signature.len, actual, sizeof(actual));
    Telemetry_Logf("[sig] MISMATCH %-38s at 0x%08X expected [%s] actual [%s]",
                   signature.name, (unsigned)signature.va, expected, actual);
    return false;
}

template <typename T>
T PointerToFunction(void* pointer)
{
    T function = nullptr;
    if (pointer != nullptr)
    {
        static_assert(sizeof(T) == sizeof(pointer), "unexpected function pointer size");
        memcpy(&function, &pointer, sizeof(function));
    }
    return function;
}

// ---------------------------------------------------------------------------
// Patch bookkeeping and byte patching.
// ---------------------------------------------------------------------------
struct PatchRecord
{
    uintptr_t target;
    size_t length;
    uint8_t original[64];
    DWORD originalProtect;
    bool active;
};

PatchRecord g_patchRecords[kMaxPatchRecords];
size_t g_patchRecordCount = 0;

bool ApplyPatch(uintptr_t target, const uint8_t* bytes, size_t length, const char* what)
{
    if (target == 0 || bytes == nullptr || length == 0 || length > sizeof(g_patchRecords[0].original))
    {
        return false;
    }
    if (!IsReadableRange((const void*)target, length))
    {
        Telemetry_Logf("[patch] %s: target 0x%08X is not readable", what, (unsigned)target);
        return false;
    }
    if (g_patchRecordCount >= kMaxPatchRecords)
    {
        Telemetry_Logf("[patch] %s: patch record table is full", what);
        return false;
    }

    PatchRecord& record = g_patchRecords[g_patchRecordCount];
    memcpy(record.original, (const void*)target, length);
    record.target = target;
    record.length = length;
    record.originalProtect = 0;
    record.active = false;

    DWORD oldProtect = 0;
    if (!VirtualProtect((void*)target, length, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        Telemetry_Logf("[patch] %s: VirtualProtect failed (%lu)", what, (unsigned long)GetLastError());
        return false;
    }

    memcpy((void*)target, bytes, length);
    FlushInstructionCache(GetCurrentProcess(), (const void*)target, length);

    DWORD ignoredProtect = 0;
    VirtualProtect((void*)target, length, oldProtect, &ignoredProtect);

    record.originalProtect = oldProtect;
    record.active = true;
    ++g_patchRecordCount;
    return true;
}

// ---------------------------------------------------------------------------
// Trampoline allocator: one RWX page, 32-byte aligned bump allocation.
// ---------------------------------------------------------------------------
uint8_t* g_trampolinePage = nullptr;
size_t g_trampolineUsed = 0;

void* AllocTrampoline(size_t size)
{
    if (!g_trampolinePage)
    {
        g_trampolinePage = (uint8_t*)VirtualAlloc(nullptr, kTrampolinePageSize,
                                                  MEM_COMMIT | MEM_RESERVE,
                                                  PAGE_EXECUTE_READWRITE);
        if (!g_trampolinePage)
        {
            return nullptr;
        }
        g_trampolineUsed = 0;
    }

    size_t aligned = (g_trampolineUsed + (kTrampolineAlignment - 1)) & ~(kTrampolineAlignment - 1);
    if (aligned + size > kTrampolinePageSize)
    {
        return nullptr;
    }

    void* result = g_trampolinePage + aligned;
    g_trampolineUsed = aligned + ((size + (kTrampolineAlignment - 1)) & ~(kTrampolineAlignment - 1));
    return result;
}

int32_t ComputeRel32(uintptr_t instructionAddress, uintptr_t target)
{
    return (int32_t)(target - (instructionAddress + 5));
}

void WriteRel32Jump(void* at, uintptr_t target)
{
    uint8_t* code = (uint8_t*)at;
    code[0] = 0xE9;
    int32_t relative = ComputeRel32((uintptr_t)at, target);
    memcpy(code + 1, &relative, sizeof(relative));
}

bool InstallEntryHook(const PatchSignature& signature, size_t stealLength,
                      uintptr_t hookAddress, void** originalOut, const char* what)
{
    if (stealLength < 5 || stealLength > 32)
    {
        Telemetry_Logf("[hook] %s: invalid steal length %u", what, (unsigned)stealLength);
        return false;
    }
    if (!VerifySignature(signature))
    {
        return false;
    }
    if (!IsReadableRange((const void*)signature.va, stealLength))
    {
        Telemetry_Logf("[hook] %s: prologue at 0x%08X is not readable", what, (unsigned)signature.va);
        return false;
    }

    uint8_t* trampoline = (uint8_t*)AllocTrampoline(stealLength + 5);
    if (trampoline == nullptr)
    {
        Telemetry_Logf("[hook] %s: trampoline allocation failed", what);
        return false;
    }

    memcpy(trampoline, (const void*)signature.va, stealLength);
    WriteRel32Jump(trampoline + stealLength, signature.va + stealLength);
    FlushInstructionCache(GetCurrentProcess(), trampoline, stealLength + 5);

    uint8_t patch[32];
    patch[0] = 0xE9;
    int32_t relative = ComputeRel32(signature.va, hookAddress);
    memcpy(patch + 1, &relative, sizeof(relative));
    memset(patch + 5, 0x90, stealLength - 5);

    *originalOut = trampoline;
    if (!ApplyPatch(signature.va, patch, stealLength, what))
    {
        *originalOut = nullptr;
        return false;
    }

    Telemetry_Logf("[hook] %s installed at 0x%08X (trampoline 0x%08X)",
                   what, (unsigned)signature.va, (unsigned)(uintptr_t)trampoline);
    return true;
}

bool InstallCallSiteHook(const PatchSignature& signature, uintptr_t hookAddress,
                         void** originalOut, const char* what)
{
    if (signature.len != 5)
    {
        Telemetry_Logf("[hook] %s: call-site signature is not 5 bytes", what);
        return false;
    }
    if (!VerifySignature(signature))
    {
        return false;
    }
    if (signature.bytes[0] != 0xE8)
    {
        Telemetry_Logf("[hook] %s: expected a relative call at 0x%08X", what, (unsigned)signature.va);
        return false;
    }

    int32_t originalRelative = 0;
    memcpy(&originalRelative, (const void*)(signature.va + 1), sizeof(originalRelative));
    const uintptr_t originalTarget = signature.va + 5 + (uintptr_t)(intptr_t)originalRelative;

    uint8_t* trampoline = (uint8_t*)AllocTrampoline(5);
    if (trampoline == nullptr)
    {
        Telemetry_Logf("[hook] %s: trampoline allocation failed", what);
        return false;
    }
    WriteRel32Jump(trampoline, originalTarget);
    FlushInstructionCache(GetCurrentProcess(), trampoline, 5);

    uint8_t patch[5];
    patch[0] = 0xE8;  // relative CALL: keeps the caller's return address on the stack
    int32_t relative = ComputeRel32(signature.va, hookAddress);
    memcpy(patch + 1, &relative, sizeof(relative));

    *originalOut = trampoline;
    if (!ApplyPatch(signature.va, patch, sizeof(patch), what))
    {
        *originalOut = nullptr;
        return false;
    }

    Telemetry_Logf("[hook] %s installed at call site 0x%08X (original 0x%08X)",
                   what, (unsigned)signature.va, (unsigned)originalTarget);
    return true;
}

// ---------------------------------------------------------------------------
// 1. Timer resolution.
// ---------------------------------------------------------------------------
bool g_timerPeriodActive = false;

// ---------------------------------------------------------------------------
// 2. Scratch-buffer concurrency fix (0x00563215).
// ---------------------------------------------------------------------------
INIT_ONCE g_scratchOnce = INIT_ONCE_STATIC_INIT;
uint8_t* g_scratchPool64 = nullptr;
uint32_t g_scratchSlotSize = 0;

BOOL CALLBACK InitScratchPoolOnce(PINIT_ONCE, PVOID, PVOID*)
{
    uint32_t size = LoadU32(kScratchSizeVa);
    if (size < 0x1000u || size > 0x100000u)
    {
        size = kScratchSlotFallbackSize;
    }

    g_scratchSlotSize = size;
    g_scratchPool64 = (uint8_t*)VirtualAlloc(nullptr, (SIZE_T)kScratchSlotCount * size,
                                             MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    return TRUE;
}
} // namespace

// These two must have external C linkage so the inline assembler can reference
// the helper by its unmangled name from the naked stub.
extern "C" void* __cdecl Helper_GetAudioScratchBuf(void)
{
    typedef int (__cdecl *FnGetThreadIndex)(void);
    FnGetThreadIndex getThreadIndex = PointerToFunction<FnGetThreadIndex>((void*)(uintptr_t)kWorkerThreadIndexVa);
    const int threadIndex = getThreadIndex();

    InterlockedIncrement(&g_stats.scratchCalls);
    Telemetry_UpdateMax(&g_stats.maxThreadIdx, (LONG)threadIndex);
    if (threadIndex < 0 || threadIndex >= 7)
    {
        InterlockedIncrement(&g_stats.scratchGe7);
    }

    if (Config_Get().fixScratchBuffer)
    {
        InitOnceExecuteOnce(&g_scratchOnce, InitScratchPoolOnce, nullptr, nullptr);
        if (g_scratchPool64 != nullptr && g_scratchSlotSize != 0)
        {
            uint32_t slot;
            if (threadIndex >= 0 && threadIndex < 32)
            {
                slot = (uint32_t)threadIndex;
            }
            else
            {
                uint32_t hash = GetCurrentThreadId();
                hash ^= hash >> 16;
                slot = 32u + (hash & 31u);
            }
            return g_scratchPool64 + ((size_t)slot * g_scratchSlotSize);
        }
    }

    // Original game behaviour (also the fallback if the 64-slot pool failed).
    uint8_t* originalPool = (uint8_t*)(uintptr_t)LoadU32(kScratchPoolVa);
    const uint32_t originalSize = LoadU32(kScratchSizeVa);
    return (threadIndex >= 0 && threadIndex < 7)
               ? (originalPool + ((uint32_t)threadIndex * originalSize))
               : originalPool;
}

extern "C" __declspec(naked) void Stub_GetAudioScratchBuf(void)
{
    __asm
    {
        push ecx
        push edx
        call Helper_GetAudioScratchBuf
        pop edx
        pop ecx
        ret
    }
}

bool InstallScratchPatch()
{
    const PatchSignature& signature = SIG_AUDIOGRAPH_SCRATCH;
    if (!VerifySignature(signature))
    {
        return false;
    }
    if (!IsReadableRange((const void*)signature.va, 41))
    {
        Telemetry_Logf("[patch] scratch stitch at 0x%08X is not readable", (unsigned)signature.va);
        return false;
    }

    uint8_t patch[41];
    patch[0] = 0xE8;
    int32_t relative = (int32_t)((uintptr_t)&Stub_GetAudioScratchBuf - (signature.va + 5));
    memcpy(patch + 1, &relative, sizeof(relative));
    memset(patch + 5, 0x90, 36);

    if (!ApplyPatch(signature.va, patch, sizeof(patch), "AudioGraph scratch fix"))
    {
        return false;
    }

    Telemetry_Logf("[patch] scratch buffer helper installed at 0x%08X (41 bytes)",
                   (unsigned)signature.va);
    return true;
}

// ---------------------------------------------------------------------------
// 3. DirectSound::Write hook (0x00546D00).
// ---------------------------------------------------------------------------
typedef bool (__thiscall *FnDirectSoundWrite)(void* thisPtr, void* pcmData, uint32_t byteLen);
FnDirectSoundWrite g_origDirectSoundWrite = nullptr;

bool __fastcall Hook_DirectSoundWrite(void* thisPtr, void* /*edx*/, void* pcmData, uint32_t byteLen)
{
    InterlockedIncrement(&g_stats.dsWrites);

    if (Config_Get().audioSleepMs >= 0 &&
        LoadU32(kAudioSleepVa) != (uint32_t)Config_Get().audioSleepMs)
    {
        StoreU32(kAudioSleepVa, (uint32_t)Config_Get().audioSleepMs);
    }

    if (Config_Get().logTelemetry && thisPtr != nullptr)
    {
        uint8_t* self = (uint8_t*)thisPtr;
        void* pBuffer = *reinterpret_cast<void* volatile*>(self + 8);
        const uint32_t bufferSize = *reinterpret_cast<volatile uint32_t*>(self + 0x80);
        const uint32_t ourWritePos = *reinterpret_cast<volatile uint32_t*>(self + 0x9C);

        if (pBuffer != nullptr && bufferSize > 0 && byteLen > 0 && byteLen < bufferSize)
        {
            void** vtable = *reinterpret_cast<void***>(pBuffer);
            if (vtable != nullptr && vtable[4] != nullptr)
            {
                typedef HRESULT (__stdcall *FnGetCurrentPosition)(void* self2, DWORD* playCursor, DWORD* writeCursor);
                FnGetCurrentPosition getCurrentPosition = PointerToFunction<FnGetCurrentPosition>(vtable[4]);

                DWORD playCursor = 0;
                DWORD writeCursor = 0;
                if (getCurrentPosition(pBuffer, &playCursor, &writeCursor) == S_OK)
                {
                    const uint32_t play = (uint32_t)playCursor;
                    const uint32_t write = (uint32_t)writeCursor;
                    const uint32_t dmaSpan = (write >= play) ? (write - play)
                                                            : (bufferSize - play + write);
                    const uint32_t ourOffset = (ourWritePos >= play) ? (ourWritePos - play)
                                                                     : (bufferSize - play + ourWritePos);

                    if (ourOffset < dmaSpan)
                    {
                        InterlockedIncrement(&g_stats.dsHazardHits);
                    }
                }
            }
        }
    }

    if (g_origDirectSoundWrite == nullptr)
    {
        return false;
    }
    return g_origDirectSoundWrite(thisPtr, pcmData, byteLen);
}

// ---------------------------------------------------------------------------
// 4. Audio clock 1/60 constant (0x00570860 / displacement at 0x00570864).
// ---------------------------------------------------------------------------
const float g_oneSixtieth = 1.0f / 60.0f;

bool InstallAudioClockFloatPatch()
{
    const PatchSignature& signature = SIG_AUDIOCLOCK_FLOAT;
    if (!VerifySignature(signature))
    {
        return false;
    }

    const uint32_t constantAddress = (uint32_t)(uintptr_t)&g_oneSixtieth;
    uint8_t patch[4];
    memcpy(patch, &constantAddress, sizeof(patch));

    if (!ApplyPatch(signature.va + 4, patch, sizeof(patch), "AudioClock 1/60 constant"))
    {
        return false;
    }

    Telemetry_Logf("[patch] AudioClock 1/60 displacement at 0x%08X -> 0x%08X",
                   (unsigned)(signature.va + 4), (unsigned)constantAddress);
    return true;
}

// ---------------------------------------------------------------------------
// 5. UpdateAudioTimingGlobals hook (0x0053F6D0).
// ---------------------------------------------------------------------------
typedef void (__cdecl *FnUpdateTimingGlobals)(uint32_t newRate);
FnUpdateTimingGlobals g_origUpdateTimingGlobals = nullptr;

void __cdecl Hook_UpdateTimingGlobals(uint32_t newRate)
{
    Telemetry_Logf("[timing] UpdateAudioTimingGlobals(%u) PRE baseSR=%u gSR=%u gSRF=%.4f "
                   "gHalfSR=%.4f gInvSR=%.8f ratio=%.6f",
                   newRate,
                   LoadU32(kBaseSampleRateVa),
                   LoadU32(kSampleRateVa),
                   (double)LoadF32(kSampleRateFVa),
                   (double)LoadF32(kHalfSampleRateVa),
                   (double)LoadF32(kInvSampleRateVa),
                   (double)LoadF32(kSampleRateRatioVa));

    if (g_origUpdateTimingGlobals == nullptr)
    {
        return;
    }
    g_origUpdateTimingGlobals(newRate);

    Telemetry_Logf("[timing] UpdateAudioTimingGlobals POST baseSR=%u gSR=%u gSRF=%.4f "
                   "gHalfSR=%.4f gInvSR=%.8f ratio=%.6f",
                   LoadU32(kBaseSampleRateVa),
                   LoadU32(kSampleRateVa),
                   (double)LoadF32(kSampleRateFVa),
                   (double)LoadF32(kHalfSampleRateVa),
                   (double)LoadF32(kInvSampleRateVa),
                   (double)LoadF32(kSampleRateRatioVa));
}

// ---------------------------------------------------------------------------
// 6. SetAudioSampleRate body hook (0x0053AAD0).
// ---------------------------------------------------------------------------
typedef void (__thiscall *FnSetSampleRateBody)(void* thisPtr, uint32_t rate);
FnSetSampleRateBody g_origSetSampleRateBody = nullptr;

void __fastcall Hook_SetSampleRateBody(void* thisPtr, void* /*edx*/, uint32_t rate)
{
    if (g_origSetSampleRateBody == nullptr)
    {
        return;
    }
    g_origSetSampleRateBody(thisPtr, rate);

    uint8_t* engine = *reinterpret_cast<uint8_t* volatile*>(kAudioEngineVa);
    uint32_t engineSampleRate = 0;
    bool engineSampleRateOk = false;
    if (engine != nullptr && IsReadableRange(engine + 0xB4, sizeof(uint32_t)))
    {
        engineSampleRate = *reinterpret_cast<volatile uint32_t*>(engine + 0xB4);
        engineSampleRateOk = true;
    }

    Telemetry_Logf("[rate] SetAudioSampleRate(%u) baseSR=%u gSR=%u ratio=%.6f cvarSR=%u "
                   "numBufs=%u engineSR=%u%s",
                   rate,
                   LoadU32(kBaseSampleRateVa),
                   LoadU32(kSampleRateVa),
                   (double)LoadF32(kSampleRateRatioVa),
                   LoadU32(kCvarSampleRateVa),
                   LoadU32(kNumBuffersVa),
                   engineSampleRate,
                   engineSampleRateOk ? "" : " (unreadable)");
}

// ---------------------------------------------------------------------------
// 11. Hex-edit collateral restore.
//
// The PCGamingWiki high-FPS hex edit rewrites the shared 60.0f tick constant at
// kTickRateConstVa. The same constant seeds the static initializers of several
// unrelated CVars, so they come up doubled as well. Only values that still
// equal the edited constant are restored; data or console overrides are left
// untouched.
// ---------------------------------------------------------------------------
struct CollateralCvar
{
    const char* name;
    uintptr_t object;
};

const CollateralCvar kCollateralCvars[] = {
    { "Perks.Shock.SizeDenominator", 0x0123C27Cu },
    { "Perks.Shunt.ConeAngle", 0x0123C4B4u },
    { "Vehicle.Components.Drafting.KickInSpeed", 0x0112C894u },
    { "Vehicle.Components.Drafting.VehicleAheadKickInSpeed", 0x0112C8CCu },
    { "Amax.Views.ReflectionAuxFlaresNearFade", 0x0111EA70u },
    { "Vehicle.Effects.DirtLayer.Detail.Duration", 0x0115DFE0u },
    { "Camera2.Chase2.Fov", 0x01142850u },
    { "Camera2.OrbitCamera.Fov", 0x01142C78u },
};
const size_t kCollateralCvarCount = sizeof(kCollateralCvars) / sizeof(kCollateralCvars[0]);

float g_hexTickConst = 60.0f;
const float g_shuntMinSpeed = 60.0f;
bool g_collateralActive = false;
bool g_collateralReadable[8] = {};

struct CollateralOperandSite
{
    const PatchSignature* sig;
    uint32_t operandOffset;
    bool oneSixtieth;
};

const CollateralOperandSite kCollateralOperandSites[] = {
    { &SIG_COLL_VEH_TOPSPEED, 4, false },
    { &SIG_COLL_FALLBACK_MPH, 4, false },
    { &SIG_COLL_RPM_ROTATION, 4, true },
    { &SIG_COLL_TIME_DISPLAY, 4, true },
    { &SIG_COLL_DEGREE_RAMP, 4, true },
};
const size_t kCollateralOperandSiteCount =
    sizeof(kCollateralOperandSites) / sizeof(kCollateralOperandSites[0]);

void Collateral_Apply(bool logChanges)
{
    if (!g_collateralActive || !Config_Get().fixHexEditCollateral)
    {
        return;
    }

    for (size_t i = 0; i < kCollateralCvarCount; ++i)
    {
        const CollateralCvar& entry = kCollateralCvars[i];
        if (!g_collateralReadable[i])
        {
            continue;
        }

        const uintptr_t valueVa = entry.object + 0x24u;
        const uintptr_t defaultVa = entry.object + 0x28u;
        float previous = 0.0f;
        bool changed = false;

        float current = LoadF32(valueVa);
        if (current == g_hexTickConst)
        {
            StoreF32(valueVa, 60.0f);
            previous = current;
            changed = true;
        }

        current = LoadF32(defaultVa);
        if (current == g_hexTickConst)
        {
            StoreF32(defaultVa, 60.0f);
            if (!changed)
            {
                previous = current;
            }
            changed = true;
        }

        if (changed && logChanges)
        {
            Telemetry_Logf("[collateral] %s: %.3f -> 60", entry.name, (double)previous);
        }
    }
}

void Collateral_PatchShuntMinSpeed()
{
    const PatchSignature& signature = SIG_SHUNT_MIN_SPEED_LOAD;
    if (!VerifySignature(signature))
    {
        return;
    }

    const uint32_t constantAddress = (uint32_t)(uintptr_t)&g_shuntMinSpeed;
    uint8_t patch[4];
    memcpy(patch, &constantAddress, sizeof(patch));

    if (!ApplyPatch(signature.va + 4, patch, sizeof(patch), "Shunt min speed"))
    {
        return;
    }

    Telemetry_Logf("[collateral] Shunt min speed load -> 60 (0x%08X)",
                   (unsigned)constantAddress);
}

void Collateral_PatchOperands(bool sixtyEdited, bool sixtiethEdited)
{
    static bool done = false;
    if (done)
    {
        return;
    }
    done = true;

    for (size_t i = 0; i < kCollateralOperandSiteCount; ++i)
    {
        const CollateralOperandSite& site = kCollateralOperandSites[i];
        if (!(site.oneSixtieth ? sixtiethEdited : sixtyEdited))
        {
            continue;
        }
        if (!VerifySignature(*site.sig))
        {
            continue;
        }

        const uint32_t constantAddress = (uint32_t)(uintptr_t)(site.oneSixtieth
            ? &g_oneSixtieth
            : &g_shuntMinSpeed);
        uint8_t patch[4];
        memcpy(patch, &constantAddress, sizeof(patch));

        if (!ApplyPatch(site.sig->va + site.operandOffset, patch, sizeof(patch), site.sig->name))
        {
            continue;
        }

        Telemetry_Logf("[collateral] %s -> private %s",
                       site.sig->name, site.oneSixtieth ? "1/60" : "60");
    }
}

void Collateral_Init()
{
    if (!IsReadableRange((const void*)kTickRateConstVa, 4))
    {
        Telemetry_Logf("[collateral] tick constant unreadable, skipping");
        return;
    }

    memcpy(&g_hexTickConst, (const void*)kTickRateConstVa, sizeof(g_hexTickConst));

    bool sixtiethEdited = false;
    if (IsReadableRange((const void*)kInvTickRateConstVa, 4))
    {
        sixtiethEdited = (LoadF32(kInvTickRateConstVa) != (1.0f / 60.0f));
    }

    if (g_hexTickConst == 60.0f)
    {
        Telemetry_Logf("[collateral] stock exe (tick constant 60), nothing to restore");
        if (Config_Get().fixHexEditCollateral)
        {
            Collateral_PatchOperands(false, sixtiethEdited);
        }
        return;
    }

    if (!_finite(g_hexTickConst) || g_hexTickConst < 30.0f || g_hexTickConst > 1000.0f)
    {
        Telemetry_Logf("[collateral] unexpected tick constant %.3f, skipping",
                       (double)g_hexTickConst);
        if (Config_Get().fixHexEditCollateral)
        {
            Collateral_PatchOperands(false, sixtiethEdited);
        }
        return;
    }

    Telemetry_Logf("[collateral] hex-edited tick constant %.3f detected",
                   (double)g_hexTickConst);

    const AudioFixConfig& config = Config_Get();
    if (config.fixHexEditCollateral)
    {
        Collateral_PatchShuntMinSpeed();
        Collateral_PatchOperands(true, sixtiethEdited);
    }

    for (size_t i = 0; i < kCollateralCvarCount; ++i)
    {
        g_collateralReadable[i] =
            IsReadableRange((const void*)(kCollateralCvars[i].object + 0x24u), 8);
    }

    g_collateralActive = config.fixHexEditCollateral;
    Collateral_Apply(true);
}

// ---------------------------------------------------------------------------
// 7. Per-frame audio fixes + telemetry-only hooks.
// ---------------------------------------------------------------------------
typedef void (__thiscall *FnAudioManagerUpdate)(void* thisPtr);
FnAudioManagerUpdate g_origAudioManagerUpdate = nullptr;
LONGLONG g_qpcFrequency = 0;

// Implemented in section 12 (motion blur) below.
extern bool g_mbLockInitialized;
bool MotionBlur_GetGamePrev(void* cam, float outPos[3]);
void MotionBlur_LogTick();

// Implemented in section 14 (dense-pack probes and object cull fix) below.
void DensePack_LogTick();
void DynObjCull_Update();

// Smoothed rendered-frame duration.
double g_avgFrameSec = 1.0 / 60.0;

void PerFrameAudioFixes()
{
    Collateral_Apply(false);
    DynObjCull_Update();
    MotionBlur_LogTick();
    DensePack_LogTick();

    static LONGLONG lastQpc = 0;
    static bool readabilityChecked = false;
    static bool vehSuspendReadable = false;
    static bool maxPerksReadable = false;
    static bool delayLogStarted = false;
    static LONGLONG lastDelayLogQpc = 0;

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);

    if (lastQpc != 0 && g_qpcFrequency > 0)
    {
        const double dt = (double)(now.QuadPart - lastQpc) / (double)g_qpcFrequency;
        if (dt >= 0.0002 && dt <= 0.25)
        {
            g_avgFrameSec = g_avgFrameSec * 0.9 + dt * 0.1;
        }
    }
    lastQpc = now.QuadPart;

    if (!readabilityChecked)
    {
        readabilityChecked = true;
        vehSuspendReadable = IsReadableRange((const void*)kVehSuspendDelayVa, 4);
        maxPerksReadable = IsReadableRange((const void*)kMaxAudiblePerksVa, 4);
    }

    const AudioFixConfig& config = Config_Get();

    if (config.fixVehicleSuspendDelay && vehSuspendReadable)
    {
        const double fps = 1.0 / g_avgFrameSec;
        uint32_t target = (uint32_t)(kVehSuspendDelayBaseFrames * fps / 60.0 + 0.5);
        if (target < kVehSuspendDelayBaseFrames)
        {
            target = kVehSuspendDelayBaseFrames;
        }
        if (target > 600u)
        {
            target = 600u;
        }

        const uint32_t current = LoadU32(kVehSuspendDelayVa);
        if (current != target)
        {
            const uint32_t difference = (current > target) ? (current - target)
                                                           : (target - current);
            if ((uint64_t)difference * 20u > (uint64_t)target ||
                current < kVehSuspendDelayBaseFrames)
            {
                StoreU32(kVehSuspendDelayVa, target);

                const bool logDue =
                    !delayLogStarted ||
                    (g_qpcFrequency > 0 &&
                     now.QuadPart - lastDelayLogQpc >= g_qpcFrequency * 5);
                if (logDue)
                {
                    Telemetry_Logf("[fix] vehicle suspend delay -> %u frames (~%.0f FPS)",
                                   target, fps);
                    delayLogStarted = true;
                    lastDelayLogQpc = now.QuadPart;
                }
            }
        }
    }

    if (config.maxAudiblePerks >= 1 && maxPerksReadable)
    {
        if (LoadU32(kMaxAudiblePerksVa) != (uint32_t)config.maxAudiblePerks)
        {
            StoreU32(kMaxAudiblePerksVa, (uint32_t)config.maxAudiblePerks);
            Telemetry_Logf("[fix] MaxAudiblePerks -> %d", config.maxAudiblePerks);
        }
    }
}

void __fastcall Hook_AudioManagerUpdate(void* thisPtr, void* /*edx*/)
{
    PerFrameAudioFixes();
    InterlockedIncrement(&g_stats.gameAudioUpdates);
    if (g_origAudioManagerUpdate != nullptr)
    {
        g_origAudioManagerUpdate(thisPtr);
    }
}

typedef void (__thiscall *FnAudioSystemRender)(void* thisPtr);
FnAudioSystemRender g_origAudioSystemRender = nullptr;

void __fastcall Hook_AudioSystemRender(void* thisPtr, void* /*edx*/)
{
    LARGE_INTEGER start;
    LARGE_INTEGER end;
    QueryPerformanceCounter(&start);

    if (g_origAudioSystemRender != nullptr)
    {
        g_origAudioSystemRender(thisPtr);
    }

    QueryPerformanceCounter(&end);
    InterlockedIncrement(&g_stats.audioRenderBlocks);

    if (g_qpcFrequency > 0)
    {
        const LONGLONG elapsedTicks = end.QuadPart - start.QuadPart;
        const LONG elapsedMicroseconds = (LONG)((elapsedTicks * 1000000) / g_qpcFrequency);
        Telemetry_UpdateMax(&g_stats.audioRenderMaxUs, elapsedMicroseconds);
    }
}

typedef bool (__thiscall *FnCmdQueuePush)(void* thisPtr, uint32_t commandId, void* data, uint32_t sizeBytes);
FnCmdQueuePush g_origCmdQueuePush = nullptr;

bool __fastcall Hook_CmdQueuePush(void* thisPtr, void* /*edx*/, uint32_t commandId, void* data, uint32_t sizeBytes)
{
    const bool ok = (g_origCmdQueuePush != nullptr)
                        ? g_origCmdQueuePush(thisPtr, commandId, data, sizeBytes)
                        : false;
    InterlockedIncrement(&g_stats.cmdPushCalls);
    if (!ok)
    {
        InterlockedIncrement(&g_stats.cmdPushDrops);
    }
    return ok;
}

typedef bool (__thiscall *FnRingBufDequeue)(void* thisPtr, void* a, void* b, void* c, void* d);
FnRingBufDequeue g_origRingBufDequeue = nullptr;

bool __fastcall Hook_RingBufDequeue(void* thisPtr, void* /*edx*/, void* a, void* b, void* c, void* d)
{
    const bool ok = (g_origRingBufDequeue != nullptr)
                        ? g_origRingBufDequeue(thisPtr, a, b, c, d)
                        : false;
    InterlockedIncrement(&g_stats.ringDequeueCalls);
    if (!ok)
    {
        InterlockedIncrement(&g_stats.ringUnderruns);
    }
    return ok;
}

typedef bool (__thiscall *FnWaveReadyCheck)(void* thisPtr, void* argument);
FnWaveReadyCheck g_origWaveReadyCheck = nullptr;

bool __fastcall Hook_WaveReadyCheck(void* thisPtr, void* /*edx*/, void* argument)
{
    const bool ok = (g_origWaveReadyCheck != nullptr)
                        ? g_origWaveReadyCheck(thisPtr, argument)
                        : false;
    if (!ok)
    {
        InterlockedIncrement(&g_stats.waveNotReady);
    }
    return ok;
}

typedef bool (__thiscall *FnVehicleAudioToggle)(void* thisPtr, void* handle);
FnVehicleAudioToggle g_origVehicleSuspend = nullptr;
FnVehicleAudioToggle g_origVehicleResume = nullptr;

bool __fastcall Hook_VehicleSuspend(void* thisPtr, void* /*edx*/, void* handle)
{
    InterlockedIncrement(&g_stats.vehSuspend);
    return (g_origVehicleSuspend != nullptr) ? g_origVehicleSuspend(thisPtr, handle) : false;
}

bool __fastcall Hook_VehicleResume(void* thisPtr, void* /*edx*/, void* handle)
{
    InterlockedIncrement(&g_stats.vehResume);
    return (g_origVehicleResume != nullptr) ? g_origVehicleResume(thisPtr, handle) : false;
}

// ---------------------------------------------------------------------------
// 8. Camera velocity preservation + Doppler telemetry (0x005894B0).
// ---------------------------------------------------------------------------
struct Vec3
{
    float x;
    float y;
    float z;
};

typedef Vec3* (__thiscall *FnCameraGetVelocity)(void* thisPtr, Vec3* out);
FnCameraGetVelocity g_origCameraGetVelocity = nullptr;

struct CamVelCacheEntry
{
    void* cam;
    Vec3 vel;
    DWORD lastValidTickMs;
    bool valid;
};

const size_t kCamVelCacheSize = 16;
CamVelCacheEntry g_camVelCache[kCamVelCacheSize] = {};
CRITICAL_SECTION g_camVelLock;
bool g_camVelLockInitialized = false;

Vec3* __fastcall Hook_CameraGetVelocity(void* thisPtr, void* /*edx*/, Vec3* out)
{
    Vec3* ret = (g_origCameraGetVelocity != nullptr)
                    ? g_origCameraGetVelocity(thisPtr, out)
                    : nullptr;
    if (thisPtr == nullptr || out == nullptr)
    {
        return ret;
    }

    const float camDt = *reinterpret_cast<const float*>(
        reinterpret_cast<const uint8_t*>(thisPtr) + 0x9C);
    const float kDtEps = 1.0e-5f;

    // Motion blur writes a synthetic previous view into +0x70, but Doppler must
    // keep using the game's own previous position. The original call above has
    // already consumed its own state, so overwrite only the returned value.
    if (Config_Get().fixMotionBlur && g_mbLockInitialized && camDt > kDtEps)
    {
        float gamePrevPos[3];
        if (MotionBlur_GetGamePrev(thisPtr, gamePrevPos))
        {
            const float* pos = reinterpret_cast<const float*>(
                reinterpret_cast<const uint8_t*>(thisPtr) + 0x2C);
            out->x = (pos[0] - gamePrevPos[0]) / camDt;
            out->y = (pos[1] - gamePrevPos[1]) / camDt;
            out->z = (pos[2] - gamePrevPos[2]) / camDt;
        }
    }

    if (camDt > kDtEps)
    {
        if (Config_Get().logTelemetry)
        {
            InterlockedIncrement(&g_stats.camVelValid);
            const float spd = sqrtf(out->x * out->x + out->y * out->y + out->z * out->z);
            if (spd >= 0.0f && spd < 10000.0f)
            {
                Telemetry_UpdateMax(&g_stats.camMaxSpdX10, (LONG)(spd * 10.0f));
            }
        }

        if (g_camVelLockInitialized)
        {
            EnterCriticalSection(&g_camVelLock);

            CamVelCacheEntry* slot = nullptr;
            for (size_t i = 0; i < kCamVelCacheSize; ++i)
            {
                if (g_camVelCache[i].valid && g_camVelCache[i].cam == thisPtr)
                {
                    slot = &g_camVelCache[i];
                    break;
                }
            }
            if (slot == nullptr)
            {
                for (size_t i = 0; i < kCamVelCacheSize; ++i)
                {
                    if (!g_camVelCache[i].valid)
                    {
                        slot = &g_camVelCache[i];
                        break;
                    }
                }
            }
            if (slot == nullptr)
            {
                const DWORD now = GetTickCount();
                DWORD oldestAge = 0;
                slot = &g_camVelCache[0];
                for (size_t i = 0; i < kCamVelCacheSize; ++i)
                {
                    const DWORD age = (DWORD)(now - g_camVelCache[i].lastValidTickMs);
                    if (i == 0 || age > oldestAge)
                    {
                        oldestAge = age;
                        slot = &g_camVelCache[i];
                    }
                }
            }

            slot->cam = thisPtr;
            slot->vel = *out;
            slot->lastValidTickMs = GetTickCount();
            slot->valid = true;

            LeaveCriticalSection(&g_camVelLock);
        }
    }
    else
    {
        InterlockedIncrement(&g_stats.camVelZeroDt);

        if (Config_Get().fixCameraVelocity && g_camVelLockInitialized)
        {
            EnterCriticalSection(&g_camVelLock);

            for (size_t i = 0; i < kCamVelCacheSize; ++i)
            {
                const CamVelCacheEntry& slot = g_camVelCache[i];
                if (slot.valid && slot.cam == thisPtr)
                {
                    if ((DWORD)(GetTickCount() - slot.lastValidTickMs) < 150u)
                    {
                        *out = slot.vel;
                        InterlockedIncrement(&g_stats.camVelFixed);
                    }
                    break;
                }
            }

            LeaveCriticalSection(&g_camVelLock);
        }
    }

    return ret;
}

// ---------------------------------------------------------------------------
// 12. Motion blur: compare against the camera pose from 1/60 s ago.
//
// Camera::BeginUpdate (0x00589D00) copies the current view (pos, rot, fovTotal)
// into the previous view (+0x70..+0x8F) before the camera moves for the frame,
// so at stock 60 FPS the previous view is the pose from 1/60 s earlier. At high
// frame rates the previous frame is much closer, which made the blur uneven.
// Keep a short history of the entry views and write the interpolated pose from
// now - 1/60 s into the previous view instead. Camera::GetVelocity must still
// see the game's own previous position; Hook_CameraGetVelocity corrects its
// result from gamePrev.
// ---------------------------------------------------------------------------
struct MbSample
{
    double t;
    float view[8];   // pos(3), rot(4), fovTotal(1): same layout as +0x70
};

const size_t kMbHistory = 48;

struct MbCamSlot
{
    void* cam;
    double lastCallT;
    size_t head;
    size_t count;
    MbSample hist[kMbHistory];
    float gamePrev[8];
    bool gamePrevValid;

    // Probes (2 s window).
    LONG calls;
    LONG zeroDtCalls;
    LONG zeroDtMoved;
    double blurSum;
    float blurMin;
    float blurMax;
    double gameBlurSum;
    LONG blurN;

    float lastEntryPos[3];
    float lastWrittenPrev[3];
    bool haveLast;
};

const size_t kMbSlots = 8;
MbCamSlot g_mbSlots[kMbSlots] = {};
CRITICAL_SECTION g_mbLock;
bool g_mbLockInitialized = false;

const double kMbLookbackSec = 1.0 / 60.0;

void MbPushSample(MbCamSlot* slot, double t, const float view[8])
{
    if (slot->count == 0)
    {
        slot->head = 0;
    }

    slot->hist[slot->head].t = t;
    memcpy(slot->hist[slot->head].view, view, sizeof(slot->hist[slot->head].view));
    slot->head = (slot->head + 1) % kMbHistory;
    if (slot->count < kMbHistory)
    {
        ++slot->count;
    }
}

MbCamSlot* MbFindSlot(void* cam, bool create)
{
    for (size_t i = 0; i < kMbSlots; ++i)
    {
        if (g_mbSlots[i].cam == cam)
        {
            return &g_mbSlots[i];
        }
    }

    if (!create)
    {
        return nullptr;
    }

    MbCamSlot* slot = nullptr;
    for (size_t i = 0; i < kMbSlots; ++i)
    {
        if (g_mbSlots[i].cam == nullptr)
        {
            slot = &g_mbSlots[i];
            break;
        }
    }

    if (slot == nullptr)
    {
        slot = &g_mbSlots[0];
        for (size_t i = 1; i < kMbSlots; ++i)
        {
            if (g_mbSlots[i].lastCallT < slot->lastCallT)
            {
                slot = &g_mbSlots[i];
            }
        }
    }

    memset(slot, 0, sizeof(*slot));
    slot->cam = cam;
    slot->blurMin = FLT_MAX;
    return slot;
}

bool MotionBlur_GetGamePrev(void* cam, float outPos[3])
{
    if (!g_mbLockInitialized)
    {
        return false;
    }

    bool found = false;
    EnterCriticalSection(&g_mbLock);
    MbCamSlot* slot = MbFindSlot(cam, false);
    if (slot != nullptr && slot->gamePrevValid)
    {
        outPos[0] = slot->gamePrev[0];
        outPos[1] = slot->gamePrev[1];
        outPos[2] = slot->gamePrev[2];
        found = true;
    }
    LeaveCriticalSection(&g_mbLock);
    return found;
}

typedef void (__thiscall *FnCameraBeginUpdate)(void* cam, float dt);
FnCameraBeginUpdate g_origCameraBeginUpdate = nullptr;

void __fastcall Hook_CameraBeginUpdate(void* cam, void* /*edx*/, float dt)
{
    if (g_origCameraBeginUpdate == nullptr)
    {
        return;
    }

    if (cam == nullptr || !Config_Get().fixMotionBlur ||
        !g_mbLockInitialized || g_qpcFrequency <= 0)
    {
        g_origCameraBeginUpdate(cam, dt);
        return;
    }

    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    const double now = (double)qpc.QuadPart / (double)g_qpcFrequency;

    const uint8_t* camBytes = reinterpret_cast<const uint8_t*>(cam);
    float entryView[8];
    memcpy(entryView, camBytes + 0x2C, 3 * sizeof(float));
    memcpy(entryView + 3, camBytes + 0x48, 4 * sizeof(float));
    entryView[7] = *reinterpret_cast<const float*>(camBytes + 0x90) +
                   *reinterpret_cast<const float*>(camBytes + 0x58);

    EnterCriticalSection(&g_mbLock);
    MbCamSlot* slot = MbFindSlot(cam, true);
    if (slot == nullptr)
    {
        LeaveCriticalSection(&g_mbLock);
        g_origCameraBeginUpdate(cam, dt);
        return;
    }

    if (Config_Get().logTelemetry)
    {
        ++slot->calls;
        if (!(dt > 1.0e-5f))
        {
            ++slot->zeroDtCalls;
            if (slot->haveLast &&
                (entryView[0] != slot->lastEntryPos[0] ||
                 entryView[1] != slot->lastEntryPos[1] ||
                 entryView[2] != slot->lastEntryPos[2]))
            {
                ++slot->zeroDtMoved;
            }
        }

        if (slot->haveLast)
        {
            const float dx = entryView[0] - slot->lastWrittenPrev[0];
            const float dy = entryView[1] - slot->lastWrittenPrev[1];
            const float dz = entryView[2] - slot->lastWrittenPrev[2];
            const float blur = sqrtf(dx * dx + dy * dy + dz * dz);
            slot->blurSum += (double)blur;
            if (slot->blurN == 0 || blur < slot->blurMin)
            {
                slot->blurMin = blur;
            }
            if (blur > slot->blurMax)
            {
                slot->blurMax = blur;
            }
            ++slot->blurN;

            const float gx = entryView[0] - slot->lastEntryPos[0];
            const float gy = entryView[1] - slot->lastEntryPos[1];
            const float gz = entryView[2] - slot->lastEntryPos[2];
            slot->gameBlurSum += (double)sqrtf(gx * gx + gy * gy + gz * gz);
        }

        slot->lastEntryPos[0] = entryView[0];
        slot->lastEntryPos[1] = entryView[1];
        slot->lastEntryPos[2] = entryView[2];
    }

    const double gap = now - slot->lastCallT;
    if (slot->count == 0 || gap > 0.1)
    {
        slot->count = 0;
        MbPushSample(slot, now, entryView);
    }
    else if (gap < 0.0005)
    {
        // Same-frame duplicate call: this entry view is not a new rendered pose.
    }
    else
    {
        MbPushSample(slot, slot->lastCallT, entryView);
    }
    slot->lastCallT = now;

    LeaveCriticalSection(&g_mbLock);
    g_origCameraBeginUpdate(cam, dt);
    EnterCriticalSection(&g_mbLock);

    slot = MbFindSlot(cam, false);
    if (slot == nullptr)
    {
        LeaveCriticalSection(&g_mbLock);
        return;
    }

    memcpy(slot->gamePrev, camBytes + 0x70, sizeof(slot->gamePrev));
    slot->gamePrevValid = true;

    if (gap >= kMbLookbackSec || slot->count < 2)
    {
        // Stock behaviour at <= 60 FPS: keep the view the game just wrote.
        memcpy(slot->lastWrittenPrev, slot->gamePrev, sizeof(slot->lastWrittenPrev));
    }
    else
    {
        const double targetT = now - kMbLookbackSec;
        const size_t newestIdx = (slot->head + kMbHistory - 1) % kMbHistory;
        const size_t oldestIdx = (slot->head + kMbHistory - slot->count) % kMbHistory;
        const MbSample* newest = &slot->hist[newestIdx];
        const MbSample* oldest = &slot->hist[oldestIdx];

        float blurView[8];
        if (targetT < oldest->t)
        {
            memcpy(blurView, oldest->view, sizeof(blurView));
        }
        else if (targetT >= newest->t)
        {
            memcpy(blurView, newest->view, sizeof(blurView));
        }
        else
        {
            const MbSample* older = nullptr;
            const MbSample* newer = newest;
            for (size_t i = 1; i < slot->count; ++i)
            {
                const size_t idx = (slot->head + kMbHistory - 1 - i) % kMbHistory;
                const MbSample* sample = &slot->hist[idx];
                if (sample->t <= targetT)
                {
                    older = sample;
                    break;
                }
                newer = sample;
            }

            if (older == nullptr)
            {
                memcpy(blurView, oldest->view, sizeof(blurView));
            }
            else
            {
                float f = 0.0f;
                if (newer->t > older->t)
                {
                    f = (float)((targetT - older->t) / (newer->t - older->t));
                }
                if (f < 0.0f)
                {
                    f = 0.0f;
                }
                if (f > 1.0f)
                {
                    f = 1.0f;
                }

                for (size_t i = 0; i < 3; ++i)
                {
                    blurView[i] = older->view[i] +
                                  (newer->view[i] - older->view[i]) * f;
                }
                blurView[7] = older->view[7] +
                              (newer->view[7] - older->view[7]) * f;

                float q1[4];
                memcpy(q1, newer->view + 3, sizeof(q1));
                const float dot = older->view[3] * q1[0] +
                                  older->view[4] * q1[1] +
                                  older->view[5] * q1[2] +
                                  older->view[6] * q1[3];
                if (dot < 0.0f)
                {
                    for (size_t i = 0; i < 4; ++i)
                    {
                        q1[i] = -q1[i];
                    }
                }

                float q[4];
                for (size_t i = 0; i < 4; ++i)
                {
                    q[i] = older->view[3 + i] +
                           (q1[i] - older->view[3 + i]) * f;
                }
                const float length = sqrtf(q[0] * q[0] + q[1] * q[1] +
                                           q[2] * q[2] + q[3] * q[3]);
                if (length < 1.0e-6f)
                {
                    memcpy(blurView + 3, q1, sizeof(q1));
                }
                else
                {
                    for (size_t i = 0; i < 4; ++i)
                    {
                        blurView[3 + i] = q[i] / length;
                    }
                }
            }
        }

        memcpy(reinterpret_cast<uint8_t*>(cam) + 0x70, blurView, sizeof(blurView));
        memcpy(slot->lastWrittenPrev, blurView, sizeof(slot->lastWrittenPrev));
    }

    slot->haveLast = true;
    LeaveCriticalSection(&g_mbLock);
}

void MotionBlur_Init()
{
    Telemetry_Logf("[motionblur] history mode (pose from 1/60 s ago), shutter untouched");
}

void MotionBlur_LogTick()
{
    if (!Config_Get().logTelemetry || !g_mbLockInitialized || g_qpcFrequency <= 0)
    {
        return;
    }

    static LONGLONG lastLogQpc = 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (lastLogQpc != 0 && now.QuadPart - lastLogQpc < g_qpcFrequency * 2)
    {
        return;
    }
    lastLogQpc = now.QuadPart;

    EnterCriticalSection(&g_mbLock);

    MbCamSlot* busiest = nullptr;
    for (size_t i = 0; i < kMbSlots; ++i)
    {
        if (g_mbSlots[i].cam != nullptr &&
            (busiest == nullptr || g_mbSlots[i].calls > busiest->calls))
        {
            busiest = &g_mbSlots[i];
        }
    }

    if (busiest != nullptr && busiest->calls > 0)
    {
        const double avg = (busiest->blurN > 0)
                               ? busiest->blurSum / (double)busiest->blurN
                               : 0.0;
        const double gameAvg = (busiest->blurN > 0)
                                   ? busiest->gameBlurSum / (double)busiest->blurN
                                   : 0.0;
        const float blurMin = (busiest->blurN > 0) ? busiest->blurMin : 0.0f;
        const float blurMax = (busiest->blurN > 0) ? busiest->blurMax : 0.0f;
        Telemetry_Logf("[mblur] cam=0x%08X calls=%ld zeroDt=%ld zeroDtMoved=%ld "
                       "blur min/avg/max=%.4f/%.4f/%.4f gameBlurAvg=%.4f",
                       (unsigned)(uintptr_t)busiest->cam, busiest->calls,
                       busiest->zeroDtCalls, busiest->zeroDtMoved,
                       (double)blurMin, avg, (double)blurMax, gameAvg);
    }

    for (size_t i = 0; i < kMbSlots; ++i)
    {
        MbCamSlot& slot = g_mbSlots[i];
        slot.calls = 0;
        slot.zeroDtCalls = 0;
        slot.zeroDtMoved = 0;
        slot.blurSum = 0.0;
        slot.blurMin = FLT_MAX;
        slot.blurMax = 0.0f;
        slot.gameBlurSum = 0.0;
        slot.blurN = 0;
    }

    LeaveCriticalSection(&g_mbLock);
}

// ---------------------------------------------------------------------------
// 9. Telemetry-only camera/RPM/pitch hooks.
// ---------------------------------------------------------------------------
typedef void (__thiscall *FnCameraMgrUpdate)(void* thisPtr, float dt);
FnCameraMgrUpdate g_origCameraMgrUpdate = nullptr;

void __fastcall Hook_CameraMgrUpdate(void* thisPtr, void* /*edx*/, float dt)
{
    if (dt <= 1.0e-5f)
    {
        InterlockedIncrement(&g_stats.camUpdZeroDt);
    }
    else
    {
        InterlockedIncrement(&g_stats.camUpdNonZeroDt);
    }

    if (g_origCameraMgrUpdate != nullptr)
    {
        g_origCameraMgrUpdate(thisPtr, dt);
    }
}

typedef void (__thiscall *FnVoiceSetPitch)(void* thisPtr, float pitch);
FnVoiceSetPitch g_origVoice1SetPitch = nullptr;
FnVoiceSetPitch g_origVoice2SetPitch = nullptr;

void RecordVoicePitch(float pitch)
{
    InterlockedIncrement(&g_stats.voicePitchCalls);
    if (pitch > 0.0f && pitch < 100.0f)
    {
        const LONG pitchX1000 = (LONG)(pitch * 1000.0f);
        Telemetry_UpdateMin(&g_stats.pitchMinX1000, pitchX1000);
        Telemetry_UpdateMax(&g_stats.pitchMaxX1000, pitchX1000);
    }
}

void __fastcall Hook_Voice1SetPitch(void* thisPtr, void* /*edx*/, float pitch)
{
    RecordVoicePitch(pitch);
    if (g_origVoice1SetPitch != nullptr)
    {
        g_origVoice1SetPitch(thisPtr, pitch);
    }
}

void __fastcall Hook_Voice2SetPitch(void* thisPtr, void* /*edx*/, float pitch)
{
    RecordVoicePitch(pitch);
    if (g_origVoice2SetPitch != nullptr)
    {
        g_origVoice2SetPitch(thisPtr, pitch);
    }
}

typedef bool (__thiscall *FnAudioSetParam)(void* thisPtr, void* handle, uint32_t paramId, float value);
FnAudioSetParam g_origVehSetDynamicsRpm = nullptr;

bool __fastcall Hook_VehSetDynamicsRpm(void* thisPtr, void* /*edx*/, void* handle,
                                       uint32_t paramId, float value)
{
    InterlockedIncrement(&g_stats.rpmSetCalls);
    if (value >= 0.0f && value < 100000.0f)
    {
        const LONG rpmX10 = (LONG)(value * 10.0f);
        Telemetry_UpdateMin(&g_stats.rpmMinX10, rpmX10);
        Telemetry_UpdateMax(&g_stats.rpmMaxX10, rpmX10);
    }

    return (g_origVehSetDynamicsRpm != nullptr)
               ? g_origVehSetDynamicsRpm(thisPtr, handle, paramId, value)
               : false;
}

// ---------------------------------------------------------------------------
// 10. Frame-rate independent menu auto-repeat (0x008434C0).
// ---------------------------------------------------------------------------
typedef bool (__thiscall *FnInputIsRepeat)(void* device, uint32_t idx, uint32_t delay, uint32_t period);
FnInputIsRepeat g_origInputIsRepeat = nullptr;

namespace
{
struct RepeatState
{
    const void* record;      // key: address of the 16-byte button record
    uint16_t lastRawCount;   // hold counter seen at the last state update
    LONGLONG lastSeenQpc;    // QPC time of the last state update
    LONGLONG pressQpc;       // QPC time of the press frame
    uint32_t prevVirtual;    // virtual (time-based) count of the previous frame
    uint32_t curVirtual;     // virtual count of the current frame
};
const size_t kRepeatSlots = 512;   // power of two
RepeatState g_repeatStates[kRepeatSlots] = {};
CRITICAL_SECTION g_repeatLock;
bool g_repeatLockInitialized = false;

RepeatState* FindOrClaimRepeatSlot(const void* record, bool* justClaimed)
{
    if (justClaimed != nullptr)
    {
        *justClaimed = false;
    }

    const size_t start = ((uintptr_t)record >> 4) & (kRepeatSlots - 1);
    for (size_t probe = 0; probe < kRepeatSlots; ++probe)
    {
        RepeatState& slot = g_repeatStates[(start + probe) & (kRepeatSlots - 1)];
        if (slot.record == record)
        {
            return &slot;
        }
        if (slot.record == nullptr)
        {
            slot.record = record;
            if (justClaimed != nullptr)
            {
                *justClaimed = true;
            }
            return &slot;
        }
    }
    return nullptr;
}
} // namespace

bool CallOriginalInputIsRepeat(void* device, uint32_t idx, uint32_t delay, uint32_t period)
{
    return (g_origInputIsRepeat != nullptr)
               ? g_origInputIsRepeat(device, idx, delay, period)
               : false;
}

bool __fastcall Hook_InputIsRepeat(void* device, void* /*edx*/, uint32_t idx, uint32_t delay, uint32_t period)
{
    if (device == nullptr || !Config_Get().fixMenuRepeat || !g_repeatLockInitialized ||
        g_qpcFrequency <= 0)
    {
        return CallOriginalInputIsRepeat(device, idx, delay, period);
    }

    uint8_t* array = *reinterpret_cast<uint8_t* const*>(
        reinterpret_cast<const uint8_t*>(device) + 8);
    if (array == nullptr)
    {
        return CallOriginalInputIsRepeat(device, idx, delay, period);
    }

    uint8_t* record = array + (size_t)idx * 16;
    const uint16_t c = *reinterpret_cast<const volatile uint16_t*>(record + 6);
    const uint16_t d = (uint16_t)delay;
    const uint16_t p = (uint16_t)period;

    if (c == 0)
    {
        return false;
    }

    uint32_t prev = 0;
    uint32_t cur = 0;

    EnterCriticalSection(&g_repeatLock);

    bool justClaimed = false;
    RepeatState* slot = FindOrClaimRepeatSlot(record, &justClaimed);
    if (slot == nullptr)
    {
        LeaveCriticalSection(&g_repeatLock);
        return CallOriginalInputIsRepeat(device, idx, delay, period);
    }

    LARGE_INTEGER nowCounter;
    QueryPerformanceCounter(&nowCounter);
    const LONGLONG now = nowCounter.QuadPart;
    const LONGLONG staleLimit = g_qpcFrequency / 20;

    if (c != slot->lastRawCount || c == 1 || now - slot->lastSeenQpc > staleLimit)
    {
        if (justClaimed || c == 1 || c < slot->lastRawCount ||
            now - slot->lastSeenQpc > staleLimit)
        {
            slot->pressQpc = now - ((LONGLONG)(c - 1) * g_qpcFrequency) / 60;
            slot->prevVirtual = 0;
        }
        else
        {
            slot->prevVirtual = slot->curVirtual;
        }

        const LONGLONG hz = (LONGLONG)Config_Get().menuRepeatHz;
        uint32_t virtualCount = 1u + (uint32_t)(((now - slot->pressQpc) * hz) / g_qpcFrequency);
        if (virtualCount < slot->prevVirtual)
        {
            virtualCount = slot->prevVirtual;
        }
        slot->curVirtual = virtualCount;
        slot->lastRawCount = c;
        slot->lastSeenQpc = now;
    }

    prev = slot->prevVirtual;
    cur = slot->curVirtual;

    LeaveCriticalSection(&g_repeatLock);

    if (c == 1)
    {
        return true;
    }

    if (p == 0)
    {
        return cur >= (uint32_t)d;
    }

    const uint32_t delay32 = (uint32_t)d;
    const uint32_t period32 = (uint32_t)p;
    const uint32_t prevLimit = prev + 1;
    const uint32_t minimum = (delay32 >= 2) ? delay32 : 2u;
    const uint32_t lo = (prevLimit > minimum) ? prevLimit : minimum;
    if (lo > cur)
    {
        return false;
    }

    const uint32_t first = delay32 + ((lo - delay32 + period32 - 1u) / period32) * period32;
    return first <= cur;
}

// ---------------------------------------------------------------------------
// 14. Dense-pack sound probes and object cull fix.
// ---------------------------------------------------------------------------
volatile LONG g_doAllocCalls = 0;
volatile LONG g_doAllocSteals = 0;
volatile LONG g_doAllocNull = 0;
volatile LONG g_doPoolMax = 0;
volatile LONG g_doCullSuspends = 0;
volatile LONG g_pickupOverflowSuspends = 0;
volatile LONG g_voiceListMax = 0;
volatile LONG g_voiceListSum = 0;
volatile LONG g_voiceListBlocks = 0;

// Enlarged replacement pool. When DynObjPoolSlots is left at 8 none of this is
// installed and g_dynPoolActive keeps pointing at the game's own pool.
static const int kDynObjMaxSlots = 128;
static const size_t kDynObjSlotSize = 0x1Cu;

static __declspec(align(4)) uint8_t g_dynPoolBuffer[4 + kDynObjMaxSlots * kDynObjSlotSize];
int g_dynPoolSlots = 8;
uint8_t* g_dynPoolActive = (uint8_t*)0x01246A88;
float g_dynPoolFreeKey = 0.0f;

uint8_t* DynPoolSlot(int i)
{
    return g_dynPoolActive + 4 + (size_t)i * kDynObjSlotSize;
}

void DynPoolSlotSetFree(uint8_t* slot)
{
    memset(slot, 0, kDynObjSlotSize);
    *reinterpret_cast<float*>(slot + 0x0C) = g_dynPoolFreeKey;
}

// Replacement for Pool_Find (0x00C78D60): the incoming ecx is ignored so every
// caller operates on the active pool, which is our enlarged buffer.
void* __fastcall Hook_PoolFind(void* /*pool*/, void* /*edx*/, const void* key)
{
    const uint8_t* keyBytes = reinterpret_cast<const uint8_t*>(key);
    const uint32_t keyA = *reinterpret_cast<const uint32_t*>(keyBytes);
    const uint16_t keyB = *reinterpret_cast<const uint16_t*>(keyBytes + 4);

    for (int i = 0; i < g_dynPoolSlots; ++i)
    {
        uint8_t* slot = DynPoolSlot(i);
        const uint32_t slotA = *reinterpret_cast<const uint32_t*>(slot + 0x04);
        const uint16_t slotB = *reinterpret_cast<const uint16_t*>(slot + 0x08);
        if (slotA == keyA && slotB == keyB)
        {
            return slot;
        }
    }
    return nullptr;
}

// Replacement for Pool_Alloc (0x00C78DB0): first free slot, otherwise steal the
// busy slot with the smallest start time that is strictly below the free key.
void* __fastcall Hook_PoolAlloc(void* /*pool*/, void* /*edx*/)
{
    for (int i = 0; i < g_dynPoolSlots; ++i)
    {
        uint8_t* slot = DynPoolSlot(i);
        if (*reinterpret_cast<uint32_t*>(slot + 0x04) == 0)
        {
            *reinterpret_cast<int*>(g_dynPoolActive) += 1;
            return slot;
        }
    }

    int victim = -1;
    float victimStart = 0.0f;
    for (int i = 0; i < g_dynPoolSlots; ++i)
    {
        uint8_t* slot = DynPoolSlot(i);
        const float startTime = *reinterpret_cast<float*>(slot + 0x0C);
        if (startTime < g_dynPoolFreeKey && (victim < 0 || startTime < victimStart))
        {
            victim = i;
            victimStart = startTime;
        }
    }

    return (victim >= 0) ? DynPoolSlot(victim) : nullptr;
}

// Replacement for Pool_Free (0x00C78ED0).
void __fastcall Hook_PoolFree(void* /*pool*/, void* /*edx*/, const void* key)
{
    uint8_t* slot = reinterpret_cast<uint8_t*>(Hook_PoolFind(g_dynPoolActive, nullptr, key));
    if (slot != nullptr)
    {
        DynPoolSlotSetFree(slot);
        *reinterpret_cast<int*>(g_dynPoolActive) -= 1;
    }
}

bool InstallDynObjPoolEnlarge(int slots)
{
    if (slots <= 8)
    {
        return false;
    }

    if (!VerifySignature(SIG_DYNOBJ_POOL_FIND) ||
        !VerifySignature(SIG_DYNOBJ_POOL_ALLOC) ||
        !VerifySignature(SIG_DYNOBJ_POOL_FREE) ||
        !VerifySignature(SIG_DYNOBJ_POOL_LOOP_START) ||
        !VerifySignature(SIG_DYNOBJ_POOL_LOOP_END))
    {
        Telemetry_Logf("[patch] DynObj sound pool: signature verification failed, nothing installed");
        return false;
    }

    if (!IsReadableRange((const void*)kDynObjFreeKeyVa, sizeof(float)))
    {
        Telemetry_Logf("[patch] DynObj sound pool: free key at 0x%08X is not readable",
                       (unsigned)kDynObjFreeKeyVa);
        return false;
    }

    g_dynPoolFreeKey = LoadF32(kDynObjFreeKeyVa);
    *reinterpret_cast<int*>(g_dynPoolBuffer) = 0;
    for (int i = 0; i < slots; ++i)
    {
        DynPoolSlotSetFree(g_dynPoolBuffer + 4 + (size_t)i * kDynObjSlotSize);
    }

    const uint32_t loopStart =
        (uint32_t)(uintptr_t)(g_dynPoolBuffer + 8);
    const uint32_t loopEnd =
        (uint32_t)(uintptr_t)(g_dynPoolBuffer + 8 + (size_t)slots * kDynObjSlotSize);
    uint8_t patch[4];
    memcpy(patch, &loopStart, sizeof(patch));
    if (!ApplyPatch(SIG_DYNOBJ_POOL_LOOP_START.va + 1, patch, sizeof(patch),
                    "DynObj pool loop start"))
    {
        return false;
    }
    memcpy(patch, &loopEnd, sizeof(patch));
    if (!ApplyPatch(SIG_DYNOBJ_POOL_LOOP_END.va + 2, patch, sizeof(patch),
                    "DynObj pool loop end"))
    {
        return false;
    }

    g_dynPoolSlots = slots;
    g_dynPoolActive = g_dynPoolBuffer;

    void* dummyOriginal = nullptr;
    const bool findHooked = InstallEntryHook(SIG_DYNOBJ_POOL_FIND, 6,
                                             (uintptr_t)&Hook_PoolFind,
                                             &dummyOriginal, "DynObj pool find");
    const bool allocHooked = InstallEntryHook(SIG_DYNOBJ_POOL_ALLOC, 6,
                                              (uintptr_t)&Hook_PoolAlloc,
                                              &dummyOriginal, "DynObj pool alloc");
    const bool freeHooked = InstallEntryHook(SIG_DYNOBJ_POOL_FREE, 5,
                                             (uintptr_t)&Hook_PoolFree,
                                             &dummyOriginal, "DynObj pool free");
    if (!findHooked || !allocHooked || !freeHooked)
    {
        Telemetry_Logf("[patch] DynObj sound pool: %d of 3 entry hooks failed",
                       (findHooked ? 0 : 1) + (allocHooked ? 0 : 1) + (freeHooked ? 0 : 1));
    }

    Telemetry_Logf("[patch] DynObj sound pool: %d slots at 0x%08X (game: 8)",
                   slots, (unsigned)(uintptr_t)g_dynPoolBuffer);
    return true;
}

typedef void* (__thiscall *FnDynObjAlloc)(void*);
FnDynObjAlloc g_origDynObjAlloc = nullptr;

void* __fastcall Hook_DynObjAlloc(void* pool, void* /*edx*/)
{
    // The game's counter at slot 0 is only a statistic and can drift negative,
    // so derive occupancy from the active pool's slots themselves. A slot is
    // busy when the dword at slot+4 (pool + 8 + i*0x1C) is non-zero.
    const bool poolReadable =
        IsReadableRange(g_dynPoolActive, 4u + (size_t)g_dynPoolSlots * 0x1Cu);
    const auto countBusySlots = [](bool readable) -> int
    {
        if (!readable)
        {
            return -1;
        }

        const uint8_t* base = g_dynPoolActive;
        int busy = 0;
        for (int i = 0; i < g_dynPoolSlots; ++i)
        {
            const uint32_t state =
                *reinterpret_cast<const volatile uint32_t*>(base + 8u + (size_t)i * 0x1Cu);
            if (state != 0)
            {
                ++busy;
            }
        }
        return busy;
    };

    const int busyBefore = countBusySlots(poolReadable);

    void* result = (g_origDynObjAlloc != nullptr) ? g_origDynObjAlloc(pool) : nullptr;

    InterlockedIncrement(&g_doAllocCalls);
    if (result == nullptr)
    {
        InterlockedIncrement(&g_doAllocNull);
    }
    else if (busyBefore == g_dynPoolSlots)
    {
        InterlockedIncrement(&g_doAllocSteals);
    }

    const int busyAfter = countBusySlots(poolReadable);
    if (busyAfter >= 0)
    {
        Telemetry_UpdateMax(&g_doPoolMax, (LONG)busyAfter);
    }

    return result;
}

typedef bool (__thiscall *FnSuspendEntity)(void*, void*);
FnSuspendEntity g_origDynObjCullSuspend = nullptr;
FnSuspendEntity g_origPickupOverflowSuspend = nullptr;

bool __fastcall Hook_DynObjCullSuspend(void* sys, void* /*edx*/, void* handle)
{
    InterlockedIncrement(&g_doCullSuspends);
    return (g_origDynObjCullSuspend != nullptr)
               ? g_origDynObjCullSuspend(sys, handle)
               : false;
}

bool __fastcall Hook_PickupOverflowSuspend(void* sys, void* /*edx*/, void* handle)
{
    InterlockedIncrement(&g_pickupOverflowSuspends);
    return (g_origPickupOverflowSuspend != nullptr)
               ? g_origPickupOverflowSuspend(sys, handle)
               : false;
}

typedef void (__thiscall *FnVoiceListRender)(void*);
FnVoiceListRender g_origVoiceListRender = nullptr;

void __fastcall Hook_VoiceListRender(void* list, void* /*edx*/)
{
    LONG n = 0;
    if (list != nullptr &&
        IsReadableRange(reinterpret_cast<uint8_t*>(list) + 0x0C, sizeof(void*)))
    {
        void* voice = *reinterpret_cast<void* volatile*>(
            reinterpret_cast<uint8_t*>(list) + 0x0C);
        while (voice != nullptr && n < 100000)
        {
            ++n;
            if (!IsReadableRange(reinterpret_cast<uint8_t*>(voice) + 0x44, sizeof(void*)))
            {
                break;
            }
            voice = *reinterpret_cast<void* volatile*>(
                reinterpret_cast<uint8_t*>(voice) + 0x44);
        }
    }

    Telemetry_UpdateMax(&g_voiceListMax, n);
    InterlockedExchangeAdd(&g_voiceListSum, n);
    InterlockedIncrement(&g_voiceListBlocks);

    if (g_origVoiceListRender != nullptr)
    {
        g_origVoiceListRender(list);
    }
}

void DensePack_LogTick()
{
    if (!Config_Get().logTelemetry || g_qpcFrequency <= 0)
    {
        return;
    }

    static LONGLONG lastLogQpc = 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (lastLogQpc != 0 && now.QuadPart - lastLogQpc < g_qpcFrequency * 2)
    {
        return;
    }
    lastLogQpc = now.QuadPart;

    const LONG doAlloc = InterlockedExchange(&g_doAllocCalls, 0);
    const LONG steals = InterlockedExchange(&g_doAllocSteals, 0);
    const LONG nullAllocs = InterlockedExchange(&g_doAllocNull, 0);
    const LONG poolMax = InterlockedExchange(&g_doPoolMax, 0);
    const LONG doCull = InterlockedExchange(&g_doCullSuspends, 0);
    const LONG pickupMute = InterlockedExchange(&g_pickupOverflowSuspends, 0);
    const LONG voicesMax = InterlockedExchange(&g_voiceListMax, 0);
    const LONG voicesSum = InterlockedExchange(&g_voiceListSum, 0);
    const LONG voicesBlocks = InterlockedExchange(&g_voiceListBlocks, 0);

    if (doAlloc == 0 && steals == 0 && nullAllocs == 0 && poolMax == 0 &&
        doCull == 0 && pickupMute == 0 && voicesMax == 0 && voicesSum == 0 &&
        voicesBlocks == 0)
    {
        return;
    }

    const double voicesAvg = (voicesBlocks > 0)
                                 ? (double)voicesSum / (double)voicesBlocks
                                 : 0.0;

    const bool poolNowReadable = IsReadableRange(g_dynPoolActive, sizeof(int));
    const int poolNow = poolNowReadable ? *reinterpret_cast<volatile int*>(g_dynPoolActive) : 0;

    if (poolNowReadable)
    {
        Telemetry_Logf("[dense] doAlloc=%ld steals=%ld null=%ld poolMax=%ld doCull=%ld "
                       "pickupMute=%ld voices max=%ld avg=%.1f slots=%d statNow=%d",
                       doAlloc, steals, nullAllocs, poolMax, doCull, pickupMute,
                       voicesMax, voicesAvg, g_dynPoolSlots, poolNow);
    }
    else
    {
        Telemetry_Logf("[dense] doAlloc=%ld steals=%ld null=%ld poolMax=%ld doCull=%ld "
                       "pickupMute=%ld voices max=%ld avg=%.1f slots=%d",
                       doAlloc, steals, nullAllocs, poolMax, doCull, pickupMute,
                       voicesMax, voicesAvg, g_dynPoolSlots);
    }
}

// The dynamic-object update path compares the squared listener distance against
// the raw CullDistance CVar, which cuts objects at sqrt(350) ~= 19 m instead of
// 350 m. Redirect the compare's absolute memory operand to our squared float.
float g_dynObjCullSq = 350.0f * 350.0f;
bool g_dynObjCullFixActive = false;

bool InstallDynObjCullDistancePatch()
{
    const PatchSignature& signature = SIG_DYNOBJ_CULL_COMPARE;
    if (!VerifySignature(signature))
    {
        return false;
    }

    const uint32_t squaredAddress = (uint32_t)(uintptr_t)&g_dynObjCullSq;
    uint8_t patch[4];
    memcpy(patch, &squaredAddress, sizeof(patch));

    if (!ApplyPatch(signature.va + 3, patch, sizeof(patch), "DynObj cull distance"))
    {
        return false;
    }

    g_dynObjCullFixActive = true;
    Telemetry_Logf("[patch] DynObj cull compare -> squared CullDistance (0x%08X)",
                   (unsigned)squaredAddress);
    return true;
}

void DynObjCull_Update()
{
    if (!g_dynObjCullFixActive)
    {
        return;
    }

    static bool readabilityChecked = false;
    static bool cvarReadable = false;
    if (!readabilityChecked)
    {
        readabilityChecked = true;
        cvarReadable = IsReadableRange((const void*)kDynObjCullCvarVa, sizeof(float));
    }
    if (!cvarReadable)
    {
        return;
    }

    const float cullDistance = *reinterpret_cast<volatile float*>(kDynObjCullCvarVa);
    if (_finite(cullDistance) && cullDistance >= 0.0f)
    {
        g_dynObjCullSq = cullDistance * cullDistance;
    }
}

bool g_hooksInstalled = false;

void Hooks_InstallAll()
{
    if (g_hooksInstalled)
    {
        return;
    }
    g_hooksInstalled = true;

    const AudioFixConfig& config = Config_Get();
    Telemetry_Logf("[init] Hooks_InstallAll (pid=%lu)", (unsigned long)GetCurrentProcessId());

    const bool preEngineOk = IsReadableRange((const void*)kAudioEngineVa, sizeof(uint32_t));
    const bool preWorkersOk = IsReadableRange((const void*)kNumWorkersVa, sizeof(uint32_t));
    Telemetry_Logf("[init] pre-install audio state: pEngine=0x%08X workers=%d",
                   preEngineOk ? LoadU32(kAudioEngineVa) : 0u,
                   preWorkersOk ? (int)LoadU32(kNumWorkersVa) : 0);

    InitializeCriticalSection(&g_camVelLock);
    g_camVelLockInitialized = true;
    InitializeCriticalSection(&g_mbLock);
    g_mbLockInitialized = true;

    LARGE_INTEGER frequency;
    if (QueryPerformanceFrequency(&frequency))
    {
        g_qpcFrequency = frequency.QuadPart;
    }

    if (config.logTelemetry)
    {
        Telemetry_Logf("[sig] verifying %u signatures", (unsigned)kAllSignaturesCount);
        for (size_t i = 0; i < kAllSignaturesCount; ++i)
        {
            VerifySignature(kAllSignatures[i]);
        }
    }

    if (config.fixHexEditCollateral)
    {
        Collateral_Init();
    }

    if (config.fixMotionBlur)
    {
        MotionBlur_Init();
    }

    if (config.fixTimerResolution)
    {
        if (timeBeginPeriod(1) == TIMERR_NOERROR)
        {
            g_timerPeriodActive = true;
            Telemetry_Logf("[fix] timeBeginPeriod(1) active");
        }
        else
        {
            Telemetry_Logf("[fix] timeBeginPeriod(1) failed");
        }
    }

    if (config.fixScratchBuffer || config.logTelemetry)
    {
        InstallScratchPatch();
    }

    if (config.logTelemetry || config.audioSleepMs >= 0)
    {
        InstallEntryHook(SIG_DSOUND_WRITE, 6, (uintptr_t)&Hook_DirectSoundWrite,
                         (void**)&g_origDirectSoundWrite, "DirectSound::Write");
    }

    if (config.fixAudioClockFloat)
    {
        InstallAudioClockFloatPatch();
    }

    if (config.fixDynObjCullDistance)
    {
        InstallDynObjCullDistancePatch();
    }

    if (config.dynObjPoolSlots > 8)
    {
        InstallDynObjPoolEnlarge(config.dynObjPoolSlots);
    }

    if (config.logTelemetry)
    {
        InstallCallSiteHook(SIG_DYNOBJ_ALLOC_CALL, (uintptr_t)&Hook_DynObjAlloc,
                            (void**)&g_origDynObjAlloc, "DynObj pool alloc call");
        InstallCallSiteHook(SIG_DYNOBJ_CULL_SUSPEND_CALL, (uintptr_t)&Hook_DynObjCullSuspend,
                            (void**)&g_origDynObjCullSuspend, "DynObj cull suspend call");
        InstallCallSiteHook(SIG_PICKUP_OVERFLOW_SUSPEND_CALL,
                            (uintptr_t)&Hook_PickupOverflowSuspend,
                            (void**)&g_origPickupOverflowSuspend,
                            "Pickup overflow suspend call");
        InstallEntryHook(SIG_VOICELIST_RENDER, 8, (uintptr_t)&Hook_VoiceListRender,
                         (void**)&g_origVoiceListRender, "VoiceList render");
    }

    InitializeCriticalSection(&g_repeatLock);
    g_repeatLockInitialized = true;
    if (config.fixMenuRepeat)
    {
        InstallEntryHook(SIG_INPUT_ISREPEAT, 7, (uintptr_t)&Hook_InputIsRepeat,
                         (void**)&g_origInputIsRepeat, "Input::IsRepeat");
    }

    if (config.fixCameraVelocity || config.logTelemetry)
    {
        InstallEntryHook(SIG_CAMERA_GET_VELOCITY, 8, (uintptr_t)&Hook_CameraGetVelocity,
                         (void**)&g_origCameraGetVelocity, "Camera::GetVelocity");
    }

    if (config.fixMotionBlur)
    {
        InstallEntryHook(SIG_CAMERA_BEGIN_UPDATE, 6, (uintptr_t)&Hook_CameraBeginUpdate,
                         (void**)&g_origCameraBeginUpdate, "Camera::BeginUpdate");
    }

    if (config.logTelemetry)
    {
        InstallEntryHook(SIG_UPDATE_TIMING_GLOBALS, 6, (uintptr_t)&Hook_UpdateTimingGlobals,
                         (void**)&g_origUpdateTimingGlobals, "UpdateAudioTimingGlobals");
    }

    if (config.logTelemetry || config.fixVehicleSuspendDelay || config.maxAudiblePerks >= 1 ||
        config.fixHexEditCollateral || config.fixMotionBlur || config.fixDynObjCullDistance)
    {
        InstallEntryHook(SIG_AUDIOMANAGER_UPDATE, 7, (uintptr_t)&Hook_AudioManagerUpdate,
                         (void**)&g_origAudioManagerUpdate, "AudioManager::Update");
    }

    if (config.logTelemetry)
    {
        InstallEntryHook(SIG_SET_SAMPLE_RATE_BODY, 7, (uintptr_t)&Hook_SetSampleRateBody,
                         (void**)&g_origSetSampleRateBody, "SetAudioSampleRate body");

        InstallEntryHook(SIG_AUDIOSYSTEM_RENDER, 10, (uintptr_t)&Hook_AudioSystemRender,
                         (void**)&g_origAudioSystemRender, "AudioSystem::Render");
        InstallEntryHook(SIG_CMDQUEUE_PUSH, 5, (uintptr_t)&Hook_CmdQueuePush,
                         (void**)&g_origCmdQueuePush, "CmdQueue::Push");

        InstallCallSiteHook(SIG_RINGBUF_DEQUEUE_CALL, (uintptr_t)&Hook_RingBufDequeue,
                            (void**)&g_origRingBufDequeue, "RingBufDequeue call");
        InstallCallSiteHook(SIG_WAVE_READY_CALL, (uintptr_t)&Hook_WaveReadyCheck,
                            (void**)&g_origWaveReadyCheck, "WaveReadyCheck call");
        InstallCallSiteHook(SIG_VEH_SUSPEND_CALL, (uintptr_t)&Hook_VehicleSuspend,
                            (void**)&g_origVehicleSuspend, "VehicleAudio suspend call");
        InstallCallSiteHook(SIG_VEH_RESUME_CALL, (uintptr_t)&Hook_VehicleResume,
                            (void**)&g_origVehicleResume, "VehicleAudio resume call");

        InstallEntryHook(SIG_CAMERA_MGR_UPDATE, 6, (uintptr_t)&Hook_CameraMgrUpdate,
                         (void**)&g_origCameraMgrUpdate, "CameraManager::Update");
        InstallEntryHook(SIG_VOICE1_SETPITCH, 5, (uintptr_t)&Hook_Voice1SetPitch,
                         (void**)&g_origVoice1SetPitch, "Voice1::SetPitch");
        InstallEntryHook(SIG_VOICE2_SETPITCH, 7, (uintptr_t)&Hook_Voice2SetPitch,
                         (void**)&g_origVoice2SetPitch, "Voice2::SetPitch");
        InstallCallSiteHook(SIG_VEH_SET_RPM_CALL, (uintptr_t)&Hook_VehSetDynamicsRpm,
                            (void**)&g_origVehSetDynamicsRpm,
                            "VehicleAudio SetDynamicsRPM call");
    }

    if (g_trampolinePage != nullptr)
    {
        DWORD oldProtect = 0;
        if (!VirtualProtect(g_trampolinePage, kTrampolinePageSize, PAGE_EXECUTE_READ, &oldProtect))
        {
            Telemetry_Logf("[init] trampoline page VirtualProtect(PAGE_EXECUTE_READ) failed (%lu)",
                           (unsigned long)GetLastError());
        }
    }

    Telemetry_Logf("[init] Hooks_InstallAll complete (%u patch records)",
                   (unsigned)g_patchRecordCount);

    // Startup snapshot: workers/CPU globals and the two runtime thunks.
    if (config.logTelemetry)
    {
        const bool workersOk = IsReadableRange((const void*)kNumWorkersVa, sizeof(uint32_t));
        const bool cpuMinusOneOk = IsReadableRange((const void*)kNumCpuMinusOneVa, sizeof(uint32_t));
        const bool thunkWorkersOk = IsReadableRange((const void*)kThunkNumWorkersVa, sizeof(uint32_t));
        const bool thunkCpuMinusOneOk = IsReadableRange((const void*)kThunkNumCpuMinusOneVa, sizeof(uint32_t));

        Telemetry_Logf("[init] runtime snapshot workers=%d%s cpuM1=%d%s "
                       "thunks: 0x00547910->0x%08X%s, 0x0055F980->0x%08X%s",
                       workersOk ? (int)LoadU32(kNumWorkersVa) : 0,
                       workersOk ? "" : " (n/a)",
                       cpuMinusOneOk ? (int)LoadU32(kNumCpuMinusOneVa) : 0,
                       cpuMinusOneOk ? "" : " (n/a)",
                       thunkWorkersOk ? LoadU32(kThunkNumWorkersVa) : 0u,
                       thunkWorkersOk ? "" : " (n/a)",
                       thunkCpuMinusOneOk ? LoadU32(kThunkNumCpuMinusOneVa) : 0u,
                       thunkCpuMinusOneOk ? "" : " (n/a)");
    }
}

void Hooks_Shutdown()
{
    if (g_timerPeriodActive)
    {
        timeEndPeriod(1);
        g_timerPeriodActive = false;
    }
    g_hooksInstalled = false;
}
