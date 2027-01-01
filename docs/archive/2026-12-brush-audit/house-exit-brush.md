# HouseExitBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Verdict: Partial**

- `HouseExitBrush` (`ImguiMapEditor/Brushes/Types/HouseExitBrush.h:7-25`, `HouseExitBrush.cpp:1-47`) is implemented and registered in `BrushRegistry`, disables dragging (`isDraggable() == false`), restricts preview to single tile (`ZoneBrushPreviewProvider(..., true)`), excludes brush size controls (`BrushToolOptionsModel.cpp:19-20`), checks `!tile || !tile->hasGround() || tile->isHouseTile() || houseId_ == 0`, clears the previous exit tile for the same house, and round-trips `entryx`/`entryy`/`entryz` through `HouseXmlReader`/`HouseXmlWriter`.
- Four P0 parity/correctness gaps block real-world use: (1) undo/redo does **not** record `House::entry_position` or `previousTile` (when >1 tile away), completely desynchronizing undo/redo and saved XML; (2) no House Palette / exit selection UI (ribbon button activates `houseId_ == 0` no-op); (3) missing `canDraw()` override and blocking-tile validation (`!tile->isBlocking()`) — exits can be placed on walls/mountains/blocking tiles; (4) single scalar `TileExtraData::house_exit_house_id` instead of a list (`HouseExitList`), so multiple houses sharing an exit tile silently overwrite/wipe each other's markers.
- P1 gaps include a missing in-viewport `"ENTRY"` indicator overlay, missing `canDraw` validity color / `"ENTRY"` preview badge, missing user status messages explaining invalid clicks, `EraserBrush` leaving dangling `House::entry_position`, `BrushPickMode::HouseExit` disabled in `MapContextMenuHelpers.h:222`, and a Smart-pick bug in `BrushResolutionOps.cpp:165-167` that resolves ordinary house tiles to `HouseExitBrush`.

### 2. How It Works in RME Redux

- **Class & contract**: `HouseExitBrush` (`source/brushes/house/house_exit_brush.h:28-66`, `house_exit_brush.cpp:27-67`) stores `uint32_t draw_house = 0` (house ID, not pointer — avoids dangling pointer).
  - `load()` returns `true` (not XML-loaded).
  - `canDrag() == false`, `canSmear() == false`, `oneSizeFitsAll() == true` (`house_exit_brush.h:44-52`).
  - `getLookID() == 0`, `getName() == "House Exit Brush"`.
  - `draw()` and `undraw()` both `ASSERT(false)` (`house_exit_brush.cpp:59-67`) — mutations go exclusively through `DrawOperations::draw` and `Action` (`CHANGE_MOVE_HOUSE_EXIT`).
- **Validation (`canDraw`)** (`source/brushes/house/house_exit_brush.cpp:45-57`):
  1. `draw_house == 0` -> `false`.
  2. `!tile || !tile->hasGround()` -> `false`.
  3. `tile->isHouseTile() || tile->isBlocking()` -> `false`.
  4. Otherwise `true`.
- **Click & status feedback**:
  - `DrawingController::HandleClick` (`source/rendering/ui/drawing_controller.cpp:173-176`) treats `HouseExitBrush` as `oneSizeFitsAll()` and calls `editor.draw(mouse_map_pos, alt_down)` directly (never enters `drawing`/`dragging_draw`).
  - `DrawOperations::draw` (`source/editor/operations/draw_operations.cpp:311-337`) re-checks `canDraw()`, prints explicit failure reasons (`no house selected` / `on void` / `inside a house tile` / `on a blocking tile`), creates `Change::Create(house, offset)` (`CHANGE_MOVE_HOUSE_EXIT`), commits via `ActionQueue`, and prints `House "{name}" (ID: {id}) exit set to (x, y, z)`.
- **Undo/Redo (`CHANGE_MOVE_HOUSE_EXIT`)** (`source/editor/action.cpp:73-79, 290-310, 542-561`):
  - `Change::Create(house, where)` stores `HouseExitChangeData { .houseId, .pos }`.
  - Both `Action::commit` and `Action::undo` call `whathouse->setExit(newpos)`, swap `p.pos = oldpos`, and mark both `oldpos` and `newpos` dirty for rendering and minimap.
- **Multi-house exit list & `House::setExit`**:
  - `TileLocation::house_exits` (`source/map/map_region.h:48, 108-120`) stores `std::unique_ptr<HouseExitList>` (`std::vector<uint32_t>`), allowing **multiple houses** to share the same exit tile.
  - `TileOperations::addHouseExit` / `removeHouseExit` (`source/map/tile_operations.cpp:444-463`) push/erase `h->getID()` on `house_exits`.
  - `Tile::isHouseExit()` (`source/map/tile.cpp:131-134`) checks `house_exits && !house_exits->empty()`; `Tile::hasHouseExit(id)` (`tile.cpp:137-142`) checks membership.
  - `House::setExit(Map*, const Position&)` (`source/game/house.cpp:263-283`) early-returns if `pos == exit || pos == Position()`, removes `this` from `oldexit`, calls `createTile` if `newexit` is missing, calls `addHouseExit(newexit, this)`, and updates `exit = pos`. (Note: `pos == Position()` sentinel cannot clear an exit via `setExit` — so undoing the *first* exit placement from `{0,0,0}` does **not** actually clear `exit` back to `{0,0,0}`!)
  - `House::clean()` (`source/game/house.cpp:129-132`) calls `TileOperations::removeHouseExit(tile, this)` when a house is deleted.
