# CreatureBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Parity Verdict: Partial**

- Core single-tile creature placement, direction cycling (4 cardinal variations, default South), creature removal (`undraw`), LZ4 undo/redo (`TileSnapshot`), per-tile GPU sprite rendering, `lookItem` fallback, and brush picking work end-to-end.
- Three **P0** gaps break RME/OTBM 5 parity: `is_npc` is discarded by `CreatureBrush` and its XML callers (placed NPCs serialize as monsters), `canDraw()` is unimplemented (allows monsters in PZ, creatures on blocking tiles, and placement without spawns when `auto_create_spawn == false`), and OTBM 5 weighted spawns / alternatives / `Spawn::Kind` are dropped on load/save/undo.
- Engineering decision: **keep ImGui's unified `CreatureBrush` with a `CreatureKind` / `bool is_npc_` field** rather than porting Redux's `MonsterBrush`/`NpcBrush` subclass split — Redux's split only diverges in 3 tiny behaviors and introduced a real direction-drop regression in both subclasses.

### 2. How It Works in RME Redux

- **Class hierarchy** (`source/brushes/creature/`):
  - `CreatureBrush` (`creature_brush.h:29-76`, `creature_brush.cpp:33-130`): base class holding non-owning `CreatureType* creature_type`, `mutable std::unique_ptr<Sprite> creature_sprite_wrapper`, and `Direction current_direction = SOUTH` (`creature_brush.h:73-75`).
  - `MonsterBrush : CreatureBrush` (`monster_brush.h:11-18`, `monster_brush.cpp:16-62`): overrides `canDraw()` and `draw_creature()` for monsters.
  - `NpcBrush : CreatureBrush` (`npc_brush.h:11-18`, `npc_brush.cpp:16-60`): overrides `canDraw()` and `draw_creature()` for NPCs.
  - Factory (`source/game/materials.cpp:285-302`): `Materials::ensureCreatureBrush()` instantiates `NpcBrush` when `type->isNpc` else `MonsterBrush`.
- **Capabilities & variation** (`creature_brush.h:50-70`, `creature_brush.cpp:109-115`):
  - `canDrag() == false`, `canSmear() == true`, `oneSizeFitsAll() == true`.
  - `getMaxVariation() == 4`, `setVariation(int32_t)` clamps `[0, 3]` to `Direction` (`NORTH=0, EAST=1, SOUTH=2, WEST=3`).
- **`canDraw()` rules**:
  - Base `CreatureBrush::canDraw()` (`creature_brush.cpp:83-97`): requires `creature_type && tile && !tile->isBlocking()`, `(tile->getLocation()->getSpawnCount() != 0 || g_settings.getInteger(Config::AUTO_CREATE_SPAWN))`, and `!tile->isPZ() || creature_type->isNpc`.
  - `MonsterBrush::canDraw()` (`monster_brush.cpp:20-29`): same checks, returns `!tile->isPZ()`.
  - `NpcBrush::canDraw()` (`npc_brush.cpp:20-29`): same checks, allows PZ and non-PZ tiles.
  - Blocking/PZ flags: `Tile::isBlocking()` tests `statflags & TILESTATE_BLOCKING` (`source/map/tile.h:49,128-130`); `Tile::isPZ()` tests `mapflags & TILESTATE_PROTECTIONZONE` (`source/map/tile.h:133-135`).
- **`draw()` / `draw_creature()` / `undraw()`**:
  - `CreatureBrush::draw()` (`creature_brush.cpp:103-107`) asserts `tile` and `parameter` then calls virtual `draw_creature()`.
  - `CreatureBrush::undraw()` (`creature_brush.cpp:99-101`): `tile->creature.reset()` (leaves any auto-created spawn intact).
  - Base `draw_creature()` (`creature_brush.cpp:117-130`): checks `canDraw`, calls `undraw`, auto-creates `Spawn(1)` if `tile->spawn == nullptr && tile->getLocation()->getSpawnCount() == 0`, constructs `Creature(creature_type)`, sets `current_direction` and `g_gui.GetSpawnTime()`.
  - `MonsterBrush::draw_creature()` (`monster_brush.cpp:31-62`): auto-creates `Spawn(1)`; if `map->supportsZones()` (`map.h:159-161`, i.e. `MAP_OTBM_5`), calls `addKind(Spawn::MONSTERS)` on `tile->spawn` or every covering spawn from `full_map->getSpawnList(tile)`; sets `spawn_time` and `weight` from `g_gui.GetDefaultCreatureWeight()` when `> 0`. **Bug in Redux**: omits `tile->creature->setDirection(current_direction)`.
  - `NpcBrush::draw_creature()` (`npc_brush.cpp:31-60`): same OTBM 5 flow with `Spawn::NPCS` and `tile->creature->markAsNpcSpawn()`. **Bug in Redux**: also omits `tile->creature->setDirection(current_direction)`.
- **Domain & OTBM 5 model**:
  - `Creature` (`source/game/creature.h:38-122`, `creature.cpp:25-90`): stores `type_name`, `direction`, `spawntime` (default `60`), `weight` (`uint32_t`, default `0`), `std::vector<SpawnAlternative> alternatives`, `bool npc_spawn = false`, `saved`, `selected`. `isNpc()` (`creature.h:136-145`) checks `npc_spawn` first, falling back to `g_creatures[type_name]->isNpc` (resolving monster/NPC name collisions).
  - `Spawn` (`source/game/spawn.h:26-91`): `enum Kind : uint8_t { MONSTERS = 1, NPCS = 2 }`, `int size`, `int npc_size = 0`, `uint8_t kinds = 0`.
  - `MapXMLIO` (`source/io/map_xml_io.cpp:97-111,211-241,254-364,409-560`): preserves `weight`, `alternatives`, `npc_spawn`, `Spawn::Kind`, and dual `npc_size`; synthesizes missing `CreatureType` placeholders (`map_xml_io.cpp:535-538`).
  - `CreatureDatabase` (`source/game/creatures.cpp:77-219,387-432`): loads `<creatures>`, `<monsters>`, or `<npcs>` roots; accepts attributes on node or child `<look type/item/lookex/typeex/addon/addons/head/body/legs/feet>`; supports `lookaddons` (plural) and `lookaddon` (singular); exports non-standard creatures via `saveToXML()` (`creatures.cpp:503-534`).
