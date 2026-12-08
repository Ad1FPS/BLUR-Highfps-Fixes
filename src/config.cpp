#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace
{
const char kSection[] = "AudioFix";

// Kept free of comments that only make sense after a build; every option is
// documented here so a fresh install is self-explanatory.
const char kDefaultIni[] =
    "; Blur high-FPS audio fix (Ad1FPS) - configuration file.\r\n"
    "; 1 = enabled, 0 = disabled. Values are read on the next game launch.\r\n"
    "\r\n"
    "[AudioFix]\r\n"
    "; Master switch for the dinput8 proxy (0 disables every fix and hook).\r\n"
    "Enabled=1\r\n"
    "\r\n"
    "; Write periodic diagnostic telemetry to blur_audiofix.log (0 = off by default).\r\n"
    "LogTelemetry=0\r\n"
    "\r\n"
    "; Optional safety net, off by default. Gives every audio worker thread its own DSP scratch buffer.\r\n"
    "; Telemetry showed Blur never uses more than 7 worker slots, so this is normally not needed.\r\n"
    "FixScratchBuffer=0\r\n"
    "\r\n"
    "; Raise the Windows timer resolution to 1 ms while the game runs.\r\n"
    "FixTimerResolution=1\r\n"
    "\r\n"
    "; Value written to Audio.PC.Engine.AudioSleep (game default is 5).\r\n"
    "; Valid range is -1 to 10; -1 leaves the game's own value untouched.\r\n"
    "AudioSleepMs=1\r\n"
    "\r\n"
    "; Restore the 1/60 audio-clock constant that the 120 FPS hex edit\r\n"
    "; changed to 1/120 in the shared .rdata float pool.\r\n"
    "FixAudioClockFloat=1\r\n"
    "\r\n"
    "; Preserve the last valid camera velocity on 0-tick high-FPS frames so\r\n"
    "; ListenerVelocity never drops to zero and triggers Doppler pitch warble.\r\n"
    "FixCameraVelocity=1\r\n"
    "\r\n"
    "; Make menu auto-repeat (holding or tapping arrows / D-pad) behave like at 60 FPS\r\n"
    "; instead of speeding up with the frame rate.\r\n"
    "FixMenuRepeat=1\r\n"
    "\r\n"
    "; Reference rate for menu auto-repeat timing (20-240, default 60). Lower = slower repeats.\r\n"
    "MenuRepeatHz=60\r\n"
    "\r\n"
    "; Keep the AI-car audio suspend/resume debounce at its intended ~0.5 s at any\r\n"
    "; frame rate (the game counts it in frames, so at high FPS cars cut in and out).\r\n"
    "FixVehicleSuspendDelay=1\r\n"
    "\r\n"
    "; Maximum number of power-up sounds audible at once (game default 4, range 1-16).\r\n"
    "; -1 leaves the game's value untouched.\r\n"
    "MaxAudiblePerks=-1\r\n"
    "\r\n"
    "; The PCGamingWiki high-FPS hex edit also doubles several unrelated game values\r\n"
    "; (Shock power-up size, Shunt cone, drafting speeds, lens flare fade, dirt build-up,\r\n"
    "; chase/orbit camera FOV CVars).\r\n"
    "; 1 = restore them to stock. No effect on an unedited Blur.exe.\r\n"
    "FixHexEditCollateral=1\r\n"
    "\r\n"
    "; Keep camera motion blur at its normal 60 FPS strength at high frame rates\r\n"
    "; (the game compares against the previous frame, which gets too close at high FPS).\r\n"
    "; 0 = game's own behaviour.\r\n"
    "FixMotionBlur=1\r\n"
    "\r\n"
    "; The game cuts sounds of physical objects (props, debris) about 19 m away\r\n"
    "; instead of the intended 350 m because one distance check forgets to square\r\n"
    "; the limit. 1 = use the intended distance.\r\n"
    "FixDynObjCullDistance=1\r\n"
    "\r\n"
    "; The game keeps at most 8 physical-object sounds (impacts, debris, power-up\r\n"
    "; hits) tracked at once and cuts the oldest when a 9th starts; in a dense pack\r\n"
    "; that happens constantly. Number of slots to use (8 = game's own, max 128).\r\n"
    "DynObjPoolSlots=32\r\n";

AudioFixConfig g_config = { true, false, false, true, 1, true, true, true, 60, true, -1, true, true, true, 32 };

char g_moduleDir[MAX_PATH] = { 0 };
char g_iniPath[MAX_PATH * 2] = { 0 };

bool ReadBool(const char* key, bool defaultValue)
{
    if (g_iniPath[0] == '\0')
    {
        return defaultValue;
    }
    return GetPrivateProfileIntA(kSection, key, defaultValue ? 1 : 0, g_iniPath) != 0;
}

int ReadInt(const char* key, int defaultValue)
{
    if (g_iniPath[0] == '\0')
    {
        return defaultValue;
    }

    char raw[64] = { 0 };
    GetPrivateProfileStringA(kSection, key, "", raw, (DWORD)sizeof(raw), g_iniPath);

    // GetPrivateProfileIntA does not reliably parse a leading '-', so parse the
    // sign ourselves. This is required for AudioSleepMs=-1 (leave game default).
    if (raw[0] == '-')
    {
        return -atoi(raw + 1);
    }

    return GetPrivateProfileIntA(kSection, key, defaultValue, g_iniPath);
}
} // namespace

