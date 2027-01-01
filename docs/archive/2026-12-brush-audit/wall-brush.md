# WallBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Parity Verdict: Partial**

- Core 4-neighbor auto-alignment (`kFullWallLookupTable` / `kHalfWallLookupTable`), real-time batched drag planning (`AutoborderEngine::plan`), weighted randomization, archway pair auto-selection, and door/window state toggling are implemented and pass current smoke tests.
- Five **P0** correctness bugs remain: `WallAlign::Untouchable` is overwritten on rebuild; `WallHateMe` is skipped instead of breaking connection when stacked with a wall; `WallBrush::connectsTo()` unconditionally connects any `WallDecorationBrush` to any wall; `rebuildTile()` deletes duplicate base wall items instead of realigning each; and `selectDoorItem()` ranks locked and unlocked doors identically when `preferLocked == false`, selecting locked doors first in `data/1098`.
- Existing docs diverge from current code: `docs/wall-brush-rme-parity-report.md` claims `WallBrushSmoke` verifies untouchables, hate flags, and redirects, but all three are either silently skipped or masked by the unconditional `WallDecoration` connection bug; conversely, all four hangable/hook bugs reported in `docs/hangables-parity-report.md` are already fixed in current source (only the wall-alignment fallback in `PatternCalculator` and preview-tile self-hooks remain).

### 2. How It Works in RME Redux

- **Class hierarchy & state**: `WallBrush : public TerrainBrush` (`source/brushes/wall/wall_brush.h:19-69`) holds `WallBrushItems items` (`source/brushes/wall/wall_brush_items.h:16-66`) with 17 alignment slots (`WALL_ALIGNMENT_COUNT = 17`), cumulative-chance `WallItem` vectors (`wall_brush_items.cpp:8-20`), `door_items[17]` (`DoorItem{type, id, locked}`), `door_type_map`, and a single `WallBrush* redirect_to` pointer. `WallDecorationBrush` subclasses `WallBrush` (`wall_brush.h:74-83`).
- **Lookup tables**: `WallBrush::init()` (`source/brushes/wall/wall_brush_arrays.cpp:64-69`) populates static `full_border_types[16]` and `half_border_types[16]` using bitmask `N=1, W=2, E=4, S=8` (`half_border_types` masks to `N | W` only: `0 -> Pole`, `N -> Vertical`, `W -> Horizontal`, `N|W -> NW Diagonal`).
- **XML loading**: `WallBrushLoader::load()` (`source/brushes/wall/wall_brush_loader.cpp:69-243`) matches tags with `iequal`, parses `lookid` / `server_lookid` (validating existence), registers `<wall type="...">` items and `<door>` nodes (expanding `"any door"`, `"any window"`, `"any"`), defaults omitted `open=` to `true` for `window`/`any window`/`hatch window` (lines `152-160`), sets `ItemFlag::WallHateMe` from `hate=` (line `197`), warns on missing/non-wall/multiple redirect `<friend>` links (lines `213-239`), and clamps negative chances to `0` (lines `133-136`).
- **Placement & `ALT` click**: `WallBrush::draw()` (`source/brushes/wall/wall_brush.cpp:43-101`). When `*parameter == true` (single-tile `ALT` click from `draw_operations.cpp:399-401` / `drawing_controller.cpp:68-75`), it calls `DoorBrush::switchDoor()` on the first brush door (lines `52-55`) or cycles `findNextWallVariant()` across the `redirect_to` chain (lines `61-70`). Otherwise it calls `TileOperations::cleanWalls(tile, this)` and walks alignments `0..16` across `redirect_to` (lines `73-100`).
- **Neighbor rebuild**: `WallBorderCalculator::doWalls()` (`source/brushes/wall/wall_border_calculator.cpp:36-205`) iterates *every* wall item on the tile (after borders): skips `WallDecorationBrush` items into `items_to_add` (lines `64-68`), checks cardinal neighbors via `hasMatchingWallBrushAtTile()` (`wb == wall_brush` or `friendOf` either way, returning `!hasFlag(ItemFlag::WallHateMe)` on the first matching wall item, lines `16-34`), skips `WALL_UNTOUCHABLE` unchanged (lines `101-104`), keeps matching alignment unchanged, or replaces via two-pass full/half lookup over `redirect_to` (lines `94-199`). Consecutive `WallDecorationBrush` items above a wall are realigned (or erased if the decoration has no item for `bt`, lines `110-138, 175-197`). Selection flags are preserved.
- **Drag modes & preview**: `DrawingController` (`source/rendering/ui/drawing_controller.cpp:59,67-100,310-325`) treats `Shift`-drag as a hollow axis-aligned rectangle outline (`canDrag() == true`, `canSmear() == false`, `wall_brush.h:51-56`). Brush size > 1 paints the perimeter of the footprint (lines `80-94`). `BrushOverlayDrawer` (`source/rendering/drawers/overlays/brush_overlay_drawer.cpp:208-248`) renders the hollow rectangle during `is_dragging_draw`; `AutoborderPreviewManager` (`source/brushes/managers/autoborder_preview_manager.cpp:95-179`) simulates walls on a buffer map with `USE_AUTOMAGIC`.
- **Door interaction & `WallHateMe`**: `DoorBrush::switchDoor()` (`source/brushes/door/door_brush.cpp:62-106`), `canDraw()` (`108-155`), `draw()` (`170-287`), and `undraw()` (`157-168`) match `dt.locked == prefLocked` strictly when closed (`lines 93,140,204,318`), assign `doorID` on house tiles when `AUTO_ASSIGN_DOORID` is set (`lines 227-235`), and call `TileOperations::wallize` on `undraw()` under automagic (`lines 161-163`).
- **Hangables & wall outlines**: `TileOperations::UpdateItemFlags()` (`source/map/tile_operations.cpp:59-64`) caches `TILESTATE_HOOK_SOUTH`/`TILESTATE_HOOK_EAST`. `PatternCalculator::Calculate()` (`source/rendering/utilities/pattern_calculator.h:59-76`) checks `hasHookSouth()`, then `hasHookEast()`, then falls back to `tile->getWall()->getWallAlignment()` (`Horizontal`/`SouthT`/`NorthT` -> `1`; `Vertical`/`WestT`/`EastT` -> `2`).

