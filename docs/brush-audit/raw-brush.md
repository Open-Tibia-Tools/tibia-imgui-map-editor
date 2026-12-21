# RawBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Parity Verdict: Partial**

- Core `RawBrush` mechanics are implemented and smoke-tested in `ImguiMapEditor/Tests/BrushSmokeFeatures.h:4-181`: ground/normal/`AlwaysOnBottom` stack-order insertion, `RAW_LIKE_SIMONE` (`always_on_top_order == 2`) replacement with `Alt` stacking override, ground + stacked `undraw`, `ownsItem`, expanded square/circle/exact footprint painting, context menu `Select RAW`, and `Smart` pick fallback to RAW.
- Two **P0** correctness defects remain: (1) `Domain::Tile::addItem()` replaces `ground_` without syncing `extra_->ground_brush_id`, leaving stale GroundBrush metadata after raw ground painting; (2) `Types::createTypedItem()` and `BrushRegistry::createItem()` default/accept `uint16_t subtype = 1` instead of `std::optional<uint16_t>`, making `ItemFactory::create()`'s fluid container (`LIQUID_NONE`), splash (`LIQUID_WATER`), and `charges` defaults completely unreachable — and `BrushPreviewFactory` hardcodes `subtype = 1` for previews.
- Key **P1** parity gaps remain: `RawBrush::draw()` places typeless ghost items when `ItemDefinition` is missing, `TilesetXmlReader` silently drops 58 inverted `fromid > toid` ranges across `data/*/tilesets/raw/*.xml` (3 in `1098`) without existence/overflow validation, `raw_like_simone_` has no UI toggle (and defaults `false` when `ctx.brushSettings == nullptr`), `Shift+Drag` filled rectangle/circle painting is missing, `BrowseTileWindow` lacks a `Select RAW` button, and there is no `All items` RAW palette for items omitted from tileset XMLs.

### 2. How It Works in RME Redux

- **Class & interface** (`source/brushes/raw/raw_brush.h:27-53`, `source/brushes/raw/raw_brush.cpp:29-96`):
  - `RAWBrush` stores `ServerItemId item_id = 0`. `canDraw()` always returns `true` (`raw_brush.h:33-35`); `canDrag()` returns `true` (`raw_brush.h:39-41`).
  - `getLookID()` returns `definition.clientId()` (`raw_brush.cpp:38-43`); `getServerLookID()` returns `item_id` (`raw_brush.h:43-45`).
  - `getName()` formats `"{id} - {name} (Hook South)"`, `"{id} - {name} (Hook East)"`, or `"{id} - {name}{editorSuffix}"` (fallback `"Item {id}"`, or `"RAWBrush"` if no definition) (`raw_brush.cpp:49-65`).
  - `getRelatedItems()` pushes `item_id` if non-zero (`raw_brush.cpp:92-96`).
- **Placement & `RAW_LIKE_SIMONE`** (`raw_brush.cpp:77-90`):
  - Returns early if `!g_item_definitions.get(item_id)` (`raw_brush.cpp:78-81`).
  - Reads `bool b = parameter ? *reinterpret_cast<bool*>(parameter) : false;` (`raw_brush.cpp:83`).
  - When `g_settings.getInteger(Config::RAW_LIKE_SIMONE)` is truthy (default `true`, `source/app/settings.cpp:433`, UI checkbox at `source/app/preferences/editor_page.cpp:125,167`), `!b` (Alt not held), `ItemFlag::AlwaysOnBottom`, and `AlwaysOnTopOrder == 2`, erases all items on `tile->items` with `item->getTopOrder() == 2` (`raw_brush.cpp:84-88`, `source/game/item.h:360-362`).
  - Calls `tile->addItem(Item::Create(item_id))` (`raw_brush.cpp:89`).
- **Default item creation** (`source/game/item.cpp:39-76`):
  - `Item::Create(id, std::nullopt)` returns `nullptr` for id `0`, instantiates typed subclasses (`Depot`, `Container`, `Teleport`, `Door`, `Podium`), and when `!_subtype.has_value()` sets `LIQUID_NONE` for fluid containers, `LIQUID_WATER` for splashes, `Charges` attribute for charged items, or `1` otherwise.
- **Stack ordering & ground** (`source/map/tile.cpp:326-365`):
  - `Tile::addItem()` delegates `item->isGroundTile()` to `Tile::setGround()`, which replaces `tile->ground` directly (`Tile::getGroundBrush()` derives dynamically from `ground->getGroundBrush()`, `tile.cpp:461-468`, so there is no cached `ground_brush_id` to go stale).
  - `AlwaysOnBottom` items are inserted before normal items sorted ascending by `getTopOrder()`; equal orders append after existing items of the same order. Normal items append at `items.end()`.
- **Undraw** (`raw_brush.cpp:68-75`):
  - Clears `tile->ground = nullptr` if `ground->getID() == item_id` and erases all items in `tile->items` matching `item_id`.
- **Input, modifiers, shape fill & undo** (`source/rendering/ui/drawing_controller.cpp:54-403`, `source/editor/operations/draw_operations.cpp:434-497,604-624`):
  - Normal click/drag calls `BrushUtility::GetTilesToDraw(..., &tilestodraw, nullptr)` using `BrushFootprint` (square/circle/exact, axis clamped `[0|1, 15]`, `source/brushes/brush_footprint.cpp:17-96`), then `editor.draw(tilestodraw, alt_down)` / `editor.undraw(tilestodraw, alt_down)` -> `DrawOperations::draw(editor, tilestodraw, alt, dodraw)` (`draw_operations.cpp:478-496`), which **does** pass `&alt` to `brush->draw()`.
  - `Shift+Click/Drag` enters `dragging_draw = true` because `RAWBrush::canDrag()` is `true` (`drawing_controller.cpp:59-60`). On release (`drawing_controller.cpp:326-399`), builds a filled square rectangle or filled circle and calls the 3-arg `editor.draw(tilestodraw, tilestoborder, alt_down)`. **Redux bug:** `draw_operations.cpp:612` calls `brush->draw(&editor.map, new_tile.get())` with `parameter = nullptr`, silently dropping `alt_down` on Shift+drag fills.
  - Undo uses `Action` / `Change` deep-copy tile snapshots (`draw_operations.cpp:447,482-492`).
