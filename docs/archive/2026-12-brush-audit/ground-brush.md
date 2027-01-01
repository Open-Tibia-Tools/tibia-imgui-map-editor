# GroundBrush & Auto-Border — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Parity Verdict: Partial**

- Core ground auto-border foundations match RME Redux closely: 256-entry lookup table (`BorderLookupTable.inc` vs `GroundBrush::border_types[256]`), inner-before-outer z-order rule selection, `friend`/`enemy` + `hate_friends` semantics, ground-equivalent terrain conversion, and a superior pure scratch-map planner (`AutoborderEngine::plan()`).
- Five **P0** correctness bugs break parity in real editing: `AutoborderBrushPreviewProvider::buildPreview()` drops `brushRegistry`/`ownerBrushId`/`clientData`/`modifiers`/`altReplace` (breaking RNG determinism, preview/commit parity, and ALT preview); `updateBorderItems()` fails to merge identical border template IDs across distinct rules and uses center z-order instead of neighbor z-order; `hasOuterZilchBorderRule()` ignores `optionalBorder_` and never clears stale `optional_border` flags; `eraseFromTile()` unconditionally clears `ground_brush_id` and `optional_border` on non-owned ground tiles; and multi-tile ALT-replace mis-locks on single click, drag, and raw-ground starts.
- Existing `docs/ground-brush-architecture.md` is stale and inaccurate (cites nonexistent `ScopedSeed`, obsolete line numbers `GroundBrush.cpp:723-741` and `BrushController.cpp:1554/1592`, and prematurely declares full RME parity). Six **P1** gaps (including missing `Ctrl+D` flood fill, strict `&&` diagonal fallback, `getBrushesForItem` early-return, `match_group`-only specific skip, duplicate brush overwrite, and missing `selectGroundBrush` parity) plus **P2** items remain.

Counts: **5 P0**, **6 P1**, **7 P2**.

### 2. How It Works in RME Redux

Oracle root: `e:\Github\remeres-map-editor-redux`.

- **Class & Registry**: `GroundBrush : public TerrainBrush` (`source/brushes/ground/ground_brush.h:25-150`, `source/brushes/brush.h:226-267`). Stored in `g_brushes` (`BrushMap` keyed case-sensitively by `std::string`, `source/brushes/brush.cpp:61, 114-196`). `Brushes::unserializeBrush()` (`source/brushes/brush.cpp:122-180`) rejects reserved names `"all"` / `"none"` and **merges** duplicate `<brush name="...">` entries by reusing the existing instance and calling `brush->load(node, subWarnings)`.
- **Data Model & Loading**:
  - `AutoBorder` (`source/brushes/ground/auto_border.h:27-80`, `auto_border.cpp:13-98`): `std::array<uint32_t, 13> tiles` (1 item ID per `BorderType`, no per-edge weights), `id`, `group`, `ground`. `AutoBorder::load()` (`auto_border.cpp:75-95`) sets `ItemFlag::AlwaysOnBottom`, `ItemFlag::IsBorder`, optional `ItemFlag::IsOptionalBorder`, `ItemAttributeKey::BorderGroup`, `ItemAttributeKey::BorderAlignment`, and (when `ground == true`) `ItemAttributeKey::BorderBaseGroundId` + `editorData.brush = owner`.
  - `GroundBrushLoader::load()` (`source/brushes/ground/ground_brush_loader.cpp:16-418`): loads `lookid`, `server_lookid`, `z-order`, `solo_optional`, `randomize` (`:18-42`); ground `<item>` entries with cumulative `total_chance` (`:46-80`), validating item exists, `isGroundTile()`, and single-brush ownership; `<optional>` via `ground_equivalent` or `id` with duplicate warning (`:81-124`); `<border>` via `id` (including `id="0"` for rule-only/specific blocks) or `ground_equivalent`, resolving `to="all"` → `Brush::WILDCARD_ID`, `to="none"` → `0`, or named brush (warning + skip if missing), `super` (stored, unused), `align` (defaults `outer`) (`:125-225`); `<specific>` (`match_border`, `match_group`, `match_item` which resets `match_group = 0`, `replace_border`, `replace_item`, `delete_borders`, `keep_border`) (`:226-374`); `<friend>` / `<enemy>` (`"all"` → `WILDCARD_ID`, sets `hate_friends`) (`:375-404`); `<clear_borders>` (`borders.clear()`) and `<clear_friends>` (`:405-410`); disables `randomize` if `total_chance == 0` (`:413-415`).
  - `hasOuterZilchBorder()` (`ground_brush.h:98-100`) returns `has_zilch_outer_border || optional_border`; `hasOuterBorder()` (`ground_brush.h:104-106`) returns `has_outer_border || optional_border`.
- **Lookup Table**: `GroundBrush::init()` copies `constexpr` 256-entry `ground_border_table` (`source/brushes/ground/ground_brush_arrays.cpp:31-119`). Priority: diagonals (only when opposite two cardinals absent), then unused H/V sides, then corners (only when both adjacent cardinals absent).
- **Draw / Undraw / Terrain Placement / ALT-Replace**:
  - `GroundBrush::draw()` (`ground_brush.cpp:57-87`): checks optional `std::pair<bool, GroundBrush*>*` ALT-replace param (`first == true` → empty-only; else `other == param.second`), picks item using `random(1, total_chance)` with `if (chance < item_block.chance)` (fallback `border_items.front().id`), and delegates to `TerrainPlacement::placeBrushItem(*tile, id)` (`terrain_placement.cpp:12-33`), which replaces ground with `borderBaseGroundId()` if item is a ground-border piece.
  - `GroundBrush::undraw()` (`ground_brush.cpp:50-55`): clears `tile->ground = nullptr` **only** if `tile->hasGround() && tile->ground->getGroundBrush() == this`. Does not touch borders or `optional_border` directly (subsequent `borderize` pass updates borders).
  - `GroundBrush::ownsBorderItem()` (`ground_brush.cpp:167-188`) checks optional border, all `borders[i]->autoborder->tiles`, and specific `to_replace_id`/`with_id`.
  - `friendOf()` (`source/brushes/brush.cpp:284-290`): checks `friends` for `other->getID()` or `WILDCARD_ID`; returns `found ? !hate_friends : hate_friends`.
  - ALT-replace caller (`source/rendering/ui/drawing_controller.cpp:148-156`): locks `editor.replace_brush = draw_tile ? draw_tile->getGroundBrush() : nullptr` at the cursor tile before calling `editor.draw(...)` (`draw_operations.cpp:140-149`).
  - Flood fill (`source/brushes/brush_utility.cpp:18-131`): `Ctrl+D` (`drawing_controller.cpp:163-164`) runs 4-connected `FloodFill()` bounded by `BLOCK_SIZE = 128` grid and `BLOCK_SIZE * 16 = 2048` step cap on matching `GroundBrush`.