### 3. How It Works in Tibia ImGui

- **Class & data**: `WallBrush : public BrushBase` (`ImguiMapEditor/Brushes/Types/WallBrush.h:21-168`) is split across `WallBrush.cpp` (421L), `WallBrushRebuild.cpp` (224L), `WallBrushDoor.cpp` (346L), and `WallBrushPreview.cpp` (225L). Storage uses `std::array<WallNode, 17> wallNodes_`, `std::array<std::vector<DoorNode>, 17> doorNodes_`, `itemAlignments_`, `doorNodesByItemId_`, `ownedItemIds_`, `redirectNames_`, `friendNames_`, `wallHateMeItems_`, and epoch-invalidated `redirectBrushesCache_` (`WallBrush.cpp:307-331`). `WallNode` (`Brushes/Data/WallNode.h:18-45`, `.cpp:15-28`) delegates weighted selection to `WeightedSelection::select()` with `items_.front().first` fallback when all weights are `0`.
- **Lookup tables**: `WallLookupService` (`Services/Brushes/WallLookupService.h/.cpp`) includes generated `Services/Brushes/WallLookupTable.inc` (`tools/generate_lookup_tables.py:134-165`), encoding the exact same 16-entry `kFullWallLookupTable` and `kHalfWallLookupTable` as Redux (`N=1, W=2, E=4, S=8`).
- **XML loading**: `BrushXmlReader::parseWallBrush()` (`IO/BrushXmlReaderTypes.cpp:96-101`) delegates to `parseWallLikeBrush<WallBrush>()` (`IO/BrushXmlReaderHelpers.h:205-291`). It clamps negative chance to `0` (`parseChance`, lines `30-33`), skips unknown door types with a warning (`lines 268-273`), expands `"any door"`/`"any window"`/`"any"`, records `hate=` into `wallHateMeItems_` (`lines 233-235`), defaults `open=` to `false` (`line 229`), and stores `<friend>` names into `redirectNames_` / `friendNames_` (order-independent, resolved lazily via registry epoch).
- **Plan-then-apply & real-time drag**: `AutoborderEngine::cpp` registers `WallResolver` (`Services/Autoborder/AutoborderEngine.cpp:99-146`), which matches `BrushType::Wall` (line `102`), expands affected tiles by radius 1 (3x3), clones `expandByOne(affected)` into a `ChunkedMap` scratch map, seeds `registry.getRng()` via `deterministicSeed(intent)` (lines `47-64, 332-334`), calls `placeWallTile()` / `eraseFromTile()`, then calls `rebuildTiles(scratchMap, affected)` unless `Draw && specialAction` (lines `139-144`). `BrushController::continueWallLikeStroke()` (`Brushes/BrushStrokeModes.cpp:104-190`) batches Bresenham line segments + perimeter footprint (`BrushStroke.cpp:152-189`) in a single `applyPlannedIntentWithHistory()` call, providing real-time alignment with atomic undo/redo via `HistoryManager`.
- **Single-click & `ALT`**: `BrushController::applyBrush()` (`Brushes/BrushResolutionOps.cpp:35-43`) passes `specialAction = true` when `Alt` (`Modifiers::Alt == 0x0004 == GLFW_MOD_ALT`, `IBrush.h:108`) is held on a single-tile `WallBrush`. `WallBrush::placeWallTile()` (`WallBrush.cpp:142-175`) cycles `findNextWallVariant()` on the first wall item matching `this` (never switching doors), or removes `ownsItem()` items and inserts `selectWallItem(WallAlign::Horizontal)`.
- **Rebuild & connection rules**: `WallBrush::rebuildTile()` (`WallBrushRebuild.cpp:22-174`) keeps only the first non-decoration matching wall as `baseItem` and queues remaining matching wall items into `duplicateBaseItems` to be erased (lines `35, 47-52, 166-171`). `connectsTo()` (`WallBrushRebuild.cpp:176-202`) checks `this`, unconditional `WallDecoration`, bidirectional `redirectNames_`, and bidirectional `friendNames_`. `tileHasWallGroup()` (`lines 204-222`) skips `wallHateMeItems_` with `continue;` and checks `isWallGroupItem()`. Archway placement in `WallBrushDoor.cpp:111-188` auto-selects first/second archway pillar based on W/E (Horizontal) or N/S (Vertical) neighbors.
- **Preview & input**: `BrushPreviewFactory::createProvider()` (`Services/Preview/BrushPreviewFactory.cpp:94-98`) uses `AutoborderBrushPreviewProvider` (`Services/Preview/AutoborderBrushPreviewProvider.cpp:119-183`), which does not populate `intent.context.brushRegistry`, `clientData`, or `ownerBrushId`. `WallBrush::buildPreviewTiles()` (`WallBrushPreview.cpp:29-223`) is unreferenced dead code. `MapInputController` (`Controllers/MapInputController.cpp:234-266`) supports smear drag only — no `Shift`-drag rectangle outline tool.
- **Hangables & wall outlines**: `ItemDefinitionResolver::applyDatFragment()` (`Services/ItemDefinitionResolver.cpp:236-238`) ORs DAT flags (`enableFlag`) onto OTB/SRV flags (`OtbReader.cpp:52-54`, `SrvReader.cpp:159-165`, `ProtobufToDatConverter.cpp:161-166`). `TileRenderer::queueTile()` (`Rendering/Map/TileRenderer.cpp:150-162, 214-224`), `TileRendererDiagonal.cpp` (`152-163, 198-205`), and `PreviewOverlay::renderItem()` (`Presentation/Overlays/PreviewOverlay.cpp:283-305`) all fall back to `clientData->getItemTypeByServerId()`. `WallOutlineRenderer` (`Rendering/Passes/WallOutlineRenderer.cpp:158-230`) renders yellow wall-connection lines.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| 4-neighbor full/half lookup tables (N=1,W=2,E=4,S=8) | `wall_brush_arrays.cpp:19-68` | `WallLookupTable.inc` via `generate_lookup_tables.py:134-165` | Full | — |
| Weighted random selection & `chance=0` fallback | `wall_brush_items.cpp:35-55` | `WallNode.cpp:15-28` + `WeightedSelection.cpp:6-29` | Full | — |
| Real-time drag rebuild (single undo batch) | `draw_operations.cpp:220-299` | `BrushStrokeModes.cpp:104-190` + `AutoborderEngine.cpp:99-146` | Full | — |
| Multi-tile brush size > 1 paints perimeter | `drawing_controller.cpp:80-94` | `BrushStroke.cpp:152-189` | Full | — |
| `Shift`-drag hollow rectangle wall outline + live preview | `drawing_controller.cpp:59,310-325`, `brush_overlay_drawer.cpp:208-248` | Not implemented (`MapInputController.cpp:234-266`) | Missing | P1 |
| `WallAlign::Untouchable` preserved on rebuild | `wall_border_calculator.cpp:101-104` | Overwritten (`WallBrushRebuild.cpp:91-145`) | Broken | P0 |
| `WallHateMe` breaks neighbor connection | `wall_border_calculator.cpp:22-30` (`!hasFlag`) | Skipped via `continue;` (`WallBrushRebuild.cpp:214-216`) | Broken | P0 |
| Multiple stacked walls preserved & realigned | `wall_border_calculator.cpp:51-204` | Extras erased (`duplicateBaseItems`, `WallBrushRebuild.cpp:35,50-52,166-171`) | Broken | P0 |
| Friend/redirect isolation from unrelated `WallDecoration` | `wall_border_calculator.cpp:22-30` (explicit `friendOf`) | Unconditional `true` (`WallBrushRebuild.cpp:187-189`) | Broken | P0 |
| `selectDoorItem()` lock preference (`preferLocked == false`) | `door_brush.cpp:93,140,204,318` (`dt.locked == prefLocked`) | Rank 3 for both locked & unlocked (`WallBrushDoor.cpp:328-330`) | Broken | P0 |
| `ALT` single-click cycles wall variants | `wall_brush.cpp:61-70` | `WallBrush.cpp:143-166` | Full | — |
| `ALT` single-click switches door/window open state | `wall_brush.cpp:52-55` | Ignored (`WallBrush.cpp:143-166`) | Missing | P1 |
| Fallback slot scan on `placeWallTile()` + no-op guard | Loops `0..16`, returns if `0` (`wall_brush.cpp:76-98`) | `Horizontal` only; always `changed=true` (`WallBrush.cpp:169-174`) | Partial | P1 |
| Redirect chain cycle safety & order-independent resolution | Single `redirect_to` ptr; load-order dependent (`wall_brush_loader.cpp:222-238`) | Cycle-safe DFS + epoch-cached (`WallBrush.h:116-139`, `WallBrush.cpp:307-331`) | Better | Intentional Divergence |
| Archway 2-pillar neighbor auto-orientation | Not implemented | `WallBrushDoor.cpp:111-188` | Better | Intentional Divergence |
| Context picking prefers owning `WallBrush` over `DoorBrush` | Separate menu actions (`brush_selector.cpp:101-134`) | `BrushResolutionDispatch.cpp:220-232`, but `DoorBrush::draw` overwrites `ownerBrushId` (`DoorBrush.cpp:65`, `WallBrushDoor.cpp:68-69,192`) | Partial | P1 |
| Deterministic preview/commit parity | Buffer map w/ unseeded `random()` (`autoborder_preview_manager.cpp:95-179`) | `AutoborderBrushPreviewProvider.cpp:128-134` omits `brushRegistry`/`clientData`/`ownerBrushId`; `const_cast` `markChanged()` on line `153` | Partial | P1 |
| `DoorBrush::undraw()` neighbor rebuild | Calls `wallize` (`door_brush.cpp:161-163`) | `removeDoor()` skips neighbor rebuild (`WallBrushDoor.cpp:213-247`) | Partial | P1 |
| XML `<door>` omitted `open=` default for windows | Defaults `true` (`wall_brush_loader.cpp:152-160`) | Defaults `false` (`BrushXmlReaderHelpers.h:229`) | Broken | P1 |
| XML tag case-insensitivity, `<friend>` warnings, non-wall redirect guard | `iequal` + warnings (`wall_brush_loader.cpp:88,213-239`) | Case-sensitive; silent skips; `parseWallType` defaults unknown to `Pole` (`BrushEnums.cpp:90`) | Partial | P1 |
| Hangable hook flag merging & renderer fallback | Cached `TILESTATE_HOOK_*` (`tile_operations.cpp:59-64`) | `ItemDefinitionResolver.cpp:236-238` + `TileRenderer*.cpp` + `PreviewOverlay.cpp:289-292` | Full | — |
| Hangable wall-alignment fallback (no hook flags) | `pattern_calculator.h:64-73` | Absent (`Utils/PatternCalculator.h:44-50`); `PreviewOverlay` ignores preview-tile hooks (`283-305`) | Missing | P1 |
| `rebuildTile()` no-op dirty guard | Compares/replaces on mismatch (`wall_border_calculator.cpp:105-120`) | Always calls `updateItemVisuals` + `markDirty()` (`WallBrushRebuild.cpp:144-145,173`) | Partial | P2 |
| `collectOwnedItemIds()` includes door items | `getRelatedItems()` includes doors (`wall_brush.cpp:115-120`) | `wallNodes_` only (`WallBrush.cpp:185-197`) | Partial | P2 |
| Dead code & debug logging hygiene | Clean | Dead `WallBrush::buildPreviewTiles` (225L); debug `std::cout` for `(118,27,7)` (`WallBrushRebuild.cpp:69-71,78-80`) | Cleanup | P2 |
| Selection borderize skips `WallDecorationBrush` | Only `wallize`s non-deco walls (`wall_border_calculator.cpp:64-68`) | `SelectionActions.cpp:115-118,196-198` runs `deco->rebuildTile()` | Broken | P0 (tracked in `wall-decoration-brush.md`) |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Pure plan-then-apply pipeline**: `AutoborderEngine::plan()` (`Services/Autoborder/AutoborderEngine.cpp:320-354`) returns a pure `TileDiffList` without mutating `ChunkedMap`, shared by stroke commit and hover preview, with LZ4 undo/redo via `applyPlannedIntentWithHistory()` (`PlannedMutation.cpp:9-35`).
- **Deterministic seeded RNG architecture**: `deterministicSeed(intent)` (`AutoborderEngine.cpp:47-64`) removes Redux's unseeded hover/commit mismatch once `brushRegistry` is passed in preview context.
- **Explicit dependency injection & zero globals**: `WallBrush` receives `BrushRegistry&`, `DrawContext` carries explicit non-owning pointers, and `BrushController` owns `DoorBrush` instances without `g_gui`, `g_brushes`, or `g_settings`.
- **Cycle-safe, order-independent redirects**: `visitWallRedirectChain()` (`WallBrush.h:116-139`) handles multi-hop redirect DAGs and cycles; `redirectBrushesCache_` uses `registry_.getMutationEpoch()` (`WallBrush.cpp:307-331`) so XML load order does not break `<friend>` resolution.
- **Archway 2-pillar orientation**: `WallBrush::applyDoor()` (`WallBrushDoor.cpp:111-188`) auto-pairs left/right or top/bottom archway pillars from neighbors (absent in Redux).
- **Generated lookup tables with CI guard**: `WallLookupTable.inc` is verified by `tools/generate_lookup_tables.py --check` via `tools/check_arch.py`.
- **Single-source-of-truth item metadata**: `ItemDefinitionResolver::applyDatFragment()` (`Services/ItemDefinitionResolver.cpp:236-238`) cleanly ORs OTB/SRV/DAT/Protobuf hook flags in one place.