- **Preview** (`source/rendering/drawers/overlays/brush_overlay_drawer.cpp:250-438,470-545`, `source/rendering/drawers/entities/item_drawer.cpp:259-281`):
  - Normal hover draws `DrawRawBrush()` at alpha `160` over `footprint.containsOffset(x, y)` with outer perimeter edges (`brush_overlay_drawer.cpp:526-543`).
  - `Shift+Drag` previews the full square (`240,245,255,180`) or circle (`160,160,160,160`) filled region (`brush_overlay_drawer.cpp:251-287,388-410`).
  - `ItemDrawer::DrawRawBrush()` classifies technical items via `TechnicalItemRegistry::Classify()` (`item_drawer.cpp:266-273`) and calculates live patterns via `PatternCalculator::Calculate()` (`item_drawer.cpp:278`).
- **Picking & UI integration**:
  - Context menu `Select RAW` (`source/ui/context_menu_presentation.cpp:38-39`, `source/ui/context_menu_item_facts.cpp:37`, `source/ui/tile_context_actions.cpp:123-125`, `source/ui/item_context_actions.cpp:64-66`) calls `BrushSelector::SelectRAWBrush(selection)` (`source/rendering/ui/brush_selector.cpp:50-65`), preserving brush size state.
  - `BrowseTileWindow` provides an explicit `"Select RAW"` button (`source/ui/browse_tile_window.cpp:172,206,228-231`).
  - `Ctrl+Alt+Click` smart pick (`source/rendering/ui/selection_controller.cpp:90-106`, `brush_selector.cpp:298-318`) picks a visible creature brush if present, otherwise falls directly back to `tile->getTopItem()->getRAWBrush()`.
  - `Collection` pick checks `RAWBrush::hasCollection()` without requiring `visibleInPalette()` (`brush_selector.cpp:234-238`, `source/game/item.cpp:322`).
- **Registration & Palette** (`source/game/materials.cpp:264-282,345-374`, `source/palette/all_items/all_items_palette.cpp:104-124`, `source/app/managers/version_manager.cpp:165`):
  - `Materials::ensureRawBrush(id)` lazily creates and caches `RAWBrush`, sets `ItemFlag::HasRaw`, and registers in `g_brushes`. `ensureAllRawBrushes()` runs at version load for all IDs `>= 100`.
  - `AllItemsPalette` exposes every `g_item_definitions.allIds()` entry `>= 100` in a virtualized grid/list with search/sort/indicators.
  - `loadTilesetItemEntry()` swaps inverted `fromid > toid` ranges with warning, rejects `toid > 65535`, skips IDs missing from `g_item_definitions`, and flags brushes visible (`materials.cpp:345-374`).
  - Find Item (`source/ui/dialogs/find_dialog.cpp:215-249`) searches non-RAW brushes first, then falls back to all `g_item_definitions.allIds()` `>= 100` matching name, server ID, or client ID, lazily calling `ensureRawBrush()`.

### 3. How It Works in Tibia ImGui

- **Class & interface** (`ImguiMapEditor/Brushes/Types/RawBrush.h:21-66`, `RawBrush.cpp:10-80`, `Brushes/Core/IBrush.h:188-280`):
  - `RawBrush` inherits `BrushBase` with `name = "RAW:" + std::to_string(itemId)`, `lookId = itemId`, `draggable = true` (`RawBrush.cpp:10-16`). `getName()` staying `"RAW:<id>"` is an explicit contract tested in `Tests/PaletteGridModelTests.cpp:139`.
  - `getType()` returns `BrushType::Raw`; `getPreviewItemId()` returns `itemId_` (`RawBrush.h:33-34`); `canDraw()` inherits `IBrush::canDraw()` returning `true` (`IBrush.h:188-191`); `ownsItem()` compares `item->getServerId() == itemId_` (`RawBrush.cpp:69-74`); `collectOwnedItemIds()` appends `itemId_` if non-zero (`RawBrush.cpp:76-80`).
  - Holds non-owning cached `const Domain::ItemType* cachedType_`, refreshed when `BrushRegistry::setClientDataService()` runs (`Brushes/BrushRegistry.cpp:141-149`).
- **Placement & `rawLikeSimone`** (`RawBrush.cpp:18-47`):
  - Calls `Types::createTypedItem(ctx, static_cast<uint16_t>(itemId_))` (`RawBrush.cpp:26`), which defaults `uint16_t subtype = 1` (`Brushes/Types/BrushUtils.h:13-15`, `BrushUtils.cpp:12-29`) and calls `BrushRegistry::createItem(uint16_t, uint16_t)` (`BrushRegistry.cpp:435-440`) -> `Services::ItemFactory::create(itemId, type, std::optional<uint16_t>(1))` (`Services/ItemFactory.cpp:7-36`).
  - If `createTypedItem()` returns null, falls back to bare `std::make_unique<Domain::Item>(itemId_)` (`RawBrush.cpp:27-29`). Never returns early on missing `ItemDefinition`.
  - `rawLikeSimone` reads `ctx.brushSettings ? ctx.brushSettings->getRawLikeSimone() : false` (`RawBrush.cpp:35`) — note `BrushSettingsService::raw_like_simone_` defaults to `true` (`Services/BrushSettingsService.h:137`, persisted under `"brush.raw_like_simone"` at `BrushSettingsService.cpp:22,384,404`), and no UI control exposes it.
  - When `rawLikeSimone && !altPressed && type && type->isOnBottom() && type->alwaysOnTopOrder() == 2`, removes existing items where `existingItem->getType() && existingItem->getType()->alwaysOnTopOrder() == 2` (`RawBrush.cpp:38-42`).
  - Adds via `tile->addItem(std::move(item))` and calls `map.markChanged()` (`RawBrush.cpp:45-46`).
- **Stack ordering & ground bug** (`ImguiMapEditor/Domain/Tile.cpp:123-195`):
  - `Tile::addItem()` replaces `ground_` when `type && type->isGround()`, inserts `isOnBottom()` items sorted ascending by `alwaysOnTopOrder()`, and appends normal items (`Tile.cpp:168-195`).
  - **Bug:** Unlike `Tile::setGround()` (`Tile.cpp:131-133`), `Tile::addItem()` lines 175-177 do **not** call `setGroundBrushId(...)`, leaving any prior `GroundBrush` ID in `extra_->ground_brush_id` intact.
- **Undraw** (`RawBrush.cpp:49-67`):
  - Clears `tile->removeGround()` if `ownsItem(tile->getGround())`, removes matching items from `items_` via `tile->removeItemsIf(...)`, and unconditionally calls `map.markChanged()` (`RawBrush.cpp:57-66`).