- **Border Calculation**: `GroundBorderCalculator::calculate()` (`source/brushes/ground/ground_border_calculator.cpp:16-406`):
  - Neighbor extraction returns `nullptr` for empty **or** unbrushed ground tiles (`:17-23, 52`).
  - Groups same-brush neighbors into 8-bit `tiledata` mask. Checks `other->friendOf(borderBrush) || borderBrush->friendOf(other)` (`:73-78`): skips normal borders (sets `only_mountain = true` if `other->hasOptionalBorder()`).
  - Optional border cluster gets `z = 0x7FFFFFFF` when `other->hasOptionalBorder() && tile->hasOptionalBorder()`; clears `tile->setOptionalBorder(false)` on empty center when no optional border applies (`:91-101, 259-268`).
  - `GroundBrush::getBrushTo(first, second)` (`ground_brush.cpp:89-131`): if `first && second && first->z < second->z && second->hasOuterBorder()`, tries `first`'s inner rule first, then `second`'s outer rule; otherwise `first`'s inner rule. Zilch (`second == nullptr`): `first`'s inner `to == 0` at `z = -1000`. Empty center (`first == nullptr`): `second`'s outer `to == 0` when `second->hasOuterZilchBorder()`.
  - Clusters merge by `borderCluster.border == borderBlock->autoborder`, updating `z = max(z, other->getZ())` (`:107-121, 233-242`). Note: initial cluster `z` is `other->getZ()`, **not** `first->getZ()` (`:126, 247`).
  - Sorts clusters ascending by `z`, deduplicates `specificList` pointers (`:281-287`), calls `cleanBorders(tile)`, iterates `borderList.back()` down to front calling `TileOperations::addBorderItem()` (inserts at index 0, so highest `z` ends last / drawn on top).
  - Diagonal fallback (`:315-339`): emits **each** defined straight side (`h1`, `h2`) independently.
  - Specific cases (`:345-405`): counts matches while stopping at first non-border item (`:350-352`), checks `items_to_match.size()`, replaces first `to_replace_id` with `with_id`, deletes other matched items unless `keepBorder` (or `delete_all`). Does **not** inspect `tile->ground`.
- **Preview & History**: `AutoborderPreviewManager` (`source/brushes/managers/autoborder_preview_manager.cpp:36-215`) copies footprint+3 into a buffer `BaseMap`, passes `alt_pressed` + `editor.replace_brush` (`:123-133`), runs `borderize` on `tilestoborder` then `tilestodraw`, and prunes unchanged tiles. `drawGroundOrEraserImpl()` (`draw_operations.cpp:136-210`) records two actions (draw then border) inside one `BatchAction`. `SelectionOperations::randomizeSelection()` (`selection_operations.cpp:120-144`) gates on `groundBrush->isReRandomizable()` and preserves `actionID`/`uniqueID`.

### 3. How It Works in Tibia ImGui

Target root: `e:\Github\tibia-imgui-map-editor`.

- **Class & Registry**: `GroundBrush : public BrushBase` (`ImguiMapEditor/Brushes/Types/GroundBrush.h:15-100`, `GroundBrush.cpp:1-484`, split with `GroundBorderUpdater.cpp:1-474`). Stored in `BrushRegistry::named_brushes_` keyed lowercase (`BrushRegistry.cpp:22-27, 38-68`). `addBrush()` **overwrites** existing entries with the same normalized name instead of merging.
- **Data Model & Loading**:
  - `BorderBlock` (`ImguiMapEditor/Brushes/Data/BorderBlock.h:57-128`, `BorderBlock.cpp:12-70`): stores `std::array<std::vector<std::pair<uint32_t, uint32_t>>, 14>` (supports weighted items per edge and `EdgeType::Center`), `ownerBrush_`, `groundEquivalent_`, `group_`, and `specificCases_`.
  - `SpecificCaseBlock` (`BorderBlock.h:21-51`): stores `itemsToMatch_`, `matchGroup_`, `groupMatchAlignment_`, `toReplaceId_`, `withId_`, `deleteAll_`, `keepBorder_`. `getRequiredMatchCount()` returns `itemsToMatch_.size() + (matchGroup_ != 0 ? 1u : 0u)`.
  - `MaterialsXmlReader::processBordersNode()` (`ImguiMapEditor/IO/MaterialsXmlReader.cpp:77-110`): parses `borders.xml` (`id`, `group`, `borderitem` with `item`/`id`, `edge`, `chance`), registers templates in `BrushRegistry::registerBorderTemplate()` (`BrushRegistryBorders.cpp:19-49`). Does **not** write `AlwaysOnBottom`, `IsBorder`, `IsOptionalBorder`, `group`, or `alignment` to `ItemDefinitionStore`. Only `BrushRegistry::bindGroundEquivalentIds()` (`BrushRegistryBorders.cpp:82-105`) writes `border_base_ground_id` for ground items.
  - `BrushXmlReader::parseGroundBrush()` (`ImguiMapEditor/IO/BrushXmlReaderTypes.cpp:33-94`) + `parseInlineBorderRule()` (`BrushXmlReaderHelpers.h:129-202`): accepts `type="ground"` and `type="border"` (`BrushXmlReader.cpp:107`), parses `z-order`, `<item id chance>`, `<border>` (merges `ground_equivalent` and `specific` onto template copy when `id` has no `<borderitem>`), `<optional>` (reads `solo_optional` from parent `<brush>`), `<friend>`, `<enemy>`, `<clear_borders>` (calls `clearBorderRules()`, which also unregisters item bindings at `GroundBrush.cpp:232-300`), and `<clear_friends>`. Does **not** parse `randomize` or reject reserved names `"all"`/`"none"`.
- **Lookup Table**: `BorderLookupService` (`ImguiMapEditor/Services/Brushes/BorderLookupService.h/.cpp`) reads auto-generated `BorderLookupTable.inc` produced by `tools/generate_lookup_tables.py:83-131` (verified identical logic to Redux `ground_brush_arrays.cpp:31-103`).
- **Resolution, Draw & Undraw**:
  - `GroundBrush::resolveGroundBrush()` (`GroundBrush.cpp:63-118`): checks `tile.getGroundBrushId()`, then `ground->getOwnerBrushId()`, then `registry.getBrushesForItem(groundId)` requiring `hasDrawableGroundItem(groundId)`, then ground-equivalent `border_base_ground_id` / `BorderItemMetadata::groundEquivalent`.
  - `GroundBrush::placeGroundTile()` (`GroundBrush.cpp:338-363`): runs `shouldSkipAltGroundPlacement()` (`:20-59`), picks weighted item via `WeightedSelection::select(registry_.getRng(), weights)` (`WeightedSelection.cpp:6-29`), resolves `metadata->groundEquivalent` if present, sets ground and `tile.setGroundBrushId(ctx.ownerBrushId)`.
  - `GroundBrush::eraseFromTile()` (`GroundBrush.cpp:365-375`): removes ground if `ownsItem(ground)`, then **unconditionally** calls `tile.setGroundBrushId(InvalidBrushId)`, removes items matching `isBorderItem()`, and calls `tile.setOptionalBorder(false)`.
  - `GroundBrush::connectsTo()` (`GroundBrush.cpp:428-440`): lowercase name match + `"all"`, returns `listed ? !hateFriends_ : hateFriends_`.
  - `GroundBrush::rebuildTile()` (`GroundBrush.cpp:386-426`): materializes groundless tile only if a neighbor satisfies `hasOuterZilchBorderRule()` (checks `rule.outer && rule.targetNone` only — **omits `optionalBorder_`**), calls `updateBorderItems()`, and removes newly created tile if still empty.
- **Border Calculation**: `GroundBrush::updateBorderItems()` (`ImguiMapEditor/Brushes/Types/GroundBorderUpdater.cpp:54-472`):
  - Removes existing borders via `registry_.getBrushesForItem()` returning on the **first** `GroundBrush` (`:91-99`; same early-return at `:374-378`).
  - Resets ground-equivalent variants in `tile->ground` back to `border_base_ground_id` (`:102-106`).
  - Marks unbrushed ground neighbors as `blocksBorder = true` (`:271-272, 283-286`).
  - Handles `connectsTo` suppression (`:308-314`) and optional borders (`:316-322`) at `std::numeric_limits<int>::max()`.
  - `resolveRuleTo()` (`:131-194`): implements Redux z-order priority rule, **but** assigns `zOrder = centerBrush->getZOrder()` for inner rules (`:168, 189`) instead of `neighborBrush->getZOrder()`.
  - `appendCluster()` (`:196-220`): merges only when `cluster.block == block && cluster.ownerBrush == ownerBrush && cluster.zOrder == zOrder` (pointer identity on `BorderRule::block`).
  - `addEdgeWithFallback()` (`:244-260`): replaces `tile->ground` if border item is ground-equivalent (`:229-238`); diagonal fallback requires `block.hasItemsFor(h1) && block.hasItemsFor(h2)` (both present).
  - Emits clusters in reverse sorted order (`clusters.rbegin()`..`rend()`) inserting at index `0` (`:357-362`), matching Redux stack order (highest z last / on top).
  - Specific cases (`:345-354, 381-471`): no pointer dedup; skips if `itemsToMatch` is empty (`:396`); matches `ground` as well as all `tile.items` (no stop at non-border); supports ground-equivalent replacement + `pendingOverlayBorder`; keeps group-matched borders in action loop (`:436-437`).