- **Rendering, preview & UI**:
  - `MarkerDrawer::draw` (`source/rendering/drawers/overlays/marker_drawer.cpp:22-25`) and `chunk_cache_manager.cpp:843` render `TileIndicatorType::HouseEntry` (`"ENTRY"` blue frame + wash) whenever `options.show_houses && tile->isHouseExit()`.
  - `BrushOverlayDrawer` (`source/rendering/drawers/overlays/brush_overlay_drawer.cpp:553, 578-582`) renders a single-tile `TileIndicatorType::HouseEntry` indicator preview at cursor.
  - `MapDrawer::SetupVars` (`source/rendering/map_drawer.cpp:70-71`) sets `options.current_house_id = brush->as<HouseExitBrush>()->getHouseID()` so the owning house highlights while placing its exit.
  - `ToolOptionsSurface::HasBrushSizeControls` (`source/ui/tool_options_surface.cpp:528-534`) hides brush size controls for `HouseExitBrush`.
  - `HousePalette` (`source/palette/house/house_palette.cpp:520-524, 587-595, 358-367, 385, 806-811`) provides the `"Select exit"` toggle and double-click / context-menu `"Go to House Exit"`.
- **XML loading (`MapXMLIO::loadHouses`)** (`source/io/map_xml_io.cpp:636-644`): Calls `house->setExit(exitPos)` when `exitPos.x != 0 && exitPos.y != 0` (which creates the tile if missing and appends to `house_exits`).

### 3. How It Works in Tibia ImGui

- **Class & ownership**: `Brushes::HouseExitBrush` (`ImguiMapEditor/Brushes/Types/HouseExitBrush.h:7-25`, `HouseExitBrush.cpp:1-47`) inherits `BrushBase("House Exit", 0, false)`, returns `BrushType::HouseExit`, `isDraggable() == false`, stores `uint32_t houseId_ = 0`. Owned by `BrushController::houseExitBrush_` (`BrushController.h:380`), registered via `BrushController.cpp:56`. Does **not** override `canDraw` (inherits `IBrush::canDraw` returning `true`, `IBrush.h:188-191`).
- **`draw(map, tile, ctx)`** (`ImguiMapEditor/Brushes/Types/HouseExitBrush.cpp:12-30`):
  1. Guards `if (!tile || !tile->hasGround() || tile->isHouseTile() || houseId_ == 0) return;` — does **not** check blocking items or blocking ground.
  2. Looks up `auto *house = map.getHouse(houseId_);`. If missing, does nothing.
  3. If `house->entry_position != Domain::Position{}` and `previousTile = map.getTile(house->entry_position)` exists, clears `previousTile->setHouseExitBrushId(InvalidBrushId)` and `previousTile->setHouseExitHouseId(0)` — regardless of whether another house also exits there.
  4. Sets `house->entry_position = tile->getPosition()`, `tile->setHouseExitBrushId(ctx.ownerBrushId)`, `tile->setHouseExitHouseId(houseId_)`, `map.markChanged()`.
- **`undraw(map, tile)`** (`ImguiMapEditor/Brushes/Types/HouseExitBrush.cpp:32-45`):
  - If `house` exists and `house->entry_position == tile->getPosition()`, clears `house->entry_position = {}`, `tile->setHouseExitBrushId(InvalidBrushId)`, `tile->setHouseExitHouseId(0)`, `map.markChanged()`.
- **Input & stroke dispatch**:
  - `MapInputController::onLeftDragStart` (`Controllers/MapInputController.cpp:241-246`) checks `!brush->isDraggable()` and calls `applyBrush(pos, modifiers)` / `eraseBrush(pos, modifiers)` directly (single click, never starts drag stroke).
  - `BrushVariationOps.cpp:45-47` dispatches `PointLike` -> `paintRecordedPosition(pos, modifiers)`.
  - `BrushStroke.cpp:238-241` inserts `pos` into `paintedPositions_`, calls `recordTileAndNeighborsBefore(map_, pos)` (**does not record `house->entry_position` / `previousTile`!**), calls `paintTileDirect()`, and fires `notifyTilesMutated({pos})` even if `draw()` returned early (invalid tile or `houseId_ == 0`).
  - Note: if a caller invokes `beginStroke()` + `continueStroke()` directly (bypassing `MapInputController`), `BrushStrokeModes.cpp:239-241` delegates `PointLike` to `continueDoorLikeStroke()`, which Bresenham-interpolates drag positions without checking `isDraggable()`.
