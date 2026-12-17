---
name: rme-migrate
description: >-
  Use when migrating, porting, or aligning a feature, brush, dialog, tool, or
  behavior from Remere's Map Editor (RME Redux) into Tibia ImGui Map Editor.
  Enforces parity contracts, layer boundaries, plan-then-apply, undo/redo, and tests.
---

# Migrating a Feature from RME Redux

Follow these steps strictly to avoid architectural drift when porting RME code.

## 1. Locate & Read the RME Reference
- Find the read-only RME Redux tree at `$RME_REF_DIR` (fallback: `../remeres-map-editor-redux`).
- Read the exact reference implementation and edge cases. **Never guess** RME behavior or copy `wxWidgets` patterns.
- Translate away RME idioms:
  - No global singletons (`g_gui`, `g_brushes`, `g_items`, `g_settings`) → inject explicit non-owning refs/pointers or `Context` structs.
  - No direct map mutation inside UI or preview → use `Services/` + `HistoryManager` + `AutoborderEngine::plan()`.
  - No `wx` dialogs/events → `UI/Dialogs/` (ImGui) + optional `Presentation/Dialogs/*Controller` + value member in `DialogContainer`.

## 2. Check Existing Modules & Reuse
- Search `ImguiMapEditor/` before adding files (`Utils/`, `UI/Utils/`, `Rendering/Utils/`, `Services/`, `Brushes/`).
- Check `docs/*-parity-report.md` for existing specs or conventions.
- For item metadata, consume final `Domain::ItemType` rows from `Domain::ItemDefinitionStore` — never branch on OTB/SRV/DAT/XML origin outside `Services::ItemDefinitionResolver`.

## 3. Write or Update a Short Parity Contract
- For any non-trivial feature, add/update `docs/<feature>-parity-report.md` covering:
  - Exact RME reference files/functions consulted.
  - Behavioral contract and edge cases (including intentional differences, if any).
  - Stack ordering, modifiers (`Alt`/`Shift`/`Ctrl`), and undo/redo expectations.

## 4. Design & Implement Cleanly
- Respect strict layer boundaries (no new entries in `tools/arch_allowlist.json`; goal is zero exceptions).
- Keep files `<= 500` lines and functions `<= ~150` lines (split via `*Ops.cpp` / `*Planner.cpp` / `*Updater.cpp`).
- **Undo/redo**: wrap every map mutation in `HistoryManager` (`beginOperation` → `recordTileBefore` for every potentially mutated tile → mutate → `endOperation`), or prefer `applyPlannedIntentWithHistory()`.
- **Preview/commit parity**: share `AutoborderEngine::plan()` between preview and commit; expose deterministic seeds via `PreviewService::getCurrentSeed()`.
- **Lookup tables**: never edit `Services/Brushes/*LookupTable.inc` by hand; update `tools/generate_lookup_tables.py` and re-run it.
- **CMake**: register every new `.cpp` in the matching `*_SOURCES` list in `ImguiMapEditor/CMakeLists.txt`.

## 5. Add Tests & Verify
- Add or extend a headless test in `ImguiMapEditor/Tests/` (registered with `add_tme_test(...)`) covering RME edge cases and undo/redo.
- Run:
  ```powershell
  python tools/check_arch.py
  cmake --build build-ninja --target TibiaMapEditor <TestTarget> --parallel
  ctest --test-dir build-ninja -R <TestTarget> --output-on-failure
  ```
- If rendering changed, verify both `ChunkRenderingStrategy::renderCached()` and `renderDynamic()` stay pixel-identical.
