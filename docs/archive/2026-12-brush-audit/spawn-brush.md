# SpawnBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Parity Verdict: Partial**

- Single-click spawn placement, `undraw()`, chunk-indexed spawn tracking (`Chunk::getSpawnTiles()`), LZ4 undo/redo, magenta spawn radius fill/border overlays, and V3/V4/V5 XML read/write work end-to-end.
- Three **P0** defects break core usability and OTBM 5 parity: preview/commit radius desync (fresh install previews `r=3` [7x7] and places `r=1` [3x3]), click-drag stamps a spawn on every Bresenham tile instead of creating one rectangle-sized spawn, and `Domain::Spawn` lacks OTBM 5 `kinds` (`MONSTERS`/`NPCS`) and `npc_size`.
- Secondary **P1** issues include four conflicting radius caps (`10`, `15`, `30`), a creature-count badge bug that sums entire 32x32 chunks, missing `canDraw()` (records undo on no-op clicks), missing auto-enable of `show_spawns`, and no `SpawnValidator` equivalent.

### 2. How It Works in RME Redux

- **Class** (`source/brushes/spawn/spawn_brush.h:26-47`, `spawn_brush.cpp:27-64`):
  - `canDrag() == true`, `canSmear() == false`, `oneSizeFitsAll() == true`.
  - `canDraw(map, pos)` (`spawn_brush.cpp:44-52`): returns `false` if `tile && tile->spawn`; otherwise `true`.
  - `draw(map, tile, parameter)` (`spawn_brush.cpp:58-64`): asserts `tile` and `parameter` (pointer to `int` brush size); if `tile->spawn == nullptr`, creates `std::make_unique<Spawn>(std::max(1, *(int*)parameter))`. Does not overwrite or merge existing spawns.
  - `undraw(map, tile)` (`spawn_brush.cpp:54-56`): `tile->spawn.reset()` (leaves creatures on tiles untouched).
- **Drag-to-size & auto-show** (`source/rendering/ui/drawing_controller.cpp:117-146,293-306`):
  - Single click: if `!g_settings.getBoolean(Config::SHOW_SPAWNS)` and target tile has no spawn, enables `SHOW_SPAWNS` and refreshes the menubar after drawing (`lines 128-145`).
  - Click-drag release (`lines 293-306`): computes bounding box center `(map_x, map_y)` and radius `std::min(MAX_SPAWN_RADIUS, ((end_x - start_x) / 2 + (end_y - start_y) / 2) / 2)`, temporarily sets brush size, calls `editor.draw(...)`, and restores previous brush size state.
  - Ctrl-click calls `editor.undraw(...)`.
- **Brush overlay preview** (`source/rendering/drawers/overlays/brush_overlay_drawer.cpp:149-150,250,552-572`):
  - Always forces square footprint (`brush->is<SpawnBrush>()`) and uses `COLOR_SPAWN_BRUSH`.
  - Renders spawn center indicator at `(0, 0)` and radius border flags (`ZONE_FLAG_SPAWN_BORDER_{N,S,W,E}`) around `max(1, size)`.
- **Domain & spatial tracking**:
  - `Spawn` (`source/game/spawn.h:26-91`): `enum Kind : uint8_t { MONSTERS = 1, NPCS = 2 }`, `int size`, `int npc_size = 0`, `uint8_t kinds = 0`.
  - `Spawns` (`spawn.h:96-141`, `spawn.cpp:31-41`): `std::set<Position>` index on `Map`.
  - `MapSpawnManager` (`source/map/map_spawn_manager.cpp:5-125`): increments/decrements `TileLocation::spawn_count` for every tile inside `[x-r..x+r, y-r..y+r]`; `getSpawnList(map, tile)` expands rings until `found == spawn_count` (bounded by `max(width, height)`).
- **OTBM 5 XML I/O** (`source/io/map_xml_io.cpp:126-151,211-241,254-364,409-560`):
  - Uses `SpatialHashGrid::CellCursor` skipping empty 4/16/64-tile spans.
  - Preserves distinct `size` (monster) and `npc_size` (NPC) when both files share the same center tile (`lines 452-467`).
  - Auto-expands spawn radius clamped to `[1, Config::MAX_SPAWN_RADIUS]` when a creature offset lies outside declared radius (`lines 511-516`).
