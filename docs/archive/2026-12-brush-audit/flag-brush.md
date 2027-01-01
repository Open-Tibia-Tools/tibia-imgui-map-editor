# FlagBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict
**Verdict: Partial**

- Core painting of the four tile flags (`ProtectionZone` `0x01`, `NoPvp` `0x04`, `NoLogout` `0x08`, `PvpZone` `0x10`) works end-to-end with undo/redo, OTBM serialization, SEC import, brush-ID ownership tracking, pick-mode reselection, ribbon buttons, and Tool Options icons.
- Major behavioral/visual gaps remain: `FlagBrush` lacks `canDraw()` ground validation (creates void tiles with flags), ImGui has no dedicated flag overlay wash/borders/diagonal multi-flag split/cluster badges (only ground RGB tinting via `ColorFilter`), `ClipboardService` copy/cut/paste and `MapEditingService::moveItems` drop flags, `CreatureBrush` lacks the monster-vs-NPC PZ guard, and `BrowseTileWindow` displays flags read-only.
- Neither RME Redux nor ImGui defines `World` or `NoRefill` tile flags, nor XML-defined flag brushes; both implement the same 6 OTBM map-flag bits (`0x01`, `0x02`, `0x04`, `0x08`, `0x10`, `0x20`) and expose brushes for the 4 playable flags only.

### 2. How It Works in RME Redux

- **Flag bit definitions** (`source/map/tile.h:38-45`): `TILESTATE_NONE = 0x0000`, `TILESTATE_PROTECTIONZONE = 0x0001`, `TILESTATE_DEPRECATED = 0x0002`, `TILESTATE_NOPVP = 0x0004`, `TILESTATE_NOLOGOUT = 0x0008`, `TILESTATE_PVPZONE = 0x0010`, `TILESTATE_REFRESH = 0x0020`. Unknown OTBM bits are tracked separately via `Tile::recordUnknownMapFlags` (`source/map/tile.h:324-329`) and preserved across `setMapFlags` (`source/map/tile.h:400-403`). No `World`/`NoRefill` flags exist.
- **Brush registration & lifecycle**: `Brushes::init()` registers 4 managed `FlagBrush` instances on `g_brush_manager` (`source/brushes/brush.cpp:102-105`, `source/brushes/managers/brush_manager.h:149-152`): `pz_brush` (`0x01`), `rook_brush` (`0x04`), `nolog_brush` (`0x08`), `pvp_brush` (`0x10`). `DEPRECATED` and `REFRESH` have no brush.
- **Core brush logic** (`source/brushes/flag/flag_brush.h:10-29`, `source/brushes/flag/flag_brush.cpp:16-62`):
  - `getName()` returns `"PZ brush (0x01)"`, `"No combat zone brush (0x04)"`, `"No logout zone brush (0x08)"`, `"PVP Zone brush (0x10)"`.
  - `getLookID()` maps flags to `EDITOR_SPRITE_PZ_TOOL`, `EDITOR_SPRITE_NOPVP_TOOL`, `EDITOR_SPRITE_NOLOG_TOOL`, `EDITOR_SPRITE_PVPZ_TOOL` (`source/game/sprites.h:48-51`).
  - `canDrag()` returns `true` (`flag_brush.h:20-22`).
  - `canDraw(map, pos)` returns `tile && tile->hasGround()` (`flag_brush.cpp:47-52`).
  - `draw(map, tile, param)` guards `if (tile->hasGround())` before calling `tile->addMapFlags(static_cast<uint16_t>(flag))` (`flag_brush.cpp:58-62`).
  - `undraw(map, tile)` calls `tile->unsetMapFlags(static_cast<uint16_t>(flag))` with no ground check (`flag_brush.cpp:54-56`).
  - Dispatch quirk in `DrawOperations::draw` (`source/editor/operations/draw_operations.cpp:604-624`): `FlagBrush` falls into the generic `else` branch, which does **not** check `canDraw()` before allocating a `new_tile` via `editor.map.allocator(location)` when `dodraw == true` (so empty tiles can enter the action even though `FlagBrush::draw()` skips adding the flag).
- **Interactions with other systems**:
  - **Creatures**: `MonsterBrush::canDraw` returns `!tile->isPZ()` (`source/brushes/creature/monster_brush.cpp:20-29`); `NpcBrush::canDraw` permits PZ (`source/brushes/creature/npc_brush.cpp:20-29`).
  - **Houses**: `HouseBrush::draw` sets PZ true (`source/brushes/house/house_brush.cpp:68`); `HouseBrush::undraw` clears PZ only `if (tile->isHouseTile())` (`source/brushes/house/house_brush.cpp:50-52`).
  - **Eraser**: `EraserBrush::draw`/`undraw` (`source/brushes/eraser/eraser_brush.cpp:48-75`) leave `mapflags` untouched.
  - **Clipboard / Selection**: `CopyOperations::copy` and `cut` copy/clear `mapflags` whenever `tile->ground && tile->ground->isSelected()` (`source/editor/operations/copy_operations.cpp:41-45, 98-105`).
  - **Tile Properties UI**: `MapFlagsPanel` (`source/ui/tile_properties/map_flags_panel.cpp:15-104`) provides editable checkboxes for PZ, No PvP, No Logout, and PvP Zone, each wrapped in an `ACTION_CHANGE_PROPERTIES` undo action. `browse_tile_window.cpp:182-184` displays No PvP / No logout / PvP zone as text.
  - **Cleanup**: `MapConverter::cleanInvalidZones` (`source/map/map_converter.cpp:201-228`) clears unknown map-flag bits and opaque OTBM fragments across the map.