- **UI & tools**:
  - `ToolOptionsSurface` (`source/ui/tool_options_surface.cpp:208-226,402-408,584-589,841-872`): shows `Place spawn with creature`, `Spawntime`, `Spawn Size`, and `Weight` (`0..100000`, shown only when `active_brush->is<MonsterBrush>()` and `MAP_OTBM_5`).
  - `CreaturePropertiesWindow` (`source/ui/properties/creature_properties_window.cpp:30-43,72-81`): edits `spawntime` (`1..86400`) and `direction` (`0..3`).
  - `AUTO_CREATE_SPAWN` defaults to `false`, `DEFAULT_SPAWNTIME` to `60`, `CURRENT_SPAWN_RADIUS` to `5`, `MAX_SPAWN_RADIUS` to `30` (`source/app/settings.cpp:428-431`).
  - `DrawOperations` (`source/editor/operations/draw_operations.cpp:408-430`) and `DrawingController` (`source/rendering/ui/drawing_controller.cpp:117-146`) handle click/smear/Ctrl-erase through `BatchAction` undo/redo.

### 3. How It Works in Tibia ImGui

- **Single unified class** (`ImguiMapEditor/Brushes/Types/CreatureBrush.h:8-32`, `CreatureBrush.cpp:12-83`):
  - Stores `std::string name_`, `Domain::Outfit outfit_`, `uint8_t direction_ = 2` (South). **No `is_npc` / `CreatureKind` member.**
  - `getType()` returns `BrushType::Creature`; `getLookId()` returns `outfit_.lookType`; `getPreviewDescriptor()` returns `BrushPreviewDescriptor::creature(outfit_)` (`CreatureBrush.h:15-19`).
  - `getMaxVariation()` returns `4`; `setVariation(index)` sets `direction_ = index % 4` (`CreatureBrush.h:24-26`).
  - Does **not** override `canDraw()` (inherits `IBrush::canDraw()` returning `true` at `Brushes/Core/IBrush.h:188-191`) or `isDraggable()` (inherits `true` at `IBrush.h:196`).
- **Stroke & input dispatch**:
  - `BrushController::getActionFamily()` (`Brushes/BrushStroke.cpp:129-135`) routes `BrushType::Creature` to `PointLike` -> `continueDoorLikeStroke()` (`Brushes/BrushStrokeModes.cpp:192-212,239-241`), drawing along Bresenham drag lines as a single `HistoryManager` operation.
  - `MapInputController` (`Controllers/MapInputController.cpp:167-179,238-253`) supports click and drag, with `GLFW_MOD_CONTROL` selecting erase mode (`undraw`).
  - `BrushController::cycleBrushVariation()` (`Brushes/BrushVariationOps.cpp:121-142`) cycles direction and calls `refreshCurrentBrush()`, rebuilding the preview provider.
  - `BrushController::adjustBrushSize()` (`Brushes/BrushVariationOps.cpp:171-179`) adjusts `default_spawn_radius_` and `standardSize` `[1, 15]` while a creature brush is active.