### 6. What Redux Does Better & Missing Parity Features / Bugs

#### P0 — Critical Correctness Bugs
1. **`WallAlign::Untouchable` overwritten on rebuild** (`ImguiMapEditor/Brushes/Types/WallBrushRebuild.cpp:91-145`): `findAlignmentForItem()` returns `WallAlign::Untouchable`, but `rebuildTile()` never checks it and replaces the item with `fullAlign`/`halfAlign`. Redux preserves it (`wall_border_calculator.cpp:101-104`).
2. **`WallHateMe` fails to break connections when co-located with a wall** (`WallBrushRebuild.cpp:209-221`, `WallBrushPreview.cpp:48-58`): `tileHasWallGroup()` executes `if (wallHateMeItems_.contains(id)) continue;`, continuing to the underlying wall and returning `true`. Redux checks `!hasFlag(ItemFlag::WallHateMe)` on matching wall items (`wall_border_calculator.cpp:22-30`). Note: in `data/1098`, `hate="true"` is only on `<door>` items, and `WallBrushSmoke.cpp:212-220` silently skips hate testing because `stone wall` has 0 hate items.
3. **`WallBrush::connectsTo()` unconditionally returns `true` for any `WallDecorationBrush`** (`WallBrushRebuild.cpp:187-189`): lets unrelated walls (e.g., `stone wall` and `brick wall`) connect across a decorated tile, and lets `WallDecorationBrush::rebuildTile()` match and overwrite base walls when invoked via `BrushStrokeModes.cpp:182` or `SelectionActions.cpp:197`.
4. **`rebuildTile()` deletes stacked secondary walls** (`WallBrushRebuild.cpp:35, 50-52, 166-171`): `duplicateBaseItems` removes every non-first matching wall item on the tile, destroying intentional multi-wall stacking. Redux realigns every wall item independently (`wall_border_calculator.cpp:51-204`).
5. **`selectDoorItem()` picks locked doors when unlocked is requested** (`WallBrushDoor.cpp:328-330`): `(!preferLocked || door.isLocked)` gives rank `3` to both locked and unlocked doors when `preferLocked == false`. Because `stone wall` lists `id="6252" locked="true"` before `id="6253"` (`data/1098/brushes/brushes.xml:2045-2046`), `applyDoor(..., preferLocked=false)` selects the locked door. Redux enforces `dt.locked == prefLocked` (`door_brush.cpp:93,140,204,318`).

