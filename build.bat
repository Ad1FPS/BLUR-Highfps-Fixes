@echo off
setlocal EnableDelayedExpansion

cd /d "%~dp0"

rem ---------------------------------------------------------------------------
rem Locate the MSVC x86 toolchain with vswhere (skip if cl.exe is already in PATH).
rem ---------------------------------------------------------------------------
where cl >nul 2>nul
if errorlevel 1 (
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if not exist "!VSWHERE!" (
        echo [build] ERROR: cl.exe is not in PATH and vswhere.exe was not found. Install Visual Studio 2019/2022 or Build Tools with the C++ x86 toolset.
        exit /b 1
    )
    for /f "usebackq tokens=*" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
    if not defined VSINSTALL (
        echo [build] ERROR: no Visual Studio installation with the C++ x86/x64 tools was found.
        exit /b 1
    )
    call "!VSINSTALL!\VC\Auxiliary\Build\vcvars32.bat" >nul
)

where cl >nul 2>nul
if errorlevel 1 (
    echo [build] ERROR: cl.exe is not available after initializing the toolchain.
    exit /b 1
)

if defined VSCMD_ARG_TGT_ARCH (
    if /i not "!VSCMD_ARG_TGT_ARCH!"=="x86" (
        echo [build] ERROR: the active compiler targets !VSCMD_ARG_TGT_ARCH!; use an x86 ^(32-bit^) Developer Command Prompt or run build.bat from a plain prompt.
        exit /b 1
    )
)

if not exist "build" mkdir "build"
if errorlevel 1 (
    echo [build] ERROR: could not create the build directory.
    exit /b 1
)

rem ---------------------------------------------------------------------------
rem 32-bit proxy DLL.
rem ---------------------------------------------------------------------------
echo [build] Compiling build\dinput8.dll ...
cl /nologo /O2 /MT /W4 /EHsc /std:c++17 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /LD /Fe:build\dinput8.dll /Fo:build\ src\dinput8_proxy.cpp src\config.cpp src\telemetry.cpp src\hooks.cpp /link /DEF:src\dinput8.def winmm.lib
if errorlevel 1 (
    echo [build] ERROR: dinput8.dll build failed.
    exit /b 1
)

rem ---------------------------------------------------------------------------
rem Offline signature verifier (console EXE).
rem ---------------------------------------------------------------------------
echo [build] Compiling build\verify_sigs.exe ...
cl /nologo /O2 /MT /W4 /EHsc /std:c++17 /DWIN32_LEAN_AND_MEAN /Fe:build\verify_sigs.exe /Fo:build\ src\verify_sigs.cpp
if errorlevel 1 (
    echo [build] ERROR: verify_sigs.exe build failed.
    exit /b 1
)

echo [build] OK: build\dinput8.dll and build\verify_sigs.exe
exit /b 0