- **Tile storage (single scalar)**: `Domain::TileExtraData` (`ImguiMapEditor/Domain/Tile.h:65-66`) stores single `BrushId house_exit_brush_id` and single `uint32_t house_exit_house_id = 0` (serialized in `TileSnapshot.cpp:208-209, 316-317`). There is no `HouseExitList`, no `Tile::isHouseExit()`, and no `Tile::hasHouseExit(id)`.
- **Undo/Redo gap**: `HistoryEntry` (`Domain/History/HistoryEntry.h:122-143`, `HistoryEntry.cpp:108-128`) only stores `TileSnapshot`s and optional `SelectionSnapshot`. It has **no** `HouseExitChange` record and does **not** snapshot `previousTile` when moving an exit more than 1 tile away. Undoing a move restores only the 3x3 around the new position while leaving `house->entry_position` at the new position and `previousTile` permanently cleared.
- **Preview, tool options & overlays**:
  - `BrushPreviewFactory.cpp:128-132` creates `ZoneBrushPreviewProvider(kHouseExitColor, settings, true)` (`kHouseExitColor = 0x80FFAA44`, `singleTileOnly = true`). Always draws an orange rectangle (`PreviewOverlay.cpp:224-241`), with no `canDraw` validity color and no `"ENTRY"` glyph/badge.
  - `BrushToolOptionsModel.cpp:15-21` hides brush size controls for `BrushType::HouseExit`.
  - `OverlayRenderer.cpp:39-64` renders **no** house exit/entry marker overlay on the map canvas.
  - `TileRenderer.cpp:64` and `TileRendererDiagonal.cpp:132` pass `current_house_id = 0`, so selecting `HouseExitBrush` does not highlight the owning house.
  - `BrushTooltipCollector.cpp:57` + `PaletteTooltipPainter.cpp:53` already define the green `"entry"` badge (`TooltipHeaderBadge::HouseExit`).
- **Context menu, palette & ribbon**:
  - `BrushesPanel.cpp:203-212` activates `HouseExitBrush` directly with whatever `houseId_` it holds (initially `0`). `MenuBar.cpp:329-330` is a stub. No `"Select exit"` / `"Go to House Exit"` UI exists.
  - `MapContextMenuHelpers.h:222` returns `false` for `BrushPickMode::HouseExit`, hiding it from the context menu even though `BrushResolutionOps.cpp:158-200` implements `selectHouseExitBrush`.
  - **Bug in Smart-pick**: `BrushResolutionOps.cpp:165-167` falls back to `tile.getHouseId()` inside `selectHouseExitBrush()`, and `BrushResolutionDispatch.cpp:193` runs it *before* `tile.isHouseTile()` (`line 197`), so Smart-picking any regular house tile resolves to `HouseExitBrush`.
- **Eraser & XML**:
  - `EraserBrush::draw` (`Brushes/Types/EraserBrush.cpp:88-89`) clears `tile->setHouseExitBrushId(InvalidBrushId)` and `tile->setHouseExitHouseId(0)` without clearing `house->entry_position`.
  - `HouseXmlReader.cpp:52-64` sets `house->entry_position` when `entry_x > 0 && entry_y > 0 && entry_z >= 0 && entry_z <= 15`, and sets `entry_tile->setHouseExitHouseId(house->id)` only if `map.getTile(house->entry_position)` already exists (overwriting any earlier house on the same tile). `HouseXmlWriter.cpp:144-146` writes `entryx/entryy/entryz` from `house->entry_position`.