- **Stroke, modifiers & history** (`Controllers/MapInputController.cpp:151-179,234-266`, `Brushes/BrushStroke.cpp:89-139,190-195,221-326`, `Brushes/BrushStrokeModes.cpp:20-102`, `Brushes/BrushVariationOps.cpp:13-111`):
  - `BrushController::getActionFamily()` classifies `BrushType::Raw` as `BrushActionFamily::GroundLike` (`BrushStroke.cpp:118-119`), so `getBrushPositionsForCenter()` returns full expanded footprint positions (`BrushSettingsService`, square/circle/exact, axis clamped `[0|1, 15]`, `Services/BrushSettingsService.h:38-40`).
  - `Ctrl` sets `erase_mode = true` (`MapInputController.cpp:169,240`). `Alt` (`GLFW_MOD_ALT == 0x0004` == `Brushes::Modifiers::Alt`, `IBrush.h:108`) disables `rawLikeSimone` replacement on both single-click and drag strokes.
  - `Shift` has no shape-fill drag mode when a brush is active; dragging always Bresenham-smears `continueGroundLikeStroke()` (`BrushStrokeModes.cpp:76-102`).
  - `AutoborderEngine::plan()` returns `PlannedMutationResult::Unsupported` for `RawBrush`; fallback paths in `BrushStroke.cpp:239,280,323` and `BrushStrokeModes.cpp:58` call `historyManager_->recordTileAndNeighborsBefore(map_, pos)` and capture AFTER states via `HistoryManager::endOperation()`.
  - `eraseBrush()` (`BrushVariationOps.cpp:75-78`) returns `false` early if the center tile `map_->getTile(pos)` is null, even when brush size > 1 covers existing neighbor tiles.
- **Preview** (`Services/Preview/BrushPreviewFactory.cpp:49-56`, `Services/Preview/RawBrushPreviewProvider.h:22-59`, `RawBrushPreviewProvider.cpp:10-120`, `Presentation/Overlays/PreviewOverlay.cpp:244-315`):
  - `BrushPreviewFactory::createProvider()` instantiates `RawBrushPreviewProvider(rawBrush->getItemId(), 1, settings)` with hardcoded `subtype = 1` (`BrushPreviewFactory.cpp:54`).
  - `RawBrushPreviewProvider` builds ghost preview tiles for all `brushSettings_->getBrushOffsets()` and detects offset changes lazily in `checkSettingsChanged()` (`RawBrushPreviewProvider.cpp:61-79,95-119`). Contains unused helper `buildPreviewOffsets()` (`RawBrushPreviewProvider.cpp:20-45`).
  - `PreviewOverlay::renderItem()` sets `pctx.has_subtype = true; pctx.subtype = static_cast<uint16_t>(item.subtype);` (`PreviewOverlay.cpp:280-281`) and resolves live `hook_south` / `hook_east` on existing map tiles for hangables (`PreviewOverlay.cpp:283-305`).
- **Picking, registry & UI integration**:
  - `BrushRegistry::getOrCreateRAWBrush(itemId)` caches `unique_ptr<RawBrush>` in `raw_brushes_`, registers `item_bindings_` (preferring non-RAW brushes when both exist, `BrushRegistry.cpp:161-166`), and does not bump `brush_mutation_epoch_` (`BrushRegistry.cpp:119-139`).
  - `MapContextMenuItems.cpp:144` exposes `Select RAW` (`BrushPickMode::Raw`), wired through `CallbackMediator.cpp:57,246-270` -> `BrushController::selectBrushFromTile()` -> `BrushResolutionDispatch.cpp:23-24` -> `BrushResolutionOps.cpp:131-156`. Toast prints `"Selected brush: " + brush->getName()` (`"RAW:<id>"`, `MapContextMenuItems.cpp:172`, `CallbackMediator.cpp:269`).
  - `Ctrl+Alt+Click` (`MapInputController.cpp:152-164`) runs `BrushPickMode::Smart`, which checks creature, spawn, waypoint, house exit, house, Wall/Doodad/Table/Carpet, Door, `resolveBrushForTile()`, OptionalBorder, and flags before falling back to `selectRawBrush()` (`BrushResolutionDispatch.cpp:155-295`).
  - `BrowseTileWindow.cpp` and `UI/Windows/BrowseTile/ItemsListRenderer.cpp:136-228` only render Move Up, Move Down, and Delete toolbar buttons — no `Select RAW`.
  - `IO/TilesetXmlReader.cpp:150-168` creates RAW brushes for `<item id/fromid/toid>`, flags visible/collection, but does not swap inverted ranges, validate `ItemDefinitionStore` existence, or guard `toId > 65535`.
  - Palette UI formats display labels via `PaletteGridFilter.cpp:295-327` and tooltip titles via `BrushTooltipCollector.cpp:335-342,398-407`. No `All items` palette exists in `PaletteWindowManager` / `data/1098/palettes.xml`.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| Single-item placement (`draw`) | `raw_brush.cpp:77-90` | `RawBrush.cpp:18-47` | Partial (no missing-def guard; subtype bug) | P0 / P1 |
