---
name: verify-change
description: >-
  Use after editing C++, CMake, shaders, docs, or repository scripts to run the
  verification checklist: architecture guard, docs guard, incremental build,
  and CTest.
---

# Verifying a Change

1. **Architecture & invariant check** (~4-12s; includes lookup tables, shaders, and docs when `tools/check_docs.py` is present):
   ```powershell
   python -B tools/check_arch.py
   ```
   Errors print as `[<category>] <detail>` (for example `[forbidden_includes]`, `[missing_cmake]`, `[codegen_errors]`, `[utf8_path_violations]`, `[rule_size_errors]`). Fix every error immediately. Only the frozen 13-entry `PRE_EXISTING_CORE_FWD_ALLOWLIST` in `tools/check_arch.py` exists for legacy `Core/` forward declarations - do not add new entries. `[large_files]` warnings (`> 750` lines) are soft guidelines only.
2. **Docs check (when editing Markdown, `README.md`, `AGENTS.md`, or `.agents/`)**:
   ```powershell
   python -B tools/check_docs.py
   ```
3. **Incremental build** (Windows loads `vcvarsall.bat` automatically via `tools/build.ps1`; `TibiaMapEditorCore` is shared):
   ```powershell
   .\tools\build.ps1 TibiaMapEditorCore
   .\tools\build.ps1 <TestTarget> -Test
   .\tools\build.ps1 -AllTests -Headless -Test
   ```
   If `CMakeLists.txt` changed or `build-ninja/` does not exist yet, run `.\tools\bootstrap_worktree.ps1 -BuildCore -MaxParallelJobs 4` or pass `-Configure`.
4. **Run relevant CTest targets**:
   ```powershell
   ctest --test-dir build-ninja -R "<pattern>" --output-on-failure
   # Headless suite (skips the 18 gpu-labeled tests):
   ctest --test-dir build-ninja -LE gpu --output-on-failure
   ```
5. **Domain-specific sanity checks**:
   - **Tile/item rendering changed**: confirm `ChunkRenderingStrategy::renderCached()` (`tile_batch`) and `renderDynamic()` (`sprite_batch`) remain pixel-identical.
   - **Coordinates/camera changed**: confirm `ViewCamera` stays floor-independent and all offsets go through `Core::FloorIterator::getFloorOffset`.
   - **New `.cpp` added**: confirm it compiles without relying on `PchEngine.h` or `PchUi.h` (self-contained `#include`s).
   - **Lookup generator changed**: confirm `python -B tools/generate_lookup_tables.py --check` passes.
   - **HLSL changed**: confirm `python -B tools/compile_shaders.py --check` passes (note whether `shadercross` ran full recompile comparison or hash/manifest check).
   - **Zero Workarounds & Zero Technical Debt**: reject symptom-masking guards, shadow booleans, dead enum/fallback branches, dual sources of truth, and "temporary" band-aids; verify any bug, regression, or feature gap originating from technical debt refactored and eliminated the root cause outright (reviewers fail violations as blocking `[P0]`/`[P1]`).
   - **Pre-review hygiene**: check soft `~750`-line / `~150`-line guidelines, active **C++20** standard (no unguarded C++23/26 headers), zero dead code / unused `#include`s / render-loop allocations, and real non-tautological tests (incl. `undo()` + `redo()`).
