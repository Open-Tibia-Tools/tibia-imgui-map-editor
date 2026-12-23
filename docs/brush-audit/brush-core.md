# Brush Core Engine & UX — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Verdict: Partial**

- Core data structures and pure planning are strong and often cleaner than RME Redux: `BrushFootprint` math matches line-for-line, `AutoborderEngine::plan()` is pure (aside from seeding `BrushRegistry::rng_`), `PreviewService` is per-session with deterministic seeds, and `HistoryManager` handles LZ4 undo/redo atomically.
- Cross-cutting ownership and UX contracts have **5 P0 bugs** — notably a non-deterministic `Ctrl+0` hotkey collision (`BRUSH_STORE_SLOT_0` vs `ZOOM_RESET`) plus `Q` collision in `createDefaults()`, `cycleBrushVariation()`/`setBrushVariation()`/`setBrushThickness()` calling `refreshCurrentBrush()` → `setBrush()` (destroying preview providers and clearing active selection), `Q` overwriting `lastBrushSelection_` with the *new* brush instead of the previous brush, `Z`/`X`/`R` rotation-vs-variation mismatch, and `BrushController`/`BrushSettingsService`/`PreviewService` state-ownership bugs (single overwritten callback slot, `HouseBrush` preview/commit mismatch, spawn-size clobbering standard brush size).
- Major input/UX parity features are still missing: `[`/`]`/`+`/`-` brush size hotkeys, `Shift`-drag rectangle/circle/wall-box strokes, `D`+`Ctrl+Click` ground flood fill, `BrushShape` & legacy size toolbar controls, `Randomize Doodads`, `Draw on floor below`, `Position` bookmark hotkeys in slots `0..9`, and headless CI coverage (`BrushSettingsTests` is gated behind `gl`).

### 2. How It Works in RME Redux

- **Registry & Base Interface** (`source/brushes/brush.h`, `source/brushes/brush.cpp`):
  - Global `Brushes g_brushes` (`brush.h:115`, `brush.cpp:61`) owns `BrushMap` (`std::multimap<std::string, std::unique_ptr<Brush>, std::less<>>`, `brush.h:72`) and `BorderMap` (`unordered_map<uint32_t, unique_ptr<AutoBorder>>`, `brush.h:76`).
  - `Brushes::init()` (`brush.cpp:83-112`) creates built-in tools via `addManagedBrush` into global `g_brush_manager` raw pointers: optional border, eraser, spawn, 8 door/window types, house, house exit, waypoint, town temple, 4 flag brushes, and zone brush.
  - `Brushes::unserializeBrush()` (`brush.cpp:114-196`) rejects reserved names `"all"`/`"none"` (`brush.cpp:122,176`), maps `type` strings (`border`, `ground`, `wall`, `wall decoration`, `carpet`, `table`, `doodad`), and **merges** XML attributes into an existing brush when `getBrush(brushName)` already exists (`brush.cpp:127-169`).
  - `Brush` (`brush.h:120-214`) exposes `draw`/`undraw`/`canDraw`, `getLookID()`, `getServerLookID()`, `getDisplayLookID()` (`brush.cpp:270-272` → `ResolveBrushDisplay()` in `brush_display_resolver.cpp:6-45`), `needBorders()`, `canDrag()`, `canSmear()`, `oneSizeFitsAll()`, `getCursor()` (`Default`/`Crosshair`, `brush.h:64-67`), `getMaxVariation()`, `setVariation(int32_t)`, and `getRelatedItems()`.
  - `BrushEnums` (`brush_enums.h:21-96`): `BrushShape`, `BorderType`, `TileAlignement` (note typo), and `DoorType` (9 values).
- **Footprint & Size Math** (`source/brushes/brush_footprint.h:6-36`, `brush_footprint.cpp:1-96`):
  - `BrushSizeState { shape, size_x, size_y, exact, aspect_locked }` and `BrushFootprint` with `span = exact ? max(1, v) : max(0, v)*2+1`, `NormalizeBrushAxisValue` clamping `[exact ? 1 : 0, 15]` (`brush_footprint.cpp:17-20`), even-exact asymmetric anchor `[-(span-1), 0]` (`brush_footprint.cpp:40-48`), and `EPSILON = 0.005` ellipse test (`brush_footprint.cpp:10,55-84`).
- **Active State & Variation Ownership** (`source/brushes/managers/brush_manager.h`, `brush_manager.cpp`):
  - Global `BrushManager g_brush_manager` (`brush_manager.cpp:41`) defaults to `BRUSHSHAPE_SQUARE`, `size_x = 1`, `size_y = 1`, `exact = true`, `aspect_locked = true`, `brush_variation = 0`, `creature_spawntime = 60` (`brush_manager.cpp:66-78`).
  - `SelectBrushInternal()` (`brush_manager.cpp:111-150`): invokes `TownTempleBrush::invokeCancelCallback()` when switching away, saves `previous_brush = current_brush` *before* overwriting `current_brush` (`brush_manager.cpp:118-120`), reads per-brush variation from `CreatureBrush::getVariation()` or `DoodadBrush::getVariation()`, else clamps via `NormalizeVariation()` (`brush_manager.cpp:28-37`).
  - `SetBrushVariation()` (`brush_manager.cpp:297-311`): normalizes (unbounded `>= 0` for `DoodadBrush`, clamped `[0, maxVar-1]` for others), updates `current_brush->setVariation()`, refreshes doodad preview buffer or view without re-selecting the brush.
  - `IncreaseBrushSize()`/`DecreaseBrushSize()` (`brush_manager.cpp:373-399`) step along legacy progression `0 ↔ 1 ↔ 2 ↔ 4 ↔ 6 ↔ 8 ↔ 11`.
  - `SetBrushThickness()` (`brush_manager.cpp:349-371`) stores `use_custom_thickness` + `custom_thickness_mod = low/ceil` and calls `g_doodad_preview.FillBuffer()`.
  - `FillDoodadPreviewBuffer()` (`brush_manager.cpp:423-431`) randomizes `brush_variation = random(0, 1000000)` when `Config::RANDOMIZE_DOODADS` is set.
- **Previews** (`source/brushes/managers/doodad_preview_manager.cpp`, `autoborder_preview_manager.cpp`, `source/rendering/drawers/overlays/brush_overlay_drawer.cpp`):
  - `DoodadPreviewManager` (`doodad_preview_manager.cpp:30-158`) fills a secondary `BaseMap` anchored at `(0x8000, 0x8000, 0x8)` using seeded RNG `1337u + variation * 37u` (`doodad_preview_manager.cpp:61`).
  - `AutoborderPreviewManager` (`autoborder_preview_manager.cpp:36-215`) deep-copies area `maxReach + 3`, simulates `draw`/`wallize`/`tableize`/`carpetize`/`borderize` (including `Alt` replace ground), and prunes equal tiles (`isContentEqual`).
  - `BrushOverlayDrawer` (`brush_overlay_drawer.cpp:114-617`) renders `is_dragging_draw` shapes (hollow wall box, filled/outlined ground rect, circle drag, `FlagBrush` borders, `RAWBrush` ghost grid) plus hover previews.
- **Drawing Flow & Flood Fill** (`source/rendering/ui/drawing_controller.cpp`, `source/editor/operations/draw_operations.cpp`, `source/brushes/brush_utility.cpp`):
  - `HandleClick()` (`drawing_controller.cpp:54-203`): `Shift` + `canDrag()` (except `DRAW_ON_FLOOR_BELOW`) enters `dragging_draw`; `WallBrush` with `Alt` + single-tile toggles variant click; `Ctrl` erases (`undraw`) unless `D` held + `GroundBrush` triggers flood fill (`drawing_controller.cpp:163-164`); `DrawOperations::punchGroundToFloorBelow()` (`draw_operations.cpp:627-794`) punches holes to `z + 1`.
  - `HandleDrag()` (`drawing_controller.cpp:205-287`): skips repeat pos; smears tile-by-tile (no Bresenham line interpolation) and re-randomizes doodads when `RANDOMIZE_DOODADS` is set.
  - `HandleRelease()` (`drawing_controller.cpp:289-425`): commits `dragging_draw` for `SpawnBrush` (computes radius, saves/restores `BrushSizeState`, lines 302-306), `WallBrush` hollow box (310-325), Square rect (327-349), or Circle (350-393).
  - `HandleWheel()` (`drawing_controller.cpp:427-440`): `Alt+Wheel` calls `IncreaseBrushSize()`/`DecreaseBrushSize()`, but has a bug `if (diff <= 1.0 || diff >= 1.0)` (line 431) and `static double diff` (line 429).
  - `BrushUtility::FloodFill()` (`brush_utility.cpp:15,80-131`): recursive 4-neighbor flood fill bounded by `BLOCK_SIZE = 100` and static `processed[10000]`.
  - **Notable Redux quirk**: `drawWall()` (`draw_operations.cpp:226`) reuses `g_doodad_preview.GetBufferMap()` as a scratch map for `Alt` wall drawing!