- **Tests**: `Tests/BrushSmokeMainPart3.h:161-175, 258-267` tests painting ground + exit for house 42, `PickMode::HouseExit` reselection, and XML round-trip. No tests exist for blocking tiles, `canDraw`, multi-house shared exit tiles, moving an exit >1 tile away + undo/redo, `undraw`, `EraserBrush` sync, or Smart-pick on non-exit house tiles.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| Undo/Redo moves `House::entry_position` + restores old/new tiles atomically | `action.cpp:73-79, 290-310, 542-561` (note: `{0,0,0}` rollback caveat) | `HistoryEntry` has no exit change; `previousTile` (>1 tile away) not recorded | Bug | P0 |
| House Palette `"Select exit"` workflow & house selection | `house_palette.cpp:520-524, 587-595` | `MenuBar.cpp:329-330` stub; ribbon button defaults to `houseId_ == 0` | Missing | P0 |
| `canDraw()` override rejects blocking tiles (`!tile->isBlocking()`), void, house tiles, `houseId_ == 0` | `house_exit_brush.cpp:45-57` | No `canDraw()` override; `draw()` skips blocking check (`HouseExitBrush.cpp:14`) | Bug | P0 |
| Multiple houses sharing one exit tile (`HouseExitList`) | `map_region.h:48`, `tile_operations.cpp:444-463` | Scalar `uint32_t house_exit_house_id` (`Domain/Tile.h:66`) overwrites/wipes peers | Bug | P0 |
| In-viewport `"ENTRY"` tile indicator overlay (`show_houses`) | `marker_drawer.cpp:22-25`, `chunk_cache_manager.cpp:843` | None (`OverlayRenderer.cpp:39-64`) | Missing | P1 |
| Smart-pick does not hijack normal house tiles as `HouseExitBrush` | N/A | `BrushResolutionDispatch.cpp:193` + `BrushResolutionOps.cpp:165-167` bug | Bug | P1 |
| `EraserBrush` clears owning `House::entry_position` | N/A (exits separate from tile erase) | `EraserBrush.cpp:88-89` clears tile marker only; leaves dangling `entry_position` | Bug | P1 |
| Preview shows `"ENTRY"` indicator & valid/invalid tinting | `brush_overlay_drawer.cpp:578-582` | Static orange square `0x80FFAA44` (`BrushPreviewFactory.cpp:31, 131`) | Partial | P1 |
| Status/notification feedback on invalid click and successful set | `draw_operations.cpp:313-325, 337` | Silent return on failure; no confirmation | Missing | P1 |
| Active owning house highlights while `HouseExitBrush` is active | `map_drawer.cpp:70-71` | `TileRenderer.cpp:64` & `TileRendererDiagonal.cpp:132` hardcode `0` | Missing | P1 |
| Context menu `"Select House Exit"` + `"Go to House Exit"` | `house_palette.cpp:385, 806-811` (Go To Exit) | `MapContextMenuHelpers.h:222` disables `HouseExit`; no Go To Exit | Partial | P1 |
| `continuePointLikeStroke` respects `isDraggable() == false` | `drawing_controller.cpp:173-176` | `MapInputController.cpp:241-246` guards UI, but `BrushStrokeModes.cpp:239-241` does not | Partial | P2 |
| `HouseXmlReader` creates tile marker when exit tile missing in OTBM | `house.cpp:276-279` creates tile | `HouseXmlReader.cpp:61` skips tile marker if `getTile()` is null | Partial | P2 |
| Undo back to unset `{0,0,0}` exit position | `house.cpp:265` early-returns on `Position()` (cannot undo first placement) | `undraw()` clears to `{}` (`HouseExitBrush.cpp:39`); undo not wired yet | Opportunity (ImGui Better once fixed) | P2 |
| Single-tile preview, `isDraggable() == false`, no brush size controls | `house_exit_brush.h:44-52`, `tool_options_surface.cpp:533` | `BrushPreviewFactory.cpp:131`, `HouseExitBrush.h:12`, `BrushToolOptionsModel.cpp:20` | Full | — |
| Explicit right-click `undraw()` clears exit | `ASSERT(false)` (`house_exit_brush.cpp:59-67`) | Supported (`HouseExitBrush.cpp:32-45`) | Intentional Divergence — ImGui Better | — |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Clean `IBrush` implementation with explicit `undraw()`**: Unlike Redux's `ASSERT(false)` stubs (`house_exit_brush.cpp:59-67`), ImGui supports right-click clearing of an exit directly via `HouseExitBrush::undraw()` (once backed by proper undo metadata).
- **Non-global ownership & `uint32_t houseId_`**: Owned as a value member on `BrushController` (`BrushController.h:380`), zero global `g_brush_manager` / `g_gui`.
- **Single-tile UI parity already in place**: `isDraggable() == false`, `ZoneBrushPreviewProvider(..., true)`, and `BrushToolOptionsModel.cpp:19-20` already enforce single-tile behavior in the toolbar and preview.
- **No `Position()` sentinel lock-out in `undraw()`**: Unlike Redux `House::setExit` (`house.cpp:265`), ImGui can represent clearing an exit back to `{}` (unset), so undo of the *first* exit placement can cleanly restore the unset state.
- **Existing tooltip badge**: `PaletteTooltipPainter.cpp:53` already defines the green `"entry"` badge matching Redux.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **[P0] Broken Undo/Redo for `HouseExitBrush`**: `HouseExitBrush::draw` mutates `house->entry_position` and clears `previousTile` (`HouseExitBrush.cpp:19-28`), but `BrushStroke.cpp:239` only snapshots the 3x3 around `pos`, and `HistoryEntry` (`HistoryEntry.h:122-143`) has no house-exit metadata record. Moving an exit >1 tile away and pressing Undo leaves `house->entry_position` at the undone location and `previousTile` permanently cleared.
- **[P0] No House Palette / `"Select exit"` UI**: Same blocker as `house-brush.md` (`MenuBar.cpp:329-330` is a stub; `BrushesPanel.cpp:203-212` activates with `houseId_ == 0`).
- **[P0] Missing `canDraw()` override & blocking-tile check**: `HouseExitBrush` inherits `IBrush::canDraw` returning `true`, and `HouseExitBrush.cpp:14` never checks blocking ground or blocking items. Users can set house exits on walls, mountains, or blocking tiles. Additionally, `BrushStroke.cpp:238-241` records/notifies invalid clicks (`houseId_ == 0`, void, house tile).
- **[P0] Single scalar `house_exit_house_id` breaks shared exits**: `Domain/Tile.h:66` holds only one `uint32_t`, unlike Redux's `HouseExitList` (`map_region.h:48`). Assigning house B's exit onto house A's exit tile overwrites A's tile marker (`HouseExitBrush.cpp:27`, `HouseXmlReader.cpp:62`), and moving or erasing B wipes the marker completely (`HouseExitBrush.cpp:22, 41`, `EraserBrush.cpp:89`) leaving A's `entry_position` dangling.
- **[P1] No `"ENTRY"` map overlay**: `OverlayRenderer.cpp:39-64` does not render house exit indicators when `view_settings_.show_houses` is enabled (Redux `marker_drawer.cpp:22-25`).
- **[P1] Smart-pick hijacks house tiles**: `BrushResolutionOps.cpp:165-167` returns `tile.getHouseId()` from `selectHouseExitBrush()`, and `BrushResolutionDispatch.cpp:193` calls it before `tile.isHouseTile()` (`line 197`).
- **[P1] `EraserBrush` desyncs `House::entry_position`**: `EraserBrush.cpp:88-89` clears tile exit fields without clearing `entry_position` on the owning house(s).
- **[P1] Preview lacks `"ENTRY"` badge and validity coloring**: `BrushPreviewFactory.cpp:131` always draws static `0x80FFAA44` instead of querying `canDraw()` (green/red) and showing an `"ENTRY"` indicator.
- **[P1] Silent failures / no status confirmation**: Invalid clicks give no feedback (Redux `draw_operations.cpp:313-325, 337` reports the exact reason and success coordinates).
- **[P1] Owning house not highlighted**: `TileRenderer.cpp:64` & `TileRendererDiagonal.cpp:132` hardcode `current_house_id = 0` (Redux `map_drawer.cpp:70-71`).
- **[P1] Context menu missing `HouseExit` & `Go to House Exit`**: `MapContextMenuHelpers.h:222` returns `false` for `BrushPickMode::HouseExit`, disabling the already-implemented `BrushResolutionOps.cpp:158-200`. No navigation shortcut to `house->entry_position` exists.
- **[P2] Programmatic stroke drag gap**: `BrushStrokeModes.cpp:239-241` sends `PointLike` (including `HouseExit`) through `continueDoorLikeStroke()` Bresenham interpolation without checking `isDraggable()`. Safe via `MapInputController.cpp:241-246`, unsafe via direct `BrushController::continueStroke()` calls.
- **[P2] `HouseXmlReader` skips tile marker if exit tile missing**: `HouseXmlReader.cpp:61` sets the tile marker only if `map.getTile(house->entry_position)` exists; if absent, the tile marker won't appear until manually created (note: creating an empty tile without ground could interfere with `hasGround()`, so keep careful semantics).
- **[P2] Multi-house tile pick**: Once `HouseExitList` is added, `selectHouseExitBrush` should pick the first (or active) house ID from the list deterministically.
- **[Intentional Divergence — ImGui Better]**: Explicit `HouseExitBrush::undraw()` allows right-click clearing of a house exit rather than asserting false.