void Config_Load(HMODULE hSelfModule)
{
    char modulePath[MAX_PATH] = { 0 };
    DWORD length = GetModuleFileNameA(hSelfModule, modulePath, (DWORD)sizeof(modulePath));
    if (length == 0 || length >= (DWORD)sizeof(modulePath))
    {
        modulePath[0] = '.';
        modulePath[1] = '\0';
    }

    char* lastBackslash = strrchr(modulePath, '\\');
    char* lastSlash = strrchr(modulePath, '/');
    if (lastSlash != nullptr && (lastBackslash == nullptr || lastSlash > lastBackslash))
    {
        lastBackslash = lastSlash;
    }
    if (lastBackslash != nullptr)
    {
        *lastBackslash = '\0';
    }
    if (modulePath[0] == '\0')
    {
        modulePath[0] = '.';
        modulePath[1] = '\0';
    }

    snprintf(g_moduleDir, sizeof(g_moduleDir), "%s", modulePath);

    int pathLength = snprintf(g_iniPath, sizeof(g_iniPath), "%s\\blur_audiofix.ini", g_moduleDir);
    if (pathLength < 0)
    {
        g_iniPath[0] = '\0';
    }

    if (g_iniPath[0] != '\0' && GetFileAttributesA(g_iniPath) == INVALID_FILE_ATTRIBUTES)
    {
        HANDLE file = CreateFileA(g_iniPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            WriteFile(file, kDefaultIni, (DWORD)strlen(kDefaultIni), &written, nullptr);
            CloseHandle(file);
        }
    }

    g_config.enabled = ReadBool("Enabled", true);
    g_config.logTelemetry = ReadBool("LogTelemetry", false);
    g_config.fixScratchBuffer = ReadBool("FixScratchBuffer", false);
    g_config.fixTimerResolution = ReadBool("FixTimerResolution", true);
    g_config.audioSleepMs = ReadInt("AudioSleepMs", 1);
    if (g_config.audioSleepMs < -1)
    {
        g_config.audioSleepMs = -1;
    }
    if (g_config.audioSleepMs > 10)
    {
        g_config.audioSleepMs = 10;
    }
    g_config.fixAudioClockFloat = ReadBool("FixAudioClockFloat", true);
    g_config.fixCameraVelocity = ReadBool("FixCameraVelocity", true);
    g_config.fixMenuRepeat = ReadBool("FixMenuRepeat", true);
    g_config.menuRepeatHz = ReadInt("MenuRepeatHz", 60);
    if (g_config.menuRepeatHz < 20)
    {
        g_config.menuRepeatHz = 20;
    }
    if (g_config.menuRepeatHz > 240)
    {
        g_config.menuRepeatHz = 240;
    }
    g_config.fixVehicleSuspendDelay = ReadBool("FixVehicleSuspendDelay", true);
    g_config.maxAudiblePerks = ReadInt("MaxAudiblePerks", -1);
    if (g_config.maxAudiblePerks < 1)
    {
        g_config.maxAudiblePerks = -1;
    }
    if (g_config.maxAudiblePerks > 16)
    {
        g_config.maxAudiblePerks = 16;
    }
    g_config.fixHexEditCollateral = ReadBool("FixHexEditCollateral", true);
    g_config.fixMotionBlur = ReadBool("FixMotionBlur", true);
    g_config.fixDynObjCullDistance = ReadBool("FixDynObjCullDistance", true);
    g_config.dynObjPoolSlots = ReadInt("DynObjPoolSlots", 32);
    if (g_config.dynObjPoolSlots < 8)
    {
        g_config.dynObjPoolSlots = 8;
    }
    if (g_config.dynObjPoolSlots > 128)
    {
        g_config.dynObjPoolSlots = 128;
    }
}

const AudioFixConfig& Config_Get()
{
    return g_config;
}

const char* Config_GetModuleDir()
{
    return g_moduleDir;
}
