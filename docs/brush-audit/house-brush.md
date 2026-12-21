# HouseBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Verdict: Partial**

- Core tile assignment exists (`ImguiMapEditor/Brushes/Types/HouseBrush.cpp:10-45`): `HouseBrush` is registered in `BrushRegistry`, sets `house_id_` + `ProtectionZone`, supports undo/redo of tile-level `house_id_` and PZ flag via `TileSnapshot`, supports context-menu `Select House`, and round-trips through OTBM and `HouseXmlReader`/`HouseXmlWriter`.
- Four P0 gaps block production usability and data integrity: (1) no House Palette or house-selection UI (ribbon button paints with `houseId_ == 0` no-op); (2) `BrushPreviewFactory` renders a multi-tile footprint while `BrushStroke.cpp:131` classifies `BrushType::House` as `PointLike` (always 1 tile); (3) `House::tiles` is never updated on draw/undraw/erase/undo/redo, corrupting saved `size="..."` in `HouseXmlWriter`; (4) `HouseBrush::draw` lazily inserts a `Domain::House` into `ChunkedMap::houses_` that `HistoryManager` never rolls back on undo.
- Additional P1 parity gaps: unconditional PZ removal on `undraw`, missing `HOUSE_BRUSH_REMOVE_ITEMS`, missing `AUTO_ASSIGN_DOORID` (`getEmptyDoorID()`), missing active-vs-inactive house tinting (`current_house_id` hardcoded to `0`) and extended house shader, missing Shift+Drag area painting, missing house centroid label overlay, and a `Smart`-pick bug in `BrushResolutionDispatch.cpp:193` that picks `HouseExitBrush` instead of `HouseBrush` on house tiles.

### 2. How It Works in RME Redux

- **Class & lifecycle**: `HouseBrush` (`source/brushes/house/house_brush.h:29-65`, `house_brush.cpp:28-90`) holds a non-owning `House* draw_house` (`house_brush.h:64`). `load()` returns `true` (not XML-loaded); `canDraw()` returns `true` (`house_brush.h:41-43`); `canDrag()` returns `true` (`house_brush.h:49-51`); `getLookID()` returns `0`; `getName()` returns `"House Brush"`.
- **Instance management**: `BrushManager` holds `house_brush` (`source/brushes/managers/brush_manager.cpp:44, 162`). `HousePalette` (`source/palette/house/house_palette.cpp:456-811`) binds the selected `House*` via `setHouse(house)` on selection or toggle (`house_palette.cpp:545-559, 577-585, 729-743`). `HousePalette::SetMap` clears `draw_house` on map switch (`house_palette.cpp:606-615`).
- **`draw(BaseMap* map, Tile* tile, void*)`** (`source/brushes/house/house_brush.cpp:64-90`):
  1. `ASSERT(draw_house);`
  2. Captures `old_house_id = tile->getHouseID()`, calls `tile->setHouse(draw_house)` and `tile->setPZ(true)`.
  3. If `Config::HOUSE_BRUSH_REMOVE_ITEMS` is enabled (`settings.cpp:423`, default `false`), removes moveable items: `std::erase_if(tile->items, [](const auto& item) { return item->isNotMoveable() == 0; });` (`house_brush.cpp:69-74`).
  4. If `Config::AUTO_ASSIGN_DOORID` is enabled (`settings.cpp:424`, default `true`), for each `Door*` on the tile with `door->getDoorID() == 0 || old_house_id != 0`, assigns `draw_house->getEmptyDoorID()` (`house_brush.cpp:75-87`; `house.cpp:223-242` scans taken IDs across `house->tiles` and returns first free `1..255`, or `255`).
- **`undraw(BaseMap* map, Tile* tile)`** (`source/brushes/house/house_brush.cpp:49-62`):
  1. Only clears PZ if `tile->isHouseTile()` (`if (tile->isHouseTile()) { tile->setPZ(false); }`).
  2. Calls `tile->setHouse(nullptr)`.
  3. If `Config::AUTO_ASSIGN_DOORID` is enabled, sets `door->setDoorID(0)` on every `Door*` on the tile.
- **Undo/Redo & `House::tiles` sync**: `Action::commit` (`source/editor/action.cpp:195-207, 238-244, 255-264`) and `Action::undo` (`action.cpp:436-448, 473-479, 510-519`) diff `displaced->getHouseID()` vs `insertedTile->getHouseID()` and call `house->removeTile(...)` / `house->addTile(...)` automatically on every `CHANGE_TILE` commit/undo. Note: `HousePalette` add/edit/remove actions (`house_palette.cpp:752-804`) call `map_->doChange()` directly (not undoable).
- **Area painting & post-stroke refresh**: `DrawingController::HandleClick` (`source/rendering/ui/drawing_controller.cpp:59-60, 185-195`) supports multi-tile brush footprints and `Shift+Drag` rectangle/circle fill (`drawing_controller.cpp:326-399`). `HandleRelease` calls `g_gui.UpdateHousePalette(house_id)` (`drawing_controller.cpp:407-414`) to refresh live `sqm` counts.
- **Rendering, preview & overlays**:
  - `MapDrawer::SetupVars` sets `options.current_house_id = brush->as<HouseBrush>()->getHouseID()` (`source/rendering/map_drawer.cpp:68-69`).
  - `HOUSE_SHADER_GLSL` (`source/rendering/shaders/house_shader.h:17-61`) tints active house vs inactive houses using configurable `uHouseActiveWash`/`uHouseInactiveWash` and blend modes (`settings.cpp:538-548`), applying deep shadow tint (`zWash.rgb * 0.55`, `min(0.95, zWash.a * 1.40)`) to non-ground walls/items when `EXT_HOUSE_SHADER` (`settings.cpp:380`, default `true`) is enabled.
  - `BrushOverlayDrawer` (`source/rendering/drawers/overlays/brush_overlay_drawer.cpp:75-83, 145-146, 160-171`) renders `COLOR_HOUSE_BRUSH` using `CURSOR_ALT_*` and `CURSOR_ALT_BLEND_MODE`.
  - `map_overlay_collector.cpp:286-325` emits house centroid tooltip badges via cached `House::getFloorSummary(z)` (`source/game/house.cpp:164-221`).
