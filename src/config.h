#pragma once

#include <windows.h>

// Runtime configuration for the Blur high-FPS audio fix.
// Every field maps 1:1 to a key in the [AudioFix] section of blur_audiofix.ini.
struct AudioFixConfig
{
    bool enabled;               // Enabled
    bool logTelemetry;          // LogTelemetry
    bool fixScratchBuffer;      // FixScratchBuffer
    bool fixTimerResolution;    // FixTimerResolution
    int  audioSleepMs;          // AudioSleepMs (-1 = leave the game's value untouched)
    bool fixAudioClockFloat;    // FixAudioClockFloat
    bool fixCameraVelocity;     // FixCameraVelocity
    bool fixMenuRepeat;         // FixMenuRepeat
    int  menuRepeatHz;          // MenuRepeatHz (reference rate the game's frame counts were tuned for)
    bool fixVehicleSuspendDelay; // FixVehicleSuspendDelay
    int  maxAudiblePerks;        // MaxAudiblePerks (-1 = leave the game's value untouched)
    bool fixHexEditCollateral;   // FixHexEditCollateral (group A)
    bool fixMotionBlur;          // FixMotionBlur
    bool fixDynObjCullDistance;  // FixDynObjCullDistance
    int  dynObjPoolSlots;        // DynObjPoolSlots
};

// Loads (and if necessary creates) blur_audiofix.ini next to the supplied module.
void Config_Load(HMODULE hSelfModule);

// Current configuration. Only written once by Config_Load() before any hook runs.
const AudioFixConfig& Config_Get();

// Directory that contains the proxy DLL (and therefore blur_audiofix.ini/.log).
const char* Config_GetModuleDir();
