# DoodadBrush - Parity Audit & Implementation Summary

> **Status (Updated on `dev-brushes-2`)**: **Verdict: Full Parity + Upgrades (#1, #3, #4, #9)**. All P0, P1, and P2 defects identified in the read-only verification audit against RME Redux have been resolved and covered by automated tests. For the concise current architecture reference, see [doodad-brush-rme-parity-report.md](file:///e:/Github/tibia-imgui-map-editor/docs/doodad-brush-rme-parity-report.md).

## 1. Closed Audit Items (Summary)

### P0 Fixes
- **Heap UAF / iterator invalidation in `rebuildBrushesAtPosition()`** (`DoodadBrushApplyOps.cpp`): replaced live `tile->getItems()` iteration with a snapshot-safe two-phase rebuild (`GroundBrush*`s including 8 surrounding ground neighbors on void/groundless tiles, then re-fetch tile and snapshot non-decoration `WallBrush*`s).

### P1 Fixes
- **`WallBrush` membership instead of `ItemType::isWall()`** (`DoodadBrushApplyOps.cpp`, `DoodadPlacementPlannerEval.cpp`, `DoodadBrush.cpp`): fixes passable wall archways (`brick wall arch`, `plaster wall arch`) and stops `forcePlace` non-wall doodads from deleting identical items.
- **Full-footprint `Ctrl+Erase` & void-center `eraseBrush()`** (`DoodadBrush.cpp`, `BrushVariationOps.cpp`, `MapInputBrushFeedback.cpp`): uses brush offsets (unioning active composite offsets on 1x1/`one_size`), never aborts on void center, and allows `Ctrl+Drag` erase on `draggable="false"` doodads.
- **`map.markChanged()` on placement** (`DoodadBrushApplyOps.cpp`): updates `map.getRevision()` for `WallOutlineRenderer`, `PreviewOverlay`, and revision-cached providers.
- **Preview 1:1 parity & caching** (`DoodadBrushPreviewProvider.h/.cpp`): shares `DoodadPlacementPlanner::evaluateRawStamp`, reflects `on_duplicate` and `OutOfBounds`, tracks `map->getRevision()`, exposes `getContentRevision()`, and adds live `Ctrl`-erase preview.
- **Map X/Y/Z bounds** (`DoodadRedoBorderPlanner.h/.cpp`, `DoodadPlacementPlannerEval.cpp`, `DoodadBrush.cpp`, `DoodadBrushApplyOps.cpp`): rejects negative/out-of-bounds X/Y and clamps Z in `[MIN_FLOOR, MAX_FLOOR]` across placement, erase, preview, and redo-border expansion.
- **Cross-brush erase rebordering, ground metadata clearing & empty-tile pruning** (`DoodadBrush.cpp`, `DoodadBrushApplyOps.cpp`).
- **Flattened multi-alt `Z`/`X` cycling** (`DoodadBrush.cpp`, `DoodadPlacementPlanner.cpp`): all alternatives flatten across 4-pass ordering (positive singles -> positive composites -> zero-chance singles -> zero-chance composites), unlocking all 439 multi-alt brushes and zero-chance items.
- **Drag continuity & live mid-stroke modifiers** (`BrushStrokeDoodadOps.cpp`, `MapInputBrushFeedback.cpp`, `MapPanelSelectionInput.cpp`): tracks `visitedStrokeCenters_` separately from `paintedPositions_` and forwards live modifier bitmasks during brush drags.
- **`Automated Bordering (A)` visibility** (`BrushToolOptionsModel.cpp`): checks `needBorders() || needsBorderUpdate()` so all 580 `redo_borders`/`reborder` doodads show the toggle.
- **Shared ImGui + Redux defect fixes**:
  - Omitted XML `subtype` stays `std::nullopt` (empty fluid `LIQUID_NONE` and default charges); explicit `subtype="0"` preserved; `count` fallback added (`DoodadAlternative.h`, `DoodadXmlHelper.cpp`, `PreviewOverlayDraw.cpp`).
  - Atomic composite rejection via `composite_group_id` (**Upgrade #1**).
  - Fisher-Yates shuffled scatter with exact rational thickness math (`DoodadPlacementPlanner.cpp`).
  - `ERASER_LEAVE_UNIQUE` enforced on `tile->ground` (`DoodadBrush.cpp`, `DoodadBrushApplyOps.cpp`).
  - `ownerBrushId` layer protection preventing `doodad_brush_erase_like=false` from erasing non-doodad ground/wall items (**Upgrade #9**).
  - Weighted `Randomize Doodads` (excluding `chance="0"`) + `DoodadSeedHistory` ring buffer for exact `Z`/`X` stepping (**Upgrade #3**).
  - Composite `dz != 0` preview parallax fixed across `z=7/8` (`PreviewOverlay.cpp`).

### P2 & Upgrade #9 Fixes
- Duplicate doodad brush disambiguation (`"name 2"`, `"name 3"`, ...) preserving distinct `draggable`, `lookid`, `thickness`, and single-alt items, propagated into `TilesetXmlReader` with `spdlog` logging (`DoodadXmlHelper.cpp`, `BrushRegistry.h`, `BrushRegistryBorders.cpp`, `TilesetXmlReader.cpp`).
- `BrushBase::draggable_` remains `const` (passed at construction per disambiguated duplicate brush); added `BrushBase::setLookId()`.
- `BrushRegistry::registerItemBinding()` priority keeps structural brushes primary over `Doodad`.
- `parseThicknessRatio()` validation/clamping (`BrushXmlCommon.h`).
- Case-insensitive XML tags in `DoodadXmlHelper.cpp`.
- `TilesetService::logDoodadDataDiagnostics()` logs unresolved `lookid`/`server_lookid` and fluid items defaulting to empty (`LIQUID_NONE`).
- Session-only `use_custom_thickness` (`BrushSettingsPersistence.cpp`), seeded from XML default when enabled, disabled on 1x1/`one_size`, duplicate `%d%%` removed, and tooltips added (`BrushSettingsOtherSection.cpp`).
- `Z`/`X` step scatter seed/history (or cycle variants in `1x1`/`one_size`); `Shift+Z`/`Shift+X` cycle variants in place without re-randomizing scatter layout/seed and without toggling `SHOW_ZONES`; `Ctrl+Space` (`BRUSH_REFRESH_CURRENT`) removed and pruned from legacy `hotkeys.toml`; viewport-hover guard on hover rotation (`HotkeyController.cpp`, `BrushStrokeDoodadOps.cpp`, `HotkeyRegistry.cpp`).
- Immediate mouse-down brush placement (`MapPanelSelectionInput.cpp`).
- Ground-slot & variant-aware doodad context pick + automatic `PaletteWindowManager::jumpToBrush()` (`BrushResolutionInternal.h`, `BrushResolutionOps.cpp`, `CallbackMediator.cpp`).
- Removed dead `buildPreviewTiles`, `encodeDoodadPosition`, `encodeSkipKey`/`appendSkip`, and `IO/DoodadXmlHelper.h` from `IO_SOURCES`.
- Fixed tautological assertion in `BrushCoreTests.cpp`, updated `DoodadPlanningSmoke.cpp` / `DoodadContextSmoke.cpp` / `DataPacksXmlTests.cpp`, and added `DoodadParityTests.cpp`.
- Verified `data/` corpus: 37/37 packs synced with RME Redux, safe `uint16_t` item IDs (immune to Redux's `int16_t` `>= 32768` sign-extension bug), nested `<alternate/>` separator splitting preserved.

## 2. Verification Checklist
- [x] `python tools/check_arch.py` passes (all files <= 500 lines, zero layer violations).
- [x] `python tools/generate_lookup_tables.py --check` passes.
- [x] Full Ninja build of all test targets (including `DoodadParityTests`) and `TibiaMapEditor`.
- [x] Full CTest suite executed (`ctest --test-dir build-ninja --output-on-failure`).
- [x] Historical `dev-brushes-2` file and `AnimationRenderParityTests` exclusions were lifted on 2026-12-25 (see [post-dev-brushes-2-debt-cleanup-plan.md](post-dev-brushes-2-debt-cleanup-plan.md)).