#### P1 — High-Impact Parity Gaps & Bugs
1. **Missing `Shift`-drag hollow rectangle wall outline mode**: `MapInputController::onLeftDragStart/onMouseMove/onLeftDragEnd` (`Controllers/MapInputController.cpp:234-273`) only supports smear drag; Redux drags a hollow rectangle with live overlay (`drawing_controller.cpp:59,310-325`, `brush_overlay_drawer.cpp:208-248`).
2. **`ALT` single-click does not toggle doors/windows**: `WallBrush::placeWallTile()` (`WallBrush.cpp:143-166`) only cycles `findNextWallVariant()`, ignoring doors (Redux `wall_brush.cpp:52-55` calls `DoorBrush::switchDoor()`).
3. **`placeWallTile()` only tries `WallAlign::Horizontal` and falsely reports `changed = true`** (`WallBrush.cpp:169-174`): brushes lacking a `Horizontal` item (or malformed `broken wall`) strip existing owned walls and return `changed = true` with no new item. Redux loops `0..16` across redirects (`wall_brush.cpp:76-98`).
4. **`AutoborderBrushPreviewProvider` breaks preview/commit parity & dirties live map**: `buildPreview()` (`Services/Preview/AutoborderBrushPreviewProvider.cpp:128-134`) leaves `brushRegistry`, `clientData`, and `ownerBrushId` null/invalid, bypassing `AutoborderEngine`'s RNG seed (`AutoborderEngine.cpp:332-334`). Line `153` `const_cast`s `map_` into `draw()`, invoking `map.markChanged()` on hover when `autoBorder == false` or brush is `Door`.
5. **`DoorBrush` overwrites wall `ownerBrushId` & skips `undraw()` rebuild**: `DoorBrush::draw()` (`DoorBrush.cpp:65`) passes `DoorBrush`'s `ownerBrushId` to `WallBrush::applyDoor()` (`WallBrushDoor.cpp:68-69,192`), polluting `ownerBrushId` and weakening context-pick resolution. `DoorBrush::undraw()` (`DoorBrush.cpp:69-77`) calls `removeDoor()`, which does not rebuild neighbors under auto-border (Redux `door_brush.cpp:161-163`).
6. **Window `open=` XML default inverted**: `BrushXmlReaderHelpers.h:229` defaults omitted `open=` to `false`; Redux `wall_brush_loader.cpp:152-160` defaults `true` for `window`/`any window`/`hatch window` (72–76 entries per modern version).
7. **Hangables missing wall-alignment fallback & preview self-hook check**: `Utils/PatternCalculator.h:44-50` omits Redux's fallback to `wall->getWallAlignment()` when hook flags are missing (`pattern_calculator.h:64-73`). `PreviewOverlay::renderItem()` (`Presentation/Overlays/PreviewOverlay.cpp:283-305`) only checks `map->getTile(worldPos)` for hooks, ignoring items in `PreviewTileData`.
8. **XML loader validation gaps**: `BrushXmlReaderHelpers.h:205-291` uses case-sensitive tag matching (Redux `iequal`), silently ignores `<friend id="...">` (breaks `rock wall` redirect in 24 ImGui / 35 Redux XML files), does not warn on empty `<friend name="">`, non-wall redirect targets, or duplicate item ownership, and `parseWallType()` (`BrushEnums.cpp:90`) silently maps unknown strings to `WallAlign::Pole`.