- **`draw()` & `undraw()`** (`Brushes/Types/CreatureBrush.cpp:16-83`):
  - Creates `Domain::Creature`, assigns `name_`, `outfit_`, `position`, `direction_`, and `spawn_time` from `ctx.brushSettings->getDefaultSpawnTime()`. Never sets `creature->is_npc`.
  - Sets `tile->setCreature(std::move(creature))` and `tile->setCreatureBrushId(ctx.ownerBrushId)`.
  - If `ctx.brushSettings && ctx.brushSettings->getAutoCreateSpawn()`: scans square `[-10, +10]` (`kMaxSpawnSearchRadius = 10` at line 42) for any tile with `hasSpawn()` covering `pos` (`abs(dx) <= spawnRadius && abs(dy) <= spawnRadius`). If none found, creates `Domain::Spawn(tile->getPosition(), ctx.brushSettings->getDefaultSpawnRadius())` and calls **`tile->setSpawnBrushId(ctx.ownerBrushId)`** (bug: stamps `CreatureBrush`'s ID).
  - `undraw()` calls `tile->removeCreature()`, `tile->setCreatureBrushId(InvalidBrushId)`, and `map.markChanged()` unconditionally.
- **Preview & rendering**:
  - `BrushPreviewFactory` (`Services/Preview/BrushPreviewFactory.cpp:59-67`) constructs `CreaturePreviewProvider(name, settings, direction)`.
  - `CreaturePreviewProvider` (`Services/Preview/CreaturePreviewProvider.cpp:45-70`) emits a single 1x1 `PreviewTileData` with `creature_name` and `creature_direction`. No blocking/PZ/spawn validation and no auto-spawn preview.
  - `PreviewOverlay` (`Presentation/Overlays/PreviewOverlay.cpp:176-193`) looks up `clientData->getCreatureType(name)` (misses inline XML creatures only in `BrushRegistry`), renders `lookType > 0 || lookItem > 0` with `tile.creature_direction` and elevation offset.
  - `SpawnLabelOverlay` (`Presentation/Overlays/SpawnLabelOverlay.cpp:88-114`) draws creature name labels over the visible area.
- **Domain, History & IO**:
  - `Domain::Creature` (`Domain/Creature.h:15-50`): `name`, `spawn_time = 60`, `direction = 2`, `is_npc = false`, `outfit`, `x/y/z`, `selected`. Missing `weight` and `alternatives`.
  - `Domain::Spawn` (`Domain/Spawn.h:17-32`): `position`, `radius`, `selected`. Missing `kinds` and `npc_size`.
  - `TileSnapshot` (`Domain/History/TileSnapshot.cpp:241-268,348-378`) and `TileOps::hasSameState` (`Domain/TileOps.cpp:182-210`) serialize/compare `name`, `spawn_time`, `direction`, `is_npc`, and full `outfit`.
  - `IO::CreatureXmlReader` (`IO/CreatureXmlReader.cpp:11-139`) strictly requires `<creatures>` root; supports nested `<monsters>/<monster>`, `<npcs>/<npc>`, and flat `<creature type="...">`, `<monster>`, `<npc>`; reads `lookaddon` (not `lookaddons`) and only attributes directly on the creature node (no child `<look>` node).
  - `IO::SpawnXmlReader` (`IO/SpawnXmlReader.cpp:60-194`) supports `<spawns>`, `<monsters>`, `<npcs>` roots and `SpawnKindFilter`; ignores `weight` and drops duplicate/alternative monsters on the same tile with a warning (`lines 177-181`).
  - `IO::SpawnXmlWriter` (`IO/SpawnXmlWriter.cpp:49-140`) writes `name`, `x`, `y`, optional `z` (OTBM 5), `spawntime` (`max(1, ...)`), `direction`; omits `weight` and alternatives.
  - `Services::ClientDataService` (`Services/ClientDataService.h:175-176`, `.cpp:272-283,337-340`) indexes `creature_map_` by lowercase `name` only (no monster/NPC key split).
  - `MapLoadingClientData.cpp:233-243`, `IO/MaterialsXmlReader.cpp:130-141`, and `IO/TilesetXmlReader.cpp:190-206` construct `CreatureBrush(name, outfit)` dropping `is_npc`.
  - `MapLoadingSidecars.cpp:215-238` (`tryLoadCreatures`) loads only a single `creatures.xml`.
  - `UI::CreaturePropertiesDialog` (`UI/Dialogs/Properties/CreaturePropertiesDialog.cpp:30-60`) and `PropertyPanelRenderer` (`UI/Widgets/Properties/PropertyPanelRenderer.cpp:462-470`, `PropertyWidgets.cpp:204-212`) edit `spawn_time` (clamped `10..86400`) and `direction` (`0..3`).
  - `UI::ImportMonstersDialog` (`UI/Dialogs/Import/ImportMonstersDialog.cpp`) is rendered at `Application/Frame/RenderOrchestrator.cpp:200` with its `Result` discarded.
  - `UI::BrushSettingsPanel` (`UI/Panels/BrushSettingsPanel.cpp:262-347`) exposes `Spawntime` (`0..86400`), `Spawn Size` (`1..15`), and `Place spawn with creature`; no `Weight` input.
  - `BrushToolOptionsModel::hasSpawnControls()` (`UI/Helpers/BrushToolOptionsModel.cpp:51-53`) matches both `Creature` and `Spawn`.
  - `PaletteGridFilter.cpp:328-333`, `PaletteGridModel.cpp:69,104`, and `BrushTooltipCollector.cpp:434-435` render single South preview / 1-column card for `BrushType::Creature`.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| Class design | `CreatureBrush` + `MonsterBrush` + `NpcBrush` | Unified `CreatureBrush` (missing `isNpc`) | Partial | Intentional Divergence (keep unified + add `isNpc_`) |
| `is_npc` propagation on placement | `Creature(type)` + `markAsNpcSpawn()` | Never set by `CreatureBrush` or XML callers | Missing | **P0** |
| `canDraw()` PZ rule (block monsters in PZ, allow NPCs) | `monster_brush.cpp:25`, `npc_brush.cpp:25` | No override (`IBrush::canDraw` returns `true`) | Missing | **P0** |
| `canDraw()` blocking tile check | `!tile->isBlocking()` | No override | Missing | **P0** |
| `canDraw()` spawn / `AUTO_CREATE_SPAWN` gate | `getSpawnCount() != 0 \|\| AUTO_CREATE_SPAWN` | Always draws; ignores setting when off | Missing | **P0** |
| OTBM 5 `Spawn::Kind` (`MONSTERS`/`NPCS`) | `Spawn::addKind()` on tile & covering spawns | Missing from `Domain::Spawn` | Missing | **P0** |
| OTBM 5 `weight` & `SpawnAlternative` | Stored, loaded, saved (`map_xml_io.cpp`) | Dropped on load (`SpawnXmlReader.cpp:177-181`) | Missing | **P0** |
| Auto-spawn owner brush ID | N/A (no owner brush IDs) | Sets `CreatureBrush` ID (`CreatureBrush.cpp:65`) | Bug | **P1** |
| Auto-spawn search radius | `TileLocation::getSpawnCount()` (exact) | Hardcoded `kMaxSpawnSearchRadius = 10` | Bug | **P1** |
| Auto-spawn created radius | Hardcoded `Spawn(1)` | Uses `default_spawn_radius_` (better) | Better | Intentional Divergence — ImGui Better |
| Facing direction applied on placement | Dropped in `MonsterBrush`/`NpcBrush` | Applied (`CreatureBrush.cpp:26`) | Better | Intentional Divergence — ImGui Better |
| Direction variation cycling (0..3) | `getMaxVariation()==4`, `clamp` | `getMaxVariation()==4`, `% 4` | Full | — |
| Drag smear & single undo batch | `canDrag=false, canSmear=true` | `PointLike` Bresenham smear, 1 undo op | Full | — |
| `undraw()` removes creature, keeps spawn | `tile->creature.reset()` | `tile->removeCreature()`, always `markChanged()` | Partial | **P2** |
| Preview 1x1 + direction + `lookItem` | `CreatureBrush::getSprite()` | `CreaturePreviewProvider` + `PreviewOverlay` | Partial | **P1** |
| Preview validity tint & auto-spawn preview | None | None (plus inline creature lookup miss) | Missing | **P1** |
| `CreatureXmlReader` `<monsters>`/`<npcs>` roots | Supported (`creatures.cpp:397-406`) | Rejected (`CreatureXmlReader.cpp:12`) | Missing | **P1** |
| `lookaddons` plural & child `<look>` parsing | Supported (`creatures.cpp:108-203`) | Only `lookaddon` on parent node | Missing | **P1** |
| Monster/NPC name collision handling | `npc_spawn` flag + `isNpc()` check | Single lowercase map, overwrites collision | Missing | **P1** |
| Default creature weight UI (OTBM 5) | `ToolOptionsSurface` (`0..100000`) | Missing | Missing | **P1** |
| `spawntime` clamp consistency | `1..86400` UI, fallback `60` on load | `0..86400` / `10..86400` / reject `<=0` / `max(1)` | Bug | **P2** |
| `ImportMonstersDialog` execution | Working import flow | Discards return value (`RenderOrchestrator.cpp:200`) | Missing | **P2** |
| `TilesetXmlWriter` preserves `type="npc"` | N/A | Omits `type` attribute (`TilesetXmlWriter.cpp:60-62`) | Partial | **P2** |
| Missing creature placeholder synthesis | `addMissingCreatureType()` | None (renders invisible) | Partial | **P1** |
| Undo/redo serialization | Deep copy `Tile` | LZ4 `TileSnapshot` (missing `weight`/`alts`) | Partial | **P0** (covered with P0-3) |
| Palette 1-col South preview card | Supported | `PaletteGridModel`/`BrushTooltipCollector` | Full | — |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Direction preserved on placement**: `CreatureBrush::draw()` (`CreatureBrush.cpp:26`) applies `direction_` for every placed creature, avoiding Redux's bug where `MonsterBrush::draw_creature()` and `NpcBrush::draw_creature()` silently leave every placed creature facing South.
- **Configurable auto-spawn radius**: Uses `ctx.brushSettings->getDefaultSpawnRadius()` (`CreatureBrush.cpp:62`) rather than Redux's hardcoded `Spawn(1)`.
- **Unified class without Redux globals**: Explicit dependency injection via `DrawContext` (`IBrush.h:114-130`), zero `g_gui`/`g_creatures`/`g_settings` globals, RAII `std::unique_ptr` ownership throughout.
- **Compact `Tile` layout**: `TileExtraData` (`Domain/Tile.h:59-85`) lazily allocates creature/spawn state so tiles without creatures stay small.
- **Deterministic LZ4 undo/redo**: `HistoryManager` + `TileSnapshot` compresses snapshots automatically and keeps exact `creature_brush_id` / `spawn_brush_id` ownership metadata.
- **Decoupled preview pipeline**: `PreviewService` + `CreaturePreviewProvider` + `PreviewOverlay` keeps rendering out of `Brushes/` and `Services/`, supporting both `lookType` and `lookItem` previews.
- **Per-creature brush ID binding**: `BrushRegistry::getBrushForCreature()` avoids collisions between creature names and doodad/wall brushes (e.g. creature `"Bones"` vs doodad `"bones"`, noted in `MaterialsXmlReader.cpp:131-132`).

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **P0-1 — `is_npc` dropped across `CreatureBrush` and XML loaders**: `CreatureBrush` (`Brushes/Types/CreatureBrush.h:10`, `.cpp:12-34`) accepts only `(name, outfit)` and never sets `creature->is_npc`. All three construction sites drop `is_npc`: `Application/MapLoadingClientData.cpp:237-238`, `IO/MaterialsXmlReader.cpp:135-136`, and `IO/TilesetXmlReader.cpp:190,202-203` (computes `bool isNpc` and discards it). On OTBM 5 save (`IO/SpawnXmlWriter.cpp:111,120`), every newly placed NPC is misclassified into `-monster.xml`.
- **P0-2 — Missing `canDraw()` enforcement**: `CreatureBrush` inherits `IBrush::canDraw()` returning `true` (`IBrush.h:188-191`). Wait: note `DrawContext` isn't passed to `canDraw(map, pos)`, so `CreatureBrush` cannot see `auto_create_spawn` unless either `BrushSettingsService*` is injected into `CreatureBrush` (matching `SpawnBrush::setSettingsService` at `SpawnBrush.h:36-38`) or a `canDraw(map, pos, ctx)` overload is added. Missing checks: (a) tile exists & not blocking (`ItemFlag::Unpassable` on ground or items, `Domain/ItemType.h:44,361`), (b) covering spawn exists OR `auto_create_spawn == true`, (c) `!tile->hasFlag(TileFlag::ProtectionZone)` when `!isNpc_`.
- **P0-3 — OTBM 5 weighted spawns / alternatives / `Spawn::Kind` data loss**: `Domain::Creature` (`Domain/Creature.h:15-50`) lacks `uint32_t weight = 0` and `std::vector<SpawnAlternative> alternatives`; `Domain::Spawn` (`Domain/Spawn.h:17-32`) lacks `uint8_t kinds = 0` (`Monsters = 1, Npcs = 2`) and `int32_t npc_size = 0`. `IO/SpawnXmlReader.cpp:177-181` discards duplicate/alternative monsters on load (permanent data loss on save); `IO/SpawnXmlWriter.cpp:120-131` omits `weight` and alternatives; `Domain/History/TileSnapshot.cpp:241-268,348-378` and `Domain/TileOps.cpp:182-210` do not serialize or compare them.
- **P1-1 — Auto-created spawn gets wrong owner brush ID**: `Brushes/Types/CreatureBrush.cpp:65` calls `tile->setSpawnBrushId(ctx.ownerBrushId)`, stamping the `CreatureBrush`'s ID on the spawn. `BrushResolutionDispatch.cpp:87-88` (`BrushPickMode::Spawn`) then selects `CreatureBrush` instead of `SpawnBrush`. Fix: pass `InvalidBrushId` (so line 93 falls back to `&spawnBrush_`) or resolve `SpawnBrush`'s ID via `ctx.brushRegistry`.
- **P1-2 — Auto-spawn search radius hardcoded to 10**: `Brushes/Types/CreatureBrush.cpp:42` uses `constexpr int kMaxSpawnSearchRadius = 10`, whereas `BrushSettingsService::MAX_SPAWN_RADIUS = 15` (`BrushSettingsService.h:42`) and `PropertyPanelRenderer.cpp:453` allow radius `30`. Existing spawns with radius 11..30 are missed, creating duplicate overlapping spawns.
- **P1-3 — Split OTBM 5 creature XML loading & name collisions**: `IO/CreatureXmlReader.cpp:12` rejects `<monsters>` / `<npcs>` root nodes, line 106 ignores `lookaddons` (plural), and lines 97-136 ignore child `<look ...>` nodes. `MapLoadingSidecars.cpp:215-238` only loads `creatures.xml`, never `monsters.xml` + `npcs.xml`. `ClientDataService::creature_map_` (`ClientDataService.h:176`) and `BrushRegistry` key creatures by lowercase name only, losing 17 overlapping names in Redux `1525-CrystalServer`. Also missing `CreatureType` placeholder synthesis for unknown creatures loaded by `SpawnXmlReader`.
- **P1-4 — Missing default creature weight setting & UI**: No `default_creature_weight_` in `Services/BrushSettingsService.h` and no Weight input (`0..100000`) in `UI/Panels/BrushSettingsPanel.cpp` for OTBM 5 monster brushes (Redux `tool_options_surface.cpp:208-226,584-589`).
- **P1-5 — Preview gaps**: `CreaturePreviewProvider` (`Services/Preview/CreaturePreviewProvider.cpp:45-70`) does not reflect `canDraw()` failure (no blocked/PZ tint) and does not show the auto-created spawn radius outline when `auto_create_spawn` is enabled. `PreviewOverlay.cpp:176-193` queries only `clientData->getCreatureType(name)`, missing inline `<creature>` entries created in `TilesetXmlReader.cpp:202-206`.
- **P2-1 — Inconsistent `spawn_time` clamps**: `BrushSettingsService.cpp:362,390` and `BrushSettingsPanel.cpp:316` allow `0..86400`; `CreaturePropertiesDialog.cpp:40` and `PropertyWidgets.cpp:209` clamp `10..86400` (preventing 1..9s edits); `SpawnXmlReader.cpp:139` rejects `<= 0` (drops creature!); `SpawnXmlWriter.cpp:128-129` clamps `max(1, ...)`. Align all layers to `1..86400` (with fallback `default_spawn_time` on XML load `<= 0`).
- **P2-2 — Unwired `ImportMonstersDialog`**: `Application/Frame/RenderOrchestrator.cpp:200` calls `dialogs.import_monsters.render()` and discards its `Result`.
- **P2-3 — No-op `undraw()` marks map changed**: `Brushes/Types/CreatureBrush.cpp:76-83` calls `map.markChanged()` even when `!tile->hasCreature()`.
- **P2-4 — `TilesetXmlWriter` drops `type`**: `IO/TilesetXmlWriter.cpp:60-62` writes `<creature name="..."/>` without `type="npc"` / `type="monster"`.
- **Intentional Divergence — ImGui Better**: Keeping unified `CreatureBrush` with `CreatureKind` / `bool is_npc_` instead of Redux's `MonsterBrush` / `NpcBrush` subclasses (eliminates subclass boilerplate, `BrushType` churn, and Redux's direction-drop regression); preserving `direction_` on placement; honoring `default_spawn_radius_` instead of Redux's hardcoded `Spawn(1)`.

