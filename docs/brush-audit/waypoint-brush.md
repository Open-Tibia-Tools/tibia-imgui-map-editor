# WaypointBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Verdict: Partial**

- Core data storage (`ChunkedMap::waypoints_`), OTBM V3–V5 read/write, XML sidecar read/write (`-waypoint.xml` / `-waypoints.xml`), and `WaypointOverlay` flame rendering exist and pass `ChunkedMapTests`, `OtbmRoundTripTests`, and `BrushSmoke`.
- Two blocking gaps prevent real editor usage: (1) `HistoryManager` has **no undo/redo** for waypoint mutations (only tile `waypoint_brush_id` is snapshotted), and (2) **no Waypoint Palette or UI exists** to create, name, list, rename, delete, or select waypoints (`setWaypointName()` has zero UI callers).
- Minor parity defects remain in `canDraw()`, case-insensitive stale-tile cleanup, multi-waypoint-on-same-tile collisions, duplicated overlay collection code, and preview color mismatch.

### 2. How It Works in RME Redux

- **Brush shell (deliberate no-op):** `source/brushes/waypoint/waypoint_brush.h:28-65` and `waypoint_brush.cpp:27-60`. `canDrag() == false`, `canSmear() == false`, `oneSizeFitsAll() == true`, `getLookID() == 0`, `canDraw()` requires `map->getTile(position) != nullptr` (`waypoint_brush.cpp:48-50`). `draw()`/`undraw()` both call `ASSERT(false)`.
- **Data model:** `source/game/waypoints.h:23-71`, `waypoints.cpp:23-114`. `Waypoints::waypoints` is `std::map<std::string, std::unique_ptr<Waypoint>>` keyed by lowercase name (`as_lower_str`). `addWaypoint(wp, replace)` creates a tile if missing and calls `t->getLocation()->increaseWaypointCount()` (`waypoints.cpp:28-34`). `renameWaypoint()` updates the lowercase key via `extract`/`insert` and calls `map.doChange()` (`waypoints.cpp:77-114`). Note: Redux `removeWaypoint()` (`waypoints.cpp:68-75`) does **not** decrement `waypoint_count` itself — callers must call `RemoveWaypointFromMap()` (`palette_waypoints.cpp:607-612`).
- **Placement & undo/redo:** `source/editor/operations/draw_operations.cpp:338-355` intercepts `WaypointBrush`, checks `canDraw(&editor.map, offset)`, looks up the `Waypoint*`, skips if `waypoint->pos == offset`, and pushes `Change::Create(waypoint, offset)` (`CHANGE_MOVE_WAYPOINT`, `source/editor/action.h:46, 55-58`). Execution in `source/editor/action.cpp:563-599` decrements old tile `waypoint_count`, increments new tile `waypoint_count`, swaps `wp->pos` <-> `p.pos` for reversible undo/redo, and marks both tiles dirty in change tracker and minimap.
- **Palette UI:** `source/palette/palette_waypoints.h:19-61`, `palette_waypoints.cpp:49-613`. Full NanoVG card list with search/filter, sort (Name/ID), Add, Rename, Remove, double-click Go To, right-click menu (`Go to Waypoint`, `Copy Position`, `Rename Waypoint...`, `Remove Waypoint`, `Add Waypoint...`), and `SelectWaypointByName()` which sets `g_brush_manager.waypoint_brush` and activates it.
- **Rendering & preview:** `source/rendering/drawers/overlays/marker_drawer.cpp:34-37` draws the blue `TileIndicatorType::Waypoint` ("WAYPT") badge when `!options.ingame && options.show_waypoints && waypoint`. `brush_overlay_drawer.cpp:553, 573-577` previews a single-tile `Waypoint` indicator. `map_overlay_collector.cpp:275-279` emits waypoint tooltips.
- **OTBM serialization:** `source/io/otbm/waypoint_serialization_otbm.cpp:7-70`. Reads `OTBM_WAYPOINTS`/`OTBM_WAYPOINT`, rejects empty name or `x == 0 || y == 0`; writes on `>= MAP_OTBM_3`, always emits empty node on `MAP_OTBM_5`.

