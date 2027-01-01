---
name: debug-build-test
description: >-
  Use when diagnosing Windows/Linux CMake, Ninja, MSVC, vcpkg, ccache, LNK1104,
  compile_commands.json, or CTest failures (including headless vs gpu labels and
  local_assets skips) inside a Tibia ImGui Map Editor checkout or worktree.
---

# Debugging Builds & CTest Failures

## 1. Fast Worktree Diagnostics (Windows PowerShell 5.1)
Use `;` instead of `&&`, and PowerShell cmdlets instead of POSIX flags:
```powershell
Test-Path build-ninja/build.ninja; Test-Path compile_commands.json; Get-Command ccache, clangd -ErrorAction SilentlyContinue
$env:VCPKG_ROOT; $env:VCPKG_DEFAULT_BINARY_CACHE; $env:CCACHE_DIR; $env:RME_REF_DIR
Get-Process -Name TibiaMapEditor -ErrorAction SilentlyContinue
```
If `build-ninja/` or `compile_commands.json` is missing, bootstrap the active worktree:
```powershell
.\tools\bootstrap_worktree.ps1 -BuildCore -MaxParallelJobs 4
```

## 2. Common Failure Playbook
- **`LNK1104: cannot open file TibiaMapEditor.exe`**: the editor is running. Close it or build only `.\tools\build.ps1 TibiaMapEditorCore` / `.\tools\build.ps1 <TestTarget> -Test`.
- **`LNK2019` / unresolved external**: check whether the `.cpp` file is listed in the right `*_SOURCES` list in `ImguiMapEditor/CMakeLists.txt` (`TibiaMapEditorEngine` vs `TibiaMapEditorCore`). Run `python -B tools/check_arch.py --skip-docs`.
- **C++23/26 header/syntax error** (`<expected>`, `<print>`, `std::ranges::to`, deducing `this`): `CMAKE_CXX_STANDARD` is `20` (`REQUIRED ON`). Replace with C++20 equivalents.
- **Missing include when building another TU**: `PchEngine.h` and `PchUi.h` are `PRIVATE` - add direct `#include`s to the failing `.h`/`.cpp`.
- **GPU tests failing on headless runner**: pass **`-LE gpu`** to skip the 18 tests carrying label `gpu` via `ImguiMapEditor/Tests/GpuTestContext.cpp`.
- **`LocalAssetsTests` / `LocalAssetsGpuTests` skipped (exit 77)**: expected when `TME_TESTY_DIR` is unset.

## 3. Reading CTest Logs
Inspect the active worktree's `build-ninja/Testing/Temporary/LastTest.log` (never another checkout's log):
```powershell
Select-String -Path build-ninja/Testing/Temporary/LastTest.log -Pattern 'Test Failed|\*\*\*Failed|Exception|require' -Context 0,3 | Select-Object -First 40
```
To re-run one failing suite after fixing:
```powershell
.\tools\build.ps1 <TargetName> -Test
```
For large verbose build failures, delegate log triage to the read-only `build-test-debugger` subagent.