### 7. Related data/ & XML Findings

- **Missing client version folders**: ImGui `data/` has 29 directories vs Redux's 38. Missing from ImGui: `1010`, `1020`, `1021`, `1030`, `1031`, `1035`, `1041`, `1077`, `10100`, `1525-CrystalServer`.
- **Zero NPC definitions in ImGui `data/`**: Across all 26 `data/*/creatures/creatures.xml` files in ImGui, `type="npc"` count is **0**. (`data/1098/creatures/creatures.xml` is byte-length identical to Redux: 673 lines.)
- **OTBM 5 split data (`data/1525-CrystalServer/`) in Redux**:
  - `creatures/monsters.xml`: root `<monsters>`, 1,834 `<monster>` entries, uses `lookaddons=` (plural) and `lookitem=`.
  - `creatures/npcs.xml`: root `<npcs>`, 1,080 `<npc>` entries, uses `lookaddon=` (singular) and `lookitem=`.
  - `tilesets/creatures/Monsters.xml` and `NPCs.xml`: included by `palettes.xml:110-115`.
- **17 exact case-insensitive monster/NPC name collisions in `1525-CrystalServer`**: `armenius`, `bright percht sleigh`, `cobra`, `cold percht sleigh`, `dark percht sleigh`, `demon skeleton`, `nomad`, `oberon's bile`, `oberon's hate`, `oberon's ire`, `oberon's spite`, `orc berserker`, `pig`, `pythius the rotten`, `the first dragon`, `the forgemaster`, `yalahari`. Any unified lowercase-name-only map (`ClientDataService::creature_map_`, `BrushRegistry`) overwrites one entry with the other.

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**:
  1. Add `CreatureKind` (`Monster`/`Npc`) / `bool is_npc_` to unified `CreatureBrush` and propagate it from all loaders and XML writers.
  2. Enforce RME-parity `canDraw()` rules (non-blocking tile, covering spawn or `auto_create_spawn`, PZ blocks monsters only).
  3. Extend `Domain::Creature`, `Domain::Spawn`, `TileSnapshot`, `TileOps`, `SpawnXmlReader`, and `SpawnXmlWriter` for OTBM 5 `weight`, `SpawnAlternative`, `Spawn::Kind`, and `npc_size`.
  4. Fix `CreatureBrush` auto-spawn owner ID bug (`InvalidBrushId`), search radius (`30` / chunk scan), `spawn_time` clamping (`1..86400`), no-op `undraw()`, preview validity tint, and `CreatureXmlReader` split-file support.
  5. Add headless unit tests verifying every rule and OTBM 5 round-trip.
