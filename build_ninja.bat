@echo off
setlocal enabledelayedexpansion

REM ============================================================
REM  Tibia Map Editor Ninja Build Script
REM  Default: Fast dev x64 Release (app-only, IPO=OFF, shared
REM           cross-worktree vcpkg/ImGui cache, ccache, lld-link)
REM  --full : Full build (all tests + benchmarks, IPO=ON, no ccache)
REM  All detailed output is logged to build_ninja.log
REM ============================================================

set "FULL_BUILD=0"
for %%a in (%*) do (
    if /I "%%~a"=="--full" set "FULL_BUILD=1"
)

set "SCRIPT_DIR=%~dp0"
set "PROJECT_ROOT=%SCRIPT_DIR:~0,-1%"
set "SOURCE_DIR=%PROJECT_ROOT%\ImguiMapEditor"
set "BUILD_DIR=%PROJECT_ROOT%\build-ninja"
set "LOG_FILE=%PROJECT_ROOT%\build_ninja.log"

REM Start fresh log
echo ============================================================ > "%LOG_FILE%"
echo   Tibia Map Editor - Build Log                           >> "%LOG_FILE%"
echo   Started: %DATE% %TIME%  (FULL_BUILD=%FULL_BUILD%)      >> "%LOG_FILE%"
echo ============================================================ >> "%LOG_FILE%"
echo. >> "%LOG_FILE%"

echo.
echo ========================================================
if "!FULL_BUILD!"=="1" (
    echo   Tibia Map Editor Ninja Build (x64 Release FULL + IPO)
) else (
    echo   Tibia Map Editor Ninja Build (x64 Release Fast Dev)
)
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

echo [3/6] Locating vcpkg and shared cross-worktree cache...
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

if not defined TME_SHARED_CACHE (
    set "TME_SHARED_CACHE=%LOCALAPPDATA%\tme-cache"
)
if not exist "%TME_SHARED_CACHE%" mkdir "%TME_SHARED_CACHE%"

set "VCPKG_HASH="
for /f "usebackq tokens=*" %%h in (`powershell -NoProfile -Command "(Get-FileHash -Algorithm SHA256 (Join-Path $env:SOURCE_DIR 'vcpkg.json')).Hash.Substring(0,12).ToLowerInvariant()"`) do (
    set "VCPKG_HASH=%%h"
)
if "!VCPKG_HASH!"=="" (
    echo ERROR: Failed to hash vcpkg.json.
    exit /b 1
)

set "SHARED_VCPKG=%TME_SHARED_CACHE%\vcpkg_installed\!VCPKG_HASH!"
set "SHARED_VCPKG_READY=%SHARED_VCPKG%\.tme-vcpkg-ready"
set "SHARED_VCPKG_LOCK=%SHARED_VCPKG%.lock"
set "SHARED_VCPKG_LOCK_HELD=0"
set "SHARED_VCPKG_FLAG="
if exist "!SHARED_VCPKG_READY!" (
    set "SHARED_VCPKG_FLAG=-DVCPKG_MANIFEST_INSTALL=OFF"
    echo OK - Reusing shared vcpkg_installed: !SHARED_VCPKG!
) else (
    set "SHARED_VCPKG_FLAG=-DVCPKG_MANIFEST_INSTALL=ON"
    echo INFO - First populate of shared vcpkg_installed: !SHARED_VCPKG!
)