- **Planner, Preview & Stroke Flow**:
  - `AutoborderEngine::plan()` (`ImguiMapEditor/Services/Autoborder/AutoborderEngine.cpp:320-354`): pure `TileDiffList` output via `GroundResolver` (`:148-193`) on a cloned `scratchMap` (read positions = `expandByOne(affected)`), seeding `intent.context.brushRegistry->getRng()` (`:332-334`) when non-null.
  - `BrushController::continueGroundLikeStroke()` (`BrushStrokeModes.cpp:76-102`) batches all Bresenham+footprint positions into one `paintRecordedPositions()` / `eraseRecordedPositions()` call (`BrushStroke.cpp:245-288`, `BrushStrokeModes.cpp:20-69`) using cached `autoborderEngine_` (`BrushController.h:394`) and `applyPlannedIntentWithHistory()` (`PlannedMutation.cpp:9-35`).
  - `AutoborderBrushPreviewProvider::buildPreview()` (`Services/Preview/AutoborderBrushPreviewProvider.cpp:119-183`): calls `engine_.plan(*map_, intent)` **without** setting `brushRegistry`, `ownerBrushId`, `clientData`, `modifiers`, or `altReplace` (`:128-135`).
- **Stale Doc Corrections (`docs/ground-brush-architecture.md`)**:
  - Cites `WeightedSelection::ScopedSeed` (`:219`) — does not exist in `WeightedSelection.h:1-38`.
  - Cites `BrushController.cpp:1554/1592` (`:161`) and `GroundBrush.cpp:723-741` (`:261`) — obsolete after split (`BrushController.cpp` is 280 lines; `GroundBrush.cpp` is 484 lines).
  - Claims §4.1/§4.2 per-position drag planning is unfixed (`:151-163, 252-254`) while §4.7 (`:263-266`) contradicts itself and correctly notes `autoborderEngine_` and `paintRecordedPositions()` are implemented.
  - Claims preview/commit are "pixel-identical" (`:111, 205-208, 287`) — false because `AutoborderBrushPreviewProvider` omits `brushRegistry`/`ownerBrushId`/`clientData`/`altReplace`.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| 256-entry border lookup table | `ground_brush_arrays.cpp:31-119` | `BorderLookupTable.inc` + `tools/generate_lookup_tables.py:83-131` | Full | — |
