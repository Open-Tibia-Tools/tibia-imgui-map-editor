@echo off
setlocal enabledelayedexpansion

REM ============================================================
REM  Tibia Map Editor Ninja Build Script
REM  Builds x64 Release with Ninja and generates compile_commands.json
REM  All detailed output is logged to build_ninja.log
REM ============================================================

set "SCRIPT_DIR=%~dp0"
set "PROJECT_ROOT=%SCRIPT_DIR:~0,-1%"
set "SOURCE_DIR=%PROJECT_ROOT%\ImguiMapEditor"
set "BUILD_DIR=%PROJECT_ROOT%\build-ninja"
set "LOG_FILE=%PROJECT_ROOT%\build_ninja.log"

REM Start fresh log
echo ============================================================ > "%LOG_FILE%"
echo   Tibia Map Editor - Build Log                           >> "%LOG_FILE%"
echo   Started: %DATE% %TIME%                                  >> "%LOG_FILE%"
echo ============================================================ >> "%LOG_FILE%"
echo. >> "%LOG_FILE%"

echo.
echo ========================================================
echo   Tibia Map Editor Ninja Build (x64 Release)
echo   Log: build_ninja.log
echo ========================================================
echo.

echo [1/6] Checking for Ninja...
ninja --version >nul 2>&1
if !ERRORLEVEL! neq 0 (
    echo ERROR: Ninja was not found.
    exit /b 1
)
echo OK - Ninja found.

echo [2/6] Finding Visual C++ toolchain...
set "VW=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VW%" (
    echo ERROR: vswhere.exe not found.
    exit /b 1
)

set "VSP="
for /f "usebackq tokens=*" %%i in (`"%VW%" -latest -products * -property installationPath`) do (
    set "VSP=%%i"
)
if "%VSP%"=="" (
    for /f "usebackq tokens=*" %%i in (`"%VW%" -all -prerelease -latest -products * -property installationPath`) do (
        set "VSP=%%i"
    )
)

if "%VSP%"=="" (
    echo ERROR: Visual Studio installation not found.
    exit /b 1
)

echo Found VS at: %VSP%
echo Initializing x64 environment...

set "VV=%VSP%\VC\Auxiliary\Build\vcvarsall.bat"
if not exist "%VV%" (
    echo ERROR: vcvarsall.bat not found.
    exit /b 1
)

call "%VV%" x64 >nul
if !ERRORLEVEL! neq 0 (
    echo ERROR: Failed to initialize x64 environment.
    exit /b 1
)
echo OK - Environment initialized.

where cl.exe >nul 2>&1
if !ERRORLEVEL! neq 0 (
    echo ERROR: cl.exe not found in PATH after initialization.
    exit /b 1
)

echo [3/6] Locating vcpkg and optional ccache...
set "VKD="
if defined VCPKG_ROOT (
    if exist "%VCPKG_ROOT%\.vcpkg-root" set "VKD=%VCPKG_ROOT%"
)
if not defined VKD (
    for %%p in ("c:\vcpkg" "c:\src\vcpkg" "%USERPROFILE%\vcpkg") do (
        if exist "%%~p\.vcpkg-root" set "VKD=%%~p"
    )
)
if not defined VKD (
    echo ERROR: vcpkg not found. Set VCPKG_ROOT environment variable.
    exit /b 1
)
echo OK - vcpkg found at: %VKD%

set "CCACHE_EXE="
if exist "%USERPROFILE%\.local\bin\ccache.exe" set "CCACHE_EXE=%USERPROFILE%\.local\bin\ccache.exe"
if not defined CCACHE_EXE (
    for /f "delims=" %%c in ('where ccache 2^>nul') do (
        if not defined CCACHE_EXE set "CCACHE_EXE=%%c"
    )
)
set "CMAKE_CACHE_ARGS="
if defined CCACHE_EXE (
    set "CCACHE_FWD=!CCACHE_EXE:\=/!"
    if not defined CCACHE_DIR set "CCACHE_DIR=%LOCALAPPDATA%\tme-cache\ccache"
    for %%D in ("%PROJECT_ROOT%\..") do set "CCACHE_BASEDIR=%%~fD"
    set "CCACHE_NOHASHDIR=1"
    set "CCACHE_SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime"
    set "CCACHE_COMPILERCHECK=content"
    set "CMAKE_CACHE_ARGS=-DCMAKE_CXX_COMPILER_LAUNCHER="!CCACHE_FWD!" -DCMAKE_C_COMPILER_LAUNCHER="!CCACHE_FWD!" -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded"
    echo OK - ccache found at: !CCACHE_EXE!
) else (
    echo NOTE - ccache not found; building uncached.
)

