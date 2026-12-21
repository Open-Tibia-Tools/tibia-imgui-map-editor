# TableBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Verdict: High**

- **Lookup & core behavior match**: `TableLookupTable.inc` matches Redux `table_brush_arrays.cpp` on all 256 neighbor masks (`0` diffs; `160` `Alone`, `16` each of `North`/`South`/`East`/`West`/`Horizontal`/`Vertical`), and core `draw`/`undraw`/two-table-coexistence/context-pick/undo-redo flows work through pure `AutoborderEngine::plan()`.
- **Preview/commit parity bug (P0)**: `AutoborderBrushPreviewProvider::buildPreview()` leaves `intent.context.brushRegistry`, `clientData`, and `ownerBrushId` unset (`nullptr`/`InvalidBrushId`), disabling deterministic RNG seeding in `AutoborderEngine::plan()` for multi-variant tables (e.g. `1098:log`, `log covered in moss`, `bookcase`) and suppressing `ItemType::isOnBottom()` stack sorting in preview.
- **Secondary gaps & missing tests (P1/P2)**: XML parsing silently maps unknown/missing `align` to `TableAlign::Alone`; `chance="0"` is coerced to `1u`; `rebuildTile` falls back to `Alone` instead of preserving the existing ID; `undraw` ignores `autoBorder == false`; and there is no dedicated `TableSmoke` CTest target.

### 2. How It Works in RME Redux

- **Class & registration**: `TableBrush` (`source/brushes/table/table_brush.h:28-97`, `.cpp:32-110`) stores `TableBrushItems items` (`std::array<TableNode, 7>` at `table_brush_items.h:14-39`), `name`, `look_id`, `server_look_id`, and static `uint32_t table_types[256]`. Registered under `"table"` and initialized via `TableBrush::init()` (`source/brushes/brush.cpp:110, 145`). Does **not** override `canDrag()` (inherits `false` at `source/brushes/brush.h:158-160`, gating Shift-drag rectangle draw in `source/rendering/ui/drawing_controller.cpp:59`; inherits `canSmear() == true` at `brush.h:161-163`). `needBorders()` returns `true` (`table_brush.h:64-66`).
- **Lookup table**: `table_brush_arrays.cpp:19-51` builds `table_types[256]` at compile time using **only** cardinal bits (`N=2, W=8, E=16, S=64`; diagonals ignored): `N&S -> TABLE_VERTICAL (5)`, `E&W -> TABLE_HORIZONTAL (4)`, `N -> TABLE_SOUTH_END (1)`, `S -> TABLE_NORTH_END (0)`, `E -> TABLE_WEST_END (3)`, `W -> TABLE_EAST_END (2)`, all other masks (0, L-corners, T-junctions, 4-way) -> `TABLE_ALONE (6)`.
- **XML loading**: `TableBrushLoader::load` (`source/brushes/table/table_brush_loader.cpp:14-110`) reads `server_lookid` (resolved to client `look_id` via `g_item_definitions.get(...)`) or fallback `lookid`; iterates `<table align="...">` children (`getAlignment`, lines `91-110`, returning `std::nullopt` and skipping on unknown/empty `align`); reads `<item id="..." chance="..."/>` children only (ignores inline `id` on `<table>`). Missing `chance` defaults to `1`; negative `chance` warns and clamps to `0` (`chance == 0` stays `0`, lines `69-77`). Rejects the entire brush (`return false`) if an item ID does not exist or already belongs to another brush (lines `60-67`). Marks `ItemFlag::IsTable` and `mutableEditorData(id).brush = &brush` (lines `79-80`).
- **Draw / undraw / ownership**:
  - `canDraw`: always `true` (`table_brush.cpp:45-47`).
  - `undraw`: removes only items where `item->isTable() && item->getTableBrush() == this` (`table_brush.cpp:49-53`), so multiple distinct `TableBrush` instances coexist on one tile.
  - `draw`: calls `undraw(map, tile)`, then picks a weighted item from `items.getItems(0)` (`TABLE_NORTH_END`, value `0`, per `brush_enums.h:62-68` — a Redux quirk rather than `TABLE_ALONE`, value `6`), returning early if `tn.total_chance <= 0` (`table_brush.cpp:58-76`).
  - `ownsItem(uint32_t)`: linear scan across all 7 `TableNode` arrays (`table_brush.cpp:91-106`).
  - `getRelatedItems`: pushes all non-zero IDs without deduplication (`table_brush.cpp:78-89`).
  - `getPlacementItemId()`: returns `items.getItems(0).items.front().item_id` (`TABLE_NORTH_END`, `table_brush.h:75-83`).
