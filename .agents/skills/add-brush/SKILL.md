---
name: add-brush
description: >-
  Use when creating a new brush type, extending an existing brush, adding brush
  XML parsing, lookup tables, or brush preview providers in ImguiMapEditor.
---

# Adding or Extending a Brush

1. **Brush implementation**: add or update under `ImguiMapEditor/Brushes/Types/` implementing `IBrush` (`draw`, `undraw`, `ownsItem`, `canDraw`, `getPreviewDescriptor`).
   - Keep files `<= 750` lines and functions `<= ~150` lines by **extracting dedicated collaborator classes/services** with their own state and small interfaces — **never** split one growing god-class across multiple `.cpp` files (`FooOps2.cpp`) to evade the line cap.
   - Prefer brush traits/polymorphism over adding new `BrushType` `switch`/`dynamic_cast` cascades, and use modern C++20–C++26 idioms (no C-style casts/arrays, raw owning pointers, `mutable` hacks, or per-frame render-loop allocations).
   - If introducing a new `BrushType`, add it to `Brushes/Core/IBrush.h` and `Brushes/Enums/BrushEnums.cpp`.
2. **Lookup tables (if needed)**: update `tools/generate_lookup_tables.py` and run:
   ```powershell
   python tools/generate_lookup_tables.py
   ```
   Never edit `Services/Brushes/*LookupTable.inc` directly.
3. **Registration & XML**:
   - Register in `Brushes/BrushRegistry.cpp`.
   - Parse XML definitions in `IO/BrushXmlReader.cpp` (keep `IO/` decoupled from `Services/`).
4. **Autoborder & preview parity**:
   - If the brush needs auto-bordering/alignment, implement/wire an `AutoborderResolver` in `Services/Autoborder/AutoborderEngine.cpp` returning a pure `TileDiffList`.
   - Wire preview in `Services/Preview/BrushPreviewFactory.cpp` (reuse `AutoborderBrushPreviewProvider` where applicable, or expose deterministic seeds via `PreviewService::getCurrentSeed()`).
5. **Tool options & UI**:
   - Add settings to `Services/BrushSettingsService` and expose in `UI/Helpers/BrushToolOptionsModel.cpp` / `UI/Panels/BrushSettingsPanel.cpp`.
6. **CMake & tests**:
   - Add all new `.cpp` files to `BRUSHES_SOURCES` / `SERVICES_SOURCES` in `ImguiMapEditor/CMakeLists.txt`.
   - Add test cases in `ImguiMapEditor/Tests/` (or a new `add_tme_test(...)` target).
   - Run `python tools/check_arch.py`, build affected targets, and run `ctest --test-dir build-ninja -L brush --output-on-failure`.
