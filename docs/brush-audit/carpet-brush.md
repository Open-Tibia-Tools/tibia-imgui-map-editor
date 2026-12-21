# CarpetBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Verdict: Partial**

- **Lookup table & planner core match**: `CarpetLookupTable.inc` matches Redux `carpet_brush_arrays.cpp` on all 256 neighbor masks (`0` diffs), `planTile`/`applyTilePlan` exist, and `CarpetSmoke` runs 9 test sections (undo/redo, drag, context pick, 256-entry sweep).
- **Two P0 parity blockers**: (1) **518 of 853** `<brush type="carpet">` entries in ImGui `data/` (`60.7%`, including `128/150` in `1290..1330` and `3/6` in `760`) lack `align="center"`, and ImGui's `placeCenterTile()` / `planTile()` only check `EdgeType::Center` — making all 518 brushes **completely undrawable** (Redux falls back to the first non-empty group); (2) `AutoborderBrushPreviewProvider::buildPreview()` omits `brushRegistry`, `clientData`, and `ownerBrushId`, breaking seeded preview/commit determinism and `AlwaysOnBottom` sorting in preview.
- **High-impact P1 gaps**: Painting Carpet B over Carpet A **stacks** two carpets instead of replacing Carpet A (Redux `undraw` removes any carpet brush); `parseCarpetBrush` loads unknown/missing `align` into `EdgeType::None` (slot `0`) and loads both inline `id` and nested `<item>`; `chance="0"` is rewritten to `1u`; `undraw` ignores `autoBorder == false`; and `CarpetSmoke` misses all of these cases.

### 2. How It Works in RME Redux

- **Class & registration**: `CarpetBrush` (`source/brushes/carpet/carpet_brush.h:28-91`, `.cpp:33-93`) stores `CarpetBrushItems m_items` (`std::array<CarpetGroup, 14>` at `carpet_brush_items.h:14-49`), `name`, `look_id`, `server_look_id`, and static `uint32_t carpet_types[256]`. Registered as `"carpet"` and initialized via `CarpetBrush::init()` (`source/brushes/brush.cpp:111, 144`). Overrides `canDrag() == true` and `needBorders() == true` (`carpet_brush.h:54-59`).
- **Lookup table**: `carpet_brush_arrays.cpp:33-284` populates `carpet_types[256]` using 8-neighbor bits (`NW=1, N=2, NE=4, W=8, E=16, SW=32, S=64, SE=128`) mapping to `BorderType` values `1..13` (`brush_enums.h:28-42`). Crucially preserves legacy quirks via `static_assert` (`carpet_brush_arrays.cpp:271-277`), e.g. `S -> CSW`, `W|NW -> W`, `N|NW -> CNW`, `E|NW -> CNE`, `S|NW -> CNW`, `N/E/W/NW -> CENTER`, `N|W|E|SW -> CNW`, `W|E|SW -> CSW`, `N|S|E|SW -> E`. Full enclosed block (`N&S&E&W`) checks if exactly 1 diagonal is missing and returns the opposite inner diagonal (`DSE/DSW/DNE/DNW`).
- **XML loading**: `CarpetBrushLoader::load` (`source/brushes/carpet/carpet_brush_loader.cpp:14-115`) parses `lookid` and `server_lookid` (converting `server_lookid` to client `look_id` via `g_item_definitions`), iterates `<carpet align="...">` children using `AutoBorder::edgeNameToID` (`source/brushes/ground/auto_border.cpp:18-40`) plus `"center" -> CARPET_CENTER`, skipping nodes with missing/unknown `align` (lines `36-50`). Supports **either** nested `<item id="..." chance="..."/>` (sets `use_local_id = false`; **requires** `chance`, skips missing `chance`, does **not** clamp negative `chance`, warns & skips invalid/conflicting items, lines `53-89`) **or** inline `<carpet align="..." id="..."/>` (`chance = 1`; returns `false` on invalid/conflicting item, lines `91-112`). Marks `ItemFlag::IsCarpet` and `mutableEditorData(id).brush = &brush`. Ignores `on_blocking` attribute and `<alternate>` children.
- **Fallback selection**: `CarpetBrushItems::getRandomItem(BorderType)` (`source/brushes/carpet/carpet_brush_items.cpp:23-58`) tries: (1) requested alignment if `total_chance > 0`, (2) `CARPET_CENTER` if `total_chance > 0`, (3) **first non-empty group** in `m_groups` (`0..13`). Keeps `chance == 0` as `0`.
- **Draw / undraw / ownership**:
  - `canDraw`: always `true` (`carpet_brush.cpp:48-50`).
  - `undraw`: removes **all** items where `item->isCarpet() && item->getCarpetBrush() != nullptr` (`carpet_brush.cpp:57-61`) — NOT restricted to `this` brush.
  - `draw`: calls `undraw(map, tile)` (so painting Carpet B replaces Carpet A), then `tile->addItem(Item::Create(getRandomCarpet(CARPET_CENTER)))` (`carpet_brush.cpp:52-55`). Works even when `CARPET_CENTER` is empty due to step (3) fallback above.
  - `ownsItem` / `getRelatedItems`: linear scan over all 14 groups (`carpet_brush.cpp:63-85`); `getRelatedItems` does not deduplicate.
  - `getPlacementItemId()`: returns `m_groups[CARPET_CENTER].items.front().id`, or `0` if `CARPET_CENTER` is empty (`carpet_brush.h:49-52`).