- **Context menu, palette & maintenance**:
  - `HousePalette` provides town dropdown filter (`All Towns` / town list / `No Town`), search/sort toolbar, house cards (`#idx`, icon, name, ID, rent, `sqm`), `Add`/`Edit`/`Remove`, `House tiles`/`Select exit` toggles, double-click/context-menu `Go to House Exit`.
  - `EditHouseDialog` (`source/palette/house/edit_house_dialog.cpp:18-191`) edits name, town, rent, ID (with `Map::convertHouseTiles` + `Houses::changeId` and duplicate warnings), and guildhall flag.
  - `BrushSelector::SelectHouseBrush` (`source/rendering/ui/brush_selector.cpp:172-187`) picks the tile's house via `MAP_POPUP_MENU_SELECT_HOUSE_BRUSH`.
  - `data/menubar.xml:76` + `source/ui/menubar/menubar_action_manager.cpp:92` exposes `CLEAR_INVALID_HOUSES` (`OnClearHouseTiles`).
- **House metadata (`Houses` / `House`)**: `source/game/house.h:30-145`, `house.cpp:30-287` provides `getEmptyID()`, `addHouse()`, `removeHouse()` (calls `clean()`), `changeId()`, `size()` (counts non-blocking tiles), `getFloorSummary(z)`, `getEmptyDoorID()`, `getDoorPositionByID()`. `House::beds` is `int32_t beds = -1` to distinguish omitted vs explicit `0` in OTBM 5.

### 3. How It Works in Tibia ImGui

- **Class & ownership**: `Brushes::HouseBrush` (`ImguiMapEditor/Brushes/Types/HouseBrush.h:11-32`, `HouseBrush.cpp:1-47`) inherits `IBrush` directly, stores `uint32_t houseId_ = 0`, `name_ = "House"`, returns `BrushType::House` and `lookId = 0`. Owned by app-scoped `BrushController::houseBrush_` (`ImguiMapEditor/Brushes/BrushController.h:379`, registered externally in `BrushController.cpp:55`). `BrushController::initialize` rebinds `map_`, `historyManager_`, `clientData_` on tab switch (`CallbackMediator.cpp:450-451`), so `houseId_` persists across tabs.
- **`draw()`** (`ImguiMapEditor/Brushes/Types/HouseBrush.cpp:10-31`):
  - Returns early if `!tile || houseId_ == 0`.
  - Lazily creates `std::make_unique<Domain::House>(houseId_)` named `"House " + std::to_string(houseId_)` if `!map.getHouse(houseId_)` and calls `map.addHouse(...)`.
  - Calls `tile->setHouseId(houseId_)`, `tile->setHouseBrushId(ctx.ownerBrushId)`, `tile->addFlag(Domain::TileFlag::ProtectionZone)`, `map.markChanged()`.
  - Does **not** call `map.addHouseTile(houseId_, pos)` or remove `pos` from a previous house. Does **not** remove moveable items or assign door IDs.
- **`undraw()`** (`ImguiMapEditor/Brushes/Types/HouseBrush.cpp:33-45`):
  - Returns early if `!tile`.
  - Calls `tile->setHouseId(0)`, `tile->setHouseBrushId(InvalidBrushId)`, **unconditionally** calls `tile->removeFlag(Domain::TileFlag::ProtectionZone)`, `map.markChanged()`.
  - Does **not** call `map.removeHouseTile(...)` or clear door IDs.
- **Stroke & input dispatch**:
  - `BrushStroke.cpp:131` classifies `BrushType::House` as `BrushActionFamily::PointLike`.
  - `getBrushPositionsForCenter()` (`BrushStroke.cpp:149-151`) returns `{center}` for `PointLike`, ignoring `BrushSettingsService` size/shape.
  - `continuePointLikeStroke()` (`BrushStrokeModes.cpp:239-241`) calls `continueDoorLikeStroke()`, which Bresenham-interpolates single-tile positions during drag.
  - `paintRecordedPosition()` (`BrushStroke.cpp:209-243`): `AutoborderEngine::canPlan` returns `false` (unsupported), so it inserts `pos` into `paintedPositions_`, calls `recordTileAndNeighborsBefore(map_, pos)`, calls `paintTileDirect()`, and calls `notifyTilesMutated({pos})` — even when `houseId_ == 0` (no-op).
  - `eraseRecordedPosition()` (`BrushStroke.cpp:290-326`) similarly calls `recordTileAndNeighborsBefore` and `currentBrush_->undraw(*map_, tile)`.
  - `MapInputController.cpp:238-252` treats `HouseBrush` as draggable (`IBrush::isDraggable()` defaults to `true`), using `Ctrl` for erase mode. No `Shift+Drag` area rectangle/circle fill exists.
- **Preview**: `BrushPreviewFactory.cpp:150-156` creates `ZoneBrushPreviewProvider(kHouseBrushColor, settings)` (`kHouseBrushColor = 0x804488FF`, `singleTileOnly = false`). `ZoneBrushPreviewProvider::buildPreview()` (`ZoneBrushPreviewProvider.cpp:51-82`) populates ALL offsets from `brushSettings_->getBrushOffsets()`, rendered by `PreviewOverlay.cpp:224-241` as semi-transparent blue rectangles with borders.
- **Undo/Redo**: `TileSnapshot.cpp:202, 207, 309-310, 315` serializes `house_id_` and `house_brush_id`. `HistoryEntry::applySnapshots` (`HistoryEntry.cpp:66-106`) calls `map->setTile(pos, std::move(tile))` / `map->removeTile(pos)` without updating `House::tiles` or removing auto-created `Domain::House` entries from `map->houses_`.
- **Rendering & overlays**:
  - `ColorFilter::calculateGroundColor` (`ImguiMapEditor/Rendering/ColorFilter.h:49-59`) supports `current_house_id` cyan vs blue tinting, and `ChunkRenderingStrategy::computeViewKey` (`ChunkRenderingStrategy.cpp:167`) keys on `s.show_houses`.
  - Both `TileRenderer.cpp:64` and `TileRendererDiagonal.cpp:132` hardcode `current_house_id = 0` — active house highlighting never activates, and `computeViewKey` does not include `current_house_id`.
  - `ColorFilter::calculateItemColor` (`ColorFilter.h:122-131`) resets non-borders to white (no extended house shader).
  - `OverlayRenderer.cpp:39-64` renders no house labels/centroid badges. `view_settings_.show_houses` defaults to `false` (`Services/ViewSettings.h:39`, `ViewSettings.cpp:28`), toggled via `Ctrl+H` (`HotkeyRegistry.cpp:142`) and `ViewPanel.cpp:169-170`.