### 3. How It Works in Tibia ImGui

- **Brush implementation:** `ImguiMapEditor/Brushes/Types/WaypointBrush.h:12-34`, `WaypointBrush.cpp:10-48`. Implements `IBrush` directly (`isDraggable() == false`, `getLookId() == 0`, inherits default `canDraw() == true`). Registered as an external member on `BrushController` (`BrushController.cpp:57`, `BrushController.h:383`).
  - `draw()` (`WaypointBrush.cpp:10-34`): returns early if `!tile || waypointName_.empty()`. Loops `map.getWaypoints()` using **case-sensitive** `existing.name == waypointName_` to clear `previousTile->setWaypointBrushId(InvalidBrushId)`, calls `map.upsertWaypoint(waypointName_, tile->getPosition())`, sets `tile->setWaypointBrushId(ctx.ownerBrushId)`, calls `map.markChanged()`.
  - `undraw()` (`WaypointBrush.cpp:36-48`): calls `map.removeWaypointAt(tile->getPosition())`, clears `waypoint_brush_id`, calls `map.markChanged()` unconditionally.
- **Domain storage:** `ImguiMapEditor/Domain/ChunkedMap.cpp:331-400`. Stores `std::vector<Waypoint> waypoints_` plus `waypoint_name_lookup_` keyed by `toLowerAscii(name)`. `upsertWaypoint()` rejects empty name or `pos.x == 0 || pos.y == 0` (`ChunkedMap.cpp:355-357`). `removeWaypointAt()` erases the first match by position and rebuilds lookup (`ChunkedMap.cpp:375-385`).
- **Undo/redo:** `ImguiMapEditor/Domain/History/TileSnapshot.cpp:210, 318` serializes only `tile->getWaypointBrushId()` (`BrushId`). `HistoryManager` (`Domain/History/HistoryManager.h:25-144`) has no map-level waypoint delta type; `BrushController::paintRecordedPosition()`/`eraseRecordedPosition()` (`BrushStroke.cpp:238-242, 322-325`) record only tile snapshots, so `ChunkedMap::waypoints_` is never restored on undo/redo.
- **Input & pick mode:** `BrushStroke.cpp:133` maps `BrushType::Waypoint` to `PointLike`. `BrushResolutionOps.cpp:202-222` resolves existing waypoints by `waypointBrushId` or `map_->getWaypointAt(pos)` and populates `selection.waypointName`. `MapInputController.cpp:241-246` handles non-draggable single clicks (`Ctrl+Click` calls `eraseBrush()`).
- **UI wiring:** `UI/Ribbon/Panels/BrushesPanel.cpp:45, 191-200` has a `Waypoint` toggle button calling `controller_->activateWaypointBrush()`, and `UI/Panels/` contains only `BrushSettingsPanel`, `MapPropertiesPanel`, and `NewMapPanel`. No code outside `BrushController.cpp:239` and `Tests/BrushSmokeMainPart3.h:178, 225` calls `setWaypointName()`.
- **Overlay & preview:** `Presentation/Overlays/WaypointOverlay.cpp:7-167` renders a blue flame + label (`zoom > 0.5f`). `Rendering/Frame/FrameDataCollector.cpp:28-48` duplicates `WaypointOverlay::collectVisibleWaypoints()` (`WaypointOverlay.cpp:84-119`). `OverlayRenderer.cpp:50-54` gates drawing by `settings.show_waypoints && !skip_detailed_overlays`. `Services/Preview/BrushPreviewFactory.cpp:35, 159-165` uses a green `ZoneBrushPreviewProvider` (`kWaypointBrushColor = 0x8044FF44`).
- **I/O:** `IO/Otbm/OtbmFastMetaParser.cpp:82-120` reads with case-insensitive duplicate rejection and `x == 0 || y == 0 || z > kMaxFloor` validation. `IO/Otbm/OtbmWriterEntry.cpp:253-300` writes V3+ inline / V5 always-emit. `IO/WaypointXmlReader.cpp:29-75` and `WaypointXmlWriter.cpp:8-67` handle XML sidecars (`Application/MapLoadingSidecars.cpp:280-316`).

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| Move/upsert named waypoint | `draw_operations.cpp:338-355` via `CHANGE_MOVE_WAYPOINT` | `WaypointBrush.cpp:10-34` + `ChunkedMap::upsertWaypoint` | Partial (case-sensitivity bug & phantom brushId) | P1 |
| `canDraw()` requires existing tile | `waypoint_brush.cpp:48-50` | Inherits `IBrush::canDraw() == true`; creates void tile | Missing | P1 |
| Undraw / remove waypoint at tile | Palette button only (`ASSERT(false)` in `undraw`) | `WaypointBrush::undraw()` (`Ctrl+Click`) | Better (direct undraw) | Intentional Divergence — ImGui Better |
| Undo / redo waypoint move/add/remove | `CHANGE_MOVE_WAYPOINT` (`action.cpp:563-599`) | Only `waypoint_brush_id` snapshotted; `waypoints_` not restored | Missing | P0 |
| Waypoint Palette (list, add, rename, remove, filter, sort, Go To, copy pos) | `palette_waypoints.cpp:49-613` | None (`setWaypointName` has 0 UI callers) | Missing | P0 |
| Rename waypoint | `Waypoints::renameWaypoint` (`waypoints.cpp:77-114`) | Not on `ChunkedMap` | Missing (part of palette) | P0 |
| Single waypoint per tile invariant | Location counter allows stacking (caveat in `getWaypoint(loc)`) | `upsertWaypoint` allows 2 names on same tile; `removeWaypointAt` deletes only 1 | Partial | P1 |
| Map overlay (`show_waypoints`) + tooltips | `MarkerDrawer` + `MapOverlayCollector` | `WaypointOverlay` flame + `FrameDataCollector` (duplicated) | Partial | P1 |
| Brush hover preview | Blue single-tile `WAYPT` indicator | Green `ZoneBrushPreviewProvider` (`0x8044FF44`) | Partial | P1 |
| OTBM V3–V5 & XML sidecar I/O | OTBM only in `waypoint_serialization_otbm.cpp` | OTBM + `-waypoint.xml` / `-waypoints.xml` sidecars | Full+ | Intentional Divergence — ImGui Better |
| Unconditional `markChanged()` guard | Only calls `doChange()` on real change | `undraw()` marks changed even on empty tile | Partial | P2 |
| Overlay label contrast & font standard | Shader/NVG badge | Raw `ImDrawList::AddText` without outline/`Typography` | Partial | P2 |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Self-contained `IBrush` implementation** without `ASSERT(false)` stubs or `draw_operations.cpp` special-casing.
- **Explicit `BrushController` DI** (`registerExternalBrush(&waypointBrush_)`, no `g_brush_manager` or `g_gui` globals).
- **Direct `Ctrl+Click` undraw** via `WaypointBrush::undraw()` and smart tile reselection (`BrushResolutionOps.cpp:202-222`) preserving `waypointName`.
- **Unified `ChunkedMap::waypoint_name_lookup_`** with `toLowerAscii` O(1) lookup, avoiding Redux's separate `TileLocation::waypoint_count` counter desync bug (Redux `removeWaypoint()` never decrements `waypoint_count`).
- **Dual OTBM + XML sidecar support** (`WaypointXmlReader`/`WaypointXmlWriter`, `MapLoadingSidecars.cpp:280-316`) with `OtbmWriteTarget::Otbm`/`Both` flexibility.
- **Explicit `BrushPreviewFactory` + `PreviewService` architecture** instead of hard-coded type branches in a monolithic drawer.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **[P0] No undo/redo for waypoint mutations** (`Domain/History/TileSnapshot.cpp:210, 318`; `Domain/History/HistoryManager.h:25-144`). Moving, placing, or erasing a waypoint (via `WaypointBrush` or `EraserBrush`) mutates `ChunkedMap::waypoints_` outside `HistoryManager`, leaving `tile->waypoint_brush_id` out of sync on undo/redo. Redux handles reversible swaps in `action.cpp:563-599`.
- **[P0] No Waypoint Palette / management UI** (`UI/Ribbon/Panels/BrushesPanel.cpp:191-200`; `UI/Panels/`). No UI exists to create, rename, remove, filter, sort, jump to, or select waypoints; `WaypointBrush::setWaypointName()` has zero UI callers, so the Ribbon `Waypoint` button is unusable on a fresh map. Also missing `ChunkedMap::renameWaypoint()`.
- **[P1] Missing `canDraw()` override & phantom `waypoint_brush_id`** (`Brushes/Types/WaypointBrush.cpp:10-34`). Inherits `canDraw() == true`, allowing placement on void tiles (creating empty tiles in `BrushStroke.cpp:70`). Worse, if `pos.x == 0 || pos.y == 0`, `ChunkedMap::upsertWaypoint()` returns `false` (`ChunkedMap.cpp:355-357`) while `WaypointBrush::draw()` ignores the return value, still sets `tile->setWaypointBrushId(ctx.ownerBrushId)`, and calls `map.markChanged()`.
- **[P1] Case-sensitive stale-tile cleanup & same-tile collision** (`Brushes/Types/WaypointBrush.cpp:17-24`; `Domain/ChunkedMap.cpp:354-385`). Moving `"depot"` when `"Depot"` exists misses the previous tile's `waypoint_brush_id` clear due to `existing.name == waypointName_`. Placing `"B"` on a tile already holding `"A"` leaves both in `waypoints_`; `removeWaypointAt()` deletes only the first match.
- **[P1] Duplicate waypoint collector & stale review comments** (`Rendering/Frame/FrameDataCollector.cpp:28-48` duplicates `Presentation/Overlays/WaypointOverlay.cpp:84-119`). `WaypointOverlay.cpp:18-74` contains a 57-line stale code-review monologue and duplicates `CoordUtils::tileToScreen` inline because `OverlayEntry` lacks `Position` (Z coordinate).
- **[P1] Preview color mismatch** (`Services/Preview/BrushPreviewFactory.cpp:35, 159-165`). Uses green (`0x8044FF44`) while the placed waypoint flame and RME's `WAYPT` indicator are blue.
- **[P2] Unconditional `map.markChanged()` on no-op `undraw()`** (`Brushes/Types/WaypointBrush.cpp:36-48`). Always marks map dirty even when `removeWaypointAt()` returned `false`.
- **[P2] Waypoint overlay label legibility & font scoping** (`Presentation/Overlays/WaypointOverlay.cpp:161-166`). Uses raw `AddText` without outline/pill background and without `Typography::ScopedFont`.
- **[Intentional Divergence — ImGui Better]** Self-contained `draw()`/`undraw()`, no `waypoint_count` counter drift, and XML sidecar persistence.