- **Neighbor rebuild**: `DrawOperations::draw` (`source/editor/operations/draw_operations.cpp:509-554`) batches draw/undraw first, then calls `TileOperations::tableize` -> `TableBrush::doTables` -> `TableBorderCalculator::doTables` (`source/brushes/table/table_border_calculator.cpp:30-97`) on `tilestoborder`. For **every** item on the tile with a non-null `item->getTableBrush()` (any table brush, including duplicates), it builds an 8-bit `tiledata` mask (skipping `nx < 0 || ny < 0`), looks up `TableBrush::table_types[tiledata]`, preserves the item ID if `tn.total_chance == 0` (`continue`, lines `78-80`), otherwise rolls `random(1, tn.total_chance)` and calls `item->setID(id)`.
- **Stack order & preview**: `Tile::addItem` (`source/map/tile.cpp:338-365`) has no table-specific branch; only `isAlwaysOnBottom()` items are sorted by `TopOrder` ahead of normal items. `AutoborderPreviewManager` (`source/brushes/managers/autoborder_preview_manager.cpp:145, 161-162, 154-158`) runs `tableize` on table draws and eraser previews. `BrushOverlayDrawer` (`source/rendering/drawers/overlays/brush_overlay_drawer.cpp:143-144, 474, 486-487`) renders `getPlacementItemId()`.
- **Auxiliary integrations**: `BrushAutoMatcher` (`source/ui/replace_tool/brush_auto_matcher.cpp:120-167`) preserves table alignment bucket during Replace Tool; `CollectionExtractorService` classifies `TableBrush` (`source/editor/operations/collection_extractor_service.cpp:85-87`); `BrushSelector` / context menu resolve `Select Tablebrush`.

### 3. How It Works in Tibia ImGui

- **Class & helpers**: `TableBrush` (`ImguiMapEditor/Brushes/Types/TableBrush.h:23-68`, `.cpp:28-157`) inherits `BrushBase` with `draggable = true` (`TableBrush.cpp:30`). Stores `std::array<std::vector<std::pair<uint16_t, uint32_t>>, 7> itemsByAlign_` and `std::unordered_set<uint16_t> ownedItemIds_`. Shares `kAlignedNeighborOffsets`, `computeOwnedNeighborMask`, `collectOwnedItems`, and `selectWeightedItem` via free functions in `ImguiMapEditor/Brushes/Helpers/AlignedBrushHelpers.h:38-111`. `needsBorderUpdate()` and `needBorders()` return `true` (`TableBrush.h:30-31`).
- **Lookup service**: `TableLookupService::getTableType` (`ImguiMapEditor/Services/Brushes/TableLookupService.cpp:16-18`) indexes `kTableLookupTable` generated by `tools/generate_lookup_tables.py:168-190` into `ImguiMapEditor/Services/Brushes/TableLookupTable.inc`. Matches Redux 256/256 and `TableAlign` enum values (`North=0, South=1, East=2, West=3, Horizontal=4, Vertical=5, Alone=6`, `ImguiMapEditor/Brushes/Enums/BrushEnums.h:52-60`) match Redux `brush_enums.h:62-68`.
- **XML loading**: `BrushXmlReader::parseBrush` (`ImguiMapEditor/IO/BrushXmlReader.cpp:104-116`) sets `lookId` from `server_lookid` (fallback `lookid`), then `parseTableBrush` (`ImguiMapEditor/IO/BrushXmlReaderTypes.cpp:118-142`) stores `parsePreviewDescriptor(node)` (keeps `ServerItem` vs `ClientItem` distinct, `BrushXmlReaderHelpers.h:102-113`), reads `table` children via `parseTableAlign` (`BrushEnums.cpp:44-59`), accepts both inline `id`/`item` on `<table>` and nested `<item>` children (`BrushXmlReaderHelpers.h:35-38`), defaults missing `chance` to `1` and clamps negatives to `0` (`BrushXmlReaderHelpers.h:30-33`). Calls `addAlignedItem(align, itemId, chance)` which coerces `chance == 0` to `1u` (`TableBrush.cpp:72-73`), inserts into `ownedItemIds_`, registers binding in `BrushRegistry::registerItemBinding`, and sets `lookId_ = itemId` if `lookId_ == 0` (`TableBrush.cpp:70-79`).
- **Draw / undraw / rebuild**:
  - `draw` (`TableBrush.cpp:32-43`): calls `placeAloneTile(*tile, ctx)` (erases owned items, places `TableAlign::Alone` item if non-zero, lines `86-94`), runs `rebuildAround(map, pos)` if `!ctx.brushSettings || ctx.brushSettings->getAutoBorder()`, marks map changed.
  - `undraw` (`TableBrush.cpp:45-52`): calls `eraseFromTile(*tile)` (removes only `ownsItem(item)`, lines `96-98`), **unconditionally** calls `rebuildAround(map, pos)`, marks map changed.
  - `rebuildTile` (`TableBrush.cpp:114-145`): returns if `!tile || !tileHasBrush(tile)`. Computes 8-bit mask via `computeOwnedNeighborMask`, looks up `TableAlign`, selects weighted item; if `0`, falls back to `TableAlign::Alone` (lines `125-128`). Updates `ownedItems.front()` visuals via `Types::updateItemVisuals` and **deletes any extra owned items** on the tile (lines `135-142`).
  - `ownsItem` (`TableBrush.cpp:54-56`): $O(1)$ `ownedItemIds_.contains(item->getServerId())`.
  - `collectOwnedItemIds` (`TableBrush.cpp:58-68`): deduplicates non-zero IDs.
  - `getPreviewItemId()` (`TableBrush.cpp:81-84`): calls `selectItem(TableAlign::Horizontal)` (mutates `registry_.getRng()`), falls back to `lookId_`.