- **Rendering & Preview**:
  - **World overlay**: `ZoneOverlayDrawer::drawFloor` (`source/rendering/drawers/overlays/zone_overlay_drawer.cpp:117-297`) encodes the 4 flags into a 1-byte/tile mask (`row_prev_`, `row_curr_`, `row_next_`), skips when `options.ingame || !options.show_special_tiles || view.zoom > kZoomLODCutoff` (`10.0f`), emits `ZONE_FLAG_PZ`/`NOPVP`/`NOLOGOUT`/`PVPZONE` quads with per-flag alpha vs multiplicative blend modes (`zone_overlay_drawer.cpp:247-261`), and emits a dedicated border pass (`ZONE_FLAG_BORDER_PASS`) for 2px black + 1px inner white outer connected borders (`source/rendering/shaders/zone_shader.h:278-333`).
  - **Multi-flag partitioning**: `evaluateSpecialZones` (`source/rendering/shaders/zone_shader.h:182-235`) splits 2 active flags into diagonal halves, 3 into 3 triangles, and 4 into a symmetrical X.
  - **Cluster badges**: `ZoneClusterFinder::findClusters` (`source/rendering/indicators/zone_cluster_finder.cpp:28-301`) finds 4-connected components per flag and computes a multi-source BFS Pole of Inaccessibility; `ZoneOverlayDrawer::drawFloorBadges` (`zone_overlay_drawer.cpp:889-923`) renders rounded text badges (`"Protection Zone"`, `"Non-PvP"`, `"No Logout"`, `"PvP"`) above items/walls, offsetting colliding badges horizontally (2) or in a 2x2 grid (3-4).
  - **Minimap / colors-only mode**: `TileColorCalculator::Calculate` (`source/rendering/drawers/tiles/tile_color_calculator.cpp:8-25`) applies flag tinting under `options.show_only_colors`.
  - **Brush cursor preview**: `BrushOverlayDrawer` (`source/rendering/drawers/overlays/brush_overlay_drawer.cpp:47-58, 147-148, 288-319, 411-427, 588-601`) renders exact per-flag shader washes and outer perimeter borders across hover, square drag, and circle drag (honoring `CURSOR_ALT_BLEND_MODE`).
  - **Paste / secondary preview**: `PreviewDrawer::draw` (`source/rendering/drawers/overlays/preview_drawer.cpp:58-76, 105-120`) renders flag overlays on previewed tiles.
  - **Palette/tooltip icons**: `TechnicalItemRegistry` maps `FlagBrush` flags to `TileIndicatorType::ZonePZ/ZoneNoPvP/ZoneNoLogout/ZonePvP` (`source/rendering/indicators/technical_item_registry.cpp:168-182`).

### 3. How It Works in Tibia ImGui

- **Flag bit definitions**: `Domain::TileFlag : uint16_t` (`ImguiMapEditor/Domain/Tile.h:20-52`) matches OTBM bits verbatim (`None=0`, `ProtectionZone=1<<0`, `Deprecated=1<<1`, `NoPvp=1<<2`, `NoLogout=1<<3`, `PvpZone=1<<4`, `Refresh=1<<5`). Unknown bits are preserved via `Tile::orMapFlags` / `orUnknownMapFlags` into `TileExtraData::opaque_data` (`ImguiMapEditor/Domain/TileOps.cpp:13-20, 40-86`) and written back in `IO/Otbm/OtbmWriter.cpp:102-119`. SEC maps parse `refresh`, `nologout`, and `protectionzone` (`ImguiMapEditor/IO/Sec/SecTileParser.cpp:113-123`).
- **Ownership & brush metadata**: `TileExtraData` stores per-flag `Brushes::BrushId` fields for all 5 editable/trackable flags (`ProtectionZone`, `NoPvp`, `NoLogout`, `PvpZone`, `Refresh`) (`Domain/Tile.h:68-72`, `Domain/Tile.cpp:66-113`), cloned in `TileOps.cpp:114-118`, compared in `TileOps.cpp:145-153`, serialized in `Domain/History/TileSnapshot.cpp:211-215, 319-323`, and resolved in `Brushes/BrushRegistry.cpp:376-379`.
- **Core brush class**: `Brushes::FlagBrush` (`ImguiMapEditor/Brushes/Types/FlagBrush.h:13-36`, `FlagBrush.cpp:8-38`):
  - `getType()` returns `BrushType::Flag`; `getLookId()` returns `0`; `isDraggable()` inherits `true`.
  - **No `canDraw()` override** (`IBrush::canDraw` returns `true`, `Brushes/Core/IBrush.h:188-191`).
  - `draw(map, tile, ctx)` calls `tile->addFlag(flag_)`, `tile->setZoneBrushId(flag_, ctx.ownerBrushId)`, `map.markChanged()` — **without checking `tile->hasGround()`** (`FlagBrush.cpp:11-24`).
  - `undraw(map, tile)` calls `tile->removeFlag(flag_)`, `tile->setZoneBrushId(flag_, InvalidBrushId)`, `map.markChanged()` (`FlagBrush.cpp:26-38`).