- **Context menu, palette & ribbon**:
  - `BrushesPanel.cpp:180-188` activates `HouseBrush` directly with whatever `houseId_` it holds (initially `0`).
  - `MenuBar.cpp:329-330` is a non-functional stub: `renderReduxStub(ICON_FA_HOUSE " House (redux)", "H", "Select the House palette.")`. No House Palette panel or Edit House dialog exists.
  - `MapContextMenuItems.cpp:152` + `MapContextMenuHelpers.h:210-211` offer `Select House` when `tile->isHouseTile()`.
  - **Bug in Smart pick**: `BrushResolutionDispatch.cpp:193` calls `selectHouseExitBrush(tile)` before checking `tile.isHouseTile()` (`line 197`). Inside `BrushResolutionOps.cpp:165-167`, `resolveHouseId()` falls back to `tile.getHouseId()` even when the tile is not an exit, so Smart-picking any house tile selects `HouseExitBrush` instead of `HouseBrush`. Explicit `BrushPickMode::House` (`BrushResolutionDispatch.cpp:94-110`) works correctly.
- **Domain & IO**:
  - `Domain::House` (`ImguiMapEditor/Domain/House.h:11-35`) stores `id`, `name`, `entry_position`, `rent`, `town_id`, `is_guildhall`, `client_id`, `uint32_t beds = 0`, `std::vector<Position> tiles`, with `addTile`/`removeTile`.
  - `ChunkedMap` (`Domain/ChunkedMap.h:331-337`, `ChunkedMap.cpp:402-439`) exposes `addHouse`, `getHouse`, `addHouseTile`, `removeHouseTile`, `getHouses()`, `hasTownWithHouses()`. It lacks `removeHouse`, `getEmptyHouseId`, and `changeHouseId` (`convertHouseTiles`).
  - `OtbmFastTileParser.cpp:362-365` + `OtbmFastMetaParser.cpp:272-277` populate both `tile->setHouseId` and `map.addHouseTile`. `OtbmWriter.cpp:88-95` emits `OtbmNode::HouseTile`, and `OtbmWriter.cpp:266-269` warns on house door IDs > 255.
  - `HouseXmlWriter.cpp:41-67` computes `size` from `house.tiles` when non-empty (filtering `tile->getHouseId() == house.id && !isTileBlocking(tile)`), falling back to a full-map scan **only** when `house.tiles.empty()`. Stale non-empty `house.tiles` omits newly painted tiles from `size` and leaks erased positions.
  - `MapCleanupService::cleanHouseItems` (`Services/Map/MapCleanupService.cpp:67-119`) already exists and removes `item_type->isMoveable()` items from house tiles.
- **Tests**: `Tests/BrushSmokeMainPart3.h:146-160, 228-256` covers `HouseBrush` paint (auto-creates house 42), `PickMode::House` reselection, `EraserBrush` clearing `house_id`, and `HouseXmlWriter`/`Reader` round-trip. `Tests/OtbmParitySidecarTests.h:45-96` and `Tests/OtbmTilePlacementTests.cpp:267-272` test `addHouseTile` dedup/overwrite and `size="2"`. No tests cover multi-tile paint, undo of house metadata, PZ preservation on non-house undraw, `House::tiles` sync, door ID auto-assign, or moveable item removal.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| House palette (list, filter by town, search, sort, Add/Edit/Remove, sqm) | `house_palette.cpp:456-811` | `MenuBar.cpp:329-330` stub only | Missing | P0 |
| Edit House dialog (name, town, rent, ID rename + `convertHouseTiles`, guildhall) | `edit_house_dialog.cpp:18-191` | None | Missing | P0 |
| Multi-tile brush size/shape matches preview | `brush_overlay_drawer.cpp:547-609`, `drawing_controller.cpp:185-195` | Preview multi-tile (`BrushPreviewFactory.cpp:154-155`), commit 1-tile (`BrushStroke.cpp:131,149-151`) | Bug (mismatch) | P0 |
| `House::tiles` stays synced on draw/undraw/erase/undo/redo | `action.cpp:196-207, 238-244, 259-264, 437-448, 474-479, 514-519` | Only `OtbmFastMetaParser.cpp:276` calls `addHouseTile`; `HouseBrush`/`EraserBrush`/`HistoryEntry` skip it | Bug | P0 |
| Undo reverts lazy house creation / house metadata cleanly | Explicit palette create (not in `draw()`); `Action` swaps tiles + syncs `House::tiles` | `HouseBrush.cpp:17-21` creates orphan `Domain::House` never removed on undo | Bug | P0 |
| `undraw` clears PZ only when `tile->isHouseTile()` | `house_brush.cpp:50-52` | `HouseBrush.cpp:39` clears PZ unconditionally | Bug | P1 |
| Smart-pick on house tile resolves `HouseBrush` | `brush_selector.cpp:172-187` | `BrushResolutionDispatch.cpp:193` + `BrushResolutionOps.cpp:165-167` wrongly pick `HouseExitBrush` | Bug | P1 |
| `HOUSE_BRUSH_REMOVE_ITEMS` (remove moveable items on draw) | `house_brush.cpp:69-74`, `settings.cpp:423`, `editor_page.cpp:72-76` | Not implemented in brush (`MapCleanupService::cleanHouseItems` exists separately) | Missing | P1 |
| `AUTO_ASSIGN_DOORID` (`getEmptyDoorID()` on draw, clear to 0 on undraw) | `house_brush.cpp:54-61, 75-87`, `house.cpp:223-242` | Not implemented (`Item::getDoorId/setDoorId` and `OtbmWriter.cpp:266-269` exist) | Missing | P1 |
| Active vs inactive house highlight (`current_house_id`) + cache invalidation | `map_drawer.cpp:68-69`, `house_shader.h:23-61` | `ColorFilter.h:49-55` has logic, but `TileRenderer.cpp:64` & `TileRendererDiagonal.cpp:132` pass `0`; absent from `computeViewKey` | Partial | P1 |
| Extended house shader on walls/non-ground items | `house_shader.h:43-58`, `EXT_HOUSE_SHADER` (`settings.cpp:380`) | `ColorFilter.h:122-131` resets non-borders to white | Missing | P1 |
| `Shift+Drag` area rectangle/circle fill (`canDrag`) | `house_brush.h:49-51`, `drawing_controller.cpp:59, 326-399` | Line interpolation only (`BrushStrokeModes.cpp:239-241`) | Missing | P1 |
| Skip history/mutation notify when `houseId_ == 0` | `ASSERT(draw_house)` (`house_brush.cpp:65`) | `BrushStroke.cpp:238-241` records/notifies no-op click | Partial | P1 |
| House label / centroid overlay (`FloorSummary`) | `house.cpp:164-221`, `map_overlay_collector.cpp:286-325` | None | Missing | P1 |
| `CLEAR_INVALID_HOUSES` map cleanup action | `data/menubar.xml:76`, `menubar_action_manager.cpp:92` | None | Missing | P2 |
| `House::beds` distinguishes omitted (`-1`) vs explicit `0` | `house.h:55`, `map_xml_io.cpp:655, 714` | `Domain/House.h:19` uses `uint32_t beds = 0`; `HouseXmlWriter.cpp:157` skips `0` | Partial | P2 |
| Configurable preview cursor color & blend mode | `brush_overlay_drawer.cpp:75-83, 160-171` | Hardcoded `kHouseBrushColor = 0x804488FF` (`BrushPreviewFactory.cpp:34`) | Partial | P2 |
| House XML load creates missing house & preserves `townid=0` | `map_xml_io.cpp:625-628, 657-663` (skips missing / deletes `townid=0`) | `HouseXmlReader.cpp:25-36` preserves both | Intentional Divergence — ImGui Better | — |
| `HouseBrush` ownership / DI without globals | `g_brush_manager.house_brush`, raw `House*` (`house_brush.h:64`) | `BrushController::houseBrush_` value member, `uint32_t houseId_` | ImGui Better | — |
| `HouseXmlWriter` deterministic sorted output & size fallback | Unordered `std::map` iteration (`map_xml_io.cpp:688`) | Sorted by `id`, deduped `unique_tiles`, fallback scan (`HouseXmlWriter.cpp:54-67, 126-129`) | ImGui Better | — |