- **Autoborder, strokes & preview**:
  - `TableResolver` (`ImguiMapEditor/Services/Autoborder/AutoborderEngine.cpp:245-290`) implements pure plan-then-apply (`RadiusOneResolver`). `canPlan` returns `false` when `brushSettings && !getAutoBorder()` (`AutoborderEngine.cpp:303-308`). `plan()` seeds `intent.context.brushRegistry->getRng()` with `deterministicSeed(intent)` only when `brushRegistry != nullptr` (`AutoborderEngine.cpp:332-334`).
  - `BrushController::getActionFamily()` maps `BrushType::Table` to `WallLike` (`ImguiMapEditor/Brushes/BrushStroke.cpp:122-124`), explicitly preserving full multi-tile brush footprint instead of wall perimeter (`BrushStroke.cpp:159-162`). `continueWallLikeStroke` (`BrushStrokeModes.cpp:123-125`) collapses footprint to 1 tile when `Alt` is held during draw.
  - `BrushPreviewFactory::createProvider` (`ImguiMapEditor/Services/Preview/BrushPreviewFactory.cpp:106-110`) returns `AutoborderBrushPreviewProvider`, whose `buildPreview()` (`ImguiMapEditor/Services/Preview/AutoborderBrushPreviewProvider.cpp:128-135`) leaves `intent.context.brushRegistry = nullptr`, `clientData = nullptr`, and `ownerBrushId = InvalidBrushId`.