### 7. Related data/ & XML Findings

- No XML brush definitions exist for `HouseExitBrush` in `data/` in either repo — created programmatically (`BrushController.h:380`, `brush_manager.cpp:45`).
- `HouseXmlReader.cpp:52-64` reads `entryx`, `entryy`, `entryz` when `entry_x > 0 && entry_y > 0 && entry_z >= 0 && entry_z <= 15`, whereas Redux `map_xml_io.cpp:636-644` checks `exitPos.x != 0 && exitPos.y != 0` and invokes `house->setExit(exitPos)`.
- Both ImGui (`HouseExitBrush.cpp:19`) and Redux (`house.cpp:265`) treat `Position{0,0,0}` as "no exit".
- `HouseXmlWriter.cpp:144-146` writes `entryx/entryy/entryz` solely from `house->entry_position`, so any desync with tile markers (from undo/redo, `EraserBrush`, or shared-exit collision) silently writes mismatched XML.
- Note: `OtbmFastTileParser` / `OtbmWriter` do not serialize house exits (exits live exclusively in `*-house.xml`, matching RME Redux).

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**:
  1. Replace scalar `house_exit_house_id` with a `std::vector<uint32_t>` (matching Redux `HouseExitList`) on `Domain::TileExtraData`, plus `Tile::isHouseExit()`, `hasHouseExit(id)`, `addHouseExit(id)`, `removeHouseExit(id)`.
  2. Add a pure `Domain::House::entry_position` undo/redo record (`HouseExitChange`) to `HistoryEntry` / `HistoryManager` so moving, setting, or clearing an exit (including back to `{0,0,0}`) is 100% atomic and undoable regardless of distance.
  3. Add `HouseExitBrush::canDraw()` enforcing `houseId_ != 0`, `tile && tile->hasGround()`, `!tile->isHouseTile()`, and `!isTileBlocking(tile)`.
  4. Sync `House::entry_position` and exit lists cleanly across `HouseExitBrush`, `EraserBrush`, `ChunkedMap::removeHouse`, `ChunkedMap::changeHouseId`, and `HouseXmlReader`.
  5. Add `"ENTRY"` overlay rendering in `Presentation/Overlays/HouseOverlay` (gated by `view_settings_.show_houses`), validity-tinted preview with `"ENTRY"` label, status messages via `NotificationHelper`, context menu `Select House Exit` / `Go to House Exit`, and `HousePalettePanel` `"Select exit"` wiring.
  6. Fix Smart-pick bug (`BrushResolutionOps.cpp:165-167`) and `isDraggable() == false` guard in `BrushStrokeModes.cpp`.
- **Non-Goals**:
  - Do not port Redux globals, raw `House*` pointers, or `ASSERT(false)` stubs in `draw()`/`undraw()`.
  - Do not store house exits in OTBM binary tiles (XML sidecar only, matching RME).
  - Do not duplicate House Palette / Edit House dialog implementation (shared dependency with `house-brush.md`).

### 2. Cross-Plan Dependencies