set "SHARED_IMGUI=%TME_SHARED_CACHE%\imgui-src"
if defined FETCHCONTENT_SOURCE_DIR_IMGUI (
    if exist "%FETCHCONTENT_SOURCE_DIR_IMGUI%\imgui.h" (
        set "SHARED_IMGUI=%FETCHCONTENT_SOURCE_DIR_IMGUI%"
    )
)
if not exist "%SHARED_IMGUI%\imgui.h" (
    set "IMGUI_TMP=%TME_SHARED_CACHE%\imgui-src.tmp.%RANDOM%%RANDOM%"
    set "IMGUI_SEED="
    if defined TME_IMGUI_SEED_DIR (
        if exist "%TME_IMGUI_SEED_DIR%\imgui.h" set "IMGUI_SEED=%TME_IMGUI_SEED_DIR%"
    )
    if defined IMGUI_SEED (
        echo INFO - Seeding shared ImGui from !IMGUI_SEED!...
        robocopy "!IMGUI_SEED!" "!IMGUI_TMP!" /E /NFL /NDL /NJH /NJS /NP >> "%LOG_FILE%" 2>&1
        if !ERRORLEVEL! geq 8 (
            if exist "!IMGUI_TMP!" rmdir /S /Q "!IMGUI_TMP!"
            echo ERROR: Failed to copy ImGui seed directory.
            exit /b 1
        )
    ) else (
        echo INFO - Cloning shared ImGui v1.93.1-docking...
        git clone --branch v1.93.1-docking --depth 1 https://github.com/ocornut/imgui.git "!IMGUI_TMP!" >> "%LOG_FILE%" 2>&1
        if !ERRORLEVEL! neq 0 (
            if exist "!IMGUI_TMP!" rmdir /S /Q "!IMGUI_TMP!"
            echo ERROR: Failed to clone ImGui v1.93.1-docking.
            exit /b 1
        )
    )
    if not exist "%SHARED_IMGUI%\imgui.h" (
        move "!IMGUI_TMP!" "%SHARED_IMGUI%" >nul 2>&1
        if !ERRORLEVEL! neq 0 (
            if exist "!IMGUI_TMP!" rmdir /S /Q "!IMGUI_TMP!"
        )
    ) else (
        if exist "!IMGUI_TMP!" rmdir /S /Q "!IMGUI_TMP!"
    )
)
echo OK - Shared ImGui: %SHARED_IMGUI%

