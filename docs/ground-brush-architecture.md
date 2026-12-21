# Ground Brush & Auto-Border Pipeline - Architecture & Parity Report

> **Status**: Phase 1 parity fixes implemented and covered by headless CTest suites (`BrushSmoke`, `AutoborderSmoke`). This document reflects the current codebase structure after splitting border updates and specific cases out of `GroundBrush.cpp`.

---

## 1. RME Pipeline (Reference)

### 1.1 Stroke Flow
```
User drags ground brush
  -> BrushUtility::GetTilesToDraw()
      -> Returns { tilesToDraw, tilesToBorder } (brush footprint + 1-tile ring)
  -> drawGroundOrEraserImpl():
      1. For each tile in tilesToDraw:
         a. Deep-copy tile (undo snapshot)
         b. Clean existing borders
         c. brush->draw(map, tile) -> places ground item + sets ground brush identity
      2. For each tile in tilesToBorder:
         a. Deep-copy tile
         b. TileOperations::borderize(tile, map)
           -> GroundBorderCalculator::calculate()
      3. Commit batch action
```

### 1.2 Border Calculation (`GroundBorderCalculator::calculate()`)
1. Resolve center tile ground brush and 8 neighbors (NW, N, NE, W, E, SW, S, SE).
2. Build border clusters by neighbor brush / template ID:
   - Inner cluster uses neighbor brush z-order.
   - Outer border applies when center z-order < neighbor z-order and neighbor defines an outer rule.
   - Zilch (empty neighbors) uses `z = -1000`.
   - Optional borders (mountain/gravel) use max z-order.
   - Friend/enemy rules suppress normal borders between friends.
3. Sort clusters by z-order and resolve `border_types[alignment]` -> up to 4 `EdgeType` entries.
   - Diagonal fallback emits each available orthogonal side (`h1`, `h2`) independently.
4. Evaluate specific cases:
   - Count phase checks both `match_group` and `items_to_match`.
   - Replace/delete phase checks `items_to_match` only (unless the rule is `match_group`-only), preserving group-matched borders in combined rules such as `frozen mud`.

---

## 2. Current ImGui Pipeline

### 2.1 Pure Plan-Then-Apply Stroke Flow
```
User clicks/drags ground brush
  -> BrushController (BrushStroke.cpp / BrushStrokeModes.cpp)
    -> AutoborderEngine::plan(map, intent)   [scratch-map clone, pure/no mutation]
      1. GroundResolver::expandAffectedPositions() -> 3x3 ring around all footprint positions
      2. Clone read region into scratch ChunkedMap
      3. GroundResolver::applyIntent() -> placeGroundTile() / eraseFromTile()
      4. GroundResolver::resolve() -> rebuildTile() for every affected tile
      5. Emit TileDiffList (only changed tiles)
    -> applyPlannedIntentWithHistory() -> HistoryManager snapshots + applies diffs
```

### 2.2 Flood Fill (`Ctrl+D`)
- Hotkey action `FLOOD_FILL_GROUND` (`data/hotkeys.toml`, `HotkeyRegistry`, `HotkeyController`) calls `BrushController::floodFillAt(pos)`.
- Implemented in `ImguiMapEditor/Services/Map/GroundFloodFill.h/.cpp`:
  - Bounded 4-connected BFS (radius 256, default `max_tiles = 16384`, flat visited grid, sets `capped = true` and logs a warning when truncated).
  - Ignores clicking on the same ground brush or unbrushed raw ground.
  - Uses `AutoborderEngine::plan()` when `autoBorder` is enabled, direct `placeGroundTile()` when disabled, committed as a single `HistoryManager` operation.

### 2.3 Resolvers (`AutoborderEngine.cpp` & `AutoborderResolvers.cpp`)
`AutoborderEngine` registers resolvers in priority order:
1. `WallDecorationResolver` (in `AutoborderResolvers.cpp`, placed before `WallResolver`)
2. `WallResolver`
3. `GroundResolver`
4. `CarpetResolver` (rebuilds all distinct `CarpetBrush*` on affected tiles for cross-brush replace)
5. `TableResolver`
6. `OptionalBorderResolver` (in `AutoborderResolvers.cpp`)
7. `EraserResolver` (in `AutoborderResolvers.cpp`; preserves non-empty metadata tiles including flags, houses, exits, waypoints, spawns, creatures, and zone stores)

### 2.4 Border Calculation (`GroundBorderUpdater.cpp` & `GroundSpecificCases.cpp`)
- **Cluster merging**: `appendCluster()` merges clusters by `templateId` (not `BorderBlock*` pointer), using `std::max` z-order while keeping `-1000` for zilch.
- **Inner cluster z-order**: uses `neighborBrush->getZOrder()`.
- **Optional borders on void & unbrushed tiles**:
  - `hasOuterZilchBorderRule()` includes `optionalBorder_.has_value()`.
  - Void tiles with `optional_border` receive optional borders from adjacent optional ground brushes and clear stale `optional_border` flags when the optional neighbor is removed.
  - Unbrushed ground tiles can receive optional borders when `!tile.hasOptionalBorder()`.
