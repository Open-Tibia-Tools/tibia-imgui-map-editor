---
status: active
doc_kind: parity-contract
layer: [Brushes, Services, IO]
owner: Brushes
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "RME Redux"
test_targets: [WallBrushSmoke, AutoborderSmoke, DataPacksXmlTests]
---

# Wall Brush & Alignment — RME Parity Contract

Real-time RME-compatible wall brush architecture and parity fixes.

---

## 1. Real-Time Batched Alignment

- Drag segments are deduplicated and applied via `AutoborderEngine::planInto()` + `applyPlannedIntentWithHistory()`, expanding cardinal neighbors on a scratch map in a single atomic `HistoryManager` diff.
- **Geometric `Shift`-Drag Perimeter**: `ImguiMapEditor/Brushes/BrushDragShapes.cpp` (`computeGeometricDragTiles`) draws a hollow rectangle perimeter for `WallBrush`, with live preview via `PreviewService::setCustomFootprintOverride()`.

---

## 2. Focused Modules

- `ImguiMapEditor/Brushes/Types/WallDoorHandler.cpp` — door lookup, `selectDoorItem()` lock-rank fix (stops returning locked normal doors when `preferLocked == false`), `WallBrush` `ownerBrushId` preservation on `applyDoor`/`removeDoor`, and `forEachDoorTogglePair` support.
- `ImguiMapEditor/Brushes/Types/WallConnectivityRebuilder.cpp` — `Untouchable` preservation on rebuild, item-level `WallHateMe` checks (`BrushRegistry::isWallHateMeItem()`), isolated `connectsTo()` checks (no false connection to arbitrary `WallDecorationBrush`), and preservation of stacked secondary walls.
- `ImguiMapEditor/Services/Autoborder/AutoborderResolvers.cpp` — `WallDecorationResolver` preventing `WallDecoration` drags/borderize from overwriting base walls and adding hover preview support.
- `ImguiMapEditor/Services/Preview/DoorBrushPreviewProvider.h` — read-only door preview (zero `const_cast`, zero `map.markChanged()` on hover, invalid-tile tinting).
- `ImguiMapEditor/Brushes/Xml/BrushXmlReaderHelpers.h` — `<door type="window">` / `hatch window` missing `open` defaults to `true`, `<friend id="..." redirect="true"/>` fallback, and debug warnings for unsupported `<alternate>` / direct `<item>` / multiple redirects.

---

## 3. Prioritized Context Picking

Smart context picking (`BrushTileResolver` under `BrushPickMode::Smart`) prioritizes the owning `WallBrush` over generic door brushes when picking tiles with stacked walls, decorations, or doors.

---

## 4. Verification

| Test Target | Coverage |
| --- | --- |
| `ImguiMapEditor/Tests/WallBrushSmoke.cpp` | 16-mask alignments, untouchable preservation, redirects, hate flags, door lock-rank and state toggling, `WallDecoration` isolation, context picking, drag parity, and 1,000-tile performance regression. |
| `AutoborderSmoke` | Real-time drag rebuilds and neighbor diff planning. |
| `DataPacksXmlTests` | All 37 bundled data packs including `rock wall` redirect and duplicate brush merges. |