### 5. What ImGui Does Better (MUST PRESERVE)

- **No globals or dangling `House*` pointer**: `HouseBrush` stores a `uint32_t houseId_` instead of Redux's raw `House* draw_house` (`house_brush.h:64`), avoiding use-after-free when a house is deleted or replaced.
- **Explicit DI & value ownership**: Owned by `BrushController` (`BrushController.h:379`), registered explicitly via `BrushRegistry::registerExternalBrush` (`BrushController.cpp:55`) without `g_brush_manager`/`g_gui`/`g_settings`.
- **Brush ownership tracking**: `TileExtraData::house_brush_id` (`Domain/Tile.h:64`) is lazily allocated only when needed, keeping empty/plain tiles compact, and serialized in `TileSnapshot.cpp:207, 315`.
- **Non-destructive `HouseXmlReader`**: Preserves houses with missing/zero `townid` with a warning (`HouseXmlReader.cpp:25-29`) and creates `Domain::House` records even if no OTBM tile yet references them (`HouseXmlReader.cpp:31-36`).
- **Sorted, deduplicated `HouseXmlWriter`**: Sorts houses by `id` (`HouseXmlWriter.cpp:126-129`), deduplicates `house.tiles` before counting (`HouseXmlWriter.cpp:54-57`), and skips `create_directories`/XML errors cleanly with descriptive `error_out` strings.
- **Existing reusable cleanup logic**: `MapCleanupService::cleanHouseItems` (`Services/Map/MapCleanupService.cpp:67-119`) already implements moveable-item removal on house tiles and can share its predicate with `HouseBrush`.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **[P0] No House Palette or Edit House UI**: `MenuBar.cpp:329-330` is a stub; `BrushesPanel.cpp:180-188` activates `HouseBrush` with `houseId_ == 0`. Users cannot create, list, filter, edit, rename, change ID, delete, or select houses to paint.
- **[P0] Multi-tile preview vs single-tile commit mismatch**: `BrushPreviewFactory.cpp:154-155` creates `ZoneBrushPreviewProvider(kHouseBrushColor, settings)` (`singleTileOnly = false`), displaying the full brush size/shape, while `BrushStroke.cpp:131, 149-151` maps `BrushType::House` to `PointLike` (always `{center}`).
- **[P0] `House::tiles` desynchronization on every edit/undo/redo**: `HouseBrush::draw` (`HouseBrush.cpp:23`), `HouseBrush::undraw` (`HouseBrush.cpp:37`), `EraserBrush::draw` (`EraserBrush.cpp:86`), and `HistoryEntry::applySnapshots` (`HistoryEntry.cpp:100`) never call `ChunkedMap::addHouseTile`/`removeHouseTile`. Once a house has any non-empty `tiles` vector (e.g. loaded from OTBM), `HouseXmlWriter.cpp:46-66` stops falling back to the full-map scan, so newly painted house tiles are **excluded from saved `size="..."`** and erased positions leak in memory forever.
- **[P0] Undo leaks lazily created `Domain::House` entries**: `HouseBrush::draw` (`HouseBrush.cpp:17-21`) calls `map.addHouse(...)`, which is outside `TileSnapshot`/`HistoryEntry`. Undoing the first paint reverts `tile->house_id_` to `0` while leaving an empty orphan `Domain::House` in `map.houses_`.
- **[P1] `HouseBrush::undraw` strips PZ from non-house tiles**: `HouseBrush.cpp:39` calls `tile->removeFlag(Domain::TileFlag::ProtectionZone)` unconditionally, unlike Redux `house_brush.cpp:50-52` (`if (tile->isHouseTile()) tile->setPZ(false);`).
- **[P1] Smart-pick selects `HouseExitBrush` on house tiles**: `BrushResolutionDispatch.cpp:193` invokes `selectHouseExitBrush(tile)` before `tile.isHouseTile()` (`line 197`), and `BrushResolutionOps.cpp:165-167` falls back to `tile.getHouseId()` even when the tile has no exit marker.
- **[P1] Missing `HOUSE_BRUSH_REMOVE_ITEMS` option & behavior**: Redux `house_brush.cpp:69-74` removes moveable items when painting houses; ImGui has no setting in `SettingsRegistry`/`BrushSettingsService` and does not invoke it in `HouseBrush::draw`.
- **[P1] Missing `AUTO_ASSIGN_DOORID` option & `getEmptyDoorID()`**: Redux `house_brush.cpp:54-61, 75-87` auto-assigns unique door IDs `1..255` on draw (when `doorID == 0 || old_house_id != 0`) and clears to `0` on undraw. ImGui has `Item::getDoorId/setDoorId` (`Domain/Item.h:150-151`) and `OtbmWriter.cpp:266-269` validation, but no brush wiring or `House::getEmptyDoorID()`.
- **[P1] Active house highlight & extended house shader missing**: `TileRenderer.cpp:64` and `TileRendererDiagonal.cpp:132` pass `current_house_id = 0` to `ColorFilter::calculateGroundColor`, `ChunkRenderingStrategy::computeViewKey` (`ChunkRenderingStrategy.cpp:167`) omits `current_house_id`, and `ColorFilter::calculateItemColor` (`ColorFilter.h:122-131`) resets non-borders to white.
- **[P1] Missing `Shift+Drag` rectangle/circle fill**: Redux `drawing_controller.cpp:59, 326-399` fills rectangular/circular areas on `Shift+Drag`; ImGui only line-interpolates strokes.
- **[P1] No-op clicks recorded into stroke & mutation callback**: `BrushStroke.cpp:238-241` inserts `pos`, captures snapshots, and fires `notifyTilesMutated({pos})` even when `houseId_ == 0` causes `HouseBrush::draw` to return immediately.
- **[P1] Missing house centroid label overlay**: Redux `map_overlay_collector.cpp:286-325` draws cached centroid badges (`House::getFloorSummary`, `house.cpp:164-221`) when `show_houses` is enabled; ImGui `OverlayRenderer.cpp:39-64` has no house overlay.
- **[P2] Missing `CLEAR_INVALID_HOUSES` action & `ChunkedMap` house lifecycle helpers**: `ChunkedMap` lacks `removeHouse`, `getEmptyHouseId`, and `changeHouseId` (`convertHouseTiles`), plus a menu action matching Redux `menubar_action_manager.cpp:92`.
- **[P2] `House::beds` lossy default (`uint32_t` `0` vs `int32_t` `-1`)**: `Domain/House.h:19` cannot distinguish omitted `beds` from explicit `beds="0"` on OTBM 5 round-trip (`HouseXmlWriter.cpp:157` drops `beds == 0`).
- **[P2] Fixed preview color & global `houseId_` across tabs**: `BrushPreviewFactory.cpp:34` hardcodes `0x804488FF`; `BrushController::houseBrush_` retains `houseId_` when switching tabs (unlike Redux `house_palette.cpp:606-615`).
- **[Intentional Divergence — ImGui Better]**: `HouseXmlReader.cpp:25-36` preserves houses with missing/zero `townid` and houses not yet referenced by any tile, instead of silently dropping them as Redux `map_xml_io.cpp:625-628, 657-663` does.