- **Multi-brush border detection**: `isBorderItemOnAnyBrush` checks every brush registered for an item ID (no early return on the first `GroundBrush`).
- **Diagonal fallback**: emits each available orthogonal side (`h1`, `h2`) independently when a diagonal edge item is missing.
- **Safe `GroundBrush::eraseFromTile()`**: only removes ground and `optional_border_brush_id` owned by that brush (preserves foreign ground).
- **Cursor-locked `Alt`-replace**: `paintExpandedCenter()` and `continueGroundLikeStroke()` lock `altReplace` (via `Types::captureAltGroundReplaceState`, distinguishing `emptyOnly`, brushed ground `replaceBrush`, and unbrushed raw ground `replaceRawGroundId`) at stroke start, shared by `GroundBrush` and ground-type `RawBrush`.
- **Specific cases (`GroundSpecificCases.cpp`)**:
  - Skips rules with `getRequiredMatchCount() == 0`.
  - Deduplicates matched `Domain::Item*` pointers and deduplicates `SpecificCaseWorkItem` by pointer.
  - Matches `match_group` + `items_to_match` when counting matches; matches `items_to_match` only in replace/delete loops when `items_to_match` is non-empty (exact Redux parity for `frozen mud` combined `<match_group>` + `<match_border>` rules), falling back to `match_group` only for `match_group`-only rules.
  - `BrushXmlReaderHelpers.h` clears `matchGroup_` on `<match_item>` (not on `<match_border>`).

### 2.5 Preview Pipeline
- `AutoborderBrushPreviewProvider` passes `brushRegistry`, `ownerBrushId`, `clientData`, `modifiers`, and `altReplace` into `AutoborderEngine::plan()`, keeping preview and commit pixel-identical even for randomized ground brushes and `Alt`-replace.
- `OptionalBorderBrush` and `WallDecorationBrush` both use `AutoborderBrushPreviewProvider`.

---

## 3. File Ownership Map

| File | Responsibility |
| --- | --- |
| `ImguiMapEditor/Brushes/Types/GroundBrush.h/.cpp` | Core ground brush state, `placeGroundTile`, safe `eraseFromTile`, `rebuildTile`, `resolveGroundBrush`, `hasOuterZilchBorderRule` |
| `ImguiMapEditor/Brushes/Types/GroundBorderUpdater.cpp` | Neighbor scan, `templateId` cluster merging, optional borders, independent diagonal fallback, `isBorderItemOnAnyBrush` |
| `ImguiMapEditor/Brushes/Types/GroundSpecificCases.cpp` | `SpecificCaseBlock` evaluation (`match_group` counting vs `items_to_match` action targeting, pointer dedup) |
| `ImguiMapEditor/Brushes/Types/OptionalBorderBrush.h/.cpp` | `canDraw()` neighbor/self-optional rules, `applyToTile`, `removeFromTile` |
| `ImguiMapEditor/Services/Autoborder/AutoborderEngine.h/.cpp` | Pure scratch-map planning with local deterministic `std::mt19937` |
| `ImguiMapEditor/Services/Autoborder/AutoborderResolvers.h/.cpp` | `expandByOne`, `getOrCloneTile`, `WallDecorationResolver`, `OptionalBorderResolver`, `EraserResolver` |
| `ImguiMapEditor/Services/Map/GroundFloodFill.h/.cpp` | Bounded 4-connected BFS flood fill (`Ctrl+D`) with undo/redo |
| `ImguiMapEditor/Brushes/BrushDragShapes.h/.cpp` | `Shift`-drag geometric shapes (hollow Wall, filled Square, Redux Circle) + `SpawnRect` drag helpers |
| `ImguiMapEditor/Brushes/BrushFloorBelowOps.h/.cpp` | `Draw on floor below` punch-through (ground placed on `z+1` with `(ox, oy)`, erased on `z`, both floors re-borderized atomically) |
| `ImguiMapEditor/Services/Brushes/BorderLookupService.h/.cpp` | 256-entry lookup wrapper over generated `BorderLookupTable.inc` |
| `ImguiMapEditor/Services/Preview/AutoborderBrushPreviewProvider.h/.cpp` | Live preview sharing `AutoborderEngine::plan()` |
| `ImguiMapEditor/Tests/BrushSmoke*.h` & `AutoborderSmoke*.h` | Headless parity and regression suites |

---

## 4. Build & Test

```powershell
python tools/check_arch.py
python tools/generate_lookup_tables.py --check
.\tools\build.ps1 BrushSmoke AutoborderSmoke -Test
ctest --test-dir build-ninja -LE gl --output-on-failure
```

---

## 5. Summary

The ground brush pipeline keeps ImGui's architectural advantages (pure `AutoborderEngine::plan()`, deterministic local RNG, DI without globals, LZ4 `HistoryManager`) while matching RME Redux across cluster merging, neighbor z-order, optional borders on void/unbrushed tiles, safe erase, cursor-locked `Alt`-replace, independent diagonal fallback, `match_group` specific-case semantics, `Ctrl+D` flood fill, `Shift`-drag geometric shapes, and `Draw on floor below` punch-through.