### 7. Related data/ & XML Findings

- Waypoints are per-map data (not in `data/<version>/brushes/*.xml`). No brush XML updates are required.
- `IO/WaypointXmlReader.cpp:56` and `IO/Otbm/OtbmFastMetaParser.cpp:101` both validate `x != 0 && y != 0 && z <= 15` and deduplicate case-insensitively (`toAsciiLower` / `toLowerAscii`), matching Redux `waypoint_serialization_otbm.cpp:27` (except ImGui also explicitly validates `z <= 15`).
- `Application/MapLoadingSidecars.cpp:283-286` loads `<stem>-waypoint.xml` first, then falls back to `<stem>-waypoints.xml`.

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals:**
  1. Add reversible undo/redo for waypoint add/move/remove/rename inside `HistoryManager` (used by `WaypointBrush`, `EraserBrush`, and the new Waypoint Palette).
  2. Add `ChunkedMap::renameWaypoint()` and enforce case-insensitive move cleanup + clear-existing-at-destination or explicit multi-waypoint handling.
  3. Add `WaypointBrush::canDraw()` and stop ignoring `upsertWaypoint()`/`removeWaypointAt()` return values.
  4. Add a focused `UI/Panels/WaypointPalettePanel` (or dockable palette tab) complying with `AGENTS.md` Typography/CTA/toolbar rules.
  5. Deduplicate waypoint overlay collection, remove stale comments in `WaypointOverlay.cpp`, and align preview color with the blue waypoint flame.