- **Non-Goals**:
  - Do **not** split `CreatureBrush` into `MonsterBrush` / `NpcBrush` subclasses.
  - Do **not** port Redux globals (`g_gui`, `g_creatures`, `g_settings`) or wxWidgets dialogs.
  - Do **not** add UI editing for `SpawnAlternative` lists yet (preserve cleanly across load/save/undo, matching Redux).
  - Do **not** copy `data/1525-CrystalServer/` without explicit asset/version approval (track as separate data task).

### 2. Cross-Plan Dependencies

- **`spawn-brush.md` (shared P0-3)**: Shares `Domain::Spawn::{kinds, npc_size}`, `TileSnapshot`, `TileOps`, `SpawnXmlReader`, `SpawnXmlWriter`, and unified `MAX_SPAWN_RADIUS = 30` constant (`Core/Config.h`). Land domain/IO schema changes **once** before either brush executes OTBM 5 tests.
- **OTBM 5 / `MapLoadingSidecars`**: `tryLoadCreatures()` (`Application/MapLoadingSidecars.cpp:215-238`) and `ClientDataService` must load `monsters.xml` + `npcs.xml` and disambiguate colliding names by `(name, is_npc)`.
- **Eraser / Properties / Validator**: `CreaturePropertiesDialog` and `PropertyWidgets::inputSpawnTime` share the `1..86400` clamp; future `SpawnValidator` depends on `Spawn::kinds` and shared tile-blocking helper.
- **Import dialog wiring**: `RenderOrchestrator.cpp:200` requires a dedicated `Presentation/Dialogs/ImportMonstersController` (separate small task using `SpawnXmlReader`).