| Ground slot replacement | `tile.cpp:342-346` (no stale brush ID) | `Tile.cpp:175-177` (leaves stale `ground_brush_id`) | Bug | P0 |
| `AlwaysOnBottom` + `top_order` sort | `tile.cpp:350-361` | `Tile.cpp:178-190` | Full | — |
| `RAW_LIKE_SIMONE` order-2 replace | `raw_brush.cpp:84-88`, default `true` | `RawBrush.cpp:35-42`, default `true` in service / `false` fallback | Partial (no UI toggle; fallback mismatch; untyped existing item miss) | P1 / P2 |
| `Alt` modifier disables replace | `draw_operations.cpp:484,491` (broken on Shift+drag `612`) | `RawBrush.cpp:36-38`, `MapInputController.cpp:168` | Full (ImGui better) | Intentional Divergence |
| `canDraw` | Always `true` (`raw_brush.h:33-35`) | Always `true` (`IBrush.h:188-191`) | Full | — |
| Default subtype (fluid/splash/charges) | `item.cpp:58-70` (`LIQUID_NONE`/`LIQUID_WATER`/`charges`) | `BrushUtils.h:15` + `BrushRegistry.h:86` pass `1`, bypassing `ItemFactory.cpp:15-25` | Bug | P0 |
| `undraw` (ground + stacked items) | `raw_brush.cpp:68-75` | `RawBrush.cpp:49-67` (unconditional `markChanged`) | Partial (minor no-op dirtying; multi-tile null-center bug) | P1 / P2 |
| Brush size / shape / exact footprint | `brush_footprint.cpp:17-96`, `[0\|1..15]` | `BrushSettingsService.h:38-40`, `BrushStroke.cpp:194-195` | Full | — |
| `Ctrl` erase modifier | `drawing_controller.cpp:190-191,267-268` | `MapInputController.cpp:169,240` | Full | — |
| `Shift+Drag` filled rect/circle | `drawing_controller.cpp:59,326-399` | Missing (always Bresenham smear) | Missing | P1 |
| Ghost preview & footprint regen | `brush_overlay_drawer.cpp:526-543` | `RawBrushPreviewProvider.cpp:61-119`, `PreviewOverlay.cpp:244-315` | Partial (hardcoded `subtype = 1`; dead helper; no tech indicators) | P0 / P2 |
| `Shift+Drag` preview | `brush_overlay_drawer.cpp:251-287,388-410` | Missing | Missing | P1 |
| Context menu `Select RAW` | `brush_selector.cpp:50-65`, `tile_context_actions.cpp:123-125` | `MapContextMenuItems.cpp:144`, `BrushResolutionOps.cpp:131-156` | High (toast prints `RAW:<id>`) | P2 |
| `BrowseTileWindow` `Select RAW` button | `browse_tile_window.cpp:172,206,228-231` | Missing (`ItemsListRenderer.cpp:136-228`) | Missing | P1 |
| `Ctrl+Alt+Click` smart pick | Creature or top item RAW (`selection_controller.cpp:90-106`) | Domain brushes first, then RAW fallback (`BrushResolutionDispatch.cpp:155-295`) | Divergent (ImGui arguably richer) | Intentional Divergence |
| `Collection` pick includes RAW | `brush_selector.cpp:234-238`, `item.cpp:322` | `BrushResolutionOps.cpp:275-296` | Full | — |
| `TilesetXmlReader` `<item>` loading | Swaps inverted, checks max 65535 & def exists (`materials.cpp:345-374`) | Drops inverted, no max/def checks (`TilesetXmlReader.cpp:150-168`) | Bug | P1 |
| `All items` RAW palette | `all_items_palette.cpp:104-124`, `ensureAllRawBrushes()` | Missing | Missing | P1 |
| Display name formatting | `raw_brush.cpp:49-65` | Internal `"RAW:<id>"` + UI formatting (`PaletteGridFilter.cpp:320-321`, `BrushTooltipCollector.cpp:335-342`) | Full (ImGui separation better) | Intentional Divergence |
| Undo / Redo history | `Action` / `Change` deep copies | LZ4 `HistoryManager` (extra neighbor snapshots for RAW) | High (extra neighbor capture) | P2 |
| `RAW_LIKE_SIMONE` preference UI | `editor_page.cpp:125,167` | Missing in `BrushSettingsPanel.cpp` / dialogs | Missing | P1 |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Alt-stacking works consistently across every draw path**: `RawBrush::draw()` always reads `(ctx.modifiers & Modifiers::Alt) != 0` (`RawBrush.cpp:36-38`), whereas Redux drops `alt` on Shift+drag fills (`draw_operations.cpp:612`).
- **Explicit DI, RAII, and zero globals**: `RawBrush`, `BrushRegistry`, `BrushController`, `BrushSettingsService`, and `RawBrushPreviewProvider` take injected references/pointers with `std::unique_ptr` ownership — zero `g_gui`, `g_brushes`, `g_settings`, `g_item_definitions`, or `g_materials` globals.
- **Clean internal ID vs UI label split**: `RawBrush::getName()` stays stable `"RAW:<id>"` (verified by `Tests/PaletteGridModelTests.cpp:139`), while `PaletteGridFilter.cpp:295-327` and `BrushTooltipCollector.cpp:335-342` format RME-style `"{id} - {name}{suffix}"` without mutating brush identity keys.
- **Hook-aware hangable preview**: `PreviewOverlay.cpp:283-305` inspects `hookSouth()` / `hookEast()` on existing map tiles when previewing hangable RAW items.
- **Domain-first `Smart` pick with RAW fallback**: `BrushResolutionDispatch.cpp:155-295` resolves domain brushes (ground, wall, doodad, door, house, zone, etc.) before falling back to `selectRawBrush()`.
- **LZ4-compressed undo snapshots & `PreviewService` abstraction**: Lower memory footprint and strict separation from rendering/UI layers.
- **Unified `BrushSettingsService` footprint math**: Supports square, circle, exact, and asymmetric axes cleanly across both `BrushController` and `RawBrushPreviewProvider`.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **P0 — Stale `ground_brush_id` on `Tile::addItem()` ground replacement** (`Domain/Tile.cpp:175-177`):
  - `RawBrush::draw()` calls `tile->addItem()`. When the item has `ItemGroup::Ground`, `Tile::addItem()` overwrites `ground_` without updating `extra_->ground_brush_id`, unlike `Tile::setGround()` (`Tile.cpp:131-133`). Subsequent `GroundBrush::resolveGroundBrush()` (`GroundBrush.cpp:65-67`) and `BrushController::selectGroundBrush()` (`BrushResolutionOps.cpp:118`) return the old `GroundBrush`, corrupting auto-bordering and `Select Groundbrush`.
- **P0 — Hardcoded `subtype = 1` bypasses `ItemFactory::create()` defaults in placement and preview** (`Brushes/Types/BrushUtils.h:15`, `BrushUtils.cpp:12-29`, `Brushes/BrushRegistry.h:85-86`, `BrushRegistry.cpp:435-440`, `Brushes/Types/RawBrush.cpp:26`, `Services/Preview/BrushPreviewFactory.cpp:54`):
  - `ItemFactory::create()` (`Services/ItemFactory.cpp:13-25`) only applies `LIQUID_NONE` (fluid containers), `LIQUID_WATER` (splashes), and `type->charges` when `subtype == std::nullopt`. Passing `uint16_t subtype = 1` causes RAW-placed fluid containers to spawn filled with water (`1`) instead of empty (`0`), charged items to get `charges = 0`, and `RawBrushPreviewProvider` to preview fluid containers as blue water (`PreviewOverlay.cpp:280-281` sets `has_subtype = true`).
- **P1 — `RawBrush::draw()` places typeless items when `ItemDefinition` is missing** (`RawBrush.cpp:26-32`):
  - Redux returns early if `!definition` (`raw_brush.cpp:78-81`). ImGui constructs a bare `Domain::Item(itemId_)` and adds it to the tile.
