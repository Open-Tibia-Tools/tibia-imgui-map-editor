# ZoneBrush (OTBM 5 / Canary Zones) — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict
**Verdict: Missing**

- ImGui already has a solid **data & I/O foundation** for OTBM 5 zones: `TileExtraData::zone_ids`, `ChunkedMap::zones_`, `TileSnapshot` LZ4 undo/redo, `OtbmFastTileParser` / `OtbmWriter` (`OtbmNode::TileZone = 19`), `ZonesXmlReader` / `ZonesXmlWriter`, `synthesizeOrphanZones()`, and `MapSavingService` atomic sidecar saving.
- The **interactive feature set is entirely missing**: no `BrushType::Zone`, no `ZoneBrush` class, no `ZoneIndex` spatial/cluster index, no `ZonePaletteWindow` (only a `MenuBar` stub), no `ViewSettings::show_zones` toggle, no zone overlay rendering or cluster tooltips, no downgrade warning, and no zone cleanup in `ChunkedMap::removeZone`, `EraserBrush`, `ClipboardService`, or `MapEditingService`.
- Implementing `ZoneBrush` in ImGui should preserve ImGui's superior XML reader/writer and `HistoryManager` undo model (avoiding Redux's undo-queue wipe on zone deletion) and give `ZoneBrush` color-accurate hover previews (missing in Redux).

### 2. How It Works in RME Redux

- **OTBM 5 capability gate**: `Map::supportsZones()` returns `mapVersion.otbm == MAP_OTBM_5` (`source/map/map.h:159-161`).
- **Map registry & CRUD** (`source/map/map.h:164-176`, `source/map/map.cpp:205-313`):
  - `addZone(name)` (`map.cpp:215-233`) rejects empty or duplicate names, allocates monotonic ID `>= 1` skipping both `zones` and `zone_index.hasZone(id)` (prevents adopting orphan tile IDs).
  - `renameZone(id, name)` (`map.cpp:235-250`) enforces unique non-empty names while keeping `id` stable.
  - `removeZone(id)` (`map.cpp:252-265`) erases metadata, iterates `zone_index.getPositions(id)` to call `tile->removeZone(id)`, and removes the zone from `zone_index`.
- **Spatial & cluster index (`ZoneIndex`)**: `source/map/zone_index.h:20-93`, `zone_index.cpp:1-369`:
  - Maps `uint16_t zoneId -> ZoneData { sorted vector<Position>, mutable vector<ZoneCluster>, mutable bool clusters_dirty, uint16_t floors_mask }`.
  - `updateClusters()` (`zone_index.cpp:50-188`) runs per-floor 8-connected DSU using 4 causal predecessors (`{-1,-1}, {0,-1}, {1,-1}, {-1,0}`) on `(z, y, x)`-sorted positions, computes each cluster's AABB, `tile_count`, and `centroid_pos` (tile closest to average x/y).
  - `addTilesBulk()` (`zone_index.cpp:241-274`) uses `inplace_merge` + `unique` after multithreaded load (`source/io/iomap_otbm.cpp:648-656`).
  - `action.cpp` syncs `zone_index` on every undo/redo tile swap (`source/editor/action.cpp:222-224, 250-254, 269-273, 463-465, 483-487, 494-498, 523-525`).
- **`ZoneBrush`** (`source/brushes/zone/zone_brush.h:11-39`, `zone_brush.cpp:12-30`):
  - Registered once on `g_brush_manager.zone_brush` (`source/brushes/brush.cpp:106`, `brush_manager.h:153`); holds mutable `uint16_t zone_id = 0` set by the palette.
  - `canDraw(map, pos)`: `zone_id != 0 && map && map->supportsZones() && (tile = map->getTile(pos)) && tile->hasGround()`.
  - `draw(map, tile, param)`: `if (tile && tile->hasGround()) tile->addZone(zone_id);`.
  - `undraw(map, tile)`: `if (tile) tile->removeZone(zone_id);`.
  - `canDrag() == true`, `getLookID() == 0`, `getName() == "Zone Brush"`.
  - Note: `BrushOverlayDrawer` (`source/rendering/drawers/overlays/brush_overlay_drawer.cpp:142-155`) has **no `ZoneBrush` branch**, so cursor preview falls back to `COLOR_BLANK` (white 50% alpha).
  - Post-stroke refresh: `DrawingController::HandleRelease` (`source/rendering/ui/drawing_controller.cpp:405-406`) calls `g_gui.UpdateZonePalette(zoneBrush->getZone())`.
- **Zone Palette (`ZonePalettePanel`)**: `source/palette/palette_zones.h:18-72`, `palette_zones.cpp:1-907`, registered in `source/palette/hardcoded_palette_registry.cpp:32-40, 66`:
  - Dynamically shown/hidden based on `map->supportsZones()` (`source/palette/palette_window.cpp:186-214`, `source/ui/menubar/palette_menu_handler.cpp:142-144, 180-185`); switching off OTBM 5 deselects active `ZoneBrush`.
  - Tree canvas with expandable zone group headers (`#id`, 32x32 golden-ratio swatch, name, area count, total tile count) and child area rows (`Area #N`, centroid `[x,y,z]`, cluster tile count).
  - Toolbar: filter (matches name, ID, formatted coords, `"area N"`), sort (Name/ID asc/desc), Expand All / Collapse All.
  - Actions: Add, Rename, Remove, Go To Zone (double-click jumps to largest cluster on group row, or specific cluster centroid on child row), right-click context menu.
  - **Destructive UX flaw**: `OnClickRemoveZone()` calls `editor->actionQueue->clear()` (`palette_zones.cpp:873-877`), wiping all undo history.