- **Settings, dialogs & validator**:
  - `Config::MAX_SPAWN_RADIUS = 30`, `CURRENT_SPAWN_RADIUS = 5`, `DEFAULT_SPAWNTIME = 60`, `AUTO_CREATE_SPAWN = false` (`source/app/settings.cpp:428-431`).
  - `SpawnPropertiesWindow` (`source/ui/properties/spawn_properties_window.cpp:27-30,56-60`): `wxSpinCtrl` range `1..Config::MAX_SPAWN_RADIUS` (`30`).
  - `SpawnValidator` (`source/editor/operations/spawn_validator.cpp:55-90`): validates walkable tiles, PZ monsters, spawn kinds (`Spawn::MONSTERS` / `Spawn::NPCS`), and duplicates.

### 3. How It Works in Tibia ImGui

- **Class** (`ImguiMapEditor/Brushes/Types/SpawnBrush.h:21-43`, `SpawnBrush.cpp:17-53`):
  - Inherits `IBrush`; does **not** override `canDraw()` (defaults to `true` at `Brushes/Core/IBrush.h:188-191`) or `isDraggable()` (defaults to `true` at `IBrush.h:196`).
  - `draw(map, tile, ctx)` (`SpawnBrush.cpp:19-42`): returns early if `!tile || tile->hasSpawn()`. Computes radius from `ctx.brushSettings->getStandardSize()` (else `settingsService_->getStandardSize()`, fallback `3`), clamps `std::max(1, radius)`, creates `Domain::Spawn(tile->getPosition(), radius)`, sets `tile->setSpawn(...)` and `tile->setSpawnBrushId(ctx.ownerBrushId)`, calls `map.markChanged()`.
  - `undraw(map, tile)` (`SpawnBrush.cpp:44-53`): if `tile->hasSpawn()`, calls `tile->removeSpawn()`, `tile->setSpawnBrushId(InvalidBrushId)`, `map.markChanged()`.
  - Owned as a member `spawnBrush_` inside `BrushController` (`Brushes/BrushController.h:367`), registered via `registry_->registerExternalBrush(&spawnBrush_)` (`BrushController.cpp:49`).
- **Stroke & input dispatch**:
  - `BrushController::getActionFamily()` (`Brushes/BrushStroke.cpp:130`) routes `BrushType::Spawn` to `PointLike` -> `continueDoorLikeStroke()` (`Brushes/BrushStrokeModes.cpp:192-212,239-241`). Dragging stamps a spawn on every tile along the Bresenham line!
  - `BrushController::paintRecordedPosition()` (`Brushes/BrushStroke.cpp:238-242`) inserts into `paintedPositions_`, records undo snapshot before calling `paintTileDirect()`, and emits `notifyTilesMutated({pos})` even if `tile->hasSpawn()` caused `draw()` to no-op.
  - `BrushController::adjustBrushSize()` (`Brushes/BrushVariationOps.cpp:171-179`) updates **both** `default_spawn_radius_` and `standardSize` clamped `[1, 15]`.
- **Preview** (`Services/Preview/SpawnPreviewProvider.h:18-50`, `.cpp:11-71`):
  - `getStyle()` returns `PreviewStyle::Outline`.
  - Reads `brushSettings_->getDefaultSpawnRadius()` (`lines 25, 57`) — **NOT** `getStandardSize()`!
  - Default `BrushSettingsService` state (`Services/BrushSettingsService.h:128-130,139`) is `size_x_ = 1, size_y_ = 1, exact_ = true, default_spawn_radius_ = 3`. Because `BrushFootprint::legacySize()` (`BrushSettingsService.cpp:97-102`) returns `0` when `exact_ && size_x == 1 && size_y == 1`, a fresh install **previews `r=3` (7x7) and commits `r=1` (3x3)**.
  - `PreviewOverlay` (`Presentation/Overlays/PreviewOverlay.cpp:206-222`) draws a hardcoded magenta border `IM_COL32(255, 0, 255, 200)` and centered `"SPAWN"` label.
- **Rendering & overlays**:
  - `Chunk` (`Domain/Chunk.h:161`, `Chunk.cpp:43,75,84,175-190`) maintains `spawn_count_` and lazy `spawn_tiles_` cache. `Tile::setSpawn()` (`Domain/TileOps.cpp:239-258`) updates chunk counts and invalidates the cache.
  - `SpawnTintPass` (`Rendering/Passes/SpawnTintPass.cpp:60-168`): `collectVisibleSpawns()` expands bounds by `constexpr int kMaxSpawnRadius = 15` (`line 117`), iterates `chunk->getSpawnTiles()`, and sums **`radius_chunk->getCreatureCount()`** over all overlapping 32x32 chunks (`lines 151-162`) — counting creatures outside the spawn box and even on other spawns in the same chunk!
  - `MapRenderer.cpp:33-34` gates `SpawnTintRenderPass` on `show_spawns && show_spawn_radius`, while `SpawnTintPass::collectVisibleSpawns()` (`line 112`) and `SpawnLabelOverlay::renderFromCollector()` (`Presentation/Overlays/SpawnLabelOverlay.cpp:33,63-75`) check only `show_spawns` — hiding `show_spawn_radius` leaves the purple border visible!
  - `SpawnLabelOverlay` (`SpawnLabelOverlay.cpp:117-200`) renders magenta `"SPAWN"` box, yellow selection highlight, radius border, and creature count badge (`Title` font role).