- **P1 — `TilesetXmlReader` silently drops inverted ranges and omits ID validation** (`IO/TilesetXmlReader.cpp:150-168`):
  - Does not swap `fromid > toid` (drops 3 ranges in `data/1098/tilesets/raw/`, 58 across `data/*/tilesets/raw/*.xml`), does not reject `toid > 65535` (silent `uint16_t` truncation), and does not skip IDs absent from `ItemDefinitionStore` (unlike Redux `materials.cpp:353-367`).
- **P1 — No UI toggle for `raw_like_simone_` and inconsistent null-settings fallback** (`Services/BrushSettingsService.h:105-106,137`, `UI/Panels/BrushSettingsPanel.cpp:262-370`, `RawBrush.cpp:35`):
  - `BrushSettingsService` persists `brush.raw_like_simone` (default `true`), but zero UI files expose it, and `RawBrush.cpp:35` falls back to `false` when `ctx.brushSettings == nullptr`.
- **P1 — Missing `Shift+Drag` filled rectangle/circle shape drawing and preview** (`Controllers/MapInputController.cpp:234-266`, `Brushes/BrushStrokeModes.cpp:76-102`, `Services/Preview/RawBrushPreviewProvider.cpp`):
  - Redux uses `RAWBrush::canDrag()` + `dragging_draw` to draw and preview filled rectangles/circles (`drawing_controller.cpp:59,326-399`, `brush_overlay_drawer.cpp:251-287,388-410`). ImGui only supports Bresenham drag-smear.
- **P1 — Missing `Select RAW` button in `BrowseTileWindow`** (`UI/Windows/BrowseTile/ItemsListRenderer.cpp:136-228` vs Redux `source/ui/browse_tile_window.cpp:172,206,228-231`):
  - Users inspecting a tile stack cannot switch directly to a row item's `RawBrush`.
- **P1 — Missing `All items` RAW palette** (vs Redux `source/palette/all_items/all_items_palette.cpp:104-124`, `source/game/materials.cpp:275-282`):
  - Items absent from curated tileset XMLs (or dropped by inverted ranges) cannot be browsed or searched inside a palette window.
- **P1 — `BrushController::eraseBrush()` early-returns on missing center tile** (`Brushes/BrushVariationOps.cpp:75-78`):
  - For brush size > 1, `Ctrl+Click` over an empty center tile returns `false` without erasing matching items on occupied neighbor tiles inside the footprint.
- **P2 — No-op `RawBrush::undraw()` marks map dirty and emits notifications** (`RawBrush.cpp:66`, `BrushStroke.cpp:322-325`, `BrushStrokeModes.cpp:54-61`):
  - Calls `map.markChanged()` unconditionally even when zero items matched `itemId_`, and `eraseRecordedPosition(s)` inserts into `paintedPositions_` and calls `notifyTilesMutated` even if nothing was removed.
- **P2 — Unnecessary neighbor snapshots for `RawBrush`** (`BrushStroke.cpp:239,280,323`, `BrushStrokeModes.cpp:58,172`):
  - Calls `recordTileAndNeighborsBefore(map_, pos)` even though `RawBrush` only mutates `pos`, multiplying LZ4 history snapshot work on large drag strokes.
- **P2 — Dead `buildPreviewOffsets()` helper** (`Services/Preview/RawBrushPreviewProvider.cpp:20-45`):
  - Defined in an anonymous namespace and never called (`buildPreview()` reads `getBrushOffsets()` directly at line 105).
- **P2 — `rawLikeSimone` skips existing items lacking cached `type_`** (`RawBrush.cpp:39-41`):
  - Only checks `existingItem->getType()` without falling back to `ctx.clientData->getItemTypeByServerId(...)`, whereas Redux resolves via `getDefinition()`.
- **P2 — Context menu toast / `ResolvedBrushSelection::displayName` polish** (`BrushResolutionOps.cpp:136,144,151`, `BrushResolutionDispatch.cpp:240`, `CallbackMediator.cpp:269`):
  - `displayName` is hardcoded `"RAW Item"`, while `CallbackMediator.cpp:269` ignores it and returns `brush->getName()` (`"RAW:<id>"`) for the toast.
- **P2 — Missing technical item preview indicators** (vs Redux `item_drawer.cpp:266-273`):
  - `RawBrushPreviewProvider` / `PreviewOverlay` do not render distinct visual markers for invisible/technical items.
- **P2 — `BrushRegistry::getOrCreateRAWBrush()` does not bump `brush_mutation_epoch_`** (`BrushRegistry.cpp:119-139`):
  - Inconsistent with `addBrush()` / `registerExternalBrush()` for cache invalidation observers.
- **P2 — Stale parity doc** (`ImguiMapEditor/docs/raw-brush-rme-parity-report.md`):
  - Lists `rawLikeSimone`, `removeGround()`, and `Smart` pick fallback as open gaps even though all three are implemented in current C++.
- **Intentional Divergence — ImGui Better**:
  - `RawBrush::getName()` stays `"RAW:<id>"` (UI formats display strings).
  - `Smart` pick resolves domain brushes before RAW fallback.
  - `Alt` stacking works on all draw paths (unlike Redux `draw_operations.cpp:612`).

### 7. Related data/ & XML Findings

- **1098 `palettes.xml` parity**: `data/1098/palettes.xml:58-94` and Redux `data/1098/palettes.xml:60-96` reference the exact same 33 RAW tileset includes (only the `Collection` palette differs: ImGui line 32 is empty `<tileset />` vs Redux line 33 `<include folder="tilesets/collections/" subfolders="true" />`).
- **1098 `tilesets/raw/` XML file parity**: Both repos contain 19 files with identical SHA-256 hashes (0 diffs).
- **Inverted `fromid > toid` ranges**: Scanning `data/1098/tilesets/{raw,items_and_raw,doodad_and_raw}/*.xml` (33 files, 1,928 `<item>` nodes, 1,523 ranges) found **0** `> 65535` overflows and **3 inverted ranges** (silently skipped by `TilesetXmlReader.cpp:152`):
  - `data/1098/tilesets/raw/Borders.xml:10`: `<item fromid="4514" toid="4225" />` — note line 19 is `<item fromid="4514" toid="4525" />`, so `4514..4225` is almost certainly a typo rather than a simple swap (likely intended `4214..4225` or similar). Swapping blindly would pull 290 IDs (`4225..4514`).
  - `data/1098/tilesets/raw/Borders.xml:76`: `<item fromid="3394" toid="3360" />`
  - `data/1098/tilesets/raw/Walls.xml:5`: `<item fromid="1205" toid="1202" />` (right below line 3 `<item fromid="1205" toid="1208" />`)