- **Stack order & integrations**: `Domain::Tile::addItem` (`ImguiMapEditor/Domain/Tile.cpp:168-195`) mirrors Redux (no table flag; sorts `isOnBottom()` by `alwaysOnTopOrder()`). `Domain::ItemType` has no `IsTable` flag (`Domain/ItemType.h:42-86`). `SelectionActions::borderizeTiles` (`ImguiMapEditor/Application/Selection/SelectionActions.cpp:124-128, 202-204`) rebuilds `TableBrush` instances on selection borderize. `BrushResolutionDispatch.cpp:65-74` and `BrushResolutionOps.cpp:254-260` handle `BrushPickMode::Table` and collection pick. `MagicWandTargetResolver.cpp:279-280, 460` and `MagicWandVisualMatcher.cpp:127, 304` support `TableBrush`. `BrushTooltipCollector.cpp:422-426` collects all 7 alignments for tooltips (`primaryItemId = tableAlignments[0]`). `DoodadBrush::rebuildTileWithBrush` (`Brushes/Types/DoodadBrush.cpp:26-33`) omits `TableBrush` despite including `TableBrush.h:10`.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| 256-entry lookup table (`N/S/E/W` only, diagonals ignored) | `table_brush_arrays.cpp:19-51` | `TableLookupTable.inc` (`generate_lookup_tables.py:168-190`) | Full (0/256 diffs) | — |
| `TableAlign` enum values (`0..6`) | `brush_enums.h:62-68` | `BrushEnums.h:52-60` | Full | — |
| `draw` initial item placement | `table_brush.cpp:58` uses `getItems(0)` (`NORTH_END` quirk) | `TableBrush.cpp:90` uses `TableAlign::Alone` | Diverged (ImGui better) | Intentional Divergence — ImGui Better |
| `undraw` same-brush-only removal (two-table coexistence) | `table_brush.cpp:49-53` | `TableBrush.cpp:96-98` | Full | — |
| `undraw` respects `autoBorder` toggle | Caller-gated (`draw_operations.cpp:534`) | `TableBrush.cpp:45-52` always calls `rebuildAround` | Partial | P1 |
| `rebuildTile` empty-alignment handling | Preserves existing item (`table_border_calculator.cpp:78-80`) | Falls back to `TableAlign::Alone` (`TableBrush.cpp:125-128`) | Partial | P1 |
| `rebuildTile` duplicate same-brush items on tile | Updates all in place (`table_border_calculator.cpp:41-96`) | Keeps `front()`, deletes extras (`TableBrush.cpp:135-141`) | Partial | P2 |
| `ownsItem` / `collectOwnedItemIds` | Linear scan, un-deduped (`table_brush.cpp:78-106`) | `unordered_set` $O(1)$, deduplicated (`TableBrush.cpp:54-68`) | Better | Intentional Divergence — ImGui Better |
| XML `<table align>` unknown/missing handling | Returns `std::nullopt`, skips (`table_brush_loader.cpp:44-47, 108-109`) | Logs warn, returns `TableAlign::Alone` (`BrushEnums.cpp:57-58`) | Partial | P1 |
| XML `chance="0"` handling | Keeps `0` (`table_brush_loader.cpp:69-77`) | Coerces `0 -> 1u` (`TableBrush.cpp:73`, `AlignedBrushHelpers.h:107`) | Partial | P1 |
| XML inline `<table id="...">` support | Ignored (`table_brush_loader.cpp:49-52`) | Accepted (`BrushXmlReaderTypes.cpp:129-131`) | Superset (unused in data) | Intentional Divergence — ImGui Better |
| XML duplicate item ownership across brushes | Hard-fails brush load (`table_brush_loader.cpp:64-67`) | Multi-brush `item_bindings_all_` (`BrushRegistry`) | Better | Intentional Divergence — ImGui Better |
| XML `server_lookid` vs `lookid` | Resolves via `g_item_definitions` (`table_brush_loader.cpp:17-29`) | `BrushPreviewDescriptor` keeps kinds distinct (`BrushXmlReaderHelpers.h:102-113`) | Full / Better | Intentional Divergence — ImGui Better |
| Plan-then-apply & undo/redo | Mutable `deepCopy` batch (`draw_operations.cpp:509-554`) | Pure `AutoborderEngine::plan()` + LZ4 `HistoryManager` | Better | Intentional Divergence — ImGui Better |
| Deterministic seeded preview/commit parity | Shared RNG (unseeded) | `AutoborderBrushPreviewProvider.cpp:128-135` omits `brushRegistry`/`clientData`/`ownerBrushId` | Broken | P0 |
| `getPreviewItemId()` const/RNG purity | Reads `.front()` (`table_brush.h:75-83`, index `0`) | Calls `selectItem(Horizontal)`, mutates `rng_` (`TableBrush.cpp:81-84`) | Partial | P2 |
| `Alt`-click during multi-tile draw | Does not collapse footprint | `BrushStrokeModes.cpp:123-125` collapses to 1 tile | Partial | P2 |
| Drag/smear support | `canDrag()=false` (no box drag), `canSmear()=true` | `draggable=true`, full-footprint smear (`BrushStroke.cpp:159-162`) | Better | Intentional Divergence — ImGui Better |
| `EraserBrush` / `DoodadBrush` table rebuild | `autoborder_preview_manager.cpp:156` calls `tableize` | `DoodadBrush.cpp:26-33` omits `TableBrush`; no `EraserResolver` | Partial | P2 |
| Stack order (`AlwaysOnBottom` / `TopOrder`) | `source/map/tile.cpp:338-365` | `Domain/Tile.cpp:168-195` (broken in preview when `clientData == nullptr`) | Partial (via P0) | P0 |
| Selection borderize, context pick, Magic Wand, tooltips | Present | Present (`SelectionActions.cpp`, `BrushResolutionDispatch.cpp`, `MagicWand*`, `BrushTooltipCollector.cpp`) | Full | — |
| Dedicated unit/smoke test suite | N/A | No `TableSmoke` target in `CMakeLists.txt:613-635` (only spot checks) | Missing | P1 |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Pure plan-then-apply architecture**: `TableResolver` inside `AutoborderEngine::plan()` computes a pure `TileDiffList` without mutating `ChunkedMap`, shared by commit (`applyPlannedIntentWithHistory`) and preview (`AutoborderBrushPreviewProvider`).
- **Correct initial alignment on `draw`**: `placeAloneTile()` places `TableAlign::Alone` (`TableBrush.cpp:90`) instead of Redux's buggy `items.getItems(0)` (`TABLE_NORTH_END`, `table_brush.cpp:58`).
- **O(1) ownership & deduplicated ID collection**: `ownedItemIds_` (`std::unordered_set<uint16_t>`) and deduplicating `collectOwnedItemIds()` (`TableBrush.cpp:54-68`), eliminating duplicate entries such as `1098:bookcase` ID `1722`.
- **Shared free-function helpers without forced inheritance**: `Brushes::Helpers::AlignedBrushHelpers.h` cleanly shares neighbor masks, owned-item collection, and weighted selection with `CarpetBrush`.
- **Explicit DI, no globals/singletons, RAII, C++20**: `BrushRegistry &registry_` passed by reference; no `g_item_definitions` / `g_gui` / raw owning pointers; clean `BrushPreviewDescriptor` separating `ServerItem` vs `ClientItem`.
- **Safe XML loading & full-footprint drag**: Negative chances clamped to `0`; conflicting item bindings allowed via `item_bindings_all_` rather than aborting brush load; `draggable = true` with full-footprint strokes (`BrushStroke.cpp:159-162`).
- **Rich tooltip model**: `BrushTooltipCollector.cpp:422-426` exposes all 7 alignment slots to the palette tooltip grid (`BrushTooltipGrids.cpp:396-399`).

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **[P0] Preview context omits `brushRegistry`, `clientData`, and `ownerBrushId`**: `AutoborderBrushPreviewProvider::buildPreview()` (`ImguiMapEditor/Services/Preview/AutoborderBrushPreviewProvider.cpp:128-135`) never populates `intent.context.brushRegistry`, `intent.context.clientData`, or `intent.context.ownerBrushId`. As a result: (a) `AutoborderEngine::plan()` skips `brushRegistry->getRng().seed(deterministicSeed(intent))` (`AutoborderEngine.cpp:332-334`), so multi-variant tables (`1098:log` has 6 horizontal + 6 vertical items; `log covered in moss` has 4 + 4; `bookcase` has 2 + 2) produce unseeded previews that diverge from commit; (b) `placeAloneTile` creates items with `type == nullptr`, so `Tile::addItem()` (`Domain/Tile.cpp:178`) skips `isOnBottom()` sorting during preview (and on the `useDirectDraw` path when `autoBorder` is OFF, lines `136-163`).
- **[P1] Unknown/missing `<table align>` silently maps to `TableAlign::Alone`**: `parseTableAlign()` (`ImguiMapEditor/Brushes/Enums/BrushEnums.cpp:44-59`) returns `TableAlign::Alone` on invalid/empty input, and `parseTableBrush()` (`ImguiMapEditor/IO/BrushXmlReaderTypes.cpp:126-139`) unconditionally adds those items to `TableAlign::Alone`, polluting `ownedItemIds_` and `BrushRegistry`. Redux returns `std::nullopt` and skips the node (`table_brush_loader.cpp:44-47, 108-109`).
- **[P1] `chance="0"` is coerced to `1u`**: `TableBrush::addAlignedItem()` (`TableBrush.cpp:72-73`) and `Helpers::selectWeightedItem()` (`AlignedBrushHelpers.h:107`) rewrite `0` to `1u`, so zero-weight entries still get rolled. Redux keeps `0` as `0` (`table_brush_loader.cpp:69-77`).
- **[P1] `rebuildTile()` falls back to `TableAlign::Alone` on empty alignment bucket**: `TableBrush.cpp:125-128` replaces an item with `Alone` if the resolved alignment has no items; Redux (`table_border_calculator.cpp:78-80`) executes `continue`, keeping the existing item ID intact (important for the `7` brushes lacking `horizontal`).
- **[P1] `TableBrush::undraw()` ignores `autoBorder` setting**: `TableBrush.cpp:45-52` unconditionally calls `rebuildAround(map, pos)` even when `autoBorder` is disabled, unlike `draw()` (`TableBrush.cpp:39-41`). When `AutoborderEngine::canPlan()` returns `false` (`AutoborderEngine.cpp:304-306`), `BrushController::eraseRecordedPosition()` falls back directly to `undraw()` (`BrushStroke.cpp:317-325`).
- **[P1] Missing dedicated `TableSmoke` CTest target**: `ImguiMapEditor/CMakeLists.txt:613-635` has `CarpetSmoke` and `WallBrushSmoke` but no `TableSmoke`. Existing coverage is limited to 2 lookup assertions (`BrushSmoke.cpp:203-208`), brush load/reselect (`BrushSmokeMainPart3.h:91-114`), 1 neighbor draw + preview + undo/redo on `log` (`AutoborderSmoke.cpp:207, 333-342, 353-354`), context pick (`DoodadContextSmoke.cpp:63, 86`), and tooltip/dog-ear tests (`PaletteGridModelTests.cpp:413-416`).
- **[P2] `getPreviewItemId()` mutates RNG in a `const` method**: `TableBrush.cpp:81-84` calls `selectItem(TableAlign::Horizontal)`, advancing `registry_.getRng()` during UI/tooltip reads. Also differs in fallback alignment choice from `BrushTooltipCollector.cpp:425` (index `0` = `North`) and Redux `getPlacementItemId()` (index `0`).
- **[P2] `rebuildTile()` deletes duplicate same-brush items**: `TableBrush.cpp:136-140` keeps only `ownedItems.front()` and removes any other item owned by the same `TableBrush` on that tile. Redux (`table_border_calculator.cpp:41-96`) updates every table item in place (note: both repos preserve distinct `TableBrush` instances on the same tile).
- **[P2] `Alt` collapses `Table` brush footprint during multi-tile draw**: `BrushStrokeModes.cpp:123-125` collapses any `WallLike` non-erase stroke to `{linePos}` when `Alt` is pressed, even though `TableBrush` ignores `ctx.forcePlace`.
- **[P2] `DoodadBrush` and `EraserBrush` do not rebuild adjacent tables**: `DoodadBrush::rebuildTileWithBrush` (`Brushes/Types/DoodadBrush.cpp:26-33`) omits `TableBrush` (despite `#include "TableBrush.h"` on line `10` and `DoodadBorderSmoke.cpp:93` noting it is excluded). `AutoborderEngine` has no `EraserBrush` resolver, unlike Redux `autoborder_preview_manager.cpp:156` calling `tableize`.
- **[Intentional Divergence — ImGui Better]** Plan-then-apply `AutoborderEngine`, `TableAlign::Alone` initial placement (avoiding Redux `getItems(0)` bug), `unordered_set` ownership + deduped `collectOwnedItemIds()`, multi-brush `item_bindings_all_`, `BrushPreviewDescriptor` separating `server_lookid`/`lookid`, and `draggable = true` full-footprint strokes.

