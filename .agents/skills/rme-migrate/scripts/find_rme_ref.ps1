<#
.SYNOPSIS
    Resolve the read-only Remere's Map Editor (RME Redux) reference checkout path.
.DESCRIPTION
    Checks three locations in order (safe across main checkouts and git worktrees):
      1. $env:RME_REF_DIR
      2. Sibling ../remeres-map-editor-redux relative to repo root
      3. Sibling remeres-map-editor-redux next to the parent of git --git-common-dir
    Prints the resolved absolute path on stdout and exits 0, or writes an error to stderr and exits 1.
#>
$ErrorActionPreference = "Stop"

function Test-RmeTree([string]$Candidate) {
    if ([string]::IsNullOrWhiteSpace($Candidate)) { return $false }
    if (-not (Test-Path -LiteralPath $Candidate -PathType Container)) { return $false }
    return (Test-Path -LiteralPath (Join-Path $Candidate "source") -PathType Container)
}

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = (Resolve-Path (Join-Path $scriptDir "..\..\..\..")).Path

# 1. Explicit environment variable
if (Test-RmeTree $env:RME_REF_DIR) {
    Write-Output ((Resolve-Path -LiteralPath $env:RME_REF_DIR).Path)
    exit 0
}

# 2. Sibling directory relative to active checkout/worktree root
$sibling = Join-Path (Split-Path -Parent $repoRoot) "remeres-map-editor-redux"
if (Test-RmeTree $sibling) {
    Write-Output ((Resolve-Path -LiteralPath $sibling).Path)
    exit 0
}

# 3. Sibling next to main checkout resolved via git --git-common-dir (works in linked worktrees)
try {
    $commonDirRaw = (& git -C $repoRoot rev-parse --git-common-dir 2>$null)
    if ($LASTEXITCODE -eq 0 -and -not [string]::IsNullOrWhiteSpace($commonDirRaw)) {
        $commonDir = $commonDirRaw.Trim()
        if (-not [System.IO.Path]::IsPathRooted($commonDir)) {
            $commonDir = Join-Path $repoRoot $commonDir
        }
        $commonResolved = (Resolve-Path -LiteralPath $commonDir).Path
        $mainCheckout = Split-Path -Parent $commonResolved
        $mainSibling = Join-Path (Split-Path -Parent $mainCheckout) "remeres-map-editor-redux"
        if (Test-RmeTree $mainSibling) {
            Write-Output ((Resolve-Path -LiteralPath $mainSibling).Path)
            exit 0
        }
    }
} catch {
    # Fall through to clear error message below.
}

[Console]::Error.WriteLine("ERROR: Could not locate RME Redux reference tree. Set `$env:RME_REF_DIR to your read-only remeres-map-editor-redux checkout.")
exit 1