| Inner vs outer z-order rule priority | `ground_brush.cpp:89-131` | `GroundBorderUpdater.cpp:131-194` | Full | — |
| Cluster z-order value (neighbor `other->getZ()`) | `ground_border_calculator.cpp:110-112, 126, 236-247` | Uses `centerBrush->getZOrder()` for inner rules (`GroundBorderUpdater.cpp:168, 189`) | Divergent (Bug) | P0 |
| Cluster merge across identical border template | Merges by `autoborder` ptr (`ground_border_calculator.cpp:108-112`) | Merges by `&BorderRule::block` ptr (`GroundBorderUpdater.cpp:205-207`) | Partial (Bug) | P0 |
| `friend`/`enemy` + `hate_friends` + `all` + `clear_friends` | `brush.cpp:284-290`, `ground_brush_loader.cpp:375-410` | `GroundBrush.cpp:182-199, 428-440`, `GroundBorderUpdater.cpp:308-314` | Full | — |
| `clear_borders` + binding cleanup | `borders.clear()` only (`ground_brush_loader.cpp:405-406`) | Clears rules & unregisters bindings (`GroundBrush.cpp:232-300`) | ImGui Better | — |
| Optional border + `solo_optional` on ground tile | `ground_border_calculator.cpp:91-101` | `GroundBorderUpdater.cpp:316-322` | Full | — |
| Optional border on groundless tile + flag cleanup | `hasOuterZilchBorder()` includes `optional_border`; clears flag (`ground_brush.h:98-100`, `ground_border_calculator.cpp:259-268`) | `hasOuterZilchBorderRule()` omits `optionalBorder_`; never clears flag (`GroundBrush.cpp:448-452`) | Partial (Bug) | P0 |
| Inner zilch (`to="none"`, `z=-1000`) & outer zilch materialization | `ground_brush.cpp:112-129`, `draw_operations.cpp:200-203` | `GroundBorderUpdater.cpp:134-159`, `GroundBrush.cpp:390-425` | Full (empty tile cleanup better) | — |
| Ground-equivalent placement & reset | `terrain_placement.cpp:12-33`, `auto_border.cpp:75-78` | `GroundBrush.cpp:353-357`, `GroundBorderUpdater.cpp:102-106, 229-238`, `BrushRegistryBorders.cpp:82-105` | Full (ImGui handles `tile->ground` too) | — |
| Specific cases: `match_border`/`match_item`/`match_group`/`replace_*`/`delete_borders`/`keep_border` | `ground_brush_loader.cpp:226-374`, `ground_border_calculator.cpp:345-405` | `BrushXmlReaderHelpers.h:147-199`, `GroundBorderUpdater.cpp:345-471` | Partial (`match_group`-only skipped; no ptr dedup; `match_item` doesn't clear group) | P1 |
| Border item removal & `isBorderLikeItem` check | `item->isBorder()` (`ground_border_calculator.cpp:276-278`) | First-brush early return (`GroundBorderUpdater.cpp:91-99, 374-378`) | Partial (Bug) | P1 |
| Diagonal fallback (1 vs 2 straight edges) | Emits each defined side independently (`ground_border_calculator.cpp:333-337`) | Requires `h1 && h2` (`GroundBorderUpdater.cpp:254-258`) | Partial | P1 |
| Weighted ground item selection | Off-by-one bug (`ground_brush.cpp:74-81`) | Exact uniform distribution (`WeightedSelection.cpp:6-29`) | ImGui Better | — |
| Weighted border item selection | Fixed 1 ID/edge (`auto_border.h:64`) | Weighted vector/edge (`BorderBlock.h:117`) | ImGui Better | — |
| `randomize` XML attribute | Parsed & checked in `randomizeSelection` (`ground_brush_loader.cpp:40-42`, `selection_operations.cpp:129`) | Ignored; uses `drawable_count > 1` (`SelectionActions.cpp:318-326`) | Partial | P2 |
| `super` border attribute | Parsed, unused (`ground_brush_loader.cpp:197-199`) | Parsed, unused (`BrushXmlReaderHelpers.h:134`) | Parity (both dead) | P2 |
| `undraw` / `eraseFromTile` ownership safety | Only clears ground if `getGroundBrush() == this` (`ground_brush.cpp:52-54`) | Unconditionally clears `ground_brush_id` & `optional_border` (`GroundBrush.cpp:365-375`) | Partial (Bug) | P0 |
| ALT-replace (single click, drag, raw-ground, preview) | Cursor-locked `editor.replace_brush` (`drawing_controller.cpp:148-156`, `autoborder_preview_manager.cpp:123-133`) | Per-tile reset on click, order-dependent on drag, raw-ground reset, no preview (`GroundBrush.cpp:20-59`, `BrushVariationOps.cpp:26-59`) | Partial (Bug) | P0 |
| Flood fill (`Ctrl+D` bucket fill) | `BrushUtility::FloodFill()` (`brush_utility.cpp:18-131`, `drawing_controller.cpp:163-164`) | Not implemented | Missing | P1 |
| Live preview parity & deterministic RNG | `AutoborderPreviewManager` (no deterministic seed) | `AutoborderBrushPreviewProvider` omits `brushRegistry`/`ownerBrushId`/`clientData`/`altReplace` (`:128-135`); `plan()` mutates `registry.rng_` (`AutoborderEngine.cpp:332-334`) | Partial (Bug) | P0 |
| Batched multi-tile planning & undo/redo | Two actions in `BatchAction` (`draw_operations.cpp:136-210`) | Single `AutoborderEngine::plan()` + `TileDiffList` + LZ4 `HistoryManager` (`BrushStroke.cpp:245-288`) | ImGui Better | — |
| Duplicate `<brush>` XML merging & reserved names | Merges existing; rejects `"all"`/`"none"` (`brush.cpp:122-180`) | Overwrites (`BrushRegistry.cpp:49-60`); no reserved-name check (`BrushXmlReader.cpp:94-97`) | Partial | P1 |
| Eyedropper `selectGroundBrush()` | `tile->getGroundBrush()` | Skips `hasDrawableGroundItem` & `border_base_ground_id` (`BrushResolutionOps.cpp:111-129`) | Partial | P1 |
| Border item flags in `ItemDefinitionStore` | Sets `AlwaysOnBottom`, `IsBorder`, `IsOptionalBorder`, `BorderGroup`, `BorderAlignment` (`auto_border.cpp:80-95`) | Sets only `border_base_ground_id` (`BrushRegistryBorders.cpp:82-105`) | Partial | P2 |
| Unbrushed ground neighbor handling | Treated as `nullptr` (zilch) (`ground_border_calculator.cpp:17-23`) | Marked `blocksBorder = true` (`GroundBorderUpdater.cpp:271-272`) | Intentional Divergence | — |
| Unknown border ID / duplicate `<optional>` warnings | Warns & skips (`ground_brush_loader.cpp:83-86, 162-165`) | Silently pushes empty rule / overwrites (`BrushXmlReaderTypes.cpp:56-81`) | Partial | P2 |
| `canDraw()` | Always `true` (`brush.h:231-233`) | Always `true` (`IBrush.h:188-191`) | Full | — |
| `ownsItem()` / `collectOwnedItemIds()` | `ownsBorderItem()` separate from ground (`ground_brush.cpp:167-188`) | `ownsItem()` covers ground + borders; `isBorderItem()` filters (`GroundBrush.cpp:154-171, 480-482`) | Full | — |

### 5. What ImGui Does Better (MUST PRESERVE)

1. **Pure Plan-Then-Apply Architecture (`AutoborderEngine::plan()`)**: Clones read neighborhood (`expandByOne(affected)`) into a scratch `ChunkedMap`, produces `TileDiffList` without mutating the live map (`AutoborderEngine.cpp:320-354`), and bridges cleanly to LZ4 `HistoryManager` via `applyPlannedIntentWithHistory()` (`PlannedMutation.cpp:9-35`).
2. **No Globals / Explicit DI & RAII**: `GroundBrush` takes `BrushRegistry&`, `BrushController` owns `AutoborderEngine autoborderEngine_` and per-stroke `altReplaceState_`, and `DrawContext` carries explicit non-owning pointers — zero `g_gui`/`g_brushes`/`g_settings` globals.
3. **Unbiased Weighted Selection & Weighted Borders**: `WeightedSelection::select()` (`WeightedSelection.cpp:6-29`) uses `[0, totalWeight - 1]` with `roll < cumulative` (fixing Redux's off-by-one bias in `ground_brush.cpp:74-81` that over-picks `border_items.front()`), and `BorderBlock` supports weighted multi-variant border edges (`BorderBlock.h:117`).
4. **Single-Call Multi-Tile Batching**: `continueGroundLikeStroke()` deduplicates the entire Bresenham + brush footprint and calls `paintRecordedPositions()` once (`BrushStrokeModes.cpp:76-102`, `BrushStroke.cpp:245-288`).
5. **Ground-Equivalent Specific Cases & Resilient Item Scan**: `GroundBorderUpdater.cpp:400-470` scans all items (doesn't abort on a non-border item like Redux `:350-352`), handles ground-equivalent replacements directly on `tile->ground` with `pendingOverlayBorder`, and avoids Redux's `group`-ID-vs-`itemID` collision (`ground_brush_loader.cpp:279`).
6. **Clean `<clear_borders>` & Empty-Tile Cleanup**: `clearBorderRules()` unregisters item bindings (`GroundBrush.cpp:232-300`), and `rebuildTile()` deletes newly materialized tiles that stay empty (`GroundBrush.cpp:423-425`).
7. **Unified `BrushXmlReader` Border Template Merge**: When `<border id="..." ground_equivalent="...">` has both attributes, ImGui merges `ground_equivalent` and `<specific>` onto the copied template (`BrushXmlReaderTypes.cpp:56-68`); Redux ignores `ground_equivalent` when `id` is present (`ground_brush_loader.cpp:129-168`).

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **[P0-1] Preview Parity & RNG Determinism Broken (`AutoborderBrushPreviewProvider::buildPreview()` + `AutoborderEngine::plan()`)**:
  - `AutoborderBrushPreviewProvider.cpp:128-135` leaves `intent.context.brushRegistry = nullptr`, `ownerBrushId = InvalidBrushId`, `clientData = nullptr`, `modifiers = 0`, and `altReplace = nullptr`.
  - `AutoborderEngine::plan()` (`AutoborderEngine.cpp:332-334`) only seeds RNG when `intent.context.brushRegistry != nullptr` — AND mutates `BrushRegistry::rng_` inside a `const` method! So preview rolls unseeded RNG state while commit re-seeds with `deterministicSeed(intent)`. `AutoborderSmoke.cpp:229-230` only passes on `cave` by luck (`item 351` has 60% weight in `data/1098/brushes/brushes.xml:577-582`).
  - Also `useDirectDraw` (`AutoborderBrushPreviewProvider.cpp:136-163`) drops the same fields and ignores `canDraw()`, and `AutoborderBrushPreviewProvider` does not expose `getCurrentSeed()` or track `modifiers`/ALT state.
- **[P0-2] Wrong Cluster Merge Key & Inner-Border Z-Order (`GroundBorderUpdater.cpp`)**:
  - `appendCluster()` (`GroundBorderUpdater.cpp:204-212`) compares `cluster.block == block` (address of `BorderRule::block` in `borderRules_`), so two rules referencing the **same** border template ID (e.g., `ice` using `id="6"` to both `sea` and `walkable sea` in `data/1098/brushes/brushes.xml`) fail to merge their neighbor bitmasks into diagonal/combined edges. Redux merges by `autoborder` pointer (`ground_border_calculator.cpp:108-112`).
  - `resolveRuleTo()` (`GroundBorderUpdater.cpp:168, 189`) sets inner-border cluster `zOrder = centerBrush->getZOrder()` instead of `neighborBrush->getZOrder()` (`ground_border_calculator.cpp:110-112, 126, 236-247`), breaking deterministic sorting when one tile borders two neighbors of different z-order (e.g., grass bordering both sand and sea).
- **[P0-3] Optional Border Missing on Groundless Tiles & Stale Flag Never Cleared (`GroundBrush.cpp`, `GroundBorderUpdater.cpp`)**:
  - `GroundBrush::hasOuterZilchBorderRule()` (`GroundBrush.cpp:448-452`) only checks `rule.outer && rule.targetNone`, omitting `optionalBorder_.has_value()` (compare Redux `ground_brush.h:98-100`). A brush with `<optional>` and no `<border align="outer" to="none">` never materializes an empty adjacent tile (`GroundBrush.cpp:398`) or places its optional border there.
  - `GroundBorderUpdater.cpp` never calls `tile.setOptionalBorder(false)` when no neighbor supplies an optional border (compare Redux `ground_border_calculator.cpp:267`).
- **[P0-4] `GroundBrush::eraseFromTile()` Corrupts Non-Owned Ground Tiles (`GroundBrush.cpp:365-375`)**:
  - Right-click erasing with brush A on brush B's tile skips `removeGround()` but unconditionally executes `tile.setGroundBrushId(InvalidBrushId)`, removes any matching border items, and clears `tile.setOptionalBorder(false)`. Redux (`ground_brush.cpp:50-55`) only clears `tile->ground` when `getGroundBrush() == this`.
- **[P0-5] Multi-Tile ALT-Replace Mis-Locks (`GroundBrush.cpp:20-59`, `BrushVariationOps.cpp:26-59`, `BrushStroke.cpp:255-260`)**:
  - On single click (`ctx.isDragging == false`), `!ctx.isDragging` (`GroundBrush.cpp:35`) re-initializes `altReplace` on **every** tile in a multi-tile footprint, replacing all terrains instead of only the cursor tile's terrain.
  - On drag, `intent.positions` order (not cursor center) picks `replaceBrush`.
  - When the starting tile is raw unbrushed ground, `GroundBrush.cpp:42-45` resets `*ctx.altReplace = {}` and skips, letting the **next** tile lock `replaceBrush` instead of locking empty-only/no-op like Redux (`drawing_controller.cpp:150-155`, `draw_operations.cpp:144-147`).
  - `BrushController::paintRecordedPositions()` (`BrushStroke.cpp:255-260`) inserts skipped ALT tiles into `paintedPositions_` unconditionally.
- **[P1-1] Missing Flood Fill (`Ctrl+D` Bucket Fill)**: Redux provides bounded 4-connected `BrushUtility::FloodFill()` (`brush_utility.cpp:18-131`, `BLOCK_SIZE = 128`, max 2048 tiles) via `Ctrl+D` (`drawing_controller.cpp:163-164`). ImGui has zero flood-fill implementation.
- **[P1-2] Strict `&&` Diagonal Fallback (`GroundBorderUpdater.cpp:254-258`)**: Requires both `h1` and `h2` defined. Redux (`ground_border_calculator.cpp:333-337`) emits each defined straight edge independently (important for partial borders like mountain walls defining only `e`/`s`).
- **[P1-3] First-Brush Early Return in Border Detection (`GroundBorderUpdater.cpp:91-99, 374-378`)**: `for (auto *b : getBrushesForItem(id)) { if (gb) return gb->isBorderItem(id); }` exits on the first `GroundBrush` even if a later `GroundBrush` owns `id` as a border, leaving stale borders stuck on tiles or skipping specific cases.
- **[P1-4] Specific Case Gaps (`GroundBorderUpdater.cpp:345-354, 396`, `BrushXmlReaderHelpers.h:167-169`)**:
  - Line `396` (`if (!sc || sc->getItemsToMatch().empty()) continue;`) silently skips `<specific>` rules whose only condition is `<match_group>`.
  - `specificCases` vector is not deduplicated (Redux `ground_border_calculator.cpp:285-287`).
  - `<match_item>` after `<match_group>` does not clear `matchGroup_` (Redux `ground_brush_loader.cpp:290`).
  - Note: both repos count raw matches rather than distinct condition clauses (`GroundBorderUpdater.cpp:405-408`, `ground_border_calculator.cpp:361-365`).
- **[P1-5] Duplicate `<brush>` XML Overwrite & Missing Reserved-Name Guard (`BrushXmlReaderTypes.cpp:37-93`, `BrushXmlReader.cpp:94-97`)**: Always constructs a new `GroundBrush` instead of merging onto existing (`brush.cpp:127-169`), breaking XML extension overrides and `<clear_borders/>` patches; does not reject `"all"` / `"none"`.
- **[P1-6] Eyedropper `selectGroundBrush()` Divergence (`BrushResolutionOps.cpp:111-129`)**: Picks the first `GroundBrush` in `getBrushesForItem()` without checking `hasDrawableGroundItem(groundId)` or `border_base_ground_id` fallback (unlike `GroundBrush::resolveGroundBrush()` at `GroundBrush.cpp:85-115`).
- **[P2-1] `randomize` Attribute Ignored**: Not parsed in `BrushXmlReaderTypes.cpp`; `SelectionActions::randomizeSelection()` (`SelectionActions.cpp:318-326`) uses `drawable_count > 1` (0 XML occurrences today, breaks custom `randomize="false"`).
- **[P2-2] Dead `super` Attribute**: Parsed in both repos (`BrushXmlReaderHelpers.h:134`, `ground_brush_loader.cpp:197-199`), used 77 times in ImGui `data/` (99 in Redux `data/`), never read.
- **[P2-3] Border Flags Not Written to `ItemDefinitionStore`**: `MaterialsXmlReader.cpp:90-108` never sets `AlwaysOnBottom`, `IsBorder`, `IsOptionalBorder`, `border_group`, or `border_alignment` (compare Redux `auto_border.cpp:80-87`).
- **[P2-4] Missing XML Warnings**: Unknown `<border id>`, unknown `match_border`/`replace_border` template ID, and duplicate `<optional>` tags fail silently (`BrushXmlReaderTypes.cpp:56-81`, `BrushXmlReaderHelpers.h:154-183`).
- **[P2-5] Per-Tile Heap Allocations & Function-Local Static**: `GroundBorderUpdater.cpp:356` uses `static const BorderLookupService borderLookupService;`; `selectWeightedItem()`, `getRandomItem()`, `BorderLookupService::unpack()`, and `updateBorderItems()` allocate temporary `std::vector`s per tile.
- **[P2-6] All-Zero Chance Fallback**: If all `<item>` entries have `chance="0"`, ImGui returns `0` (no placement, `GroundBrush.cpp:472-474`); Redux falls back to `border_items.front().id` (`ground_brush.cpp:82-84`).
- **[P2-7] Stale Documentation**: `docs/ground-brush-architecture.md` has wrong line numbers, nonexistent `ScopedSeed`, self-contradicting §4.1/§4.2 vs §4.7, and false parity claims.
- **[Intentional Divergence — ImGui Better] Unbrushed Ground Neighbors (`blocksBorder`)**: `GroundBorderUpdater.cpp:271-272` treats RAW ground tiles with no `GroundBrush` as blocking borders instead of zilch (`ground_border_calculator.cpp:17-23`). Preserve unless a test/user reports a regression on legacy maps.

### 7. Related data/ & XML Findings

- **1098 Byte-Identity**: `data/1098/borders/borders.xml` (161 borders, 1728 `<borderitem item="..." />`, 13 `group=` borders, 4 `type="optional"` borders: IDs `29, 41, 52, 130`, 0 duplicate edges, 0 `chance=` attrs) and `data/1098/brushes/brushes.xml` (121 `type="ground"` brushes, 0 `type="border"`, 0 missing `to=`/`friend=` refs, 0 `no-id/no-ge` borders, 0 `id="0"` borders, 0 all-zero-chance brushes, 0 reserved `"all"`/`"none"` names) are **SHA-identical** between both repos.
- **Attribute Usage Across `data/`** (ImGui `data/` = 52 `borders.xml`, Redux `data/` = 74 `borders.xml` — ImGui lacks versions `1010–1077` and `1525-CrystalServer`):
  - `to="none"`: 1860 (ImGui) / 2596 (Redux); `1098`: 68.
  - `delete_borders`: 276 / 408; `1098`: 12.
  - `match_group`: 184 / 272; `1098`: 8 (e.g. `brushes.xml:1232-1259`, `frozen mud` combining `group="1"` with `border id="47"`).
  - `super="true"`: 77 / 99; `1098`: 2 (`sandstone`, `brushes.xml:1843, 1857`) — dead field in both engines.
  - `solo_optional="true"`: 44 / 65; `1098`: 2 (`snowy mountain` `:1442`, `icy mountain` `:1449`) — **data anomaly**: both have `solo_optional="true"` with **no `<optional>` child**, only `<border id="52" />` / `<border id="53" />`! Conversely, `mountain` (`:1434`), `wooden ladder trapdoor` (`:1767`), `wooden ladder hole` (`:1777`), and `wooden trapdoor` (`:1787`) have `<optional id="29|41" />` without `solo_optional`.
  - `<enemy>`: 26 / 37; `1098`: 1 (`<enemy name="all" />` `:1874`).
  - `ground_equivalent=`: 23 / 34; `1098`: 3 (`sand` `ge=231`, `sandstone` `ge=777` x2).
  - `keep_border="true"`: 16 / 16 (all in `brushes.xml` e.g. `:171-234`).
  - `randomize=`: **0** occurrences in Redux `data/`.
  - `borderitem chance=`: **0** occurrences across all `data/*/borders/borders.xml`.
  - `type="optional"` in `borders.xml`: 92 occurrences across ImGui `data/`.
- **Duplicate Brush Entries**:
  - `data/1098/brushes/brushes.xml`: 5 ground forward-declaration stubs (`icy mountain`, `snowy mountain`, `sand (thick border)`, `ice`, `icy earth`) precede their full definition (plus duplicate identical `mossy stone` doodad). Harmless under overwrite today, but fragile if an extension file appends rules.
  - `data/1320/brushes/brushes.xml`: same 5 stubs + `mossy wall mountain` x2.
- **No `borderitem id=` in 1098**: All 36 inline `<borderitem>` entries in `1098/brushes/brushes.xml` and all 1728 entries in `1098/borders/borders.xml` use `item=`, confirming `parseItemId()` alias handling works as required.
- **`cave` Ground Brush (`1098/brushes/brushes.xml:577-582`)**: Contains 5 weighted items (`351` chance 6, `352–355` chance 1), explaining why `AutoborderSmoke.cpp:229-230` masks the unseeded preview bug.
- **`ice` Ground Brush (`1098/brushes/brushes.xml`)**: Contains `<border align="inner" to="sea" id="6" />` and `<border align="inner" to="walkable sea" id="6" />` — directly triggers P0-2 (unmerged border clusters for identical template ID `6`).

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**: Fix all 5 P0 bugs and 6 P1 gaps (including `Ctrl+D` flood fill), eliminate `AutoborderEngine::plan()` RNG mutation of `BrushRegistry`, resolve `data/` edge cases cleanly, keep files ≤ 500 lines (`python tools/check_arch.py`), and add deterministic CTest coverage for every fix.
- **Non-Goals**: Do not port Redux globals (`g_gui`, `g_brushes`, `g_settings`), raw owning pointers, or Redux's off-by-one `random(1, total_chance)` bug. Do not change `BorderLookupTable.inc` (already matches Redux). Do not alter `blocksBorder` behavior for unbrushed ground tiles. Do not implement `drawGroundHoleToFloorBelow` here (separate feature).

### 2. Cross-Plan Dependencies

- **`optional-border-brush` audit**: Shares `Tile::hasOptionalBorder()`, `GroundBrush::hasOuterZilchBorderRule()`, and `tile.setOptionalBorder(false)` cleanup (P0-3). Coordinate before changing `OptionalBorderBrush::draw/undraw`.
- **`eraser-brush` audit**: Shares `GroundBrush::eraseFromTile()` (P0-4) and `isBorderItem()` / `getBrushesForItem()` border predicate (P1-3).
- **`wall-brush` / `carpet-brush` / `table-brush` audits**: Share `AutoborderEngine::plan()` local-RNG change (P0-1) and `AutoborderBrushPreviewProvider` DI fix (`brushRegistry`, `clientData`, `ownerBrushId`, `modifiers`, `altReplace`) — `BrushPreviewFactory::createProvider()` is the single entry point for all four autoborder preview types.
- **`item-definitions` / `data-sync` audits**: Own `MaterialsXmlReader` border flag propagation into `ItemDefinitionStore` (P2-3) and missing `data/1010–1077` versions.
- **`docs/`**: Update `docs/ground-brush-architecture.md` after P0/P1 land (P2-7).

### 3. Architecture & Layer Compliance

- Follow `AGENTS.md` hard rules (enforced by `python tools/check_arch.py`):
  - **File size ≤ 500 lines**: `GroundBrush.cpp` is **484 lines**, `GroundBorderUpdater.cpp` is **474 lines**, `BrushController.h` is **485 lines**. Extract new helpers into focused files rather than pushing any file past 500 lines:
    - New: `ImguiMapEditor/Brushes/Types/GroundSpecificCases.cpp` (moves specific-case evaluation out of `GroundBorderUpdater.cpp`).
    - New: `ImguiMapEditor/Services/Map/GroundFloodFill.h` & `.cpp` (pure 4-connected flood-fill planner, ImGui-free).
    - Add both `.cpp` files explicitly to the matching `*_SOURCES` list in `ImguiMapEditor/CMakeLists.txt`.
  - **Layer boundaries**: `Services/Autoborder/*`, `Services/Preview/*`, and `Services/Map/*` must NOT include `UI/`, `Presentation/`, or `Rendering/`. `IO/BrushXmlReader*` must NOT depend on `Services/`.
  - **Plan-then-apply & History**: Flood fill must execute through `AutoborderEngine::plan()` + `applyPlannedIntentWithHistory()` so preview, history, and dirty-tile notifications stay unified.

### 4. Ordered Implementation Steps

1. **Fix P0-1 — Local Deterministic RNG & Complete `AutoborderBrushPreviewProvider` Context**
   - `ImguiMapEditor/Brushes/Core/IBrush.h`: add `mutable std::mt19937 *rng = nullptr;` to `DrawContext` (`:114-130`).
   - `ImguiMapEditor/Brushes/Types/GroundBrush.cpp` (`selectWeightedItem`, `:454-478`) & `GroundBorderUpdater.cpp` (`addEdgeItems`, `:225`): accept `DrawContext` (or `std::mt19937 &rng`), preferring `*ctx.rng` over `registry_.getRng()`.
   - `ImguiMapEditor/Services/Autoborder/AutoborderEngine.cpp` (`plan`, `:320-354`): construct a local `std::mt19937 localRng(deterministicSeed(intent));`, set `localIntent.context.rng = &localRng;`, stop mutating `intent.context.brushRegistry->getRng()`.
   - `ImguiMapEditor/Services/Preview/BrushPreviewFactory.h/.cpp` & `AutoborderBrushPreviewProvider.h/.cpp` (and callers in `BrushController.cpp:151-152`, `Tests/AutoborderSmokeHelpers.h:244-245`): inject optional `Brushes::BrushRegistry *registry` and `Services::ClientDataService *clientData`; populate `intent.context.brushRegistry`, `intent.context.clientData`, `intent.context.ownerBrushId = registry_ ? registry_->getBrushId(brush_) : InvalidBrushId`, plus active `modifiers` (`Alt`) and cursor-locked `AltGroundReplaceState` (add `setModifiers(uint32_t)` or pass via `updateModifiers(uint32_t)` and trigger `needsRegen_ = true` on change). Also propagate the same context in the `useDirectDraw` branch (`AutoborderBrushPreviewProvider.cpp:139-163`) and honor `canDraw()`.
   - Remove the `static const Services::Brushes::BorderLookupService` local in `GroundBorderUpdater.cpp:356` (stack-construct or inject member; it is empty/trivially constructible).

2. **Fix P0-2 — Cluster Merge Key by Template ID & Neighbor Z-Order**
   - `ImguiMapEditor/Brushes/Data/BorderBlock.h`: add `uint32_t templateId_ = 0;` with `setTemplateId(uint32_t)` / `getTemplateId() const`. Set it in `BrushRegistry::registerBorderTemplate()` (`BrushRegistryBorders.cpp:19-26`) and preserve it when copying templates in `BrushXmlReaderTypes.cpp:58-68`.
   - `ImguiMapEditor/Brushes/Types/GroundBorderUpdater.cpp`:
     - In `resolveRuleTo()` (`:131-194`): for non-zilch inner borders (`:168, 189`), return `.zOrder = neighborBrush->getZOrder()` (keep `-1000` for inner zilch `:155`, `neighborBrush->getZOrder()` for outer `:140, 177`).
     - In `appendCluster()` (`:196-220`): match existing cluster by `(cluster.block->getTemplateId() != 0 && cluster.block->getTemplateId() == block->getTemplateId()) || cluster.block == block` (matching `ownerBrush` no longer required when merging the same shared template ID), merge `it->alignment |= alignment`, and update `it->zOrder = std::max(it->zOrder, zOrder)` (except zilch `-1000` stays `-1000`).

3. **Fix P0-3 — Optional Border on Groundless Tiles & Flag Cleanup**
   - `ImguiMapEditor/Brushes/Types/GroundBrush.cpp`: change `hasOuterZilchBorderRule()` (`:448-452`) to return `optionalBorder_.has_value() || std::ranges::any_of(...)`.
   - `ImguiMapEditor/Brushes/Types/GroundBorderUpdater.cpp`: in the neighbor loop (`:306-327`), handle `!borderBrush && other && other->optionalBorder_` when `tile.hasOptionalBorder()` (append optional cluster at `std::numeric_limits<int>::max()`); if `!borderBrush` and no optional border cluster was added to `tile`, call `tile.setOptionalBorder(false)`.
   - Verify no regression against `OptionalBorderBrush` tests.

4. **Fix P0-4 — Safe `GroundBrush::eraseFromTile()`**
   - `ImguiMapEditor/Brushes/Types/GroundBrush.cpp` (`:365-375`): capture `const bool ownsGround = ground && (tile.getGroundBrushId() == registry_.getBrushId(this) || ownsItem(ground));` (note: pass `ctx.ownerBrushId` or look up `registry_.getBrushId(this)`). Only call `tile.removeGround()`, `tile.setGroundBrushId(InvalidBrushId)`, and `tile.setOptionalBorder(false)` when `ownsGround` is true. Remove only border items owned by `this` (or let `rebuildTile` re-evaluate neighbors).

5. **Fix P0-5 — Deterministic Cursor-Locked ALT-Replace**
   - `ImguiMapEditor/Brushes/Core/IBrush.h`: add `Domain::Position anchorPos{}; bool hasAnchorPos = false;` (or pass `replaceBrush` / `emptyOnly` explicitly resolved at cursor) on `AltGroundReplaceState` / `DrawContext`.
   - `ImguiMapEditor/Brushes/BrushVariationOps.cpp` (`applyBrush`, `:26-63`): reset `altReplaceState_ = {};` before `paintExpandedCenter` (just like `beginStroke()`).
   - `ImguiMapEditor/Brushes/BrushStroke.cpp` & `BrushStrokeModes.cpp`: on ALT click or drag start, resolve `const auto *cursorTile = map_->getTile(pos);` and lock `altReplaceState_ = { .active = true, .emptyOnly = !(cursorTile && GroundBrush::resolveGroundBrush(*registry_, *cursorTile)), .replaceBrush = cursorTile ? GroundBrush::resolveGroundBrush(*registry_, *cursorTile) : nullptr };` **before** planning `intent.positions`. Thus raw ground or empty cursor tile both lock cleanly to `emptyOnly = true` (skipping brushed ground tiles), matching Redux `drawing_controller.cpp:150-155`.
   - `ImguiMapEditor/Brushes/Types/GroundBrush.cpp` (`shouldSkipAltGroundPlacement`, `:20-59`): rely on the pre-locked `altReplace` state when `altReplace->active` is true; keep fallback initialization for direct `GroundBrush::draw()` unit-test callers.
   - `ImguiMapEditor/Brushes/BrushStroke.cpp` (`paintRecordedPositions`, `:255-260`): only insert positions into `paintedPositions_` if `plannedResult == PlannedMutationResult::Applied` (or track skipped ALT tiles separately so dragging onto another tile works cleanly).

6. **Fix P1-2, P1-3, P1-4 — Split `GroundSpecificCases.cpp`, Diagonal Fallback, Border Predicate**
   - Extract `evaluateSpecificCases(...)` from `GroundBorderUpdater.cpp:340-471` into `ImguiMapEditor/Brushes/Types/GroundSpecificCases.cpp` and add to `CMakeLists.txt`.
   - **P1-2** (`GroundBorderUpdater.cpp:253-259`): change `if (edge == diag && block.hasItemsFor(h1) && block.hasItemsFor(h2))` to emit `h1` if `block.hasItemsFor(h1)` and `h2` if `block.hasItemsFor(h2)` independently.
   - **P1-3** (`GroundBorderUpdater.cpp:91-99, 374-378`): write a shared helper `isBorderItemOnAnyBrush(registry_, itemId)` that loops **all** brushes in `getBrushesForItem(itemId)` and returns `true` if *any* `GroundBrush` returns `gb->isBorderItem(itemId)` (instead of returning on the first `GroundBrush`).
   - **P1-4** (`GroundSpecificCases.cpp`):
     - Change line `396` guard from `sc->getItemsToMatch().empty()` to `sc->getRequiredMatchCount() == 0`.
     - Deduplicate `SpecificCaseWorkItem` by `const SpecificCaseBlock *` pointer before running (preserving order).
     - Keep ImGui's superior `tile->ground` support and `match_group` isolation (do NOT push `group` into `itemsToMatch_`).
     - In `BrushXmlReaderHelpers.h:167-169`, clear `matchGroup_` when `<match_item>` is parsed (matching Redux `ground_brush_loader.cpp:290`).

7. **Fix P1-5 & P1-6 — XML Merge / Validation & Eyedropper Parity**
   - `ImguiMapEditor/IO/BrushXmlReader.cpp:94-97`: reject reserved names `"all"` and `"none"` with a warning.
   - `ImguiMapEditor/IO/BrushXmlReaderTypes.cpp:33-94`: if `deps_.brushRegistry->getBrush(name)` already exists and is a `GroundBrush`, merge items/borders/optional/friends/clears into it (preserving existing `lookId_` / `zOrder_` when omitted on the new node) instead of overwriting; warn on unknown `<border id>`, unknown `match_border`/`replace_border` template ID, and duplicate `<optional>`.
   - `ImguiMapEditor/Brushes/BrushResolutionOps.cpp:111-129`: replace the raw loop in `selectGroundBrush()` with `GroundBrush::resolveGroundBrush(*registry_, tile)` (making eyedropper match `hasDrawableGroundItem` + `border_base_ground_id`).

8. **Fix P1-1 — Add Bounded Flood Fill (`Ctrl+D`)**
   - Create `ImguiMapEditor/Services/Map/GroundFloodFill.h/.cpp` (add to `CMakeLists.txt`):
     ```cpp
     [[nodiscard]] std::vector<Domain::Position> collectGroundFloodFill(
         const Domain::ChunkedMap &map,
         const Brushes::BrushRegistry &registry,
         const Domain::Position &start,
         const Brushes::GroundBrush &newBrush,
         int32_t maxRadius = 64,
         size_t maxTiles = 2048);
     ```
     Uses iterative 4-connected BFS (avoiding Redux's recursion stack overflow), checks map bounds, stops on unbrushed ground or mismatched `GroundBrush`, returns empty if start tile already uses `newBrush`.
   - Wire into `BrushController` (e.g. `applyFloodFill(pos)`) calling `paintRecordedPositions()` via `autoborderEngine_` inside a single undo operation, and bind `Ctrl+D` in `Controllers/MapInputController.cpp` (only when `currentBrush_->getType() == BrushType::Ground`).

9. **P2 Cleanup (Separate Low-Risk Follow-Up)**
   - Parse `randomize` attribute on `GroundBrush` (`BrushXmlReaderTypes.cpp`) and respect it in `SelectionActions::randomizeSelection()` (`SelectionActions.cpp:318-326`).
   - Reuse stack/member scratch vectors inside `GroundBorderUpdater.cpp` / `WeightedSelection` to eliminate per-tile heap allocations.
   - Update `docs/ground-brush-architecture.md` (remove `ScopedSeed`, update split file map and line references, document new flood-fill & preview parity contract).
   - Coordinate `MaterialsXmlReader.cpp:90-108` border flag propagation with the `item-definitions` plan.

### 5. Data / XML Updates

- **No mandatory edits to `data/1098/`**: `1098/borders/borders.xml` and `1098/brushes/brushes.xml` are SHA-identical to Redux.
- **Documented data anomalies (leave unchanged unless upstream RME data changes)**:
  - `snowy mountain` (`data/1098/brushes/brushes.xml:1442`) and `icy mountain` (`:1449`) carry `solo_optional="true"` without `<optional>` children.
  - `sandstone` (`:1843, 1857`) carries unused `super="true"`.
  - Forward-declaration stubs (`ice`, `icy earth`, `icy mountain`, `snowy mountain`, `sand (thick border)`, plus `mossy wall mountain` in `1320`) become clean merges once Step 7 lands.
- **Out of scope here**: syncing `data/1010–1077` and `1525-CrystalServer` belongs to the `data-sync` audit.

### 6. Verification & Test Plan

- Architecture guard:
  - `python tools/check_arch.py` (must pass: 0 files > 500 lines, new `.cpp` files registered in `CMakeLists.txt`, no layer violations).
  - `python tools/generate_lookup_tables.py --check`.
- Build & headless CTest:
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 AutoborderSmoke -Test`
  - `ctest --test-dir build-ninja -LE gl --output-on-failure`
- Concrete `require(...)` cases to add:
  1. **`AutoborderSmoke.cpp` (P0-1 preview/commit parity on weighted ground)**: Create a brush with 5 equal-weight ground items (chance 1 each) and 2-variant border edge; run `AutoborderBrushPreviewProvider` with `registry` + `clientData` injected and assert **exact** item-ID match across 10 positions; verify `registry.getRng()` state is unchanged after `engine.plan()`.
  2. **`BrushSmokeGroundA.h` (P0-2 cluster merge & neighbor z-order)**:
     - Brush with two `<border align="inner" id="X">` rules to different targets (`to="a"`, `to="b"`): place `a` north and `b` west of center; assert a single `EdgeType::DNW` border item is emitted (not separate `N` + `W`). Real-data check: `ice` adjacent to `sea` (N) and `walkable sea` (W) merges `id="6"` into `dnw`.
     - Center grass (`z=3000`) bordering sand (`z=5100`, N) and sea (`z=5000`, E): assert sand's cluster sorts above sea's cluster regardless of rule declaration order.
  3. **`BrushSmokeGroundA.h` (P0-3 optional border on groundless tile)**: Brush with `<optional id="...">` and **no** `<border align="outer" to="none">`; paint north tile, mark center tile `setOptionalBorder(true)`, assert center materializes and receives optional border; mark center with no optional-capable neighbor and assert `hasOptionalBorder() == false` after rebuild.
  4. **`BrushSmokeGroundB.h` (P0-4 safe erase)**: Paint brush B on `(8,8,7)` with `optionalBorder = true`; call `brushA->eraseFromTile(*tile)`; assert `tile->hasGround()`, `tile->getGroundBrushId() == registry.getBrushId(brushB)`, and `tile->hasOptionalBorder() == true`.
  5. **`AutoborderSmoke.cpp` (P0-5 ALT-replace)**:
     - 3x3 ALT single-click centered on grass over mixed grass/dirt tiles replaces **only** grass tiles (dirt untouched).
     - ALT-drag starting on empty or raw ground tile skips brushed grass tiles (does not lock onto next dragged grass tile).
     - ALT preview matches committed ALT draw.
  6. **`BrushSmokeGroundB.h` (P1-1 flood fill)**: Paint enclosed 5x5 dirt pocket surrounded by grass; run `collectGroundFloodFill` with sand and commit via `BrushController`; assert all 25 interior tiles became sand, exterior grass untouched, and `history.undo()` restores all 25 tiles + borders; test `maxTiles` cap.
  7. **`BrushSmokeGroundA.h` (P1-2 single-side diagonal fallback)**: Border block defining only `EdgeType::E` (no `EdgeType::N`); place neighbor at N+E (`DNE`); assert `E` item is placed.
  8. **`BrushSmokeGroundB.h` (P1-3 multi-brush border removal)**: Item ID registered as drawable ground on brush A and border item on brush B; assert `updateBorderItems()` removes it when no longer valid.
  9. **`BrushSmokeGroundB.h` (P1-4 `match_group`-only specific & dedup)**: `<specific>` with only `<match_group group="1" edge="n" />` triggers action; duplicate `BorderBlock` cluster executes specific case once.
  10. **`BrushSmokeGroundA.h` (P1-5 XML merge & reserved names)**: Loading two `<brush name="merge-test" type="ground">` nodes merges items and border rules; `"all"` and `"none"` are rejected.
  11. **`BrushSmokeGroundB.h` (P1-6 eyedropper)**: Tile holding a ground-equivalent border item (e.g. `364` → `101`) resolves via `selectGroundBrush()` to the base `GroundBrush`.

### 7. Definition of Done

- [ ] All 5 P0 fixes and 6 P1 fixes implemented with `GroundBrush.cpp`, `GroundBorderUpdater.cpp`, `GroundSpecificCases.cpp`, `BrushController.h`, and `GroundFloodFill.cpp` each ≤ 500 lines.
- [ ] `GroundSpecificCases.cpp` and `GroundFloodFill.cpp` listed explicitly in `ImguiMapEditor/CMakeLists.txt`.
- [ ] `AutoborderEngine::plan()` is strictly pure (does not mutate `BrushRegistry::rng_`).
- [ ] `AutoborderBrushPreviewProvider` passes `brushRegistry`, `clientData`, `ownerBrushId`, `modifiers`, and `altReplace` — preview matches commit on multi-variant weighted brushes and ALT-replace.
- [ ] All 11 new `require(...)` verification cases added and passing.
- [ ] `python tools/check_arch.py` and `python tools/generate_lookup_tables.py --check` exit 0.
- [ ] `.\tools\build.ps1 BrushSmoke -Test`, `.\tools\build.ps1 AutoborderSmoke -Test`, and `ctest --test-dir build-ninja -LE gl --output-on-failure` pass.
- [ ] `docs/ground-brush-architecture.md` updated to remove stale references (`ScopedSeed`, obsolete line numbers) and reflect the implemented state.
