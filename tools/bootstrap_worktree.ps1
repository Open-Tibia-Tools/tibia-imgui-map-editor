<#
.SYNOPSIS
    Fast worktree-aware CMake/Ninja bootstrap with shared vcpkg cache, ccache, and ImGui seed.
.EXAMPLE
    .\tools\bootstrap_worktree.ps1 -BuildCore -MaxParallelJobs 4
    .\tools\bootstrap_worktree.ps1 -ConfigureOnly
    .\tools\bootstrap_worktree.ps1 -Clean -BuildCore
#>
param(
    [string]$BuildDir = "build-ninja",
    [string]$BuildType = "Release",
    [switch]$BuildCore,
    [int]$MaxParallelJobs = 4,
    [switch]$ConfigureOnly,
    [switch]$Clean,
    [switch]$ASan
)

$ErrorActionPreference = "Stop"
if ($ASan) {
    if (-not $PSBoundParameters.ContainsKey("BuildDir")) {
        $BuildDir = "ImguiMapEditor/out/build/x64-ASan"
    }
    if (-not $PSBoundParameters.ContainsKey("BuildType")) {
        $BuildType = "RelWithDebInfo"
    }
}
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if ([System.IO.Path]::IsPathRooted($BuildDir)) {
    $BuildPath = [System.IO.Path]::GetFullPath($BuildDir)
} else {
    $BuildPath = [System.IO.Path]::GetFullPath((Join-Path $RepoRoot $BuildDir))
}