### 7. Related data/ & XML Findings

- Neither repo defines `<brush type="house">` entries in `data/*/brushes/brushes.xml` or `data/*/tilesets/` — `HouseBrush` is constructed programmatically in both (`BrushController.h:379`, `brush_manager.cpp:44`). Matches Redux comment (`house_brush.h:25`).
- No sample `*-house.xml` or `houses.xml` fixtures exist under `data/` in either repo.
- Redux `data/menubar.xml:11, 76, 166, 190` defines: `h - house palette`, `CLEAR_INVALID_HOUSES`, `EXT_HOUSE_SHADER`, `SHOW_HOUSES` (`Ctrl+H`). ImGui has no `data/menubar.xml`; `MenuBar.cpp:329-330` stubs House palette and `HotkeyRegistry.cpp:142` binds `Ctrl+H` to `SHOW_HOUSES` (note `H` itself is unbound).
- `HouseXmlReader.cpp:49-50` reads `beds` as `as_int(0)` clamped to `uint32_t`, and `HouseXmlWriter.cpp:157-159` omits `beds` when `0` and `clientid` when `0`. Redux `map_xml_io.cpp:654-655, 712-717` writes `clientid` unconditionally for OTBM 5 and `beds` whenever `beds >= 0` (using `-1` sentinel for omitted).
- `HouseXmlReader.cpp:44` uses `uint32_t rent` vs Redux `int rent` (`house.h:48`). Safe for non-negative rents (Redux `edit_house_dialog.cpp:126` forbids `< 0`).
- `HouseXmlWriter.cpp:149-150` writes `size` from `house.tiles` whenever non-empty — directly amplifying the P0 `House::tiles` desync bug.
- `data/760/tilesets/raw/House Furniture.xml` and `data/*/items/items.xml` contain "house" only in raw item descriptions/names — unrelated to `HouseBrush`.

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**:
  1. Align `HouseBrush` footprint semantics between preview (`ZoneBrushPreviewProvider`) and commit (`BrushStroke.cpp`).
  2. Maintain `Domain::House::tiles` accurately across draw, undraw, erase, undo, and redo.
  3. Fix undo/redo of lazy house creation (or require explicit house selection via `ChunkedMap::addHouse` + history-safe fallback).
  4. Fix `HouseBrush::undraw` PZ guard and Smart-pick `HouseExitBrush` shadowing bug.
  5. Add `ChunkedMap` house lifecycle helpers (`removeHouse`, `getEmptyHouseId`, `changeHouseId`, `clearInvalidHouses`) and `House::getEmptyDoorID()` + `House::FloorSummary`.
  6. Add `house_brush_remove_items` and `auto_assign_door_id` settings (in `BrushSettingsService` / `SettingsRegistry`) and implement both in `HouseBrush`.
  7. Wire `current_house_id` into `TileRenderer`, `TileRendererDiagonal`, and `ChunkRenderingStrategy::computeViewKey`, plus optional `ext_house_shader` item tinting.
  8. Deliver House Palette panel + Edit House dialog wired to `MenuBar.cpp:329-330`, `DialogContainer`, and `CallbackMediator`, plus centroid label overlay in `OverlayManager`.
- **Non-Goals**:
  - Do not port Redux globals (`g_gui`, `g_brush_manager`, `g_settings`), raw `House*` brush pointers, or wxWidgets widgets.
  - Do not alter `HouseXmlReader`'s preservation of `townid=0` or unreferenced houses.
  - Do not touch `Services/Brushes/*LookupTable.inc`.
  - Do not implement multi-house exit lists here (owned by `house-exit-brush.md`).

### 2. Cross-Plan Dependencies

- **`house-exit-brush.md` (shared P0 foundation)**: Both brushes depend on (a) the new House Palette panel & Edit House dialog, (b) `ChunkedMap` house lifecycle helpers (`removeHouse` must also clear `entry_position` and exit tile markers across the shared house-exit storage), (c) fixing the `BrushResolutionDispatch.cpp:193` / `BrushResolutionOps.cpp:165-167` Smart-pick bug (otherwise house tiles resolve to `HouseExitBrush`), and (d) `show_houses` overlay plumbing (`OverlayManager` / `OverlayCollector`).
- **`eraser-brush.md`**: `EraserBrush::draw` (`ImguiMapEditor/Brushes/Types/EraserBrush.cpp:86`) must call `map.removeHouseTile(tile->getHouseId(), tile->getPosition())` before `tile->setHouseId(0)` (and coordinate exit clearing with `house-exit-brush.md`).
- **`door-brush.md` / `wall-brush.md`**: `AUTO_ASSIGN_DOORID` depends on a consistent `isRealDoor()` / `Domain::ItemType::isDoor()` predicate shared with `DoorBrush` and `OtbmWriter` (which already checks `doorId > 255` at `OtbmWriter.cpp:266-269`). Note: `DoorBrush` itself does not assign house door IDs in Redux unless inside a house tile; confirm contract with `door-brush.md`.
- **`settings` / preferences UI**: Adding `house_brush_remove_items`, `auto_assign_door_id`, and `ext_house_shader` extends `Services/BrushSettingsService` and `Services/ViewSettings` (`SettingsRegistry`).