- **Non-Goals:**
  - Do **not** add Redux's `TileLocation::waypoint_count` redundant counter (keep `ChunkedMap::waypoints_` as single source of truth).
  - Do **not** port Redux globals (`g_gui`, `g_brush_manager`) or NanoVG/wxWidgets code.
  - Do **not** alter `OTBM_WAYPOINTS` wire format or XML sidecar schema.

### 2. Cross-Plan Dependencies

- **`eraser-brush.md`:** `EraserBrush::draw()` calls `map.removeWaypointAt(pos)` (`EraserBrush.cpp:84`). If `EraserBrush` keeps optional waypoint removal, it must record the waypoint delta in `HistoryManager` via the new helper from Step 1.
- **`history` / `TileSnapshot`:** Waypoint delta records belong on `HistoryEntry` (map-level metadata delta list), independent of `TileSnapshot` binary layout so tile snapshots remain LZ4-compact.
- **Palette/UI integration:** Wire `WaypointPalettePanel` in `UIFactory` / `MainWindow` / `WorkspaceController::bindSession()` (same pattern as tab-bound panels; no globals).

### 3. Architecture & Layer Compliance

- `Domain/` only: `WaypointChange` struct in `Domain/History/HistoryEntry.h` (no outer-layer includes); `renameWaypoint()` and `getWaypointByName()`/`removeWaypointAt()` helpers in `Domain/ChunkedMap.*`.
- `Brushes/` -> `Domain/`: `WaypointBrush` updates stay within `Brushes/Types/WaypointBrush.*`.
- `Presentation/Overlays/`: remove duplicated collector logic from `WaypointOverlay.cpp`; keep `Rendering/Frame/FrameDataCollector.cpp` as the single collection entry point (ImGui-free).
- `UI/Panels/`: new `WaypointPalettePanel.{h,cpp}` <= 500 lines; explicit DI via constructor/setter (`MapTabManager*` or `EditorSession*`, `BrushController*`, `GoToCallback`). Follow `AGENTS.md` rules: Verdana font via `Typography::ScopedFont`, ASCII-safe strings, icon-only compact header buttons (`ICON_FA_*` + tooltips including when disabled), Pattern A confirmation modal `[Delete] [Cancel]` with equal width.
- Add every new `.cpp` to matching `*_SOURCES` in `ImguiMapEditor/CMakeLists.txt`. Run `python tools/check_arch.py`.