### 7. Related data/ & XML Findings

- **Cross-repo XML byte parity**: Across all **26** shared `data/<ver>/brushes/brushes.xml` files (`740`..`1330`), `<brush type="table">` nodes are **100% identical** between ImGui and Redux (0 diffs). Redux additionally ships 11 extra version folders (`1010..1077`, `1271`, `10100`, `1525-CrystalServer`; `1525-CrystalServer` has `31` table brushes, same count as `1330`).
- **ImGui corpus stats (26 versions)**: `294` `<brush type="table">` entries (`2,152` `<table>` nodes, `2,684` `<item>` nodes). All `294` have `name`, `type`, and `server_lookid` (none use `lookid`). All `2,684` items have both `id` and `chance` (no `chance="0"`, no negative `chance`, no inline `id` on `<table>`, no unknown `align` values, no duplicate item IDs across distinct table brushes in `760`, `860`, `1098`, `1330`).
- **Missing `alone` alignment (27 brushes, shared with Redux)**: `data/760` has `13` (e.g. `palisade_7`, `palisade_8`, `altar`, `sacrificial stone`, `sacrificial stone (blood)`) and `data/800` has `14`. Both Redux (`table_brush.cpp:58-61`) and ImGui (`TableBrush.cpp:90-93`) place nothing on a lone click for these brushes (and both erase pre-existing same-brush items first).
- **Missing `horizontal` alignment (7 brushes, shared with Redux)**: `data/760` has `3` (`counter`, `stone counter`, `bookcase`) and `data/800` has `4`. Under P1 #3 (`rebuildTile` fallback), ImGui converts these to `Alone` when horizontally flanked, whereas Redux leaves the existing item unchanged.
- **`data/1098` table brushes (8 total)**: `log` (line `5174`, look `4191`, 6 horizontal + 6 vertical variants with weight `80`/`10`), `log vines` (line `5207`, `4202`), `log covered in moss` (line `5230`, `4240`, 4+4 variants), `wooden counter` (line `6997`, `1617`), `stone altar` (line `7020`, `1642`), `bookcase` (line `7043`, `1718`, lists `1722` twice in both `vertical` and `south`), `decorative altar` (line `7070`, `2615`), `twines` (line `7680`, `6220`).
- **Multi-alignment ID reuse within one brush**: Very common (e.g. `log` reuses `4187` in `horizontal` and `alone`; `wooden counter` reuses `1620`/`1618`/`1617`). `ownedItemIds_` and `collectOwnedItemIds()` handle this correctly.
- **Tables modeled as `type="carpet"`**: `1098:big brown table, horizontal` (line `7093`, look `1606`) and `big brown table, vertical` (line `7102`, look `1611`) are `<brush type="carpet">` — audited in `carpet-brush.md`.

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**:
  1. Restore deterministic preview/commit parity for `TableBrush` (and all autoborder brushes) by wiring `BrushRegistry`, `clientData`, `ownerBrushId`, and `variation` into `AutoborderBrushPreviewProvider`.
  2. Reject invalid/missing `<table align>` nodes cleanly instead of polluting `TableAlign::Alone`.
  3. Preserve `chance="0"` semantics without coercing `0 -> 1u`, and match Redux empty-alignment preservation in `rebuildTile()`.
  4. Gate `undraw()` neighbor rebuilds via an optional `autoBorder` / `DrawContext` parameter (preserving existing callers).
  5. Make `getPreviewItemId()` side-effect-free (no `rng_` mutation).
  6. Add a standalone `TableSmoke` CTest executable covering all table contracts.
