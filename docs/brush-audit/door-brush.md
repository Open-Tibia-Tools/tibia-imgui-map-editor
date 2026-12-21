# DoorBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Verdict: Partial** (core 8-variant placement, wall alignment matching, `switchDoor`, `canDraw`/`draw`/`undraw`, context-menu toggling, and undo/redo work, but a P0 ranking bug breaks unlocked `Normal` door placement/switching, `DoorBrush` preview calls `map.markChanged()` — setting `has_changes_` and bumping `revision_` — with no invalid-tile feedback, and `DoorBrush` stamps its own `ownerBrushId` onto wall items including after erase).

- **Critical bugs (P0 = 3)**: `WallBrush::selectDoorItem` returns locked normal doors when `preferLocked == false`; `AutoborderBrushPreviewProvider::buildPreview()` calls `DoorBrush::draw` via `const_cast` (triggering `map.markChanged()` on hover) with no `canDraw`/fallback/red tint; `WallBrush::applyDoor` / `removeDoor` stamp and retain `DoorBrush`'s `ownerBrushId` on wall items so erased doors still resolve as `BrushType::Door`.
- **Missing parity / defects (P1 = 8, P2 = 6)**: No `Alt` open/close toggle on existing open doors, no `AUTO_ASSIGN_DOORID` / `getEmptyDoorID()`, no-op clicks create empty undo entries, missing decoration entries are deleted instead of preserved, `WallHateMe` is per-brush rather than per-item, `highlight_locked_doors` ignores instance `actionId`/`uniqueId`/`doorId` and has no padlock overlay, context menu enables Switch Door on non-brush doors, no Hatch Window button in Ribbon, and misleading `Size` controls remain visible for `DoorBrush`.
- **ImGui strengths to preserve**: Double-archway alternation, plain-wall-first corner selection, non-scrambling neighbor placement, door preservation during `WallBrush::rebuildTile`, consecutive decoration sync, `HistoryManager` undo/redo on `switchDoorAt`, `forEachDoorTogglePair` feeding in-game preview, and explicit DI with zero globals.

### 2. How It Works in RME Redux

- **Class & 8 variants**: `DoorBrush` (`source/brushes/door/door_brush.h:10-36`, `door_brush.cpp:23-60`) stores `DoorType doortype` from `enum DoorType` (`source/brushes/brush_enums.h:86-96`): `WALL_UNDEFINED`, `WALL_ARCHWAY`, `WALL_DOOR_NORMAL`, `WALL_DOOR_LOCKED`, `WALL_DOOR_QUEST`, `WALL_DOOR_MAGIC`, `WALL_DOOR_NORMAL_ALT`, `WALL_WINDOW`, `WALL_HATCH_WINDOW`. `oneSizeFitsAll()` returns `true` (`door_brush.h:24-26`). Eight raw instances live on `g_brush_manager` (`source/brushes/managers/brush_manager.h:141-148`, `brush_manager.cpp:49-56`).
- **XML loading & flags**: `WallBrushLoader::load` (`source/brushes/wall/wall_brush_loader.cpp:40-65, 139-211`) parses `<door id="..." type="..." open="..." locked="..." hate="..."/>` inside `<wall type="...">`. Shortcuts `"any door"`, `"any window"`, `"any"` expand via `addAllDoors`/`addAllWindows` (`:53-65, 177-184, 202-207`). Sets item-definition flags `IsWall`, `IsBrushDoor`, `WallHateMe`, `IsOpen`, `IsLocked`, and `BorderAlignment` (`:194-200`). Non-window doors missing `open` emit a warning and are skipped (`:152-160`; note `"hatch_window"` is omitted from the exemption string list). Cross-brush duplicate door IDs fail loading (`:168-171`). `WallBrushItems::addDoorItem` stores `door_type_map.try_emplace(id, type)` (`source/brushes/wall/wall_brush_items.cpp:22-33`).
- **`canDraw`**: `DoorBrush::canDraw` (`door_brush.cpp:108-155`) checks `tile->getWall()` (`source/map/tile.cpp:470-474`, first `isWall()` item), walks the `redirect_to` chain with cycle guard, and prefers `IsOpen == (item->isBrushDoor() && item->isOpen())` and `(open || dt.locked == g_gui.HasDoorLocked())`, falling back to any door of `doortype` on that alignment.
- **`draw`**: `DoorBrush::draw` (`door_brush.cpp:170-287`) scans `tile->items` for the first `isWall()` with a `WallBrush*`, resolves `open` with `Alt` toggle semantics (`:188-191`: `parameter` is `bool alt`; if `alt` and item is already a brush door, sets `open = !item->isOpen()`), matches `open || dt.locked == prefLocked` (`:204`), transforms via `TileOperations::transformItem` (`source/map/tile_operations.cpp:222-240`), auto-assigns `door->setDoorID(house->getEmptyDoorID())` when `AUTO_ASSIGN_DOORID` is enabled and `tile->isHouseTile()` (`door_brush.cpp:227-235`; `house.cpp:223-242` scans 1..255, returning `255` if full; `Door::isRealDoor()` in `complexitem.cpp:112-127` excludes archway/window/hatch), then transforms consecutive `WallDecorationBrush` items above it, leaving them intact if no matching door exists (`door_brush.cpp:238-284`).
- **`undraw`**: `DoorBrush::undraw` (`door_brush.cpp:157-168`) calls `item->getWallBrush()->draw(map, tile, nullptr)`, runs `TileOperations::wallize(tile, map)` if `USE_AUTOMAGIC`, and calls `TileOperations::update(tile)`.
- **Stroke & neighbor wallize**: `DrawingController::HandleClick` and `HandleDrag` (`source/rendering/ui/drawing_controller.cpp:101-116, 221-240`) pass `tilestodraw = {pos}` and 4 cardinal neighbors in `tilestoborder`. `HandleDrag` skips `editor.draw`/`undraw` when `!brush->canDraw(...)` (`:222`). `draw_operations.cpp:557-603` commits the batch and runs `TileOperations::wallize` on `tilestoborder` when `USE_AUTOMAGIC`.
- **`switchDoor` & locked preference**: `DoorBrush::switchDoor(Item*)` (`door_brush.cpp:62-106`) flips `!item->isOpen()` within `wb->items.getDoorItems(wall_alignment)` (does **not** follow `redirect_to` or update decorations). Line `93` uses `if (!new_open || dt.locked == prefLocked)` (an inverted check relative to `draw`: closing accepts the first closed entry, opening checks `dt.locked`). `draw_locked_doors` is a boolean on `BrushManager` (`brush_manager.h:121-124, 172`, `brush_manager.cpp:418-421`), toggled by `"Lock Doors (Shift)"` checkbox in `tool_options_surface.cpp:239, 399, 826-829` (Shift key itself is **not** bound to `SetDoorLocked`; Shift only triggers drag-line mode in `drawing_controller.cpp:59`). Persisted as `Config::DRAW_LOCKED_DOOR` (`source/app/settings.cpp:382`).
- **Preview**: `brush_overlay_drawer.cpp:442-457` checks `valid = door_brush->canDraw(&editor.map, pos)`, selects `getDoorItemId` or `getFallbackDoorItemId` (`door_brush.cpp:289-353`), renders the door sprite tinted white `(255,255,255,160)` when valid or red `(255,64,64,160)` when invalid, plus tile outline.
- **Context menu, selection, & rotate**: `tile_context_menu_model.h:112-114, 159-162` shows `OpenDoor`/`CloseDoor` for `item.is_door` and `SelectDoor` for `is_brush_door && has_door_brush`. `item_context_actions.cpp:61-63, 70-72` exposes both in Tile Properties. `popup_action_handler.cpp:138-162` (`SwitchDoor`) and `:81-125` (`RotateItemAt`, preferring brush doors over rotatable items) wrap `DoorBrush::switchDoor` in `ACTION_SWITCHDOOR`. `selection_operations.cpp:48-51` also toggles selected brush doors on selection rotate. `brush_selector.cpp:101-116` selects `item->getDoorBrush()` while preserving brush size.
- **Locked door indicator overlay**: `Item::isLocked()` (`source/game/item.cpp:204-212`) checks instance `actionId != 0 || uniqueId != 0 || door->getDoorID() != 0`. `map_overlay_collector.cpp:225-236` collects doors by `BorderAlignment`, and `door_indicator_drawer.cpp:14-71` draws red `ICON_LOCK` / green `ICON_LOCK_OPEN` padlocks at west border (`WALL_HORIZONTAL`), north border (`WALL_VERTICAL`), or tile center.
- **Wall rebuild interaction**: `WallBorderCalculator::hasMatchingWallBrushAtTile` (`source/brushes/wall/wall_border_calculator.cpp:16-34`) checks global `ItemFlag::WallHateMe` across all brushes. `doWalls` (`:36-205`) replaces any door whose alignment differs from the recalculated `bt` with `getRandomWallId(bt)` (`:140-169`), destroying the door.

