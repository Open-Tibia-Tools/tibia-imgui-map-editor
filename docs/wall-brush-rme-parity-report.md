# Wall Brush Redesign and RME Parity Report

This document tracks the **Real-Time RME-Compatible Wall Brush** architecture and Phase 1–3 parity fixes implemented in Tibia ImGui Map Editor.

---

## 1. Real-Time Batched Alignment

* **Real-time Rebuilds**: Removed deferred `PlacementMode::ResolveOnly` / `finalizeAutoborderStroke()` passes. Drag segments are deduplicated and applied via `AutoborderEngine::plan()` + `applyPlannedIntentWithHistory()`, expanding cardinal neighbors on a scratch map in a single atomic `HistoryManager` diff.
* **Geometric `Shift`-Drag Perimeter**: `Brushes/BrushDragShapes.cpp` (`computeGeometricDragTiles`) draws a hollow rectangle perimeter for `WallBrush` matching RME Redux (`drawing_controller.cpp:310-325`), with live preview via `PreviewService::setCustomFootprintOverride()`.

---

## 2. Phase 1 Parity Fixes & Module Split

The wall implementation is split across focused modules (`<= 500` lines each):

* `Brushes/Types/WallBrushDoor.cpp` — door lookup, `selectDoorItem()` lock-rank fix (stops returning locked normal doors when `preferLocked == false`), `WallBrush` `ownerBrushId` preservation on `applyDoor`/`removeDoor`, and `forEachDoorTogglePair` support.
* `Brushes/Types/WallBrushRebuild.cpp` — `Untouchable` preservation on rebuild, item-level `WallHateMe` checks (`BrushRegistry::isWallHateMeItem()`), isolated `connectsTo()` checks (no false connection to arbitrary `WallDecorationBrush`), and preservation of stacked secondary walls.
* `Services/Autoborder/AutoborderResolvers.cpp` — `WallDecorationResolver` preventing `WallDecoration` drags/borderize from overwriting base walls and adding hover preview support.
* `Services/Preview/DoorBrushPreviewProvider.h/.cpp` — read-only door preview (zero `const_cast`, zero `map.markChanged()` on hover, invalid-tile tinting).
* `IO/BrushXmlReaderHelpers.h` — `<door type="window">` / `hatch window` missing `open` defaults to `true`, `<friend id="..." redirect="true"/>` fallback, and debug warnings for unsupported `<alternate>` / direct `<item>` / multiple redirects.

---

## 3. Prioritized Context Picking

Smart context picking (`BrushController::resolveBrushFromTile` under `BrushPickMode::Smart`) prioritizes the owning `WallBrush` over generic door brushes when picking tiles with stacked walls, decorations, or doors.

---

## 4. Verification

| Test Target | Coverage |
| --- | --- |
| `WallBrushSmoke` (+ `Tests/WallBrushSmokePhase1.h`) | 16-mask alignments, untouchable preservation, redirects, hate flags, door lock-rank & state toggling, `WallDecoration` isolation, context picking, drag parity, and 1,000-tile performance regression. |
| `AutoborderSmoke` | Real-time drag rebuilds and neighbor diff planning. |
| `Phase3BrushPolishTests` | Hollow-box `Shift`-drag geometry, live preview override, and single-step Undo/Redo. |
| `DataPacksXmlTests` | All 37 bundled data packs including `rock wall` redirect and duplicate brush merges. |