- **Controller & stroke wiring**:
  - `BrushController` owns 4 value members (`pzBrush_`, `noPvpBrush_`, `noLogoutBrush_`, `pvpZoneBrush_`, `Brushes/BrushController.h:370-373`) registered in `BrushController::setBrushRegistry` (`Brushes/BrushController.cpp:50-53`).
  - `BrushActionFamily::GroundLike` (`Brushes/BrushStroke.cpp:116`) routes strokes through `continueGroundLikeStroke` (`Brushes/BrushStrokeModes.cpp:76-102`), honoring brush size/shape via `getBrushPositionsForCenter`.
  - Because `applyPlannedIntentWithHistory` returns `Unsupported`, `paintRecordedPosition`/`paintRecordedPositions` (`BrushStroke.cpp:238-242, 278-285`) call `historyManager_->recordTileAndNeighborsBefore` (recording 8 unnecessary neighbors per tile) and then `paintTileDirect` (`BrushStroke.cpp:60-76`), which calls `map_->getOrCreateTile(pos)` and creates empty flag-only tiles on void space.
  - Pick modes: `BrushPickMode::ProtectionZone/NoPvp/NoLogout/PvpZone` resolve via `BrushResolutionDispatch.cpp:117-149` (stored `zoneBrushId` with fallback to `selectFlagBrush`), and `Smart` mode checks flags at lines `278-287`.
- **UI surfaces**:
  - Ribbon: `UI/Ribbon/Panels/BrushesPanel.cpp:27-38, 124-165` renders Icon+Text toggles (`PZ`, `NoPvP`, `NoLog`, `PvP`).
  - Tool Options: `UI/Panels/BrushSettingsPanel.cpp:121-124` shows PNG icons (`IconTextureCache.cpp:99-102`: `protection_zone`, `no_pvp`, `no_logout`, `pvp_zone`).
  - View toggle: `Services/ViewSettings.h:37` (`show_special_tiles = true`), bound in `MenuBarActions.cpp:309`, `HotkeyController.cpp:341` (`E`), `ViewPanel.cpp:160-164`, and hashed into `ChunkRenderingStrategy::computeViewKey` (`Rendering/Tile/ChunkRenderingStrategy.cpp:166`).
  - Tooltips: `UI/Helpers/BrushTooltipCollector.cpp:62-72` + `UI/Widgets/PaletteTooltipPainter.cpp:55-58` render colored header badges (PZ blue, NoPvP green, NoLogout orange, PvP red). `PaletteGridModel.cpp:74, 114-115` labels `BrushType::Flag` as `"Zone Flag"`.
  - Browse Tile: `UI/Windows/BrowseTile/BrowseTileWindow.cpp:363-413` renders 4 flag icon buttons, but **ignores button return values** (read-only indicators).
  - Context menu: `UI/Map/MapContextMenuHelpers.h:187-190, 225-228` explicitly returns `false` from `shouldOfferBrushOption` for all 4 flag pick modes.
- **Rendering & Preview**:
  - **No overlay wash/border/badge pass**: ImGui renders flags exclusively via `ColorFilter::calculateGroundColor` (`ImguiMapEditor/Rendering/ColorFilter.h:37-78`), called from `Rendering/Map/TileRenderer.cpp:64` and `Rendering/Map/TileRendererDiagonal.cpp:132` (both hardcode `current_house_id = 0`). PZ is skipped on house tiles when `show_houses` is on (`ColorFilter.h:49-59`). Ground colors differ from `PaletteTooltipPainter` badges (PZ green-ish, PvP orange-ish, NoLogout red-ish, NoPvP magenta-ish).
  - **Preview**: `BrushPreviewFactory.cpp:32, 135-140` creates `ZoneBrushPreviewProvider(kFlagBrushColor, settings)` using a single hardcoded yellow (`0x80FFFF00`) for all 4 flags. `PreviewOverlay.cpp:224-241` draws per-tile filled rects and per-tile 1px outlines (not outer connected perimeter borders).
- **Other brush interactions**:
  - `HouseBrush::draw` adds `ProtectionZone`; `HouseBrush::undraw` unconditionally removes `ProtectionZone` even if `!tile->isHouseTile()` (`Brushes/Types/HouseBrush.cpp:25, 39`).
  - `EraserBrush::draw` unconditionally calls `tile->setFlags(TileFlag::None)` and clears all 5 `zoneBrushId` slots regardless of erase toggles (`Brushes/Types/EraserBrush.cpp:77-82`).
  - `CreatureBrush::draw` has no `canDraw()` override and permits placing monsters in PZ (`Brushes/Types/CreatureBrush.cpp:16-74`).
  - `ClipboardService::copy/cut/commitTiles` (`Services/ClipboardService.cpp:150-221, 265-309, 391-448`) never copies, clears, or pastes `TileFlag`s; `replace_mode` leaves stale flags on destination tiles.
  - `MapEditingService::moveItems` (`Services/Map/MapEditingService.cpp:252-277`) moves ground without transferring flags.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| 4 playable flag brushes (`PZ`, `NoPvP`, `NoLogout`, `PvPZone`) | `brush.cpp:102-105` | `BrushController.h:370-373` | Full | — |