- **Non-Goals**:
  - Do NOT alter `TableLookupTable.inc` or `tools/generate_lookup_tables.py` (already 256/256 identical).
  - Do NOT add `IsTable` flags to `Domain::ItemType` or global singletons.
  - Do NOT touch Replace Tool auto-matching, `CollectionExtractorService`, or Lua APIs.
  - Do NOT implement `EraserBrush` autoborder resolver inside this task (tracked cross-plan).

### 2. Cross-Plan Dependencies

- **`carpet-brush.md` (shared files — coordinate edits)**:
  - `Services/Preview/BrushPreviewFactory.h/.cpp` and `Services/Preview/AutoborderBrushPreviewProvider.h/.cpp` (P0 registry/context fix benefits Ground, Wall, Table, Carpet simultaneously).
  - `Brushes/Helpers/AlignedBrushHelpers.h` (`selectWeightedItem` zero-weight handling — coordinate with `CarpetBrush`).
  - `Brushes/BrushStrokeModes.cpp` (`Alt` footprint collapse in `continueWallLikeStroke` affects WallDecoration, Table, Carpet).
  - `IO/BrushXmlReaderHelpers.h` (`parseChance` default/clamp semantics).
- **`ground-brush.md` / `wall-brush.md`**: Share `AutoborderBrushPreviewProvider` fix and `AutoborderEngine::plan()` RNG seeding contract.
- **`doodad-brush.md` / `eraser-brush.md`**: Decide whether `DoodadBrush::rebuildTileWithBrush` and an `EraserResolver` should rebuild `TableBrush` and `CarpetBrush` neighbors (also update `Tests/DoodadBorderSmoke.cpp:93` if enabled).
- **Replace Tool (future plan)**: `BrushAutoMatcher` alignment-preserving table replacement (`source/ui/replace_tool/brush_auto_matcher.cpp:120-167`).

### 3. Architecture & Layer Compliance

- All changes respect `tools/check_arch.py`:
  - `Services/Preview/*` already depends on `Brushes/` (forward-declare `Brushes::BrushRegistry` in headers, include in `.cpp`). No UI or ImGui includes.
  - `Brushes/Types/TableBrush.*` depends only on `Brushes/`, `Domain/`, `Services/`.
  - `IO/BrushXmlReaderTypes.cpp` depends only on `IO/`, `Brushes/`, `Domain/`.
- Keep every modified `.cpp` file well under 500 lines (current counts: `TableBrush.cpp` = `159`, `AutoborderBrushPreviewProvider.cpp` = `185`, `AutoborderEngine.cpp` = `356`, `BrushXmlReaderTypes.cpp` = `171`).
- Register the new `Tests/TableSmoke.cpp` explicitly via `add_tme_test(...)` in `ImguiMapEditor/CMakeLists.txt`.

### 4. Ordered Implementation Steps

1. **Fix P0 preview context & deterministic seeding** (`Services/Preview/BrushPreviewFactory.h/.cpp`, `Services/Preview/AutoborderBrushPreviewProvider.h/.cpp`, `Brushes/BrushController.cpp`):
   - Add `const Brushes::BrushRegistry *registry = nullptr` parameter to `BrushPreviewFactory::createProvider(...)` (`BrushPreviewFactory.h:31-34`) and `AutoborderBrushPreviewProvider` constructor (`AutoborderBrushPreviewProvider.h:22-24`).
   - Update `BrushController::refreshPreviewProvider()` (`BrushController.cpp:151-152`) to pass `registry_`.
   - In `AutoborderBrushPreviewProvider::buildPreview()` (`AutoborderBrushPreviewProvider.cpp:128-135`), when `registry_` is non-null:
     - `intent.context.brushRegistry = const_cast<Brushes::BrushRegistry *>(registry_);`
     - `intent.context.clientData = registry_->getClientDataService();`
     - `intent.context.ownerBrushId = registry_->getBrushId(brush_);`
     - `intent.context.variation = brush_->getVariation();`
   - Edge cases: keep `registry_ == nullptr` safe (existing unit tests passing 3 args continue compiling and running, though `TableSmoke` and `CarpetSmoke` must test the 4-arg path).
   - Check `useDirectDraw` path (`AutoborderBrushPreviewProvider.cpp:136-163`): now receives full `intent.context`, so `ItemType` and `isOnBottom()` sorting match direct commit too.