- **Cross-version scan**: **58 inverted `fromid > toid` ranges** exist across `data/*/tilesets/raw/*.xml` (including `1271`, `1281`, `1285`, `1286`, `1287`, etc.).

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

**Goals**
1. Fix `Tile::addItem()` so ground replacement always clears/syncs `ground_brush_id` (eliminating stale GroundBrush resolution after raw painting).
2. Fix `createTypedItem()` / `BrushRegistry::createItem()` / `RawBrush::draw()` / `BrushPreviewFactory` to pass `std::optional<uint16_t> subtype = std::nullopt`, restoring `ItemFactory::create()` defaults for fluids, splashes, and charged items in both placement and preview.
3. Guard `RawBrush::draw()` against missing `ItemDefinition`, fix `rawLikeSimone` fallback default to `true`, add `clientData` fallback when checking existing items' `alwaysOnTopOrder()`, and avoid spurious `map.markChanged()` / neighbor snapshots.
4. Harden `TilesetXmlReader` (`fromid > toid` handling with warning, `uint16_t` bounds check, `ItemDefinitionStore` check when available).
5. Add missing UX parity features: `raw_like_simone` checkbox in `BrushSettingsPanel` (gated to `BrushType::Raw`), `Select RAW` button in `BrowseTileWindow`, `All items` RAW palette (lazy on-demand creation without bloating startup), and `Shift+Drag` filled rectangle/circle painting + preview.
6. Fix `eraseBrush()` null-center early return for multi-tile footprints and remove dead `buildPreviewOffsets()`.