| OTBM bits `Deprecated` (`0x02`) & `Refresh` (`0x20`) preserved; unknown bits kept | `tile.h:41,45,324-329`, `tile_serialization_otbm.cpp:18-24` | `Tile.h:23,27`, `TileOps.cpp:13-20,40-86`, `OtbmWriter.cpp:102-119` | Full | — |
| `World` / `NoRefill` flags | Absent | Absent | N/A | — |
| `canDraw()` requires `tile && tile->hasGround()` | `flag_brush.cpp:47-52` (draw guards ground; `draw_operations.cpp:604` still allocates tile) | Missing; creates void tiles with flags (`FlagBrush.cpp:11-24`, `BrushStroke.cpp:66-75`) | Missing | P0 |
| `undraw()` clears flag without requiring ground | `flag_brush.cpp:54-56` | `FlagBrush.cpp:26-38` | Full | — |
| Draggable + brush size/shape support | `flag_brush.h:20-22`, `drawing_controller.cpp` | `BrushStroke.cpp:116`, `BrushStrokeModes.cpp:76-102` | Full | — |
| Clipboard copy / cut / paste preserves & resets flags | `copy_operations.cpp:41-45,98-105` | Dropped in `ClipboardService.cpp:150-221,273-276,391-448` | Missing | P0 |
| Moving ground transfers flags | Selection move preserves tile flags | `MapEditingService.cpp:252-277` drops flags | Missing | P0 |
| Per-flag brush ownership ID tracking + pick-mode reselection | Not tracked | `Tile.h:68-72`, `BrushRegistry.cpp:376-379`, `BrushResolutionDispatch.cpp:117-149` | Better in ImGui | Intentional Divergence — ImGui Better |
| Undo/redo history | `ActionQueue` tile snapshots | `HistoryManager` LZ4 snapshots (records unnecessary 8 neighbors at `BrushStroke.cpp:239,280`) | High | P2 |
| Dedicated overlay wash + 2px/1px outer connected borders | `zone_overlay_drawer.cpp:117-297`, `zone_shader.h:278-333` | Ground RGB tint only (`ColorFilter.h:37-78`); no borders | Missing | P1 |
| Multi-flag diagonal triangle split (2/3/4 overlapping flags) | `zone_shader.h:182-235` | Multiplicative RGB blend only (`ColorFilter.h:56-75`) | Missing | P1 |
| Cluster badges at Pole of Inaccessibility | `zone_cluster_finder.cpp:28-301`, `zone_overlay_drawer.cpp:889-923` | Absent | Missing | P1 |
| Per-flag alpha/multiplicative blend mode settings | `zone_overlay_drawer.cpp:247-251` | Absent | Missing | P2 |
| Per-flag cursor preview colors & outer perimeter border | `brush_overlay_drawer.cpp:47-58,288-319,411-427,588-601` | Single yellow `0x80FFFF00`, per-tile rects (`BrushPreviewFactory.cpp:32,135-140`, `PreviewOverlay.cpp:224-241`) | Partial | P1 |
| Paste / secondary preview shows flag overlays | `preview_drawer.cpp:58-76` | Absent in `PreviewOverlay.cpp` | Missing | P1 |
| `MonsterBrush` blocked in PZ; `NpcBrush` allowed in PZ | `monster_brush.cpp:20-29`, `npc_brush.cpp:20-29` | `CreatureBrush.cpp:16-74` allows all creatures in PZ | Missing | P1 |
| `HouseBrush::undraw` clears PZ only on house tiles | `house_brush.cpp:50-52` | Unconditionally clears PZ (`HouseBrush.cpp:39`) | Bug | P1 |
| `EraserBrush` preserves tile flags (or gates behind toggle) | Preserves (`eraser_brush.cpp:48-75`) | Unconditionally clears all flags (`EraserBrush.cpp:77-82`) | Bug / Divergence | P1 |
| Editable flag checkboxes in Tile Properties / Browse Tile | `map_flags_panel.cpp:15-104` | Read-only buttons (`BrowseTileWindow.cpp:363-413`) | Partial | P1 |
| Context menu pick options for tile flags | Not offered | Explicitly suppressed (`MapContextMenuHelpers.h:187-190,225-228`) | Parity | P2 |
| `show_special_tiles` toggle invalidates render cache & hotkeys | `drawing_options.cpp:192,287` | `ViewSettings.h:37`, `ChunkRenderingStrategy.cpp:166`, `HotkeyController.cpp:341` | Full | — |
| Consistent flag color palette across overlay & tooltips | Unified `uPzWash`/`uNpWash`/`uNlWash`/`uPvpWash` | `ColorFilter.h` (green/magenta/red/orange) vs `PaletteTooltipPainter.cpp:55-58` (blue/green/orange/red) | Bug | P2 |
| `cleanInvalidZones` tool for unknown flag bits | `map_converter.cpp:201-228` | Missing in `MapCleanupService.cpp` | Missing | P2 |
| `current_house_id` forwarded to `ColorFilter` | `map_drawer.cpp:68-71` | Hardcoded `0` in `TileRenderer.cpp:64` & `TileRendererDiagonal.cpp:132` | Bug | P2 |
| SEC map flag import (`refresh`, `nologout`, `protectionzone`) | N/A | `SecTileParser.cpp:113-123` | Better in ImGui | Intentional Divergence — ImGui Better |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Strongly typed flags & compact storage**: `enum class TileFlag : uint16_t` with `TileExtraData` lazy allocation (`Domain/Tile.h:20-85`) avoids raw bitmask integers and keeps empty tiles small.
- **Per-flag `BrushId` ownership tracking**: `TileExtraData` tracks which brush painted each flag (incl. `Refresh`), persisted across `clone()`, `hasSameState()`, and `TileSnapshot` LZ4 history (`Domain/Tile.cpp:66-113`, `TileSnapshot.cpp:211-215, 319-323`).
- **Explicit DI, no globals/singletons**: `BrushController` owns the 4 `FlagBrush` instances by value (`BrushController.h:370-373`); `ZoneBrushPreviewProvider` takes explicit `const BrushSettingsService*`.
- **Safe unknown-flag round-trip**: `Tile::orMapFlags` / `orUnknownMapFlags` + `OtbmWriter` (`TileOps.cpp:40-86`, `OtbmWriter.cpp:102-119`) preserve unknown bits without leaking editor bits `8+` into OTBM files.
- **SEC format support**: `SecTileParser::parseTileFlag` (`IO/Sec/SecTileParser.cpp:113-123`) imports `refresh`, `nologout`, and `protectionzone`.
- **Rich tooltip badges**: `BrushTooltipCollector.cpp:62-72` + `PaletteTooltipPainter.cpp:55-58` give distinct semantic colors and labels for each flag brush.
- **Cached chunk invalidation**: `ChunkRenderingStrategy::computeViewKey` (`ChunkRenderingStrategy.cpp:166`) already includes `show_special_tiles`.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **P0 — `FlagBrush` lacks `canDraw()` ground check & allocates void tiles**: `Brushes/Types/FlagBrush.h:13-36`, `FlagBrush.cpp:11-24`, `BrushStroke.cpp:66-75`. Painting flags over void space creates empty tiles carrying flags (unlike Redux `flag_brush.cpp:47-52,58-62`).
- **P0 — `ClipboardService` copy/cut/paste drops `TileFlag`s and leaks stale flags in `replace_mode`**: `Services/ClipboardService.cpp:150-221, 273-276, 391-448`. Copying/cutting a grounded tile discards PZ/NoPvP/NoLogout/PvPZone, and replace-pasting leaves the destination tile's old flags intact.
- **P0 — `MapEditingService::moveItems` does not transfer `TileFlag`s with ground**: `Services/Map/MapEditingService.cpp:252-277`. Moving a ground tile strands its flags at the old position.
- **P1 — No dedicated flag overlay wash, outer connected borders, diagonal multi-flag split, or cluster badges**: `Rendering/ColorFilter.h:37-78` only tints ground RGB (and suppresses PZ on house tiles when `show_houses` is enabled). Missing Redux's `ZoneOverlayDrawer` + `ZoneClusterFinder` visual clarity (`zone_overlay_drawer.cpp:117-297, 889-923`, `zone_cluster_finder.cpp:28-301`, `zone_shader.h:34-333`).
- **P1 — Preview uses one yellow color and per-tile borders**: `Services/Preview/BrushPreviewFactory.cpp:32, 135-140` + `Presentation/Overlays/PreviewOverlay.cpp:224-241` lack per-flag colors and outer connected perimeter borders (Redux `brush_overlay_drawer.cpp:47-58, 288-319, 411-427, 588-601`).
- **P1 — Paste preview omits tile flag overlays**: `Presentation/Overlays/PreviewOverlay.cpp:224-241` only draws `tile.zone_color`, not flags from pasted `PreviewTileData` (Redux `preview_drawer.cpp:58-76`).
- **P1 — `CreatureBrush` lacks PZ restriction for monsters**: `Brushes/Types/CreatureBrush.cpp:16-74` allows placing any creature inside PZ (Redux `monster_brush.cpp:20-29` forbids monsters in PZ while `npc_brush.cpp:20-29` allows NPCs). Cross-plan with `creature-brush.md`.
- **P1 — `HouseBrush::undraw` clears PZ even on non-house tiles**: `Brushes/Types/HouseBrush.cpp:39` omits Redux's `if (tile->isHouseTile())` guard (`house_brush.cpp:50-52`). Cross-plan with `house-brush.md`.
- **P1 — `EraserBrush::draw` unconditionally wipes all tile flags**: `Brushes/Types/EraserBrush.cpp:77-82` ignores erase toggles and clears flags even when Redux `EraserBrush` (`eraser_brush.cpp:48-75`) leaves them alone. Cross-plan with `eraser-brush.md`.
- **P1 — `BrowseTileWindow` flag buttons are read-only**: `UI/Windows/BrowseTile/BrowseTileWindow.cpp:363-413` ignores clicks; Redux `MapFlagsPanel` (`map_flags_panel.cpp:68-104`) toggles flags with undo.
- **P2 — Color mismatch between `ColorFilter.h` and `PaletteTooltipPainter.cpp`**: `ColorFilter.h:56-75` tints PZ green / NoPvP magenta / NoLogout red / PvP orange, while `PaletteTooltipPainter.cpp:55-58` uses PZ blue / NoPvP green / NoLogout orange / PvP red.
- **P2 — `current_house_id` hardcoded to `0` in `ColorFilter` callers**: `Rendering/Map/TileRenderer.cpp:64` and `Rendering/Map/TileRendererDiagonal.cpp:132`.
- **P2 — `BrushStroke` records 8 neighbors unnecessarily for `FlagBrush`**: `Brushes/BrushStroke.cpp:239, 280` and `BrushStrokeModes.cpp:58` call `recordTileAndNeighborsBefore` even though `FlagBrush` only mutates the target tile.
- **P2 — Missing `cleanInvalidZones` cleanup action**: `Services/Map/MapCleanupService.cpp` has no helper to strip `unknownMapFlags` / `opaque_data` (Redux `map_converter.cpp:201-228`).
- **P2 — Per-flag blend mode (alpha vs multiplicative) & `show_zone_borders` view settings**: absent from `Services/ViewSettings.h`.
- **P2 — `MapContextMenuHelpers.h:187-190, 225-228` suppresses flag pick modes & `show_only_colors` tint parity**: minor UX polish (`TileColorCalculator::Calculate` differs slightly on PZ/NoPvP channels).
- **Intentional Divergence — ImGui Better**: `TileExtraData` per-flag `BrushId` ownership, `enum class TileFlag`, SEC import, and explicit DI without `g_brush_manager` or raw owning pointers must be kept.