2. **Fix P1 XML unknown/missing `align` handling** (`Brushes/Enums/BrushEnums.h/.cpp`, `IO/BrushXmlReaderTypes.cpp`):
   - Add `[[nodiscard]] std::optional<TableAlign> tryParseTableAlign(std::string_view name);` (keeping `parseTableAlign` delegating to it with `TableAlign::Alone` fallback only if needed by other callers, or replace callers directly).
   - In `BrushXmlReader::parseTableBrush()` (`BrushXmlReaderTypes.cpp:126-139`), check `const auto align = tryParseTableAlign(tableNode.attribute("align").as_string()); if (!align) { spdlog::warn(...); continue; }` before reading inline/child items.

3. **Fix P1 `chance="0"` preservation** (`Brushes/Helpers/AlignedBrushHelpers.h`, `Brushes/Types/TableBrush.cpp`):
   - In `TableBrush::addAlignedItem()` (`TableBrush.cpp:70-79`): store `chance` verbatim instead of `chance == 0 ? 1u : chance`.
   - In `Helpers::selectWeightedItem()` (`AlignedBrushHelpers.h:99-111`): compute total weight without rewriting `0 -> 1u`. Return `0` if `items.empty()` or total weight is `0` (verify all callers in `CarpetBrush` and `TableBrush` handle `0`). Keep `WeightedSelection::select(rng, weights)` behavior verified for zero entries.

4. **Fix P1 empty-alignment preservation in `TableBrush::rebuildTile()`** (`Brushes/Types/TableBrush.cpp`):
   - In `TableBrush::rebuildTile()` (`TableBrush.cpp:123-131`): if `selectItem(align)` returns `0`, `return;` (leave the existing owned item untouched, matching Redux `table_border_calculator.cpp:78-80`) rather than overwriting with `TableAlign::Alone`.
   - Edge case: if `ownedItems` is empty (defensive branch at line `144`), still return when `itemId == 0`.

5. **Fix P1 `undraw()` honoring `autoBorder` + optional P2 duplicate-item parity** (`Brushes/Types/TableBrush.h/.cpp`, `Services/Autoborder/AutoborderEngine.cpp`):
   - Add `void undraw(Domain::ChunkedMap &map, Domain::Tile *tile, bool rebuildNeighbors);` (or check `DrawContext` overload); default `IBrush::undraw(map, tile)` calls `undraw(map, tile, true)`.
   - In `BrushController::eraseRecordedPosition()` / `eraseRecordedPositions()` (`BrushStroke.cpp:317-325`, `BrushStrokeModes.cpp:54-60`): when falling back to direct `undraw` because `AutoborderEngine::canPlan()` returned `false` (i.e. `!getAutoBorder()`), skip neighbor rebuilds for `TableBrush` (or pass `autoBorder`).
   - Optional P2 (`TableBrush.cpp:134-142`): if matching Redux duplicate-item handling is desired, update visuals on every item in `ownedItems` instead of deleting `ownedItems[1..]`. Decide explicitly before editing; document choice in `TableSmoke`.

6. **Fix P2 `getPreviewItemId()` const/RNG purity & `Alt` footprint** (`Brushes/Types/TableBrush.cpp`, `Brushes/BrushStrokeModes.cpp`):
   - In `TableBrush::getPreviewItemId()` (`TableBrush.cpp:81-84`): return the first non-zero item ID from `TableAlign::Horizontal` (else `TableAlign::Alone`, else `lookId_`) without calling `registry_.getRng()`.
   - In `BrushStrokeModes.cpp:123-125`: restrict the `Alt` single-tile footprint collapse to `Wall` / `WallDecoration` (not `Table` or `Carpet`).

7. **Add standalone `TableSmoke` test** (`ImguiMapEditor/Tests/TableSmoke.cpp`, `ImguiMapEditor/CMakeLists.txt`):
   - Add `add_tme_test(TableSmoke Tests/TableSmoke.cpp SOURCE_DIR_MACRO TABLE_SMOKE_SOURCE_DIR LABELS brush)` right after `CarpetSmoke` (`ImguiMapEditor/CMakeLists.txt:621`).
   - Mirror `CarpetSmoke.cpp` structure using throw-on-failure `require(...)`.

### 5. Data / XML Updates

- **No mandatory edits to `data/*/brushes/brushes.xml`**: all 26 shared versions already match Redux byte-for-byte.
- **Optional audit-only XML cleanup (coordinate with Redux if desired)**:
  - `data/760` (`13` brushes) and `data/800` (`14` brushes) lack `align="alone"`; `760` (`3`) and `800` (`4`) lack `align="horizontal"`.
  - `data/1098/brushes/brushes.xml:7052-7059` (`bookcase`) lists item `1722` twice in `vertical` and `south` (harmless after dedup in `collectOwnedItemIds`).