set "CMAKE_CACHE_ARGS="
if "!FULL_BUILD!"=="1" (
    set "CMAKE_CACHE_ARGS=-DCMAKE_CXX_COMPILER_LAUNCHER= -DCMAKE_C_COMPILER_LAUNCHER="
) else if not "%TME_NO_CCACHE%"=="1" (
    set "CCACHE_EXE="
    if exist "%USERPROFILE%\.local\bin\ccache.exe" set "CCACHE_EXE=%USERPROFILE%\.local\bin\ccache.exe"
    if not defined CCACHE_EXE (
        for /f "usebackq tokens=*" %%c in (`where ccache.exe 2^>nul`) do (
            if not defined CCACHE_EXE set "CCACHE_EXE=%%c"
        )
    )
    if defined CCACHE_EXE (
        set "CCACHE_FWD=!CCACHE_EXE:\=/!"
        if not defined CCACHE_DIR set "CCACHE_DIR=%TME_SHARED_CACHE%\ccache"
        if not exist "!CCACHE_DIR!" mkdir "!CCACHE_DIR!"
        set "CCACHE_BASEDIR=%PROJECT_ROOT%"
        set "CCACHE_NOHASHDIR=1"
        set "CCACHE_COMPRESS=1"
        set "CCACHE_SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime"
        set "CCACHE_COMPILERCHECK=content"
        if not defined CCACHE_MAXSIZE set "CCACHE_MAXSIZE=10G"
        set "CMAKE_CACHE_ARGS=-DCMAKE_CXX_COMPILER_LAUNCHER="!CCACHE_FWD!" -DCMAKE_C_COMPILER_LAUNCHER="!CCACHE_FWD!" -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded"
        echo OK - Using ccache: !CCACHE_EXE! [CCACHE_DIR=!CCACHE_DIR!]
    ) else (
        echo NOTE - ccache not found; building uncached.
    )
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

if "!FULL_BUILD!"=="1" (
    set "TME_MODE_FLAGS=-DTME_EXCLUDE_TESTS_FROM_ALL=OFF -DTME_ENABLE_IPO=ON -DTME_BUILD_BENCHMARKS=ON"
) else (
    set "TME_MODE_FLAGS=-DTME_EXCLUDE_TESTS_FROM_ALL=ON -DTME_ENABLE_IPO=OFF -DTME_BUILD_BENCHMARKS=OFF"
)

set "SHARED_VCPKG_CMAKE=!SHARED_VCPKG:\=/!"
set "SHARED_IMGUI_CMAKE=!SHARED_IMGUI:\=/!"

if exist "!SHARED_VCPKG_READY!" (
    set "SHARED_VCPKG_FLAG=-DVCPKG_MANIFEST_INSTALL=OFF"
    goto vcpkg_lock_done
)
if not exist "%TME_SHARED_CACHE%\vcpkg_installed" mkdir "%TME_SHARED_CACHE%\vcpkg_installed"
:wait_vcpkg_lock
mkdir "!SHARED_VCPKG_LOCK!" >nul 2>&1
if !ERRORLEVEL! equ 0 goto vcpkg_lock_acquired
if exist "!SHARED_VCPKG_READY!" (
    set "SHARED_VCPKG_FLAG=-DVCPKG_MANIFEST_INSTALL=OFF"
    goto vcpkg_lock_done
)
echo INFO - Waiting for another worktree populating !SHARED_VCPKG!...
powershell -NoProfile -Command "Start-Sleep -Seconds 2"
goto wait_vcpkg_lock
:vcpkg_lock_acquired
set "SHARED_VCPKG_LOCK_HELD=1"
if exist "!SHARED_VCPKG_READY!" (
    set "SHARED_VCPKG_FLAG=-DVCPKG_MANIFEST_INSTALL=OFF"
    rmdir "!SHARED_VCPKG_LOCK!" >nul 2>&1
    set "SHARED_VCPKG_LOCK_HELD=0"
)
:vcpkg_lock_done

set "CCACHE_DISABLE=1"
cmake -G Ninja ^
      -S "%SOURCE_DIR%" ^
      -B "%BUILD_DIR%" ^
      -DCMAKE_BUILD_TYPE=Release ^
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON ^
      -DCMAKE_TOOLCHAIN_FILE="%VKD%\scripts\buildsystems\vcpkg.cmake" ^
      -DVCPKG_TARGET_TRIPLET=x64-windows ^
      -DVCPKG_INSTALLED_DIR="!SHARED_VCPKG_CMAKE!" ^
      !SHARED_VCPKG_FLAG! ^
      -DFETCHCONTENT_SOURCE_DIR_IMGUI="!SHARED_IMGUI_CMAKE!" ^
      !TME_MODE_FLAGS! ^
      !CMAKE_CACHE_ARGS! ^
      >> "%LOG_FILE%" 2>&1
set "CFG_ERR=!ERRORLEVEL!"
set "CCACHE_DISABLE="

if !CFG_ERR! neq 0 (
    if "!SHARED_VCPKG_LOCK_HELD!"=="1" rmdir "!SHARED_VCPKG_LOCK!" >nul 2>&1
    echo ERROR: CMake configuration failed.
    echo See %LOG_FILE% for details.
    echo --- Last 30 lines of log: ---
    powershell -NoProfile -Command "Get-Content -LiteralPath $env:LOG_FILE | Select-Object -Last 30"
    exit /b 1
)
if "!SHARED_VCPKG_LOCK_HELD!"=="1" (
    if not exist "!SHARED_VCPKG_READY!" (
        if exist "!SHARED_VCPKG!\x64-windows" (
            type nul > "!SHARED_VCPKG_READY!"
        )
    )
    rmdir "!SHARED_VCPKG_LOCK!" >nul 2>&1
    set "SHARED_VCPKG_LOCK_HELD=0"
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