- **`house-brush.md` (mandatory prerequisite)**: Supplies House Palette (`"Select exit"` toggle, `"Go to House Exit"`), `Domain/ChunkedMapHouses.cpp` (`removeHouse`, `changeHouseId`), `current_house_id` shader/cache-key plumbing, `Presentation/Overlays/HouseOverlay` host, and the shared Smart-pick fix in `BrushResolutionOps.cpp:165-167`.
- **`eraser-brush.md`**: `EraserBrush::draw` (`ImguiMapEditor/Brushes/Types/EraserBrush.cpp:88-89`) must call `map.clearHouseExitsAt(pos)` (clearing `entry_position` on every house listed in `tile->getHouseExitIds()`) before clearing tile exit markers.
- **Pathing / blocking helper DRY**: Share `isTileBlocking(const Domain::Tile*)` (currently private inside `IO/HouseXmlWriter.cpp:16-33` and `Rendering/ColorFilter.h:135-149`) via a single pure helper in `Domain/` (e.g., `Tile::isBlocking() const` or `Domain/TileQueries.h`) — respecting `AGENTS.md` DRY and layer rules (`Domain` cannot depend on `Services` or `Rendering`; check whether `TechnicalItemRegistry::IsInvisibleWall` equivalent exists in ImGui before excluding invisible walls).

### 3. Architecture & Layer Compliance

- Respect `AGENTS.md` layer boundaries (checked by `python tools/check_arch.py`).
- **500-line ceiling check**:
  - `Domain/Tile.h` (**287 lines**) & `Domain/Tile.cpp` (**297 lines**) — plenty of room for `house_exit_ids` accessors.
  - `Domain/History/TileSnapshot.cpp` (**393 lines**) — keep delta tiny (serialize `uint16_t count` + `uint32_t ids[]` replacing scalar `house_exit_house_id`).
  - `Domain/History/HistoryEntry.cpp` (**156 lines**) & `HistoryManager.cpp` (**173 lines**) — room for `HouseExitChange` vector + `recordHouseExitBefore`.
  - `Presentation/Overlays/PreviewOverlay.cpp` (**446 lines**) — extract zone/indicator rendering into a helper if adding `"ENTRY"` preview text pushes it near 500 lines.
  - `Brushes/BrushStroke.cpp` (**439 lines**) — keep edits minimal (`canDraw` guard + `recordHouseExitBefore` hook).
  - `Domain/ChunkedMap.cpp` (**468 lines**) — put `setHouseExit`, `clearHouseExit`, `clearHouseExitsAt`, `removeHouse` exit cleanup in `Domain/ChunkedMapHouses.cpp` (created in `house-brush.md`).
- Update `ImguiMapEditor/CMakeLists.txt` explicitly for any new `.cpp` file.
- Keep `PreviewService` preview/commit parity: preview validity tint queries the same `HouseExitBrush::canDraw(map, pos)` method used at commit time.

### 4. Ordered Implementation Steps

1. **Shared blocking predicate (`Domain/Tile.h/.cpp`)**:
   - Add `[[nodiscard]] bool isBlocking() const;` on `Domain::Tile` checking `ground_` (if `hasGround()`) and each item in `items_` for `type && type->isBlocking()` (and reuse it in `IO/HouseXmlWriter.cpp:16-33`). Also consider noting empty/void tiles as blocking in `canDraw` via `!tile->hasGround()`.
2. **Multi-house exit list (`Domain/Tile.h/.cpp`, `Domain/TileOps.cpp`, `Domain/History/TileSnapshot.cpp`)**:
   - In `TileExtraData` (`Domain/Tile.h:66`), replace `uint32_t house_exit_house_id = 0;` with `std::vector<uint32_t> house_exit_ids;` (preserve `house_exit_brush_id`).
   - Add `Tile` API:
     - `[[nodiscard]] bool isHouseExit() const;`
     - `[[nodiscard]] bool hasHouseExit(uint32_t houseId) const;`
     - `[[nodiscard]] const std::vector<uint32_t>& getHouseExitIds() const;`
     - `bool addHouseExitId(uint32_t houseId);` (deduped, ignores `0`)
     - `bool removeHouseExitId(uint32_t houseId);` (clears `house_exit_brush_id` when vector becomes empty)
     - `void clearHouseExitIds();`
     - Keep thin deprecated/compat shim or update all callers (`HouseExitBrush.cpp`, `EraserBrush.cpp`, `HouseXmlReader.cpp`, `BrushResolutionOps.cpp`, `TileSnapshot.cpp`, `TileOps.cpp`).
   - Update `TileOps.cpp:112, 143` (`clone` + `hasSameState`) and `TileSnapshot.cpp:209, 317` (write/read `uint16_t count` + `uint32_t[]`).
3. **Centralized `ChunkedMap` exit helpers (`Domain/ChunkedMapHouses.cpp`, `Domain/ChunkedMap.h`)**:
   - `bool setHouseExit(uint32_t house_id, const Position& new_pos, Brushes::BrushId brush_id = Brushes::InvalidBrushId);`
     - Early-return `false` if house missing or `house->entry_position == new_pos`.
     - Remove `house_id` from old tile's `house_exit_ids` (if `house->entry_position != Position{}`).
     - If `new_pos != Position{}` and tile exists: `tile->addHouseExitId(house_id)` and set `house_exit_brush_id`.
     - Update `house->entry_position = new_pos; markChanged(); return true;`.
   - `bool clearHouseExit(uint32_t house_id);` (calls `setHouseExit(house_id, {})`).
   - `void clearHouseExitsAt(const Position& pos);` (for `EraserBrush`: copies `tile->getHouseExitIds()`, resets `entry_position = {}` on each owning house, calls `tile->clearHouseExitIds()` and `tile->setHouseExitBrushId(InvalidBrushId)`).
   - Update `removeHouse(house_id)` and `changeHouseId(old_id, new_id)` to remove/remap `house_id` on the exit tile's `house_exit_ids` too.