### 6. Verification & Test Plan

- **Architecture & generated table guard**:
  ```powershell
  python tools/check_arch.py
  python tools/generate_lookup_tables.py --check
  ```
- **Targeted incremental builds & tests**:
  ```powershell
  .\tools\build.ps1 TibiaMapEditorCore
  .\tools\build.ps1 TableSmoke -Test
  .\tools\build.ps1 CarpetSmoke -Test
  .\tools\build.ps1 AutoborderSmoke -Test
  .\tools\build.ps1 BrushSmoke -Test
  .\tools\build.ps1 DoodadBorderSmoke -Test
  .\tools\build.ps1 DoodadContextSmoke -Test
  ```
- **Concrete `require(...)` cases in `Tests/TableSmoke.cpp`**:
  1. `requireLookupParity`: sweep all `256` masks through `TableLookupService::getTableType(...)` against Redux `table_brush_arrays.cpp` formula; assert `160` `Alone` and `16` each of the other 6 alignments.
  2. `requireAllSevenAlignments`: test `North` (S neighbor only), `South` (N only), `East` (W only), `West` (E only), `Horizontal` (E+W), `Vertical` (N+S), `Alone` (none, L-corner, T-junction, 4-way).
  3. `requireDiagonalsIgnored`: assert adding any combination of `NW|NE|SW|SE` leaves alignment unchanged for all 7 cases.
  4. `requireErasePropagates`: draw 3x1 horizontal line -> erase center -> verify west becomes `Alone`, east becomes `Alone`; draw 3x1 -> erase east -> verify center becomes `East` and west stays `West`.
  5. `requireTwoTablesCoexist`: paint `log` and `wooden counter` on the same tile; assert both remain, erasing `log` keeps `wooden counter`, and neighbor rebuilds only align each brush against its own items.
  6. `requireMultiVariantPreviewMatchesCommit`: construct `AutoborderBrushPreviewProvider(&logBrush, &settings, &map, &registry)` on `1098:log` (6 horizontal + 6 vertical variants); assert preview item IDs and `AlwaysOnBottom` ordering match `AutoborderEngine::plan()` commit byte-for-byte across multiple cursor positions, and `getPreviewItemId()` does not advance `registry.getRng()`.
  7. `requireChanceZeroExcluded`: synthetic `TableBrush` with `{id=100, chance=0}` and `{id=101, chance=10}` — 100 draws yield only `101`; bucket with only `{id=100, chance=0}` leaves existing tile item unchanged during `rebuildTile()`.
  8. `requireInvalidAlignSkipped`: parse inline XML `<brush name="t" type="table"><table align="bogus"><item id="123" chance="1"/></table><table><item id="124" chance="1"/></table><table align="alone"><item id="125" chance="1"/></table></brush>` via `BrushXmlReader`; assert `ownsItem(123) == false`, `ownsItem(124) == false`, `ownsItem(125) == true`.
  9. `requireEmptyAlignPreservesExisting`: synthetic brush missing `Horizontal`; paint `Alone` + E+W neighbors -> `rebuildTile()` preserves existing item ID instead of resetting.
  10. `requireAutoBorderOffSkipsRebuildOnDrawAndUndraw`: with `settings.setAutoBorder(false)`, draw and undraw adjacent to an existing table tile; assert neighbor item ID is unchanged.
  11. `requireUndoRedoRoundTrip`: paint + drag + erase via `applyPlannedIntentWithHistory`, undo & redo verify exact 3x3 `TileSnapshot` equality.
  12. `requireMissingAloneNoCrash`: load `data/760` `altar` (no `alone`) or synthetic equivalent; assert `draw()` does not crash or emit null items.
  13. `requireAltDoesNotCollapseMultiTileFootprint`: with brush size > 1 and `Modifiers::Alt`, drag stroke paints full footprint instead of 1 tile.

### 7. Definition of Done

- [ ] `AutoborderBrushPreviewProvider` receives `BrushRegistry *` and populates `brushRegistry`, `clientData`, `ownerBrushId`, and `variation` on `PlacementIntent::context`.
- [ ] `BrushXmlReader::parseTableBrush` skips missing/unknown `align` nodes with warning instead of mapping to `TableAlign::Alone`.
- [ ] `chance="0"` is preserved in `TableBrush::addAlignedItem` and `Helpers::selectWeightedItem`.
- [ ] `TableBrush::rebuildTile` preserves existing item ID when the resolved alignment bucket is empty.
- [ ] `TableBrush` direct `undraw` respects `autoBorder == false` via `BrushController`.
- [ ] `TableBrush::getPreviewItemId()` does not mutate `registry_.getRng()`.
- [ ] `BrushStrokeModes.cpp` does not collapse `Table` footprint on `Alt`.
- [ ] `Tests/TableSmoke.cpp` added to `ImguiMapEditor/CMakeLists.txt` with all 13 `require(...)` cases passing.
- [ ] `python tools/check_arch.py` and `python tools/generate_lookup_tables.py --check` exit `0`.
- [ ] `TableSmoke`, `CarpetSmoke`, `AutoborderSmoke`, `BrushSmoke`, `DoodadBorderSmoke`, and `DoodadContextSmoke` pass via `.\tools\build.ps1 <Target> -Test`.
