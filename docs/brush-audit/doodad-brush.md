# DoodadBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Parity Verdict: Partial**

- **Architecture is ahead of Redux, but runtime parity has 4 P0 defects**: `on_blocking` is completely bypassed by hardcoded `forcePlace = true` in all three runtime callers, `Alt`/`Shift` cannot bypass `on_duplicate`, `BrushController` initializes `variation_ = -1` (selecting the *last* `<alternate>` on first pick) and clears active map selection on every `Z`/`X` and thickness tick, and `getMaxVariation()` returns `alternatives_.size()` so 3,065 single-alternative multi-item doodads cannot be cycled with `Z`/`X`.
- **State, settings, and erase diverge from Redux**: `setBrushThickness()` permanently mutates `DoodadBrush::thickness_` instead of a custom modifier, `thickness_` defaults to `1.0f` instead of `0` when omitted, `RANDOMIZE_DOODADS` and `DOODAD_BRUSH_ERASE_LIKE` settings are absent, and `DoodadBrush` ignores `BrushSettingsService::getAutoBorder()`.
- **Existing parity doc is stale**: [doodad-brush-rme-parity-report.md](file:///e:/Github/tibia-imgui-map-editor/docs/doodad-brush-rme-parity-report.md) overstates parity on blocking/duplicate checks, XML structure, erase strategy, and `redo_borders` testing (`DoodadBorderSmoke.cpp:88-95` has zero post-mutation assertions).

Counts: **4 P0 | 9 P1 | 8 P2** (plus Intentional Divergences called out explicitly).

### 2. How It Works in RME Redux

- **Model & loader**:
  - `DoodadBrushSettings` (`source/brushes/doodad/doodad_brush_types.h:26-38`) stores `on_blocking`, `on_duplicate`, `do_new_borders`, `one_size`, `draggable`, `clear_mapflags`, `clear_statflags`, integer `thickness` / `thickness_ceiling` (both default `0`), `look_id`, `server_look_id`.
  - `DoodadBrushLoader::load` (`source/brushes/doodad/doodad_brush_loader.cpp:22-96`) parses `lookid`, `server_lookid` (validating via `g_item_definitions`), `on_blocking`, `on_duplicate`, `redo_borders`/`reborder`, `one_size`, `draggable`, `remove_optional_border` (sets `clear_statflags |= TILESTATE_OP_BORDER` and warns if `!do_new_borders`), and `thickness` (`num/den` only; `boost::lexical_cast<int32_t>`, `thickness_ceiling = max(num, den)`). All `<alternate>` children load first (`lines 84-91`), then direct root `<item>`/`<composite>` children append into `alternatives.back()` (or create one if empty, `lines 93-94`).
  - `loadAlternative` (`lines 98-203`) requires `chance` on root `<item>` and `<composite>`, clamps negative chance to `0` with warning, sets `mutableEditorData(id).doodad_brush = brushPtr` on both singles (`line 122`) and composite tile items (`line 183`), validates composite tile `x,y in [-0x7FFF, 0x7FFF]` and `z in [-0x7, 0x7]` (`lines 163-172`), and drops empty composites.
- **Items & variants**:
  - `DoodadBrushItems` (`source/brushes/doodad/doodad_brush_items.h:16-80`, `.cpp:14-250`) stores `alternatives` of `AlternativeBlock{single_items, composite_items, composite_chance, single_chance}` and `owned_items_cache`.
  - `getAlternative(int variation)` (`doodad_brush_items.cpp:102-109`) wraps via `static_cast<size_t>(variation) % n`.
  - `getTotalVariants()` / `getVariant(int index)` (`doodad_brush_items.cpp:207-250`) flatten all singles and composites across all alternatives into a wrapped variant list used by single-tile / `one_size` preview (`doodad_preview_manager.cpp:139-156`) and `getPlacementItemId` (`doodad_brush.cpp:125-155`).
  - `isEmpty(variation, settings)` (`doodad_brush_items.cpp:136-147`) returns `false` if singles chance > 0, composite chance > 0, or `settings.thickness > 0`.
- **Preview buffer**:
  - `DoodadPreviewManager::FillBuffer()` (`source/brushes/managers/doodad_preview_manager.cpp:30-158`) populates a dedicated `BaseMap` centered at `Position(0x8000, 0x8000, 0x8)` (`line 54`).
  - **Scatter mode** (`!footprint.isSingleTile() && !brush->oneSizeFitsAll()`, `lines 56-137`): `object_range = use_custom_thickness ? int(area * custom_thickness_mod) : thickness * area / max(1, thickness_ceiling)` (`line 59`). Uses `std::mt19937(1337u + variation * 37u)` (`line 61`), `final_object_count = max(1, object_range + next_rand(0, object_range))` (`line 68`). Note: the inner `while (retries < 5 && !exit)` (`lines 74-135`) always `break`s on `fail` (`lines 96, 117`), so retries are effectively 1 attempt in Redux as well.
  - **Single-tile / `one_size` mode** (`lines 138-157`): deterministically renders `brush->getVariant(variation)` at `center_pos`.
- **Placement, erase, and flags**:
  - `DrawingController::HandleClick` / `HandleDrag` (`source/rendering/ui/drawing_controller.cpp:117-146, 213-220`) pass `shift_down || alt_down` as `alt` to `editor.draw(mouse_map_pos, ...)`. Ctrl+click/drag calls `BrushUtility::GetTilesToDraw` (full brush footprint, not doodad stamp) and `editor.undraw(tilestodraw, ...)`.
  - `drawDoodad` (`source/editor/operations/draw_operations.cpp:35-133`) iterates `g_doodad_preview.GetBufferMap()`. When `dodraw`:
    - If `placeOnBlocking() || alt` (`line 63`): places on existing or newly created tile.
    - Else (`line 91`): requires `tile && !tile->isBlocking()`. In `tile_operations.cpp:47-49, 484-486, 502-506`, `TILESTATE_BLOCKING` is set if ground/any item has `ItemFlag::Unpassable` OR if `ground == nullptr && items.empty()` (void/empty tile).
    - Duplicate check (`lines 66-73, 93-100`): if `!placeOnDuplicate() && !alt`, scans `tile->items` only (not `tile->ground`) for `brush->ownsItem(item.get())`.
    - Calls `SelectionOperations::removeDuplicateWalls` (`selection_operations.cpp:97-103`, cleaning walls matching `item->getWallBrush()`), `SelectionOperations::doSurroundingBorders` (`lines 79-95`, gated on `doodad_brush->doNewBorders() && USE_AUTOMAGIC`; 3x3 for ground, 4-cardinal for wall), and `TileOperations::merge` (`tile_operations.cpp:168-220`).
    - **Redux quirk**: `drawDoodad` never calls `DoodadBrush::draw` (`doodad_brush.cpp:81-96`), so `clear_mapflags` / `clear_statflags` (`remove_optional_border`) only execute when Lua calls `brush:draw` (`source/lua/lua_api_tile.cpp:320`).
  - When `!dodraw` (`lines 53-61`): calls `brush->undraw` and unconditionally pushes `pos` into `tilestoborder`, running `borderize` + `wallize` (`lines 125-126`).
  - `DoodadBrush::undraw` (`doodad_brush.cpp:54-79`): removes items with `getDoodadBrush() != nullptr` (and `ground` if `getDoodadBrush() != nullptr`), respecting `ERASER_LEAVE_UNIQUE` (`isComplex()`, items only, not ground) and `DOODAD_BRUSH_ERASE_LIKE` (default `false` in `source/app/settings.cpp:426`).
- **Rotation, Z/X variation cycling, thickness, randomize**:
  - `KeyboardHandler::OnKeyDown` (`source/rendering/ui/keyboard_handler.cpp:70-76, 93-103`): `Ctrl+Space` calls `g_gui.FillDoodadPreviewBuffer()` (re-rolls `brush_variation = random(0, 1000000)` only if `RANDOMIZE_DOODADS` is on, `brush_manager.cpp:423-431`). Unmodified `Z`/`X` call `HandleRotationOrVariation` (`lines 223-247`): (1) `SelectionOperations::rotateSelection(editor, clockwise)` (`Z`=CCW, `X`=CW), (2) if selection non-empty return, (3) if `IsDrawingMode()` and `brush->getMaxVariation() > 0` call `HandleBrushVariation`, (4) else `PopupActionHandler::RotateItemAt(cursor, backwards)`.
  - `HandleBrushVariation` (`lines 193-221`): for `DoodadBrush`, `Z` clamps `nv = max(0, nv - 1)`, `X` increments `++nv` unbounded (`getMaxVariation()` returns `1000000`, `doodad_brush.h:76-78`).
  - `BrushManager` (`source/brushes/managers/brush_manager.cpp:132-133, 297-311, 349-371, 414-416`): restores per-brush `doodad->getVariation()` on selection; `SetBrushVariation` calls `current_brush->setVariation` and `UpdateDoodadPreview()`. Stores custom thickness separately in `use_custom_thickness` / `custom_thickness_mod` (never mutates XML brush state). Resizing/shape change refreshes doodad preview only when `HasResizableDoodadBrush()` (`!oneSizeFitsAll()`).
  - `ToolOptionsSurface` (`source/ui/tool_options_surface.cpp:240-241, 400-401, 428, 536-552, 831-839`): exposes `Thickness` slider (`1..100%`, writes `SetBrushThickness(true, val, 100)`) and `Randomize Doodads` checkbox (`Config::RANDOMIZE_DOODADS`, default `0` in `source/app/settings.cpp:492`). `DrawingController` refills preview buffer after click/drag only when `RANDOMIZE_DOODADS` is true (`lines 198-200, 275-277`).
  - `ToolOptionsSurface::BuildUi` (`lines 102-119`) forwards `Z`/`X`/`Q` from the panel to canvas `KeyboardHandler::OnKeyDown` when no text/spin widget has focus.

### 3. How It Works in Tibia ImGui

- **Model & XML**:
  - `DoodadAlternative` (`ImguiMapEditor/Brushes/Data/DoodadAlternative.h:17-90`, `.cpp:13-53`) stores `singles_` and `composites_` (`SingleItem{itemId, chance, subtype}`, `CompositeItem{chance, tiles[{dx, dy, dz, items}]}`) and weighted selection via `WeightedSelection::select`.
  - `DoodadBrush` (`ImguiMapEditor/Brushes/Types/DoodadBrush.h:17-152`, `.cpp:1-493`) stores `alternatives_`, `ownedItemIds_`, `activeVariation_ = 0`, `thickness_ = 1.0f`, `onBlocking_`, `onDuplicate_`, `redoBorders_`, `oneSize_`, `removeOptionalBorder_`. `getMaxVariation()` returns `alternatives_.size()` (`line 52`).
  - `IO::parseDoodadBrush` (`ImguiMapEditor/IO/DoodadXmlHelper.cpp:215-304`) defaults `draggable` to `false`, reads `redo_borders`/`reborder`, `one_size`, `remove_optional_border` (warns if `!needsBorderUpdate()`), `on_blocking`, `on_duplicate`, and `thickness` (duplicates `parseThicknessValue` from `IO/BrushXmlReaderHelpers.h:51-79`; stores `float`, leaves `1.0f` if omitted). Parses `<alternate>` nodes; only parses direct root `<item>`/`<composite>` if `!addedAlternative` (`lines 281-301`). Validates `chance` on top-level items/composites (clamps negative to `0`, skips missing/malformed). Composite `<tile>` requires integer `x,y` with `dx,dy in [-32, 32]`, `dz in [-15, 15]` (`line 175`); composite tile `<item>` uses `parseChance` (defaults to `1`) and omits `subtype` (`lines 199-203`).
- **Pure planner & redo borders**:
  - `DoodadPlacementPlanner::generateRawStamp` (`ImguiMapEditor/Brushes/Types/DoodadPlacementPlanner.cpp:194-261`) selects `brush.selectAlternative(preferredVariation)` (`DoodadBrush.cpp:465-476`: returns `&alternatives_[idx]` if in bounds, else random alt). Computes anchors via `brushSettings->getBrushOffsets()` (or `{{0,0}}` when `oneSize || !brushSettings`). In scatter mode (`!oneSize && anchors.size() > 1`), rolls `objectCount = max(1, range + randomRange(0, range))` where `range = uint32_t(max(1, area) * max(0.0f, thickness))` (`lines 134-141`), places non-overlapping candidates without retry. In non-scatter mode, still calls `buildRandomCandidate` (`lines 243-258`) rather than deterministic variant index.
  - `DoodadPlacementPlanner::buildPlan` (`lines 159-192`) projects `rawStamp` onto `center + relativePosition` (no `[0, 15]` clamp on `z`), filters blocking (`!request.forcePlace && !request.brush.onBlocking_ && Types::tileHasBlockingContents(targetTile)`, `line 172`), filters duplicate (`!request.brush.onDuplicate_ && request.brush.tileHasOwnItem(targetTile)`, `line 176` — no `!request.forcePlace` guard!), records `PlacementSkip` entries, builds `redoTouches` (if `redoBorders_`), and computes deduped/sorted `affectedPositions`.
  - `Types::tileHasBlockingContents` (`ImguiMapEditor/Brushes/Types/BrushUtils.cpp:54-83`) returns `false` for `nullptr`/empty tiles and checks `isBlocking() || Unpassable || BlockPathfinder || FullTile`.
  - `buildDoodadRedoBorderPositions` (`ImguiMapEditor/Brushes/Types/DoodadRedoBorderPlanner.cpp:39-58`) returns touch positions + 3x3 for ground + 4-cardinal for wall. `rebuildBrushesAtPosition` (`DoodadBrush.cpp:35-74`) rebuilds `GroundBrush` and `WallBrush` only (checking `ownerBrushId` then `registry.getBrushesForItem`).
- **Preview & commit**:
  - `DoodadBrushPreviewProvider` (`ImguiMapEditor/Services/Preview/DoodadBrushPreviewProvider.cpp:18-101`) holds a `previewNonce_` initialized from `std::random_device`, mixes `brush.getName()`, `previewNonce_`, and `brush.getVariation()` into `currentSeed_` (`lines 72-78`). Cursor moves keep `previewNonce_` stable. `checkSettingsChanged()` (`lines 32-42`) checks `variation` and `brushSettings_->getBrushOffsets()`, NOT `thickness`.
  - `BrushController::paintDoodadRecordedPosition` (`ImguiMapEditor/Brushes/BrushStroke.cpp:328-380`) reads `previewService_->getCurrentSeed()` (falling back to `buildSeed`), **hardcodes `forcePlace = true`** (`line 351`), snapshots `plan.affectedPositions` into `HistoryManager`, inserts all placed positions into `paintedPositions_`, calls `applyPlacementPlan`, notifies mutations, and unconditionally calls `previewService_->regenerate()` (`line 378`).
  - `DoodadBrush::draw` (`DoodadBrush.cpp:99-114`) and `DoodadBrush::buildPreviewTiles` (`DoodadBrush.cpp:242-249`) also **hardcode `forcePlace = true`**.
  - `DoodadBrush::applyPlacementPlan` (`DoodadBrush.cpp:387-463`) clears `optional_border` whenever `removeOptionalBorder_` is set (even if `!redoBorders_`), creates items with `ownerBrushId = doodadBrushId`, removes existing walls matching `serverId` or `ownerBrushId` (not `WallBrush` membership), adds items via `Tile::setGround` / `Tile::addItem`, then rebuilds redo borders (ignoring `BrushSettingsService::getAutoBorder()`).
  - `BrushController::eraseDoodadRecordedPosition` (`BrushStroke.cpp:382-437`) hardcodes `.matchingBrushOnly = true`, checks `getEraserLeaveUniqueItems()`, computes a **fresh** `buildSeed` (not `previewService_->getCurrentSeed()`), calls `buildErasePlan` (raw stamp footprint; ignores `forcePlace` at `DoodadBrush.cpp:310`), snapshots `affectedPositions`, and calls `doodadBrush->undraw` tile-by-tile (triggering redo-border rebuild mid-loop on each tile).
- **Rotation, Z/X variation cycling, thickness, UI**:
  - `HotkeyRegistry::createDefaults` (`ImguiMapEditor/Services/HotkeyRegistry.cpp:159-165`) and `data/hotkeys.toml:26-30` bind `Z` -> `BRUSH_VARIATION_PREV`, `X` -> `BRUSH_VARIATION_NEXT`, `R` -> `ROTATE_ITEM`, `Ctrl+Space` -> `BRUSH_REFRESH_CURRENT`.
  - `HotkeyController::handleBrushAction` (`ImguiMapEditor/Controllers/HotkeyController.cpp:141-208`): `ROTATE_ITEM` only rotates selected item(s) (no hover-under-cursor fallback, forward-only). `BRUSH_VARIATION_PREV`/`NEXT` call `brush_controller_->cycleBrushVariation(-1/+1)` unconditionally (no selection-rotation priority).
  - `BrushController` (`ImguiMapEditor/Brushes/BrushController.h:399`, `.cpp:88-110`): `variation_` initializes to `-1`; `setBrush()` clamps `variation_ < 0 || variation_ >= maxVar` to `maxVar - 1` and overwrites `currentBrush_->setVariation(variation_)`.
  - `cycleBrushVariation` / `setBrushVariation` / `setBrushThickness` (`ImguiMapEditor/Brushes/BrushVariationOps.cpp:121-164`): `cycleBrushVariation` wraps `[0, maxVariation - 1]`; `setBrushThickness` mutates `doodadBrush->setThickness(clamp(t, 0, 1))`; all three call `refreshCurrentBrush()` -> `applyResolvedSelection()` -> `setBrush()` -> fires `onBrushActivated_()` (clearing active selection!) and recreates `DoodadBrushPreviewProvider` with a new random nonce.
  - `BrushSettingsPanel::renderOther` (`ImguiMapEditor/UI/Panels/BrushSettingsPanel.cpp:279-305`): renders `T` thickness slider (`1..100%`) and reset button (sets `1.0f`). No `Randomize Doodads` checkbox and no `Erase matching doodads only` toggle.
  - `MapInputController` (`ImguiMapEditor/Controllers/MapInputController.cpp:167-179, 238-253, 468-477`): respects `!brush->isDraggable()` on drag start, passes raw `GLFW_MOD_*` bits (`Ctrl` = erase, `Alt` = `0x0004`, `Shift` = `0x0001`).

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| `on_blocking` enforcement | Enforced unless `Alt`/`Shift` (`draw_operations.cpp:63,91`) | Hardcoded `forcePlace = true` in 3 callers (`BrushStroke.cpp:351`, `DoodadBrush.cpp:108,247`) | Broken | P0 |
| `on_duplicate` + `Alt`/`Shift` bypass | `Alt`/`Shift` bypasses both blocking & duplicate (`draw_operations.cpp:63-73,93-100`) | `on_duplicate` ignores `forcePlace`; `Modifiers::Shift` missing (`DoodadPlacementPlanner.cpp:176`, `IBrush.h:107-109`) | Broken | P0 |
| Void/empty tile blocking check | `Tile::isBlocking() == true` when void/empty (`tile_operations.cpp:502-506`) | `tileHasBlockingContents(nullptr)` returns `false` (`BrushUtils.cpp:67-83`) | Divergent | P1 |
| `on_duplicate` checks ground slot | Checks `tile->items` only (`draw_operations.cpp:67-72,94-99`) | Checks `tile->getGround()` and `tile->getItems()` (`DoodadBrush.cpp:478-491`) | Minor diff | P2 |
| `Z`/`X` initial variation & persistence | Starts `0`; per-brush `doodad->getVariation()` restored (`brush_manager.cpp:132-133`) | `variation_ = -1` clamps to `maxVar - 1`; overwrites brush (`BrushController.h:399`, `.cpp:96-100`) | Broken | P0 |
| `Z`/`X` single-alt variant cycling | `getTotalVariants()` / `getVariant()` covers all singles & composites (`doodad_brush_items.cpp:207-250`) | `getMaxVariation()` returns `alternatives_.size()` (`DoodadBrush.h:51-53`); 3,065 brushes stuck at 1 | Missing | P0 |
| `Z`/`X` / thickness side effects | Calls `UpdateDoodadPreview()` only (`brush_manager.cpp:307,357`) | Calls `refreshCurrentBrush()` -> `setBrush()` -> clears selection (`BrushVariationOps.cpp:141,155`) | Bug | P0 |
| `Z`/`X` rotation priority & hover rotate | `Z`/`X`: rotate selection -> noop if selected -> variation -> rotate hovered (`keyboard_handler.cpp:223-247`) | `Z`/`X`: variation only; `R`: rotate selection only, no hover (`HotkeyController.cpp:142-208`) | Divergent | P1 |
| `Ctrl+Space` refresh preview | Re-rolls variation only if `RANDOMIZE_DOODADS`, refills buffer (`brush_manager.cpp:423-431`) | Recreates provider with fresh random nonce (`HotkeyController.cpp:167-170`, `BrushVariationOps.cpp:113-119`) | Partial | P1 |
| `RANDOMIZE_DOODADS` toggle | Checkbox in `ToolOptionsSurface` (default `0`, `settings.cpp:492`) | Always regenerates nonce after stamp (`BrushStroke.cpp:378`); no toggle/UI | Missing | P1 |
| Thickness custom mod (non-mutating) | `use_custom_thickness` + `custom_thickness_mod` (`brush_manager.h:126-131,173-174`) | Permanently mutates `DoodadBrush::thickness_`; reset forces `1.0f` (`BrushVariationOps.cpp:152-157`, `BrushSettingsPanel.cpp:287-289`) | Bug | P1 |
| Thickness omitted XML default | Defaults to `0/0` (places 1 object, `doodad_brush_types.h:34-35`) | Defaults to `1.0f` (`DoodadBrush.h:139`; affects 1,470 brushes) | Bug | P1 |
| Thickness integer vs float math | `thickness * area / max(1, ceiling)` int division (`doodad_preview_manager.cpp:59`) | `uint32_t(area * float_thickness)` (`DoodadPlacementPlanner.cpp:135-137`) | Close | P2 |
| Preview tracks `thickness`/`forcePlace` | Rebuilds buffer on thickness change (`brush_manager.cpp:356-368`) | `checkSettingsChanged()` omits `thickness` and `forcePlace` (`DoodadBrushPreviewProvider.cpp:32-42`) | Bug | P1 |
| Deterministic `PreviewService` seed | Fixed `1337u + variation * 37u` (`doodad_preview_manager.cpp:61`) | Stable `previewNonce_` mixed into seed, shared preview->commit (`DoodadBrushPreviewProvider.cpp:72-78`, `BrushStroke.cpp:340-351`) | Better (with P1 gap for `forcePlace`) | Intentional Divergence — ImGui Better |
| Non-scatter / `one_size` mode | Deterministic `getVariant(variation)` (`doodad_preview_manager.cpp:139-156`) | Random candidate roll (`DoodadPlacementPlanner.cpp:243-258`) | Divergent | P1 |
| `draggable` attribute | Defaults `false` (`doodad_brush_types.h:31`); `canSmear()` | Defaults `false` (`DoodadXmlHelper.cpp:223`); honored at `MapInputController.cpp:241` | Full | — |
| `one_size` attribute | Bypasses scatter, skips preview resize (`doodad_brush.h:67-69`, `brush_manager.cpp:415`) | Forces `{{0,0}}` anchor and non-scatter (`DoodadPlacementPlanner.cpp:73,216`) | Full (modulo non-scatter variant) | — |
| Composites (`dx, dy, dz`) & multi-tile | Validated `x,y in [-0x7FFF,0x7FFF]`, `z in [-7,7]`; `pos.isValid()` (`draw_operations.cpp:46`) | Validated `[-32,32]`, `[-15,15]`; **no `z in [0,15]` clamp** (`DoodadPlacementPlanner.cpp:47-51`) | Partial | P1 (bounds), P2 (range) |
| Composite `tile/item` `subtype` & `chance` | `Item::Create(itemNode)` parses `subtype` (`doodad_brush_loader.cpp:180`) | `subtype` omitted (`DoodadXmlHelper.cpp:199-203`); `chance` defaults `1` | Partial | P2 |
| Mixed `<alternate>` + root items | Appends root into `alternatives.back()` (`doodad_brush_loader.cpp:93-94`) | Silently ignores root if `<alternate>` present (`DoodadXmlHelper.cpp:281-301`) | Partial | P2 |
| `chance="0"` handling | Clamps negative to `0`; owns item; never randomly rolled; reachable via `getVariant` | Clamps negative to `0`; owns item; never randomly rolled; **unreachable** in `Z`/`X` | Partial | P0 (via `Z`/`X`) |
| `redo_borders` / `reborder` | Gated on `doNewBorders() && USE_AUTOMAGIC` on draw; unconditional on erase (`draw_operations.cpp:59`, `selection_operations.cpp:80`) | Ignores `getAutoBorder()`; skips erase redo if `!redoBorders_`; rebuilds per tile mid-erase (`BrushStroke.cpp:419-430`) | Partial | P1 |
| Composite duplicate-wall removal | `cleanWalls(tile, item->getWallBrush())` (`selection_operations.cpp:97-103`) | Checks `serverId` or `ownerBrushId` (doodad ID, not wall ID!) (`DoodadBrush.cpp:433-450`) | Bug | P1 |
| `remove_optional_border` / `clear_*flags` | Sets `clear_statflags \|= TILESTATE_OP_BORDER`, warns if `!do_new_borders`; dead in UI `drawDoodad` (`draw_operations.cpp:35-133`) | Actually clears `optional_border` on apply, even if `!redoBorders_` (`DoodadBrush.cpp:408-411`) | ImGui works, minor gate diff | P2 |
| `on_mountain` / `unique` XML attrs | Not implemented in code or XML | Not implemented in code or XML | N/A (absent in both) | — |
| `undraw` + `ERASER_LEAVE_UNIQUE` | Respects `ERASER_LEAVE_UNIQUE` (items only) & `DOODAD_BRUSH_ERASE_LIKE` (default `false`) | Respects `getEraserLeaveUniqueItems()`; hardcodes `matchingBrushOnly = true` (`BrushStroke.cpp:395`) | Partial | P1 |
| Erase footprint | Full brush footprint via `BrushUtility::GetTilesToDraw` (`drawing_controller.cpp:119-122`) | Unfiltered raw doodad stamp with **mismatched seed** (`BrushStroke.cpp:400-405`) | Divergent | P1 (seed) |
| Drag stroke continuity | Discrete `HandleDrag` per cursor tile (no Bresenham) | Bresenham interpolation (`BrushStrokeModes.cpp:214-237`), missing `paintedPositions_` center skip | Better (with P2 dup-step) | P2 |
| Undo / Redo & History | `BatchAction` deep-copy tile queue | Pure `affectedPositions` snapshot into LZ4 `HistoryManager` (`BrushStroke.cpp:356-359,410-413`) | Full (Better) | Intentional Divergence — ImGui Better |
| Smoke test coverage | N/A | 5 targets, but `DoodadBorderSmoke.cpp:88-95` asserts nothing; misses `on_blocking`/thickness/`Z`/`X` | Weak | P2 |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Pure plan-then-apply architecture**: `DoodadPlacementPlanner::buildPlan` (`DoodadPlacementPlanner.cpp:159-192`) computes `layout`, `redoTouches`, `skipped` (with typed `PlacementSkipReason`), and sorted/deduped `affectedPositions` without mutating `ChunkedMap` or allocating global buffers (`g_doodad_preview`).
- **Deterministic seeded `PreviewService` sharing**: `PreviewService::getCurrentSeed()` feeds `paintDoodadRecordedPosition` (`BrushStroke.cpp:340-351`) directly, eliminating Redux's `0x8000,0x8000,0x8` staging `BaseMap` copy/merge hack and global `g_doodad_preview`.
- **Working `remove_optional_border` during UI draw**: ImGui actually clears `optional_border` inside `applyPlacementPlan` (`DoodadBrush.cpp:408-411`), whereas Redux's `clear_mapflags`/`clear_statflags` are dead on normal UI draw (`draw_operations.cpp:35-133` never invokes `DoodadBrush::draw`).
- **Bresenham drag interpolation**: `BrushStrokeModes.cpp:214-237` prevents gaps during fast drags of draggable doodads.
- **Explicit DI, RAII, LZ4 `HistoryManager`, and owner brush IDs**: No globals/singletons (`g_gui`, `g_brushes`, `g_settings`, `g_brush_manager`), strict `BrushRegistry` lookup, and `ownerBrushId` disambiguating overlapping doodad ownership.
- **Focused XML helper**: `IO/DoodadXmlHelper.cpp` isolates doodad parsing from `BrushXmlReader.cpp` and validates integer/chance/offset syntax via `std::from_chars` / `isValidInteger`.
- **Rich `PlacementSkip` diagnostics**: Enables future status feedback or red-tile preview tinting without changing planner contracts.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **P0 — `on_blocking` is completely dead at runtime**: `BrushStroke.cpp:351`, `DoodadBrush.cpp:108`, and `DoodadBrush.cpp:247` all hardcode `forcePlace = true`. Every single one of the 4,112 `on_blocking="false"` doodads in `data/` ignores blocking tiles in preview, `draw()`, and live click/drag painting.
- **P0 — `forcePlace` (`Alt`/`Shift`) does not bypass `on_duplicate` and lacks `Modifiers::Shift`**: `DoodadPlacementPlanner.cpp:176` omits `!request.forcePlace`. `IBrush.h:107-109` defines only `Modifiers::Alt` (`0x0004`); Redux forwards `shift_down || alt_down` (`drawing_controller.cpp:137,219`).
- **P0 — `BrushController` variation init, persistence, and selection-clearing bugs**: `variation_` starts at `-1` (`BrushController.h:399`), so `setBrush()` (`BrushController.cpp:96-100`) picks `maxVar - 1` (last alternative) on the first multi-alt doodad selected and overwrites per-brush `activeVariation_`. `cycleBrushVariation` and `setBrushThickness` (`BrushVariationOps.cpp:141,155`) call `refreshCurrentBrush()` -> `setBrush()`, firing `onBrushActivated_()` (wipes active map selection) and rolling a fresh random preview nonce.
- **P0 — Single-alternative variant cycling gap (`Z`/`X`)**: `DoodadBrush::getMaxVariation()` (`DoodadBrush.h:51-53`) returns `alternatives_.size()`. All 3,065 single-alt multi-item doodads (e.g. `grass tufts`, `green trees`) cannot be cycled with `Z`/`X`, and all 245 `chance="0"` items (e.g. `webbed cocoon` `7566`/`7586`) are unreachable.
- **P1 — `on_blocking` void/empty-tile mismatch**: `Types::tileHasBlockingContents(nullptr)` returns `false` (`BrushUtils.cpp:67-83`), whereas Redux treats void and empty tiles as `TILESTATE_BLOCKING` (`tile_operations.cpp:502-506`, `draw_operations.cpp:91`). Also note `BrushUtils.cpp:54-56` checks `Unpassable | BlockPathfinder | FullTile` vs Redux's `Unpassable` only (`tile_operations.cpp:47-49`); verify whether `BlockPathfinder | FullTile` should stay as intentional tightening.
- **P1 — Thickness slider mutates XML brush state & wrong omitted default**: `setBrushThickness` (`BrushVariationOps.cpp:152-157`) overwrites `doodadBrush->thickness_` permanently; `BrushSettingsPanel.cpp:287-289` resets to `1.0f` instead of XML default. `DoodadBrush::thickness_` defaults to `1.0f` (`DoodadBrush.h:139`) instead of `0.0f` (Redux `0/0` -> 1 object on 1,470 brushes omitting `thickness`).
- **P1 — Preview invalidation & seed parity gaps**: `DoodadBrushPreviewProvider::checkSettingsChanged()` (`DoodadBrushPreviewProvider.cpp:32-42`) misses `thickness`, `forcePlace`, and custom thickness toggle/mod. `eraseDoodadRecordedPosition` (`BrushStroke.cpp:400-405`) generates a fresh `buildSeed` instead of reading `previewService_->getCurrentSeed()`.
- **P1 — `Z`/`X` hotkey priority & hover rotation divergence**: ImGui binds `Z`/`X` unconditionally to variation cycling (`HotkeyRegistry.cpp:162-163`, `data/hotkeys.toml:27-28`) and `R` to selection-only `ROTATE_ITEM` (`HotkeyController.cpp:142-208`). Redux gives `Z`/`X` priority: rotate selection (CCW/CW) -> noop if selection non-empty -> drawing-mode variation -> rotate hovered item (`keyboard_handler.cpp:223-247`).
- **P1 — Non-scatter mode rolls randomly instead of deterministic variant**: `DoodadPlacementPlanner.cpp:243-258` calls `buildRandomCandidate` when `oneSize || anchors.size() == 1` instead of Redux's deterministic `getVariant(variation)` (`doodad_preview_manager.cpp:139-156`).
- **P1 — Unchecked composite `dz` floor bounds**: `DoodadPlacementPlanner.cpp:47-51` and `DoodadBrush.cpp:399-403` do not check `z in [MIN_FLOOR, MAX_FLOOR]` (`[0, 15]`). With `dz` down to `-5`, stamping at `z=0` creates invalid coordinates.
- **P1 — `redo_borders` gating & mid-loop erase rebuilds**: `DoodadBrush.cpp:149,392,456` ignores `BrushSettingsService::getAutoBorder()`, skips erase reborder when `!redoBorders_`, skips `WallDecorationBrush` (check if needed alongside `WallBrush`), and `eraseDoodadRecordedPosition` (`BrushStroke.cpp:419-430`) calls `undraw` per tile, triggering premature neighbor rebuilds before the rest of the stamp is removed.
- **P1 — Composite duplicate-wall removal uses wrong brush ID**: `DoodadBrush.cpp:433-450` checks `serverId` or `ownerBrushId` (which is the doodad brush ID, not the `WallBrush` ID!), missing Redux's `cleanWalls(tile, item->getWallBrush())` (`selection_operations.cpp:97-103`).
- **P1 — Missing `RANDOMIZE_DOODADS` and `DOODAD_BRUSH_ERASE_LIKE` settings**: ImGui always regenerates the preview nonce on stamp (`BrushStroke.cpp:378`) and hardcodes `matchingBrushOnly = true` (`BrushStroke.cpp:395`), with no `BrushSettingsService` keys or `BrushSettingsPanel` checkbox for `Randomize Doodads`.
- **P2 — Mixed `<alternate>` + root children dropped**: `DoodadXmlHelper.cpp:281-301` skips root `<item>`/`<composite>` when any `<alternate>` exists (Redux appends to `alternatives.back()`, `doodad_brush_loader.cpp:93-94`).
- **P2 — Composite tile `<item>` drops `subtype` & duplicates `parseThicknessValue`**: `DoodadXmlHelper.cpp:199-203` omits `subtype` and uses `parseChance` (defaults `1`); `lines 52-80` duplicate `IO/BrushXmlReaderHelpers.h:51-79`.
- **P2 — Composite offset validation bounds tighter than Redux**: `DoodadXmlHelper.cpp:175` uses `[-32, 32]` / `[-15, 15]` vs Redux `[-0x7FFF, 0x7FFF]` / `[-7, 7]` (`doodad_brush_loader.cpp:163-172`).
- **P2 — `remove_optional_border` runs even when `!redoBorders_`**: `DoodadBrush.cpp:408-411` clears the flag unconditionally (minor; Redux warns because `clear_statflags` only runs with `redo_borders`, though Redux's UI `drawDoodad` skips it anyway).
- **P2 — `tileHasOwnItem` checks `ground` slot**: `DoodadBrush.cpp:478-491` includes `ground`, whereas Redux `draw_operations.cpp:67-72,94-99` checks `tile->items` only.
- **P2 — Bresenham drag steps don't skip already-painted center**: `continueDoodadLikeStroke` (`BrushStrokeModes.cpp:214-237`) and `paintDoodadRecordedPosition` (`BrushStroke.cpp:328-380`) re-evaluate every interpolated center even if it is already in `paintedPositions_`.
- **P2 — Weak smoke test assertions**: `DoodadBorderSmoke.cpp:88-95` contains zero `require(...)` calls after `undraw(...)`; no tests cover `on_blocking`, `Alt`/`Shift`, `thickness` custom mod, `Z`/`X` cycling, or `eraseDoodadRecordedPosition` seed parity.
- **P2 — Stale `docs/doodad-brush-rme-parity-report.md`**: Lines 9, 17, 31-43, 52, 61 overstate parity against current source (blocking/duplicate, erase seed/strategy, always-on reseed vs `RANDOMIZE_DOODADS`, `DoodadBorderSmoke`).
- **Intentional Divergence — ImGui Better**: Pure `DoodadPlacementPlanner`, deterministic `PreviewService::getCurrentSeed()`, Bresenham drag interpolation, `PlacementSkip` reporting, explicit DI, and working `remove_optional_border` during UI draw.

### 7. Related data/ & XML Findings

Full Python read-only XML scan across all versions:

| Metric | ImGui `data/` | Redux `data/` |
| --- | ---: | ---: |
| `<brush type="doodad">` count | 11,311 | 15,741 |
| `<alternate>` blocks | 17,475 | 24,405 |
| `multi_alt_brushes` / `single_alt_multi_items` | 7,100 / 3,065 | 9,794 / 4,306 |
| `on_blocking` true / false / omitted | 7,143 / 4,112 / 56 | 11,130 / 4,492 / 119 |
| `draggable` true / false / omitted | 9,644 / 342 / 1,325 | 13,311 / 504 / 1,926 |
| `on_duplicate` / `one_size` | 1,846 / 279 | 2,445 / 409 |
| `redo_borders` / `reborder` (only) | 350 / 45 | 513 / 67 |
| `remove_optional_border` | **0** | **0** |
| `on_mountain`, `unique`, `clear_mapflags`, `clear_statflags` | **0** | **0** |
| `lookid` (without `server_lookid`) | **0** | 186 (`1525-CrystalServer/brushes/brushes.xml`) |
| `thickness` present / omitted / non-slash | 9,841 / 1,470 / **0** | 13,596 / 2,145 / **0** |
| `thickness` with `num > den` | **0** | **0** |
| `<item>` attrs (`id`, `chance`, `subtype`) | 27,775 / 27,775 / 30 | 38,689 / 38,689 / 30 |
| `<item chance="0">` count | 245 | 355 |
| `<composite>` count / `comp item chance` | 6,471 / 394 | 9,213 / 566 |
| Composite max `\|dx\|, \|dy\|` | `16, 16` | `16, 16` |
| Composite `dz` values | `{-5:12,-4:140,-3:164,-2:1022,-1:2456,-0:856,0:1562,1:580}` | `{-5:12,-4:140,-3:166,-2:1094,-1:2965,-0:856,0:1914,1:580}` |
| Mixed `<alternate>` + root children | **0** | **0** |
| Missing `chance` on root `<item>` / `<composite>` | **0** / **0** | **0** / **0** |

Concrete XML samples verified in `data/1098/brushes/brushes.xml`:
- `grass tufts` (`line 3921`): `on_blocking="false" thickness="25/100"`, 4 single items -> currently ignores `on_blocking="false"` and cannot cycle items via `Z`/`X`.
- `waterfall` (`line 5031`): `on_blocking="true" thickness="100/100"`, 2 `<alternate>` composites with `dz="-1"` -> stamping at `z=0` produces `z=-1`.
- `brick wall arch` (`line 2741`): `redo_borders="true"`, multi-alt composite placing wall items -> `ownerBrushId` is doodad ID, so duplicate-wall cleanup misses existing walls from `WallBrush`.
- `webbed cocoon` (`line 4867`): `7536 chance="10"`, `7566 chance="0"`, `7586 chance="0"` -> zero-chance items are unreachable via `Z`/`X`.
- `turtle` (`line 8880`): `reborder="true" thickness="1/500"`, composite `<tile><item id="..."/>` without `chance`.
- Redux `1525-CrystalServer/brushes/brushes.xml` has 186 doodad brushes using client `lookid` without `server_lookid` (note for `data-and-xml.md` if migrating newer datapacks).

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

**Goals**:
1. Fix all 4 P0s: enforce `on_blocking` in live paint/`draw()`/preview, enable `Alt`/`Shift` `forcePlace` bypass for both blocking and duplicate checks, fix `BrushController` variation init/per-brush restore/no-selection-clear refresh, and add single-alt variant cycling (`getTotalVariants()` / `getVariant(index)`).
2. Fix all P1s: void/empty-tile blocking parity, non-mutating custom thickness modifier + `0` omitted XML default, preview invalidation for `thickness`/`forcePlace`/custom thickness, `Z`/`X` priority contract (coordinated with `brush-core.md`), deterministic non-scatter variant mode, composite `dz` floor clamping, `redo_borders` + `getAutoBorder()` + batched erase rebuilds, `WallBrush`-based duplicate-wall removal, and `RANDOMIZE_DOODADS` + `DOODAD_BRUSH_ERASE_LIKE` settings.
3. Fix P2 XML/stroke/test/doc items (`subtype` on composite items, mixed `<alternate>` + root fallback, deduplicating `parseThicknessValue`, `DoodadBorderSmoke` real assertions, updating `docs/doodad-brush-rme-parity-report.md`).

**Non-Goals**:
- Do NOT port Redux globals (`g_gui`, `g_brushes`, `g_doodad_preview`, `g_brush_manager`), raw owning pointers, or `0x8000` staging `BaseMap`.
- Do NOT implement `on_mountain` or `unique` XML attributes (0 occurrences in either repo's code or `data/`).
- Do NOT remove Bresenham drag interpolation or `PlacementSkip` diagnostics.
- Do NOT edit `data/` XML files (all 11,311 ImGui doodads are already syntactically valid).

### 2. Cross-Plan Dependencies

- **`brush-core.md` (CRITICAL)**: Owns `IBrush::Modifiers` (`Shift`), `BrushController::variation_` lifecycle (`-1` init bug, per-brush restore vs global, `refreshPreviewOnly()` without firing `onBrushActivated_()`), and `HotkeyController` `Z`/`X` vs `R` routing (selection rotation CCW/CW -> drawing variation -> cursor-hover rotation). Coordinate before changing `BrushController.h`, `BrushVariationOps.cpp`, `HotkeyRegistry.cpp`, or `data/hotkeys.toml`.
- **`data-and-xml.md`**: Owns shared `IO/BrushXmlReaderHelpers.h` (`parseThicknessValue` deduplication), `DoodadXmlHelper` mixed `<alternate>` + root rule, composite `subtype`, offset bounds, and optional `lookid`-only support for future `1525-CrystalServer` data imports.
- **`wall-brush.md`**: Confirm `WallBrush::rebuildTile` / `cleanWalls` helper API so `DoodadBrush` reuses `WallBrush` membership instead of comparing `ownerBrushId`.
- **`ground-brush.md`**: Confirm `BrushSettingsService::getAutoBorder()` contract for `redo_borders`.
- **`eraser-brush.md`**: Share `BrushSettingsService::getEraserLeaveUniqueItems()` and add `getDoodadEraseLike()` semantics consistently.

### 3. Architecture & Layer Compliance

- **File-size limit (`<= 500` lines, enforced by `python tools/check_arch.py`)**:
  - `ImguiMapEditor/Brushes/Types/DoodadBrush.cpp` is **493 lines** — DO NOT grow past 500 lines! Split apply/erase helpers into `ImguiMapEditor/Brushes/Types/DoodadBrushApplyOps.cpp` and register it in `CMakeLists.txt` (`*_SOURCES`).
  - `ImguiMapEditor/Brushes/BrushController.h` is **485 lines** and `Controllers/MapInputController.cpp` is **487 lines** — keep additions minimal or extract helper methods.
- **Layer rules**:
  - `Services/BrushSettingsService.*` owns persisted toggles (`randomize_doodads`, `doodad_erase_like`) and transient custom thickness state (`use_custom_thickness`, `custom_thickness_mod`). Must NOT include UI/Rendering.
  - `Brushes/` stays ImGui/GL-free. `DoodadPlacementPlanner` stays pure (no map mutation).
  - `PreviewService` remains the single seed source between preview and commit.
  - Any new `.cpp` must be added explicitly to `ImguiMapEditor/CMakeLists.txt` (no `file(GLOB)`).
- **Undo/redo**: Keep `HistoryManager::recordTileBefore` for every `affectedPosition` before mutating in both `paintDoodadRecordedPosition` and `eraseDoodadRecordedPosition`.
- **UI**: Follow `AGENTS.md` Typography (`Verdana`, no `SetWindowFontScale`), ASCII-safe labels, and `ICON_FA_*` square toolbar button sizing in `BrushSettingsPanel.cpp`.

### 4. Ordered Implementation Steps

1. **Modifiers & `BrushController` variation lifecycle** (`brush-core.md` prerequisite):
   - `ImguiMapEditor/Brushes/Core/IBrush.h`: add `constexpr uint32_t Shift = 0x0001;` under `namespace Modifiers` (matches `GLFW_MOD_SHIFT`). Add helper `[[nodiscard]] inline bool isForcePlace(uint32_t mods) { return (mods & (Modifiers::Alt | Modifiers::Shift)) != 0; }`.
   - `ImguiMapEditor/Brushes/BrushController.h` (`line 399`): change `int variation_ = -1;` to `int variation_ = 0;`. Add `void refreshPreviewOnly();` (updates/regenerates active provider without firing `onBrushActivated_()`).
   - `ImguiMapEditor/Brushes/BrushController.cpp` (`lines 96-100`): for `BrushType::Doodad`, restore `variation_ = static_cast<int>(doodad->getVariation());` (clamped if needed) instead of overwriting with global `variation_`. For all brushes, clamp `< 0` to `0` (not `maxVar - 1`).
   - `ImguiMapEditor/Brushes/BrushVariationOps.cpp` (`lines 121-164`): replace `refreshCurrentBrush()` calls in `cycleBrushVariation`, `setBrushVariation`, and `setBrushThickness` with `refreshPreviewOnly()` (or `previewService_->regenerate()` / `updateParameters()`). Keep `Z`/`X` wrapping in `[0, maxVariation - 1]` OR decide with `brush-core.md` whether `Z` clamps at `0` like Redux.

2. **Doodad variant indexing (`getTotalVariants` / `getVariant`)**:
   - `ImguiMapEditor/Brushes/Types/DoodadBrush.h` / `.cpp`:
     - Add `struct DoodadVariantRef { const SingleItem *single = nullptr; const CompositeItem *composite = nullptr; size_t alternativeIndex = 0; };`.
     - Add `[[nodiscard]] size_t getTotalVariants() const;` and `[[nodiscard]] DoodadVariantRef getVariant(size_t index) const;` (flattening singles then composites across all alternatives, modulo `total`).
     - Update `DoodadBrush::getMaxVariation()` to return `oneSize_ ? getTotalVariants() : std::max(alternatives_.size(), getTotalVariants())` (or return `getTotalVariants()` in single-tile/non-scatter mode — pass `isSingleTile` query or always expose `getTotalVariants()` when single-tile/one-size and `alternatives_.size()` in multi-tile scatter, keeping `DoodadContextSmoke.cpp:49,55` updated deliberately!). Document exact contract clearly in `DoodadBrush.h`.
   - `ImguiMapEditor/Brushes/Types/DoodadPlacementPlanner.cpp` (`lines 242-259`): in non-scatter mode (`oneSize || anchors.size() == 1`), use `brush.getVariant(preferredVariation)` deterministically (so `chance="0"` items are selectable via `Z`/`X` and `one_size` matches Redux `doodad_preview_manager.cpp:139-156`).

3. **Fix `on_blocking`, `on_duplicate`, void/empty blocking, and floor bounds**:
   - `ImguiMapEditor/Brushes/Types/BrushUtils.h` / `.cpp` (`lines 67-83`): add `bool tileIsBlockingForDoodad(const Domain::Tile *tile);` returning `true` if `!tile || (!tile->hasGround() && tile->getItemCount() == 0)` OR `tileHasBlockingContents(tile)` (leaving existing `tileHasBlockingContents` intact for non-doodad callers unless audited). Decide/document `BlockPathfinder | FullTile` retention vs `Unpassable`-only parity.
   - `ImguiMapEditor/Brushes/Types/DoodadPlacementPlanner.cpp`:
     - `absolutePosition()` (`lines 47-51`): add helper `bool isValidFloor(int32_t z)` checking `z >= Config::MIN_FLOOR && z <= Config::MAX_FLOOR`; skip out-of-range composite tiles cleanly in `buildPlan` (and `applyPlacementPlan`) with a new `PlacementSkipReason::OutOfBounds` enum value.
     - `buildPlan()` (`lines 172-179`): check `!request.forcePlace && !request.brush.onBlocking_ && Types::tileIsBlockingForDoodad(targetTile)` and `!request.forcePlace && !request.brush.onDuplicate_ && request.brush.tileHasOwnItem(targetTile)`.
   - `ImguiMapEditor/Brushes/BrushStroke.cpp` (`line 351`): replace hardcoded `true` with `const bool forcePlace = Modifiers::isForcePlace(modifiers);`.
   - `ImguiMapEditor/Brushes/Types/DoodadBrush.cpp` (`lines 108, 247`):
     - `DoodadBrush::draw`: pass `ctx.forcePlace` (not `true`).
     - `DoodadBrush::buildPreviewTiles`: add `bool forcePlace = false` parameter (default `false`) and forward it instead of `true`.

4. **Custom thickness modifier, `RANDOMIZE_DOODADS`, and `DOODAD_BRUSH_ERASE_LIKE`**:
   - `ImguiMapEditor/Services/BrushSettingsService.h` / `.cpp`:
     - Add transient `bool useCustomThickness_ = false; float customThicknessMod_ = 1.0f;` with getters/setters (`setUseCustomThickness`, `setCustomThicknessMod`, `getEffectiveThickness(float brushDefault)`).
     - Add persisted `bool randomizeDoodads_ = false;` (`"brush.randomize_doodads"`) and `bool doodadEraseLike_ = false;` (`"brush.doodad_erase_like"`), or confirm default `true` vs Redux `false` in `eraser-brush.md`.
   - `ImguiMapEditor/Brushes/Types/DoodadBrush.h`: default `float thickness_ = 0.0f;` (matching Redux `0/0`) and add `int thicknessNumerator_ = 0; int thicknessDenominator_ = 0;` (or store ratio and treat `<= 0` as "place 1 object"). Keep `getEffectiveThickness()` reading `brushSettings` custom mod if enabled, else XML default.
   - `ImguiMapEditor/Brushes/BrushVariationOps.cpp` (`lines 152-164`): `setBrushThickness(float)` updates `brushSettingsService_->setCustomThicknessMod(clamp(t, 0.01f, 1.0f))` + `setUseCustomThickness(true)` instead of mutating `doodadBrush->thickness_`.
   - `ImguiMapEditor/UI/Panels/BrushSettingsPanel.cpp` (`lines 279-305`): reset button calls `service_->setUseCustomThickness(false)` and displays effective thickness (brush XML default when custom off). Add `ImGui::Checkbox("Randomize Doodads", &randomizeDoodads)` gated on `BrushType::Doodad` (and tooltip).
   - `ImguiMapEditor/Brushes/BrushStroke.cpp` (`lines 377-379`): call `previewService_->regenerate()` after stamp only if `brushSettingsService_ && brushSettingsService_->getRandomizeDoodads()`.
   - `ImguiMapEditor/Brushes/BrushStroke.cpp` (`line 395`): pass `.matchingBrushOnly = brushSettingsService_ && brushSettingsService_->getDoodadEraseLike()`.

5. **Preview invalidation & commit/erase seed parity**:
   - `ImguiMapEditor/Services/Preview/IPreviewProvider.h`: add optional virtual `void updateModifiers([[maybe_unused]] uint32_t modifiers) {}` (default no-op).
   - `ImguiMapEditor/Services/Preview/DoodadBrushPreviewProvider.h` / `.cpp`: track `lastThickness_`, `lastUseCustomThickness_`, `lastForcePlace_`; include them in `checkSettingsChanged()`. Pass `lastForcePlace_` into `brush_.buildPreviewTiles(...)` so preview matches `Alt`/`Shift` commit 1-to-1. Call `previewService_->updateModifiers(mods)` from `MapPanel` / `MapInputController` when modifier state changes (or poll current mods in `BrushController::paintDoodadRecordedPosition`).
   - `ImguiMapEditor/Brushes/BrushStroke.cpp` (`lines 400-405`): read `previewService_->getCurrentSeed()` before falling back to `DoodadPlacementPlanner::buildSeed(...)` (or explicitly decide to use brush footprint for Ctrl+erase to match Redux `drawing_controller.cpp:119-122`; keep stamp-erase only if documented as intentional UX).

6. **Split `DoodadBrush.cpp` (stay `<= 500` lines), fix `redo_borders`, duplicate walls, and erase batching**:
   - Move `applyPlacementPlan`, `rebuildBrushesAtPosition`, and `shouldEraseDoodadItem` into `ImguiMapEditor/Brushes/Types/DoodadBrushApplyOps.cpp` and add it to `ImguiMapEditor/CMakeLists.txt`.
   - `applyPlacementPlan`:
     - Gate `removeOptionalBorder_` clear on `redoBorders_`.
     - Replace `ownerBrushId` duplicate-wall check (`DoodadBrush.cpp:433-450`) with `WallBrush` lookup via `registry_.getBrushesForItem(existing->getServerId())` checking if the same `WallBrush` owns both placed and existing wall items (matches Redux `cleanWalls`).
     - Gate `redoBorders_` rebuilds on `!ctx.brushSettings || ctx.brushSettings->getAutoBorder()`.
   - `eraseDoodadRecordedPosition` (`BrushStroke.cpp:419-430`): add `DoodadBrush::applyErasePlan(map, plan, options)` that removes items across *all* `plan.positions` first, then executes `buildDoodadRedoBorderPositions(plan.redoTouches)` once (gated on `getAutoBorder()` and matching Redux unconditional erase reborder if `getAutoBorder()` is true).
   - `continueDoodadLikeStroke` (`BrushStrokeModes.cpp:214-237`): guard each Bresenham step with `if (paintedPositions_.contains(key)) continue;`.

7. **XML helper cleanup & parity (`data-and-xml.md`)**:
   - `ImguiMapEditor/IO/DoodadXmlHelper.cpp`: remove duplicate `parseThicknessValue` and reuse `IO/BrushXmlReaderHelpers.h:51-79`. Parse `subtype` on composite `<tile><item>` nodes (`line 202`). Support appending direct root `<item>`/`<composite>` into `alternatives.back()` when `<alternate>` nodes also exist (`lines 281-301`). Optionally align composite offset range to `[-0x7FFF, 0x7FFF]` / `[-7, 7]` (`line 175`).
   - Update `docs/doodad-brush-rme-parity-report.md` after implementation lands so stale claims are eliminated.

8. **`Z`/`X` vs `R` hotkey unification (`brush-core.md`)**:
   - Defer final decision to `brush-core.md`: either (a) match Redux `Z`/`X` priority (`rotateSelection` CCW/CW -> non-empty selection noop -> drawing variation -> hover rotate) in `HotkeyController.cpp`, keeping `R` as alias, or (b) document ImGui's split `Z`/`X` + `R` bindings as intentional divergence while still adding hover-item fallback to `R`.

### 5. Data / XML Updates

- **No edits required to existing `data/` XMLs**: all 11,311 ImGui doodad definitions have valid `chance`, `thickness` (`num/den`), `dx,dy in [-16, 16]`, `dz in [-5, 1]`, and no mixed `<alternate>` + root children.
- **If importing Redux `1525-CrystalServer/brushes/brushes.xml`**: ensure `DoodadXmlHelper` / `BrushXmlReader` handles client `lookid` without `server_lookid` (186 brushes in Redux).

### 6. Verification & Test Plan

Run architecture guard and standalone CTest targets (headless):
```powershell
python tools/check_arch.py
.\tools\build.ps1 DoodadXmlSmoke -Test
.\tools\build.ps1 DoodadPlanningSmoke -Test
.\tools\build.ps1 DoodadBorderSmoke -Test
.\tools\build.ps1 DoodadContextSmoke -Test
.\tools\build.ps1 DoodadPreviewSmoke -Test
.\tools\build.ps1 BrushSmoke -Test
```
(If touching `BrushSettingsPanel` / `BrushToolOptionsModel`, also run `.\tools\build.ps1 BrushSettingsTests -Test` on a GL-capable machine; CI skips `-LE gl` on Windows.)

Concrete `require(...)` cases to add:
- **`DoodadPlanningSmoke.cpp`**:
  - `on_blocking="false"` skips blocking tile AND void/empty tile when `forcePlace == false`, and places when `forcePlace == true` (`Alt` or `Shift`).
  - `on_duplicate="false"` skips duplicate own item when `forcePlace == false`, and places when `forcePlace == true`.
  - Composite with `dz = -1` placed at `z = 0` skips the `z = -1` tile (`PlacementSkipReason::OutOfBounds`) and keeps valid `z = 0` tiles.
  - Non-scatter (`one_size` or 1x1) returns exact variant for `preferredVariation = 0, 1, 2` including a `chance="0"` item.
  - Omitted `thickness` defaults to `0.0f` and scatters `1` object (not `area..2*area`).
  - Custom thickness modifier in `BrushSettingsService` overrides effective density without mutating `brush.getThickness()`, and disabling custom thickness restores XML default.
- **`DoodadBorderSmoke.cpp`**:
  - Replace the empty assertions at `lines 88-95` with actual state checks: attach a real `GroundBrush` + border rules and `WallBrush` + alignment items on adjacent tiles, assert `undraw` / `applyErasePlan` mutates ground border and wall alignment items as expected, assert `TableBrush` item is untouched, assert `getAutoBorder() == false` skips redo-border mutation, and assert composite wall placement replaces an existing wall from the same `WallBrush` (different `serverId`).
- **`DoodadContextSmoke.cpp`**:
  - First `controller.setBrush(&twoAltDoodad)` selects variation `0` (not `1`).
  - Switching away and back restores `twoAltDoodad`'s per-brush `activeVariation_`.
  - `cycleBrushVariation(1)` on a single-alt 4-item doodad cycles across items without clearing an active map selection (`onBrushActivated_` counter stays `0`).
- **`DoodadPreviewSmoke.cpp`**:
  - Preview and commit produce identical tile layouts with `Alt`/`Shift` toggling `on_blocking` and `on_duplicate`.
  - With `randomizeDoodads == false`, `applyBrush` preserves `previewService.getCurrentSeed()`; with `true`, seed changes post-stamp.
  - Changing custom thickness mod triggers preview regeneration via `checkSettingsChanged()`.
  - `eraseDoodadRecordedPosition` reuses `previewService.getCurrentSeed()` (if stamp-erase is retained).
- **`DoodadXmlSmoke.cpp`**:
  - Composite `<tile><item id="100" subtype="3"/></tile>` preserves `subtype == 3`.
  - Mixed `<alternate>` + direct root `<item>` appends root into `alternatives.back()`.
  - Omitted `thickness` leaves `brush->getThickness() == 0.0f`.

### 7. Definition of Done

- [ ] `on_blocking` enforced in preview, `DoodadBrush::draw`, and `BrushController::paintDoodadRecordedPosition`; void/empty tiles match Redux blocking contract.
- [ ] `Modifiers::Shift | Modifiers::Alt` (`forcePlace`) bypasses both `on_blocking` and `on_duplicate`.
- [ ] `BrushController::variation_` initializes to `0`, restores per-brush doodad variation, and `Z`/`X` / thickness updates do not fire `onBrushActivated_()` or clear selection.
- [ ] Single-alt multi-item doodads and `chance="0"` items are cycleable in non-scatter / `one_size` mode via `getVariant(index)`.
- [ ] `thickness` uses non-mutating `BrushSettingsService` custom modifier, defaults to `0.0f` when omitted, and triggers preview regeneration.
- [ ] `RANDOMIZE_DOODADS` and `DOODAD_BRUSH_ERASE_LIKE` settings exist in `BrushSettingsService` and `Randomize Doodads` checkbox renders in `BrushSettingsPanel`.
- [ ] Composite `dz` respects `[MIN_FLOOR, MAX_FLOOR]`, duplicate walls clean by `WallBrush`, `redo_borders` honors `getAutoBorder()`, and erase runs redo-borders once after removing all stamp tiles.
- [ ] `DoodadXmlHelper.cpp` reuses `BrushXmlReaderHelpers.h::parseThicknessValue`, parses composite item `subtype`, and merges mixed `<alternate>` + root children.
- [ ] `DoodadBrush.cpp` split so every touched file is `<= 500` lines and registered in `ImguiMapEditor/CMakeLists.txt`.
- [ ] `python tools/check_arch.py` and all 6 targeted CTest suites (`DoodadXmlSmoke`, `DoodadPlanningSmoke`, `DoodadBorderSmoke`, `DoodadContextSmoke`, `DoodadPreviewSmoke`, `BrushSmoke`) pass with the new `require(...)` cases.
- [ ] `docs/doodad-brush-rme-parity-report.md` updated to remove stale claims.