### 7. Related data/ & XML Findings

- **No XML definitions for `FlagBrush` in either repo**: scanned `data/**/*.xml` in both `e:\Github\tibia-imgui-map-editor\data` and `e:\Github\remeres-map-editor-redux\data` — zero matches for `type="flag"`, `protectionzone`, `pvpzone`, `nologout`, or `nopvp`. All 4 flag brushes are hardcoded in C++.
- `data/760/tilesets/raw/Signs and Flags.xml` and `data/800/tilesets/raw/Signs and Flags.xml` contain decorative flag/sign items only (unrelated to `FlagBrush`).
- `ImguiMapEditor/assets` / `IconTextureCache.cpp:99-102` supply `protection_zone.png`, `no_pvp.png`, `no_logout.png`, `pvp_zone.png`, matching Redux's `source/assets/png/*.png` concept without needing `EDITOR_SPRITE_*_TOOL` numeric IDs.

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**:
  - Enforce ground-tile validation in `FlagBrush::canDraw()` and `FlagBrush::draw()` without allocating empty tiles.
  - Preserve/reset `TileFlag`s and `zoneBrushId`s across `ClipboardService` (copy/cut/paste, incl. `replace_mode`) and `MapEditingService::moveItems`.
  - Add a dedicated `TileFlagOverlay` in `Presentation/Overlays/` (owned by `OverlayManager`) with unified per-flag colors, diagonal multi-flag splitting, outer connected borders, and cluster labels/badges.
  - Upgrade `ZoneBrushPreviewProvider`/`BrushPreviewFactory`/`PreviewOverlay` to per-flag colors, outer perimeter borders, and paste-preview flag rendering.
  - Make `BrowseTileWindow` flag buttons editable with `HistoryManager` undo/redo.
  - Guard `HouseBrush::undraw` PZ clearing, add `MapCleanupService::cleanInvalidZones`, and record only the target tile in `BrushStroke` for `BrushType::Flag`.