### 4. Ordered Implementation Steps

1. **Extend `Domain::ChunkedMap` (`ImguiMapEditor/Domain/ChunkedMap.h`, `ChunkedMap.cpp`):**
   - Add `bool renameWaypoint(const std::string &oldName, const std::string &newName);` mirroring Redux `waypoints.cpp:77-114` (case-insensitive key check, case-only rename allowed, rejects empty/collision, calls `rebuildWaypointLookup()` + `markChanged()`).
   - Add helper `[[nodiscard]] bool hasWaypointAt(const Position &pos) const;` and `std::vector<Waypoint> getWaypointsAt(const Position &pos) const;` (or change `upsertWaypoint()` contract to optionally evict another waypoint at `pos` when `evictAtDestination = true`).
   - Add `static bool isValidWaypointPosition(const Position &pos)` (`pos.x > 0 && pos.y > 0 && pos.z >= 0 && pos.z <= Config::Map::MAX_FLOOR`).
2. **Add waypoint history deltas (`ImguiMapEditor/Domain/History/HistoryEntry.h`, `HistoryManager.h`, `HistoryManager.cpp`):**
   - Define `struct WaypointDelta { std::optional<ChunkedMap::Waypoint> before; std::optional<ChunkedMap::Waypoint> after; };` and store `std::vector<WaypointDelta> waypoint_deltas;` on `HistoryEntry` (and active-op vector `pending_waypoint_deltas_` on `HistoryManager`).
   - Expose `void recordWaypointChange(std::optional<ChunkedMap::Waypoint> before, std::optional<ChunkedMap::Waypoint> after);` — also support standalone `recordAndApplyWaypointOp(...)` for palette Add/Rename/Remove.
   - In `undo()`: apply `waypoint_deltas` in reverse (if `after`, remove by `after->name`; if `before`, `upsertWaypoint(before->name, before->position)` and sync `waypoint_brush_id` on affected tiles).
   - In `redo()`: apply `waypoint_deltas` forward (if `before`, remove by `before->name`; if `after`, `upsertWaypoint(after->name, after->position)` and sync `waypoint_brush_id`).
   - Keep `HistoryManager::endOperation()` pushing an entry when `!before_states_.empty() || !pending_waypoint_deltas_.empty()`.