### 3. How It Works in Tibia ImGui

- **Class & 8 variants**: `DoorBrush` (`ImguiMapEditor/Brushes/Types/DoorBrush.h:11-35`, `DoorBrush.cpp:1-140`) holds `DoorType doorType_`, `BrushRegistry &registry_`, and `bool open_ = false`. `BrushController::setBrushRegistry` (`Brushes/BrushController.cpp:61-85`) creates 8 `std::unique_ptr<DoorBrush>` instances (`Normal`, `NormalAlt`, `Locked`, `Quest`, `Magic`, `Archway`, `Window`, `HatchWindow`), all with `lookId = 0`, and registers them as external brushes. `BrushDoorOps.cpp:12-62, 171-194` provides `activate*DoorBrush()` and `getDoorBrushForType(DoorType)` (with fallback from `NormalAlt` -> `Normal`, `HatchWindow` -> `Window`).
- **Enum & XML parsing**: `DoorType` (`Brushes/Enums/BrushEnums.h:100-110`) and sorted `parseDoorType` (`BrushEnums.cpp:97-114`) support all 8 types including both `"hatch window"` and `"hatch_window"`. `parseWallLikeBrush` (`IO/BrushXmlReaderHelpers.h:222-275`) expands `"any door"`, `"any window"`, `"any"`, defaults missing `open` to `false` silently (`:229`), and records `hate="true"` per-brush via `brush->addWallHateMeItem(itemId)` (`:233-235`). `WallBrush::addDoorItem` (`Brushes/Types/WallBrush.cpp:229-241`) indexes `doorNodesByItemId_.try_emplace(itemId, door)`, `itemAlignments_`, `ownedItemIds_`, and `registry_.registerItemBinding(itemId, this)`.
- **`canDraw`/`draw`/`undraw`**:
  - `DoorBrush::canDraw` (`DoorBrush.cpp:39-50`) delegates to `findWallBrush(tile)` (`:104-138`, first non-`WallDecoration` `WallBrush`, fallback to decoration) and checks `wallBrush->canApplyDoor(*tile, doorType_, open, false || true)` (`WallBrushDoor.cpp:38-62`).
  - `DoorBrush::draw` (`DoorBrush.cpp:52-67`) sets `open = ((ctx.modifiers & Modifiers::Alt) != 0) || open_ || resolveDoorOpenState(...)`, `lockedPref = ctx.brushSettings && ctx.brushSettings->getLockDoors()`, and calls `wallBrush->applyDoor(map, *tile, doorType_, open, doorType_ == DoorType::Locked || lockedPref, ctx.ownerBrushId)` (`WallBrushDoor.cpp:64-211`).
  - `WallBrush::applyDoor` prefers a plain wall item before an already-door item (`WallBrushDoor.cpp:70-95`), alternates 2+ `Archway` entries against adjacent horizontal/vertical neighbors (`:111-188`), calls `Types::updateItemVisuals(*baseWallItem, registry_, ..., resolvedOwnerBrushId)` (`:190-192`), updates consecutive `WallDecoration` items (`:194-206`), marks tile dirty and calls `map.markChanged()` (`:208-209`). **If a decoration lacks a matching door/wall item, `WallBrush::updateConsecutiveDecorations` (`WallBrush.cpp:72-89`) deletes it.**
  - `DoorBrush::undraw` (`DoorBrush.cpp:69-77`) calls `wallBrush->removeDoor(map, *tile)` (`WallBrushDoor.cpp:213-247`), replacing the door with `selectWallItem(alignment)` while keeping `targetItem->getOwnerBrushId()` (`:232-235`).
- **Door selection (`selectDoorItem`)**: `WallBrush::selectDoorItem` (`WallBrushDoor.cpp:314-344`) traverses `visitWallRedirectChain` (`WallBrush.h:116-139`) with cycle guard. Line `328-330` ranks matches as:
  `rank = (door.isOpen == open) ? ((!preferLocked || door.isLocked) ? 3 : 2) : 1`.
  **Bug**: When `preferLocked == false`, `!preferLocked` is always `true`, so the first closed entry (often `locked="true"` in XML!) receives `rank = 3` and returns immediately.
- **Stroke & history**: `BrushController::getActionFamily()` maps `BrushType::Door` to `BrushActionFamily::DoorLike` (`BrushStroke.cpp:125-126`), forced to single tile `{center}` (`:148-151`) with Bresenham drag (`BrushStrokeModes.cpp:192-212`). Because `AutoborderEngine` (`Services/Autoborder/AutoborderEngine.cpp:294-299`) has no `DoorResolver`, `paintRecordedPosition` / `eraseRecordedPosition` (`BrushStroke.cpp:227-242, 306-325`) fall through to `recordTileAndNeighborsBefore`, insert `pos` into `paintedPositions_` unconditionally, call `paintTileDirect` / `undraw`, and return `true` even on no-op tiles. `BrushController::switchDoorAt` (`BrushDoorOps.cpp:75-102`) records tile+neighbors before, calls `WallBrush::switchDoor` (`WallBrushDoor.cpp:249-293`), cancels history on failure, and calls `notifyTilesMutated({pos})`.
- **Preview & UI**:
  - `BrushPreviewFactory::createProvider` (`Services/Preview/BrushPreviewFactory.cpp:112-115`) wraps `DoorBrush` in `AutoborderBrushPreviewProvider` (`Services/Preview/AutoborderBrushPreviewProvider.cpp:136-163`), which takes `useDirectDraw`, clones the entire existing tile, calls `draw(const_cast<ChunkedMap&>(*map_), &tempTile, intent.context)` without checking `canDraw`, appends every item on the tile, ignores `Alt`, and never shows a fallback or red invalid tint.
  - `BrushSettingsPanel.cpp:125-132, 363-368` exposes all 8 door icon buttons (from `IconTextureCache.cpp:103-110`) and `"Lock Doors (Shift)"` checkbox backed by `BrushSettingsService::lock_doors_` (`Services/BrushSettingsService.cpp:19, 320-326, 381, 402`). `BrushToolOptionsModel::hasBrushSizeControls` (`UI/Helpers/BrushToolOptionsModel.cpp:15-21`) still returns `true` for `DoorBrush`.
  - `UI/Ribbon/Panels/BrushesPanel.cpp:69-72, 293-301` maps both `Window` and `HatchWindow` to ID `17` and omits a `Hatch Window` button.