### 3. Architecture & Layer Compliance

- All changes honor `AGENTS.md` forbidden-dependency rules (`python tools/check_arch.py`):
  - `Domain/` stays pure (`Creature.h`, `Spawn.h`, `Tile.h`, `TileOps.cpp`, `History/TileSnapshot.cpp`) — no `IO/`, `Services/`, `Rendering/`, or `UI/` includes.
  - `IO/` (`CreatureXmlReader`, `SpawnXmlReader`, `SpawnXmlWriter`, `MaterialsXmlReader`, `TilesetXmlReader`, `TilesetXmlWriter`) depends only on `Domain/`/`Core/`/`Brushes/` (matching existing `TilesetXmlReader.cpp:4`).
  - `Services/` (`BrushSettingsService`, `ClientDataService`, `Preview/CreaturePreviewProvider`) remains UI- and Rendering-free.
  - `Brushes/` (`CreatureBrush`, `BrushController`) stays ImGui- and Rendering-free.
  - All modified files stay `<= 500` lines; any new `.cpp` must be added to `ImguiMapEditor/CMakeLists.txt` `*_SOURCES`.
  - Keep `CreatureBrush` unified — no subclassing, no singletons, no raw owning pointers.

### 4. Ordered Implementation Steps

1. **Shared OTBM 5 Domain & Constants** (`Core/Config.h`, `Domain/Creature.h`, `Domain/Spawn.h`, `Domain/TileOps.cpp`, `Domain/History/TileSnapshot.cpp`):
   - Add `Config::Spawn::MIN_RADIUS = 1`, `MAX_RADIUS = 30`, `MIN_SPAWN_TIME = 1`, `MAX_SPAWN_TIME = 86400`, `DEFAULT_SPAWN_TIME = 60` in `Core/Config.h`.
   - In `Domain/Creature.h`, add:
     ```cpp
     struct SpawnAlternative {
       std::string name;
       int32_t spawn_time = 60;
       int32_t direction = 2;
       uint32_t weight = 0;
       bool operator==(const SpawnAlternative&) const = default;
     };
     ```
     and fields `uint32_t weight = 0; std::vector<SpawnAlternative> alternatives;`.
   - In `Domain/Spawn.h`, add `enum Kind : uint8_t { Monsters = 1, Npcs = 2 };`, `uint8_t kinds = 0;`, `int32_t npc_size = 0;`, `void addKind(Kind k) { kinds |= static_cast<uint8_t>(k); }`.
   - Update `TileSnapshot.cpp:241-268,348-378` and `TileOps.cpp:182-210` to serialize, restore, and compare `spawn->kinds`, `spawn->npc_size`, `creature->weight`, and `creature->alternatives`. (Bump snapshot version if needed; preserve backward compatibility or keep internal in-memory format consistent.)
2. **Spawn XML Reader/Writer Parity** (`IO/SpawnXmlReader.cpp`, `IO/SpawnXmlWriter.cpp`):
   - `SpawnXmlReader::read`: detect `sharedNpcSpawn = (filter == SpawnKindFilter::NpcsOnly && existingSpawn && (existingSpawn->kinds & Spawn::Monsters))`; write `npc_size` instead of overwriting `radius`; call `addKind(Monsters/Npcs)` when `filter != All`.
   - Parse `weight` (`creatureNode.attribute("weight").as_uint(0)`). If `spawntime <= 0`, fall back to `Config::Spawn::DEFAULT_SPAWN_TIME` with a warning instead of skipping.
   - When `creatureTile->hasCreature()` and `!is_npc && !existing->is_npc`, append `SpawnAlternative{name, spawn_time, direction, weight}` instead of dropping.
   - Clamp `radius` to `[1, Config::Spawn::MAX_RADIUS]` and auto-expand to cover `max(abs(dx), abs(dy))`.
   - `SpawnXmlWriter::write`: emit `weight` when `is_otbm5 && creature->weight > 0` and emit each `SpawnAlternative` as `<monster>` at the same `(x, y, z)`.