### 3. Architecture & Layer Compliance

- Strictly respect `AGENTS.md` forbidden edges (verified by `python tools/check_arch.py`).
- **500-line ceiling check** (current counts from source):
  - `Domain/ChunkedMap.cpp` is **468 lines** — add new house lifecycle helpers in a new `Domain/ChunkedMapHouses.cpp` (register in `ImguiMapEditor/CMakeLists.txt`).
  - `Brushes/BrushController.h` is **485 lines** — avoid growing it beyond 500 lines; put house selection helpers on `HouseBrush` / `BrushSystem` or extract a small header if needed.
  - `Brushes/BrushStroke.cpp` is **439 lines** — keep edits minimal (only `getActionFamily` classification and `canDraw` guard).
  - `Rendering/Map/TileRenderer.cpp` is **475 lines** — pass `current_house_id` as a compact field on existing view/frame context rather than adding bulk logic.
  - `Presentation/Overlays/HouseOverlay.h/.cpp` — create as new standalone files (registered in `OverlayManager` and `CMakeLists.txt`), modeling after `WaypointOverlay`.
  - `UI/Panels/HousePalettePanel.h/.cpp` and `UI/Dialogs/House/EditHouseDialog.h/.cpp` (+ `Presentation/Dialogs/HouseDialogController.h/.cpp` if following `add-dialog` skill) — keep each file `<= 500` lines and ImGui-only; mutations flow `View -> Controller -> Service/Domain`.
- Every new `.cpp` must be added to its matching `*_SOURCES` list in `ImguiMapEditor/CMakeLists.txt` (no globs).
- All UI dialogs follow `AGENTS.md` Pattern A (`[OK] [Cancel]`, uniform sibling width/height), Verdana typography (`Typography::ScopedFont`), square icon-only compact toolbar buttons with tooltips, and ASCII-safe labels.

### 4. Ordered Implementation Steps