- **Domain, Editing & IO**:
  - `Domain::Spawn` (`Domain/Spawn.h:17-32`): only `position`, `radius`, `selected`.
  - `TileSnapshot` (`Domain/History/TileSnapshot.cpp:242-246,349-354`) and `TileOps::hasSameState` (`Domain/TileOps.cpp:182-187`) store/compare only `radius`.
  - `MapEditingService` (`Services/Map/MapEditingService.cpp:395-426`) moves spawns cleanly with `merge_move` preservation and `notifySpawnChange()`.
  - `IO::SpawnXmlReader` (`IO/SpawnXmlReader.cpp:102-107`) merges duplicate spawns at the same position via `std::max(existingSpawn->radius, radius)`, accepts any `radius >= 1`, and does not auto-expand radius for out-of-range creature offsets.
  - `IO::SpawnXmlWriter` (`IO/SpawnXmlWriter.cpp:68-140`) collects spawns with `map.forEachTile()` into `std::map<Position, const Spawn*>` keyed by `spawn->position`, scans `[dx, dy]` in `[-radius, +radius]`, writes single `radius` for both `-monster.xml` and `-npc.xml`.
- **UI & Properties**:
  - `BrushSettingsPanel::renderOther()` (`UI/Panels/BrushSettingsPanel.cpp:319-330`) edits `Spawn Size` (`1..15`), setting both `default_spawn_radius_` and `standardSize`.
  - `SpawnPropertiesDialog` (`UI/Dialogs/Properties/SpawnPropertiesDialog.cpp:27-34`) uses `SliderInt` clamped **`1..10`** (silently shrinks radius `11..30` spawns!).
  - `PropertyPanelRenderer` (`UI/Widgets/Properties/PropertyPanelRenderer.cpp:453`, `PropertyWidgets.cpp:199-202`) uses `inputSpawnRadius(edit_.spawn_radius, 30)`.
  - `BrushToolOptionsModel::hasSpawnControls()` (`UI/Helpers/BrushToolOptionsModel.cpp:51-53`) matches `Spawn` and `Creature`.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| Single-click place (`no overwrite`) | `spawn_brush.cpp:58-64` | `SpawnBrush.cpp:19-42` | Full | — |