- **Hotkeys** (`source/rendering/ui/keyboard_handler.cpp`, `source/editor/hotkey_manager.cpp`):
  - `Z`/`X` (`keyboard_handler.cpp:93-103,193-247`): (1) `SelectionOperations::rotateSelection()` if selection non-empty; (2) return if selection non-empty; (3) if drawing mode and `brush->getMaxVariation() > 0`, `HandleBrushVariation()` (Doodad clamps `Z` at `0` and increments `X` unbounded; other brushes wrap `[0, maxVar-1]`); (4) else `RotateItemAt()` under cursor.
  - `[`/`+` increase and `]`/`-` decrease brush size (`keyboard_handler.cpp:52-58,184-191`).
  - `Space` switches mode; `Ctrl+Space` calls `FillDoodadPreviewBuffer()` (`keyboard_handler.cpp:70-78`).
  - `Q` calls `SelectPreviousBrush()` (`keyboard_handler.cpp:104-108`).
  - `D` sets `canvas->keyCode = WXK_CONTROL_D` for `Ctrl+Click` fill (`keyboard_handler.cpp:122-126`).
  - `0..9` recalls / `Ctrl+0..9` stores **either** `Position` (Selection mode) **or** `Brush` name (Drawing mode), persisted to `Config::HOTKEY_0..9` (`keyboard_handler.cpp:249-300`, `hotkey_manager.cpp:95-111`).
- **Tool Options & Toolbars** (`source/ui/tool_options_surface.cpp`, `source/ui/toolbar/brush_toolbar.cpp`, `source/ui/toolbar/size_toolbar.cpp`):
  - `ToolOptionsSurface` shows Main tools (13 default tools or 2 creature/spawn buttons), X/Y sliders with Exact/Aspect buttons, Thickness (`1..100%`), Spawntime, Spawn Size (writes `SetBrushSize`), Weight (`MonsterBrush` + OTBM 5 only), `Place spawn with creature`, `Preview Border`, `Draw on floor below` (+ offset dialog), `Lock Doors (Shift)`, `Randomize Doodads`.
  - `BrushToolBar` mirrors 14 tools (adds `Normal Door (alt)` separator layout). `SizeToolBar` provides Square/Circle toggles and 7 preset sizes (`0, 1, 2, 4, 6, 8, 11`).

### 3. How It Works in Tibia ImGui

- **Interfaces & Registry** (`ImguiMapEditor/Brushes/Core/IBrush.h`, `BrushBase.h`, `BrushId.h`, `Brushes/Types/PlaceholderBrush.h`, `Brushes/Enums/BrushEnums.h`, `Brushes/BrushRegistry.h/.cpp`, `Brushes/BrushRegistryBorders.cpp`):
  - `BrushType` (`IBrush.h:34-52`) defines all 17 types including ImGui-only `Placeholder`. `IBrush` (`IBrush.h:147-281`) adds `BrushPreviewDescriptor`, `visibleInPalette()`, `hasCollection()`, `needsBorderUpdate()`, `needBorders()`, `getMaxVariation()` (default `1`, unlike Redux `0`), `setVariation(size_t)`, `ownsItem()`, and `collectOwnedItemIds()`.
  - `DrawContext` (`IBrush.h:114-130`) injects explicit non-owning pointers (`brushSettings`, `clientData`, `brushRegistry`, `ownerBrushId`, `altReplace`) instead of globals.
  - `BrushSystem` (`BrushSystem.h:26-61`, `BrushSystem.cpp:7-30`) owns `BrushRegistry`, `TilesetService`, `BrushSettingsService`, `BrushPreviewFactory`, and `BrushController` with explicit constructor/setter DI.
  - `BrushRegistry` (`BrushRegistry.h:33-128`, `BrushRegistry.cpp:17-441`) assigns stable `BrushId`, tracks `brush_mutation_epoch_`, maintains `item_bindings_`/`item_bindings_all_`, `creature_bindings_`, `border_templates_`, `border_item_metadata_`, and caches `raw_brushes_` and `placeholder_brushes_`.
  - `BrushRegistry::addBrush()` (`BrushRegistry.cpp:38-68`) **overwrites** an existing brush when `normalizeKey(name)` collides (unregisters old bindings, preserves `BrushId`).
  - `PlaceholderBrush` (`PlaceholderBrush.h:7-23`) is instantiated via `BrushRegistry::getOrCreatePlaceholderBrush()` (`BrushRegistry.cpp:282-302`) from `IO/TilesetXmlReader.cpp:131,214` when referenced brushes/creatures are missing; it does not register a `BrushId` (`brush_ids_`).
  - `BrushEnums.h:26-149` matches Redux's `EdgeType`, `TableAlign`, `WallAlign`, `DoorType`, `TileNeighbor`, and `WallNeighbor` bit values and adds `unpackEdgeTypes()` (`BrushEnums.h:160-170`).
- **Controller & Split Implementations** (`Brushes/BrushController.h/.cpp`, `BrushStroke.cpp`, `BrushStrokeModes.cpp`, `BrushVariationOps.cpp`, `BrushResolutionOps.cpp`, `BrushResolutionDispatch.cpp`, `BrushResolutionInternal.h`, `BrushDoorOps.cpp`):
  - `BrushController` owns built-in tool instances (`spawnBrush_`, 4 `FlagBrush`, `eraserBrush_`, `houseBrush_`, `houseExitBrush_`, `waypointBrush_`, `optionalBorderBrush_`, 8 `DoorBrush` `unique_ptr`s) and registers them externally (`BrushController.cpp:49-85`). Note: no `TownTempleBrush` or `ZoneBrush`.
  - `setBrush()` (`BrushController.cpp:88-110`): sets `currentBrush_`, initializes `variation_` (bug: starts at `-1` in `BrushController.h:399`, so first `setBrush` jumps to `maxVar - 1`), writes `lastBrushSelection_ = captureCurrentSelection()` (bug: overwrites with *new* brush), calls `refreshPreviewProvider()`, and fires `onBrushActivated_()`.
  - `setPreviewService()` and `setBrushSettingsService()` (`BrushController.cpp:112-133`) both call `brushSettingsService_->setOnSettingsChanged(...)` (single callback slot). Wired from `WorkspaceController.cpp:78-92,125-127` and `CallbackMediator.cpp:450-454`.
  - `getActionFamily()` (`BrushStroke.cpp:108-139`): `GroundLike` = `{Ground, OptionalBorder, Flag, Eraser, Raw}`; `WallLike` = `{Wall, WallDecoration, Table, Carpet}`; `DoorLike` = `{Door}`; `DoodadLike` = `{Doodad}`; `PointLike` = `{Creature, Spawn, House, HouseExit, Waypoint, Placeholder}`.
  - `continueStroke()` (`BrushStroke.cpp:85-106`, `BrushStrokeModes.cpp:76-241`): uses Bresenham `getLinePositions()` (`BrushStroke.cpp:270-308`) for gap-free strokes; deduplicates via `paintedPositions_`; dispatches `GroundLike`/`WallLike`/`DoorLike` through `applyPlannedIntentWithHistory()`, falling back to direct `draw`/`undraw` if `Unsupported`.
  - `paintDoodadRecordedPosition()` (`BrushController.cpp:328-380`) pulls `previewService_->getCurrentSeed()` for exact preview/commit parity, records `plan.affectedPositions`, applies plan, and calls `previewService_->regenerate()`.
  - `BrushVariationOps.cpp`: `cycleBrushVariation()` (`121-142`) wraps `[0, maxVar)` and calls `refreshCurrentBrush()`; `setBrushVariation()` (`144-150`) sets unbounded `max(0, v)` and calls `refreshCurrentBrush()`; `setBrushThickness()` (`152-157`) clamps `[0,1]` on `DoodadBrush` and calls `refreshCurrentBrush()`; `adjustBrushSize()` (`166-187`) linearly adjusts `size_x_`/`size_y_` (or for Creature/Spawn clamps `default_spawn_radius` AND calls `setStandardSize()`).
  - `BrushDoorOps.cpp:124-169`: `canRotateItemAt()` and `rotateItemAt()` rotate one item forward via `type->rotateTo` with `HistoryManager` undo.
  - `BrushResolutionOps.cpp` / `BrushResolutionDispatch.cpp` / `BrushResolutionInternal.h`: clean smart-pick (`Ctrl+Alt+Click`) supporting 19 `BrushPickMode` values, with `ResolvedBrushSelection` capturing house/exit/waypoint/raw IDs.
- **Settings & Footprint** (`Services/BrushSettingsService.h/.cpp`):
  - Exact parity with Redux `BrushFootprint` formula (`BrushSettingsService.cpp:28-95,225-259`), plus `ConfigService` persistence (`brush.*` keys, lines 12-25,370-408).
  - Exposes `increaseSize()`/`decreaseSize()` over `LEGACY_SIZE_PROGRESSION{0,1,2,4,6,8,11}` (`BrushSettingsService.h:43-44`, `BrushSettingsService.cpp:201-207`) — currently only called in `Tests/BrushSettingsTests.cpp:100-104`.