- **Non-Goals**:
  - Do not add `World`/`NoRefill` flags or XML brush entries for `FlagBrush`.
  - Do not port Redux globals (`g_brush_manager`, `g_settings`), raw owning pointers, or wxWidgets dialogs.
  - Do not remove `TileExtraData` per-flag `BrushId` ownership or `unknownMapFlags` preservation.

### 2. Cross-Plan Dependencies

- **`creature-brush.md`**: Coordinate `MonsterBrush` vs `NpcBrush` PZ check (`CreatureBrush::canDraw` checking `!isNpc && tile->hasFlag(TileFlag::ProtectionZone)`).
- **`house-brush.md`**: Coordinate `HouseBrush::undraw` guard (`if (tile->isHouseTile()) tile->removeFlag(TileFlag::ProtectionZone)` + clearing `protection_zone_brush_id` if owned by house brush).
- **`eraser-brush.md`**: Coordinate `EraserBrush::draw` flag policy — either preserve flags like Redux or gate behind an explicit `eraseFlags_` toggle (default `false` for Redux parity). Update `Tests/BrushSmokeMainPart3.h:249` accordingly.
- **`zone-brush.md`**: Share the same `Presentation/Overlays/` pipeline, `ViewSettings` border/LOD flags, and `Utils/ZoneColor.h` / `MapCleanupService::cleanInvalidZones` helpers (and coordinate `BrushPreviewFactory` / `PreviewOverlay` edits).

### 3. Architecture & Layer Compliance

- Pure flag-color constants live in `Utils/TileFlagColors.h` (no ImGui, no GL, no singletons) so `Services/Preview/`, `Presentation/Overlays/`, `Rendering/`, and `UI/` share a single palette (reconciling `ColorFilter.h` vs `PaletteTooltipPainter.cpp`).
- `TileFlagOverlay` lives in `Presentation/Overlays/` (`ImDrawList`-based, owned by `OverlayManager`, matching `WaypointOverlay` / `SpawnLabelOverlay`). Never put `<imgui.h>` in `Rendering/`.
- Pure cluster discovery (`computeFlagClusters`) stays in `Services/Overlays/` or `Utils/` (no ImGui/GL) with reusable scratch buffers to keep the render loop allocation-free.
- All new `.cpp` files must be added explicitly to `ImguiMapEditor/CMakeLists.txt` `*_SOURCES` lists and stay `<= 500` lines.
- No forbidden dependencies (`Rendering -> UI/Presentation`, `Services -> UI/Rendering`, `Domain -> outer layers`).

### 4. Ordered Implementation Steps

1. **Unify flag color palette**:
   - Create `ImguiMapEditor/Utils/TileFlagColors.h` with `struct FlagRgba { uint8_t r, g, b, a; };` and `constexpr FlagRgba getTileFlagColor(Domain::TileFlag flag)` + `constexpr uint32_t getTileFlagPreviewArgb(Domain::TileFlag flag)` matching `PaletteTooltipPainter.cpp:55-58` (PZ blue, NoPvP green, NoLogout orange, PvP red).
   - Update `UI/Widgets/PaletteTooltipPainter.cpp:55-58` to read from `TileFlagColors.h` (keep badge text `"pz"`/`"np"`/`"nl"`/`"pv"`).