4. **Atomic undo/redo (`Domain/History/HistoryEntry.h/.cpp`, `HistoryManager.h/.cpp`)**:
   - Add `struct HouseExitChange { uint32_t house_id = 0; Position before_pos{}; Position after_pos{}; };` and `std::vector<HouseExitChange> house_exit_changes_;` on `HistoryEntry`.
   - On `HistoryManager`, add `void recordHouseExitBefore(uint32_t house_id, const Position& old_pos);` (deduped by `house_id`, captures first seen `before_pos`).
   - In `HistoryManager::endOperation(map, ...)`, finalize `after_pos = map->getHouse(id) ? map->getHouse(id)->entry_position : Position{}` and keep entries where `before_pos != after_pos` (`HistoryEntry::hasChanges()` returns `!beforeSnapshots_.empty() || !house_exit_changes_.empty()`).
   - In `HistoryEntry::undo` / `redo`, apply `map->setHouseExit(change.house_id, target_pos)` (in addition to `applySnapshots`, and ensure `old_pos` and `new_pos` are included in `getAffectedPositions()` so renderer dirty invalidation updates both tiles!). Note: order snapshot vs `setHouseExit` carefully so `applySnapshots` does not overwrite another house's `house_exit_ids` on undo — if `previousTile` is NOT snapshotted, `setHouseExit` cleanly restores it; if `EraserBrush` clears exits on a tile, also call `recordHouseExitBefore` for every house on that tile before clearing!
5. **`HouseExitBrush` validation & drag guard (`Brushes/Types/HouseExitBrush.h/.cpp`, `Brushes/BrushStroke.cpp`, `Brushes/BrushStrokeModes.cpp`)**:
   - Override `bool canDraw(const Domain::ChunkedMap& map, const Domain::Position& pos) const override`:
     - Return `false` if `houseId_ == 0`.
     - `const auto* tile = map.getTile(pos);`
     - Return `tile && tile->hasGround() && !tile->isHouseTile() && !tile->isBlocking();`
   - Update `draw(map, tile, ctx)`: check `canDraw(map, tile->getPosition())`, then call `map.setHouseExit(houseId_, tile->getPosition(), ctx.ownerBrushId)`.
   - Update `undraw(map, tile)`: if `house->entry_position == tile->getPosition()`, call `map.clearHouseExit(houseId_)`.
   - In `BrushStroke.cpp:209-243` (`paintRecordedPosition`): before inserting into `paintedPositions_` or notifying mutation, if `currentBrush_->getType() == BrushType::HouseExit`: check `canDraw(*map_, pos)` and `historyManager_->recordHouseExitBefore(houseId, oldPos)` (and include `oldPos` in `notifyTilesMutated` so both old and new `"ENTRY"` tiles redraw immediately!). Also record `recordHouseExitBefore` in `eraseRecordedPosition` (`BrushStroke.cpp:290-326`) and `EraserBrush` path.
   - In `BrushStrokeModes.cpp:239-241`, ignore drag positions after the first when `!currentBrush_->isDraggable()`.
   - Return/emit descriptive failure messages via a lightweight validation helper (`enum class HouseExitRejectReason { None, NoHouseSelected, NoGround, InsideHouse, BlockingTile }`) surfaced by `MapInputController` / `CallbackMediator` via `Presentation::showWarning(...)` and `Presentation::showSuccess(...)`.
6. **Smart-pick fix & context menu (`Brushes/BrushResolutionOps.cpp`, `UI/Map/MapContextMenuHelpers.h`, `UI/Map/MapContextMenuItems.cpp`)**:
   - Remove lines `165-167` (`if (tile.getHouseId() != 0) return tile.getHouseId();`) in `BrushResolutionOps.cpp`.
   - Read from `tile.getHouseExitIds()` (first element if non-empty) before falling back to scanning `map_->getHouses()` for `entry_position == tile.getPosition()`.
   - In `MapContextMenuHelpers.h:222`, return `context.tile->isHouseExit()` for `BrushPickMode::HouseExit` and add `BrushOption{ICON_FA_RIGHT_FROM_BRACKET " Select House Exit", BrushPickMode::HouseExit}` in `MapContextMenuItems.cpp:141-153`.
   - Add `"Go to House Exit"` action in `HousePalettePanel` (shared with `house-brush.md`) calling existing camera jump callback.
7. **Preview & `"ENTRY"` overlay (`Services/Preview/ZoneBrushPreviewProvider.*`, `Presentation/Overlays/PreviewOverlay.cpp`, `Presentation/Overlays/HouseOverlay.*`)**:
   - Add optional validity callback or `const Domain::ChunkedMap*` + `const Brushes::IBrush*` check to `ZoneBrushPreviewProvider` (or create a small `HouseExitPreviewProvider`) so cursor preview colors green when `canDraw` is `true`, red when `false`, and draws `"ENTRY"` badge.
   - In `Presentation/Overlays/HouseOverlay.cpp` (registered in `OverlayManager`, gated by `view_settings_.show_houses`), render `"ENTRY"` blue framed marker on every visible tile where `tile->isHouseExit()` (reusing `OverlayCollector`).
   - Add `HouseExit` to `current_house_id` highlight wiring in `TileRenderer` / `ChunkRenderingStrategy` (shared with `house-brush.md`).

