<#
.SYNOPSIS
    Fast MSVC-aware incremental build & CTest wrapper for Tibia Map Editor.
.EXAMPLE
    .\tools\build.ps1 TibiaMapEditorCore
    .\tools\build.ps1 BrushSmoke -Test
    .\tools\build.ps1 -AllTests -Headless -Test
    .\tools\build.ps1 -App
#>
param(
    [Parameter(Position = 0, ValueFromRemainingArguments = $true)]
    [string[]]$Targets = @(),
    [switch]$Core,
    [switch]$App,
    [switch]$AllTests,
    [switch]$Test,
    [string]$TestFilter = "",
    [switch]$Headless,
    [switch]$Configure,
    [string]$BuildDir = "build-ninja",
    [int]$Jobs = 0,
    [switch]$ASan
)

$ErrorActionPreference = "Stop"
if ($ASan -and -not $PSBoundParameters.ContainsKey("BuildDir")) {
    $BuildDir = "ImguiMapEditor/out/build/x64-ASan"
}
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if ([System.IO.Path]::IsPathRooted($BuildDir)) {
    $BuildPath = [System.IO.Path]::GetFullPath($BuildDir)
} else {
    $BuildPath = [System.IO.Path]::GetFullPath((Join-Path $RepoRoot $BuildDir))
}