- **Autoborder & Preview Services** (`Services/Autoborder/AutoborderEngine.h/.cpp`, `PlannedMutation.h/.cpp`, `Services/Preview/*.h/.cpp`):
  - `AutoborderEngine` has 4 `RadiusOneResolver` subclasses: `WallResolver`, `GroundResolver`, `CarpetResolver`, `TableResolver` (`AutoborderEngine.cpp:99-299`). `plan()` clones `readPositions`, seeds `intent.context.brushRegistry->getRng()` (`332-334`), executes `applyIntent` + `resolve`, and returns `TileDiffList` of changed tiles.
  - `PreviewService` (`PreviewService.h/.cpp`) owns one `unique_ptr<IPreviewProvider>` per `EditorSession`. `BrushPreviewFactory::createProvider()` (`BrushPreviewFactory.cpp:41-171`) maps: `Raw`, `Creature`, `Spawn`, `Ground`/`Wall`/`Carpet`/`Table`/`Door` → `AutoborderBrushPreviewProvider`, `Doodad` → `DoodadBrushPreviewProvider`, `OptionalBorder`/`HouseExit` (single)/`Flag`/`Eraser`/`House` (multi!)/`Waypoint` (single) → `ZoneBrushPreviewProvider`.
  - `AutoborderBrushPreviewProvider` (`AutoborderBrushPreviewProvider.cpp:119-183`): runs `engine_.plan()` when autoborder is on and brush != Door; otherwise falls back to direct draw with `const_cast` on `map_` and `brush_` (`136-153`).
  - `DoodadBrushPreviewProvider` (`DoodadBrushPreviewProvider.cpp:18-101`): holds `previewNonce_`, mixes `brush_.getName()`, `previewNonce_`, `brush_.getVariation()`, checks variation and `getBrushOffsets()` (not `thickness`).
- **Input & Hotkeys** (`Controllers/MapInputController.h/.cpp`, `UI/Map/MapPanelInput.cpp`, `UI/Map/MapPanel.cpp`, `Controllers/HotkeyController.h/.cpp`, `Services/HotkeyRegistry.h/.cpp`, `Domain/HotkeyDefinitions.h`, `Domain/HotkeyActionIds.h`, `data/hotkeys.toml`):
  - `MapInputController` handles `Ctrl+Alt+Click` smart pick, `Ctrl+Click`/`Ctrl+Drag` erase, right-click clear brush + context menu, `Tab+Click` Magic Wand, `Alt+Click` Lasso (when no brush). No `Shift`-drag geometric draw mode; `onLeftDragEnd()` takes no `mods`.
  - `MapPanelInput.cpp:155-159`: `Alt+Wheel` or `Shift+Wheel` calls `brush_controller_->adjustBrushSize(io.MouseWheel > 0.0f ? -1 : 1)`.
  - `MapPanel.cpp:365-366`: updates both `previewService.updateCursor(mouse_tile)` and `previewService.updateFractional(fracX, fracY)`.
  - `HotkeyController.cpp:141-208` *(historical snapshot; `ROTATE_ITEM` (`R`) and `BRUSH_REFRESH_CURRENT` (`Ctrl+Space`) were later removed)*: handled `BRUSH_TOGGLE_SELECTION_TOOL` (`Space`), `BRUSH_RESTORE_LAST` (`Q`), `BRUSH_VARIATION_PREV` (`Z`), `BRUSH_VARIATION_NEXT` (`X`), `TOGGLE_AUTOBORDER` (`A`), `BRUSH_SLOT_0..9` (`0..9`), `BRUSH_STORE_SLOT_0..9` (`Ctrl+0..9`).
  - `HotkeyRegistry::findByKey()` (`HotkeyRegistry.cpp:25-41`) picks highest `std::popcount(binding.mods)` among subset matches (`(mods & binding.mods) == binding.mods`).
- **UI Panels** (`UI/Panels/BrushSettingsPanel.h/.cpp`, `UI/Helpers/BrushToolOptionsModel.h/.cpp`, `UI/Ribbon/Panels/BrushesPanel.h/.cpp`):
  - `BrushSettingsPanel` renders Main tools (14 standard or 2 creature/spawn buttons), Size (X/Y sliders + Exact/Aspect `26x26` buttons), Other (Thickness slider + reset button, Spawntime, Spawn Size, `Place spawn with creature`, `Automated Bordering (A)`, `Preview Border`, `Lock Doors (Shift)`).
  - `BrushesPanel` (Ribbon) renders toggle buttons including Ground/Raw (no-op stubs), Spawn, 4 flags, Eraser, House, Waypoint, Exit, Opt, 7 door/window buttons (missing Hatch Window).

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| Footprint math (`Square`/`Circle`, `size_x`/`size_y`, `exact`, `aspect_locked`, `EPSILON=0.005`) | `brush_footprint.cpp:1-96` | `BrushSettingsService.cpp:28-95,225-259` | Full | — |
| Brush settings persistence (`shape`, `size_x/y`, `exact`, `aspect`, `autoborder`, `preview`, `lock_doors`, spawn) | `app/settings.h` | `BrushSettingsService.cpp:370-408` (`brush.*`) | High | P2 |
| `AutoborderEngine::plan()` pure diff planning | Simulated `BaseMap` copy (`autoborder_preview_manager.cpp`) | `AutoborderEngine.cpp:320-354` (mutates `rng_`) | Better (rng leak) | P2 |
| Deterministic seeded Doodad preview/commit parity | `1337u + variation*37u` (`doodad_preview_manager.cpp:61`) | `PreviewService::getCurrentSeed()` (`DoodadBrushPreviewProvider.cpp:72-88`, `BrushController.cpp:340-351`) | Better | — |
| `IBrush` capability overrides (`getMaxVariation`, `needBorders`, `oneSizeFitsAll`, `canDrag`/`canSmear`) | `brush.h:154-177`; `EraserBrush::needBorders()=true` | `IBrush.h:196-240`; missing `oneSizeFitsAll`/`canSmear`; `EraserBrush::needBorders()=false` | Partial | P1 |
| `BrushController` single-source variation/thickness updates (no full `setBrush` reset) | `SetBrushVariation`/`SetBrushThickness` (`brush_manager.cpp:297-371`) | `BrushVariationOps.cpp:121-157` calls `refreshCurrentBrush()` → `setBrush()` | Bugged | P0 |
| Per-brush variation persistence (Doodad / Creature) & initial `variation_` | Stored on `DoodadBrush`/`CreatureBrush` (`brush_manager.cpp:129-137`) | Single `variation_ = -1` → snaps to `maxVar - 1` (`BrushController.h:399`, `BrushController.cpp:96-100`) | Bugged | P0 |
| `Q` previous-brush toggle | `previous_brush = current_brush` before overwrite (`brush_manager.cpp:118-120`) | `lastBrushSelection_` overwritten with *new* brush (`BrushController.cpp:101`) | Bugged | P0 |
| `Z`/`X` rotation-or-variation chain vs `R` rotate item | Selection rotate → variation → hover rotate (`keyboard_handler.cpp:223-247`) | `Z`/`X` variation only; `R` selected-only forward rotate (`HotkeyController.cpp:142-236`) | Divergent / Broken | P0 |
| `Ctrl+0` & `Q` hotkey collision-freedom | No collision (`keyboard_handler.cpp:104-121,249-300`) | `Ctrl+0` collides in `hotkeys.toml:25,88` & `createDefaults()`; `Q` collides in `createDefaults()` (`HotkeyRegistry.cpp:134,161`) | Bugged | P0 |
| `[`/`]`/`+`/`-` brush size hotkeys & `formatShortcut()` | `keyboard_handler.cpp:52-58,184-191` | Missing from `HotkeyActionIds.h`, `HotkeyController.cpp`, `data/hotkeys.toml`; `formatShortcut()` returns `"?"` | Missing | P1 |
| Legacy size progression (`0,1,2,4,6,8,11`) on wheel/hotkeys | `brush_manager.cpp:373-399` | Implemented in `BrushSettingsService.cpp:201-207`, unused outside tests; wheel uses linear `±1` (`MapPanelInput.cpp:157`) | Partial | P1 |
| `Alt+Wheel` brush size adjustment | `drawing_controller.cpp:427-440` (buggy `<=1\|\|>=1`) | `MapPanelInput.cpp:155-159` (`Alt` or `Shift` + Wheel, clean sign) | Better (linear step) | P1 |
| `Shift`-drag rectangle/circle/wall-box/spawn-radius draw | `drawing_controller.cpp:59-61,290-402`, `brush_overlay_drawer.cpp:205-439` | Missing in `MapInputController.cpp` & `BrushStroke.cpp` | Missing | P1 |
| `D` + `Ctrl+Click` ground flood fill | `brush_utility.cpp:19-52,80-131`, `drawing_controller.cpp:163` | Missing | Missing | P1 |
| `Draw on floor below` + offset config | `draw_operations.cpp:627-794`, `tool_options_surface.cpp:229-238` | Missing | Missing | P1 |
| `Randomize Doodads` toggle & post-stamp reroll | `brush_manager.cpp:423-431`, `drawing_controller.cpp:198-200` | Always regenerates after doodad stamp (`BrushController.cpp:377-379`); no toggle | Partial | P1 |
| Preview/commit parity for `HouseBrush`, `DoorBrush`, `WallDecoration` | `brush_overlay_drawer.cpp`, `autoborder_preview_manager.cpp` | `HouseBrush` multi-tile preview vs `PointLike` commit (`BrushPreviewFactory.cpp:150-156`, `BrushStroke.cpp:131`); `DoorBrush` has no resolver; `WallDecoration` uses perimeter | Bugged | P1 |
| Brush click does not fall through to selection on `applyBrush()==false` | Separate drawing/selection modes | Falls through (`MapInputController.cpp:166-179`) | Bugged | P1 |
| `0..9` / `Ctrl+0..9` brush + position bookmarks & persistence | Brush OR Position, saved to settings (`hotkey_manager.cpp:95-111`) | Brush-only in-memory `brushHotkeys_[10]` (`BrushController.h:402`) | Partial | P1 |
| Bresenham line interpolation during smear drag | Tile-by-tile only (`drawing_controller.cpp:205-287`) | `BrushController::getLinePositions()` (`BrushStroke.cpp:270-308`) | Better | — |
| Smart brush pick (`Ctrl+Alt+Click`, 19 modes) | Basic eyedropper | `BrushResolutionOps.cpp` / `BrushResolutionDispatch.cpp` | Better | — |
| `BrushSettingsPanel` tool options (size, shape, presets, thickness, spawn, weight, flags) | `tool_options_surface.cpp` + `size_toolbar.cpp` | Missing shape toggle, 7 size presets, `Randomize Doodads`, `Draw on floor below`, `Weight` | Partial | P1 |
| Ribbon `BrushesPanel` buttons & tooltips | `brush_toolbar.cpp:18-178` | Ground/Raw no-op (`BrushesPanel.cpp:100-108`), Hatch missing, stale hotkey labels | Bugged | P1 |
| `PlaceholderBrush` for missing XML/tileset references | None (drops/warns) | `PlaceholderBrush.h:7-23` (missing `BrushId` registration) | Better (needs ID) | P2 |
| `BrushDisplayIdentity` (`server_lookid` vs client `lookid`) | `brush_display_resolver.cpp:6-45` | Conflated in `BrushXmlReader.cpp:104-105` | Missing | P1 |
| XML duplicate-brush merging & reserved-name rejection | `brushes.cpp:122,127-195` | `BrushRegistry::addBrush()` overwrites (`BrushRegistry.cpp:38-68`); no `"all"`/`"none"` check | Partial | P1 |
| `TownTempleBrush` / `BrushCursor::Crosshair` | `brush.h:64-67`, `town_temple_brush.h` | Missing from `BrushType` & `BrushController` | Missing | P2 |
| `BrushSettingsService` observer fan-out | Palette + toolbar notified (`brush_manager.cpp:401-412`) | Single `on_settings_changed_` callback overwritten (`BrushController.cpp:112-133`) | Bugged | P0 |
| Spawn size isolation from standard brush size | `OnSpawnSizeChanged` calls `SetBrushSize` (same quirk) | `BrushVariationOps.cpp:176` & `BrushSettingsPanel.cpp:329` clobber `setStandardSize()` | Bugged | P0 |
| Headless CTest coverage for brush core | `test_autoborder_preview.cpp` | `BrushSettingsTests` has `LABELS brush gl` (`CMakeLists.txt:614`), skipped by `-LE gl` | Partial | P2 |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Zero globals/singletons & explicit DI**: `BrushSystem` (`BrushSystem.h:26-61`), `DrawContext` (`IBrush.h:114-130`), and `PreviewService` per `EditorSession` completely eliminate Redux's `g_gui`, `g_brushes`, `g_settings`, `g_doodad_preview`, `g_autoborder_preview`, and `g_hotkeys`.
- **Plan-then-apply pure diff architecture**: `AutoborderEngine::plan()` (`AutoborderEngine.cpp:320-354`) returns a `TileDiffList` shared by `applyPlannedIntentWithHistory()` and `AutoborderBrushPreviewProvider`, with zero scratch-map hijacking (unlike Redux `draw_operations.cpp:226` abusing `g_doodad_preview.GetBufferMap()`).
- **Deterministic seeded preview/commit parity**: `PreviewService::getCurrentSeed()` (`PreviewService.h:104`, `BrushController.cpp:340-351`) guarantees the placed doodad layout reproduces the exact preview.
- **Bresenham stroke interpolation**: `BrushController::getLinePositions()` (`BrushStroke.cpp:270-308`) avoids gaps during fast mouse drags.
- **Smart brush pick & `ResolvedBrushSelection`**: `BrushResolutionOps.cpp` / `BrushResolutionDispatch.cpp` cleanly support 19 `BrushPickMode` values plus `ownerBrushId` metadata on tiles/items.
- **ImGui-only `PlaceholderBrush`** (`Brushes/Types/PlaceholderBrush.h`): Intentional Divergence — ImGui Better; preserves unresolved tileset entries without crashing or dropping palette slots.
- **Clean wheel accumulator & RAII**: `MapPanelInput.cpp:155-159` avoids Redux's `static double diff` and `if (diff <= 1.0 || diff >= 1.0)` bug (`drawing_controller.cpp:429-431`); `HistoryManager` uses LZ4-compressed snapshots.
- **Per-mode `MapInputController` composition**: `Tab+Click` Magic Wand and `Alt+Click` Lasso (in selection mode) coexist cleanly with brush mode (`MapInputController.cpp:151-179,397-431`).

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **P0 — `Ctrl+0` and `Q` hotkey collisions (non-deterministic dispatch)**
  - `data/hotkeys.toml:25` (`BRUSH_STORE_SLOT_0`) and `data/hotkeys.toml:88` (`ZOOM_RESET`) both bind `Ctrl+0`. `HotkeyRegistry::createDefaults()` repeats the collision (`HotkeyRegistry.cpp:128,175-181`) **and** binds `Q` to both `SHOW_SHADE` (`134`) and `BRUSH_RESTORE_LAST` (`161`) even though `data/hotkeys.toml:85` uses `F9` for `SHOW_SHADE`. `HotkeyRegistry::findByKey()` (`25-41`) iterates `std::unordered_map` and keeps the first match on `modCount` tie — winner is undefined across builds/hash layouts.