| Preview/commit radius consistency | Both read `g_gui.GetBrushSize()` | Preview reads `default_spawn_radius_`; draw reads `getStandardSize()` | Bug | **P0** |
| Drag-to-size rectangle placement | `drawing_controller.cpp:293-306` | `PointLike` Bresenham stamps every tile | Missing | **P0** |
| OTBM 5 `Spawn::Kind` & dual `npc_size` | `spawn.h:26-89`, `map_xml_io.cpp:452-467` | Single `radius` only; `std::max` clobbers `npc_size` | Missing | **P0** |
| Unified max radius (`30`) | `Config::MAX_SPAWN_RADIUS = 30` | 4 conflicting caps (`10`, `15`, `30`, unbounded) | Bug | **P1** |
| Creature count badge accuracy | N/A | Sums full 32x32 `Chunk::getCreatureCount()` | Bug | **P1** |
| `canDraw()` prevents no-op undo/notify | `spawn_brush.cpp:44-52` | No override (`IBrush::canDraw` returns `true`) | Missing | **P1** |
| Auto-enable `show_spawns` on place | `drawing_controller.cpp:128-145` | Not implemented | Missing | **P1** |
| XML reader auto-expands radius for offsets | `map_xml_io.cpp:511-516` | Missing | Missing | **P1** |
| `SpawnValidator` diagnostics | `spawn_validator.cpp` | Missing | Missing | **P1** |
| `undraw()` removes spawn, keeps creatures | `spawn_brush.cpp:54-56` | `SpawnBrush.cpp:44-53` | Full | — |
| `show_spawn_radius` hides tint + border | Single `SHOW_SPAWNS` flag | Fill tint hidden, purple border still drawn | Bug | **P2** |
| Preview color from `Config::Colors` | `COLOR_SPAWN_BRUSH` | Hardcoded `IM_COL32(255,0,255,200)` (`PreviewOverlay.cpp:209`) | Partial | **P2** |
| Efficient spawn XML write iteration | `map.spawns` + `CellCursor` | Full `map.forEachTile()` (`SpawnXmlWriter.cpp:69`) | Partial | **P2** |
| `SpawnPropertiesDialog` range & UI | `wxSpinCtrl` `1..30` | `SliderInt` `1..10`, no `npc_size`/`kinds` | Partial | **P2** |
| Default spawn radius | `CURRENT_SPAWN_RADIUS = 5` | `default_spawn_radius_ = 3` | Partial | Intentional Divergence (low impact) |
| Spawn brush pick/reselect | N/A | `BrushResolutionDispatch.cpp:86-94` | Better | Intentional Divergence — ImGui Better |
| Chunk-indexed spawn rendering | `MapSpawnManager` `TileLocation` counters | `Chunk::getSpawnTiles()` lazy cache + `O(1)` skip | Better | Intentional Divergence — ImGui Better |
| Move/merge spawn editing | `MapSpawnManager` | `MapEditingService.cpp:395-426` | Full | — |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Chunk-level spawn caching (`O(spawns)` rendering)**: `Chunk::hasSpawns()` and lazy `getSpawnTiles()` (`Domain/Chunk.h:161`, `.cpp:175-190`) eliminate per-tile spawn counters (`TileLocation::spawn_count`) and avoid allocating `TileLocation` objects across every square inside a spawn radius (unlike Redux `MapSpawnManager::addSpawn`, which materializes empty `TileLocation`s for `(2r+1)²` tiles).
- **Rich ImGui overlay feedback**: `SpawnLabelOverlay` (`SpawnLabelOverlay.cpp:117-200`) renders a clear `"SPAWN"` center box, yellow selection highlight, LOD-gated labels, and a creature count badge (once the counting bug is fixed).
- **Explicit DI & clean layering**: `SpawnBrush` receives `BrushSettingsService*` explicitly with zero globals; `SpawnPreviewProvider` stays UI- and Rendering-free via `PreviewService`.
- **Brush picker / reselection**: `BrushResolutionDispatch.cpp:86-94` cleanly reselects `&spawnBrush_` from existing spawns.
- **LZ4 undo/redo & safe selection move**: `HistoryManager` + `TileSnapshot` and `MapEditingService::executeMovePlan` preserve spawn metadata cleanly with `merge_move` checks.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **P0-1 — Preview/commit radius desync (fresh-install bug)**: `SpawnPreviewProvider` (`Services/Preview/SpawnPreviewProvider.cpp:25,57`) reads `brushSettings_->getDefaultSpawnRadius()` (default `3`, 7x7). `SpawnBrush::draw()` (`Brushes/Types/SpawnBrush.cpp:29-35`) reads `getStandardSize()`, which returns `0` when `exact_ == true && size_x_ == 1` (`Services/BrushSettingsService.cpp:97-99`), clamped to `std::max(1, 0) = 1` (3x3). Preview and commit disagree on first launch and whenever `brush.size_x` changes independently from `brush.default_spawn_radius`.
- **P0-2 — Drag-to-size rectangle placement missing**: `BrushController::getActionFamily()` (`Brushes/BrushStroke.cpp:130`) classifies `BrushType::Spawn` as `PointLike`, dispatching drag strokes through Bresenham `continueDoorLikeStroke()` (`BrushStrokeModes.cpp:192-212,239-241`). Instead of creating one centered spawn sized to the dragged rectangle (Redux `drawing_controller.cpp:293-306`), dragging stamps a spawn on every tile along the cursor path. Note also `BrushStroke.cpp:153,194` has dead `forceSquare` checks for `BrushType::Spawn` that are unreachable because `PointLike` returns early at line 151!
- **P0-3 — OTBM 5 dual monster/NPC spawn model missing**: `Domain::Spawn` (`Domain/Spawn.h:17-32`) stores only `position` and `radius`. `IO/SpawnXmlReader.cpp:102-107` merges monster + NPC spawns on the same center tile via `std::max(existing, radius)`, losing distinct `npc_size`. `IO/SpawnXmlWriter.cpp:89-139` emits the single radius to both `-monster.xml` and `-npc.xml`. `TileSnapshot.cpp:242-246,349-354` and `TileOps.cpp:182-187` omit `kinds` and `npc_size`.
- **P1-1 — Four conflicting spawn radius caps**:
  - `1..10`: `UI/Dialogs/Properties/SpawnPropertiesDialog.cpp:27,30` (silently clamps radius `11..30` spawns down to `10`!) and `CreatureBrush.cpp:42` (`kMaxSpawnSearchRadius = 10`).
  - `1..15`: `Services/BrushSettingsService.h:42`, `UI/Panels/BrushSettingsPanel.cpp:327`, `Brushes/BrushVariationOps.cpp:174`, `Rendering/Passes/SpawnTintPass.cpp:117` (`kMaxSpawnRadius = 15` — spawns of radius `16..30` pop out when their center leaves viewport by 16 tiles).
  - `1..30`: `UI/Widgets/Properties/PropertyPanelRenderer.cpp:453`, `UI/Widgets/Properties/PropertyWidgets.h:55` (matches Redux `Config::MAX_SPAWN_RADIUS = 30` at `settings.cpp:430`).
  - Unbounded (`>= 1`): `IO/SpawnXmlReader.cpp:84-89`.
