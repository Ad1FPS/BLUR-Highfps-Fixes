#include <windows.h>
#include <unknwn.h> // LPUNKNOWN (windows.h omits COM with WIN32_LEAN_AND_MEAN)

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "hooks.h"
#include "telemetry.h"

HMODULE g_hSelfModule = nullptr;

namespace
{
HMODULE g_realDInput8 = nullptr;
INIT_ONCE g_realLoadOnce = INIT_ONCE_STATIC_INIT;
INIT_ONCE g_audioFixOnce = INIT_ONCE_STATIC_INIT;

typedef HRESULT (WINAPI *FnDirectInput8Create)(HINSTANCE hinst, DWORD dwVersion, REFIID riidltf,
                                               LPVOID* ppvOut, LPUNKNOWN punkOuter);
typedef HRESULT (WINAPI *FnDllCanUnloadNow)(void);
typedef HRESULT (WINAPI *FnDllGetClassObject)(REFCLSID rclsid, REFIID riid, LPVOID* ppv);
typedef HRESULT (WINAPI *FnDllRegisterServer)(void);
typedef HRESULT (WINAPI *FnDllUnregisterServer)(void);
typedef const void* (WINAPI *FnGetdfDIJoystick)(void);

FnDirectInput8Create g_pfnDirectInput8Create = nullptr;
FnDllCanUnloadNow g_pfnDllCanUnloadNow = nullptr;
FnDllGetClassObject g_pfnDllGetClassObject = nullptr;
FnDllRegisterServer g_pfnDllRegisterServer = nullptr;
FnDllUnregisterServer g_pfnDllUnregisterServer = nullptr;
FnGetdfDIJoystick g_pfnGetdfDIJoystick = nullptr;

template <typename T>
T GetExport(HMODULE module, const char* name)
{
    FARPROC proc = GetProcAddress(module, name);
    T function = nullptr;
    if (proc != nullptr)
    {
        static_assert(sizeof(T) == sizeof(proc), "unexpected function pointer size");
        memcpy(&function, &proc, sizeof(function));
    }
    return function;
}

BOOL CALLBACK LoadRealDInput8Once(PINIT_ONCE, PVOID, PVOID*)
{
    WCHAR systemDirectory[MAX_PATH] = { 0 };
    const UINT capacity = (UINT)(sizeof(systemDirectory) / sizeof(systemDirectory[0]));
    const UINT length = GetSystemDirectoryW(systemDirectory, capacity);
    if (length == 0 || length >= capacity)
    {
        return FALSE;
    }

    WCHAR path[MAX_PATH * 2] = { 0 };
    if (swprintf_s(path, sizeof(path) / sizeof(path[0]), L"%s\\dinput8.dll", systemDirectory) < 0)
    {
        return FALSE;
    }

    // Absolute path to SysWOW64 (a 32-bit WOW64 process is redirected there by
    // GetSystemDirectoryW), never our own proxy DLL.
    HMODULE realModule = LoadLibraryW(path);
    if (realModule == nullptr)
    {
        return FALSE;
    }

    const FnDirectInput8Create directInput8Create =
        GetExport<FnDirectInput8Create>(realModule, "DirectInput8Create");
    const FnDllCanUnloadNow dllCanUnloadNow =
        GetExport<FnDllCanUnloadNow>(realModule, "DllCanUnloadNow");
    const FnDllGetClassObject dllGetClassObject =
        GetExport<FnDllGetClassObject>(realModule, "DllGetClassObject");
    const FnDllRegisterServer dllRegisterServer =
        GetExport<FnDllRegisterServer>(realModule, "DllRegisterServer");
    const FnDllUnregisterServer dllUnregisterServer =
        GetExport<FnDllUnregisterServer>(realModule, "DllUnregisterServer");
    const FnGetdfDIJoystick getdfDIJoystick =
        GetExport<FnGetdfDIJoystick>(realModule, "GetdfDIJoystick");

    if (directInput8Create == nullptr ||
        dllCanUnloadNow == nullptr ||
        dllGetClassObject == nullptr ||
        dllRegisterServer == nullptr ||
        dllUnregisterServer == nullptr ||
        getdfDIJoystick == nullptr)
    {
        FreeLibrary(realModule);
        return FALSE;
    }

    g_pfnDirectInput8Create = directInput8Create;
    g_pfnDllCanUnloadNow = dllCanUnloadNow;
    g_pfnDllGetClassObject = dllGetClassObject;
    g_pfnDllRegisterServer = dllRegisterServer;
    g_pfnDllUnregisterServer = dllUnregisterServer;
    g_pfnGetdfDIJoystick = getdfDIJoystick;
    g_realDInput8 = realModule;
    return TRUE;
}

bool LoadRealDInput8()
{
    InitOnceExecuteOnce(&g_realLoadOnce, LoadRealDInput8Once, nullptr, nullptr);
    return g_realDInput8 != nullptr && g_pfnDirectInput8Create != nullptr;
}

BOOL CALLBACK AudioFixInitOnce(PINIT_ONCE, PVOID, PVOID*)
{
    Config_Load(g_hSelfModule);
    if (!Config_Get().enabled)
    {
        return TRUE;
    }

    Telemetry_Init(Config_GetModuleDir(), Config_Get().logTelemetry);

    // Keep this DLL loaded for the lifetime of the process: hooks point into our
    // image, so it must never be unloaded while the game is running. Pinning
    // guarantees DLL_PROCESS_DETACH only happens at process exit.
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&g_audioFixOnce), &pinned))
    {
        Telemetry_Logf("[init] could not pin module (%lu); hooks not installed",
                       (unsigned long)GetLastError());
        return TRUE;
    }

    Hooks_InstallAll();
    return TRUE;
}