- **Neighbor rebuild**: `DrawOperations::draw` (`source/editor/operations/draw_operations.cpp:509-554`) commits draw/undraw, then runs `TileOperations::carpetize` -> `CarpetBrush::doCarpets` -> `CarpetBorderCalculator::calculate` (`source/brushes/carpet/carpet_border_calculator.cpp:28-79`) on `tilestoborder`. For **every** item with a non-null `item->getCarpetBrush()`, computes the 8-bit mask (skipping `nx < 0 || ny < 0`), calls `carpetBrush->getRandomCarpet(...)`, and leaves the item ID unchanged if `id == 0` (`lines 75-77`).
- **Stack order, preview & integrations**: `Tile::addItem` (`source/map/tile.cpp:338-365`) has no carpet-specific rule (only `isAlwaysOnBottom()` sorted by `TopOrder`). `AutoborderPreviewManager` (`source/brushes/managers/autoborder_preview_manager.cpp:146, 157, 163-164`) runs `carpetize` for carpet draws and eraser previews. `BrushOverlayDrawer` (`source/rendering/drawers/overlays/brush_overlay_drawer.cpp:143-144, 473, 484-485`) renders `getPlacementItemId()`. `BrushAutoMatcher` (`source/ui/replace_tool/brush_auto_matcher.cpp:85-118`) matches carpets via `ItemAttributeKey::BorderAlignment`. `CollectionExtractorService` classifies `CarpetBrush` (`source/editor/operations/collection_extractor_service.cpp:82-84`).

### 3. How It Works in Tibia ImGui

- **Class & helpers**: `CarpetBrush` (`ImguiMapEditor/Brushes/Types/CarpetBrush.h:30-100`, `.cpp:28-203`) inherits `BrushBase` with `draggable = true` (`CarpetBrush.cpp:30`). Stores `std::array<std::vector<std::pair<uint16_t, uint32_t>>, 14> itemsByEdge_` and `std::unordered_set<uint16_t> ownedItemIds_`. Shares `Brushes::Helpers::AlignedBrushHelpers.h` with `TableBrush`. `needsBorderUpdate()` and `needBorders()` return `true` (`CarpetBrush.h:37-38`).
- **Lookup service**: `CarpetLookupService::getCarpetTypes` (`ImguiMapEditor/Services/Brushes/CarpetLookupService.cpp:16-22`) returns `kCarpetLookupTable[mask]` (`uint32_t` holding a single 1-byte `EdgeType`, `0x01..0x0D`), generated by `tools/generate_lookup_tables.py:193-354` into `ImguiMapEditor/Services/Brushes/CarpetLookupTable.inc`. Matches Redux `256/256` (`0` diffs).
- **XML loading**: `BrushXmlReader::parseBrush` (`ImguiMapEditor/IO/BrushXmlReader.cpp:104-118`) sets `lookId` and calls `parseCarpetBrush` (`ImguiMapEditor/IO/BrushXmlReaderTypes.cpp:144-169`). `parseEdgeName` (`ImguiMapEditor/Brushes/Enums/BrushEnums.cpp:17-38`) maps `"center"` and the 12 edges, returning `EdgeType::None (0)` on unknown/empty names. `parseCarpetBrush` does **not** skip `EdgeType::None`, and reads **both** inline `id`/`item` and nested `<item>` children (no `use_local_id` guard). `parseChance` defaults missing `chance` to `1` and clamps negatives to `0` (`BrushXmlReaderHelpers.h:30-33`). `addAlignedItem` (`CarpetBrush.cpp:70-79`) rewrites `chance == 0` to `1u`, inserts into `ownedItemIds_`, binds in `BrushRegistry::registerItemBinding`, and sets `lookId_ = itemId` if `lookId_ == 0`.
- **Draw / undraw / plan / apply**:
  - `draw` (`CarpetBrush.cpp:32-43`): calls `placeCenterTile(*tile, ctx)` (erases same-brush items only, calls `selectItem(EdgeType::Center)`, adds nothing if `0`, lines `86-93`), calls `rebuildAround` if `!ctx.brushSettings || ctx.brushSettings->getAutoBorder()`, marks map changed.
  - `undraw` (`CarpetBrush.cpp:45-52`): calls `eraseFromTile` (same-brush only, lines `95-97`), **unconditionally** calls `rebuildAround`, marks map changed.
  - `planTile` (`CarpetBrush.cpp:113-149`): returns `{}` if `!tile || !tileHasBrush(tile)`. Unpacks `CarpetLookupService::getCarpetTypes(neighborMask)` (defaults empty to `{Center}`). For each edge calls `selectItem(edge)`, skipping `0`; if `plan` is empty, retries `EdgeType::Center` only (no fallback to first non-empty group).
  - `applyTilePlan` (`CarpetBrush.cpp:151-181`): updates `ownedItems[0..plan.size()-1]` via `Types::updateItemVisuals`, adds extras via `createTypedItem`, and **removes all excess owned items** (if `plan` is empty, deletes all owned items!).
  - `rebuildTile` (`CarpetBrush.cpp:183-191`): calls `applyTilePlan(*tile, planTile(map, pos))`. Only re-aligns `this` brush.
  - `getPreviewItemId()` (`CarpetBrush.cpp:81-84`): calls `selectItem(EdgeType::Center)` (mutates `registry_.getRng()`), else `lookId_`.