- **P0 — `cycleBrushVariation()`, `setBrushVariation()`, and `setBrushThickness()` trigger full `setBrush()` reset**
  - `BrushVariationOps.cpp:121-157` calls `refreshCurrentBrush()` → `applyResolvedSelection()` → `setBrush()` (`BrushController.cpp:88-110`), which destroys/recreates the preview provider, fires `onBrushActivated_()` (clearing selection), resets non-clamped variations, and spams `[BrushController] Set brush:` logs. Also `variation_` starts at `-1` (`BrushController.h:399`), so the first `setBrush()` sets `variation_ = maxVar - 1` instead of `0` (`BrushController.cpp:96-100`). Per-brush variation is not saved/restored when switching brushes (unlike Redux `brush_manager.cpp:129-137`).
- **P0 — `Q` (`BRUSH_RESTORE_LAST`) overwrites `lastBrushSelection_` with the new brush**
  - `BrushController::setBrush()` sets `lastBrushSelection_ = captureCurrentSelection()` *after* assigning `currentBrush_ = brush` (`BrushController.cpp:94,101`). Pressing `Q` while a brush is active simply re-activates the *same* brush instead of the previous brush (Redux `brush_manager.cpp:118-120`).
- **P0 — `Z`/`X`/`R` variation vs rotation contract mismatch**
  - `data/hotkeys.toml:27-29` binds `Z`/`X` to `BRUSH_VARIATION_PREV`/`NEXT` and `R` to `ROTATE_ITEM`. `HotkeyController.cpp:142-161` never rotates the hovered item when selection is empty and has no backward rotation; `Z`/`X` never rotate selected/hovered items (Redux `keyboard_handler.cpp:223-247`). Also `DoodadBrush::getMaxVariation()` returns `alternatives_.size()` (`DoodadBrush.h:51-53`), while Redux returns `1000000` (`doodad_brush.h:76-78`) so `Z`/`X` can cycle randomized doodad layouts even with 1 alternative — must align cleanly with `doodad-brush.md` (see Part 2 §2 & §4).
- **P0 — Single callback overwrite, `HouseBrush` preview/commit mismatch, and Spawn-size clobber**
  - `BrushController::setPreviewService()` and `setBrushSettingsService()` both call `brushSettingsService_->setOnSettingsChanged(...)` (`BrushController.cpp:112-133`), overwriting any other subscriber.
  - `BrushPreviewFactory.cpp:150-156` constructs `ZoneBrushPreviewProvider` for `HouseBrush` with default `singleTileOnly = false`, while `BrushController::getActionFamily()` (`BrushStroke.cpp:131,149-151`) puts `BrushType::House` in `PointLike` (always `{center}`).
  - `BrushController::adjustBrushSize()` (`BrushVariationOps.cpp:171-179`) and `BrushSettingsPanel.cpp:329` call `setStandardSize(spawnSize)` when editing Spawn size, overwriting the user's non-spawn `exact_`/`aspect_locked_`/`size_x_`/`size_y_`.
- **P1 — Missing `[`/`]`/`+`/`-` size hotkeys & incomplete `formatShortcut()`**
  - No actions exist in `Domain/HotkeyActionIds.h`, `HotkeyController.cpp`, `HotkeyRegistry.cpp`, or `data/hotkeys.toml` for brush size increase/decrease, despite `IO/HotkeyTomlReader.cpp:39,41,148,166,168` already parsing `[`/`]`. `HotkeyRegistry::formatShortcut()` (`HotkeyRegistry.cpp:62-90`) prints `"?"` for `[`, `]`, `Space`, and `F9`.
- **P1 — `Alt+Wheel` uses linear `±1` instead of legacy progression**
  - `MapPanelInput.cpp:155-159` calls `adjustBrushSize(±1)` while `BrushSettingsService::increaseSize()`/`decreaseSize()` (`BrushSettingsService.cpp:201-207`) sit unused outside `Tests/BrushSettingsTests.cpp`.
- **P1 — Missing `Shift`-drag geometric draw modes (rectangle, circle, wall box, spawn radius)**
  - `MapInputController.cpp:234-302` never enters a `dragging_draw` state; `onLeftDragEnd()` accepts no `mods`; `BrushStroke.cpp` has no rectangle/circle/hollow-wall-box commit helpers (Redux `drawing_controller.cpp:59-61,290-402`, `brush_overlay_drawer.cpp:205-439`).