#### P2 — Cleanup, Performance & Test Debt
1. **Dead duplicate preview code**: `WallBrush::buildPreviewTiles()` (`WallBrushPreview.cpp:29-223`) has zero callers and carries a `static const WallLookupService`.
2. **Debug `std::cout` left in production**: `WallBrushRebuild.cpp:69-71, 78-80` logs for `(118, 27, 7)` (also `AutoborderSmoke.cpp:117-120`).
3. **Unconditional dirty mark on no-op rebuild**: `WallBrushRebuild.cpp:144-145, 173` calls `updateItemVisuals()` and `tile->markDirty()` even when `replacementId == baseItem->getServerId()` and no decoration changed.
4. **`collectOwnedItemIds()` omits door IDs**: `WallBrush.cpp:185-197` scans only `wallNodes_`, omitting `doorNodes_` (Redux `getRelatedItems()`, `wall_brush.cpp:115-120`).
5. **Minor hygiene & variable shadowing**: unused `<iostream>` / `ClientDataService.h` includes (`WallBrush.cpp:8,17`, `WallBrushRebuild.cpp:8,16`), `pos` shadowed in `WallBrushDoor.cpp:126`.

#### Intentional Divergences — ImGui Better
- Multi-hop cycle-safe `visitWallRedirectChain()` + epoch-cached `redirectBrushesCache_` vs Redux's single `redirect_to` pointer and load-order-sensitive lookup.
- Archway 2-pillar neighbor auto-orientation (`WallBrushDoor.cpp:111-188`).
- Deterministic seeded `AutoborderEngine::plan()` vs Redux's unseeded `random()` inside `WallBorderCalculator` and `AutoborderPreviewManager`.

#### Audit Corrections to Existing Docs
- `docs/wall-brush-rme-parity-report.md`: **inaccurate** on 3 smoke assertions — `WallBrushSmoke::requireUntouchables()` (`Tests/WallBrushSmoke.cpp:170-173`) returns early because 0 `untouchable` entries exist in any XML; `requireRedirectsAndHateFlags()` (`212-220`) silently skips hate flags (`stone wall` has 0) and only passed its redirect assertion because `WallBrush::connectsTo()` unconditionally returns `true` for `mossy wall` (which has no `<friend>` in XML).
- `docs/hangables-parity-report.md`: **stale** — all 4 bugs listed (OTB overwrite, `SecondaryClientData` hook swap, `PreviewOverlay` null-type, `TileRenderer` ground null-type) are already fixed in current code (`ItemDefinitionResolver.cpp:236-238`, `SecondaryClientData.cpp:247-248`, `PreviewOverlay.cpp:289-292`, `TileRenderer.cpp:153-160`, `TileRendererDiagonal.cpp:154-161`).

### 7. Related `data/` & XML Findings

Scan across all **26** ImGui `data/*/brushes/*.xml` and **37** Redux `data/*/brushes/*.xml`:

| Finding | Scope (verified) | Example (`data/1098/brushes/brushes.xml`) | Impact |
| --- | --- | --- | --- |
| `<friend id="..." redirect="true"/>` instead of `name=` | 24 ImGui / 35 Redux hits | `rock wall`, line `2502` | Silently ignored by both editors; `rock wall` never redirects to `plaster wall` |
| `type="wall"` with doodad `<alternate>` body | `1098`+ (identical in Redux) | `broken wall` (`2085-2090`), `broken wall 2` (`2091-2096`) | 0 wall items loaded; `placeWallTile()` strips owned items and reports `changed=true` |
| Window `<door>` omitting `open=` | 72 in `1098` (up to 76 in `1281-1290`) | `stone wall` IDs `1267`/`1268` (`2056, 2073`) | ImGui defaults `isOpen=false`, Redux defaults `isOpen=true` |
| `hate="true"` only on `<door type="any door">` | 8 in `1098`, 10 in `1290-1330`, 0 in `760/800` | `store counter` (`7117-7123`), `fence` (`7157-7164`) | Never tested by `WallBrushSmoke` (uses `stone wall`) |
| `wall type="untouchable"` | 0 in all 26 ImGui & 37 Redux versions | None | `WallBrushSmoke::requireUntouchables()` is a no-op |
| Stray literal `--&gt;` text inside `<brush>` | 20 ImGui / 30 Redux files | `steel bars`, line `7173` | Malformed XML comment remnant (pugixml ignores PCDATA) |
| Multiple `<door>` types reusing same item ID | 10 IDs in `1098` | `wooden wall` `7027/7028`, `plant wall` `6236/6237`, `croft wall` `5278-5283` | `doorNodesByItemId_.try_emplace()` keeps only first type (`door_type_map.try_emplace()` matches) |
| `chance="0"` wall/deco variants | 50–196 per version (196 in `1098`) | `stone wall` `1052/1058` (`2043-2044`) | Intentional: 0% random weight, reachable only via `ALT` variant cycle (matches Redux cumulative logic) |
| Multi-archway definitions per alignment | 8 in `1098`, 18 in `760`, 28 in `800` | `wooden wall` `6882/6884` (`2509-2510`) | Exercised by ImGui archway neighbor auto-pairing |
| Missing `data/1271/brushes/brushes.xml` | ImGui has `tilesets/` only; Redux has full `1271` + 10 extra versions (`1010`–`1077`, `1525-CrystalServer` w/ 175 walls) | `data/1271/` | Incomplete version parity if 12.71+ is loaded |
| `shared_ids` across distinct wall brushes | 0 in `1098` | — | Clean in 1098 |

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**: Fix all 5 P0 bugs (`Untouchable`, `WallHateMe`, `connectsTo` isolation, multi-wall preservation, `selectDoorItem` lock rank); close P1 gaps (`ALT` door toggle, `Shift`-drag hollow rectangle outline, `placeWallTile` fallback & no-op guard, `AutoborderBrushPreviewProvider` deterministic context & const-safety, `DoorBrush` ownership/`undraw` rebuild, window `open=` default, hangable wall-alignment fallback, XML diagnostics); clean P2 debt; replace silently skipped smoke checks with synthetic deterministic tests.
- **Non-Goals**: Do NOT port Redux globals (`g_gui`, `g_brushes`, `g_settings`), wxWidgets classes, or raw owning pointers. Do NOT hand-edit `Services/Brushes/WallLookupTable.inc` (already matches Redux). Do NOT migrate Redux-only data folders (`1010`–`1077`, `1525-CrystalServer`) in this task.

