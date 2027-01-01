---
name: add-brush
description: >-
  Use when creating a new brush type, extending an existing brush, adding brush
  XML parsing, lookup tables, BrushTraits, or brush preview providers in
  ImguiMapEditor.
---

# Adding or Extending a Brush

1. **Brush implementation**: add or update under `ImguiMapEditor/Brushes/Types/` implementing `IBrush` (`ImguiMapEditor/Brushes/Core/IBrush.h`: `draw`, `undraw`, `ownsItem`, `canDraw`, `getTraits`, `getPreviewDescriptor`) or inheriting `BrushBase` (`ImguiMapEditor/Brushes/Core/BrushBase.h`). Reuse `ImguiMapEditor/Brushes/Types/BrushUtils.h`.
   - Treat `~750` lines/file and `~150` lines/function as **soft guidelines**: extract cohesive collaborator classes when responsibilities mix - never split one growing class across `FooOps2.cpp`.
   - Prefer `BrushTraits` / polymorphism over adding new `BrushType` `switch` / `dynamic_cast` cascades, and stick to active **C++20** idioms (no C-style casts/arrays, owning raw pointers, `mutable` hacks, or per-frame render-loop allocations).
   - **Zero Workarounds & Zero Technical Debt (non-negotiable)**: workarounds, symptom-masking guards, shadow booleans, dead enum/fallback branches, dual sources of truth, and "temporary" band-aids are strictly forbidden. When a brush bug or gap stems from underlying technical debt, refactor the root cause and delete the debt outright (reviewers block violations as `[P0]`/`[P1]`).
   - If introducing a new `BrushType`, update `ImguiMapEditor/Brushes/Core/IBrush.h` (currently 20 values) and `ImguiMapEditor/Brushes/Enums/BrushEnums.cpp`.
2. **Lookup tables (if needed)**: update `tools/generate_lookup_tables.py` and run:
   ```powershell
   python -B tools/generate_lookup_tables.py
   ```
   Never edit `ImguiMapEditor/Services/Brushes/*LookupTable.inc` directly.
3. **Registration & XML**:
   - Register in `ImguiMapEditor/Brushes/BrushRegistry.cpp`.
   - Parse XML definitions in `ImguiMapEditor/Brushes/Xml/BrushXmlReader.cpp` (keep `IO/` decoupled from `Services/`).
4. **Autoborder & preview parity**:
   - Implement/wire an `AutoborderResolver` in `ImguiMapEditor/Services/Autoborder/AutoborderResolvers.cpp` (or `AlignedAutoborderResolvers.cpp`) and register it in `ImguiMapEditor/Services/Autoborder/AutoborderEngine.cpp`. Return pure diffs via `AutoborderEngine::planInto(map, intent, scratch, outDiffs, includeUnchangedFootprint)`.
   - Wire `CanvasPreviewKind` (`IBrush.h`) in `ImguiMapEditor/Services/Preview/BrushPreviewFactory.cpp`, reusing `AutoborderBrushPreviewProvider` or `PreviewTileOverrideProvider` and exposing deterministic seeds via `PreviewService::getCurrentSeed()`.
5. **Tool options & UI**:
   - Add settings to `ImguiMapEditor/Services/BrushSettingsService.h` and expose in `ImguiMapEditor/UI/Helpers/BrushToolOptionsModel.cpp` / `ImguiMapEditor/UI/Panels/BrushSettingsPanel.cpp`.
6. **CMake & tests**:
   - Register all new `.cpp` files in `BRUSHES_SOURCES` / `SERVICES_SOURCES` in `ImguiMapEditor/CMakeLists.txt`.
   - Add headless tests in `ImguiMapEditor/Tests/` (including `undo()` and `redo()` checks) registered with `add_tme_test(...)`.
   - Verify:
     ```powershell
     python -B tools/check_arch.py
     .\tools\build.ps1 BrushSmoke -Test
     ctest --test-dir build-ninja -L brush -LE gpu --output-on-failure
     ```