- **P1 — Missing `D`+`Ctrl+Click` ground flood fill**
  - Redux `brush_utility.cpp:19-52,80-131` and `drawing_controller.cpp:163` support bounded 4-neighbor ground fill (`BLOCK_SIZE = 100`).
- **P1 — Missing `Draw on floor below` & `Randomize Doodads` toggle**
  - `DrawOperations::punchGroundToFloorBelow()` (`draw_operations.cpp:627-794`) and `Config::RANDOMIZE_DOODADS` (`brush_manager.cpp:423-431`) have no ImGui equivalents. ImGui unconditionally calls `previewService_->regenerate()` after every doodad stamp (`BrushController.cpp:377-379`).
- **P1 — `MapInputController::onLeftClick()` falls through to selection on `applyBrush() == false`; mid-stroke mods stale**
  - `MapInputController.cpp:166-179`: if `applyBrush()`/`eraseBrush()` returns `false` while a brush is active (e.g., `canDraw` false or no change), execution falls through into selection logic (`183-214`). `onMouseMove()`/`onLeftDragEnd()` do not forward updated modifier flags.
- **P1 — `BrushSettingsPanel` & `BrushesPanel` parity gaps and broken buttons**
  - `BrushSettingsPanel.cpp`: missing `BrushShape` (`Square`/`Circle`) toggle, 7 size presets, `Randomize Doodads`, `Draw on floor below` (+ offset dialog), and `MonsterBrush` weight control (`tool_options_surface.cpp:227-244,540-589`, `size_toolbar.cpp:15-144`).
  - `BrushesPanel.cpp`: Ground (`100-102`) and Raw (`106-108`) buttons are no-op stubs; Hatch Window is absent (`69-72,293-301`); tooltips claim `(G)`, `(R)`, `(S)`, `(E)`, `(H)`, `(W)` (`101,107,113,170,181,193`) which conflict with `data/hotkeys.toml`.
- **P1 — Missing `DoorResolver`, `WallDecoration` perimeter bug, and `EraserBrush::needBorders()`**
  - `AutoborderEngine.cpp:294-299` has no `DoorResolver`, so `AutoborderBrushPreviewProvider.cpp:136-153` runs `useDirectDraw` with `const_cast` on `map_` and `brush_`. `BrushStroke.cpp:121` routes `WallDecoration` through `WallLike` perimeter expansion (`AutoborderBrushPreviewProvider.cpp:83-85`). `EraserBrush` (`EraserBrush.h:16-38`) does not override `needBorders()` to `true` (Redux `brush.h:281`).
- **P1 — Hotkey slots `0..9` lack Selection-mode `Position` bookmarks & persistence**
  - `BrushController::brushHotkeys_` (`BrushController.h:402`) stores brushes only in memory, never saved to `ConfigService` or TOML (Redux `hotkey_manager.cpp:95-111`).
- **P1 — `BrushXmlReader` `lookid` vs `server_lookid` conflation & `BrushRegistry::addBrush` overwrite**
  - `BrushXmlReader.cpp:104-105` merges client `lookid` and server `server_lookid` into one `uint32_t lookId` without Redux's `ResolveBrushDisplay()` (`brush_display_resolver.cpp:6-45`). `BrushRegistry::addBrush()` (`BrushRegistry.cpp:38-68`) overwrites duplicate names instead of merging forward declarations (`brushes.cpp:127-195`).
- **P2 — `BrushController` unused `brushSize_` fallback** (`BrushController.h:260-266,361`, `1..11` conflicts with `BrushSettingsService` `0..15`/`1..15`).
- **P2 — `BrushSettingsPanel` sizing & button emphasis** (`BrushSettingsPanel.cpp:209,239,287` hardcode `ImVec2(26,26)` instead of `ImVec2(frame_h, frame_h)`; thickness reset button permanently green at `284-290`).
- **P2 — Missing `TownTempleBrush` / `BrushCursor::Crosshair`** (`brush.h:64-67`, `town_temple_brush.h`).
- **P2 — Dead helper code**: `makeSingleItemPreview` (`BrushPreviewFactory.cpp:75-86`) and `buildPreviewOffsets()` (`RawBrushPreviewProvider.cpp:20-45`).
- **P2 — `PlaceholderBrush` missing `BrushId` & stale `CMakeLists.txt` exclude**: `getOrCreatePlaceholderBrush()` (`BrushRegistry.cpp:282-302`) omits `brush_ids_`; `CMakeLists.txt:721` excludes `"hotkeys.json"` instead of `"hotkeys.toml"`.
- **P2 — `BrushSettingsService` missing config keys & `BrushToolOptionsModel` `oneSizeFitsAll` check**: no persistence keys yet for `randomize_doodads` or `draw_on_floor_below`; `hasBrushSizeControls()` (`BrushToolOptionsModel.cpp:15-21`) shows size sliders for `DoorBrush` and `oneSizeFitsAll()` doodads.
- **P2 — Duplicated smart-pick priority**: `BrushRegistry::resolveBrushForTile()` (`BrushRegistry.cpp:304-411`) duplicates `BrushController::resolveBrushFromTile()` (`BrushResolutionDispatch.cpp:155-295`).
- **P2 — Reserved XML names & `AutoborderEngine::plan()` mutating `BrushRegistry::rng_`**: `BrushXmlReader.cpp:92-97` omits `"all"`/`"none"` check (`brushes.cpp:122,176`); `AutoborderEngine.cpp:332-334` mutates `registry->getRng()` inside `const plan()`.
- **P2 — `BrushSettingsTests` gated behind `gl` label** (`CMakeLists.txt:614`): `-LE gl` skips headless `BrushSettingsService` and `BrushToolOptionsModel` tests.
- **P2 — `DoodadBrushPreviewProvider` ignores `thickness` change; `HotkeyRegistry::hasConflict()` uses subset matching**: `DoodadBrushPreviewProvider.cpp:32-42` only checks variation and offsets; `HotkeyRegistry.cpp:43-50` calls `binding.matches()` (`(m & mods) == mods`) instead of exact equality.
- **P2 — `BrushController::eraseBrush()` early-returns on empty center tile** (`BrushStrokeModes.cpp:75-78`) even when footprint radius > 1 overlaps non-empty neighboring tiles.
- **Intentional Divergence — ImGui Better**: `PlaceholderBrush` (`PlaceholderBrush.h:7-23`), explicit DI without globals, pure `TileDiffList` planner without hijacking preview buffer, Bresenham stroke interpolation, and `Alt+Click` Lasso in selection mode.

### 7. Related data/ & XML Findings

- `data/1098/brushes/brushes.xml` brush type distribution (528 total `<brush>` tags): `doodad: 297`, `ground: 121`, `wall: 86`, `carpet: 13`, `table: 8`, `wall decoration: 3`. Reserved names `"all"`/`"none"`: `0` occurrences.
- **6 duplicate brush names (case-insensitive)** in `data/1098/brushes/brushes.xml`:
  - Forward declarations overwritten by full definitions: `ice` (lines 3, 140), `icy earth` (4, 1456), `icy mountain` (5, 1449), `snowy mountain` (6, 1442), `sand (thick border)` (627, 737).
  - Two full doodad definitions sharing a name: `mossy stone` (lines 8168 and 8242 — note `BrushRegistry::addBrush()` drops the first definition instead of merging).
- Line 1456 (`icy earth`) uses `lookid="6618"` (client sprite ID) while neighbors use `server_lookid="..."`; `BrushXmlReader.cpp:104-105` stores both in one untagged `uint32_t lookId`.
- `data/hotkeys.toml`: `Ctrl+0` collision at line 25 (`BRUSH_STORE_SLOT_0`) vs line 88 (`ZOOM_RESET`). Missing `BRUSH_SIZE_INC`/`BRUSH_SIZE_DEC`. `SHOW_SHADE` is `F9` (line 85), contradicting `HotkeyRegistry.cpp:134` (`Q`).
- Data directory coverage: Redux ships 37 version folders (including `1010`, `1020`, `1525-CrystalServer`, `740`..`970`); ImGui ships **27** version folders (`740`–`1330`: 26 complete + 1 truncated `1271` with 19/63 files, plus `fonts/` and `shaders/`). Deeper dataset parity belongs in `data-and-xml.md`.

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**:
  1. Establish single, unambiguous ownership for `variation`, `rotation`, `thickness`, `size`/`shape`, `hotkeys`, and `preview` refresh across `BrushController`, `BrushSettingsService`, `HotkeyController`, and `PreviewService`.
  2. Eliminate all 5 P0 bugs (`Ctrl+0`/`Q` collisions, `refreshCurrentBrush()` clobbering selection/preview, `Q` previous-brush overwrite, `Z`/`X`/`R` rotation-vs-variation mismatch, single-callback overwrite / `HouseBrush` preview mismatch / spawn-size clobber).
  3. Close P1 parity gaps: `[`/`]`/`+`/`-` size hotkeys + legacy progression option, `Shift`-drag rectangle/circle/wall-box/spawn-radius strokes, `D`+`Ctrl+Click` flood fill, `Randomize Doodads` toggle, `Draw on floor below` + offset config, `BrushSettingsPanel` & `BrushesPanel` fixes, `Position` bookmark hotkeys, `DoorResolver`, `BrushDisplayIdentity`, and duplicate-XML merge.
  4. Split headless brush-core tests out of `gl`-labeled `BrushSettingsTests` so CI `-LE gl` executes them.