void AudioFix_InitOnce()
{
    InitOnceExecuteOnce(&g_audioFixOnce, AudioFixInitOnce, nullptr, nullptr);
}
} // namespace

extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE hinst, DWORD dwVersion, REFIID riidltf,
                                             LPVOID* ppvOut, LPUNKNOWN punkOuter)
{
    LoadRealDInput8();
    AudioFix_InitOnce();

    if (g_pfnDirectInput8Create == nullptr)
    {
        return E_FAIL;
    }
    return g_pfnDirectInput8Create(hinst, dwVersion, riidltf, ppvOut, punkOuter);
}

extern "C" HRESULT WINAPI DllCanUnloadNow(void)
{
    LoadRealDInput8();
    return (g_pfnDllCanUnloadNow != nullptr) ? g_pfnDllCanUnloadNow() : S_FALSE;
}

extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv)
{
    LoadRealDInput8();
    return (g_pfnDllGetClassObject != nullptr) ? g_pfnDllGetClassObject(rclsid, riid, ppv)
                                               : CLASS_E_CLASSNOTAVAILABLE;
}

extern "C" HRESULT WINAPI DllRegisterServer(void)
{
    LoadRealDInput8();
    return (g_pfnDllRegisterServer != nullptr) ? g_pfnDllRegisterServer() : E_FAIL;
}

extern "C" HRESULT WINAPI DllUnregisterServer(void)
{
    LoadRealDInput8();
    return (g_pfnDllUnregisterServer != nullptr) ? g_pfnDllUnregisterServer() : E_FAIL;
}

extern "C" const void* WINAPI GetdfDIJoystick(void)
{
    LoadRealDInput8();
    return (g_pfnGetdfDIJoystick != nullptr) ? g_pfnGetdfDIJoystick() : nullptr;
}

BOOL WINAPI DllMain(HINSTANCE hModule, DWORD reason, LPVOID lpvReserved)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_hSelfModule = hModule;
        DisableThreadLibraryCalls(hModule);
    }
    else if (reason == DLL_PROCESS_DETACH)
    {
        // The module is pinned, so detach only happens at process exit. Patches
        // are intentionally never restored; shutdown only stops periodic work.
        Hooks_Shutdown();
        Telemetry_Shutdown();

        if (g_realDInput8 != nullptr)
        {
            if (lpvReserved == nullptr)
            {
                FreeLibrary(g_realDInput8);
            }
            g_realDInput8 = nullptr;
        }
    }
    return TRUE;
}