3. **Creature XML Reader & Name-Collision-Safe Storage** (`IO/CreatureXmlReader.cpp`, `Services/ClientDataService.{h,cpp}`, `Application/MapLoadingSidecars.cpp`):
   - In `CreatureXmlReader::read`, accept roots `<creatures>`, `<monsters>` (default `isNpc=false`), or `<npcs>` (default `isNpc=true`).
   - In `parseCreatureNode`, support attribute lookup on node or child `<look>` (`looktype`/`type`, `lookitem`/`item`/`lookex`/`typeex`, `lookaddon`/`lookaddons`/`addon`/`addons`, `lookhead`/`head`, `lookbody`/`body`, `looklegs`/`legs`, `lookfeet`/`feet`, mount fields).
   - In `ClientDataService`, add `getCreatureType(std::string_view name, bool isNpc) const` backed by separate monster/NPC maps (keeping existing `getCreatureType(name)` returning monster-first or NPC fallback for backward compatibility), plus `addMissingCreatureType(name, isNpc)`.
   - Update `MapLoadingSidecars::tryLoadCreatures` to also check `creatures/monsters.xml` + `creatures/npcs.xml` if `creatures.xml` is absent (or load both when present).
4. **Unified `CreatureBrush` with `isNpc_`, `canDraw()`, & Auto-Spawn Fixes** (`Brushes/Types/CreatureBrush.{h,cpp}`, `Brushes/BrushRegistry.{h,cpp}`, `Application/MapLoadingClientData.cpp`, `IO/MaterialsXmlReader.cpp`, `IO/TilesetXmlReader.cpp`, `IO/TilesetXmlWriter.cpp`):
   - Add `bool isNpc_ = false` and optional `const Services::BrushSettingsService* settings_ = nullptr` to `CreatureBrush`:
     ```cpp
     explicit CreatureBrush(const std::string& name,
                            const Domain::Outfit& outfit,
                            bool isNpc = false);
     [[nodiscard]] bool isNpc() const noexcept { return isNpc_; }
     void setSettingsService(const Services::BrushSettingsService* s) noexcept { settings_ = s; }
     bool canDraw(const Domain::ChunkedMap& map, const Domain::Position& pos) const override;
     ```
   - Add a pure helper `Domain::isTileBlocking(const Domain::Tile& tile)` (checks ground + items for `ItemFlag::Unpassable`, matching `Domain/ItemType.h:361`) or place in `Brushes/Helpers/` if `ItemType::isBlocking()` suffices — verify `Tile` includes `ItemType.h` (it does via `Item.h`).
   - Wait: confirm `BrushController::setBrushSettingsService()` or `BrushRegistry` binds `settings_`? Better yet, pass `BrushSettingsService*` on `canDraw` check in `CreatureBrush::draw` AND store non-owning pointer on `CreatureBrush` (set when selected in `BrushController::setBrush()` or via `BrushRegistry`), ensuring `CreatureBrush::canDraw(map, pos)` works identically for both preview and placement:
     1. `tile = map.getTile(pos)` must exist and `!isTileBlocking(*tile)`.
     2. If `!isNpc_ && tile->hasFlag(TileFlag::ProtectionZone)` -> return `false`.
     3. Covering spawn exists (search `±Config::Spawn::MAX_RADIUS` using `chunk->hasSpawns()` + `chunk->getSpawnTiles()`, **not** per-tile `getTile`!) OR `(settings_ && settings_->getAutoCreateSpawn())`.
   - Extract shared helper `bool hasCoveringSpawn(const Domain::ChunkedMap& map, const Domain::Position& pos, int maxRadius)` in `Domain/` or `Brushes/Helpers/` so `CreatureBrush::canDraw`, `CreatureBrush::draw`, and `CreaturePreviewProvider` share exact logic.
   - In `CreatureBrush::draw(map, tile, ctx)`:
     - Check `canDraw` (using `ctx.brushSettings` if provided, falling back to `settings_`).
     - Set `creature->is_npc = isNpc_`, `creature->direction = direction_`, `creature->spawn_time = clamp(defaultSpawnTime, 1, 86400)`.
     - If OTBM 5 (`map.getVersion().otbm_version == static_cast<uint32_t>(IO::OtbmVersion::V5)`):
       - For `!isNpc_` and `ctx.brushSettings && ctx.brushSettings->getDefaultCreatureWeight() > 0`, set `creature->weight`.
       - Call `addKind(isNpc_ ? Spawn::Npcs : Spawn::Monsters)` on `tile->spawn` or every covering spawn found via `chunk->getSpawnTiles()`.
     - When auto-creating a spawn, set `tile->setSpawnBrushId(InvalidBrushId)` (fixes **P1-1** — `BrushResolutionDispatch.cpp:93` then resolves `&spawnBrush_`).
   - In `CreatureBrush::undraw(map, tile)`: return early if `!tile || !tile->hasCreature()` (fixes **P2-3**).
   - Update all 3 constructors (`MapLoadingClientData.cpp:237`, `MaterialsXmlReader.cpp:135`, `TilesetXmlReader.cpp:202`) to pass `isNpc`. Key `BrushRegistry::creatureBrushes_` by `(lowercaseName, isNpc)` or maintain `monsterBrushes_` / `npcBrushes_` maps while keeping single-arg lookup compatible.
   - Update `TilesetXmlWriter.cpp:60-62` to write `type="npc"` or `type="monster"`.
5. **Default Creature Weight & `spawn_time` Alignment** (`Services/BrushSettingsService.{h,cpp}`, `UI/Panels/BrushSettingsPanel.cpp`, `UI/Dialogs/Properties/CreaturePropertiesDialog.cpp`, `UI/Widgets/Properties/PropertyWidgets.cpp`):
   - Add `default_creature_weight_` (`0..100000`, config key `"brush.default_creature_weight"`) with getter/setter in `BrushSettingsService`.
   - In `BrushSettingsPanel::renderOther()`, show `Weight` input when active brush is a non-NPC `CreatureBrush` on an OTBM 5 map.
   - Align `spawn_time` clamps to `[Config::Spawn::MIN_SPAWN_TIME, Config::Spawn::MAX_SPAWN_TIME]` (`1..86400`) across `BrushSettingsService`, `BrushSettingsPanel`, `CreaturePropertiesDialog`, and `PropertyWidgets`.