3. **Fix `WaypointBrush` & `BrushController` (`ImguiMapEditor/Brushes/Types/WaypointBrush.{h,cpp}`, `Brushes/BrushStroke.cpp`):**
   - Override `bool canDraw(const Domain::ChunkedMap &map, const Domain::Position &pos) const override;` -> return `!waypointName_.empty() && map.getTile(pos) != nullptr && Domain::ChunkedMap::isValidWaypointPosition(pos);`.
   - In `draw()`: capture `before = map.getWaypointByName(waypointName_)` (case-insensitive via lookup!), clear `previousTile->setWaypointBrushId(InvalidBrushId)` using `before->position`, evict any other waypoint at `tile->getPosition()` if policy is 1-per-tile (recording its `before` -> `std::nullopt` delta), call `if (!map.upsertWaypoint(...)) return;`, set `tile->setWaypointBrushId(ctx.ownerBrushId)`, record delta via `ctx.history` (or `BrushController::paintWaypointRecordedPosition()` if keeping `DrawContext` history-free — preferred: keep `DrawContext` clean and record before/after inside `BrushStroke.cpp`!).
   - In `undraw()`: return early if `!map.removeWaypointAt(tile->getPosition())`; only clear `waypoint_brush_id` and call `map.markChanged()` on actual removal.
   - Note: `BrushController::paintRecordedPosition()` / `eraseRecordedPosition()` (`BrushStroke.cpp:209-243, 290-326`) should snapshot waypoint deltas around `WaypointBrush` calls (and `EraserBrush` if erasing waypoints).
4. **Create `UI/Panels/WaypointPalettePanel.{h,cpp}` and wire it:**
   - Keep file <= 450 lines. Search bar (`InputText` ASCII-safe placeholder `"Filter waypoints..."`), sort combo (`Order`, `Name`, `Position`), scrollable list (`ImGui::PushID`/`PopID`) showing index, name, and `(x, y, z)` or `"Unplaced"`.
   - Compact icon-only header toolbar (`ICON_FA_PLUS` Add, `ICON_FA_PEN` Rename, `ICON_FA_TRASH` Remove, `ICON_FA_CROSSHAIRS` Go To — square `ImVec2(frame_h, frame_h)` with `ImGuiHoveredFlags_AllowWhenDisabled` tooltips).
   - Double-click row -> `on_go_to_(wp.position)`. Single-click -> `waypointBrush->setWaypointName(wp.name)` + `controller->activateWaypointBrush()`. Right-click context menu: `Go to Waypoint`, `Copy Position`, `Rename...`, `Remove`.
   - Add/Rename popups use Pattern A right-aligned equal-width buttons: `[Create] [Cancel]` / `[Save] [Cancel]`. Remove confirms via `[Delete] [Cancel]` if placed.
   - Add `UI/Panels/WaypointPalettePanel.cpp` to `CMakeLists.txt` (`UI_SOURCES`). Wire in `UIFactory`, `MainWindow`, `WorkspaceController::bindSession()`, and `CallbackMediator`.
   - Update `BrushesPanel.cpp:191-200` tooltip to mention selecting/creating a waypoint in the Waypoint panel (and optionally auto-focus that panel when clicked with empty `waypointName_`).