set "IMGUI_SEED_ARG="
if defined FETCHCONTENT_SOURCE_DIR_IMGUI (
    if exist "%FETCHCONTENT_SOURCE_DIR_IMGUI%\imgui.h" (
        set "IMGUI_FWD=!FETCHCONTENT_SOURCE_DIR_IMGUI:\=/!"
        set "IMGUI_SEED_ARG=-DFETCHCONTENT_SOURCE_DIR_IMGUI="!IMGUI_FWD!""
    )
) else if exist "%LOCALAPPDATA%\tme-cache\imgui-src\imgui.h" (
    set "IMGUI_SEED=%LOCALAPPDATA%\tme-cache\imgui-src"
    set "IMGUI_FWD=!IMGUI_SEED:\=/!"
    set "IMGUI_SEED_ARG=-DFETCHCONTENT_SOURCE_DIR_IMGUI="!IMGUI_FWD!""
)

echo [4/6] Configuring CMake (Ninja)...
if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%"

REM Check for stale compiler in cache
if exist "%BUILD_DIR%\CMakeCache.txt" (
    for /f "tokens=2 delims==" %%i in ('findstr /C:"CMAKE_CXX_COMPILER:FILEPATH=" "%BUILD_DIR%\CMakeCache.txt"') do (
        set "CACHED_CL=%%i"
        set "CACHED_CL=!CACHED_CL:/=\!"
        if not exist "!CACHED_CL!" (
            echo WARNING: Cached compiler not found: !CACHED_CL!
            echo Cleaning stale CMake cache...
            del /q "%BUILD_DIR%\CMakeCache.txt"
        )
    )
)

set "CCACHE_DISABLE=1"
cmake -G Ninja ^
      -S "%SOURCE_DIR%" ^
      -B "%BUILD_DIR%" ^
      -DCMAKE_BUILD_TYPE=Release ^
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON ^
      -DCMAKE_TOOLCHAIN_FILE="%VKD%\scripts\buildsystems\vcpkg.cmake" ^
      -DVCPKG_TARGET_TRIPLET=x64-windows ^
      %CMAKE_CACHE_ARGS% ^
      %IMGUI_SEED_ARG% ^
      >> "%LOG_FILE%" 2>&1
set "CFG_ERR=!ERRORLEVEL!"
set "CCACHE_DISABLE="

if !CFG_ERR! neq 0 (
    echo ERROR: CMake configuration failed.
    echo See %LOG_FILE% for details.
    echo --- Last 30 lines of log: ---
    powershell -NoProfile -Command "Get-Content -LiteralPath $env:LOG_FILE | Select-Object -Last 30"
    exit /b 1
)
echo OK - Configuration complete.

echo [5/6] Building TibiaMapEditor...
if defined CCACHE_EXE (
    set "CCACHE_MSVC_DEP_PREFIX="
    set "CCACHE_DEPEND="
    if exist "%BUILD_DIR%\CMakeFiles\rules.ninja" (
        for /f "usebackq delims=" %%p in (`powershell -NoProfile -Command "$p = Get-Content -LiteralPath '%BUILD_DIR%\CMakeFiles\rules.ninja' -TotalCount 40 | ForEach-Object { if ($_ -match '^\s*msvc_deps_prefix\s*=\s*(.+?)\s*$') { $Matches[1].Trim() } } | Select-Object -First 1; if ($p) { Write-Output $p }"`) do (
            set "CCACHE_MSVC_DEP_PREFIX=%%p"
            set "CCACHE_DEPEND=1"
        )
    )
)
tasklist /FI "IMAGENAME eq TibiaMapEditor.exe" 2>nul | find /I "TibiaMapEditor.exe" >nul
if !ERRORLEVEL! equ 0 (
    echo ERROR: TibiaMapEditor.exe is currently running. Close it before running build_ninja.bat,
    echo        or use .\tools\build.ps1 -AllTests -Test to build/test without relinking the exe.
    exit /b 1
)
cmake --build "%BUILD_DIR%" --parallel >> "%LOG_FILE%" 2>&1
if !ERRORLEVEL! neq 0 (
    echo.
    echo ========================================================
    echo   BUILD FAILED
    echo ========================================================
    echo.
    echo See %LOG_FILE% for full build output.
    echo --- Last 40 lines of log: ---
    powershell -NoProfile -Command "Get-Content -LiteralPath $env:LOG_FILE | Select-Object -Last 40"
    exit /b 1
)
echo OK - Build complete.

echo [6/6] Updating compile_commands.json...
if exist "%BUILD_DIR%\compile_commands.json" (
    copy /Y "%BUILD_DIR%\compile_commands.json" "%PROJECT_ROOT%\compile_commands.json" >nul
    echo OK - compile_commands.json copied to root.
) else (
    echo WARNING: compile_commands.json not found.
)

echo.
echo ========================================================
echo   BUILD SUCCESSFUL
echo ========================================================
echo.
echo   Project:   %SOURCE_DIR%
echo   Output:    %BUILD_DIR%\TibiaMapEditor.exe
echo   Linter:    %PROJECT_ROOT%\compile_commands.json
echo   Log:       %LOG_FILE%
echo.

endlocal
exit /b 0