- **Colors & Rendering**:
  - `getZoneColor(zone_id)` (`source/rendering/indicators/zone_colors.h:17-55`): golden-ratio HSV spread (`hue = fmod(id * 0.618034f, 1.0f) * 6.0f`) with precomputed 1024-entry table.
  - `DrawingOptions::current_zone_id` set from active `ZoneBrush` in `MapDrawer::SetupVars` (`source/rendering/map_drawer.cpp:72-74`).
  - `ZoneOverlayDrawer::drawFloorZones` (`source/rendering/drawers/overlays/zone_overlay_drawer.cpp:698-809`): skips if `!map.supportsZones() || options.ingame || !options.show_zones || view.zoom > kZoomLODCutoff || !map.zone_index.hasFloor(z)`. Emphasizes active zone (`0.45f` alpha vs `0.25f`). Tiles with >= 2 zones render top/bottom split (primary = active zone if present else lowest ID; secondary = second zone). Draws 2px border along edges where neighbor `primary` differs when `options.show_zone_borders`.
  - Cluster tooltips: `MapOverlayCollector` (`source/rendering/drawers/overlays/map_overlay_collector.cpp:334-366`) emits `TooltipCategory::ZONE` at each cluster centroid (`name`, `Area #i of N`, tile count, swatch RGB; skips cluster recompute during drag via `!options.is_drawing`).
  - View toggle: `SHOW_ZONES` enabled only when `supportsZones()` (`source/ui/menubar/menubar_action_manager.cpp:273-274`, `view_settings_handler.cpp:89, 176-178`).
- **IO, Editing & Conversion**:
  - `TileSerializationOTBM`: reads `OTBM_TILE_ZONE` on `MAP_OTBM_5` (`source/io/otbm/tile_serialization_otbm.cpp:27-52, 272-276`), writes node 19 only for `MAP_OTBM_5` (`tile_serialization_otbm.cpp:428-435`).
  - `MapXMLIO::loadZones/saveZones` (`source/io/map_xml_io.cpp:722-768`): reads `zoneid` only (no legacy `id` fallback).
  - `IOMapOTBM` synthesizes `"Zone N"` placeholders for unreferenced tile IDs (`source/io/iomap_otbm.cpp:285-293`).
  - `SelectionOperations::destroySelection` clears zones when ground is deleted (`source/editor/operations/selection_operations.cpp:450-453`); `CopyOperations::copy/cut/paste` copy/clear zones with ground and strip on non-V5 paste (`source/editor/operations/copy_operations.cpp:41-45, 98-105, 188-190`).
  - `EraserBrush` leaves `zoneIds` intact (`source/brushes/eraser/eraser_brush.cpp:48-75`).
  - `EditorPersistence` import remaps zone IDs by name (`source/editor/persistence/editor_persistence.cpp:564-574, 666-679`).
  - `MapVersionChanger` prompts a data-loss confirmation dialog when downgrading from OTBM 5 to `< 5` with zones (`source/editor/operations/map_version_changer.cpp:42-52`).

### 3. How It Works in Tibia ImGui

- **Domain storage (already complete)**:
  - `Domain::TileExtraData::zone_ids` (`std::vector<uint16_t>`) in `ImguiMapEditor/Domain/Tile.h:74, 178-186`; `Tile::addZoneId/removeZoneId/hasZoneId/getZoneIds/clearZoneIds` in `Domain/Tile.cpp:245-288` keep IDs sorted, unique, rejecting `0`, capped at `65535`. Note: `removeZoneId`/`clearZoneIds` do not release `extra_` when empty.
  - `Domain::ChunkedMap::zones_` (`std::unordered_map<uint16_t, std::string>`) + `addZone(id, name)`, `removeZone(id)`, `getZoneName(id)`, `getZones()`, `clearZones()` (`Domain/ChunkedMap.h:286-294, 405`, `ChunkedMap.cpp:441-465`). **Gaps**: no `supportsZones()`, no auto-ID allocator, no duplicate-name check, and `removeZone(id)` does **not** strip `id` from tiles.
  - `Tile::hasSerializableContent()` (`Domain/TileOps.cpp:33`), `clone()` (`TileOps.cpp:119`), `hasSameState()` (`TileOps.cpp:136`) all handle `zone_ids`.
- **History / Undo-Redo (already complete for tiles)**:
  - `Domain::History::TileSnapshot` serializes and restores `zone_ids` (`Domain/History/TileSnapshot.cpp:234-239, 342-346`), verified by `Tests/OtbmV5GzipTests.cpp:325-357`.