- **Non-Goals**:
  - Do NOT port Redux globals (`g_gui`, `g_brushes`, `g_settings`, `g_doodad_preview`, `g_hotkeys`) or wxWidgets code.
  - Do NOT redesign individual brush placement rules owned by `ground-brush.md`, `wall-brush.md`, `doodad-brush.md`, `door-brush.md`, `creature-brush.md`, `spawn-brush.md`, or `data-and-xml.md`.
  - Do NOT hand-edit `Services/Brushes/*LookupTable.inc`.

### 2. Cross-Plan Dependencies

- **`doodad-brush.md` (CRITICAL — Variation/Rotation/Randomize contract)**:
  - `BrushCore` owns *routing* (`Z`/`X`/`R`, `Ctrl+Space`, `setBrushVariation`, `cycleBrushVariation`, `setBrushThickness`) and **per-brush variation memory**.
  - `DoodadBrush` owns `activeVariation_`, `thickness_`, and seedable layout generation (`DoodadPlacementPlanner`). Reconciled contract: `DoodadBrush` exposes `getTotalVariants()` / `getVariant(index)` for bounded single-alternative / non-scatter cycling **and** `supportsUnboundedVariation()` for scatter seed cycling (keeping `alternatives_.size()` bounds checks intact).
- **`ground-brush.md`**: coordinates `D`+`Ctrl+Click` flood fill (Step 6) and `Draw on floor below` (`punchGroundToFloorBelow`, Step 7) via `AutoborderEngine::plan()`.
- **`wall-brush.md` & `door-brush.md`**: coordinates `Shift`-drag hollow wall box, `WallDecoration` action family (move out of perimeter expansion), and `DoorResolver` in `AutoborderEngine` (Step 8).
- **`house-brush.md` / `flag-brush.md` / `town-temple-brush.md`**: confirms whether `HouseBrush` should expand with brush size (changing `getActionFamily()` to `GroundLike`) or stay single-tile (`singleTileOnly = true` in `BrushPreviewFactory`). Recommended default matching Redux `house_brush.h:49` (`canDrag()=true`, `oneSizeFitsAll()=false`): move `BrushType::House` to `GroundLike` so preview & commit both expand with footprint.
- **`creature-brush.md` & `spawn-brush.md`**: coordinate `default_spawn_radius_` isolation from `BrushSettingsService::size_x_/size_y_`, `CreatureBrush` per-brush direction variation `[0..3]`, and `MonsterBrush` weight field.
- **`data-and-xml.md`**: coordinates `BrushDisplayIdentity` (`server_lookid` vs `lookid`), duplicate-name merging in `BrushXmlReader` (especially `mossy stone` and forward declarations in `data/1098/brushes/brushes.xml`), and reserved-name validation.

### 3. Architecture & Layer Compliance

- **Strict layer compliance (`python tools/check_arch.py`)**:
  - `Domain/` (`HotkeyActionIds.h`, `HotkeyDefinitions.h`): pure data/constants only.
  - `Services/` (`BrushSettingsService`, `HotkeyRegistry`, `Autoborder/`, `Preview/`): zero `UI/` or `Rendering/` includes.
  - `Brushes/` (`BrushController`, `BrushRegistry`, `IBrush`, `BrushVariationOps`, `BrushStroke*`): depends on `Domain/` and `Services/`.
  - `Controllers/` (`HotkeyController`, `MapInputController`): never include sibling controllers.
  - `UI/` (`BrushSettingsPanel`, `BrushesPanel`, `MapPanelInput`, `BrushToolOptionsModel`): views call controller/service methods only.
- **File size budget (≤ 500 lines per file)**:
  - Watchlist: `BrushController.h` is **485 lines**, `MapInputController.cpp` is **487 lines**, `BrushStroke.cpp` is **439 lines**, `BrushRegistry.cpp` is **442 lines**, `BrushSettingsService.cpp` is **428 lines**.
  - Extract new logic into focused files and register each new `.cpp` in `ImguiMapEditor/CMakeLists.txt` `*_SOURCES`:
    - `ImguiMapEditor/Brushes/BrushFloodFill.h/.cpp` (`BRUSHES_SOURCES`)
    - `ImguiMapEditor/Brushes/BrushDragShapes.h/.cpp` (`BRUSHES_SOURCES`) — pure footprint/rect/circle/wall-box generators
    - `ImguiMapEditor/Tests/BrushCoreTests.cpp` (`add_tme_test(BrushCoreTests ... LABELS brush)`, headless — no `gl`)
- **Ownership contract table (single source of truth)**:

| State | Sole Owner | Mutation Path | Preview Sync |
| --- | --- | --- | --- |
| `shape`, `size_x/y`, `exact`, `aspect_locked`, `auto_border`, `preview_border`, `lock_doors`, `randomize_doodads`, `draw_on_floor_below`, `floor_below_offset_{x,y}`, `default_spawn_radius`, `default_spawn_time` | `Services::BrushSettingsService` | Panel / HotkeyController / BrushController → `BrushSettingsService::set*()` | Multi-listener `addListener()` / `ListenerToken` (replaces single `setOnSettingsChanged`) |
| `currentBrush_`, `previousBrushSelection_`, `brushHotkeys_[10]` (or `HotkeySlotManager` supporting Brush\|Position) | `Brushes::BrushController` (brushes) / `Services::HotkeyRegistry` (key bindings + optional slot persistence) | `setBrush()`, `restorePreviousBrush()`, `toggleSelectionTool()`, `store/recallSlot()` | `refreshPreviewProvider()` on brush *change* only |
| Per-brush `variation` (Doodad seed/alt index, Creature direction `0..3`) | Each `IBrush` instance (`DoodadBrush::activeVariation_`, `CreatureBrush::direction_`) | `BrushController::cycleBrushVariation(delta)` / `setBrushVariation(v)` → `currentBrush_->setVariation(...)` | `previewService_->notifyParametersChanged()` / `regenerate()` (never calls `setBrush()`) |
| `DoodadBrush::thickness_` | `DoodadBrush` (overrideable default in `BrushSettingsService` optional later) | `BrushController::setBrushThickness(t)` → `doodad->setThickness(t)` | `previewService_->regenerate()` (never calls `setBrush()`) |
| Active preview seed & tiles | `Services::Preview::PreviewService` (1 per `EditorSession`) | `DoodadBrushPreviewProvider` / `AutoborderBrushPreviewProvider` (accepting `const BrushRegistry*`, `const ClientDataService*`, and live `modifiers`) | `getCurrentSeed()` read at commit time |
| `Z`/`X`/`R` & `[`/`]`/`+`/`-` dispatch | `AppLogic::HotkeyController` | Selection rotate → Drawing variation → Hover rotate | Same frame via `PreviewService` |

### 4. Ordered Implementation Steps

1. **Resolve hotkey collisions & complete `HotkeyRegistry` formatting** (`data/hotkeys.toml`, `Services/HotkeyRegistry.cpp`, `Domain/HotkeyActionIds.h`, `CMakeLists.txt`):
   - Rebind `ZOOM_RESET` or `BRUSH_STORE_SLOT_0` (recommended: keep `Ctrl+0..9` for `BRUSH_STORE_SLOT_0..9` per RME parity, move `ZOOM_RESET` to `Ctrl+Shift+0` or `Ctrl+Numpad0` in both `data/hotkeys.toml:88` and `HotkeyRegistry.cpp:128`).
   - Change `SHOW_SHADE` in `HotkeyRegistry.cpp:134` from `GLFW_KEY_Q` to `GLFW_KEY_F9` (matches `data/hotkeys.toml:85`).
   - Add `BRUSH_SIZE_INC = "BRUSH_SIZE_INC"` (`[`, `+`) and `BRUSH_SIZE_DEC = "BRUSH_SIZE_DEC"` (`]`, `-`) to `Domain/HotkeyActionIds.h`, `HotkeyRegistry::createDefaults()`, `data/hotkeys.toml`, and `HotkeyController::handleBrushAction()`. Note: `HotkeyRegistry::formatShortcut()` (`HotkeyRegistry.cpp:62-90`) must handle `GLFW_KEY_LEFT_BRACKET`, `GLFW_KEY_RIGHT_BRACKET`, `GLFW_KEY_SPACE`, `GLFW_KEY_F9`, and Numpad keys.
   - Fix `HotkeyRegistry::hasConflict()` (`HotkeyRegistry.cpp:43-50`) to compare exact `binding.key == key && binding.mods == mods`, and sort ties deterministically in `findByKey()` (e.g. lowest `action_id` as deterministic fallback + startup `spdlog::warn` on duplicate exact bindings).
   - Update `CMakeLists.txt:721` exclude pattern from `"hotkeys.json"` to `"hotkeys.toml"`.

