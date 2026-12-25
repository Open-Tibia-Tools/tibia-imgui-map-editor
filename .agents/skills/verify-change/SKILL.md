---
name: verify-change
description: >-
  Use after editing C++, CMake, shaders, or repository scripts to run the fast
  verification checklist: architecture guard, incremental build, and CTest.
---

# Verifying a Change

1. **Architecture & invariant check** (runs in < 0.2s):
   ```powershell
   python tools/check_arch.py
   ```
   Fix any `NEW`, `GREW`, or `STALE` issue immediately (the repository enforces zero exceptions with no allowlist).
2. **Incremental build** (only affected targets; `TibiaMapEditorCore` is shared; `build.ps1` loads `vcvarsall.bat` automatically on Windows):
   ```powershell
   .\tools\build.ps1 TibiaMapEditorCore
   .\tools\build.ps1 <TestTarget> -Test
   .\tools\build.ps1 -AllTests -Test
   ```
   If `CMakeLists.txt` was changed or `build-ninja/` does not exist yet, pass `-Configure` or run `cmd /c build_ninja.bat`.
3. **Run relevant CTest targets**:
   ```powershell
   ctest --test-dir build-ninja -R "<pattern>" --output-on-failure
   # Or all tests (use -LE gl when headless):
   ctest --test-dir build-ninja --output-on-failure
   ```
4. **Domain-specific sanity checks**:
   - **Tile/item rendering changed**: confirm both `ChunkRenderingStrategy::renderCached()` (`tile_batch`) and `renderDynamic()` (`sprite_batch`) are updated and pixel-identical.
   - **Coordinates/camera changed**: confirm `MapViewCamera` and `ViewCamera` apply the same upper-floor parallax.
   - **New `.cpp` added**: confirm it compiles cleanly without relying on `Pch.h` (self-contained `#include`s).
   - **Lookup generator changed**: confirm `python tools/generate_lookup_tables.py --check` passes.
5. **Pre-review hygiene (`arch-code-reviewer` readiness)**:
   - Confirm no god-object growth or multi-`.cpp` single-class splits (`<= 750` lines/file, `<= ~150` lines/function via cohesive collaborators).
   - Confirm modern C++20–C++26 style (no C-style casts/arrays/string APIs, no adjacent-`bool` footguns, no narrow `path.string()` on Windows), zero dead code / unused `#include`s / per-frame render-loop allocations, and real non-tautological tests (including `undo()` + `redo()`).