- **OTBM & XML I/O (already complete)**:
  - `IO::OtbmFastTileParser` (`ImguiMapEditor/IO/Otbm/OtbmFastTileParser.cpp:210-252`) parses `OtbmNode::TileZone` (19) on `OtbmVersion::V5`, rejects zone ID `0` with warning, preserves malformed and V1-V4 `TileZone` nodes recursively as opaque (verified in `Tests/Gate2RegressionTests.cpp:255-295`, `Tests/OtbmTilePlacementTests.cpp:321-373`).
  - `IO::OtbmWriter` (`IO/Otbm/OtbmWriter.cpp:192-245`, `OtbmWriterEntry.cpp:120-130`) writes node 19 strictly on `V5`, warns on `< V5` omission and `> 65535` truncation.
  - `IO::ZonesXmlReader` (`IO/ZonesXmlReader.cpp:10-58`) accepts both `zoneid` and legacy `id`, skips malformed/duplicate entries, preserves pre-existing zones.
  - `IO::ZonesXmlWriter` (`IO/ZonesXmlWriter.cpp:11-76`) outputs ID-sorted UTF-8 XML with `create_directories` and error string.
  - `MapLoadingService::loadSidecars` (`Application/MapLoadingSidecars.cpp:72-107, 192-209`) loads `-zones.xml`/`-zone.xml` (even on non-V5 maps) and runs `synthesizeOrphanZones()`.
  - `MapSavingService` (`Services/Map/MapSavingService.cpp:124-126, 300-313`) auto-sets `<stem>-zones.xml` and saves atomically on `is_v5`.
- **Stubs & missing layers**:
  - `BrushType` (`Brushes/Core/IBrush.h:34-52`) has 17 values and **no `BrushType::Zone`**.
  - No `ZoneBrush`, no `ZoneIndex`, no `ZonePaletteWindow`, no `ZoneOverlay`, no `Utils/ZoneColor.h`, no `ViewSettings::show_zones` (even though `Tests/MenuBarTomlTests.cpp:84, 115` already lists `"SHOW_ZONES"` and `"ALWAYS_SHOW_ZONES"`!).
  - `Presentation/MenuBar.cpp:333-334` renders `renderReduxStub(ICON_FA_VECTOR_SQUARE " Zone (redux)", nullptr, "Select the Zone palette.")`.
  - `UI/Panels/MapPropertiesPanel.cpp:157-158`, `UI/Dialogs/Startup/SelectedMapPanel.cpp:106`, `UI/DTOs/SelectedMapInfo.h:25`, and `UI/PreferencesDialogTabs.cpp:176` already display zone file/preference metadata.
  - `Brushes/Types/EraserBrush.cpp:77-90`, `Services/ClipboardService.cpp:150-221, 265-309, 391-448`, and `Services/Map/MapEditingService.cpp:252-277` never touch `zone_ids`.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| `Tile::zone_ids` sorted, unique, non-zero, max 65535 | `tile.h:339-398` | `Tile.h:74,178-186`, `Tile.cpp:245-288` | Full | — |