- **P1-2 — Creature count badge overcounts**: `Rendering/Passes/SpawnTintPass.cpp:151-162` sums `radius_chunk->getCreatureCount()` across every 32x32 chunk overlapping `[cx-r..cx+r, cy-r..cy+r]` instead of counting creatures actually inside the spawn square.
- **P1-3 — Missing `canDraw()` override**: `SpawnBrush` inherits `IBrush::canDraw()` returning `true` (`IBrush.h:188-191`). Clicking an existing spawn records a redundant undo snapshot, marks `paintedPositions_`, and calls `notifyTilesMutated({pos})` (`BrushStroke.cpp:238-242`).
- **P1-4 — `show_spawns` not auto-enabled on placement**: Redux `drawing_controller.cpp:128-145` turns `SHOW_SPAWNS` on when placing a new spawn while hidden so users immediately see what they placed. ImGui silently places invisible spawns.
- **P1-5 — XML radius auto-expansion & `SpawnValidator` missing**: `IO/SpawnXmlReader.cpp:155-189` does not grow `radius` (clamped to `MAX_RADIUS`) when a creature offset lies outside `spawn->radius` (Redux `map_xml_io.cpp:511-516`). No equivalent to Redux `source/editor/operations/spawn_validator.cpp`.
- **P2-1 — `show_spawn_radius` toggle inconsistency**: `MapRenderer.cpp:33-34` hides the fill tint when `show_spawn_radius == false`, but `SpawnLabelOverlay.cpp:33,63-75` checks only `show_spawns`, leaving the purple radius border on screen.
- **P2-2 — Preview hardcoded border color**: `Presentation/Overlays/PreviewOverlay.cpp:209` hardcodes `IM_COL32(255, 0, 255, 200)` instead of `Config::Colors::SPAWN_RADIUS_BORDER` (`Core/Config.h:284`).
- **P2-3 — `SpawnXmlWriter` full-map scan & key hazard**: `IO/SpawnXmlWriter.cpp:69` calls `map.forEachTile()` instead of iterating only `chunk->hasSpawns()` / `chunk->getSpawnTiles()`, and line 74 keys `spawn_map` by `spawn->position` rather than `tile->getPosition()` (risk if a copy/paste leaves `spawn->position` stale).
- **P2-4 — `SpawnPropertiesDialog` UX**: `SliderInt(1..10)` makes exact values harder than `InputInt`/`wxSpinCtrl` (`1..30`) and does not show `npc_size` or `kinds` (read-only/editable for OTBM 5). Note also `SpawnBrush::undraw` leaves creatures uncovered (matches Redux; flag in future validator).

### 7. Related data/ & XML Findings

- Spawn brushes have no XML brush definition files in either repo (built-in tool brush).
- Existing ImGui tests (`Tests/BrushSmokeMainPart3.h:269-277`, `Tests/OtbmV5GzipTests.cpp:225-228`) exercise `<spawns>`, `<monsters>`, and `<npcs>` roots, but do **not** cover dual-radius monster+NPC spawns sharing a center tile, radius `11..30` spawns, or out-of-bounds creature offsets.
- Redux `map_xml_io.cpp:452-467` confirms that OTBM 5 monster and NPC files frequently share the exact same `(centerx, centery, centerz)` tile with different radii (`size` vs `npc_size`).

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**:
  1. Unify `SpawnBrush::draw()` and `SpawnPreviewProvider` to **both** read `BrushSettingsService::getDefaultSpawnRadius()` (single source of truth).
  2. Replace `PointLike` Bresenham drag for `BrushType::Spawn` with RME-parity click-drag rectangle placement (one centered spawn sized `clamp(avgHalfExtent, 1, MAX_RADIUS)`), plus live rectangle drag preview.
  3. Share OTBM 5 `Domain::Spawn::{kinds, npc_size}`, `TileSnapshot`, `TileOps`, `SpawnXmlReader`, and `SpawnXmlWriter` upgrades with `creature-brush.md`.
  4. Unify spawn radius caps everywhere to `Config::Spawn::MAX_RADIUS = 30`, fix `SpawnTintPass` creature badge counting, add `SpawnBrush::canDraw()`, auto-enable `show_spawns` on placement, and fix `show_spawn_radius` border gating.