### 2. Cross-Plan Dependencies

- **`wall-decoration-brush.md` (tight coupling)**: Fixing `WallBrush::connectsTo()` (removing unconditional `WallDecoration` match) MUST land together with `WallDecorationBrush` exclusion in `BrushStrokeModes.cpp:181`, `SelectionActions.cpp:115`, and dedicated `WallDecorationResolver` in `AutoborderEngine.cpp`.
- **DoorBrush audit/plan**: `selectDoorItem()` lock-rank fix (`WallBrushDoor.cpp:328-330`), `DoorBrush::draw()` preserving base wall `ownerBrushId`, `DoorBrush::undraw()` neighbor rebuild, and `ALT` door toggling share `WallBrushDoor.cpp` and `DoorBrush.cpp`. Coordinate if `AUTO_ASSIGN_DOORID` house door IDs are added later.
- **XML / Data audit plan**: Fixing `data/1098..1330/brushes/brushes.xml` (`rock wall` `<friend id=>`, `broken wall`/`broken wall 2`, `steel bars` `--&gt;`, and `data/1271/brushes/brushes.xml`) affects brush loading tests across `BrushSmoke`, `AutoborderSmoke`, and `WallBrushSmoke`.
- **Rendering / Preview audit plan**: `PatternCalculator.h` wall-alignment fallback and `PreviewOverlay.cpp` self-hook scan also benefit `RawBrush` and `DoodadBrush` hangables.

### 3. Architecture & Layer Compliance

- Follow `AGENTS.md` layer boundaries: no `Services → UI/Rendering`, no `Rendering → UI/Presentation`, no `Domain → outer layers`, no singletons/globals, no `std::cout` in production code (`spdlog` only).
- Keep all edited/new files `<= 500` lines (`WallBrush.cpp` is 421L, `WallBrushDoor.cpp` is 346L, `WallBrushRebuild.cpp` is 224L, `AutoborderEngine.cpp` is 356L, `BrushStrokeModes.cpp` is 310L, `MapInputController.cpp` is 487L — split rectangle drag helper into a new file `Controllers/WallRectDragHelper.h/.cpp` or `Brushes/Helpers/` and register in `CMakeLists.txt` `*_SOURCES` so `MapInputController.cpp` stays `<= 500` lines).
- Delete `WallBrushPreview.cpp` and remove `Brushes/Types/WallBrushPreview.cpp` from `ImguiMapEditor/CMakeLists.txt` (line `491`) and remove `buildPreviewTiles` declaration from `WallBrush.h:57-60`.
- All mutations must flow through `AutoborderEngine::plan()` + `applyPlannedIntentWithHistory()` (`HistoryManager` before/after snapshots). Do not mutate `ChunkedMap` from `AutoborderBrushPreviewProvider`.

### 4. Ordered Implementation Steps

1. **Fix `WallBrush::selectDoorItem()` lock ranking** (`ImguiMapEditor/Brushes/Types/WallBrushDoor.cpp:314-344`):
   - Change line `328-330` so when `door.isOpen == open`: rank `3` if `open || door.isLocked == preferLocked`, rank `2` if `!open && door.isLocked != preferLocked`, else rank `1` when `door.isOpen != open`.
   - Edge case: `stone wall` closed normal door with `preferLocked=false` must return `6253`, with `preferLocked=true` must return `6252`.
2. **Fix `WallBrush::connectsTo()`, `WallHateMe`, `Untouchable`, multi-wall preservation, and no-op dirty guard** (`ImguiMapEditor/Brushes/Types/WallBrushRebuild.cpp`):
   - Remove lines `187-189` (unconditional `WallDecoration` connection); keep `this`, bidirectional `redirectNames_`, and bidirectional `friendNames_`. (Explicit `<friend>` links connect decorations when desired; `WallBrush::rebuildTile` still updates consecutive `WallDecoration` items stacked *above* a base wall via `updateConsecutiveDecorations()`.)
   - Update `tileHasWallGroup()` (`lines 204-222`) to match Redux `hasMatchingWallBrushAtTile()`: inspect items matching a connected wall brush (`!WallDecoration`); if the matching item is in `wallHateMeItems_`, return `false` immediately (also guard `item`'s own brush's `wallHateMeItems_` or symmetric hate set so hate doors break connections from either neighbor!).
   - Rewrite `rebuildTile()` (`lines 22-174`) to process **each** non-decoration matching wall item independently (removing `duplicateBaseItems` deletion) while advancing over consecutive `WallDecoration` items attached to that wall item.
   - Skip any wall item whose `currentAlignment == WallAlign::Untouchable` unchanged (still advance past its consecutive decorations).
   - Remove debug `std::cout` (`lines 69-71, 78-80`) and unused `#include`s (`ClientDataService.h`, `<iostream>`).
   - Guard `Types::updateItemVisuals()` and `tile->markDirty()` so they execute only when `replacementId != wallItem->getServerId()` or a decoration actually changed.
   - Guard `Door` placement: preserve each base wall item's existing `ownerBrushId` when valid (falling back to `itemBrush`'s ID instead of overwriting with `this` when rebuilding a `friend` wall).