- **Autoborder, strokes & preview**:
  - `CarpetResolver` (`ImguiMapEditor/Services/Autoborder/AutoborderEngine.cpp:195-243`) implements pure `plan()`. `canPlan()` returns `false` when `brushSettings && !getAutoBorder()` (`AutoborderEngine.cpp:303-308`).
  - `BrushStroke.cpp:123-124, 159-162` puts `Carpet` in `WallLike` with full-footprint strokes. `BrushStrokeModes.cpp:123-125` collapses footprint to 1 tile when `Alt` is held during draw.
  - `AutoborderBrushPreviewProvider::buildPreview()` (`ImguiMapEditor/Services/Preview/AutoborderBrushPreviewProvider.cpp:128-135`) leaves `brushRegistry = nullptr`, `clientData = nullptr`, and `ownerBrushId = InvalidBrushId`.
- **Stack order, integrations & tests**: `Domain::Tile::addItem` (`Domain/Tile.cpp:168-195`) mirrors Redux (no `IsCarpet` flag on `Domain::ItemType`, `ItemType.h:42-86`). Integrated with `SelectionActions::borderizeTiles` (`SelectionActions.cpp:120-123, 199-201`), `BrushResolutionDispatch.cpp:53-64`, `BrushResolutionOps.cpp:261-267`, `MagicWandTargetResolver.cpp:276-277, 457`, `MagicWandVisualMatcher.cpp:128, 303`, and `BrushTooltipCollector.cpp:415-421`. `DoodadBrush::rebuildTileWithBrush` (`DoodadBrush.cpp:26-33`) omits `CarpetBrush` despite `#include "CarpetBrush.h"` on line `8`. `CarpetSmoke` (`ImguiMapEditor/CMakeLists.txt:621`, `Tests/CarpetSmoke.cpp`, `Tests/CarpetSmokeHelpers.h`) runs 9 sections on `data/1098` `red carpet` (1 item per alignment, no `d*` edges).

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| 256-entry lookup table (`BorderType` / `EdgeType` `1..13`) | `carpet_brush_arrays.cpp:33-284` | `CarpetLookupTable.inc` (`generate_lookup_tables.py:193-354`) | Full (0/256 diffs) | — |
| `EdgeType` enum values (`0..13`) | `brush_enums.h:28-42` | `BrushEnums.h:26-41` | Full | — |
| Fallback when `center` (or requested edge) is missing | `Center -> first non-empty group` (`carpet_brush_items.cpp:34-55`) | `Center` only; returns `0` (518/853 brushes undrawable!) | Broken | P0 |
| `rebuildTile` when resolved ID is `0` | Keeps existing item (`carpet_border_calculator.cpp:75-77`) | `applyTilePlan(tile, {})` erases all owned items (`CarpetBrush.cpp:166-180`) | Broken (linked to P0) | P0 |
| Deterministic seeded preview/commit parity | Shared RNG (unseeded) | `AutoborderBrushPreviewProvider.cpp:128-135` omits `brushRegistry`/`clientData`/`ownerBrushId` | Broken | P0 |
| Cross-brush carpet replacement on `draw`/`undraw` | Removes any carpet brush (`carpet_brush.cpp:57-61`) | Removes only `ownsItem(item)` (`CarpetBrush.cpp:95-97`) -> stacks two carpets | Partial | P1 |
| Neighbor rebuild across other carpet brushes | Re-aligns every carpet brush on tile (`carpet_border_calculator.cpp:39-78`) | Re-aligns `this` brush only (`CarpetBrush.cpp:183-191`) | Partial | P1 |
| XML unknown/missing `align` handling | Skips node (`carpet_brush_loader.cpp:36-50`) | Inserts into `EdgeType::None` slot `0` (`BrushXmlReaderTypes.cpp:154-165`) | Partial | P1 |
| XML inline `id` + nested `<item>` mutual exclusion | `use_local_id` guard (`carpet_brush_loader.cpp:52, 58, 91`) | Loads both (`BrushXmlReaderTypes.cpp:156-165`) | Partial | P1 |
| XML `chance="0"` & missing `chance` handling | Requires `chance`, keeps `0`, no negative clamp | Defaults missing to `1`, clamps `<0` to `0`, coerces `0 -> 1u` (`CarpetBrush.cpp:73`) | Partial | P1 |
| `undraw` respects `autoBorder` toggle | Caller-gated (`draw_operations.cpp:534`) | `CarpetBrush.cpp:45-52` always calls `rebuildAround` | Partial | P1 |
| `CarpetSmoke` coverage vs P0/P1 edge cases | N/A | 9 sections on `red carpet` only; misses `missing_center`, cross-brush, `d*`, weighted preview, `!autoBorder`, XML | Partial | P1 |
| `ownsItem` / `collectOwnedItemIds` | Linear scan, un-deduped (`carpet_brush.cpp:63-85`) | `unordered_set` $O(1)$, deduplicated (`CarpetBrush.cpp:54-68`) | Better | Intentional Divergence — ImGui Better |
| Plan-then-apply & undo/redo | Mutable `deepCopy` batch (`draw_operations.cpp:509-554`) | Pure `AutoborderEngine::plan()` + `planTile`/`applyTilePlan` + LZ4 `HistoryManager` | Better | Intentional Divergence — ImGui Better |
| XML `server_lookid` vs `lookid` / duplicate binding | Hard-fail/skip on conflict (`carpet_brush_loader.cpp:80-83, 103-106`) | `BrushPreviewDescriptor` + multi-brush `item_bindings_all_` | Better | Intentional Divergence — ImGui Better |
| `getPreviewItemId()` const/RNG purity | Reads `.front()` of `CARPET_CENTER` (`carpet_brush.h:49-52`) | Calls `selectItem(Center)`, mutates `rng_` (`CarpetBrush.cpp:81-84`) | Partial | P2 |
| `Alt`-click during multi-tile draw | Does not collapse footprint | `BrushStrokeModes.cpp:123-125` collapses to 1 tile | Partial | P2 |
| `EraserBrush` / `DoodadBrush` carpet rebuild | `autoborder_preview_manager.cpp:157` calls `carpetize` | `DoodadBrush.cpp:26-33` omits `CarpetBrush`; no `EraserResolver` | Partial | P2 |
| `on_blocking` attribute & `<alternate>` child nodes | Ignored (`carpet_brush_loader.cpp`) | Ignored (`BrushXmlReaderTypes.cpp:153-166`) | Shared gap | P2 |
| Stack order (`AlwaysOnBottom` / `TopOrder`) | `source/map/tile.cpp:338-365` | `Domain/Tile.cpp:168-195` (broken in preview via P0) | Partial (via P0) | P0 |
| Selection borderize, context pick, Magic Wand, tooltips | Present | Present (`SelectionActions.cpp`, `BrushResolutionDispatch.cpp`, `MagicWand*`, `BrushTooltipCollector.cpp`) | Full | — |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Pure plan-then-apply & `planTile`/`applyTilePlan` single source of truth**: `CarpetResolver` in `AutoborderEngine::plan()` delegates to `CarpetBrush::planTile()` / `applyTilePlan()` without mutating `ChunkedMap`.
- **O(1) ownership & deduplicated ID export**: `ownedItemIds_` (`std::unordered_set<uint16_t>`) and deduplicating `collectOwnedItemIds()` (`CarpetBrush.cpp:54-68`).
- **Existing `CarpetSmoke` test harness**: `Tests/CarpetSmoke.cpp` and `Tests/CarpetSmokeHelpers.h` already provide a 256-entry lookup parity cross-check, L-shape drag, erase propagation, undo/redo, and context-pick coverage to extend.
- **Explicit DI, no globals/singletons, RAII, C++20**: Shared free functions in `AlignedBrushHelpers.h`, `BrushPreviewDescriptor` separating `ServerItem` vs `ClientItem`, and safe negative-chance clamping (`BrushXmlReaderHelpers.h:30-33`).
- **Non-fatal duplicate item bindings**: `BrushRegistry::item_bindings_all_` prevents one conflicting XML item from aborting an entire brush load.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **[P0] 518/853 carpet brushes without `align="center"` are completely undrawable**: `CarpetBrush::placeCenterTile()` (`CarpetBrush.cpp:86-93`) and `planTile()` (`CarpetBrush.cpp:113-149`) only try `EdgeType::Center`, returning `0` when absent. Because `518` of `853` carpet brushes in ImGui `data/` (`760:3/6`, `800:3/13`, `1290..1330:128/150`, including `sea (tiny)`, `grass (tiny)`, `wooden floor (tiny)`, `oriental carpet`, `big table`) omit `align="center"`, clicking draws nothing — and if an item existed, `applyTilePlan(tile, {})` (`CarpetBrush.cpp:166-180`) deletes it! Redux `CarpetBrushItems::getRandomItem()` (`carpet_brush_items.cpp:34-55`) falls back from requested edge -> `CARPET_CENTER` -> first non-empty group in `m_groups`, and `CarpetBorderCalculator::calculate()` (`carpet_border_calculator.cpp:75-77`) leaves the existing item untouched if `id == 0`.
- **[P0] Preview context omits `brushRegistry`, `clientData`, and `ownerBrushId`**: `AutoborderBrushPreviewProvider::buildPreview()` (`ImguiMapEditor/Services/Preview/AutoborderBrushPreviewProvider.cpp:128-135`) leaves all three unset, so `AutoborderEngine::plan()` skips `rng_.seed(deterministicSeed(intent))` (`AutoborderEngine.cpp:332-334`) for multi-variant carpets and `Tile::addItem()` (`Domain/Tile.cpp:178`) skips `isOnBottom()` sorting during preview (also affecting `useDirectDraw` when `autoBorder` is OFF, lines `136-163`).
- **[P1] Painting Carpet B over Carpet A stacks instead of replacing**: `CarpetBrush::eraseFromTile()` (`CarpetBrush.cpp:95-97`) removes only `ownsItem(item)`. Redux `CarpetBrush::undraw()` (`carpet_brush.cpp:57-61`) removes **any** carpet item (`item->isCarpet() && item->getCarpetBrush() != nullptr`), so drawing a new carpet replaces the old one instead of stacking two carpets.
- **[P1] Neighbor rebuild only updates `this` brush**: `CarpetBrush::rebuildTile()` (`CarpetBrush.cpp:183-191`) skips neighbor tiles holding a different carpet brush (e.g. from loaded OTBM or before P1 #1). Redux `CarpetBorderCalculator::calculate()` (`carpet_border_calculator.cpp:39-78`) re-aligns every carpet item on the tile via its own `getCarpetBrush()`.
- **[P1] `parseCarpetBrush` accepts `EdgeType::None` and simultaneous inline `id` + nested `<item>`**: `BrushXmlReaderTypes.cpp:153-166` does not skip `EdgeType::None` returned by `parseEdgeName()` (`BrushEnums.cpp:36-37`), polluting slot `0`, `ownedItemIds_`, and `BrushRegistry`. It also lacks Redux's `use_local_id` guard (`carpet_brush_loader.cpp:52, 58, 91`), adding both inline `id` and child `<item>`s if both exist.
- **[P1] `chance="0"` coerced to `1u` & missing `chance` defaulted silently**: `CarpetBrush.cpp:73` and `AlignedBrushHelpers.h:107` rewrite `0` to `1u` (Redux preserves `0`). Redux `CarpetBrushLoader::load:69-72` also warns and skips `<item>` nodes lacking `chance` (note: keep ImGui's negative-chance clamping as it is safer than Redux).
- **[P1] `CarpetBrush::undraw()` ignores `autoBorder` setting**: `CarpetBrush.cpp:45-52` unconditionally calls `rebuildAround` even when `autoBorder` is OFF, inconsistent with `draw()` (`CarpetBrush.cpp:39-41`).
- **[P1] `CarpetSmoke` gaps**: `Tests/CarpetSmoke.cpp` only tests `data/1098` `red carpet` (which has `center` and lacks `dnw`/`dne`/`dse`/`dsw`, `CarpetSmokeHelpers.h:250-253`). It misses `missing_center` (`1330:sea (tiny)`), cross-brush replacement, brush-level `DNW`/`DNE`/`DSE`/`DSW` diagonal overrides, seeded preview/commit parity with `brushRegistry != nullptr` + `AlwaysOnBottom` stacking, `autoBorder == false`, `chance="0"`, and `BrushXmlReader` invalid-`align` / inline+nested rejection.
- **[P2] `getPreviewItemId()` mutates RNG in a `const` method**: `CarpetBrush.cpp:81-84` calls `selectItem(EdgeType::Center)`, advancing `registry_.getRng()` during UI/tooltip reads, and returns `lookId_` (which may be a client ID if XML only gave `lookid`) when `Center` is empty.
- **[P2] `Alt` collapses `Carpet` brush footprint during multi-tile draw**: `BrushStrokeModes.cpp:123-125` collapses any `WallLike` non-erase stroke to `{linePos}` when `Alt` is held, though `CarpetBrush` ignores `ctx.forcePlace`.
- **[P2] `DoodadBrush` and `EraserBrush` do not rebuild adjacent carpets**: `DoodadBrush::rebuildTileWithBrush` (`DoodadBrush.cpp:26-33`) omits `CarpetBrush` despite `#include "CarpetBrush.h"` on line `8`; `AutoborderEngine` has no `EraserBrush` resolver (unlike Redux `autoborder_preview_manager.cpp:157` calling `carpetize`).
- **[P2] Unparsed XML attributes/children (shared with Redux)**: `on_blocking` appears on `19` `<brush type="carpet">` entries (`760`: `6`, `800`: `13`) and `1525-CrystalServer` (Redux-only) contains `9` `<alternate>` children on `new big brown table, horizontal`; neither repo parses them on carpet brushes.
- **[Intentional Divergence — ImGui Better]** Pure `AutoborderEngine::plan()`, `planTile`/`applyTilePlan` split, `unordered_set` ownership + deduped `collectOwnedItemIds()`, negative-chance clamping, `BrushPreviewDescriptor` separating `server_lookid`/`lookid`, and non-fatal `item_bindings_all_` registration.

### 7. Related data/ & XML Findings

- **Cross-repo XML byte parity**: All **26** shared `data/<ver>/brushes/brushes.xml` files (`740`..`1330`) have **100% identical** `<brush type="carpet">` nodes between ImGui and Redux (0 diffs). Redux adds 11 versions (`1010..1077`, `1271`, `10100`, `1525-CrystalServer` with `182` carpet brushes vs `150` in `1330`).
- **ImGui corpus stats (26 versions)**: `853` `<brush type="carpet">` entries (`9,759` `<carpet>` nodes: `9,467` inline `id` + `492` nested `<item>`). All `853` have `name`, `type`, and `server_lookid` (none use `lookid`). All `492` `<item>` nodes have both `id` and `chance` (no `chance="0"`, no negative `chance`, no unknown `align`, no simultaneous inline+nested `<carpet>`, no duplicate item IDs across distinct carpet brushes in `760`, `860`, `1098`, `1330`).
- **Missing `center` alignment — 518/853 brushes (60.7%)**:
  - `data/760`: `3/6` (`oriental carpet`, `big table`, `big table vertical`).
  - `data/800`: `3/13`.
  - `data/1290`, `1310`, `1320`, `1330`: **`128/150` each** (e.g. `sea (tiny)`, `stone sea (tiny)`, `snow sea (tiny)`, `dirty water (tiny)`, `shallow water (tiny)`, `grass (tiny)`, `wooden floor (tiny)`). All 518 are currently **undrawable** in ImGui due to P0 #1.
- **`on_blocking` attribute (19 brushes)**: `data/760` (`6`: `red carpet`, `red carpet (forced on top)`, `oriental carpet`, `big table`, `big table vertical`, `tree crown`) and `data/800` (`13`: same 6 + `straw`, `blue carpet`, `green carpet`, `brown carpet`, `debris`, `debris_1`, `ice debris`). Ignored by both ImGui and Redux loaders.
- **`1525-CrystalServer` (Redux-only)**: `<brush name="new big brown table, horizontal" type="carpet" server_lookid="32972">` contains `9` unexpected `<alternate>` child nodes with comments like `-- south --` / `-- east --` (ignored by both loaders).
- **`data/1098` carpet brushes (13 total)**: `ice floe` (line `4956`), `loose gravel` (`4971`), `sand gravel` (`4986`), `gravel` (`5001`), `straw mat` (`5016`), `tree crown` (`5141`) — all 6 include `dnw`/`dne`/`dse`/`dsw`; `big brown table, horizontal` (`7093`, keys `n,s,cnw,cne,cse,csw,center`, reuses `1606`) and `big brown table, vertical` (`7102`, keys `w,e,cnw,cne,cse,csw,center`, reuses `1611`); `red carpet` (`7741`, look `4398`), `blue carpet` (`7752`), `green carpet` (`7763`), `brown carpet` (`7774`), `old carpet` (`7785`) — 9-key carpets without `d*`.
- **Legacy lookup table quirks (preserved verbatim, 0/256 diffs vs Redux)**: `mask=64 (S) -> CSW`, `mask=1/2/8/16 (NW/N/W/E) -> CENTER`, `mask=9 (W|NW) -> W`, `mask=17 (E|NW) -> CNE`, `mask=65 (S|NW) -> CNW`, `mask=58 (N|W|E|SW) -> CNW`, `mask=56 (W|E|SW) -> CSW`, `mask=75 (NW|N|W|S) -> CNW`, `mask=114 (N|E|SW|S) -> E`. Do **not** alter `tools/generate_lookup_tables.py` unless intentionally breaking Redux parity.

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**:
  1. Make all `518/853` carpet brushes lacking `align="center"` drawable by implementing Redux's 3-step fallback (`requested -> Center -> first non-empty group`) and preserving existing items when resolution yields `0`.
  2. Restore deterministic preview/commit parity by passing `BrushRegistry *` into `BrushPreviewFactory` / `AutoborderBrushPreviewProvider`.
  3. Match Redux cross-brush carpet replacement on `draw`/`undraw` (without adding `IsCarpet` flags to `Domain::ItemType`, using `BrushRegistry` type checks!).
  4. Harden `parseCarpetBrush` (`EdgeType::None` skip, `use_local_id` mutual exclusion, `chance="0"` preservation, optional missing-`chance` warning) and respect `autoBorder == false` on `undraw`.
  5. Make `getPreviewItemId()` side-effect-free and fix `Alt` footprint collapse.
  6. Expand `CarpetSmoke` to cover all P0/P1/P2 gaps.
- **Non-Goals**:
  - Do NOT modify `CarpetLookupTable.inc` or `tools/generate_lookup_tables.py` legacy quirks (Redux parity oracle).
  - Do NOT implement `on_blocking` on carpets (dead attribute in both repos; only `760`/`800`).
  - Do NOT add `IsCarpet` flags to `Domain::ItemType` or global singletons.
  - Do NOT implement `EraserBrush` autoborder resolver or Replace Tool `BrushAutoMatcher` in this task.

### 2. Cross-Plan Dependencies

- **`table-brush.md` (shared files — coordinate edits)**:
  - `Services/Preview/BrushPreviewFactory.h/.cpp` and `Services/Preview/AutoborderBrushPreviewProvider.h/.cpp` (shared P0 fix — implement once).
  - `Brushes/Helpers/AlignedBrushHelpers.h` (`selectWeightedItem` zero-weight preservation).
  - `Brushes/BrushStrokeModes.cpp` (`Alt` footprint collapse restricted to `Wall` / `WallDecoration`).
  - `IO/BrushXmlReaderHelpers.h` (`parseChance` / missing-`chance` warning helper if added).
- **`ground-brush.md` / `wall-brush.md`**: Share `AutoborderBrushPreviewProvider` context fix.
- **`doodad-brush.md` / `eraser-brush.md`**: Decide whether `DoodadBrush::rebuildTileWithBrush` and an `EraserResolver` should rebuild `CarpetBrush` neighbors.
- **Replace Tool (future plan)**: `BrushAutoMatcher` carpet alignment matching (`source/ui/replace_tool/brush_auto_matcher.cpp:85-118`).

### 3. Architecture & Layer Compliance

- Strictly honors `tools/check_arch.py`:
  - `CarpetBrush.*` uses `BrushRegistry` (already injected) for cross-brush carpet checks — no `Domain::ItemType` pollution, no globals.
  - `Services/Preview/*` forward-declares `Brushes::BrushRegistry` (no UI/ImGui deps).
  - File sizes stay well under 500 lines (`CarpetBrush.cpp` = `205`, `AutoborderEngine.cpp` = `356`, `AutoborderBrushPreviewProvider.cpp` = `185`, `BrushXmlReaderTypes.cpp` = `171`, `CarpetSmoke.cpp` = `378`).
  - No new `.cpp` required (extends existing `Tests/CarpetSmoke.cpp`); if splitting tests into another helper header, include it from `CarpetSmoke.cpp` or add explicitly to `ImguiMapEditor/CMakeLists.txt`.

### 4. Ordered Implementation Steps

1. **Share P0 preview context fix** (coordinate with `table-brush.md` Step 1):
   - Add `const Brushes::BrushRegistry *registry = nullptr` to `BrushPreviewFactory::createProvider` and `AutoborderBrushPreviewProvider` constructor; pass `registry_` from `BrushController::refreshPreviewProvider()` (`BrushController.cpp:151-152`).
   - Populate `intent.context.brushRegistry`, `clientData`, `ownerBrushId`, and `variation` in `AutoborderBrushPreviewProvider::buildPreview()` (`AutoborderBrushPreviewProvider.cpp:128-135`).

2. **Fix P0 `missing_center` fallback & empty-plan wipe** (`Brushes/Types/CarpetBrush.h/.cpp`):
   - Add helper `uint16_t CarpetBrush::selectItemWithFallback(EdgeType align) const`:
     1. If `uint16_t id = selectItem(align); id != 0` return `id`.
     2. If `align != EdgeType::Center`, if `uint16_t id = selectItem(EdgeType::Center); id != 0` return `id`.
     3. Iterate `EdgeType` slots `1..13` (skipping `EdgeType::None` slot `0` and already-tried slots); return first non-zero `selectItem(...)`.
     4. Return `0`.
   - Use `selectItemWithFallback(EdgeType::Center)` in `placeCenterTile()` (`CarpetBrush.cpp:86-93`). Guard `eraseFromTile(tile)` or skip adding if `id == 0` (so an empty synthetic brush never wipes existing carpets needlessly).
   - Use `selectItemWithFallback(edge)` in `planTile()` (`CarpetBrush.cpp:130-146`).
   - In `applyTilePlan()` (`CarpetBrush.cpp:151-181`): **return early without erasing** if `plan.empty()` (matching Redux `carpet_border_calculator.cpp:75-77`, preventing accidental deletion of existing carpet items when no fallback exists).

3. **Fix P1 cross-brush carpet replacement & neighbor rebuild scope** (`Brushes/Types/CarpetBrush.h/.cpp`, `Services/Autoborder/AutoborderEngine.cpp`):
   - Add helper `bool isAnyCarpetItem(const Domain::Item *item, const BrushRegistry &registry)` checking: (a) `item->getOwnerBrushId()` resolves to `BrushType::Carpet`, or (b) any entry in `registry.getBrushesForItem(item->getServerId())` has `BrushType::Carpet`.
   - Preserve `ownsItem(item)` as same-brush-only (required by `computeOwnedNeighborMask` and `MagicWand`), and use `isAnyCarpetItem` inside `eraseFromTile(Domain::Tile &tile)` (`CarpetBrush.cpp:95-97`) so drawing Carpet B replaces Carpet A (and erasing with Carpet B removes Carpet A), matching Redux `carpet_brush.cpp:57-61`.
   - Note edge case: erasing Carpet A while holding Carpet B can change Carpet A's adjacent tiles. In `CarpetResolver::resolve()` (`AutoborderEngine.cpp:229-242`) and `CarpetBrush::rebuildAround()`, re-align **every** `CarpetBrush` present on each affected tile (mirroring `SelectionActions.cpp:120-123, 199-201`).

4. **Fix P1 XML parsing & `chance="0"` preservation** (`IO/BrushXmlReaderTypes.cpp`, `Brushes/Types/CarpetBrush.cpp`, `Brushes/Helpers/AlignedBrushHelpers.h`):
   - In `BrushXmlReader::parseCarpetBrush()` (`BrushXmlReaderTypes.cpp:153-166`):
     - If `align == EdgeType::None`, `spdlog::warn(...)` and `continue;` (do not insert into slot `0`).
     - Enforce Redux `use_local_id` mutual exclusion: process `<item>` children first; only read inline `id`/`item` on `<carpet>` when no `<item>` child was present.
     - Warn if an `<item>` child lacks `chance` (keep `parseChance`'s negative-chance clamp to `0`).
   - In `CarpetBrush::addAlignedItem()` (`CarpetBrush.cpp:70-79`): ignore `align == EdgeType::None` or `itemId == 0` defensively, and store `chance` verbatim instead of `chance == 0 ? 1u : chance`.
   - In `Helpers::selectWeightedItem()` (`AlignedBrushHelpers.h:99-111`): do not coerce `0 -> 1u`; return `0` if total weight is `0` (coordinated with `table-brush.md` Step 3).

5. **Fix P1 `undraw()` `autoBorder` gate, P2 `getPreviewItemId()`, and P2 `Alt` footprint** (`Brushes/Types/CarpetBrush.h/.cpp`, `Brushes/BrushStroke.cpp`, `Brushes/BrushStrokeModes.cpp`):
   - Honor `autoBorder == false` when `BrushController::eraseRecordedPosition(s)` falls back to direct `undraw` (add `bool rebuildNeighbors` overload matching `TableBrush`).
   - In `CarpetBrush::getPreviewItemId()` (`CarpetBrush.cpp:81-84`): return first non-zero item ID from `EdgeType::Center`, else first non-zero item in slots `1..13`, else `lookId_` — without calling `registry_.getRng()`. Note: if `BrushPreviewDescriptor` is `ClientItem`, `BrushPreviewResolver.cpp:126-142` already handles it before calling `getPreviewItemId()`.
   - In `BrushStrokeModes.cpp:123-125`: restrict `Alt` single-tile collapse to `Wall` / `WallDecoration`.

6. **Extend `CarpetSmoke`** (`ImguiMapEditor/Tests/CarpetSmoke.cpp`, `Tests/CarpetSmokeHelpers.h`):
   - Add the new `require(...)` cases listed in Section 6 (keep each file `<= 500` lines; split new cases into `Tests/CarpetSmokeEdgeCases.h` if `CarpetSmoke.cpp` approaches 500 lines — currently `378` lines).

### 5. Data / XML Updates

- **No mandatory edits to `data/*/brushes/brushes.xml`**: all 26 shared versions match Redux byte-for-byte.
- Fix P0 #1 in C++ (`selectItemWithFallback`) rather than patching 518 XML brushes — that automatically makes `data/760`, `800`, and `1290..1330` `(tiny)` carpets work identically to Redux.
- **No action** on `on_blocking` (`19` entries in `760`/`800`) unless explicitly requested as a new feature deviating from Redux.

### 6. Verification & Test Plan

- **Architecture & generated table guard**:
  ```powershell
  python tools/check_arch.py
  python tools/generate_lookup_tables.py --check
  ```
- **Targeted incremental builds & tests**:
  ```powershell
  .\tools\build.ps1 TibiaMapEditorCore
  .\tools\build.ps1 CarpetSmoke -Test
  .\tools\build.ps1 TableSmoke -Test
  .\tools\build.ps1 AutoborderSmoke -Test
  .\tools\build.ps1 BrushSmoke -Test
  .\tools\build.ps1 DoodadBorderSmoke -Test
  .\tools\build.ps1 DoodadContextSmoke -Test
  ```
- **Concrete `require(...)` cases to add in `Tests/CarpetSmoke.cpp` (or `CarpetSmokeEdgeCases.h`)**:
  1. `requireMissingCenterBrushDraws`: load `data/1330/brushes/brushes.xml` `sea (tiny)` (no `align="center"`); draw on empty tile -> asserts item count == `1`, `ownsItem` == `true`, painting a 2x2 block produces valid edge/corner alignments (and does not erase tile to empty).
  2. `requireEmptyPlanPreservesExisting`: synthetic brush with only `EdgeType::N` at `{id=500, chance=0}` (or empty after fallback); `applyTilePlan(tile, {})` leaves existing item intact.
  3. `requireCrossBrushReplacement`: draw `red carpet` at `{x,y}`, then draw `blue carpet` at `{x,y}`; assert tile has count == `1`, `blue.ownsItem` == `true`, `red.ownsItem` == `false`. Also assert drawing/erasing `blue` next to a `red` tile keeps `red` neighbors properly aligned.
  4. `requireDiagonalOverridesOnIceFloe`: using `data/1098` `ice floe` (which defines `dnw`/`dne`/`dse`/`dsw`), verify all 4 single-missing-diagonal enclosed masks (`255 ^ NW -> DSE`, `255 ^ NE -> DSW`, `255 ^ SW -> DNE`, `255 ^ SE -> DNW`) resolve to the exact XML item IDs at the brush level.
  5. `requireSeededMultiVariantPreviewMatchesCommit`: synthetic carpet with 3 weighted `Center` items and `AlwaysOnBottom` flags; construct `AutoborderBrushPreviewProvider(&brush, &settings, &map, &registry)` and assert preview item IDs and stack order match `AutoborderEngine::plan()` commit byte-for-byte, and `getPreviewItemId()` does not mutate `registry.getRng()`.
  6. `requireXmlRejectsUnknownAlignAndMutualExclusion`: parse `<brush name="c" type="carpet"><carpet align="bogus" id="10"/><carpet id="11"/><carpet align="n" id="12"><item id="13" chance="1"/></carpet></brush>` via `BrushXmlReader`; assert `ownsItem(10)==false`, `ownsItem(11)==false`, `ownsItem(12)==false` (nested `<item>` takes precedence), `ownsItem(13)==true`.
  7. `requireChanceZeroExcluded`: synthetic carpet with `{id=200, chance=0}` and `{id=201, chance=5}`; 100 selections yield only `201`.
  8. `requireAutoBorderOffSkipsRebuildOnDrawAndUndraw`: with `settings.setAutoBorder(false)`, draw and undraw adjacent to an existing carpet; assert neighbor stays unchanged.
  9. `requireAltDoesNotCollapseMultiTileFootprint`: with brush size > 1 and `Modifiers::Alt`, drag stroke paints full footprint.

### 7. Definition of Done

- [ ] `CarpetBrush` implements 3-step fallback (`requested -> Center -> first non-empty group`), making all `518/853` center-less carpet brushes drawable.
- [ ] `CarpetBrush::applyTilePlan` leaves existing items intact when `plan.empty()`.
- [ ] `AutoborderBrushPreviewProvider` populates `brushRegistry`, `clientData`, `ownerBrushId`, and `variation` on `PlacementIntent::context` (shared with `table-brush.md`).
- [ ] `CarpetBrush::eraseFromTile` replaces any carpet brush (not just `this`), and rebuilds re-align all carpet brushes on affected tiles.
- [ ] `BrushXmlReader::parseCarpetBrush` skips `EdgeType::None` and enforces `use_local_id` mutual exclusion.
- [ ] `chance="0"` preserved in `CarpetBrush::addAlignedItem` and `Helpers::selectWeightedItem`.
- [ ] Direct `undraw` respects `autoBorder == false`, `getPreviewItemId()` does not mutate `rng_`, and `Alt` does not collapse multi-tile carpet footprint.
- [ ] `Tests/CarpetSmoke.cpp` includes all 9 new `require(...)` cases and stays `<= 500` lines per file.
- [ ] `python tools/check_arch.py` and `python tools/generate_lookup_tables.py --check` exit `0`.
- [ ] `CarpetSmoke`, `TableSmoke`, `AutoborderSmoke`, `BrushSmoke`, `DoodadBorderSmoke`, and `DoodadContextSmoke` pass via `.\tools\build.ps1 <Target> -Test`.