if ($Clean -and (Test-Path $BuildPath)) {
    $driveRoot = [System.IO.Path]::GetPathRoot($BuildPath)
    if ($BuildPath.TrimEnd('\') -ieq $RepoRoot.TrimEnd('\') -or $BuildPath.TrimEnd('\') -ieq $driveRoot.TrimEnd('\')) {
        throw "Refusing to clean unsafe BuildPath: $BuildPath"
    }
    Write-Host "Cleaning build directory: $BuildPath"
    Remove-Item -Recurse -Force $BuildPath
}

# Resolve main repo root via git-common-dir (works for linked worktrees and main checkouts)
$MainRepoRoot = $RepoRoot
$commonDir = (& git -C $RepoRoot rev-parse --git-common-dir 2>$null)
if ($LASTEXITCODE -eq 0 -and $commonDir) {
    $commonPath = $commonDir.Trim()
    if (-not [System.IO.Path]::IsPathRooted($commonPath)) {
        $commonPath = [System.IO.Path]::GetFullPath((Join-Path $RepoRoot $commonPath))
    } else {
        $commonPath = [System.IO.Path]::GetFullPath($commonPath)
    }
    if ((Split-Path $commonPath -Leaf) -ieq ".git") {
        $MainRepoRoot = Split-Path $commonPath -Parent
    }
}

# Ensure core.hooksPath is configured when running on a fresh clone
$currentHooksPath = (& git -C $RepoRoot config --local core.hooksPath 2>$null)
if ($currentHooksPath -ne ".githooks") {
    Write-Host "Note: local git core.hooksPath is '$currentHooksPath'. Run: git config core.hooksPath .githooks"
}

# 3-step RME_REF_DIR resolver
$resolvedRme = $null
if ($env:RME_REF_DIR -and (Test-Path $env:RME_REF_DIR)) {
    $resolvedRme = (Resolve-Path $env:RME_REF_DIR).Path
} else {
    $relRme = Join-Path $RepoRoot "..\remeres-map-editor-redux"
    $mainSibRme = Join-Path $MainRepoRoot "..\remeres-map-editor-redux"
    if (Test-Path $relRme) {
        $resolvedRme = (Resolve-Path $relRme).Path
    } elseif (Test-Path $mainSibRme) {
        $resolvedRme = (Resolve-Path $mainSibRme).Path
    }
}
if ($resolvedRme) {
    $env:RME_REF_DIR = $resolvedRme
    Write-Host "RME_REF_DIR: $resolvedRme"
} else {
    Write-Host "RME_REF_DIR: <not found>"
}

# Locate vcpkg
$VcpkgRoot = $null
if ($env:VCPKG_ROOT -and (Test-Path (Join-Path $env:VCPKG_ROOT ".vcpkg-root"))) {
    $VcpkgRoot = $env:VCPKG_ROOT
} else {
    foreach ($cand in @("C:\vcpkg", "C:\src\vcpkg", "$env:USERPROFILE\vcpkg", "$env:USERPROFILE\source\repos\vcpkg")) {
        if ($cand -and (Test-Path (Join-Path $cand ".vcpkg-root"))) {
            $VcpkgRoot = $cand
            break
        }
    }
}
if (-not $VcpkgRoot) {
    throw "vcpkg not found. Set VCPKG_ROOT or install vcpkg at C:\vcpkg."
}

# Shared vcpkg binary cache & ccache storage
if (-not $env:VCPKG_DEFAULT_BINARY_CACHE) {
    $env:VCPKG_DEFAULT_BINARY_CACHE = Join-Path $env:LOCALAPPDATA "vcpkg\archives"
}
New-Item -ItemType Directory -Force -Path $env:VCPKG_DEFAULT_BINARY_CACHE | Out-Null

if (-not $env:CCACHE_DIR) {
    $env:CCACHE_DIR = Join-Path $env:LOCALAPPDATA "tme-cache\ccache"
}
New-Item -ItemType Directory -Force -Path $env:CCACHE_DIR | Out-Null

$localBin = Join-Path $env:USERPROFILE ".local\bin"
if ((Test-Path $localBin) -and (($env:PATH -split ';') -notcontains $localBin)) {
    $env:PATH = "$localBin;$env:PATH"
}

$ccacheCmd = Get-Command ccache -ErrorAction SilentlyContinue
$ccachePath = if ($ccacheCmd) { $ccacheCmd.Source } else { $null }
if ($ccachePath) {
    $env:CCACHE_BASEDIR = $RepoRoot
    $env:CCACHE_NOHASHDIR = "1"
    $env:CCACHE_COMPRESS = "1"
    $env:CCACHE_SLOPPINESS = "pch_defines,time_macros,include_file_mtime,include_file_ctime"
    $env:CCACHE_COMPILERCHECK = "content"
    if (-not $env:CCACHE_MAXSIZE) { $env:CCACHE_MAXSIZE = "10G" }
    Write-Host "ccache: $ccachePath (CCACHE_DIR=$env:CCACHE_DIR, CCACHE_BASEDIR=$env:CCACHE_BASEDIR)"
} else {
    Write-Warning "ccache not found on PATH; builds will run uncached."
}

# Shared read-only ImGui seed (avoids redundant GitHub clones in linked worktrees)
$imguiSeed = $null
if ($env:FETCHCONTENT_SOURCE_DIR_IMGUI -and (Test-Path $env:FETCHCONTENT_SOURCE_DIR_IMGUI)) {
    $imguiSeed = (Resolve-Path $env:FETCHCONTENT_SOURCE_DIR_IMGUI).Path
} else {
    $sharedImGui = Join-Path $env:LOCALAPPDATA "tme-cache\imgui-src"
    $mainImGui = Join-Path $MainRepoRoot "build-ninja\_deps\imgui-src"
    if (Test-Path (Join-Path $sharedImGui "imgui.h")) {
        $imguiSeed = $sharedImGui
    } elseif (Test-Path (Join-Path $mainImGui "imgui.h")) {
        Write-Host "Seeding shared ImGui cache at $sharedImGui from $mainImGui..."
        New-Item -ItemType Directory -Force -Path $sharedImGui | Out-Null
        Copy-Item -Path (Join-Path $mainImGui "*") -Destination $sharedImGui -Recurse -Force
        $imguiSeed = $sharedImGui
    }
}
if ($imguiSeed) {
    Write-Host "ImGui seed: $imguiSeed"
}

# Toolchain discovery
$ninjaCmd = Get-Command ninja -ErrorAction SilentlyContinue
if (-not $ninjaCmd) {
    throw "ninja not found on PATH."
}
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found at $vswhere"
}
$vsPath = (& $vswhere -latest -products * -property installationPath | Select-Object -First 1)
if (-not $vsPath) {
    $vsPath = (& $vswhere -all -prerelease -latest -products * -property installationPath | Select-Object -First 1)
}
if (-not $vsPath) {
    throw "Visual Studio installation not found."
}
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvarsall.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvarsall.bat not found at $vcvars"
}

New-Item -ItemType Directory -Force -Path $BuildPath | Out-Null

