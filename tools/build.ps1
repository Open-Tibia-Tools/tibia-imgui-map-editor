<#
.SYNOPSIS
    Fast MSVC-aware incremental build & CTest wrapper for Tibia Map Editor.
.EXAMPLE
    .\tools\build.ps1 TibiaMapEditorCore
    .\tools\build.ps1 SelectionServiceTests -Test
    .\tools\build.ps1 -AllTests -Test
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
    cmd /c (Join-Path $RepoRoot "build_ninja.bat")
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

$targetList = [System.Collections.Generic.List[string]]::new()
if ($Core) { $targetList.Add("TibiaMapEditorCore") }
if ($App) { $targetList.Add("TibiaMapEditor") }
if ($AllTests) {
    $testsJson = & ctest --test-dir $BuildDir --show-only=json-v1 | ConvertFrom-Json
    foreach ($t in $testsJson.tests) {
        $targetList.Add($t.name)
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
$cmd = "call `"$vcvars`" x64 >nul && cmake --build `"$BuildDir`" --target $targetArgs --parallel"
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Test) {
    $ctestArgs = @("--test-dir", $BuildDir, "--output-on-failure")
    if ($Headless) { $ctestArgs += @("-LE", "gpu") }
    if ($TestFilter) {
        $ctestArgs += @("-R", $TestFilter)
    } elseif (-not $AllTests) {
        $onlyTests = $targetList | Where-Object { $_ -ne "TibiaMapEditorCore" -and $_ -ne "TibiaMapEditor" }
        if ($onlyTests.Count -gt 0) {
            $regex = "^(" + (($onlyTests | ForEach-Object { [regex]::Escape($_) }) -join "|") + ")$"
            $ctestArgs += @("-R", $regex)
        }
    }
    Write-Host "Running: ctest $($ctestArgs -join ' ')"
    & ctest @ctestArgs
    exit $LASTEXITCODE
}