**Non-Goals**
- Do **not** change `RawBrush::getName()` from `"RAW:<id>"` (breaks `BrushRegistry` key expectations and `Tests/PaletteGridModelTests.cpp:139`).
- Do **not** change `Smart` pick to skip domain brushes (ImGui's domain-first resolution with RAW fallback is intentionally superior).
- Do **not** port Redux globals (`g_gui`, `g_brushes`, `g_settings`, `g_item_definitions`, `g_materials`) or wxWidgets code.
- Do **not** blindly modify `data/1098/tilesets/raw/Borders.xml:10` without verifying item IDs against `1098` OTB/DAT.

### 2. Cross-Plan Dependencies

- **GroundBrush**: `Domain::Tile::addItem()` ground replacement syncs `extra_->ground_brush_id` (affects any brush placing ground via `addItem()`). `GroundBrush::resolveGroundBrush()` already ignores non-`GroundBrush` IDs via `dynamic_cast`, so setting `ground_brush_id = ground_.getOwnerBrushId()` (matching `Tile::setGround()`) is safe.
- **WallBrush / TableBrush / CarpetBrush / DoodadBrush / GroundBrush**: Changing `Types::createTypedItem()` and `BrushRegistry::createItem()` subtype parameter from `uint16_t = 1` to `std::optional<uint16_t> = std::nullopt` is source-compatible with explicit callers (e.g., `DoodadBrush.cpp:418`) while fixing default subtype semantics for every caller that omits subtype. Verify `BrushSmoke`, `CarpetSmoke`, `WallBrushSmoke`, `AutoborderSmoke`, and `Doodad*Smoke` tests after editing.
- **Palette / Find Item / Collection**: Adding an `All items` RAW palette (and optionally reusing `BrushRegistry::getOrCreateRAWBrush()` from `AdvancedSearchDialog`) touches `PaletteWindowManager` / `TilesetXmlReader` and `UI/Helpers/BrushToolOptionsModel`.
- **Input / Preview**: `Shift+Drag` filled rectangle/circle painting modifies `MapInputController`, `BrushController` (new shape-drag state + preview), and `PreviewService` — coordinate with `GroundBrush` / `FlagBrush` / `OptionalBorderBrush` plans so shape-drag logic is shared rather than duplicated inside `RawBrush`.

### 3. Architecture & Layer Compliance

- Follow `AGENTS.md` layer boundaries strictly (zero `Rendering → UI/Presentation`, `Services → UI/Rendering`, `IO → Services`, `Domain → outer`, or `→ Application.h`):
  - `Domain/Tile.cpp`: pure domain state only.
  - `Brushes/Types/BrushUtils.{h,cpp}`, `RawBrush.cpp`, `BrushRegistry.{h,cpp}`, `BrushStroke*.cpp`, `BrushVariationOps.cpp`: no UI/ImGui includes.
  - `Services/Preview/BrushPreviewFactory.cpp`, `RawBrushPreviewProvider.cpp`: accept `const Domain::ItemType*` or `const ClientDataService*` — no UI includes.
  - `IO/TilesetXmlReader.{h,cpp}`: pass optional `const Domain::ItemDefinitionStore*` (Domain layer, **not** `Services::ClientDataService`!) to honor `IO → Services` ban.
  - `UI/Panels/BrushSettingsPanel.cpp`, `UI/Helpers/BrushToolOptionsModel.{h,cpp}`, `UI/Windows/BrowseTile/ItemsListRenderer.{h,cpp}`: UI calls controllers/services via existing callbacks.
- Keep every file `<= 500` lines (run `python tools/check_arch.py`).
- Add any new `.cpp` file explicitly to the matching `*_SOURCES` list in `ImguiMapEditor/CMakeLists.txt`.

### 4. Ordered Implementation Steps

1. **Fix `Tile::addItem()` stale `ground_brush_id` (P0)**
   - File: `ImguiMapEditor/Domain/Tile.cpp:175-177`.
   - Change the `if (is_ground)` branch to match `Tile::setGround()` (`Tile.cpp:131-133`):
     ```cpp
     if (is_ground) {
       ground_ = std::move(*item);
       has_ground_ = true;
       setGroundBrushId(ground_.getOwnerBrushId());
     }
     ```
   - Edge case: if a `RawBrush` places ground with `ownerBrushId != InvalidBrushId`, `GroundBrush::resolveGroundBrush()` sees a `RawBrush*`, `dynamic_cast<const GroundBrush*>` returns `nullptr`, and `selectGroundBrush()` cleanly ignores it (wait: check `BrushResolutionOps.cpp:118` — `selectBrushById(tile.getGroundBrushId(), BrushPickMode::Ground)` does **not** filter by `BrushType::Ground`! So add `if (selection && selection->brush && selection->brush->getType() == BrushType::Ground)` in `BrushResolutionOps.cpp:117-120`, OR set `setGroundBrushId(Brushes::InvalidBrushId)` in `Tile::addItem()`? Better: fix `Tile::addItem()` to mirror `Tile::setGround()`, AND guard `BrushResolutionOps.cpp:117-120` to require `BrushType::Ground`!).

2. **Restore `ItemFactory::create()` default subtype semantics (P0)**
   - Files:
     - `ImguiMapEditor/Brushes/BrushRegistry.h:85-86` & `BrushRegistry.cpp:435-440`: change `createItem(uint16_t itemId, uint16_t subtype = 1)` -> `createItem(uint16_t itemId, std::optional<uint16_t> subtype = std::nullopt)`.
     - `ImguiMapEditor/Brushes/Types/BrushUtils.h:13-15` & `BrushUtils.cpp:12-29`: change `createTypedItem(const DrawContext &ctx, uint16_t itemId, uint16_t subtype = 1)` -> `std::optional<uint16_t> subtype = std::nullopt`.
     - `ImguiMapEditor/Services/Preview/BrushPreviewFactory.cpp:50-56`: compute default preview subtype instead of hardcoding `1` (helper using `ItemType`: `isFluidContainer()` -> `Domain::LIQUID_NONE`, `isSplash()` -> `Domain::LIQUID_WATER`, else `1`; note `RawBrush::getCachedType()` is accessible here with no layer violation).
   - Edge case: verify `RawBrushPreviewProvider` preserves `0` (`LIQUID_NONE`) as a valid subtype so `PreviewOverlay.cpp:280-281` previews an empty container (`pattern = 0`).

3. **Harden `RawBrush::draw()` / `undraw()` and `BrushController` (P1/P2)**
   - File: `ImguiMapEditor/Brushes/Types/RawBrush.cpp:18-67`:
     - Resolve `type` before creating item (`ctx.clientData ? ctx.clientData->getItemTypeByServerId(itemId_) : cachedType_`, preferring `cachedType_` when `ctx.clientData == nullptr` for mock tests). If `!type`, return early (do not place typeless ghost items).
     - Change line 35 fallback: `const bool rawLikeSimone = ctx.brushSettings ? ctx.brushSettings->getRawLikeSimone() : true;`.
     - In `removeItemsIf` (lines 39-41), fall back to `ctx.clientData->getItemTypeByServerId(existingItem->getServerId())` if `!existingItem->getType()`.
     - In `undraw()` (lines 49-67), track `bool removed = false;` and call `map.markChanged()` only if ground or at least one item was removed.
   - File: `ImguiMapEditor/Brushes/BrushVariationOps.cpp:75-78`:
     - Move the `if (!tile) return false;` check to apply only when `getActionFamily()` is single-tile (`DoorLike`/`PointLike`) or let `eraseExpandedCenter()` check each tile in the footprint.
   - File: `ImguiMapEditor/Brushes/BrushStroke.cpp:239,280,323` & `BrushStrokeModes.cpp:58`:
     - For `BrushType::Raw`, call `historyManager_->recordTileBefore(pos, map_->getTile(pos))` instead of `recordTileAndNeighborsBefore(map_, pos)`.
     - In `eraseRecordedPosition(s)`, only insert into `paintedPositions_` / call `notifyTilesMutated()` if the tile snapshot actually changed (or have `RawBrush::undraw` return/check before/after counts).
   - File: `ImguiMapEditor/Brushes/BrushRegistry.cpp:119-139`:
     - Increment `++brush_mutation_epoch_;` when inserting a new `RawBrush`.
   - File: `ImguiMapEditor/Services/Preview/RawBrushPreviewProvider.cpp:20-45`:
     - Delete dead `buildPreviewOffsets()` helper.

4. **Expose `raw_like_simone` UI toggle (P1)**
   - Files: `ImguiMapEditor/UI/Helpers/BrushToolOptionsModel.{h,cpp}`, `ImguiMapEditor/UI/Panels/BrushSettingsPanel.cpp:262-370`.
   - Add `static bool hasRawLikeSimoneControl(const Brushes::IBrush *brush);` returning `brush && brush->getType() == Brushes::BrushType::Raw`.
   - Add checkbox `"Raw like SimOne (replace border layer)"` (with tooltip explaining `Alt` bypasses replacement for `always_on_top_order == 2` items) calling `service_->setRawLikeSimone(...)`. Persist via existing `BrushSettingsService::saveToConfig()`.

5. **Add `Select RAW` button to `BrowseTileWindow` (P1)**
   - Files: `ImguiMapEditor/UI/Windows/BrowseTile/ItemsListRenderer.{h,cpp}`, `BrowseTileWindow.{h,cpp}`, `Application/CallbackMediator.cpp` (or `WorkspaceController`).
   - Add uniform square icon-only toolbar button `ICON_FA_CUBE` (`ImVec2(frame_h, frame_h)`) with tooltip `"Select RAW brush for selected item"` (`ImGuiHoveredFlags_AllowWhenDisabled`) per `AGENTS.md` / `cta-first-ui` rules.
   - Wire callback to `BrushController::selectBrushFromTile(*current_tile_, BrushPickMode::Raw, selected_item)`.

6. **Harden `TilesetXmlReader` `<item>` parsing (P1)**
   - Files: `ImguiMapEditor/IO/TilesetXmlReader.{h,cpp}` (keep Domain-only dependency: optional `const Domain::ItemDefinitionStore* itemDefinitions_ = nullptr`, never `Services::ClientDataService`).
   - Check `toId > std::numeric_limits<uint16_t>::max()` -> log warning and skip.
   - If `fromId > toId` -> log warning and `std::swap(fromId, toId)` (matching Redux `materials.cpp:353-356`).
   - If `itemDefinitions_ != nullptr && !itemDefinitions_->get(static_cast<uint16_t>(i))` -> log debug/warning and skip.

7. **Add `All items` virtualized RAW palette (P1)**
   - Reuse existing `PaletteWindow` / `TilesetGridWidget` virtual clipping rather than writing a new grid.
   - Add an `All items` synthetic tileset (populated lazily when opened/switched in, from `ItemDefinitionStore` IDs `>= 100`, calling `BrushRegistry::getOrCreateRAWBrush(id)`). Ensure it does not stall startup or duplicate entries on client reload (clear/rebuild on `ClientDataService` change).

8. **Add `Shift+Drag` filled rectangle/circle shape painting & preview (P1)**
   - Design as a shared drag-shape helper in `Brushes/` (reusable by `RawBrush`, `GroundBrush`, `FlagBrush`, `OptionalBorderBrush`) and a matching preview mode in `PreviewService` / `RawBrushPreviewProvider`.
   - On `Shift+LeftDragStart` with a draggable `GroundLike` brush, record `shapeDragStart_`, preview the filled rectangle (`Square`) or filled ellipse/circle (`Circle`) using `BrushSettingsService::getBrushShape()`, and on release commit via a single `HistoryManager` operation passing `mods` (preserving `Alt` stacking — fixing Redux's `draw_operations.cpp:612` omission!).

9. **Polish (P2)**
   - Update `CallbackMediator.cpp:269` (or `MapContextMenuItems.cpp:172`) to format `RawBrush` toast labels using `"{id} - {name}{suffix}"` instead of `"RAW:<id>"`.
   - Optionally update `ImguiMapEditor/docs/raw-brush-rme-parity-report.md` to mark resolved gaps as complete or point to this audit.

### 5. Data / XML Updates

- **Do NOT blindly swap `data/1098/tilesets/raw/Borders.xml:10`** (`fromid="4514" toid="4225"`): inspect against the 1098 OTB/DAT item list first (line 19 already defines `4514..4525`, suggesting line 10 is a typo such as `4214..4225`).
- Audit and fix the confirmed inverted ranges in `data/1098/tilesets/raw/Borders.xml:76` (`3394..3360`) and `Walls.xml:5` (`1205..1202`), then run a read-only check across the remaining 55 inverted ranges in other `data/*/tilesets/raw/*.xml` versions.
- Note `data/1098/palettes.xml` needs no change for RAW parity (33/33 includes match Redux).

### 6. Verification & Test Plan

- Run architecture guard after every change:
  ```powershell
  python tools/check_arch.py
  ```
- Extend existing standalone `require(...)` tests (no GTest/Catch2) and run via `.\tools\build.ps1 <Target> -Test`:
  - **`BrushSmoke`** (`ImguiMapEditor/Tests/BrushSmokeFeatures.h` — `requireRawBrushPlacementAndParity`):
    1. Paint `GroundBrush` on `(8,8,7)`, then paint raw ground `9001` via `RawBrush` -> `require(tile->getGround()->getServerId() == 9001)` AND `require(controller.resolveBrushFromTile(*tile, BrushPickMode::Ground) == std::nullopt)` (no stale `ground_brush_id`!).
    2. Fluid container (`ItemGroup::Fluid`) placed via `RawBrush::draw()` -> `require(item->getSubtype() == Domain::LIQUID_NONE)`.
    3. Splash (`ItemGroup::Splash`) placed via `RawBrush::draw()` -> `require(item->getSubtype() == Domain::LIQUID_WATER)`.
    4. Charged item (`charges = 5`) placed via `RawBrush::draw()` -> `require(item->getCharges() == 5)`.
    5. `RawBrushPreviewProvider` created via `BrushPreviewFactory::createProvider()` for a fluid container -> `require(tiles[0].items[0].subtype == Domain::LIQUID_NONE)`.
    6. Missing `ItemDefinition` (`itemId = 9999` with `ctx.clientData != nullptr` and `cachedType_ == nullptr`) -> `RawBrush::draw()` adds zero items.
    7. `rawLikeSimone` with `ctx.brushSettings == nullptr` -> defaults to `true` (replaces existing `always_on_top_order == 2` item).
    8. `rawLikeSimone` with untyped existing `always_on_top_order == 2` item on tile + `ctx.clientData != nullptr` -> still replaced.
    9. `eraseBrush(emptyCenterPos, GLFW_MOD_CONTROL)` with 3x3 size where `(center.x + 1, center.y, center.z)` contains the RAW item -> returns `true` and erases the neighbor item.
    10. `RawBrush::undraw()` on a tile without `itemId_` -> does not trigger dirty flag / leaves history clean.
    11. `Shift+Drag` shape fill (square and circle) + `Alt` modifier -> fills exact region, preserves order-2 stacking, single undo step restores all tiles.
    12. `HistoryManager` undo/redo on `RawBrush` draw/erase stroke restores exact prior tile state.
  - **`PaletteGridModelTests`**: verify `RawBrush::getName() == "RAW:<id>"` stays intact, plus `TilesetXmlReader` tests for inverted range swap, `> 65535` rejection, and missing `ItemDefinitionStore` skip.
  - **Regression targets** (touched by `BrushUtils` / `BrushRegistry::createItem` signature change):
    ```powershell
    .\tools\build.ps1 BrushSmoke -Test
    .\tools\build.ps1 PaletteGridModelTests -Test
    .\tools\build.ps1 PaletteTooltipModelTests -Test
    .\tools\build.ps1 UiSpriteFactoryTests -Test
    .\tools\build.ps1 AutoborderSmoke -Test
    .\tools\build.ps1 CarpetSmoke -Test
    .\tools\build.ps1 WallBrushSmoke -Test
    .\tools\build.ps1 DoodadPlanningSmoke -Test
    ```

### 7. Definition of Done

- [ ] `Tile::addItem()` syncs `ground_brush_id` on ground replacement and `selectGroundBrush()` verifies `BrushType::Ground`.
- [ ] `BrushUtils::createTypedItem()` and `BrushRegistry::createItem()` take `std::optional<uint16_t> subtype = std::nullopt`; fluid/splash/charges defaults match `ItemFactory::create()`.
- [ ] `BrushPreviewFactory` sets default subtype for `RawBrushPreviewProvider` (empty fluid container previews as `LIQUID_NONE`); dead `buildPreviewOffsets()` removed.
- [ ] `RawBrush::draw()` skips missing `ItemDefinition`, defaults `rawLikeSimone` to `true` when settings are null, and resolves untyped existing items via `ctx.clientData`.
- [ ] `RawBrush::undraw()` marks map dirty only when mutated; `eraseBrush()` handles empty center tiles for multi-tile footprints; `BrushStroke*` avoids neighbor snapshots for `BrushType::Raw`.
- [ ] `raw_like_simone` checkbox exposed in `BrushSettingsPanel` for `BrushType::Raw`.
- [ ] `BrowseTileWindow` includes uniform icon-only `Select RAW` toolbar button wired to `BrushPickMode::Raw`.
- [ ] `TilesetXmlReader` validates `uint16_t` bounds, warns & swaps inverted ranges, and skips unknown item IDs when `ItemDefinitionStore` is provided.
- [ ] `All items` RAW palette lazily lists all valid item IDs `>= 100`.
- [ ] `Shift+Drag` filled rectangle/circle draw + preview implemented with `Alt` preserved.
- [ ] `python tools/check_arch.py` passes with zero violations (all files `<= 500` lines, clean layer deps, explicit `CMakeLists.txt` entries).
- [ ] All listed CTest targets pass via `.\tools\build.ps1 <Target> -Test`.