3. **Fix `WallBrush::placeWallTile()`, `ALT` door toggle, and `collectOwnedItemIds()`** (`ImguiMapEditor/Brushes/Types/WallBrush.cpp`):
   - In `placeWallTile()` (`lines 141-175`), when `ctx.specialAction`: scan tile items first; if an item is a brush door (`findDoorForItem(id)` on its owning `WallBrush`), call `ownerWallBrush->switchDoor(...)` (needs `Domain::ChunkedMap&` or return a `{.toggleDoor = true}` flag in `DirectPlacementResult` so `placeWallTile` stays pure on `Tile&` while `WallBrush::draw` / `WallResolver` handles `switchDoor` with `map`!), else cycle `findNextWallVariant()`.
   - When placing a new wall (`lines 168-174`): replace `selectWallItem(WallAlign::Horizontal)` with a loop over `0 .. kWallAlignCount - 1` (same order as Redux `wall_brush.cpp:87-92`), returning `{.changed = false, .requiresRebuild = false}` (without erasing existing walls) if `itemId == 0`.
   - In `collectOwnedItemIds()` (`lines 185-197`), also append deduplicated IDs from `doorNodes_`.
   - Remove unused `<iostream>` and `ClientDataService.h`.
4. **Fix `DoorBrush` ownership & `undraw()` rebuild** (`ImguiMapEditor/Brushes/Types/DoorBrush.cpp`, `WallBrushDoor.cpp`):
   - In `WallBrush::applyDoor()` (`WallBrushDoor.cpp:64-69, 190-192`), preserve `baseWallItem->getOwnerBrushId()` if it resolves to a `WallBrush` (fallback to `registry_.getBrushId(this)`), instead of overwriting it with `DoorBrush`'s `ownerBrushId`.
   - In `DoorBrush::undraw()` (`DoorBrush.cpp:69-77`), call `wallBrush->rebuildAround(map, tile->getPosition())` after `removeDoor()` when auto-border is enabled (or pass `ctx` / route via `BrushController::eraseRecordedPosition` when `BrushType::Door`).
   - Rename inner shadowing `pos` in `WallBrushDoor.cpp:126`.
5. **Fix `AutoborderBrushPreviewProvider` deterministic context & const-safety** (`ImguiMapEditor/Services/Preview/AutoborderBrushPreviewProvider.h/.cpp`, `BrushPreviewFactory.h/.cpp`):
   - Inject optional `Brushes::BrushRegistry*` (and `ClientDataService*`) via constructor / `BrushPreviewFactory::createProvider()` (no globals). Set `intent.context.brushRegistry`, `intent.context.clientData`, and `intent.context.ownerBrushId` in `buildPreview()` (`lines 128-134`) so `AutoborderEngine::plan()` seeds RNG identically to `BrushController`.
   - Replace the `const_cast<ChunkedMap&>(*map_)` direct-draw path (`line 153`) with a read-only `Domain::ChunkedMap` scratch clone (containing `tempTile` + 3x3 neighbor tiles) so hover preview never calls `map.markChanged()` on the live map.
   - Note: `BrushPreviewFactory` call sites (`SessionWiringService.cpp`, `BrushController.cpp`, tests) pass `registry_`; keep default `nullptr` only where tests omit it, and update `AutoborderSmoke`.
6. **Add `Shift`-drag hollow rectangle wall outline mode**:
   - Create `ImguiMapEditor/Brushes/Helpers/WallRectOutline.h` (pure helper `computeWallRectOutline(start, end) -> std::vector<Domain::Position>` returning perimeter tiles of `[minX..maxX] x [minY..maxY]` at `start.z`; header-only, no new `.cpp` needed, or add `.cpp` to `CMakeLists.txt`).
   - Extend `MapInputController` (`Controllers/MapInputController.h/.cpp`): when `brush_controller_->getCurrentBrush()->getType() == BrushType::Wall` and `(mods & GLFW_MOD_SHIFT) != 0` on `onLeftDragStart`, enter `is_wall_rect_dragging_` mode, record `wall_rect_start_`, feed live preview tiles via `PreviewService` (or a dedicated `WallRectPreviewProvider` calling `AutoborderEngine::plan()`), and commit once via `BrushController::applyPositionsBatch(positions, modifiers, eraseMode)` on `onLeftDragEnd` (one atomic `HistoryManager` entry).
   - Keep `MapInputController.cpp` `<= 500` lines by placing the small orchestration helper in `Controllers/WallRectDragHelper.h/.cpp` (add to `CMakeLists.txt`).
7. **Fix XML loader window `open=` default & diagnostics** (`ImguiMapEditor/IO/BrushXmlReaderHelpers.h`, `Brushes/Enums/BrushEnums.cpp`):
   - In `parseWallLikeBrush()` (`BrushXmlReaderHelpers.h:228-235`): when `doorNode.attribute("open")` is absent, default `isOpen = true` if `typeStr` is `"window"`, `"any window"`, `"hatch window"`, or `"hatch_window"`; otherwise log a warning and skip (matching Redux `wall_brush_loader.cpp:152-160`).
   - Use case-insensitive tag comparison helper (`iequal`) for `<wall>`, `<item>`, `<door>`, `<friend>` (`BrushXmlReaderHelpers.h:212-288`).
   - Warn on empty `<friend name="">` (or `<friend id="...">` hint), non-wall redirect targets, multiple redirects, and duplicate item ownership across distinct brushes (check via `registry.getBrushesForItem(itemId)`).
   - Return `std::optional<WallAlign>` from `parseWallType()` (or keep wrapper and add `tryParseWallType`) so unknown wall types are warned and skipped instead of silently registering under `WallAlign::Pole`.