2. **Fix `BrushController` variation, thickness, `Q` previous-brush, and listener fan-out** (`Brushes/Core/IBrush.h`, `Brushes/BrushController.h/.cpp`, `Brushes/BrushVariationOps.cpp`, `Services/BrushSettingsService.h/.cpp`, `Services/Preview/DoodadBrushPreviewProvider.cpp`):
   - Add multi-listener API to `BrushSettingsService`:
     ```cpp
     using ListenerId = uint64_t;
     ListenerId addSettingsChangedListener(OnSettingsChangedCallback cb);
     void removeSettingsChangedListener(ListenerId id);
     ```
     Update `BrushController` to register/unregister cleanly via destructor RAII (remove overwriting `setOnSettingsChanged` calls at `BrushController.cpp:115,127`).
   - Add optional capability virtuals to `IBrush` (keeping `BrushController.h` ≤ 500 lines by moving inline getters to `.cpp` or trimming comments):
     ```cpp
     [[nodiscard]] virtual bool oneSizeFitsAll() const { return false; }
     [[nodiscard]] virtual bool canSmear() const { return true; }
     [[nodiscard]] virtual bool supportsUnboundedVariation() const { return false; }
     [[nodiscard]] virtual size_t getVariation() const { return 0; }
     ```
     Override `supportsUnboundedVariation() = true` on `DoodadBrush` (keeping `getTotalVariants()` / `getVariant(index)` for bounded single-alternative / non-scatter cycling and `alternatives_.size()` bounds checks intact, while scatter mode uses `supportsUnboundedVariation()` for seed cycling — aligned with `doodad-brush.md`), and `oneSizeFitsAll() = true` on `DoorBrush`, `HouseExitBrush`, `WaypointBrush`, `CreatureBrush`, `SpawnBrush`.
   - Fix `BrushController::setBrush(IBrush *brush)`:
     - Save outgoing brush *before* assigning: `if (currentBrush_ && currentBrush_ != brush) { previousBrushSelection_ = captureCurrentSelection(); }`.
     - Remove `variation_ = -1` global fallback: read `variation_ = static_cast<int>(currentBrush_->getVariation())` on activation (normalize to `[0, maxVar-1]` for bounded brushes, `max(0, v)` for unbounded).
     - `Q` (`restoreLastBrush()`) calls `applyResolvedSelection(*previousBrushSelection_)` so pressing `Q` toggles cleanly between the two most recent brushes (and restores last brush when in selection mode).
   - Rewrite `cycleBrushVariation(int delta)`, `setBrushVariation(int v)`, and `setBrushThickness(float t)` in `BrushVariationOps.cpp`:
     - **Do NOT call `refreshCurrentBrush()` or `setBrush()`**.
     - Update `currentBrush_->setVariation(...)` / `doodad->setThickness(...)` in place and call `previewService_->regenerate()` (or keep `previewService_->getCurrentSeed()` stable when only non-random params change; regenerate nonce when variation cycles for `DoodadBrush`!).
     - Track `lastThickness_` in `DoodadBrushPreviewProvider::checkSettingsChanged()` (`DoodadBrushPreviewProvider.cpp:32-42`).
   - Fix Spawn size isolation: remove `brushSettingsService_->setStandardSize(newSpawnSize)` from `BrushVariationOps.cpp:176` and `BrushSettingsPanel.cpp:329`. Only mutate `default_spawn_radius_` (and have `SpawnBrush` / `SpawnPreviewProvider` read exclusively from `getDefaultSpawnRadius()`).
   - Remove unused `brushSize_` fallback field from `BrushController.h:260-266,361` (or deprecate after verifying all callers pass `BrushSettingsService`).

3. **Align `Z`/`X`/`R` and `Ctrl+Space` in `HotkeyController`** (`Controllers/HotkeyController.h/.cpp`, `Brushes/BrushDoorOps.cpp`):
   - Extend `BrushController::rotateItemAt(pos, preferredItem, bool backwards = false)` (wait: if `ItemType` only stores forward `rotateTo`, derive reverse link from `ClientDataService` or cycle ring to reach predecessor cleanly, documenting fallback to forward if ring lookup unavailable).
   - Update `HotkeyController::handleBrushAction()` for `BRUSH_VARIATION_PREV` (`Z`) and `BRUSH_VARIATION_NEXT` (`X`) to follow Redux priority (`keyboard_handler.cpp:223-247`):
     1. If active selection non-empty → `SelectionActions::rotateSelection(*session)` (or single-item `rotateSelectedItem(backwards)`). Return `true` (do not fall through).
     2. Else if `brush_controller_->hasBrush()` and `(currentBrush->getMaxVariation() > 1 || currentBrush->supportsUnboundedVariation())` → `brush_controller_->cycleBrushVariation(isPrev ? -1 : +1)`.
     3. Else → `brush_controller_->rotateItemAt(hoveredTile, nullptr, isPrev)` (add `MapPanel::getHoveredTile()` accessor or pass cursor pos hook).
   - Keep `ROTATE_ITEM` (`R`) as explicit rotate (selection if non-empty, else hovered tile under cursor) so users used to `R` keep working.
   - *(Superseded)* `BRUSH_REFRESH_CURRENT` (`Ctrl+Space`) / `refreshPreviewOnly()` was removed per user feedback.

4. **Fix `MapInputController` click fallthrough, erase center guard, and preview/commit family parity** (`Controllers/MapInputController.cpp`, `Brushes/BrushStroke.cpp`, `Brushes/BrushStrokeModes.cpp`, `Brushes/Types/EraserBrush.h`, `Services/Preview/BrushPreviewFactory.cpp`, `Services/Autoborder/AutoborderEngine.cpp`):
   - `MapInputController::onLeftClick()` (`166-179`): always `return;` when `brush_controller_->hasBrush()` (do not fall through into selection mode when `applyBrush()` returns `false`).
   - `BrushController::eraseBrush()` (`BrushStrokeModes.cpp:75-78`): remove single-tile null early-return when footprint has > 1 tile; let `eraseExpandedCenter()` check each covered tile.
   - Move `BrushType::House` to `GroundLike` in `getActionFamily()` (`BrushStroke.cpp:131`) so it matches `ZoneBrushPreviewProvider` (multi-tile); move `BrushType::WallDecoration` to `DoorLike` / single-tile or its own non-perimeter path so multi-tile size does not drop interior offsets.
   - Set `EraserBrush::needBorders() { return true; }` (`EraserBrush.h:28`) to match Redux (`brush.h:281`).
   - Wire `MapPanelInput.cpp:157` (`Alt+Wheel` / `Shift+Wheel`) to `BrushSettingsService::increaseSize()` / `decreaseSize()` (legacy progression `0,1,2,4,6,8,11`) instead of linear `±1` (with an optional exact-mode `±1` rule if `isExactBrushSize()` is true).
   - Move `std::mt19937` inside `AutoborderEngine::plan()` (`AutoborderEngine.cpp:332-334`) as a local seeded engine so `plan()` never mutates `BrushRegistry::rng_`.
   - Pass `const Brushes::BrushRegistry*` + `const Services::ClientDataService*` + live `modifiers` into `AutoborderBrushPreviewProvider` (`AutoborderBrushPreviewProvider.h:22-24`, `AutoborderBrushPreviewProvider.cpp:128-134`, `BrushPreviewFactory.cpp:88-115`), keeping it strictly compatible with local `std::mt19937` in `AutoborderEngine::plan()`.
   - Remove dead helpers `makeSingleItemPreview` (`BrushPreviewFactory.cpp:75-86`) and `buildPreviewOffsets()` (`RawBrushPreviewProvider.cpp:20-45`).

5. **Implement `Shift`-drag geometric draw shapes & preview overlay** (`Brushes/BrushDragShapes.h/.cpp` [NEW], `Brushes/BrushController.h`, `Controllers/MapInputController.cpp`, `Services/Preview/PreviewService.h/.cpp`, `Presentation/Overlays/`):
   - Add pure generators in `BrushDragShapes.h/.cpp`:
     ```cpp
     struct DragShapePositions {
       std::vector<Domain::Position> toDraw;
       std::vector<Domain::Position> toBorder;
     };
     DragShapePositions buildWallBox(const Domain::Position &a, const Domain::Position &b);
     DragShapePositions buildFilledRect(const Domain::Position &a, const Domain::Position &b);
     DragShapePositions buildFilledCircle(const Domain::Position &a, const Domain::Position &b);
     std::pair<Domain::Position, int> buildSpawnRadiusDrag(const Domain::Position &a, const Domain::Position &b, int maxRadius);
     ```
   - Track `dragDrawStartPos_`, `isDragDrawActive_`, and pass live `mods` into `MapInputController::onLeftDragEnd(pos, mods, session)`.
   - On `Shift` + LMB drag when `currentBrush->canDrag()` (and not `draw_on_floor_below`), render preview via `PreviewService` / overlay and commit on release via single `HistoryManager` operation + `applyPlannedIntentWithHistory()` (for `SpawnBrush`, pass explicit radius without touching `BrushSettingsService`).