| `TileSnapshot` LZ4 undo/redo for `zone_ids` | `ActionQueue` tile swap | `TileSnapshot.cpp:234-239,342-346` | Full | — |
| OTBM v5 `TileZone` (19) read/write + opaque fallback | `tile_serialization_otbm.cpp:27-52,272-276,428-435` | `OtbmFastTileParser.cpp:210-252`, `OtbmWriter.cpp:192-245` | Full | — |
| `ZonesXmlReader` / `ZonesXmlWriter` | `map_xml_io.cpp:722-768` (`zoneid` only) | `ZonesXmlReader.cpp:10-58` (`zoneid` + `id`), `ZonesXmlWriter.cpp:11-76` (sorted) | Better in ImGui | Intentional Divergence — ImGui Better |
| Orphan zone placeholder synthesis on load | `iomap_otbm.cpp:285-293` | `MapLoadingSidecars.cpp:72-107` | Full | — |
| `ChunkedMap::supportsZones()` + gate sidecar load on V5 | `map.h:159-161` | Missing; `MapLoadingSidecars.cpp:193` loads unconditionally | Missing | P1 |
| `ChunkedMap::addZone(name)` auto-ID + duplicate-name guard + `removeZone` strips tiles | `map.cpp:215-265` | Explicit-ID `addZone(id, name)` only; `removeZone` orphans tile refs (`ChunkedMap.cpp:441-453`) | Missing | P0 |
| `BrushType::Zone` & `ZoneBrush` (`canDraw`/`draw`/`undraw`) | `zone_brush.h/.cpp`, `brush.cpp:106` | Missing (`IBrush.h:34-52`) | Missing | P0 |
| `ZoneIndex` spatial index + 8-connected DSU clusters | `zone_index.h/.cpp`, `action.cpp` sync | Missing | Missing | P0 |
| `ZonePaletteWindow` (tree, areas, filter, sort, Add/Rename/Remove, Go To) | `palette_zones.h/.cpp` (wipes undo on remove) | Menu stub only (`MenuBar.cpp:333-334`) | Missing | P1 |
| Deterministic golden-ratio `getZoneColor(id)` | `zone_colors.h:17-55` | Missing | Missing | P1 |
| `ZoneOverlay` (translucent wash, active highlight, 2-zone split, 2px borders) | `zone_overlay_drawer.cpp:698-809` | Missing | Missing | P1 |
| `ViewSettings::show_zones` + `SHOW_ZONES` menu/hotkey binding | `drawing_options.h:81`, `menubar_action_manager.cpp:273-274` | Missing (`MenuBarTomlTests.cpp:115` expects ID) | Missing | P1 |
| Zone brush cursor preview colored by `getZoneColor(id)` | Falls back to white (`brush_overlay_drawer.cpp:142-155`) | Missing (can reuse `ZoneBrushPreviewProvider`) | Missing | P1 |
| Zone cluster centroid tooltips | `map_overlay_collector.cpp:334-366` | Missing | Missing | P2 |
| `EraserBrush` zone cleanup policy | Leaves zones (`eraser_brush.cpp:48-75`) | Leaves zones (`EraserBrush.cpp:77-90`) | Parity (both orphan on ground erase) | P2 |
| `ClipboardService` copy/cut/paste + `replace_mode` + non-V5 strip | `copy_operations.cpp:41-45,98-105,188-190` | Dropped (`ClipboardService.cpp:150-221,273-276,391-448`) | Missing | P0 |
| `MapEditingService::moveItems` transfers zones with ground | Move preserves tile zones | Dropped (`MapEditingService.cpp:252-277`) | Missing | P1 |
| Import map zone ID remapping by name | `editor_persistence.cpp:564-574,666-679` | Missing | Missing | P2 |
| OTBM 5 -> `< 5` downgrade confirmation dialog | `map_version_changer.cpp:42-52` | Writer warns after save only (`OtbmWriter.cpp:237-240`) | Missing | P2 |
| Zone palette removal undoable | Clears entire `actionQueue` (`palette_zones.cpp:873-877`) | To be implemented undoably | Planned Better | Intentional Divergence — ImGui Better |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Superior `ZonesXmlReader` & `ZonesXmlWriter`**: accepts legacy `id` alongside `zoneid`, sorts XML deterministically by ID, creates parent directories, returns structured error strings (`IO/ZonesXmlReader.cpp:31-35`, `IO/ZonesXmlWriter.cpp:22-74`).
- **Atomic sidecar saves & opaque preservation**: `MapSavingService` stages writes atomically; `OtbmFastTileParser` preserves malformed and V1-V4 `TileZone` nodes recursively without data loss.
- **`TileSnapshot` already serializes `zone_ids`**: zero changes needed to the LZ4 snapshot format (`TileSnapshot.cpp:234-239, 342-346`).
- **Explicit DI & no globals**: `ZoneBrush` belongs as a value member on `BrushController` (like `HouseBrush`/`FlagBrush`), with `ZoneIndex` scoped per `EditorSession`/`ChunkedMap` — never `g_brush_manager` or `static` mutable state.
- **Better preview architecture**: `ZoneBrushPreviewProvider` can display the actual `getZoneColor(zone_id)` tint, fixing Redux's white fallback.
- **Undo-safe zone deletion**: removing a zone can clear tile IDs through `HistoryManager` rather than wiping the undo stack like Redux (`palette_zones.cpp:873-877`).

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **P0 — Missing `BrushType::Zone` and `ZoneBrush`**: no way to paint or erase OTBM 5 zone IDs (`Brushes/Core/IBrush.h:34-52`, `BrushController.h`).
- **P0 — Missing `ZoneIndex` spatial & cluster index**: no O(1) lookup by zone ID, no per-floor bitmask for fast overlay culling, and no 8-connected DSU clusters (Redux `source/map/zone_index.h/.cpp`).
- **P0 — `ChunkedMap::addZone` / `removeZone` lack auto-ID, uniqueness checks, and tile stripping**: `Domain/ChunkedMap.cpp:441-453` permits duplicate names and leaves dangling `zone_id`s on tiles after `removeZone(id)`.
- **P0 — `ClipboardService` copy/cut/paste drops `zone_ids` and leaves stale zones in `replace_mode`**: `Services/ClipboardService.cpp:150-221, 273-276, 391-448` (and does not strip zones when pasting into non-V5 maps).
- **P1 — Missing `ZonePaletteWindow` & `PaletteWindowManager` integration**: `Presentation/MenuBar.cpp:333-334` is only a stub; no UI to list, filter, sort, add, rename, remove, or jump to zones.
- **P1 — Missing `ZoneOverlay` & `Utils/ZoneColor.h`**: no in-viewport visualization of OTBM 5 zones, active-zone emphasis, 2-zone split, or 2px borders (Redux `zone_overlay_drawer.cpp:698-809`, `zone_colors.h:17-55`).
- **P1 — Missing `ViewSettings::show_zones` & `SHOW_ZONES` action binding**: `Services/ViewSettings.h` lacks `show_zones`, leaving `MenuBarTomlTests.cpp:115` unwired.
- **P1 — Missing `ChunkedMap::supportsZones()` and V5 gate on `MapLoadingSidecars`**: `MapLoadingSidecars.cpp:193-209` loads `-zones.xml` even on non-V5 maps.
- **P1 — Missing `ZoneBrush` cursor preview provider**: `Services/Preview/BrushPreviewFactory.cpp` returns `nullptr` for `ZoneBrush` (should return `ZoneBrushPreviewProvider` colored by `getZoneColor(zone_id)`).
- **P1 — `MapEditingService::moveItems` does not transfer `zone_ids` with ground**: `Services/Map/MapEditingService.cpp:252-277`.
- **P2 — Missing zone cluster centroid tooltips**: Redux `map_overlay_collector.cpp:334-366`.
- **P2 — `EraserBrush::draw` leaves `zone_ids` when ground is erased**: `Brushes/Types/EraserBrush.cpp:77-90` (matches Redux `EraserBrush`, though Redux `destroySelection` clears zones on ground delete at `selection_operations.cpp:450-453`). Cross-plan with `eraser-brush.md`.
- **P2 — Missing `ImportMapDialog` zone ID remapping by name**: Redux `editor_persistence.cpp:564-574, 666-679`.
- **P2 — Missing OTBM 5 -> `< 5` downgrade confirmation prompt**: Redux `map_version_changer.cpp:42-52` (ImGui only emits post-save warning).
- **P2 — `Tile::removeZoneId` / `clearZoneIds` do not free empty `extra_`**: `Domain/Tile.cpp:260-269, 283-288` (minor memory cleanup when all optional metadata is empty).
- **Intentional Divergence — ImGui Better**: `ZonesXmlReader` legacy `id` support, deterministic sorted `ZonesXmlWriter`, `HistoryManager`-backed zone removal (instead of Redux's `actionQueue->clear()`), and zone-colored brush cursor preview.

### 7. Related data/ & XML Findings

- **No XML definitions for `ZoneBrush`**: neither repo lists `type="zone"` in `data/*/brushes/brushes.xml` or `palettes.xml`; Redux registers it via `hardcoded_palette_registry.cpp:66` and `brush.cpp:106`.
- **Data directory version gap**: Redux includes `data/1525-CrystalServer/` (plus `1010`, `1020`, `1021`, `1030`, `1031`, `1035`, `1041`, `1077`, `10100`); ImGui's `data/` ends at `1330`. Real OTBM 5 testing in ImGui currently relies on external `TME_TESTY_DIR/tibia-client-15.25.0a00a0/world.otbm` + `world-zones.xml` (`Tests/OtbmV5GzipTests.cpp:377-459`).
- **Sidecar naming parity**: both repos default to `<stem>-zones.xml` (`MapSavingService.cpp:125`, `OtbmWriterEntry.cpp:123`, `map.cpp:69`), and ImGui additionally falls back to `<stem>-zone.xml` on read (`MapLoadingSidecars.cpp:195`).

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**:
  - Implement `BrushType::Zone`, `Brushes::ZoneBrush`, `Domain::ZoneIndex` (with 8-connected DSU clusters), and `Utils::getZoneColor`.
  - Complete `ChunkedMap` zone APIs (`supportsZones()`, `allocateZoneId()`, `renameZone()`, safe `removeZone()`).
  - Add `ZonePaletteWindow` (ImGui, OTBM-5 gated, ASCII-safe typography, Pattern A modals) and wire `MenuBar.cpp:333-334` + `PaletteWindowManager`.
  - Add `Presentation/Overlays/ZoneOverlay` (owned by `OverlayManager`), `ViewSettings::show_zones`, zone-colored cursor preview via `ZoneBrushPreviewProvider`, and cluster tooltips.
  - Sync `ZoneIndex` on map load, brush strokes, clipboard, move, and undo/redo; handle `zone_ids` in `ClipboardService` and `MapEditingService`.
- **Non-Goals**:
  - Do not port Redux's `g_brush_manager`, `NanoVGCanvas`, `wxWidgets` dialogs, or `actionQueue->clear()` on zone removal.
  - Do not add `data/1525-CrystalServer/` asset trees in this plan.
  - Do not alter `IO/Otbm/OtbmFastTileParser` or `TileSnapshot` binary layout (already complete).

### 2. Cross-Plan Dependencies

- **`brush-core.md`**: Adding `BrushType::Zone` to `Brushes/Core/IBrush.h:34-52` requires updating every exhaustive `switch (brush->getType())` (`Brushes/BrushStroke.cpp:113-136`, `UI/Helpers/PaletteGridModel.cpp`, `UI/Helpers/BrushTooltipCollector.cpp`, `UI/Utils/BrushPreviewResolver.cpp`).
- **`eraser-brush.md`**: Decide whether `EraserBrush::draw` clears `zone_ids` when `eraseGround_` removes ground (recommended to match `SelectionOperations::destroySelection` and prevent orphaned OTBM 5 zone IDs on void tiles) or adds an explicit `eraseZones_` toggle (default `false` for strict Redux `EraserBrush` parity).
- **`flag-brush.md`**: Shares `ClipboardService` / `MapEditingService` ground-property transfer helpers, `OverlayManager` registration in `MapPanel.cpp`, `ViewSettings::show_zone_borders`, and `BrushPreviewFactory` / `PreviewOverlay` outer-border preview support.

### 3. Architecture & Layer Compliance

- `Domain/ZoneIndex.{h,cpp}`: pure data structure depending only on `Domain/Position.h` (no ImGui, no GL, no Services). Owned per `EditorSession` (or directly on `Domain::ChunkedMap` — placing it on `EditorSession` keeps `ChunkedMap` lean, or on `ChunkedMap` lets `Rendering/`/`Presentation/` query it with zero extra plumbing; **recommended**: member on `Domain::ChunkedMap` or passed as `const Domain::ZoneIndex*` into `OverlayManager`). Never a singleton.
- `Utils/ZoneColor.h`: pure constexpr/inline HSV golden-ratio color helper (no ImGui, no GL), shared by `UI/Windows/ZonePaletteWindow`, `Services/Preview/BrushPreviewFactory`, and `Presentation/Overlays/ZoneOverlay`.
- `Brushes/Types/ZoneBrush.{h,cpp}`: registered as a value member on `BrushController` (like `HouseBrush`), zero globals.
- `Presentation/Overlays/ZoneOverlay.{h,cpp}`: `ImDrawList` overlay owned by `OverlayManager` (never `<imgui.h>` in `Rendering/`).
- `UI/Windows/ZonePaletteWindow.{h,cpp}`: follows `AGENTS.md` typography (`Verdana`, `Typography::ScopedFont`, ASCII-safe strings), compact square icon-only header toolbar buttons (`ImGuiHoveredFlags_AllowWhenDisabled`), and Pattern A modals (`[Create] [Cancel]`, `[Rename] [Cancel]`, `[Remove] [Cancel]` with uniform button widths/heights).
- Add every new `.cpp` explicitly to `ImguiMapEditor/CMakeLists.txt` `*_SOURCES`; keep every file `<= 500` lines.

### 4. Ordered Implementation Steps

1. **Color utility (`Utils/ZoneColor.h`)**:
   - Create `ImguiMapEditor/Utils/ZoneColor.h` implementing `struct ZoneRgb { float r, g, b; };`, `computeZoneColor(uint16_t zone_id)`, `getZoneColor(uint16_t zone_id)` (1024-entry `constinit`/lazy local static table — read-only pure function, no mutable global state), and `getZonePreviewArgb(uint16_t zone_id, uint8_t alpha = 0x80)`.
2. **Spatial & cluster index (`Domain/ZoneIndex.{h,cpp}`)**:
   - Create `ImguiMapEditor/Domain/ZoneIndex.h` and `.cpp` (add to `DOMAIN_SOURCES` in `CMakeLists.txt`):
     - `struct ZoneCluster { Position centroid_pos; int32_t min_x, max_x, min_y, max_y; uint32_t tile_count; };`
     - Methods: `addTile(uint16_t, Position)`, `removeTile(uint16_t, Position)`, `addTilesBulk(uint16_t, std::span<const Position>)`, `syncTile(const Position&, std::span<const uint16_t> old_ids, std::span<const uint16_t> new_ids)`, `getPositions(uint16_t)`, `getClusters(uint16_t, bool recompute_if_dirty = true)`, `hasZone(uint16_t)`, `hasFloor(int16_t z)`, `getZoneIds()`, `removeZone(uint16_t)`, `clear()`, `rebuild(const ChunkedMap&)`, `totalTileCount()`, `zoneCount()`.
     - Port causal 8-connected DSU algorithm (`source/map/zone_index.cpp:22-188`).
   - Free empty `extra_` in `Domain/Tile.cpp:260-269, 283-288` if all `TileExtraData` fields are default.
3. **Complete `ChunkedMap` zone APIs (`P0`)**:
   - `ImguiMapEditor/Domain/ChunkedMap.{h,cpp}`:
     - Add `[[nodiscard]] bool supportsZones() const noexcept { return version_.otbm_version == 5; }` (match `IO::OtbmVersion::V5` constant).
     - Add `[[nodiscard]] uint16_t addZoneAuto(std::string name);` (rejects `!supportsZones()`, empty, or duplicate names; skips IDs in `zones_` and `zone_index_`; tracks `max_assigned_zone_id_`).
     - Add `bool renameZone(uint16_t id, std::string name);` (unique non-empty name, keeps `id`).
     - Add `[[nodiscard]] bool hasZoneName(std::string_view name) const;` and `[[nodiscard]] std::optional<uint16_t> findZoneByName(std::string_view name) const;`.
     - Update `removeZone(uint16_t id)` to accept `bool strip_tiles = true` (default strips `id` from indexed tiles via `ZoneIndex` or `forEachTileOnFloorMutable`, updates `ZoneIndex`, calls `markChanged()`).
     - Expose `ZoneIndex& getZoneIndex()` / `const ZoneIndex& getZoneIndex() const` (or keep `ZoneIndex` owned by `ChunkedMap` so `syncTile` is trivial and cleared on `clear()` / cloned on `clone()`).
     - Gate `Application/MapLoadingSidecars.cpp:193-209` on `if (is_otbm_v5)` and call `map.getZoneIndex().rebuild(map)` right after OTBM load completes.
     - Keep `ZoneIndex` synced whenever `HistoryManager::undo/redo` returns mutated positions (`EditorSession` / `MapEditingService` / `ClipboardService` / `BrushController::notifyTilesMutated` helper `syncZoneIndexForPositions(map, positions)` — note `syncTile` reads the tile's current `zone_ids` against a tracked previous list OR scans/replaces cleanly; even cleaner: add a `std::unordered_map<Position, uint16_t>`? No — just have `ZoneIndex` store `tile_to_zones` or update via `before`/`after` pairs passed from `BrushController`, `ClipboardService`, and `HistoryManager` undo/redo return callback!). Best minimal design: add `Domain::ZoneIndex::replaceTileZones(const Position& pos, std::span<const uint16_t> new_zones)` backed by a tiny `Position -> SmallVector/vector<uint16_t>` reverse map ONLY for tiles that actually have zones, so ANY caller (`HistoryManager` post-undo/redo, `BrushController`, `ClipboardService`, `MapEditingService`) syncs in O(1) without needing `old_zones`!
4. **Add `BrushType::Zone` and `ZoneBrush` (`P0`)**:
   - `ImguiMapEditor/Brushes/Core/IBrush.h:34-52`: add `Zone` to `enum class BrushType`.
   - Create `ImguiMapEditor/Brushes/Types/ZoneBrush.{h,cpp}` (add to `CMakeLists.txt`):
     - `uint16_t zone_id_ = 0;` with `setZoneId(uint16_t)`, `getZoneId() const noexcept`.
     - `canDraw(map, pos)`: `zone_id_ != 0 && map.supportsZones() && (t = map.getTile(pos)) && t->hasGround()`.
     - `draw(map, tile, ctx)`: `if (!tile || zone_id_ == 0 || !map.supportsZones() || !tile->hasGround()) return; tile->addZoneId(zone_id_); map.markChanged();`.
     - `undraw(map, tile)`: `if (!tile || zone_id_ == 0) return; tile->removeZoneId(zone_id_); map.markChanged();`.
     - `getType() == BrushType::Zone`, `isDraggable() == true`, `getLookId() == 0`, `getName()` returns `"Zone Brush"`.
   - `ImguiMapEditor/Brushes/BrushController.{h,cpp}`: own value member `ZoneBrush zoneBrush_;`, expose `activateZoneBrush()` / `getZoneBrush()`, register in `setBrushRegistry`.
   - `ImguiMapEditor/Brushes/BrushStroke.cpp:113-136`: route `BrushType::Zone` to `BrushActionFamily::GroundLike` and use `recordTileBefore` (not neighbors) for `BrushType::Zone` (same optimization as `FlagBrush`).
   - Update remaining `switch (brush->getType())` sites: `UI/Helpers/PaletteGridModel.cpp`, `UI/Helpers/BrushTooltipCollector.cpp`, `UI/Utils/BrushPreviewResolver.cpp`.
5. **Clipboard & move parity (`P0`/`P1`)**:
   - `ImguiMapEditor/Services/ClipboardService.cpp`:
     - `copy()` (`170-174`): copy `zone_ids` when `group.has_ground && src_tile->hasGround()`.
     - `cut()` (`273-276`): call `tile->clearZoneIds()` when ground is removed.
     - `commitTiles()` (`391-404`): in `replace_mode`, call `target_tile->clearZoneIds()`; when copying ground onto an OTBM 5 map (`map->supportsZones()`), copy `ct.tile->getZoneIds()`; skip/warn when pasting into non-V5 maps. Call `zoneIndex.replaceTileZones` for affected positions.
   - `ImguiMapEditor/Services/Map/MapEditingService.cpp:252-277`: transfer `zone_ids` with ground (only if `map->supportsZones()`), clear from `from_tile`, sync `ZoneIndex`.
   - Coordinate with `eraser-brush.md` for `EraserBrush::draw`.
6. **Cursor preview (`P1`)**:
   - `ImguiMapEditor/Services/Preview/BrushPreviewFactory.cpp`: handle `const Brushes::ZoneBrush*` -> `std::make_unique<ZoneBrushPreviewProvider>(Utils::getZonePreviewArgb(zoneBrush->getZoneId(), 0x80), settings)` (returning `nullptr` if `zoneId == 0`).
   - Ensure `ZoneBrush::setZoneId` (or `BrushController::setZoneId(uint16_t)`) calls `previewService_->invalidate()` / rebuilds provider so switching zones updates preview color immediately.
7. **ViewSettings, `ZoneOverlay`, and cluster tooltips (`P1`/`P2`)**:
   - `ImguiMapEditor/Services/ViewSettings.{h,cpp}`: add `bool show_zones = true;` (persisted under `"view.show_zones"`).
   - `ImguiMapEditor/Presentation/MenuBarActions.cpp`: bind `"SHOW_ZONES"` (enabled only when active session's map `supportsZones()`) and `"ALWAYS_SHOW_ZONES"` (matching `MenuBarTomlTests.cpp:84, 115`).
   - Create `ImguiMapEditor/Presentation/Overlays/ZoneOverlay.{h,cpp}` (add to `CMakeLists.txt`, own in `OverlayManager`):
     - Gate on `map.supportsZones() && view_settings.show_zones && zoom >= 0.1f && map.getZoneIndex().hasFloor(floor_z)`.
     - Use pre-allocated row buffers (`zone_row_prev_`, `zone_row_curr_`, `zone_row_next_`) with `{uint16_t primary, secondary}`.
     - Primary = `active_zone` if present on tile else `ids.front()`; secondary = next ID if `ids.size() > 1`.
     - Draw single full quad or top/bottom half quads (`active` alpha `0.45f`, inactive `0.25f`) using `Utils::getZoneColor(id)`.
     - When `view_settings.show_zone_borders`, draw 2px border edges where neighbor `primary != cell.primary`.
     - Emit optional centroid label/tooltip bubbles (matching `map_overlay_collector.cpp:334-366`) skipping cluster recompute during drag.
   - Invoke from `UI/Map/MapPanel.cpp:305-320`, passing active `zoneBrush_->getZoneId()` when `ZoneBrush` is selected.
8. **`ZonePaletteWindow` (`P1`)**:
   - Create `ImguiMapEditor/UI/Windows/ZonePaletteWindow.{h,cpp}` (add to `CMakeLists.txt`, integrate into `PaletteWindowManager` and replace `MenuBar.cpp:333-334` stub):
     - Show/enable only when active session's map `supportsZones()`; deselect `ZoneBrush` if switching to a non-V5 tab.
     - Compact header toolbar with filter input, sort toggle (Name/ID asc/desc), and square icon-only Expand All / Collapse All buttons with tooltips.
     - Scrollable list with expandable parent rows (`#id`, colored swatch, name, area count, total tile count) and child area rows (`Area #N`, `[x, y, z]`, tile count); click selects zone + activates `ZoneBrush`; double-click centers camera on largest cluster (parent) or clicked cluster centroid (child).
     - Right-click context menu: `Go to Zone`, `Rename Zone...`, `Remove Zone`, `Add Zone...`.
     - Bottom bar with `Add`, `Rename`, `Remove` buttons; Pattern A modal dialogs (`[Create] [Cancel]`, `[Rename] [Cancel]`, `[Remove] [Cancel]`, identical sibling widths/heights).
     - **Undo-safe Remove**: wrap clearing all tiles in `ZoneIndex::getPositions(id)` in `HistoryManager::beginOperation("Remove Zone", ActionType::Delete)` (and restore zone metadata on undo or confirm metadata removal clearly without wiping unrelated undo stack).
     - Keep all strings ASCII-safe (`-`, `|`, `...`) and use `Typography::ScopedFont`.
9. **Follow-up parity (`P2`)**:
   - `UI/Dialogs/Import/ImportMapDialog.cpp`: remap imported OTBM 5 zone IDs by name into target map (mirroring `editor_persistence.cpp:564-574, 666-679`).
   - `UI/Panels/MapPropertiesPanel.cpp`: prompt confirmation when changing OTBM version from `5` to `< 5` on a map with zones (mirroring `map_version_changer.cpp:42-52`).

### 5. Data / XML Updates

- No changes required to `data/*/brushes/brushes.xml` or `data/*/palettes.xml` (`ZoneBrush` is hardcoded in C++).
- No changes to `ZonesXmlReader` or `ZonesXmlWriter` formats (`<zones><zone name="..." zoneid="..."/></zones>`).
- Optional future task (out of scope): evaluate importing/supporting `data/1525-CrystalServer/` if OTBM 5 editing templates are needed alongside `TME_TESTY_DIR`.

### 6. Verification & Test Plan

- **Architecture check**:
  - `python tools/check_arch.py`
- **Targeted builds & CTest runs**:
  - `.\tools\build.ps1 ZoneBrushTests -Test` (new standalone headless test target registered via `add_tme_test(ZoneBrushTests Tests/ZoneBrushTests.cpp LABELS brush core)` in `CMakeLists.txt`)
  - `.\tools\build.ps1 OtbmV5GzipTests -Test`
  - `.\tools\build.ps1 OtbmTilePlacementTests -Test`
  - `.\tools\build.ps1 Gate2RegressionTests -Test`
  - `.\tools\build.ps1 SelectionEditRoundTripTests -Test`
  - `.\tools\build.ps1 MenuBarTomlTests -Test`
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `ctest --test-dir build-ninja -LE gl --output-on-failure`
- **Concrete `require(...)` cases in `Tests/ZoneBrushTests.cpp` & existing suites**:
  - `supportsZones()` is `true` for V5 and `false` for V1-V4.
  - `addZoneAuto()` rejects empty/duplicate names, skips both `zones_` and orphan `zone_index_` IDs; `renameZone()` keeps ID stable and rejects colliding names.
  - `ZoneBrush::canDraw()` returns `false` on non-V5 maps, when `zone_id == 0`, on void positions, and on groundless tiles; `draw()` adds `zone_id` on grounded V5 tile; `undraw()` removes `zone_id` without altering other zone IDs on the same tile.
  - `ZoneIndex`: `addTilesBulk` deduplicates/sorts; `hasFloor(z)` updates accurately across add/remove; 8-connected DSU splits diagonal-vs-separate islands correctly and computes deterministic centroids; `replaceTileZones` stays exact across `HistoryManager` undo/redo.
  - `removeZone(id)` strips `id` from all indexed tiles and clears `ZoneIndex` entries.
  - `BrushPreviewFactory::createProvider` returns colored `ZoneBrushPreviewProvider` for active `zone_id > 0` and `nullptr` when `zone_id == 0`.
  - `ClipboardService` copy/cut/paste preserves `zone_ids` on V5, resets destination zones on `replace_mode`, and strips `zone_ids` when pasting into V4.
  - `MapEditingService::moveItems` moves `zone_ids` with ground on V5.
  - `MenuBarTomlTests`: `"SHOW_ZONES"` and `"ALWAYS_SHOW_ZONES"` bind cleanly.

### 7. Definition of Done

- [ ] `BrushType::Zone` and `Brushes::ZoneBrush` exist, are registered in `BrushController`, and handle every `switch (BrushType)` cleanly.
- [ ] `Domain::ZoneIndex` provides O(1) lookups, `hasFloor(z)` culling, and 8-connected DSU clusters, synced on load, strokes, clipboard, move, and undo/redo.
- [ ] `ChunkedMap` supports `supportsZones()`, `addZoneAuto()`, `renameZone()`, and tile-stripping `removeZone()`.
- [ ] `ZonePaletteWindow` replaces `MenuBar.cpp:333-334` stub, obeys `AGENTS.md` typography/Pattern A rules, gates on V5, and keeps removal undo-safe.
- [ ] `ZoneOverlay` renders per-zone translucent fills, active-zone emphasis, 2-zone split, 2px borders, and cluster tooltips with zero per-frame allocations and no `<imgui.h>` in `Rendering/`.
- [ ] `BrushPreviewFactory` renders zone-colored preview for `ZoneBrush` (strictly better than Redux white fallback).
- [ ] `ClipboardService` and `MapEditingService` preserve/strip/clear `zone_ids` correctly across V5 and `< V5`.
- [ ] `python tools/check_arch.py` passes (all files `<= 500` lines, explicit `CMakeLists.txt` entries).
- [ ] `ZoneBrushTests`, `OtbmV5GzipTests`, `OtbmTilePlacementTests`, `Gate2RegressionTests`, `SelectionEditRoundTripTests`, `MenuBarTomlTests`, and `BrushSmoke` pass.