8. **Add hangable wall-alignment fallback & preview self-hook scan**:
   - In `ImguiMapEditor/Utils/PatternCalculator.h:18-50`, add `uint8_t fallback_wall_pattern = 0;` (or `bool` flags) to `MapPatternContext` so `Domain`/`Rendering` callers can pass `1` for horizontal/south-T/north-T walls and `2` for vertical/west-T/east-T walls when `hook_south` and `hook_east` are false (matching Redux `pattern_calculator.h:64-73`). Do NOT include `Brushes/` inside `Utils/` — resolve alignment at call sites via `ItemType`/optional callback or cached wall alignment.
   - In `ImguiMapEditor/Presentation/Overlays/PreviewOverlay.cpp:283-305`, check hooks on `tile.items` (`PreviewTileData`) *in addition to* `map->getTile(worldPos)` so previewing a wall+hangable stack renders the hooked sprite.
9. **Remove dead `WallBrush::buildPreviewTiles()`**:
   - Delete `ImguiMapEditor/Brushes/Types/WallBrushPreview.cpp`, remove it from `ImguiMapEditor/CMakeLists.txt:491`, and remove its declaration from `WallBrush.h:57-60`.

### 5. Data / XML Updates

- Coordinate with the data/XML maintenance task (do not mix into C++ commit unless approved):
  1. `data/*/brushes/brushes.xml` (24 ImGui files incl. `1098/brushes/brushes.xml:2502`): change `<friend id="plaster wall" redirect="true" />` -> `<friend name="plaster wall" redirect="true" />`.
  2. `data/1098/brushes/brushes.xml:2085-2096` (and matching versions): fix `broken wall` / `broken wall 2` from `type="wall"` to `type="doodad"` (matching their `<alternate>` body and `draggable`/`on_blocking`/`thickness` attributes).
  3. `data/*/brushes/brushes.xml` (20 ImGui files incl. `1098:7173`): remove stray `--&gt;` in `steel bars`.
  4. Verify `data/1271/brushes/brushes.xml` gap vs Redux `data/1271/` if 12.71 support is required.

### 6. Verification & Test Plan

- **Architecture guard**: `python tools/check_arch.py` (verifies forbidden includes, `<= 500` lines, `CMakeLists.txt` completeness, `WallLookupTable.inc` freshness via `generate_lookup_tables.py --check`, `AGENTS.md <= 22 KB`).
- **Build & CTest targets**:
  - `.\tools\build.ps1 TibiaMapEditorCore`
  - `.\tools\build.ps1 WallBrushSmoke -Test`
  - `.\tools\build.ps1 AutoborderSmoke -Test`
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 ItemDatabaseResolverTest -Test`
  - `ctest --test-dir build-ninja -LE gl --output-on-failure`
- **Concrete `require(...)` cases to add/fix in `Tests/WallBrushSmoke.cpp`** (use synthetic registered `WallBrush`es where XML lacks data so zero tests silently skip!):
  1. `Untouchable` preserved: synthetic `WallBrush` with a `WallAlign::Untouchable` item next to a `Vertical` wall; `rebuildAround()` must leave the `Untouchable` item ID unchanged.
  2. `WallHateMe` co-located with a wall: test both `fence`/`store counter` hate doors (`1539-1542`, `1634-1637`) AND a synthetic tile containing `[stoneWall, hateDoorItem]`; rebuilding the neighbor must NOT connect to that tile.
  3. `connectsTo()` isolation: `stone wall` tile adjacent to `brick wall` tile holding `mossy wall` decoration; rebuilding `stone wall` must NOT connect to the `brick wall` tile.
  4. Multi-wall stacking preserved: tile with two non-decoration `stone wall` items; `rebuildTile()` must retain count `== 2` and align both.
  5. Door lock preference: on `stone wall`, `getDoorItemForAlign(WallAlign::Horizontal, DoorType::Normal, false, false)` must return `6253` (unlocked), and `preferLocked = true` must return `6252` (locked).
  6. `ALT` door toggle: `applyBrush(pos, Modifiers::Alt)` on a closed door (`6253`) switches it to open (`6254`).
  7. `placeWallTile()` non-Horizontal fallback & empty brush: `Pole`-only synthetic wall places its `Pole` item; empty wall (`0` items) leaves existing tile untouched and returns `changed == false`.
  8. `DoorBrush` ownership & `undraw()` rebuild: painting a door on `stone wall` keeps `ownerBrushId == stoneWallId`; `undraw()` removes the door and restores wall + neighbor alignment.
  9. Window `open=` default: parsing `<door id="1267" type="window" />` via `BrushXmlReader` produces `isOpen == true`.
  10. `Shift`-drag rectangle outline: `computeWallRectOutline({10,10,7}, {13,12,7})` produces exactly `10` perimeter tiles and excludes interior `{11,11,7}`, `{12,11,7}`.
  11. Preview/commit parity & no dirty side effect in `AutoborderSmoke.cpp`: verify `AutoborderBrushPreviewProvider` with `registry` matches committed tile IDs and does not call `map.markChanged()` on hover (for both `autoBorder=true`, `autoBorder=false`, and `DoorBrush`).
  12. `collectOwnedItemIds()` includes `stone wall` door IDs (`6252`, `6253`, `6254`, `6265`, etc.).

### 7. Definition of Done

- [ ] All 5 P0 bugs fixed (`Untouchable`, `WallHateMe`, `connectsTo` isolation, multi-wall preservation, `selectDoorItem` lock rank).
- [ ] All 8 P1 gaps addressed (`Shift`-drag rect outline, `ALT` door toggle, `placeWallTile` fallback/no-op guard, preview context & const-safety, `DoorBrush` ownership/`undraw` rebuild, window `open=` default, hangable fallback/self-hooks, XML loader warnings/case-insensitivity).
- [ ] Dead `WallBrushPreview.cpp` removed from disk and `CMakeLists.txt`; debug `std::cout` removed from `WallBrushRebuild.cpp` and `AutoborderSmoke.cpp`.
- [ ] `collectOwnedItemIds()` includes door IDs; no-op `rebuildTile()` skips `markDirty()`.
- [ ] Zero silently skipped assertions in `WallBrushSmoke.cpp`; all 12 new/fixed `require(...)` cases pass.
- [ ] `python tools/check_arch.py` exits 0 (all files `<= 500` lines, lookup tables clean, `AGENTS.md <= 22 KB`).
- [ ] `WallBrushSmoke`, `AutoborderSmoke`, `BrushSmoke`, `ItemDatabaseResolverTest`, and `ctest --test-dir build-ninja -LE gl --output-on-failure` pass.