6. **Implement `D`+`Ctrl+Click` ground flood fill** (`Brushes/BrushFloodFill.h/.cpp` [NEW], `Controllers/MapInputController.cpp`):
   - Pure BFS (non-recursive, zero static arrays, avoiding Redux's stack overflow & static `processed[10000]`):
     ```cpp
     std::vector<Domain::Position> computeGroundFloodFill(
         const Domain::ChunkedMap &map, const Domain::Position &origin,
         const Brushes::GroundBrush &newBrush, int maxHalfExtent = 50,
         size_t maxTiles = 1600);
     ```
   - Commit via `applyPlannedIntentWithHistory()` inside one `HistoryManager` batch.

7. **Add `Randomize Doodads`, `Draw on floor below`, `BrushShape`/preset controls, and fix `BrushesPanel`** (`Services/BrushSettingsService.h/.cpp`, `UI/Panels/BrushSettingsPanel.cpp`, `UI/Helpers/BrushToolOptionsModel.cpp`, `UI/Ribbon/Panels/BrushesPanel.cpp`):
   - Add persisted fields to `BrushSettingsService`: `randomize_doodads_` (`brush.randomize_doodads`, default `false` — matching Redux `source/app/settings.cpp:492` and `doodad-brush.md`), `draw_on_floor_below_` (`brush.draw_on_floor_below`, default `false`), `floor_below_offset_x_/y_` (clamped `[-1, 1]`).
   - Gate `previewService_->regenerate()` in `paintDoodadRecordedPosition()` (`BrushController.cpp:377-379`) on `brushSettingsService_->getRandomizeDoodads()`.
   - Expose `BrushShape` (`Square`/`Circle`) toggle + 7 legacy size preset buttons (`0,1,2,4,6,8,11`), `Randomize Doodads` checkbox (for `Doodad`), `Draw on floor below` checkbox + offset popup (for `Ground`, delegating punch logic to `ground-brush.md`), and `Weight` input (for `MonsterBrush` on OTBM 5).
   - Replace hardcoded `ImVec2(26, 26)` in `BrushSettingsPanel.cpp:209,239,287` with `ImVec2(frame_h, frame_h)` (`AGENTS.md` §7), and tint thickness reset button neutrally when thickness is `100%`.
   - Fix `BrushesPanel.cpp`: wire Ground/Raw to restore last Ground/Raw brush (or disable with tooltip when none selected), add Hatch Window button, and read shortcut text dynamically from `HotkeyRegistry::formatShortcut()` instead of hardcoded `(G)`/`(R)`/`(S)`/`(E)`/`(H)`/`(W)`.

8. **Align XML loading & `0..9` bookmark slots** (`IO/BrushXmlReader.cpp`, `Brushes/BrushRegistry.cpp`, `Controllers/HotkeyController.cpp`):
   - Coordinate with `data-and-xml.md`: separate `server_lookid` vs client `lookid` on `IBrush` / `BrushDisplayIdentity`, reject `"all"`/`"none"` in `BrushXmlReader::parseBrush()`, merge duplicate brush definitions instead of overwriting in `BrushRegistry::addBrush()`, and assign a `BrushId` in `getOrCreatePlaceholderBrush()`.
   - Extend `HotkeySlotEntry` (`std::variant<ResolvedBrushSelection, Domain::Position>`) persisted via `ConfigService` or `hotkeys.toml`: in Selection mode `Ctrl+0..9` stores camera `Position`; in Brush mode stores active brush; `0..9` recalls either.
   - Deduplicate `BrushRegistry::resolveBrushForTile()` into a single shared helper used by `BrushController::resolveBrushFromTile()`.

### 5. Data / XML Updates

- **`data/hotkeys.toml`**:
  - Move `ZOOM_RESET` off `Ctrl+0` (e.g., `key = "0", mods = ["Ctrl", "Shift"]`) so `BRUSH_STORE_SLOT_0` owns `Ctrl+0`.
  - Add under `[bindings.brush]`:
    - `BRUSH_SIZE_INC = { key = "[" }` (and optional alias `"="`)
    - `BRUSH_SIZE_DEC = { key = "]" }` (and optional alias `"-"`)
- **`data/1098/brushes/brushes.xml`** (coordinate with `data-and-xml.md`):
  - Resolve duplicate `mossy stone` (`8168`, `8242`) and verify forward-declaration merging for `ice`, `icy earth`, `icy mountain`, `snowy mountain`, `sand (thick border)`.
  - Audit `lookid="6618"` (`icy earth`, line 1456) once `BrushDisplayIdentity` lands.

### 6. Verification & Test Plan

- **Architecture guard** (must pass with zero errors):
  - `python tools/check_arch.py`
- **Build & split headless test target**:
  - Split headless `testBrushSettingsServiceSizeAndFootprints()` + `testVisibilityHelpers()` out of `gl`-tagged `BrushSettingsTests` (`CMakeLists.txt:614`) into `BrushCoreTests` (`LABELS brush`), leaving `testPNGIconCacheLoading()` in `BrushSettingsTests` (`LABELS brush gl`).
  - Run:
    - `.\tools\build.ps1 BrushCoreTests -Test`
    - `.\tools\build.ps1 BrushSmoke -Test`
    - `.\tools\build.ps1 AutoborderSmoke -Test`
    - `.\tools\build.ps1 DoodadPreviewSmoke -Test`
    - `.\tools\build.ps1 DoodadPlanningSmoke -Test`
    - `.\tools\build.ps1 DoodadContextSmoke -Test`
    - `.\tools\build.ps1 WallBrushSmoke -Test`
    - `.\tools\build.ps1 -App`
    - `ctest --test-dir build-ninja -LE gl --output-on-failure`
- **Concrete `require(...)` cases in `Tests/BrushCoreTests.cpp`**:
  1. `HotkeyRegistry::createDefaults()` and loaded `data/hotkeys.toml`: `require(no exact (key, mods) duplicate across all bindings)` (catches `Ctrl+0` and `Q` regressions).
  2. `HotkeyRegistry::formatShortcut()`: `require` outputs `"["`, `"]"`, `"Space"`, `"F9"` (never `"?"`).
  3. `BrushController::setBrush()` & `restoreLastBrush()`: select A then B, `require(restoreLastBrush())` selects A, repeat selects B; switching A → B preserves A's variation and B's variation independently; initial `setBrush` starts at variation `0`, not `maxVar - 1`.
  4. `cycleBrushVariation()` / `setBrushVariation()` / `setBrushThickness()`: `require(onBrushActivatedCount == 0)` and `require(providerPointerUnchanged)` (no `setBrush()` re-entry, selection NOT cleared); `DoodadBrush` thickness change marks preview dirty.
  5. `BrushSettingsService` multi-listener fan-out: register 2 listeners, mutate size once, `require(count1 == 1 && count2 == 1)`; remove listener 1, mutate, `require(count1 == 1 && count2 == 2)`.
  6. Spawn-size isolation: set brush size to `4x4`, select `SpawnBrush`, set spawn radius to `7`, switch back to `GroundBrush`, `require(size_x == 4 && size_y == 4 && exact == false)`.
  7. `HouseBrush` preview/commit parity: with size `3x3`, `require(previewTiles.size() == 9)` and `applyBrush()` assigns house ID to all 9 tiles; `WallDecoration` does not drop interior offsets.
  8. `eraseBrush()` with size `3x3` on empty center tile adjacent to populated tile: `require(eraseBrush(center) == true)` and neighbor erased.
  9. `AutoborderEngine::plan()` purity: record `registry.getRng()` state before/after `plan()`, `require(rngStateUnchanged)`.
  10. `BrushDragShapes`: `buildWallBox({0,0,7},{2,2,7})` produces 8 perimeter tiles (excludes `{1,1,7}`); `buildFilledRect` produces 9; `buildFilledCircle` matches Redux radius formula; `buildSpawnRadiusDrag` clamps to `MAX_SPAWN_RADIUS`.
  11. `computeGroundFloodFill()`: fills bounded region of identical ground, stops at border ground and `maxHalfExtent` / `maxTiles` cap, never stack-overflows.
  12. `HotkeyController` `Z`/`X`/`R` priority: non-empty selection rotates (does NOT cycle brush variation); empty selection + doodad cycles variation; empty selection + non-variation brush rotates hovered tile.

### 7. Definition of Done

- [ ] `Ctrl+0` and `Q` hotkey collisions eliminated in both `data/hotkeys.toml` and `HotkeyRegistry::createDefaults()`; `BRUSH_SIZE_INC`/`DEC` (`[`/`]`/`+`/`-`) wired and `formatShortcut()` covers all bound keys.
- [ ] `cycleBrushVariation()`, `setBrushVariation()`, and `setBrushThickness()` mutate in place without calling `refreshCurrentBrush()`/`setBrush()` or clearing selection; initial variation is `0` and per-brush variations persist across switches.
- [ ] `Q` toggles cleanly between the two most recent brushes (and restores last brush from selection mode).
- [ ] `Z`/`X`/`R` follow agreed Selection → Drawing-variation → Hover-rotate priority aligned with `doodad-brush.md`.
- [ ] `BrushSettingsService` supports multiple listeners; Spawn size no longer clobbers standard brush size; `HouseBrush` and `WallDecoration` preview/commit match; `eraseBrush()` handles empty center tiles; `MapInputController::onLeftClick()` never falls through into selection while a brush is active.
- [ ] `Shift`-drag rectangle/circle/wall-box/spawn-radius strokes, `D`+`Ctrl+Click` flood fill, `Randomize Doodads`, `Draw on floor below` hook, `BrushShape`/preset controls, `Position` bookmark slots, and fixed `BrushesPanel` buttons/tooltips implemented.
- [ ] `AutoborderEngine::plan()` uses local RNG (zero mutation of `BrushRegistry::rng_`); dead helpers removed; `CMakeLists.txt` excludes `hotkeys.toml`.
- [ ] `BrushCoreTests` runs headless (no `gl` label) and passes alongside all existing brush/doodad/autoborder CTest targets and `python tools/check_arch.py`.
- [ ] Every modified/added `.cpp`/`.h` is ≤ 500 lines and explicitly listed in `ImguiMapEditor/CMakeLists.txt`.