- **Non-Goals**:
  - Do **not** port Redux `MapSpawnManager` / per-tile `TileLocation::spawn_count` (keep ImGui's superior `Chunk::getSpawnTiles()` cache).
  - Do **not** alter `SpawnBrush::undraw()` to cascade-delete creatures (preserve RME parity; leave orphan detection to `SpawnValidator`).
  - Building a full `SpawnValidator` UI dialog is a separate follow-up task (only core invariant hooks are scoped here).

### 2. Cross-Plan Dependencies

- **`creature-brush.md` (shared P0-3 & P1-1)**: Shares `Core/Config.h` (`Config::Spawn::{MIN_RADIUS, MAX_RADIUS}`), `Domain::Spawn::{kinds, npc_size}`, `TileSnapshot`, `TileOps`, `SpawnXmlReader`, `SpawnXmlWriter`, and `hasCoveringSpawn()`. Land that shared domain/IO step **first**.
- **`MapInputController` / `ViewSettings`**: Auto-enabling `view_settings->show_spawns = true` on new spawn placement crosses `Controllers/MapInputController.cpp` (already receives `EditorSession*` and `view_settings_`).
- **Eraser / Properties**: `EraserBrush` continues clearing spawns cleanly; `SpawnPropertiesDialog` and `PropertyPanelRenderer` both consume `Config::Spawn::MAX_RADIUS`.

### 3. Architecture & Layer Compliance

- Strictly follow `AGENTS.md`:
  - `Domain/` stays pure; `Services/` stays UI-/Rendering-free; `Rendering/` stays ImGui-free (`SpawnTintPass` only touches `ChunkedMap`, `OverlayCollector`, `SpriteBatch`).
  - Keep `SpawnPreviewProvider` and `SpawnBrush` reading the same `BrushSettingsService::getDefaultSpawnRadius()` (plan/preview/commit parity).
  - Remove dead `forceSquare` checks for `BrushType::Spawn` in `Brushes/BrushStroke.cpp:153,194`.
  - Use `HistoryManager` (`recordTileBefore` + `endOperation`) for drag-to-size spawn placement so undo removes the single created spawn cleanly.
  - Keep all edited files `<= 500` lines; register any new `.cpp` in `ImguiMapEditor/CMakeLists.txt` `*_SOURCES`.

### 4. Ordered Implementation Steps

1. **Shared Constants & OTBM 5 `Domain::Spawn` Schema** (coordinate with `creature-brush.md` Step 1):
   - Add `Config::Spawn::{MIN_RADIUS = 1, MAX_RADIUS = 30, DEFAULT_RADIUS = 3}` in `Core/Config.h` (consider `5` only if aligning default UX; keep `3` default in `BrushSettingsService` unless requested).
   - Update `Domain::Spawn` with `enum Kind : uint8_t { Monsters = 1, Npcs = 2 }`, `uint8_t kinds = 0`, `int32_t npc_size = 0`.
   - Update `TileSnapshot.cpp:242-246,349-354` and `TileOps.cpp:182-187`.
2. **Unify Radius Source & Cap** (`Brushes/Types/SpawnBrush.cpp`, `Services/BrushSettingsService.{h,cpp}`, `Services/Preview/SpawnPreviewProvider.cpp`, `Brushes/BrushVariationOps.cpp`, `UI/Panels/BrushSettingsPanel.cpp`, `UI/Dialogs/Properties/SpawnPropertiesDialog.cpp`):
   - `BrushSettingsService::MAX_SPAWN_RADIUS = Config::Spawn::MAX_RADIUS` (`30`).
   - `SpawnBrush::draw()` (`SpawnBrush.cpp:29-35`): read `getDefaultSpawnRadius()` (matching `SpawnPreviewProvider.cpp:25,57`) instead of `getStandardSize()`, clamped `[MIN_RADIUS, MAX_RADIUS]`.
   - `BrushVariationOps.cpp:174` & `BrushSettingsPanel.cpp:327`: clamp to `[MIN_RADIUS, MAX_RADIUS]` and stop mutating `standardSize` redundantly.
   - `SpawnPropertiesDialog.cpp:27-34`: replace `SliderInt(1, 10)` with `PropertyWidgets::inputSpawnRadius(radius_, Config::Spawn::MAX_RADIUS)` (or `InputInt` `1..30`, reusing `UI/Widgets/Properties/PropertyWidgets.cpp:199`); display read-only `Kinds` and editable `NPC Radius` on OTBM 5 when `(kinds & Monsters) && (kinds & Npcs)`.
   - `SpawnTintPass.cpp:117`: replace `constexpr int kMaxSpawnRadius = 15` with `Config::Spawn::MAX_RADIUS`.
3. **`SpawnBrush::canDraw()`** (`Brushes/Types/SpawnBrush.{h,cpp}`):
   - Override:
     ```cpp
     bool canDraw(const Domain::ChunkedMap& map, const Domain::Position& pos) const override {
       const auto* tile = map.getTile(pos);
       return !(tile && tile->hasSpawn());
     }
     ```
   - In `BrushController::paintRecordedPosition()` (`Brushes/BrushStroke.cpp:238`), guard `!currentBrush_->canDraw(*map_, pos)` before recording history and inserting into `paintedPositions_` so clicking an existing spawn is a true no-op.
4. **Click-Drag Rectangle Spawn Placement + Live Preview** (`Brushes/BrushController.h`, `Brushes/BrushStroke.cpp`, `Brushes/BrushStrokeModes.cpp`, `Controllers/MapInputController.cpp`, `Services/Preview/SpawnPreviewProvider.{h,cpp}`):
   - Add a dedicated `BrushActionFamily::SpawnRect` (or handle `BrushType::Spawn` explicitly in `beginStroke` / `continueStroke` / `endStroke`):
     - On `beginStroke(modifiers, false)`: store `spawnDragStart_ = pos`; do **not** paint on intermediate moves unless `eraseMode` (for `eraseMode`, keep single/line undraw).
     - On `continueStroke(pos)`: update `spawnDragCurrent_ = pos` and forward drag rect `(center, radius)` to `SpawnPreviewProvider::setDragRect(start, current)` (where `center = {(minX+maxX)/2, (minY+maxY)/2, z}` and `radius = clamp(((maxX-minX)/2 + (maxY-minY)/2) / 2, 1, MAX_RADIUS)`).
     - On `endStroke()`: if `spawnDragStart_` and `spawnDragCurrent_` are set, compute `(center, radius)`, check `spawnBrush_.canDraw(*map_, center)`, `recordTileBefore(center, map_->getTile(center))`, create `Domain::Spawn(center, radius)`, set `ownerBrushId`, `notifyTilesMutated({center})`, `endOperation()`, and clear drag rect on preview provider.
   - Remove dead `forceSquare` branches in `BrushStroke.cpp:153,194`.
5. **Auto-Enable `show_spawns` on Placement** (`Controllers/MapInputController.cpp:167-179,238-253`):
   - When `brush->getType() == BrushType::Spawn && !erase_mode && applied`, if `view && !view->show_spawns`, set `const_cast`? No — use mutable `view_settings_` / `session->getViewSettings()` to set `show_spawns = true` (and `show_spawn_radius = true` if hidden).
6. **Rendering & Overlay Fixes** (`Rendering/Passes/SpawnTintPass.cpp`, `Presentation/Overlays/SpawnLabelOverlay.cpp`, `Presentation/Overlays/PreviewOverlay.cpp`):
   - In `SpawnTintPass.cpp:151-162`, count creatures inside the spawn square accurately: iterate `chunk->getNonEmptyTiles()` (or tiles inside `[max(chunkMinX, cx-r)..min(chunkMaxX, cx+r)]`) only for chunks overlapping `[cx-r..cx+r, cy-r..cy+r]` and increment when `tile->hasCreature()` (and `abs(dx) <= r && abs(dy) <= r`). Keep vector allocations zero in the hot loop (reuse `buffer`).
   - In `SpawnLabelOverlay.cpp:33,63-75`, gate `renderRadiusBorder()` on `show_spawns && settings.show_spawn_radius` (while keeping the center `"SPAWN"` box gated on `show_spawns`).
   - In `PreviewOverlay.cpp:209`, replace hardcoded `IM_COL32(255, 0, 255, 200)` with `Config::Colors::SPAWN_RADIUS_BORDER`.
7. **Spawn XML Reader/Writer Optimization & Parity** (`IO/SpawnXmlReader.cpp`, `IO/SpawnXmlWriter.cpp`):
   - In `SpawnXmlReader::read`: handle shared `npc_size` + `Spawn::Kind` (same change as `creature-brush.md` Step 2); clamp `radius` to `[1, Config::Spawn::MAX_RADIUS]`; expand `radius` (up to `MAX_RADIUS`) when `max(abs(dx), abs(dy)) > radius`.
   - In `SpawnXmlWriter::write`: iterate only chunks where `chunk->hasSpawns()` via `chunk->getSpawnTiles()` (using `tile->getPosition()`, not stale `spawn->position`); use `npc_size > 0 ? npc_size : radius` when `filter == SpawnKindFilter::NpcsOnly`.

### 5. Data / XML Updates

- None required in `data/`. Add synthetic XML fixtures inline inside tests (`std::filesystem::temp_directory_path()`) for dual-radius OTBM 5 center-tile spawns, radius `20`, and out-of-range creature offsets.

### 6. Verification & Test Plan

- **Architecture & build checks**:
  - `python tools/check_arch.py`
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 OtbmV5GzipTests -Test`
  - `.\tools\build.ps1 HistoryManagerTests -Test`
  - `.\tools\build.ps1 RenderCacheEdgeCaseTests -Test`
- **Concrete `require(...)` cases** (extend `Tests/BrushSmokeMainPart3.h` and `Tests/OtbmV5GzipTests.cpp`, or add `Tests/CreatureSpawnTests.cpp` via `add_tme_test` in `ImguiMapEditor/CMakeLists.txt`):
  1. Fresh `BrushSettingsService` (`exact_=true, size_x_=1, default_spawn_radius_=3`): `SpawnPreviewProvider` radius == `SpawnBrush::draw()` placed `spawn->radius` (`== 3`).
  2. Clicking an existing spawn with `SpawnBrush` returns `false`, records zero undo operations, and preserves existing `radius`.
  3. Dragging `SpawnBrush` from `(10, 10, 7)` to `(20, 20, 7)` creates **exactly 1** spawn at `(15, 15, 7)` with `radius == 5`; undo removes it cleanly.
  4. Dragging `SpawnBrush` across >60 tiles clamps radius to `Config::Spawn::MAX_RADIUS` (`30`).
  5. `SpawnBrush::undraw()` removes spawn, clears `spawn_brush_id`, and leaves creatures on the tile intact.
  6. `SpawnXmlReader` loads monster spawn `(100, 100, 7, r=5)` + NPC spawn `(100, 100, 7, r=2)` on the same tile preserving `radius == 5`, `npc_size == 2`, `kinds == (Monsters | Npcs)`; `SpawnXmlWriter` emits `radius="5"` to `-monster.xml` and `radius="2"` to `-npc.xml`.
  7. `SpawnXmlReader` expands spawn `radius="2"` containing creature at offset `x="4" y="0"` to `radius == 4`.
  8. `TileSnapshot` undo/redo preserves `radius`, `npc_size`, and `kinds`.
  9. `SpawnTintPass` creature count for a spawn of `r=1` at `(10, 10, 7)` ignores a creature at `(25, 25, 7)` in the same 32x32 chunk (`creature_count == 0` when none inside `[9..11, 9..11]`).
  10. `SpawnTintPass::collectVisibleSpawns()` finds a spawn of `radius == 25` whose center sits 20 tiles outside the viewport bounds.

### 7. Definition of Done

- [ ] `SpawnBrush::draw()` and `SpawnPreviewProvider` both read `BrushSettingsService::getDefaultSpawnRadius()`.
- [ ] Click-drag rectangle placement creates exactly one centered spawn sized `[1, 30]` with live drag preview and clean undo/redo.
- [ ] `Domain::Spawn`, `TileSnapshot`, `TileOps`, `SpawnXmlReader`, and `SpawnXmlWriter` preserve `kinds` and `npc_size`.
- [ ] All radius caps unified to `Config::Spawn::MAX_RADIUS` (`30`), including `SpawnPropertiesDialog`, `BrushSettingsService`, `BrushSettingsPanel`, `BrushVariationOps`, `SpawnTintPass`, and `CreatureBrush`.
- [ ] `SpawnBrush::canDraw()` prevents no-op undo/notifications on occupied spawn tiles.
- [ ] `SpawnTintPass` creature count badge counts only creatures inside `[cx-r..cx+r, cy-r..cy+r]`.
- [ ] Placing a spawn auto-enables `show_spawns`; `show_spawn_radius == false` hides both fill tint and radius border.
- [ ] `PreviewOverlay` uses `Config::Colors::SPAWN_RADIUS_BORDER`.
- [ ] `SpawnXmlWriter` iterates `chunk->getSpawnTiles()` using `tile->getPosition()`.
- [ ] `python tools/check_arch.py` passes with zero errors and all files remain `<= 500` lines.
- [ ] All listed CTest targets pass via `.\tools\build.ps1 <Target> -Test`.
