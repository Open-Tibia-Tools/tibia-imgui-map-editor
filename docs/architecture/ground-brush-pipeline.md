---
status: active
doc_kind: architecture
layer: [Brushes, Services]
owner: Brushes
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "RME Redux"
test_targets: [BrushSmoke, AutoborderSmoke]
---

# Ground Brush & Auto-Border Pipeline

Current architecture and RME Redux parity contract for ground placement, auto-bordering, flood fill, and deterministic previews.

---

## 1. RME Redux Reference Contract

1. Resolve the footprint (`tilesToDraw`) and 1-tile ring (`tilesToBorder`).
2. Snapshot before state, clean existing borders on drawn tiles, place ground item + brush ID.
3. Re-borderize affected tiles:
   - Inner cluster uses neighbor brush z-order.
   - Outer border applies when center z-order < neighbor z-order and neighbor defines an outer rule.
   - Empty/zilch neighbors use `z = -1000`.
   - Optional borders (mountain/gravel) use max z-order; friend/enemy rules suppress normal borders between friends.
   - Diagonal fallback emits each available orthogonal side (`h1`, `h2`) independently.
   - Specific cases count both `match_group` and `items_to_match`, while replace/delete targets `items_to_match` when non-empty (preserving group-matched borders in combined rules such as `frozen mud`).

---

## 2. Current ImGui Pipeline

### 2.1 Pure Plan-Then-Apply Stroke Flow

```text
User clicks/drags ground brush
  -> BrushController (BrushStrokeSession.cpp / BrushTileExecutor.cpp)
    -> AutoborderEngine::planInto(map, intent, ...)   [scratch-map clone, pure/no mutation]
      1. GroundResolver::expandAffectedPositions() -> 3x3 ring around footprint
      2. Clone read region into scratch ChunkedMap
      3. GroundResolver::applyIntent() -> placeGroundTile() / eraseFromTile()
      4. GroundResolver::resolve() -> rebuildTile() for every affected tile
      5. Emit TileDiffList (only changed tiles)
    -> applyPlannedIntentWithHistory() -> HistoryManager snapshots + applies diffs
```

### 2.2 Flood Fill (`Ctrl+D`)

- Hotkey action `FLOOD_FILL_GROUND` (`data/hotkeys.toml`, `HotkeyRegistry`, `HotkeyController`) routes through `ImguiMapEditor/Services/Map/GroundFloodFill.h` / `.cpp`:
  - Bounded 4-connected BFS (radius 256, default `max_tiles = 16384`, flat visited grid, sets `capped = true` with warning on truncation).
  - Ignores clicking on the same ground brush or unbrushed raw ground.
  - Uses `AutoborderEngine::planInto()` when `autoBorder` is enabled, direct `placeGroundTile()` when disabled, committed as a single `HistoryManager` operation.

### 2.3 Resolvers (`AutoborderEngine.cpp` & `AutoborderResolvers.cpp`)

Priority order:
1. `WallDecorationResolver` (placed before `WallResolver`)
2. `WallResolver`
3. `GroundResolver`
4. `CarpetResolver` (rebuilds all distinct `CarpetBrush*` on affected tiles for cross-brush replace)
5. `TableResolver`
6. `OptionalBorderResolver`
7. `EraserResolver` (preserves non-empty metadata tiles: flags, houses, exits, waypoints, spawns, creatures, and zone stores)

### 2.4 Border Calculation (`GroundBorderUpdater.cpp` & `GroundSpecificCaseMatcher.cpp`)

- **Cluster merging**: `appendCluster()` merges by `templateId` (not `BorderBlock*` pointer), using `std::max` z-order while preserving `-1000` for zilch.
- **Inner cluster z-order**: uses `neighborBrush->getZOrder()`.
- **Optional borders on void & unbrushed tiles**:
  - `hasOuterZilchBorderRule()` includes `optionalBorder_.has_value()`.
  - Void tiles with `optional_border` receive optional borders from adjacent optional ground brushes and clear stale `optional_border` flags when removed.
  - Unbrushed ground tiles can receive optional borders when `!tile.hasOptionalBorder()`.
