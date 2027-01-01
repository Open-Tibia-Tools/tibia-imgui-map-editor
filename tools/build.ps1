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
    [switch]$Configure
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BuildDir = Join-Path $RepoRoot "build-ninja"

if (-not (Test-Path (Join-Path $BuildDir "build.ninja")) -or $Configure) {
    Write-Host "Running full configure/build via build_ninja.bat..."
    $buildBat = Join-Path $RepoRoot "build_ninja.bat"
    & $buildBat
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found at $vswhere"
}
$vsPath = & $vswhere -latest -products * -property installationPath
if (-not $vsPath) {
    throw "Visual Studio installation not found."
}
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvarsall.bat"

# Export shared ccache settings so cross-worktree cache hits remain warm on incremental builds.
if ($env:TME_NO_CCACHE -ne "1") {
    $ccacheCmd = Get-Command ccache.exe -ErrorAction SilentlyContinue
    $ccacheExe = if ($ccacheCmd) { $ccacheCmd.Source } elseif (Test-Path "$env:USERPROFILE\.local\bin\ccache.exe") { "$env:USERPROFILE\.local\bin\ccache.exe" } else { $null }
    if ($ccacheExe) {
        $env:CCACHE_BASEDIR = $RepoRoot
        $env:CCACHE_NOHASHDIR = "1"
        $env:CCACHE_COMPRESS = "1"
        $env:CCACHE_DEPEND = "1"
        $env:CCACHE_SLOPPINESS = "pch_defines,time_macros,include_file_mtime,include_file_ctime"
        $env:CCACHE_COMPILERCHECK = "content"
        if (-not $env:CCACHE_MAXSIZE) { $env:CCACHE_MAXSIZE = "10G" }
    }
}

$targetList = [System.Collections.Generic.List[string]]::new()
if ($Core) { $targetList.Add("TibiaMapEditorCore") }
if ($App) { $targetList.Add("TibiaMapEditor") }
if ($AllTests) {
    $ninjaTargets = & ninja -C $BuildDir -t targets all 2>$null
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
        foreach ($r in $matchedRunners) {
            if (-not $targetList.Contains($r)) { $targetList.Add($r) }
        }
    } else {
        $testsJson = & ctest --test-dir $BuildDir --show-only=json-v1 | ConvertFrom-Json
        foreach ($t in $testsJson.tests) {
            if ($Headless) {
                $labels = @($t.properties | Where-Object { $_.name -eq "LABELS" } | ForEach-Object { $_.value })
                if ($labels -contains "gpu") { continue }
            }
            $targetList.Add($t.name)
        }
    }
}
foreach ($t in $Targets) {
    if ($t -and -not $targetList.Contains($t)) {
        $targetList.Add($t)
    }
}
if ($targetList.Count -eq 0) {
    $targetList.Add("TibiaMapEditor")
}

if ($targetList.Contains("TibiaMapEditor")) {
    $running = Get-Process -Name "TibiaMapEditor" -ErrorAction SilentlyContinue
    if ($running) {
        Write-Warning "TibiaMapEditor.exe is currently running (PID $($running.Id -join ', ')). Close it first or pass -Core / test targets to avoid LNK1104."
        exit 1
    }
}

$targetArgs = ($targetList | ForEach-Object { $_ }) -join " "
Write-Host "Building: $targetArgs"
$tmpCmd = Join-Path ([System.IO.Path]::GetTempPath()) ("tme_build_" + [guid]::NewGuid().ToString("N") + ".cmd")
try {
    $cmdBody = "@echo off`r`ncall `"$vcvars`" x64 >nul || exit /b %ERRORLEVEL%`r`ncmake --build `"$BuildDir`" --target $targetArgs --parallel`r`n"
    [System.IO.File]::WriteAllText($tmpCmd, $cmdBody, [System.Text.Encoding]::ASCII)
    & cmd.exe /d /c $tmpCmd
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} finally {
    Remove-Item -LiteralPath $tmpCmd -Force -ErrorAction SilentlyContinue
}

if ($Test) {
    $ctestArgs = @("--test-dir", $BuildDir, "--output-on-failure")
    if ($Headless) { $ctestArgs += @("-LE", "gpu") }
    if ($TestFilter) {
        $ctestArgs += @("-R", $TestFilter)
    } elseif (-not $AllTests) {
        $nonTests = @("TibiaMapEditorCore", "TibiaMapEditor", "TmeEngineTestsRunner", "TmeEngineGpuTestsRunner", "TmeCoreTestsRunner", "TmeCoreGpuTestsRunner")
        $onlyTests = @($targetList | Where-Object { $nonTests -notcontains $_ })
        if ($onlyTests.Count -gt 0) {
            $regex = "^(" + (($onlyTests | ForEach-Object { [regex]::Escape($_) }) -join "|") + ")$"
            $ctestArgs += @("-R", $regex)
        }
    }
    Write-Host "Running: ctest $($ctestArgs -join ' ')"
    & ctest @ctestArgs
    exit $LASTEXITCODE
}