1. **Domain helpers (`Domain/House.h`, new `Domain/ChunkedMapHouses.cpp`, `Domain/ChunkedMap.h`, `CMakeLists.txt`)**:
   - Change `Domain::House::beds` from `uint32_t beds = 0` to `int32_t beds = -1` (update `ChunkedMap.cpp:198`, `HouseXmlReader.cpp:49-50`, `HouseXmlWriter.cpp:157-159`, `Tests/OtbmParitySidecarTests.h:94`).
   - Add `struct FloorSummary { int count = 0; int min_x = 0; int max_x = 0; int min_y = 0; int max_y = 0; Position best_tile; };` and `[[nodiscard]] const FloorSummary& getFloorSummary(const PositionList& ...) const;` (cached with `summary_valid_` invalidated in `addTile`/`removeTile`).
   - Add `[[nodiscard]] uint8_t getEmptyDoorID(const ChunkedMap& map) const;` in a small `Domain/House.cpp` (collect `item->getDoorId()` across `tiles` where item's `ItemType::isDoor()`, return first free `1..255`, or `255`). Wait: check `Domain/House.cpp` includes — only `Domain/ChunkedMap.h`, `Domain/Tile.h`, `Domain/Item.h`, `Domain/ItemType.h` (pure `Domain`, zero outer deps).
   - Add in `Domain/ChunkedMapHouses.cpp` (declared in `ChunkedMap.h`):
     - `[[nodiscard]] uint32_t getEmptyHouseId() const;`
     - `bool removeHouse(uint32_t house_id);` (clears `tile->setHouseId(0)` and `house_brush_id` on every tile in `house->tiles`, clears exit link — coordinated with `house-exit-brush.md` — erases from `houses_`, calls `markChanged()`).
     - `bool changeHouseId(uint32_t old_id, uint32_t new_id);` (rejects `new_id == 0` or collision; remaps `houses_`, rewrites `tile->setHouseId(new_id)` for all tiles in `house->tiles` and updates exit records via `house-exit-brush.md` API).
     - `size_t clearInvalidHouses();` (scans all tiles; clears `house_id_` on any tile whose `house_id_` is not in `houses_`).
     - Ensure `ChunkedMap::addHouseTile` / `removeHouseTile` keep `house->invalidateSummary()` updated.
2. **Fix `House::tiles` sync in `HistoryEntry` and `EraserBrush`**:
   - In `Domain/History/HistoryEntry.cpp:98-105` (`applySnapshots`), capture `const uint32_t prevHouseId = existingTile ? existingTile->getHouseId() : 0;` before `map->setTile`/`map->removeTile`, and capture `nextHouseId = tile ? tile->getHouseId() : 0;`. If `prevHouseId != nextHouseId`: call `map->removeHouseTile(prevHouseId, pos)` (if `!= 0`) and `map->addHouseTile(nextHouseId, pos)` (if `!= 0`).
   - Also check `HistoryEntry` lazy-house rollback: prefer removing lazy creation from `HouseBrush::draw` once the House Palette exists, **OR** store `std::optional<uint32_t> created_house_id_` on `HistoryEntry` (or record `if (!map.getHouse(houseId_))` inside `HistoryManager`) so undoing the first draw removes an auto-created empty house. Note: if keeping auto-creation for headless callers/tests (`BrushSmokeMainPart3.h:147-155`), adding `recordHouseCreated` / checking `house->tiles.empty()` on undo keeps existing tests passing cleanly.
   - In `Brushes/Types/EraserBrush.cpp:86`, call `map.removeHouseTile(tile->getHouseId(), tile->getPosition());` before `tile->setHouseId(0);`.
3. **Fix `HouseBrush` parity, `canDraw`, PZ guard, item removal, and door IDs**:
   - Add settings in `Services/BrushSettingsService.h/.cpp` (persisted via `loadFromConfig`/`saveToConfig`):
     - `bool house_brush_remove_items_ = false;` (`getHouseBrushRemoveItems()` / `setHouseBrushRemoveItems(bool)`)
     - `bool auto_assign_door_id_ = true;` (`getAutoAssignDoorId()` / `setAutoAssignDoorId(bool)`)
   - Update `Brushes/Types/HouseBrush.h/.cpp`:
     - Override `bool canDraw(const Domain::ChunkedMap&, const Domain::Position&) const override { return houseId_ != 0; }` so `houseId_ == 0` never triggers history/notification overhead in `BrushStroke.cpp:238-241`.
     - Wait: keep `BrushSmokeMainPart3.h:147-155` contract in mind — `houseId_ = 42` passes `canDraw`; if `map.getHouse(42)` does not exist yet, `draw()` still creates it (tracked by history).
     - In `draw(map, tile, ctx)`:
       1. `if (!tile || houseId_ == 0) return;`
       2. `const uint32_t oldHouseId = tile->getHouseId();`
       3. Ensure house exists (`map.addHouse` + notify history if newly created).
       4. If `oldHouseId != 0 && oldHouseId != houseId_`, call `map.removeHouseTile(oldHouseId, tile->getPosition())`.
       5. `tile->setHouseId(houseId_); tile->setHouseBrushId(ctx.ownerBrushId); map.addHouseTile(houseId_, tile->getPosition()); tile->addFlag(Domain::TileFlag::ProtectionZone);`
       6. If `ctx.brushSettings && ctx.brushSettings->getHouseBrushRemoveItems()`: remove items where `type && type->isMoveable()` (extract shared helper with `MapCleanupService::cleanHouseItems`).
       7. If `ctx.brushSettings && ctx.brushSettings->getAutoAssignDoorId()`: for each item where `type && type->isDoor()` and `(item->getDoorId() == 0 || oldHouseId != 0)`, call `item->setDoorId(house->getEmptyDoorID(map))` (only if `oldHouseId != houseId_` or `doorId == 0` to avoid renumbering unchanged doors unnecessarily; match Redux `house_brush.cpp:79`).
     - In `undraw(map, tile)`:
       1. `if (!tile) return;`
       2. `const uint32_t oldHouseId = tile->getHouseId();`
       3. `if (tile->isHouseTile()) { tile->removeFlag(Domain::TileFlag::ProtectionZone); }` (fixes P1 unconditional PZ wipe!).
       4. `if (oldHouseId != 0) { map.removeHouseTile(oldHouseId, tile->getPosition()); }`
       5. `tile->setHouseId(0); tile->setHouseBrushId(InvalidBrushId);`
       6. Clear `item->setDoorId(0)` for doors when `auto_assign_door_id` is enabled (note: `IBrush::undraw(map, tile)` currently has no `DrawContext` parameter — add an optional overload or store the `const BrushSettingsService*` on `HouseBrush` via `BrushController::setBrushSettingsService`, preserving the `IBrush` interface for all other brushes).
     - Rename display name to `"House Brush"` (or keep `"House"` if UI depends on it — check `BrushRegistry` normalized lookup).
4. **Fix footprint preview/commit parity & Smart-pick bug**:
   - In `Brushes/BrushStroke.cpp:131`, move `case BrushType::House:` from `BrushActionFamily::PointLike` to `BrushActionFamily::GroundLike`! Now `getBrushPositionsForCenter()` uses `brushSettingsService_->getBrushPositions(center)`, matching `ZoneBrushPreviewProvider(kHouseBrushColor, settings)` (`BrushPreviewFactory.cpp:154-155`).
   - Add `Shift+Drag` rectangular/circular area fill for `GroundLike` brushes (or specifically `HouseBrush`) in `MapInputController` / `BrushController`, gated cleanly so normal drag still Bresenham-interpolates.
   - Fix `Brushes/BrushResolutionOps.cpp:165-167`: remove the `if (tile.getHouseId() != 0) return tile.getHouseId();` fallback inside `selectHouseExitBrush()`! A tile is only a house exit if it has an exit marker or matches a house's `entry_position`. Verify `BrushResolutionDispatch.cpp:193-208` then selects `HouseBrush` on ordinary house tiles.
   - Reset `houseBrush_.setHouseId(0)` (and `houseExitBrush_.setHouseId(0)`) on active-tab switch if the target map does not contain that `houseId_`.
   - In `BrushStroke.cpp:238-241` and `BrushStrokeModes.cpp:54-61`, guard `paintRecordedPosition`/`paintRecordedPositions` with `currentBrush_->canDraw(*map_, pos)` before inserting into `paintedPositions_`, recording history, or calling `notifyTilesMutated` (note: check `GroundBrush`/`DoodadBrush` side effects first — or gate inside `HouseBrush` / `HouseExitBrush` branches).
5. **Active house highlight, extended shader & centroid label overlay**:
   - Add `bool ext_house_shader = true;` to `Services/ViewSettings.h/.cpp` (`view.ext_house_shader`).
   - Pass `uint32_t current_house_id` (derived from active `HouseBrush` / `HouseExitBrush`, else `0`) into `TileRenderer` / `TileRendererDiagonal` (replacing hardcoded `0` at `TileRenderer.cpp:64` and `TileRendererDiagonal.cpp:132`).
   - Mix `current_house_id` into `ChunkRenderingStrategy::computeViewKey` (`ChunkRenderingStrategy.cpp:160-177`) using upper bits (`<< 16` or separate `uint64_t house_key` field on `CachedChunk` so `house_id > 65535` doesn't collide!).
   - Extend `Rendering/ColorFilter.h:122-131` (or `TileRenderer` item pass + `ChunkRenderingStrategy` parity!) to apply deep shadow tint on non-ground items/walls when `settings.show_houses && settings.ext_house_shader && tile.isHouseTile()` (keeping `renderCached` and `renderDynamic` pixel-identical per `AGENTS.md`).
   - Create `Presentation/Overlays/HouseOverlay.h/.cpp` (owned by `OverlayManager`, gated by `view_settings_.show_houses` and LOD threshold) rendering house name/ID/rent/sqm centroid labels using `Domain::House::getFloorSummary(floor_z)`.
   - Optionally make `ZoneBrushPreviewProvider` color configurable from `Services/ViewSettings` / theme tokens.
6. **House Palette UI, Edit House Dialog & Menu wiring**:
   - Add `UI/Panels/HousePalettePanel.h/.cpp`: town filter combo (`All Towns` / towns / `No Town`), search/sort bar, selectable house list showing `#`, icon, name, ID, rent, live `sqm` (`house->tiles` non-blocking count), compact uniform square toolbar buttons (`Add`, `Edit`, `Remove` with tooltips), `House tiles` / `Select exit` toggle buttons, double-click `Go to Exit`.
   - Add `UI/Dialogs/House/EditHouseDialog.h/.cpp` (value member in `DialogContainer`, rendered in `RenderOrchestrator`): edits `name`, `town_id`, `rent`, `id` (with duplicate check + warning + `map.changeHouseId`), `is_guildhall`, `beds`, `client_id`. Pattern A buttons: `[OK] [Cancel]`.
   - Replace `MenuBar.cpp:329-330` stub with real House Palette toggle wired in `CallbackMediator`; add `CLEAR_INVALID_HOUSES` menu action calling `map.clearInvalidHouses()` (with `HistoryManager` recording or confirmation dialog).
   - Add `House brush removes moveable items` and `Auto-assign door IDs` checkboxes to the Editor Preferences dialog (bound to `BrushSettingsService`).

### 5. Data / XML Updates

- No changes required to `data/*/brushes/brushes.xml`, `data/*/tilesets/`, or `Services/Brushes/*LookupTable.inc`.
- `IO/HouseXmlReader.cpp:49-50`: read `const int raw_beds = houseNode.attribute("beds").as_int(-1); house->beds = raw_beds >= 0 ? raw_beds : -1;` (matches Redux `map_xml_io.cpp:655`).
- `IO/HouseXmlWriter.cpp:157-159`: emit `beds` whenever `house->beds >= 0` (preserving explicit `beds="0"` on OTBM 5 round-trip).
- `HouseXmlWriter.cpp:41-67`: unchanged once `House::tiles` stays synced (consider keeping fallback scan when `house.tiles.empty()` for freshly imported maps).

### 6. Verification & Test Plan

- Run architecture guard: `python tools/check_arch.py` (must pass: zero forbidden includes, all files `<= 500` lines, all new `.cpp` in `CMakeLists.txt`).
- Existing CTest targets (must remain green):
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 OtbmRoundTripTests -Test`
  - `.\tools\build.ps1 OtbmTilePlacementTests -Test`
  - `.\tools\build.ps1 OtbmParityRegressionTests -Test`
  - `.\tools\build.ps1 HistoryManagerTests -Test`
  - `.\tools\build.ps1 BrushSettingsTests -Test` (requires GL / `-LE gl` skips it)
- New standalone CTest `require(...)` cases (add in `Tests/BrushSmokeMainPart3.h` or a new `Tests/HouseBrushTests.cpp` registered with `add_tme_test(HouseBrushTests Tests/HouseBrushTests.cpp LABELS brush core)`):
  1. **Multi-tile preview/commit parity**: set `BrushSettingsService` size 3x3 Square (and Circle), assert `HouseBrush` preview offset count == number of tiles painted with `houseId_` by `applyBrush`.
  2. **`House::tiles` sync on draw/overwrite/undraw/erase/undo/redo**: paint tile to house 1 -> assert `house1->tiles` contains `pos`; repaint to house 2 -> removed from house 1, added to house 2; `undraw` -> removed from house 2; `undo` -> back in house 2; `redo` -> removed; `EraserBrush` -> removed; write `houses.xml` and `require(xml.find("size=\"...\"") != npos)` matches exact non-blocking tile count.
  3. **Undo removes orphan auto-created house**: draw with unused `houseId_ = 777` -> `map.getHouse(777) != nullptr`; `history.undo(...)` -> tile `houseId == 0` AND `map.getHouse(777) == nullptr` (or explicit-only policy verified).
  4. **PZ preservation on non-house `undraw`**: set PZ on non-house tile, call `HouseBrush::undraw` -> `require(tile->hasFlag(TileFlag::ProtectionZone))`. House tile `undraw` -> `require(!tile->hasFlag(TileFlag::ProtectionZone))`.
  5. **`HOUSE_BRUSH_REMOVE_ITEMS`**: enable setting, place moveable + non-moveable items, draw house -> moveable removed, non-moveable kept; disable setting -> both kept.
  6. **`AUTO_ASSIGN_DOORID`**: enable setting, place two doors on tiles in house 10 -> IDs assigned `1`, `2` (unique); overwrite from house 10 to house 20 -> reassigned from house 20's `getEmptyDoorID()`; `undraw` -> door ID cleared to `0`.
  7. **Smart-pick bug regression**: paint house tile (not exit) -> `resolveBrushFromTile(tile, BrushPickMode::Smart)` returns `BrushType::House` with matching `houseId`, NOT `BrushType::HouseExit`.
  8. **`houseId_ == 0` no-op**: `canDraw` returns `false`, `applyBrush` returns `false`, `history.entryCount()` unchanged.
  9. **House lifecycle helpers**: `getEmptyHouseId()`, `changeHouseId(1, 5)` updates tiles + `houses_` map, `removeHouse(5)` clears tiles, `clearInvalidHouses()` removes orphan `house_id_` tiles.
  10. **`beds` sentinel round-trip**: `beds = -1` omitted, `beds = 0` written as `beds="0"` and read back as `0`.

### 7. Definition of Done

- [ ] `HouseBrush` preview and commit footprints match identically across Square/Circle sizes.
- [ ] `Domain::House::tiles` stays exact across `draw`, `undraw`, `EraserBrush`, `undo`, and `redo`; `HouseXmlWriter` `size` matches live map after edits.
- [ ] Undoing first paint never leaves an orphan `Domain::House` in `ChunkedMap`.
- [ ] `HouseBrush::undraw` only clears `ProtectionZone` when `tile->isHouseTile()`.
- [ ] Smart-pick on a non-exit house tile selects `HouseBrush` (not `HouseExitBrush`).
- [ ] `HOUSE_BRUSH_REMOVE_ITEMS` and `AUTO_ASSIGN_DOORID` implemented, persisted in `BrushSettingsService`/`SettingsRegistry`, and tested.
- [ ] Active vs inactive house highlight updates `TileRenderer`, `TileRendererDiagonal`, and `ChunkRenderingStrategy` cache key (and `renderCached` == `renderDynamic` pixel parity preserved).
- [ ] House Palette panel, Edit House dialog (Pattern A CTA order), `HouseOverlay` centroid labels, and `MenuBar` wiring replace the `House (redux)` stub.
- [ ] `House::beds` uses `-1` sentinel across `Domain`, `HouseXmlReader`, and `HouseXmlWriter`.
- [ ] `python tools/check_arch.py` passes with zero errors and all files `<= 500` lines.
- [ ] `.\tools\build.ps1 HouseBrushTests -Test`, `.\tools\build.ps1 BrushSmoke -Test`, `.\tools\build.ps1 OtbmRoundTripTests -Test`, `.\tools\build.ps1 OtbmTilePlacementTests -Test`, `.\tools\build.ps1 HistoryManagerTests -Test`, and `.\tools\build.ps1 -App` all pass.