- **Multi-brush border detection**: checks every brush registered for an item ID (no early return on the first `GroundBrush`).
- **Diagonal fallback**: emits each available orthogonal side (`h1`, `h2`) independently when a diagonal edge item is missing.
- **Safe `GroundBrush::eraseFromTile()`**: removes only ground and `optional_border_brush_id` owned by that brush.
- **Cursor-locked `Alt`-replace**: locks `altReplace` (`emptyOnly`, brushed `replaceBrush`, or unbrushed `replaceRawGroundId`) at stroke start, shared by `GroundBrush` and ground-type `RawBrush`.
- **Specific cases (`GroundSpecificCaseMatcher.cpp`)**:
  - Skips rules with `getRequiredMatchCount() == 0`.
  - Deduplicates matched `Domain::Item*` pointers and work items by pointer.
  - Counts `match_group` + `items_to_match`; targets `items_to_match` only in replace/delete loops when non-empty (exact Redux parity for `frozen mud`), falling back to `match_group` only for `match_group`-only rules.
  - `ImguiMapEditor/Brushes/Xml/BrushXmlReaderHelpers.h` clears `matchGroup_` on `<match_item>` (not on `<match_border>`).

### 2.5 Preview Pipeline

- `AutoborderBrushPreviewProvider` passes `brushRegistry`, `ownerBrushId`, `clientData`, `modifiers`, and `altReplace` into `AutoborderEngine::planInto()`, keeping preview and commit pixel-identical even for randomized ground brushes and `Alt`-replace.

---

## 3. File Ownership Map

| File | Responsibility |
| --- | --- |
| `ImguiMapEditor/Brushes/Types/GroundBrush.h` | Core ground brush declarations (`placeGroundTile`, safe `eraseFromTile`, `rebuildTile`, `resolveGroundBrush`, `hasOuterZilchBorderRule`) |
| `ImguiMapEditor/Brushes/Types/GroundBorderUpdater.cpp` | Neighbor scan, `templateId` cluster merging, optional borders, independent diagonal fallback |
| `ImguiMapEditor/Brushes/Types/GroundSpecificCaseMatcher.cpp` | `SpecificCaseBlock` evaluation (`match_group` counting vs `items_to_match` action targeting, pointer dedup) |
| `ImguiMapEditor/Brushes/Types/OptionalBorderBrush.h` | `canDraw()` neighbor/self-optional rules, `applyToTile`, `removeFromTile` |
| `ImguiMapEditor/Services/Autoborder/AutoborderEngine.h` | Pure scratch-map planning with local deterministic RNG |
| `ImguiMapEditor/Services/Autoborder/AutoborderResolvers.h` | `WallDecorationResolver`, `OptionalBorderResolver`, `EraserResolver` |
| `ImguiMapEditor/Services/Map/GroundFloodFill.h` | Bounded 4-connected BFS flood fill (`Ctrl+D`) with undo/redo |
| `ImguiMapEditor/Brushes/BrushDragShapes.h` | `Shift`-drag geometric shapes (hollow Wall, filled Square, Circle) and `SpawnRect` helpers |
| `ImguiMapEditor/Brushes/BrushFloorBelowOps.h` | `Draw on floor below` punch-through (ground on `z+1`, erased on `z`, atomic re-borderize) |
| `ImguiMapEditor/Services/Brushes/BorderLookupService.h` | 256-entry wrapper over generated `BorderLookupTable.inc` |
| `ImguiMapEditor/Services/Preview/AutoborderBrushPreviewProvider.h` | Live preview sharing `AutoborderEngine::planInto()` |

---

## 4. Verification

```powershell
python -B tools/check_arch.py
python -B tools/generate_lookup_tables.py --check
.\tools\build.ps1 BrushSmoke AutoborderSmoke -Test
ctest --test-dir build-ninja -LE gpu --output-on-failure
```