if (-not (Test-Path (Join-Path $BuildPath "build.ninja")) -or $Configure) {
    Write-Host "Bootstrapping build directory via tools/bootstrap_worktree.ps1..."
    $bootParams = @{
        BuildDir      = $BuildPath
        ConfigureOnly = $true
    }
    if ($Jobs -gt 0) { $bootParams["MaxParallelJobs"] = $Jobs }
    if ($ASan) { $bootParams["ASan"] = $true }
    & (Join-Path $PSScriptRoot "bootstrap_worktree.ps1") @bootParams
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

$localBin = Join-Path $env:USERPROFILE ".local\bin"
if ((Test-Path $localBin) -and (($env:PATH -split ';') -notcontains $localBin)) {
    $env:PATH = "$localBin;$env:PATH"
}
if ($env:TME_NO_CCACHE -eq "1") {
    $env:CCACHE_DISABLE = "1"
} elseif ($env:CCACHE_DISABLE -ne "1") {
    if (-not $env:CCACHE_DIR) {
        $sharedCache = if ($env:TME_SHARED_CACHE) { $env:TME_SHARED_CACHE } else { Join-Path $env:LOCALAPPDATA "tme-cache" }
        $env:CCACHE_DIR = Join-Path $sharedCache "ccache"
    }
    $env:CCACHE_BASEDIR = $RepoRoot
    $env:CCACHE_NOHASHDIR = "1"
    $env:CCACHE_COMPRESS = "1"
    $env:CCACHE_SLOPPINESS = "pch_defines,time_macros,include_file_mtime,include_file_ctime"
    $env:CCACHE_COMPILERCHECK = "content"
    if (-not $env:CCACHE_MAXSIZE) { $env:CCACHE_MAXSIZE = "10G" }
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

$targetList = [System.Collections.Generic.List[string]]::new()
$addUnique = {
    param([string]$name)
    if (-not $name) { return }
    foreach ($existing in $targetList) {
        if ($existing -ieq $name) { return }
    }
    $targetList.Add($name)
}

if ($Core) { & $addUnique "TibiaMapEditorCore" }
if ($App) { & $addUnique "TibiaMapEditor" }
if ($AllTests) {
    $ninjaTargets = & ninja -C $BuildPath -t targets all 2>$null
    $runnerCandidates = if ($Headless) {
        @("TmeEngineTestsRunner", "TmeCoreTestsRunner")
    } else {
        @("TmeEngineTestsRunner", "TmeEngineGpuTestsRunner", "TmeCoreTestsRunner", "TmeCoreGpuTestsRunner")
    }
    $matchedRunners = @($runnerCandidates | Where-Object {
        $runner = $_
        $ninjaTargets | Where-Object { $_ -match "^$([regex]::Escape($runner))(\.exe)?:" }
    })
    if ($matchedRunners.Count -gt 0) {
        foreach ($r in $matchedRunners) { & $addUnique $r }
    } else {
        $showArgs = @("--test-dir", $BuildPath, "--show-only=json-v1")
        if ($Headless) { $showArgs += @("-LE", "gpu") }
        $testsJson = & ctest @showArgs | ConvertFrom-Json
        foreach ($t in $testsJson.tests) {
            & $addUnique $t.name
        }
    }
}
foreach ($t in $Targets) {
    & $addUnique $t
}
if ($targetList.Count -eq 0) {
    & $addUnique "TibiaMapEditor"
}

$buildsApp = @($targetList | Where-Object { $_ -ieq "TibiaMapEditor" }).Count -gt 0
if ($buildsApp) {
    $running = Get-Process -Name "TibiaMapEditor" -ErrorAction SilentlyContinue
    if ($running) {
        Write-Warning "TibiaMapEditor.exe is currently running (PID $($running.Id -join ', ')). Close it first or pass -Core / test targets to avoid LNK1104."
        exit 1
    }
}

$effectiveJobs = if ($Jobs -gt 0) {
    $Jobs
} elseif ($env:TME_BUILD_JOBS -and ($env:TME_BUILD_JOBS -as [int]) -gt 0) {
    [int]$env:TME_BUILD_JOBS
} else {
    0
}
$parallelArg = if ($effectiveJobs -gt 0) { "--parallel $effectiveJobs" } else { "--parallel" }

$targetArgs = ($targetList | ForEach-Object { $_ }) -join " "
Write-Host "Building: $targetArgs ($parallelArg)"
$tmpCmd = Join-Path ([System.IO.Path]::GetTempPath()) ("tme_build_" + [guid]::NewGuid().ToString("N") + ".cmd")
$buildExit = 1
try {
    $cmdBody = "@echo off`r`nchcp 65001 >nul`r`ncall `"$vcvars`" x64 >nul || exit /b %ERRORLEVEL%`r`ncmake --build `"$BuildPath`" --target $targetArgs $parallelArg`r`n"
    [System.IO.File]::WriteAllText($tmpCmd, $cmdBody, [System.Text.UTF8Encoding]::new($false))
    & cmd.exe /d /c $tmpCmd
    $buildExit = $LASTEXITCODE
} finally {
    Remove-Item -LiteralPath $tmpCmd -Force -ErrorAction SilentlyContinue
}
if ($buildExit -ne 0) { exit $buildExit }

$ccSrc = Join-Path $BuildPath "compile_commands.json"
$ccDst = Join-Path $RepoRoot "compile_commands.json"
if ((Test-Path $ccSrc) -and ((-not $ASan) -or (-not (Test-Path $ccDst)))) {
    $needsCopy = (-not (Test-Path $ccDst)) -or ((Get-Item $ccSrc).LastWriteTimeUtc -gt (Get-Item $ccDst).LastWriteTimeUtc)
    if ($needsCopy) {
        Copy-Item -Path $ccSrc -Destination $ccDst -Force
    }
}

$verifyPath = Join-Path $BuildPath ".tme_last_verify.json"
$existingVerify = @{}
if (Test-Path $verifyPath) {
    try {
        $parsed = Get-Content $verifyPath -Raw -Encoding UTF8 | ConvertFrom-Json
        foreach ($prop in $parsed.PSObject.Properties) {
            $existingVerify[$prop.Name] = $prop.Value
        }
    } catch {}
}
$gitHead = (& git -C $RepoRoot rev-parse HEAD 2>$null)
if ($LASTEXITCODE -ne 0) { $gitHead = "" } else { $gitHead = $gitHead.Trim() }
$nowIso = [DateTime]::UtcNow.ToString("o")

$existingVerify["gitHead"] = $gitHead
$existingVerify["lastBuildTimestamp"] = $nowIso
$existingVerify["lastBuildExitCode"] = $buildExit
$existingVerify["lastBuildTargets"] = @($targetList)
$existingVerify["buildDir"] = $BuildPath

$ctestExit = 0
if ($Test) {
    $ctestArgs = @("--test-dir", $BuildPath, "--output-on-failure")
    if ($Headless) { $ctestArgs += @("-LE", "gpu") }
    $nonTests = @("TibiaMapEditorCore", "TibiaMapEditor", "TmeEngineTestsRunner", "TmeEngineGpuTestsRunner", "TmeCoreTestsRunner", "TmeCoreGpuTestsRunner")
    $onlyTests = @($targetList | Where-Object { $nonTests -notcontains $_ })
    if ($TestFilter) {
        $ctestArgs += @("-R", $TestFilter)
    } elseif (-not $AllTests -and $onlyTests.Count -gt 0) {
        $regex = "^(" + (($onlyTests | ForEach-Object { [regex]::Escape($_) }) -join "|") + ")$"
        $ctestArgs += @("-R", $regex)
    }
    Write-Host "Running: ctest $($ctestArgs -join ' ')"
    & ctest @ctestArgs
    $ctestExit = $LASTEXITCODE
    $existingVerify["lastTestTimestamp"] = [DateTime]::UtcNow.ToString("o")
    $existingVerify["lastTestExitCode"] = $ctestExit
    $existingVerify["lastTestHeadless"] = [bool]$Headless
    $existingVerify["lastTestFilter"] = $TestFilter
    $existingVerify["testsPassed"] = if ($ctestExit -eq 0) { @($onlyTests) } else { @() }
    $existingVerify["allTests"] = [bool]$AllTests
}

$verifyJson = ($existingVerify | ConvertTo-Json -Depth 4)
[System.IO.File]::WriteAllText($verifyPath, $verifyJson + "`n", [System.Text.UTF8Encoding]::new($false))
exit $ctestExit