### 5. Data / XML Updates

- No changes to `data/*/brushes/brushes.xml`, `data/*/tilesets/`, or `Services/Brushes/*LookupTable.inc`.
- `IO/HouseXmlReader.cpp:55-64`: replace `entry_tile->setHouseExitHouseId(house->id)` with `entry_tile->addHouseExitId(house->id)` (preserving multiple houses sharing the same `entryx/y/z`). Optionally note/log a warning if `entry_tile` does not exist in the OTBM map.
- `IO/HouseXmlWriter.cpp:144-146`: continues emitting `entryx`/`entryy`/`entryz` from `house->entry_position` (now always synchronized with tile markers).

### 6. Verification & Test Plan

- Architecture check: `python tools/check_arch.py` (passes cleanly, all files `<= 500` lines, new `.cpp` in `CMakeLists.txt`).
- Existing CTest targets (must stay green):
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 OtbmRoundTripTests -Test`
  - `.\tools\build.ps1 HistoryManagerTests -Test`
  - `.\tools\build.ps1 BrushSettingsTests -Test` (GL test; skipped by `-LE gl`)
- New standalone CTest `require(...)` cases (in `Tests/HouseBrushTests.cpp` or `Tests/BrushSmokeMainPart3.h`):
  1. **`canDraw()` validation**: `houseId_ == 0` -> `false`; void/no ground -> `false`; house tile -> `false`; ground with blocking item -> `false`; blocking ground -> `false`; walkable non-house ground -> `true`. Confirm `applyBrush` returns `false` and `history.entryCount()` does not grow on invalid targets.
  2. **Undo/redo moving exit >1 tile away**: set exit for house 42 at `(10, 10, 7)`, move to `(50, 50, 7)` -> `previousTile` has `!isHouseExit()`, new tile has `hasHouseExit(42)`, `house->entry_position == {50,50,7}`. Undo -> `previousTile` has `hasHouseExit(42)`, new tile has `!isHouseExit()`, `house->entry_position == {10,10,7}`. Redo -> reversed cleanly. Undo initial placement -> `house->entry_position == {}` and `!isHouseExit()`.
  3. **Multi-house shared exit tile**: set house 1 and house 2 exit at `(20, 20, 7)` -> tile `getHouseExitIds()` contains `{1, 2}`. Move house 1 to `(25, 20, 7)` -> tile `(20, 20, 7)` still has `hasHouseExit(2)` and `isHouseExit() == true`! Undo -> `{1, 2}` restored.
  4. **XML shared exit load**: write two houses sharing `(20, 20, 7)` to `houses.xml`, load into a map with ground tile at `(20, 20, 7)` -> `tile->hasHouseExit(1) && tile->hasHouseExit(2)`.
  5. **`EraserBrush` sync + undo**: set exit for house 1 & 2 at `(20, 20, 7)`, apply `EraserBrush` -> `house1->entry_position == {}`, `house2->entry_position == {}`, `!tile->isHouseExit()`. Undo -> both `entry_position` and tile exit list restored.
  6. **Smart-pick regression**: ordinary house tile (no exit) -> `resolveBrushFromTile(..., Smart)` selects `HouseBrush`, not `HouseExitBrush`. Exit tile -> selects `HouseExitBrush` with owning house ID.
  7. **`HouseExitBrush::undraw` + undo**: right-click `undraw` clears `entry_position` and tile exit ID; undo restores both.
  8. **Non-draggable stroke guard**: calling `beginStroke()` + `continueStroke(a)` + `continueStroke(b)` only affects `a`, not `b`.
  9. **House removal cleanup**: `map.removeHouse(1)` removes `1` from exit tile's `house_exit_ids` without disturbing house `2`.

### 7. Definition of Done

- [ ] `Domain::TileExtraData::house_exit_ids` replaces scalar `house_exit_house_id`, allowing multiple houses to share one exit tile.
- [ ] `HouseExitBrush::canDraw()` rejects `houseId_ == 0`, void, house tiles, and blocking tiles; invalid clicks do not record history or fire mutation callbacks.
- [ ] `HistoryEntry::house_exit_changes_` makes setting, moving (>1 tile), clearing, erasing, and undoing back to `{0,0,0}` 100% atomic.
- [ ] `EraserBrush::draw` and `ChunkedMap::removeHouse` / `changeHouseId` keep `House::entry_position` and `house_exit_ids` synchronized.
- [ ] `HouseXmlReader` uses `addHouseExitId` so shared exits survive XML load.
- [ ] `HouseOverlay` renders `"ENTRY"` markers gated by `show_houses`; preview shows `"ENTRY"` badge and `canDraw` validity color.
- [ ] Smart-pick on non-exit house tile selects `HouseBrush`, and `MapContextMenu` offers `Select House Exit` on exit tiles.
- [ ] `BrushStrokeModes::continuePointLikeStroke` respects `isDraggable() == false`.
- [ ] `python tools/check_arch.py` passes with zero errors and all files `<= 500` lines.
- [ ] `.\tools\build.ps1 HouseBrushTests -Test`, `.\tools\build.ps1 BrushSmoke -Test`, `.\tools\build.ps1 OtbmRoundTripTests -Test`, `.\tools\build.ps1 HistoryManagerTests -Test`, and `.\tools\build.ps1 -App` all pass.