$SourceDir = Join-Path $RepoRoot "ImguiMapEditor"
$Toolchain = (Join-Path $VcpkgRoot "scripts\buildsystems\vcpkg.cmake") -replace '\\', '/'
$excludeTests = if ($ASan) { "OFF" } else { "ON" }
$cmakeArgs = @(
    "-G", "Ninja",
    "-S", "`"$SourceDir`"",
    "-B", "`"$BuildPath`"",
    "-DCMAKE_BUILD_TYPE=$BuildType",
    "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
    "-DTME_EXCLUDE_TESTS_FROM_ALL=$excludeTests",
    "-DTME_ENABLE_IPO=OFF",
    "-DTME_BUILD_BENCHMARKS=OFF",
    "-DCMAKE_TOOLCHAIN_FILE=`"$Toolchain`"",
    "-DVCPKG_TARGET_TRIPLET=x64-windows"
)
$sharedCache = if ($env:TME_SHARED_CACHE) { $env:TME_SHARED_CACHE } else { Join-Path $env:LOCALAPPDATA "tme-cache" }
$vcpkgManifest = Join-Path $SourceDir "vcpkg.json"
$sharedVcpkgDir = $null
if (Test-Path $vcpkgManifest) {
    $vcpkgHash = (Get-FileHash -Algorithm SHA256 $vcpkgManifest).Hash.Substring(0, 12).ToLowerInvariant()
    $candVcpkg = Join-Path $sharedCache "vcpkg_installed\$vcpkgHash"
    if (Test-Path (Join-Path $candVcpkg ".tme-vcpkg-ready")) {
        $sharedVcpkgDir = $candVcpkg
    }
}
if ($sharedVcpkgDir) {
    $sharedVcpkgFwd = $sharedVcpkgDir -replace '\\', '/'
    $cmakeArgs += @(
        "-DVCPKG_INSTALLED_DIR=`"$sharedVcpkgFwd`"",
        "-DVCPKG_MANIFEST_INSTALL=OFF"
    )
    Write-Host "Reusing shared vcpkg_installed: $sharedVcpkgDir"
} else {
    $localVcpkgFwd = (Join-Path $BuildPath "vcpkg_installed") -replace '\\', '/'
    $cmakeArgs += @(
        "-DVCPKG_INSTALLED_DIR=`"$localVcpkgFwd`"",
        "-DVCPKG_MANIFEST_INSTALL=ON"
    )
}
if ($ASan) {
    $cmakeArgs += @(
        "-DTME_ENABLE_ASAN=ON",
        "-DTME_USE_LLD=OFF",
        "-DTME_BUILD_GPU_TESTS=OFF"
    )
    if (-not $ccachePath) {
        $cmakeArgs += "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded"
    }
}
if ($ccachePath) {
    $ccacheFwd = $ccachePath -replace '\\', '/'
    $cmakeArgs += @(
        "-DCMAKE_CXX_COMPILER_LAUNCHER=`"$ccacheFwd`"",
        "-DCMAKE_C_COMPILER_LAUNCHER=`"$ccacheFwd`"",
        "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded"
    )
}
if ($imguiSeed) {
    $imguiFwd = $imguiSeed -replace '\\', '/'
    $cmakeArgs += "-DFETCHCONTENT_SOURCE_DIR_IMGUI=`"$imguiFwd`""
}

Write-Host "Configuring CMake in $BuildPath ($BuildType)..."
$prevDisable = $env:CCACHE_DISABLE
$env:CCACHE_DISABLE = "1"
try {
    $cfgCmd = "call `"$vcvars`" x64 >nul && cmake $($cmakeArgs -join ' ')"
    cmd /c $cfgCmd
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }
} finally {
    if ($null -eq $prevDisable) {
        Remove-Item Env:CCACHE_DISABLE -ErrorAction SilentlyContinue
    } else {
        $env:CCACHE_DISABLE = $prevDisable
    }
}

$ccJsonSrc = Join-Path $BuildPath "compile_commands.json"
$ccJsonDst = Join-Path $RepoRoot "compile_commands.json"
if ((Test-Path $ccJsonSrc) -and ((-not $ASan) -or (-not (Test-Path $ccJsonDst)))) {
    Copy-Item -Path $ccJsonSrc -Destination $ccJsonDst -Force
    Write-Host "Updated $ccJsonDst"
}

if ($BuildCore -and -not $ConfigureOnly) {
    if ($ccachePath) {
        $rulesNinja = Join-Path $BuildPath "CMakeFiles\rules.ninja"
        $msvcDepPrefix = $null
        if (Test-Path $rulesNinja) {
            foreach ($line in Get-Content -LiteralPath $rulesNinja -TotalCount 40) {
                if ($line -match '^\s*msvc_deps_prefix\s*=\s*(.+?)\s*$') {
                    $msvcDepPrefix = $Matches[1].Trim()
                    break
                }
            }
        }
        if ($msvcDepPrefix) {
            $env:CCACHE_MSVC_DEP_PREFIX = $msvcDepPrefix
            $env:CCACHE_DEPEND = "1"
        } else {
            Remove-Item Env:CCACHE_MSVC_DEP_PREFIX -ErrorAction SilentlyContinue
            Remove-Item Env:CCACHE_DEPEND -ErrorAction SilentlyContinue
        }
    }
    $jobs = if ($env:TME_BUILD_JOBS -and ($env:TME_BUILD_JOBS -as [int]) -gt 0 -and -not $PSBoundParameters.ContainsKey("MaxParallelJobs")) {
        [int]$env:TME_BUILD_JOBS
    } else {
        [Math]::Max(1, $MaxParallelJobs)
    }
    Write-Host "Building TibiaMapEditorCore (--parallel $jobs)..."
    $bldCmd = "call `"$vcvars`" x64 >nul && cmake --build `"$BuildPath`" --target TibiaMapEditorCore --parallel $jobs"
    cmd /c $bldCmd
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }
    if ((Test-Path $ccJsonSrc) -and ((-not $ASan) -or (-not (Test-Path $ccJsonDst)))) {
        Copy-Item -Path $ccJsonSrc -Destination $ccJsonDst -Force
    }
    if ($ccachePath) {
        & $ccachePath --show-stats
    }
}

Write-Host "Bootstrap complete: $BuildPath"
exit 0