6. **Preview Validity & Auto-Spawn Preview** (`Services/Preview/CreaturePreviewProvider.{h,cpp}`, `Services/Preview/BrushPreviewFactory.cpp`, `Presentation/Overlays/PreviewOverlay.cpp`):
   - Pass `const Domain::ChunkedMap* map` and `bool isNpc` (plus `const Domain::Outfit&` fallback for inline creatures!) into `CreaturePreviewProvider`.
   - Reuse `canDraw` / `hasCoveringSpawn` to set a validity flag (tint red when invalid) and optionally attach auto-spawn outline when `auto_create_spawn` is on and no covering spawn exists.
7. **Follow-Up (Separate Task)**: Wire `ImportMonstersDialog` via `Presentation/Dialogs/ImportMonstersController` in `RenderOrchestrator.cpp:200` and `DialogContainer.h`.

### 5. Data / XML Updates

- Keep existing 26 `data/*/creatures/creatures.xml` files untouched (all valid `<creatures>` format, 0 NPCs).
- Optional data follow-up (outside this code PR): evaluate importing `1525-CrystalServer/creatures/{monsters,npcs}.xml` and `tilesets/creatures/{Monsters,NPCs}.xml` once `CreatureXmlReader` + collision-safe `ClientDataService` / `BrushRegistry` land.

### 6. Verification & Test Plan

- **Architecture & build checks**:
  - `python tools/check_arch.py`
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 OtbmV5GzipTests -Test`
  - `.\tools\build.ps1 HistoryManagerTests -Test`
  - `.\tools\build.ps1 PaletteGridModelTests -Test`
  - `.\tools\build.ps1 PaletteTooltipModelTests -Test`
- **Concrete `require(...)` cases** (extend `Tests/BrushSmokeMainPart3.h` and `Tests/OtbmV5GzipTests.cpp`, or add `Tests/CreatureSpawnTests.cpp` registered with `add_tme_test` in `ImguiMapEditor/CMakeLists.txt`):
  1. `CreatureBrush("Demon", outfit, false)` sets `is_npc == false`, `direction == 2` (and `== 1` after `setVariation(1)`), `spawn_time == default`.
  2. `CreatureBrush("Sam", outfit, true)` sets `is_npc == true` and saves to `-npc.xml` (not `-monster.xml`) on OTBM 5.
  3. Monster `canDraw()` returns `false` on PZ tile, `false` on blocking (`ItemFlag::Unpassable`) tile, `false` without covering spawn when `auto_create_spawn == false`, `true` when `auto_create_spawn == true` or inside a spawn of radius `20`.
  4. NPC `canDraw()` returns `true` on non-blocking PZ tile with spawn (or `auto_create_spawn == true`), `false` on blocking PZ tile.
  5. Auto-created spawn has `getSpawnBrushId() == InvalidBrushId` and `resolveBrushFromTile(tile, BrushPickMode::Spawn)` returns `SpawnBrush`, not `CreatureBrush`.
  6. Auto-spawn search finds existing spawn at offset `(18, 0)` with `radius == 20` and does **not** create a duplicate spawn.
  7. OTBM 5 monster placement sets `Spawn::Monsters` on covering spawn and applies `default_creature_weight`; NPC placement sets `Spawn::Npcs`.
  8. Weighted alternatives round-trip: `SpawnXmlReader` loads primary + 2 alternatives with distinct `weight`, `TileSnapshot` undo/redo preserves `weight` + `alternatives` + `Spawn::kinds`, `SpawnXmlWriter` emits all 3 entries with `weight`.
  9. `CreatureXmlReader` parses `<monsters>/<monster lookaddons="3">` and `<npcs>/<npc><look type="131" head="10"/></npc>`.
  10. Monster/NPC name collision (`"Armenius"` monster + `"Armenius"` NPC) resolves independently via `getCreatureType("Armenius", false/true)` and distinct brushes.
  11. `CreatureBrush::undraw()` on an empty tile does not call `map.markChanged()` / returns no-op.
  12. `spawn_time == 0` in XML falls back to `60` instead of dropping the creature; `spawn_time == 5` survives dialog/widget clamp.

### 7. Definition of Done

- [ ] `Domain::Creature`, `Domain::Spawn`, `TileSnapshot`, and `TileOps` carry `weight`, `alternatives`, `kinds`, and `npc_size`.
- [ ] Unified `CreatureBrush` carries `isNpc_`, enforces `canDraw()` (blocking, PZ, covering spawn / `auto_create_spawn`), preserves `direction_`, and sets `SpawnBrushId = InvalidBrushId` on auto-created spawns.
- [ ] All 3 `CreatureBrush` construction sites pass `isNpc`; `TilesetXmlWriter` emits `type`.
- [ ] `CreatureXmlReader` parses `<monsters>`/`<npcs>`, `lookaddons`, and child `<look>` nodes; `ClientDataService` / `BrushRegistry` handle monster/NPC name collisions.
- [ ] `SpawnXmlReader` / `SpawnXmlWriter` round-trip OTBM 5 `weight`, `alternatives`, `kinds`, and `npc_size`.
- [ ] `BrushSettingsService` + `BrushSettingsPanel` expose OTBM 5 `default_creature_weight`; `spawn_time` clamps unified to `1..86400`.
- [ ] `CreaturePreviewProvider` matches `canDraw()` and handles inline creatures.
- [ ] `python tools/check_arch.py` passes with zero errors and all files remain `<= 500` lines.
- [ ] All listed CTest targets pass via `.\tools\build.ps1 <Target> -Test`.