5. **Clean up `WaypointOverlay` & preview color:**
   - Delete stale review monologue comments in `Presentation/Overlays/WaypointOverlay.cpp:18-74`.
   - Remove duplicate `WaypointOverlay::collectVisibleWaypoints()` (or have `FrameDataCollector::collectWaypoints()` call one shared static helper in `Rendering/`).
   - Optionally add `Domain::Position tile_pos` to `OverlayEntry` (only if low-impact) so `WaypointOverlay` calls `CoordUtils::tileToScreen`; otherwise document the pre-projected unzoomed coordinate invariant in 2 lines.
   - Add 1px dark outline behind waypoint label text in `WaypointOverlay::drawWaypointFlame()` and wrap label rendering in `Typography::ScopedFont` (`Small`).
   - Change `kWaypointBrushColor` in `Services/Preview/BrushPreviewFactory.cpp:35` from `0x8044FF44` (green) to `0x804040FF` (blue, matching `Config::Colors::WAYPOINT_FLAME_INNER`).

### 5. Data / XML Updates

None required. Keep `IO/WaypointXmlReader.cpp` and `IO/WaypointXmlWriter.cpp` unchanged (except reuse `Domain::ChunkedMap::isValidWaypointPosition` to stay DRY).

### 6. Verification & Test Plan

- **Architecture guard:** `python tools/check_arch.py`
- **Build & run tests:**
  - `.\tools\build.ps1 ChunkedMapTests -Test`
  - `.\tools\build.ps1 HistoryManagerTests -Test`
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 OtbmRoundTripTests -Test`
- **New `require(...)` cases:**
  - `ChunkedMapTests.cpp`:
    - `renameWaypoint("Depot", "depot")` preserves single entry with updated display casing.
    - `renameWaypoint("Depot", "Temple")` updates lookup key (`getWaypointByName("temple") != nullptr`, `"depot" == nullptr`).
    - `renameWaypoint("Depot", "Existing")` returns `false` and leaves both untouched.
    - `isValidWaypointPosition({0, 10, 7}) == false`, `{10, 10, 16} == false`, `{10, 10, 7} == true`.
  - `HistoryManagerTests.cpp`:
    - Place waypoint `"Alpha"` at `(10, 10, 7)` -> move to `(12, 10, 7)` -> `undo()` restores `(10, 10, 7)` and restores `waypoint_brush_id` on old tile while clearing new tile -> `redo()` moves back to `(12, 10, 7)`.
    - Delete waypoint `"Alpha"` -> `undo()` restores `"Alpha"` at `(12, 10, 7)` -> `redo()` removes it again.
    - Rename `"Alpha"` -> `"Beta"` -> `undo()` restores `"Alpha"` -> `redo()` restores `"Beta"`.
  - `BrushSmokeMainPart3.h`:
    - `WaypointBrush::canDraw()` returns `false` on void tile, empty name, and `(0, 5, 7)`.
    - Case-insensitive move: place `"SmokeWp"` at `p1`, call `setWaypointName("smokewp")`, draw at `p2` -> `p1.getWaypointBrushId() == InvalidBrushId`, `p2.getWaypointBrushId() != InvalidBrushId`.
    - Placing `"Wp2"` on tile holding `"Wp1"` replaces `"Wp1"` cleanly (1 waypoint on tile).
    - `undraw()` on tile without waypoint returns cleanly without calling `markChanged()`.

### 7. Definition of Done

- [ ] `HistoryManager` undo/redo restores waypoint add/move/remove/rename and keeps tile `waypoint_brush_id` synchronized.
- [ ] `WaypointPalettePanel` supports list, search, sort, add, rename, remove, double-click Go To, copy position, and activates `WaypointBrush` with the selected name.
- [ ] `WaypointBrush::canDraw()` rejects void tiles, empty names, and `x == 0 || y == 0 || z > 15`.
- [ ] Case-insensitive move clears the previous tile's `waypoint_brush_id`; `undraw()` does not mark unchanged maps dirty.
- [ ] Stale comments removed from `WaypointOverlay.cpp`, duplicate collector consolidated, preview color aligned to blue.
- [ ] `WaypointPalettePanel.cpp` added to `ImguiMapEditor/CMakeLists.txt` and all modified/new files <= 500 lines.
- [ ] `python tools/check_arch.py` passes with zero violations.
- [ ] `ChunkedMapTests`, `HistoryManagerTests`, `BrushSmoke`, and `OtbmRoundTripTests` pass via `.\tools\build.ps1 <Target> -Test`.