- **Context menu & picking**: `MapContextMenuItems.cpp:44-51, 99-114` labels `"Open Door"` / `"Close Door"` / `"Switch Door"` using `getDoorOpenStateAt` (`BrushDoorOps.cpp:104-122`), and enables the entry if `canSwitchDoorAt` OR `selected_type->isDoor()` (`:47-51`). `DoorResolveUtils.h:47-94` resolves by `registry->getBrushesForItem(...)` + `findDoorForItem`. `BrushResolutionOps.cpp:83-109` (`selectDoorBrush`) checks `preferredItem`, then `item->getOwnerBrushId()` with `BrushType::Door` (`:95-100`), then `getDoorTypeForTile`. `BrushResolutionDispatch.cpp:220-232` lets `Smart` pick prefer `WallBrush` over `DoorBrush`. `BrowseTileWindow.cpp` has no door switch action. `BrushController::rotateItemAt` (`BrushDoorOps.cpp:136-169`) checks only `rotateTo != 0`.
- **Rendering & in-game preview**: `ItemRenderer.h:187-191` tints `item_type->isDoor() && item_type->isLocked()` (XML/suffix heuristic in `ItemDefinitionResolver.cpp:32-37, 410-412`, not instance attributes). `WallBrush::forEachDoorTogglePair` (`WallBrush.h:80-96`) populates `ClientDataService::registerDoorTogglePair` via `Application/MapLoadingClientData.cpp:228-229` (calls `selectDoorItem`, inheriting the P0 bug).

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| 8 `DoorType` variants (`Normal`, `NormalAlt`, `Locked`, `Quest`, `Magic`, `Archway`, `Window`, `HatchWindow`) | `brush_enums.h:86-96`, `brush_manager.cpp:49-56` | `BrushEnums.h:100-110`, `BrushController.cpp:61-85` | Full | — |
| Ribbon / BrushSettings buttons for all 8 variants | All 8 in tool options (`brush_manager.h:141-148`) | All 8 in `BrushSettingsPanel.cpp:125-132`; `HatchWindow` missing in `BrushesPanel.cpp:69-72, 293-301` | Partial | P1 |
| Door palette icons / `lookId` | `door_brush.cpp:45-60` editor sprites | `IconTextureCache.cpp:103-110` PNGs; `DoorBrush` has `lookId = 0` (`BrushController.cpp:61-77`, `BrushPreviewResolver.cpp:94-97`) | Partial | P2 |
| `selectDoorItem` unlocked vs locked selection (`preferLocked == false`) | `door_brush.cpp:204` (`open \|\| dt.locked == prefLocked`) | `WallBrushDoor.cpp:328-330` (`!preferLocked \|\| door.isLocked` returns locked door first!) | Bug | P0 |
| `draw_locked_doors` checkbox & config persistence | `tool_options_surface.cpp:239, 826-829`, `settings.cpp:382` | `BrushSettingsPanel.cpp:363-368`, `BrushSettingsService.cpp:19, 381, 402` | Full | — |
| Dynamic `Shift` key binding for `Lock Doors (Shift)` | Label only (`tool_options_surface.cpp:239`); Shift = drag-line | Label only (`BrushSettingsPanel.cpp:365`); `mods` ignored | Partial (label mismatch) | P2 |
| Open/closed state preservation when changing door type | `door_brush.cpp:188` | `DoorBrush.cpp:18-30, 59-60` | Full | — |
| `Alt` click toggles existing door open <-> closed | `door_brush.cpp:188-191` (`open = !item->isOpen()`) | `DoorBrush.cpp:59-60` (`Alt \|\| ...` forces open only) | Partial | P1 |
| `switchDoor` (open/closed toggle, redirect chain) | `door_brush.cpp:62-106` (no redirect, `!new_open` quirk at `:93`) | `WallBrushDoor.cpp:249-293` (follows redirect; hits P0 #1 bug) | Bug (via P0 #1) | P0 |
| `ownerBrushId` integrity on `applyDoor` & `removeDoor` | `transformItem` keeps wall brush via item def | `WallBrushDoor.cpp:190-192, 232-235` stamps & retains `DoorBrush` ID | Bug | P0 |
| `canDraw` on wall / redirect / fallback alignments | `door_brush.cpp:108-155` | `DoorBrush.cpp:39-50`, `WallBrushDoor.cpp:38-62` (stops at first non-deco `WallBrush` in `findWallBrush`) | Partial | P2 |
| `draw` door-on-corner (plain wall before door) | Transforms first `isWall()` (`door_brush.cpp:171-285`) | Prefers non-door wall first (`WallBrushDoor.cpp:70-95`) | Better | Intentional Divergence |
| Double archway alternation | None | `WallBrushDoor.cpp:111-188` (tested `BrushSmokeUndoDoor.h:184-222`) | Better | Intentional Divergence |
| `undraw` restores base wall & wallizes neighbors | `door_brush.cpp:157-168`, `draw_operations.cpp:588-601` | `DoorBrush.cpp:69-77`, `WallBrushDoor.cpp:213-247` (no neighbor rebuild) | Partial | P2 |
| `WallDecoration` update on `applyDoor`/`removeDoor`/`switchDoor` | Keeps deco if no match (`door_brush.cpp:277-279`); none in `switchDoor` | Deletes deco when `resolveItemId == 0` (`WallBrush.cpp:72-89`) | Bug | P1 |
| `WallBrush::rebuildTile` preserves placed doors | Replaces door on alignment change (`wall_border_calculator.cpp:140-169`) | Preserves door alignment & ID (`WallBrushRebuild.cpp:94-124`) | Better | Intentional Divergence |
| `WallHateMe` cross-brush behavior | Global `ItemFlag::WallHateMe` (`wall_brush_loader.cpp:197`, `wall_border_calculator.cpp:26,28`) | Per-brush `wallHateMeItems_` (`BrushXmlReaderHelpers.h:233-235`, `WallBrushRebuild.cpp:214`) | Partial | P1 |
| `AUTO_ASSIGN_DOORID` / `House::getEmptyDoorID()` | `door_brush.cpp:227-235`, `house.cpp:223-242` | Missing (`Domain/House.h:11-35`, `DoorBrush.cpp:52-67`) | Missing | P1 |
| Preview (valid sprite, fallback, red invalid, const-safe) | `brush_overlay_drawer.cpp:442-457` (white/red tint, fallback, read-only) | `AutoborderBrushPreviewProvider.cpp:136-163` (`const_cast`, mutates `markChanged()`, ghosts whole tile, no invalid tint) | Bug / Missing | P0 |
| Single-tile footprint & no misleading Size UI | `oneSizeFitsAll() == true` (`door_brush.h:24-26`) | Forced single-tile (`BrushStroke.cpp:148-151`), but `BrushToolOptionsModel.cpp:15-21` shows `Size` | Partial | P2 |
| Drag across walls + skip no-op undo entries | `drawing_controller.cpp:221-240` (skips when `!canDraw`) | `BrushStrokeModes.cpp:192-212`, `BrushStroke.cpp:238-242, 322-325` (records empty undo & marks dirty) | Bug | P1 |
| Context menu `Open Door`/`Close Door`/`Switch Door` | `tile_context_menu_model.h:159-162`, `popup_action_handler.cpp:138-162` | `MapContextMenuItems.cpp:44-51, 99-114` (enables non-brush doors, warns `"Item is not a door"`) | Partial | P1 |
| BrowseTile / Tile Properties door toggle & Rotate-toggles-door | `item_context_actions.cpp:62`, `popup_action_handler.cpp:94-120`, `selection_operations.cpp:48-51` | Missing in `BrowseTileWindow.cpp` and `BrushDoorOps.cpp:136-169` | Missing | P1 |
| `highlight_locked_doors` & padlock overlay | Instance `aid`/`uid`/`doorId` + padlocks (`item.cpp:204-212`, `door_indicator_drawer.cpp:14-71`) | Static XML `locked_door` red tint only (`ItemRenderer.h:187-191`, `ItemDefinitionResolver.cpp:32-37, 410-412`) | Partial | P1 |
| `forEachDoorTogglePair` -> in-game preview door toggle | Not present | `WallBrush.h:80-96`, `ClientDataService.cpp:400-444` (affected by P0 #1) | Better (fix P0 #1) | Intentional Divergence |
| Undo / Redo for draw, undraw, and `switchDoorAt` | `ACTION_DRAW` / `ACTION_SWITCHDOOR` | `HistoryManager` (`BrushStroke.cpp:239, 323`, `BrushDoorOps.cpp:87-99`) | Full (fix P1 #6) | — |
| XML parsing (`any door`, `any window`, `any`, `hatch window`/`hatch_window`) | `wall_brush_loader.cpp:40-65, 139-211` (missing `hatch_window` open exemption) | `BrushXmlReaderHelpers.h:222-275`, `BrushEnums.cpp:97-114` | Full | — |
| Automated unit/smoke tests | — | `BrushSmokeUndoDoor.h`, `BrushSmokeMainPart2.h:310-341`, `BrushSmokeMainPart3.h:35-75`, `WallBrushSmoke.cpp:223-293` (gaps for P0 #1/#2/#3) | Partial | P2 |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Double archway alternation**: `WallBrush::applyDoor` (`WallBrushDoor.cpp:111-188`) alternates 2+ archway variants along horizontal (W/E) and vertical (N/S) neighbors; covered by `BrushSmokeUndoDoor.h:184-222`.
- **Corner plain-wall-first targeting**: `WallBrush::applyDoor` (`WallBrushDoor.cpp:70-95`) converts plain wall items before existing door items so two clicks place archways on both walls of a corner (`BrushSmokeUndoDoor.h:125-182`).
- **Non-scrambling door placement & door preservation on wall rebuild**: `WallBrush::applyDoor` avoids scrambling neighbors (`BrushSmokeUndoDoor.h:123`), and `WallBrush::rebuildTile` (`WallBrushRebuild.cpp:94-124`) preserves existing doors and their IDs instead of overwriting them with plain walls like Redux `wall_border_calculator.cpp:140-169`.
- **Consecutive `WallDecoration` synchronization**: `applyDoor`, `removeDoor`, and `switchDoor` update stacked wall decorations (fix deletion bug P1 #7, keep sync).
- **Redirect-aware `switchDoor` without Redux's `!new_open` inversion**: `WallBrush::switchDoor` (`WallBrushDoor.cpp:249-293`) traverses `redirect_to` chains and checks `preferLocked` on close consistently (once P0 #1 is fixed).
- **In-game preview door toggle table**: `WallBrush::forEachDoorTogglePair` (`WallBrush.h:80-96`) + `ClientDataService::registerDoorTogglePair` (`MapLoadingClientData.cpp:228-229`) drive runtime door toggling (fix P0 #1 so unlocked pairs stay unlocked).
- **Architecture & DI**: Explicit constructor/reference DI (`BrushRegistry &`, `BrushSettingsService *`, `HistoryManager *`), RAII `std::unique_ptr`, `HistoryManager` LZ4 snapshots, `PreviewService`, and multi-brush item registration without aborting XML load.
- **XML spelling robustness**: `BrushEnums.cpp:97-114` accepts both `"hatch window"` and `"hatch_window"` (sorted for `std::lower_bound`), and `BrushXmlReaderHelpers.h:229, 258` handles `"any"` cleanly without skipping `"hatch_window"` items lacking `open`.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **P0 — `WallBrush::selectDoorItem` returns locked normal doors when `preferLocked == false`** (`WallBrushDoor.cpp:328-330`): `(!preferLocked || door.isLocked) ? 3 : 2` scores `locked="true"` as rank `3` when `preferLocked == false` and exits early. Affects all 48 multi-closed-normal alignments in `1098/brushes/brushes.xml` (e.g., `stone wall` `6252` before `6253`, `brick wall` `5098` before `5099`) across `DoorBrush::draw`, `WallBrush::switchDoor`, and `WallBrush::forEachDoorTogglePair`.
- **P0 — `AutoborderBrushPreviewProvider::buildPreview()` mutates map state and renders broken `DoorBrush` preview** (`AutoborderBrushPreviewProvider.cpp:136-163`, `WallBrushDoor.cpp:209`): Uses `const_cast<ChunkedMap&>(*map_)` into `DoorBrush::draw` -> `WallBrush::applyDoor` -> `map.markChanged()`, skips `canDraw`, ghosts the entire tile stack instead of only the door item, lacks fallback door ID and red invalid tint (Redux `brush_overlay_drawer.cpp:442-457`), and ignores live `Alt` state.
- **P0 — `DoorBrush` stamps and retains its own `ownerBrushId` on wall items** (`BrushStroke.cpp:54-55`, `DoorBrush.cpp:63-65`, `WallBrushDoor.cpp:68-69, 190-192, 232-235`, `BrushResolutionOps.cpp:95-100`): Erasing a door leaves the restored plain wall stamped with `DoorBrush`'s ID, so `resolveBrushFromTile(tile, Door)` still reports a door unless ownership is wiped (`BrushSmokeMainPart2.h:330` masked this).
- **P1 — `Alt` modifier does not toggle open doors closed** (`DoorBrush.cpp:59-60` vs Redux `door_brush.cpp:188-191`).
- **P1 — Missing `AUTO_ASSIGN_DOORID` and `getEmptyDoorID()`** (`DoorBrush.cpp:52-67`, `Domain/House.h:11-35` vs Redux `door_brush.cpp:227-235`, `house.cpp:223-242`). Note `Item::getDoorId()`/`setDoorId()`, OTBM I/O (`OtbmFastItemParser.cpp:312-317`, `OtbmWriterItems.cpp:236-243`), `TileSnapshot.cpp:72,148`, `ItemPropertiesDialog.cpp:49,113-117,157`, and `PropertyPanelRenderer.cpp:93,145,425` already exist.
- **P1 — Empty undo entries & false dirty mark on no-op `DoorBrush` draw/undraw** (`BrushStroke.cpp:238-242, 322-325` vs Redux `drawing_controller.cpp:222`). Also blocks tile selection click fallback in `MapInputController.cpp:173-176`.
- **P1 — Destructive deletion of `WallDecoration` lacking matching door/wall entry** (`WallBrush.cpp:72-89`, `WallBrushDoor.cpp:194-206, 237-242, 275-288` vs Redux `door_brush.cpp:277-279`).
- **P1 — `WallHateMe` stored per-brush instead of on item definition** (`BrushXmlReaderHelpers.h:233-235`, `WallBrushRebuild.cpp:214` vs Redux `wall_brush_loader.cpp:197`, `wall_border_calculator.cpp:26,28`), so friend wall brushes ignore `hate="true"` doors from another brush.
- **P1 — `highlight_locked_doors` ignores instance lock attributes & lacks padlock overlay** (`ItemRenderer.h:187-191`, `ItemDefinitionResolver.cpp:32-37, 410-412` vs Redux `item.cpp:204-212`, `map_overlay_collector.cpp:225-236`, `door_indicator_drawer.cpp:14-71`).
- **P1 — Context menu false-enable for non-brush doors & missing BrowseTile/Rotate door toggle** (`MapContextMenuItems.cpp:47-51, 112`, `BrowseTileWindow.cpp`, `BrushDoorOps.cpp:136-169` vs Redux `tile_context_menu_model.h:159-162`, `item_context_actions.cpp:62`, `popup_action_handler.cpp:94-120`, `selection_operations.cpp:48-51`).
- **P1 — Ribbon omits `Hatch Window` button & `BrushSettingsPanel` shows `Size` slider for `DoorBrush`** (`BrushesPanel.cpp:69-72, 293-301`, `BrushToolOptionsModel.cpp:15-21`).
- **P2 — `DoorBrush` has `lookId = 0`** (`BrushController.cpp:61-77`, `BrushPreviewResolver.cpp:94-97`), so generic brush-preview resolution falls back to text label.
- **P2 — `DoorBrush::findWallBrush` stops at first non-deco `WallBrush`** (`DoorBrush.cpp:104-138`), ignoring whether it owns a door for `doorType_`.
- **P2 — `DoorBrush::undraw` skips neighbor `rebuildTile`** (`DoorBrush.cpp:69-77` vs Redux `door_brush.cpp:161-164`, `draw_operations.cpp:588-601`).
- **P2 — `Lock Doors (Shift)` does not react to held `Shift`** (`BrushSettingsPanel.cpp:365`, `MapInputController.cpp:168-179`; Redux also leaves this checkbox-only).
- **P2 — Hygiene & minor edge cases**: Unnecessary `const_cast` in `BrushDoorOps.cpp:111-112`; shadowed `pos` and unfiltered `isOpen` for archway alternation in `WallBrushDoor.cpp:113-126`; silent `open=false` default in `BrushXmlReaderHelpers.h:229`.
- **P2 — Smoke test coverage gaps**: `BrushSmokeMainPart3.h:57-75` only checks `normalDoorId != lockedDoorId`; missing assertions for unlocked vs locked normal door, `Alt` toggle, `NormalAlt`, `Quest`, `Locked`, `Window`, `HatchWindow`, `ownerBrushId` after erase, `AUTO_ASSIGN_DOORID`, and const-safe preview.
- **Intentional Divergence — ImGui Better**: Double archway alternation, corner plain-wall-first targeting, non-scrambling neighbor placement, door preservation during `rebuildTile`, redirect-aware `switchDoor`, `forEachDoorTogglePair`, explicit DI.

### 7. Related data/ & XML Findings

Read-only scan across both repos' `data/` trees:

| Metric | ImGui (`data/`) | Redux (`data/`) |
| --- | --- | --- |
| Version directories | 27 (`740`–`1330` + `fonts`, `shaders`) | 37 (adds `1010`–`1077`, `10100`, `1525-CrystalServer`) |
| XML files with `<door>` | 26 (0 parse errors) | 37 (0 parse errors) |
| Total `<door>` nodes / unique brush entries | 10,621 / 710 | 14,568 / 967 |
| `door` type counts | `normal`: 2388, `quest`: 1496, `magic`: 1414, `locked`: 1410, `hatch_window`: 1334, `window`: 1082, `archway`: 575, `normal_alt`: 432, `any door`: 246, `any window`: 152, `hatch window`: 92 (`any`: 0) | `normal`: 3286, `quest`: 2048, `magic`: 1945, `locked`: 1916, `hatch_window`: 1848, `window`: 1432, `archway`: 769, `normal_alt`: 612, `any door`: 358, `any window`: 218, `hatch window`: 136 (`any`: 0) |
| `wall` alignments with `<door>` | `horizontal`: 5310, `vertical`: 5288, non-HV: 23 (`corner`: 4, `south T`: 4, `east T`: 4, `intersection`: 4, `north end`: 3, `west end`: 3, `pole`: 1) | `horizontal`: 7285, `vertical`: 7260, non-HV: 23 (same `800/brushes/brushes.xml` `bars` & `tree wall`) |
| `open` attribute | `false`: 5656, `true`: 3953, missing (all windows): 1012 (`missing_open_non_win = 0`) | `false`: 7752, `true`: 5454, missing (all windows): 1362 (`missing_open_non_win = 0`) |
| `locked="true"` nodes (`normal` locked / unlocked closed) | 916 (`772` / `814`; `locked=true` + `open=true` in `1098`: 0) | 1204 (`1000` / `1166`) |
| `hate="true"` nodes | 200 | 290 |
| `archway` count per (file, brush, align) | `>= 2`: 234, `== 1`: 69 (e.g., `plant wall`) | `>= 2`: 320, `== 1`: 91 |
| Unpaired open/closed door type aligns | 26 (e.g., `oramond wall` in `1281`–`1330` has closed-only `normal`/`locked`) | 63 |
| Same-version duplicate door IDs | 0 | 0 |
| `wall decoration` brushes with `<door>` | 71 (e.g., `1098`: `plant wall` 6, `green fungi` 2, `mossy wall` 2) | Present |

- **Key `1098/brushes/brushes.xml` trigger for P0 #1**: 48 `(brush, align)` pairs have multiple closed `normal` doors with `locked="true"` listed **before** `locked="false"` — e.g., `stone wall` horizontal `6252` (`locked="true"`) then `6253` (unlocked), `brick wall` horizontal `5098` (`locked="true"`) then `5099` (unlocked), `plaster wall` horizontal `1212` (`locked="true"`) then `1213` (unlocked).
- **Redirect brushes in `1098/brushes/brushes.xml`**: 2 redirect brushes define their own doors (`egypt stone wall` -> `egypt wall`, `ruin wall` -> `plaster wall`); 7 redirect brushes inherit doors purely via redirect (e.g., `damaged plaster wall` -> `plaster wall`, `ornamented wooden wall` -> `wooden wall`). Note `rock wall` has an empty/missing `name` on `<friend redirect="true"/>`.
- **`items.xml` confirmation**: `1098/items/items.xml` contains both `value="door"` and `locked` descriptions/suffixes used by `ItemDefinitionResolver.cpp:32-37, 410-412`.

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**: Fix all 3 P0 bugs (`selectDoorItem` ranking, const-safe `DoorBrushPreviewProvider` with fallback + invalid tint, `ownerBrushId` restoration on `applyDoor`/`removeDoor`), close P1 parity gaps (`Alt` toggle, `AUTO_ASSIGN_DOORID`, no-op undo/dirty suppression, non-destructive decoration updates, context menu / BrowseTile / Rotate door toggle, Ribbon `Hatch Window`, hide `Size` for `DoorBrush`, instance-based locked door highlight/overlay), and add targeted standalone `require(...)` tests covering all 8 `DoorType` variants.
- **Non-Goals**: Do not port Redux globals (`g_gui`, `g_brushes`, `g_settings`, `g_brush_manager`), wxWidgets widgets, or `WallBorderCalculator` door destruction; do not import Redux's missing `data/` client versions (`1010`–`1077`, `10100`, `1525-CrystalServer`) unless separately scoped; do not hand-edit generated `Services/Brushes/*LookupTable.inc`; do not alter `DoorBrush` double-archway alternation or plain-wall-first corner targeting.

### 2. Cross-Plan Dependencies

- **WallBrush (`wall-brush.md`)**: Shared files `Brushes/Types/WallBrush.h`, `WallBrush.cpp` (421 lines — keep under 500), `WallBrushDoor.cpp` (346 lines), `WallBrushRebuild.cpp` (224 lines), and `IO/BrushXmlReaderHelpers.h`. Coordinate `WallHateMe` promotion from per-brush `wallHateMeItems_` to `Domain::ItemType::wall_hate_me` (or shared `ItemDefinition` flag resolved via `BrushRegistry`) so friend wall brushes observe `hate="true"` doors.
- **WallDecorationBrush (`wall-decoration-brush.md`)**: Shares `WallBrush::updateConsecutiveDecorations` (`WallBrush.cpp:39-91`). Changing `resolveItemId == 0` from delete to preserve affects both brushes — coordinate expected test behavior.
- **HouseBrush (`house-brush.md`)**: `AUTO_ASSIGN_DOORID` depends on `Domain::House::tiles` being maintained when painting house tiles; confirm `HouseBrush` populates `house.tiles` consistently (verify `findEmptyDoorId(map, house)` scans `house.tiles`).
- **GamePreview / `ClientDataService`**: Fixing `WallBrush::selectDoorItem` automatically fixes `WallBrush::forEachDoorTogglePair` (`WallBrush.h:80-96`) feeding `ClientDataService::registerDoorTogglePair`. Re-run `GamePreviewSimulationTests` after fixing P0 #1.

### 3. Architecture & Layer Compliance

- **Layer rules (`python tools/check_arch.py`)**:
  - `DoorBrushPreviewProvider.{h,cpp}` goes in `Services/Preview/` (no `<imgui.h>`, no `Rendering/` include, no `const_cast` mutation of `ChunkedMap`).
  - `DoorIndicatorOverlay` goes in `Presentation/Overlays/` (owned by `OverlayManager`), fed by read-only door metadata in `Rendering/Overlays/OverlayCollector` (no `<imgui.h>` in `Rendering/`).
  - Pure helper `findEmptyDoorId` goes in `Brushes/Helpers/DoorResolveUtils.h` (or `Services/`), keeping `Domain/House.h` free of outer dependencies.
  - Persistent setting `auto_assign_door_id` lives in `Services/BrushSettingsService` (same pattern as `lock_doors_`), **not** inside `Domain/`.
- **File size ceiling (<= 500 lines)**:
  - `BrushController.h` is **485 lines** — add **zero** new methods there.
  - `BrushSettingsService.cpp` is **428 lines** — adding `auto_assign_door_id` adds ~20 lines (~448 lines, safe).
  - `WallBrush.cpp` is **421 lines** — keep edits minimal (~10 lines).
  - `AutoborderBrushPreviewProvider.cpp` shrinks by removing `BrushType::Door` special case.
  - New files must be added explicitly to `ImguiMapEditor/CMakeLists.txt`:
    - `SERVICES_SOURCES`: `Services/Preview/DoorBrushPreviewProvider.cpp`
    - `PRESENTATION_SOURCES`: `Presentation/Overlays/DoorIndicatorOverlay.cpp`
    - Tests: `add_tme_test(DoorBrushSmoke Tests/DoorBrushSmoke.cpp SOURCE_DIR_MACRO DOOR_SMOKE_SOURCE_DIR LABELS brush)` (or extend `Tests/BrushSmokeUndoDoor.h`, 224 lines).
- **Undo/Redo & Preview parity**: Every mutation (`draw`, `undraw`, `switchDoorAt`, BrowseTile switch, Rotate door toggle) goes through `HistoryManager::beginOperation` / `recordTileAndNeighborsBefore` / `endOperation` (or `cancelOperation()` on no-op). `DoorBrushPreviewProvider` calls pure `const` `WallBrush::previewDoorItem(...)` sharing the exact `selectDoorItem` helper used by `applyDoor`.

### 4. Ordered Implementation Steps

1. **Fix P0 #1 — `WallBrush::selectDoorItem` ranking** (`ImguiMapEditor/Brushes/Types/WallBrushDoor.cpp:314-344`):
   - Replace lines `328-330` with:
     ```cpp
     const bool openMatch = (door.isOpen == open);
     const bool lockMatch = open || (door.isLocked == preferLocked);
     const int rank = openMatch ? (lockMatch ? 3 : 2) : 1;
     ```
   - Verify: `open=false, preferLocked=false` ranks `isLocked=false` (`3`) above `isLocked=true` (`2`); `open=false, preferLocked=true` ranks `isLocked=true` (`3`) above `isLocked=false` (`2`); `open=true` accepts any open door (`3`); mismatched `isOpen` remains fallback (`1`).
   - Optionally ensure `archways` loop at `:113-121` filters `!door.isOpen` (or matches `open` when closed/open variants exist) and rename shadowed `pos` at `:126`.

2. **Fix P0 #3 — Preserve `WallBrush` `ownerBrushId` on `applyDoor` & `removeDoor`** (`ImguiMapEditor/Brushes/Types/WallBrushDoor.cpp:64-69, 190-192, 232-235`, `ImguiMapEditor/Brushes/Types/DoorBrush.cpp:52-67`, `ImguiMapEditor/Brushes/BrushResolutionOps.cpp:83-109`):
   - In `WallBrush::applyDoor`, resolve `resolvedOwnerBrushId` from `baseWallItem->getOwnerBrushId()` (if it points to a `WallBrush`), otherwise `registry_.getBrushId(this)` — do **not** stamp `DoorBrush`'s ID onto the wall/door item.
   - In `WallBrush::removeDoor`, restore `ownerBrushId` to `registry_.getBrushId(this)` when `targetItem->getOwnerBrushId()` is `InvalidBrushId` or does not reference a `WallBrush`.
   - Remove unused `ownerBrushId` override from `DoorBrush::draw` (pass `InvalidBrushId`).
   - In `BrushController::selectDoorBrush` (`BrushResolutionOps.cpp:92-106`), keep checking `getDoorTypeForItem` / `getDoorTypeForTile` (existing fallback) so `ownerBrushId` being `WallBrush` still resolves the exact `DoorBrush` for every door item and **never** matches a plain wall after erase.
   - Edge case: `resolveBrushFromTile(tile, Smart)` continues returning the owning `WallBrush` (`WallBrushSmoke.cpp:292`).

3. **Fix P0 #2 — Pure `const` `DoorBrushPreviewProvider` with fallback & invalid tint** (`Services/Preview/DoorBrushPreviewProvider.{h,cpp}`, `Services/Preview/PreviewTypes.h`, `Services/Preview/BrushPreviewFactory.cpp:112-115`, `Services/Preview/AutoborderBrushPreviewProvider.cpp:136-163`, `Brushes/Types/DoorBrush.{h,cpp}`, `ImguiMapEditor/CMakeLists.txt`):
   - Add pure query methods on `DoorBrush`:
     - `[[nodiscard]] uint16_t resolvePreviewItemId(const Domain::ChunkedMap &map, const Domain::Position &pos, const Services::BrushSettingsService *settings, uint32_t modifiers) const;`
     - `[[nodiscard]] uint16_t getFallbackItemId() const;` (cached or scanned across `WallBrush` door nodes for `doorType_`, mirroring Redux `getFallbackDoorItemId`, guarded against stale registry epochs via `registry_.getMutationEpoch()`).
   - Add `bool is_invalid = false;` (or reuse tint field) on `PreviewTileData` (`Services/Preview/PreviewTypes.h`) and tint red in the preview renderer when `true` (verify exact renderer consumer before editing).
   - Create `Services/Preview/DoorBrushPreviewProvider` implementing `IPreviewProvider`:
     - Calls `valid = doorBrush_->canDraw(*map_, anchor_)` (zero `const_cast`, zero `map_->markChanged()`).
     - Resolves `itemId = valid ? doorBrush_->resolvePreviewItemId(...) : doorBrush_->getFallbackItemId()`.
     - Emits a single `PreviewTileData(0, 0, 0)` containing only `itemId` (no cloning of unrelated ground/items on the tile), with invalid tint when `!valid`.
     - Tracks `lockDoors` and `Alt` modifier state (expose `setModifiers(uint32_t)` or read from provider context if wired) so preview updates immediately when toggling Lock Doors or holding `Alt`.
   - Register `Services/Preview/DoorBrushPreviewProvider.cpp` in `SERVICES_SOURCES` (`CMakeLists.txt`), wire `BrushPreviewFactory.cpp:112-115` to construct it, and remove `brush_->getType() == BrushType::Door` from `AutoborderBrushPreviewProvider.cpp:136-137`.

4. **Fix P1 #4 — `Alt` toggles existing door open <-> closed** (`Brushes/Types/DoorBrush.cpp:58-65`):
   - Extract helper `resolveTargetOpenState(const Domain::Tile &tile, const WallBrush &wb, bool brushDefaultOpen, bool altPressed)`:
     - Find existing door on tile (`hasDoor`, `existingOpen`).
     - If `altPressed`: return `hasDoor ? !existingOpen : true`.
     - Else: return `brushDefaultOpen || (hasDoor && existingOpen)`.
   - Match `DoorBrush::canDraw` and `DoorBrush::resolvePreviewItemId` to use the same helper (preview/commit parity).

5. **Fix P1 #5 — `AUTO_ASSIGN_DOORID` & `findEmptyDoorId`** (`Services/BrushSettingsService.{h,cpp}`, `Brushes/Helpers/DoorResolveUtils.h`, `Brushes/Types/DoorBrush.cpp`, `UI/Panels/BrushSettingsPanel.cpp`):
   - Add `bool auto_assign_door_id_ = true;` + getter/setter + `config` key `"brush.auto_assign_door_id"` to `BrushSettingsService` (matching Redux default behavior).
   - Add `[[nodiscard]] bool isRealDoorType(DoorType type) noexcept` (true for `Undefined`, `Normal`, `Locked`, `Quest`, `Magic`, `NormalAlt`; false for `Archway`, `Window`, `HatchWindow`) and `[[nodiscard]] uint8_t findEmptyDoorId(const Domain::ChunkedMap &map, const Domain::House &house)` in `Brushes/Helpers/DoorResolveUtils.h` (scans `house.tiles`, returns lowest unused `1..255`, or `255`).
   - In `WallBrush::applyDoor`, when `autoAssignDoorId && tile.isHouseTile() && isRealDoorType(type) && baseWallItem->getDoorId() == 0`, look up `map.getHouse(tile.getHouseId())` and set `baseWallItem->setDoorId(findEmptyDoorId(map, *house))`. Note: do not overwrite an existing non-zero `doorId` when merely toggling open/closed or switching type!
   - Expose `"Auto-assign House Door ID"` checkbox in `BrushSettingsPanel::renderOther()` under `showLockDoors` (or Preferences).

6. **Fix P1 #6 — Suppress empty undo entries & false dirty marks on no-op `DoorBrush` actions** (`Brushes/BrushStroke.cpp:238-242, 317-325`):
   - In `paintRecordedPosition`: check `if (!currentBrush_->canDraw(*map_, pos)) return false;` before `paintedPositions_.insert(key)` and `recordTileAndNeighborsBefore` (do this for `BrushType::Door`, or verify no other brush relies on inserting non-drawable positions).
   - In `eraseRecordedPosition`: for `BrushType::Door`, return `false` / early-return if `!resolveDoorTarget(tile, registry_, nullptr).item` (or make `IBrush::undraw` optionally report mutation via a `DoorBrush::canUndraw` / `removeDoor` bool check) so erasing a tile without a door never records an undo step or dirties the map.

7. **Fix P1 #7 — Non-destructive `WallDecoration` update** (`Brushes/Types/WallBrush.cpp:39-91`, `Brushes/Types/WallBrushDoor.cpp:194-206, 237-242, 275-288`):
   - Add parameter `bool removeUnmatched = true` (default preserves any existing caller) to `WallBrush::updateConsecutiveDecorations`, and pass `false` from `applyDoor`, `removeDoor`, and `switchDoor` so decorations without matching door/wall entries are left untouched instead of silently deleted (matching Redux `door_brush.cpp:277-279`).
   - Confirm in `WallBrushSmoke` / `BrushSmoke` whether `wall-decoration-brush.md` expects `false` during `rebuildTile` too.

8. **Fix P1 #8 — Promote `WallHateMe` to item-level lookup (coordinate with `wall-brush.md`)**:
   - Store `bool wall_hate_me = false;` on `Domain::ItemType` (or a `BrushRegistry`-level `std::unordered_set<uint16_t> wallHateMeItems_`, avoiding `Domain` pollution if not part of OTB/DAT/XML item definitions) populated by `BrushXmlReaderHelpers.h:233-235`.
   - Query it in `WallBrush::tileHasWallGroup` (`WallBrushRebuild.cpp:214`) and `WallBrush::buildPreviewTiles` (`WallBrushPreview.cpp:49`) so friend wall brushes honor `hate="true"` doors owned by another wall brush.

9. **Fix P1 #9 — Instance-based locked door highlighting & padlock overlay**:
   - Extend `ItemRenderer.h:187-191` (and `OverlayCollector`) to treat a door as locked if `item->getActionId() != 0 || item->getUniqueId() != 0 || item->getDoorId() != 0 || item_type->isLocked()`.
   - Add `Presentation/Overlays/DoorIndicatorOverlay.{h,cpp}` owned by `OverlayManager` (add to `PRESENTATION_SOURCES` in `CMakeLists.txt`), drawing `ICON_FA_LOCK` (red) / `ICON_FA_LOCK_OPEN` (green) gated by `view_settings.highlight_locked_doors` and zoom threshold, positioned using `WallBrush::getAlignmentForItem` (west edge for `Horizontal`, north edge for `Vertical`, center otherwise).

10. **Fix P1 #10 & #11 — Context menu, BrowseTile, Rotate-toggles-door, Ribbon, and BrushSettingsPanel**:
    - `UI/Map/MapContextMenuItems.cpp:47-51`: remove `|| (selected_type && selected_type->isDoor())` fallback so non-brush doors do not appear enabled and fail with `"Item is not a door"`; refine error message if callback returns false.
    - `Brushes/BrushDoorOps.cpp:111-112`: remove unnecessary `const_cast` in `getDoorOpenStateAt`.
    - `Brushes/BrushDoorOps.cpp:124-169`: in `canRotateItemAt` / `rotateItemAt`, optionally delegate brush doors to `switchDoorAt` (matching Redux `popup_action_handler.cpp:94-120`), checking `resolveDoorTarget` before `type->rotateTo`.
    - `UI/Windows/BrowseTile/BrowseTileWindow.cpp`: add an `"Open Door"` / `"Close Door"` / `"Switch Door"` button/menu item when the selected item passes `canSwitchDoorAt`.
    - `UI/Ribbon/Panels/BrushesPanel.cpp:69-75, 293-302`: split `HatchWindow` to ID `19` and add its toggle button calling `controller_->activateHatchWindowBrush()`.
    - `UI/Helpers/BrushToolOptionsModel.cpp:15-21`: return `false` from `hasBrushSizeControls` when `brush->getType() == BrushType::Door`.

11. **Fix P2 items (optional in same PR or follow-up)**:
    - Populate fallback `lookId` or `BrushPreviewDescriptor` for the 8 `DoorBrush` instances in `BrushController.cpp:61-77` (or lazily resolve from first registered `WallBrush` owning that `DoorType` in `BrushPreviewResolver.cpp:94-97`).
    - Update `DoorBrush::findWallBrush` (`DoorBrush.cpp:104-138`) to prefer a wall brush on the tile that actually satisfies `canApplyDoor(..., doorType_, ...)` before falling back to the first wall brush.
    - Update `DoorBrush::undraw` (`DoorBrush.cpp:69-77`) to optionally trigger `rebuildTile` on the tile itself (avoiding neighbor scramble per ImGui contract, or rebuild neighbors only if `hate="true"` changed).
    - Relabel `"Lock Doors (Shift)"` to `"Lock Doors"` in `BrushSettingsPanel.cpp:365` unless a live `Shift` hotkey modifier contract is explicitly designed (currently `Shift` is free during brush click in ImGui, unlike drag-line in Redux).

### 5. Data / XML Updates

- **No XML edits required** for Steps 1–11. Current `data/` XML (`10,621` `<door>` nodes, `0` parse errors, `0` same-version duplicate IDs, `0` missing `open` on non-windows) already exercises every code path including `locked="true"`-before-unlocked (`1098/brushes/brushes.xml`), `hatch window`/`hatch_window`, `any door`/`any window`, redirect-only brushes, `hate="true"`, and 2+ archway variants.
- Optional future task (separate PR): sync missing Redux client version folders (`1010`–`1077`, `10100`, `1525-CrystalServer`) if ImGui adds support for those client versions. Note `800/brushes/brushes.xml` has 23 non-HV `<door>` nodes (`bars`, `tree wall`); no code change needed because `selectDoorItem` indexes all 17 alignments.

### 6. Verification & Test Plan

Run from `e:\Github\tibia-imgui-map-editor`:

1. **Architecture guard** (must pass with 0 violations):
   ```powershell
   python tools/check_arch.py
   ```
2. **Build & run affected headless CTest targets**:
   ```powershell
   .\tools\build.ps1 BrushSmoke -Test
   .\tools\build.ps1 WallBrushSmoke -Test
   .\tools\build.ps1 GamePreviewSimulationTests -Test
   .\tools\build.ps1 -AllTests -Test
   ```
   (Also run `BrushSettingsTests` if OpenGL context is available — tagged `gl`.)
3. **Concrete `require(...)` cases to add** in `ImguiMapEditor/Tests/BrushSmokeUndoDoor.h` (or new `Tests/DoorBrushSmoke.cpp` registered via `add_tme_test` in `ImguiMapEditor/CMakeLists.txt`), using `1098/brushes/brushes.xml`:
   - **P0 #1 — Unlocked vs locked normal door**: On `brick wall` (horizontal: `5098` locked, `5099` unlocked, `5100` open) and `stone wall` (`6252`/`6253`), assert `lockDoors=false` + `NormalDoorBrush` places `5099` / `6253` (NOT `5098` / `6252`); `lockDoors=true` places `5098` / `6252`; `switchDoorAt` on `5100` with `lockDoors=false` restores `5099` and with `lockDoors=true` restores `5098`; `forEachDoorTogglePair` pairs `5100 <-> 5099` (or `5098` for locked).
   - **P0 #2 — Preview const-safety & invalid feedback**: Construct `DoorBrushPreviewProvider` with `map`, call `map.clearChanges()` and record `revBefore = map.getRevision()`, call `getTiles()` on (a) empty tile, (b) valid horizontal wall, (c) pole wall with no door. Assert `!map.hasChanges()` and `map.getRevision() == revBefore` in all 3 cases, valid tile emits 1 door item only, and invalid tile emits fallback door ID marked invalid.
   - **P0 #3 — `ownerBrushId` integrity on draw & erase**: Paint `brick wall`, apply `MagicDoorBrush`, assert item's `ownerBrushId == registry.getBrushId(brickWall)`. Erase door (`eraseBrush`), do **not** call `clearTileBrushOwnership`, assert `resolveBrushFromTile(tile, BrushPickMode::Door)` is `std::nullopt` and `resolveBrushFromTile(tile, BrushPickMode::Wall)` resolves `brick wall`.
   - **P1 #4 — `Alt` open/close toggle**: `applyBrush(pos, GLFW_MOD_ALT)` on closed door opens it (`5100`); second `applyBrush(pos, GLFW_MOD_ALT)` closes it (`5099`).
   - **P1 #5 — `AUTO_ASSIGN_DOORID`**: Assign house ID `1` to two wall tiles with `autoAssignDoorId=true`; place `NormalDoorBrush` on tile A -> `doorId == 1`; tile B -> `doorId == 2`; place `Archway` on tile C -> `doorId == 0`; toggle door A open/closed -> `doorId` stays `1`.
   - **P1 #6 — No-op undo/dirty suppression**: Call `applyBrush` on empty tile -> returns `false`, `history.canUndo()` unchanged. Call `eraseBrush` on plain wall without door -> returns `false`, `history.canUndo()` unchanged.
   - **P1 #7 — Non-destructive decoration**: Stack a `WallDecorationBrush` without door variants on a wall, apply `NormalDoorBrush`, assert decoration item remains present.
   - **P1 #8 — Cross-brush `WallHateMe`**: Place a `hate="true"` door from one brush adjacent to a friend wall brush and assert neighbor does not connect.
   - **All 8 variants**: Parameterized check applying and erasing `Normal`, `NormalAlt`, `Locked`, `Quest`, `Magic`, `Archway`, `Window`, `HatchWindow` on `brick wall` / `plaster wall` (and asserting `Archway` alternation `1207`/`1208` + corner matching still pass).
   - **Undo/Redo**: Undo & redo `applyBrush`, `eraseBrush`, and `switchDoorAt`, verifying exact item ID and `doorId` restoration.
   - **UI model**: In `BrushSettingsTests`, assert `!BrushToolOptionsModel::hasBrushSizeControls(&door)`.

### 7. Definition of Done

- [ ] `WallBrush::selectDoorItem` passes unlocked-vs-locked normal door checks for both `preferLocked = false` and `preferLocked = true`.
- [ ] `DoorBrush` preview uses const-safe `DoorBrushPreviewProvider` with zero `const_cast` mutation, zero `map.markChanged()` on hover, valid single-door preview, and fallback + invalid tint.
- [ ] `WallBrush::applyDoor` / `removeDoor` preserve `WallBrush` `ownerBrushId`; erased door no longer resolves to `BrushType::Door` without `clearTileBrushOwnership`.
- [ ] `Alt` click toggles existing doors open <-> closed in both draw and preview.
- [ ] `AUTO_ASSIGN_DOORID` assigns sequential `1..255` house door IDs to real doors on house tiles and preserves them across toggles.
- [ ] No-op `DoorBrush` draw/undraw pushes zero undo entries and does not mark map dirty.
- [ ] Unmatched `WallDecoration` items are preserved on `applyDoor`/`removeDoor`/`switchDoor`.
- [ ] Cross-brush `WallHateMe` is enforced (coordinated with `wall-brush.md`).
- [ ] Locked door highlight/overlay reflects instance `actionId`/`uniqueId`/`doorId` as well as XML `locked_door`.
- [ ] Context menu disables Switch Door on non-brush doors; BrowseTile supports door toggle; Ribbon includes `Hatch Window`; `BrushSettingsPanel` hides `Size` for `DoorBrush`.
- [ ] All modified/new files stay `<= 500` lines and all new `.cpp` files are listed explicitly in `ImguiMapEditor/CMakeLists.txt`.
- [ ] `python tools/check_arch.py` passes cleanly.
- [ ] `.\tools\build.ps1 BrushSmoke -Test`, `.\tools\build.ps1 WallBrushSmoke -Test`, `.\tools\build.ps1 GamePreviewSimulationTests -Test`, and `ctest --test-dir build-ninja -LE gl --output-on-failure` all pass.