2. **Fix `FlagBrush::canDraw()` and `draw()` (`P0`)**:
   - `ImguiMapEditor/Brushes/Types/FlagBrush.h`: add `[[nodiscard]] bool canDraw(const Domain::ChunkedMap &map, const Domain::Position &pos) const override;`.
   - `ImguiMapEditor/Brushes/Types/FlagBrush.cpp`:
     - `canDraw`: `const auto *tile = map.getTile(pos); return tile != nullptr && tile->hasGround();`
     - `draw`: return early if `!tile || !tile->hasGround();` before calling `tile->addFlag(flag_)` / `tile->setZoneBrushId(flag_, ctx.ownerBrushId)`.
     - `undraw`: keep ground-independent removal (matches Redux `flag_brush.cpp:54-56`).
   - `ImguiMapEditor/Brushes/BrushStroke.cpp:239, 280` and `BrushStrokeModes.cpp:58`: for `currentBrush_->getType() == BrushType::Flag`, call `historyManager_->recordTileBefore(pos, map_->getTile(pos))` instead of `recordTileAndNeighborsBefore`, and skip inserting `pos` into `paintedPositions_` when `!currentBrush_->canDraw(*map_, pos)` in `paintRecordedPositions`.
   - *(Note: update `Tests/BrushSmokeMainPart3.h:202-209` if `zonePos` has no ground — paint ground first before `activatePZBrush()`!)*
3. **Fix `ClipboardService` & `MapEditingService` flag handling (`P0`)**:
   - `ImguiMapEditor/Services/ClipboardService.cpp`:
     - `copy()` (`170-174`): when `group.has_ground && src_tile->hasGround()`, call `partial_tile->setFlags(src_tile->getFlags())` and copy all 5 `zoneBrushId` slots (and copy unknown map flag bits if present on `src_tile->getOpaqueData()`).
     - `cut()` (`273-276`): when removing ground, call `tile->setFlags(Domain::TileFlag::None)` and clear all 5 `zoneBrushId` slots.
     - `commitTiles()` (`391-404`): in `replace_mode`, clear `target_tile->setFlags(Domain::TileFlag::None)` and all 5 `zoneBrushId` slots; when copying ground (or when `!effective_merge || !target_tile->hasGround()`), apply `ct.tile->getFlags()` and `zoneBrushId`s.
   - `ImguiMapEditor/Services/Map/MapEditingService.cpp:252-277`: when moving ground from `from_tile` to `to_tile`, transfer `flags_` + `zoneBrushId`s and clear them on `from_tile`.
4. **Fix `HouseBrush::undraw` PZ guard (`P1`)**:
   - `ImguiMapEditor/Brushes/Types/HouseBrush.cpp:37-40`: check `const bool wasHouse = tile->isHouseTile();` before `tile->setHouseId(0);`, and only call `tile->removeFlag(Domain::TileFlag::ProtectionZone)` when `wasHouse` is `true`.
5. **Per-flag preview colors & outer perimeter borders (`P1`)**:
   - `ImguiMapEditor/Services/Preview/BrushPreviewFactory.cpp:135-140`: pass `Utils::getTileFlagPreviewArgb(flagBrush->getFlag())` to `ZoneBrushPreviewProvider` instead of `kFlagBrushColor`.
   - `ImguiMapEditor/Services/Preview/PreviewTypes.h`: add `Domain::TileFlag preview_flags = Domain::TileFlag::None;` (for paste preview).
   - `ImguiMapEditor/Services/Preview/PastePreviewProvider.cpp`: populate `tile.preview_flags` from copied `Domain::Tile::getFlags()`.
   - `ImguiMapEditor/Presentation/Overlays/PreviewOverlay.cpp:224-241`:
     - Draw outer connected perimeter edges only where neighbor relative tile does not share the same `zone_color` (matching `Outline` border style at lines `100-111`).
     - Render `tile.preview_flags` washes if `tile.preview_flags != TileFlag::None` and `show_special_tiles` is enabled.
6. **Add `TileFlagOverlay` + diagonal split + outer borders + cluster badges (`P1`)**:
   - Add `bool show_zone_borders = true;` to `Services/ViewSettings.h` (persisted in `ViewSettings.cpp`, optional menu toggle).
   - Create `ImguiMapEditor/Presentation/Overlays/TileFlagOverlay.{h,cpp}` (and add `.cpp` to `CMakeLists.txt`):
     - Collect visible tiles on `floor_z` with non-zero `(flags & kPlayableMask)` using `map.forEachTileInBounds` / chunk iteration when `view_settings.show_special_tiles && zoom >= 0.1f`.
     - Reuse pre-allocated row buffers (`prev/curr/next`) and vertex scratch vectors (zero per-frame allocations).
     - Draw filled quads via `ImDrawList`: 1 flag = full tile; 2 flags = 2 diagonal triangles; 3 flags = 3 triangles; 4 flags = 4-triangle X (matching Redux `zone_shader.h:182-235`).
     - When `show_zone_borders`, draw 2px dark outer + 1px inner white borders where neighbor mask == 0.
     - Run reusable 4-connected BFS + multi-source distance-transform cluster finder (matching `zone_cluster_finder.cpp:28-301`) to emit rounded ASCII-safe badges (`"Protection Zone"`, `"Non-PvP"`, `"No Logout"`, `"PvP"`) using `Typography::ScopedFont` (`Verdana`), offsetting colliding centroids (2 side-by-side, 3-4 in 2x2).
   - Own `std::unique_ptr<TileFlagOverlay>` in `Presentation/Overlays/OverlayManager.{h,cpp}` and invoke from `UI/Map/MapPanel.cpp:305-320`.
   - Disable legacy flag tinting inside `Rendering/ColorFilter.h:56-75` once `TileFlagOverlay` renders (or gate behind a fallback), and pass active `house_id` instead of `0` at `TileRenderer.cpp:64` & `TileRendererDiagonal.cpp:132`.
7. **Editable flags in `BrowseTileWindow` (`P1`)**:
   - `ImguiMapEditor/UI/Windows/BrowseTile/BrowseTileWindow.cpp:363-413`: keep uniform square icon buttons (`ImVec2(frame_h, frame_h)`), handle `if (ImGui::Button(...))` to invoke a controller/session helper that performs `history.beginOperation("Toggle Tile Flag", ActionType::Other)`, `recordTileBefore`, toggles the flag (`addFlag`/`removeFlag` + clears `zoneBrushId` on remove), `endOperation`, and calls `session_->notifyTilesMutated({current_pos_})`. Use `ImGuiHoveredFlags_AllowWhenDisabled`.
8. **Add `MapCleanupService::cleanInvalidZones` (`P2`)**:
   - Add `static CleanupResult cleanInvalidZones(Domain::ChunkedMap& map, ProgressCallback on_progress = nullptr);` to `Services/Map/MapCleanupService.{h,cpp}` clearing `opaque_data->unknownMapFlags` / `opaque_data` (mirroring Redux `map_converter.cpp:201-228`). Record undo or document as map-wide non-undoable matching `cleanInvalidItems`.

### 5. Data / XML Updates

- No changes required to `data/*/brushes/brushes.xml` or `data/*/palettes.xml`.
- `FlagBrush` remains hardcoded in C++ (`BrushController`), matching Redux.
- Ensure `IconTextureCache` continues loading `protection_zone.png`, `no_pvp.png`, `no_logout.png`, `pvp_zone.png` from assets.

### 6. Verification & Test Plan

- **Architecture & lint check**:
  - `python tools/check_arch.py`
- **Targeted builds & CTest runs**:
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 SelectionEditRoundTripTests -Test`
  - `.\tools\build.ps1 OtbmRoundTripTests -Test`
  - `.\tools\build.ps1 HistoryManagerTests -Test`
  - `.\tools\build.ps1 BrushSettingsTests -Test` (requires GL / local session; skipped under `-LE gl`)
  - `ctest --test-dir build-ninja -LE gl --output-on-failure`
- **Concrete `require(...)` cases to add**:
  - In `Tests/BrushSmokeMainPart3.h` (or new `Tests/FlagBrushTests.cpp` registered with `add_tme_test(FlagBrushTests ... LABELS brush)`):
    - `FlagBrush::canDraw()` returns `false` on empty position and on groundless tile; `applyBrush` leaves `map.getTile(voidPos) == nullptr`.
    - `FlagBrush::draw()` sets PZ/NoPvP/NoLogout/PvPZone on grounded tile; `undraw()` clears flag even if ground was removed afterward.
    - All 4 `BrushPreviewFactory::createProvider` colors are distinct and match `Utils::getTileFlagPreviewArgb(...)`.
    - Undo/redo restores both `TileFlag` bits and `zoneBrushId` without creating dirty snapshots for untouched 8 neighbors.
    - `HouseBrush::undraw` does **not** clear PZ from a non-house tile that had PZ painted manually.
  - In `Tests/SelectionEditRoundTripTests.cpp`:
    - Copy + paste ground tile preserves `TileFlag::ProtectionZone | TileFlag::NoLogout` and `zoneBrushId`.
    - Cut clears flags on source tile; undo restores flags.
    - Paste with `replace_mode = true` onto a flagged tile with unflagged ground clears destination flags.
    - `MapEditingService::moveItems` moves flags with ground from source to destination.
  - In `Tests/OtbmRoundTripTests.cpp`:
    - Verify `Deprecated`, `Refresh`, and unknown bits survive round-trip and `cleanInvalidZones` strips unknown bits while keeping playable flags.

### 7. Definition of Done

- [ ] `FlagBrush::canDraw()` and `draw()` enforce `tile && tile->hasGround()`, and void-tile clicks allocate no tile.
- [ ] `BrushStroke` uses `recordTileBefore` (not neighbors) for `BrushType::Flag`.
- [ ] `ClipboardService` copy/cut/paste (incl. `replace_mode`) and `MapEditingService::moveItems` preserve/clear flags cleanly.
- [ ] `HouseBrush::undraw` guards PZ removal on `wasHouse`.
- [ ] `Utils/TileFlagColors.h` is the single color source across `PaletteTooltipPainter`, `BrushPreviewFactory`, and `TileFlagOverlay`.
- [ ] `TileFlagOverlay` renders washes, diagonal 2/3/4-flag splits, outer 2px/1px borders, and Pole-of-Inaccessibility badges with zero per-frame allocations and no `<imgui.h>` in `Rendering/`.
- [ ] `PreviewOverlay` draws per-flag preview colors with outer perimeter borders and renders pasted tile flags.
- [ ] `BrowseTileWindow` flag buttons toggle flags through `HistoryManager` undo/redo.
- [ ] `python tools/check_arch.py` passes (all files `<= 500` lines, CMake updated).
- [ ] `BrushSmoke`, `SelectionEditRoundTripTests`, `OtbmRoundTripTests`, `HistoryManagerTests`, and `FlagBrushTests` (if split) pass via `.\tools\build.ps1 <Target> -Test`.
