# Replace Tool, Brush Auto-Matching & Find Similar Items — RME Parity Report

## Reference
- RME Redux files consulted:
  - `source/editor/replace_tool/{rule_manager,rule_model,replacement_engine,map_item_collector,brush_auto_matcher,visual_similarity_service}.{h,cpp}`
  - `source/ui/replace_tool/{replace_tool_window,library_panel,item_grid_panel,rule_builder_panel,rule_chance_dialog,rule_list_control}.{h,cpp}`
  - `source/rendering/nvg/{rule_builder_renderer,grid_cell_renderer}.{h,cpp}`
  - `data/menubar.xml` (`REPLACE_ITEMS`, `REPLACE_ON_SELECTION_ITEMS`), `source/ui/map_popup_menu.cpp` (`Replace tiles...`)
- Target modules in TME:
  - Pure domain: `ImguiMapEditor/Domain/Replace/ReplaceTypes.h`, `ImguiMapEditor/Domain/ItemType.h` (`ItemFlag::Corpse`)
  - Persistence & Sprite IO: `ImguiMapEditor/IO/ReplaceRulesTomlCodec.{h,cpp}`, `ImguiMapEditor/IO/VisualIndexCacheCodec.{h,cpp}`, `ImguiMapEditor/IO/ISpriteSource.h`, `ImguiMapEditor/IO/SprReader.{h,cpp}`, `ImguiMapEditor/IO/Protobuf/ProtobufSpriteStore.{h,cpp}`
  - Pure-CPU rasterizer & OKLab core: `ImguiMapEditor/Utils/ItemSpriteRasterizer.{h,cpp}`, `ImguiMapEditor/Services/Visual/SpriteVisualSignature.{h,cpp}`
  - Brush lookup: `ImguiMapEditor/Brushes/Types/CarpetBrush.{h,cpp}` (`findEdgeForItem`), `ImguiMapEditor/Brushes/Types/WallBrush.{h,cpp}`
  - Headless services: `ImguiMapEditor/Services/Replace/{RuleModel,ReplaceRulesStore,MapItemCollector,ReplacePlanService,ReplaceApplyService,BrushAutoMatcher,SemanticFlagTable,SmartMetaTable,VisualShapeDescriptors,VisualStage2Reranker,VisualFeatureExtractor,VisualSimilarityService}.{h,cpp}`, `ImguiMapEditor/Services/StoragePaths.{h,cpp}`, `ImguiMapEditor/Services/AppSettings.{h,cpp}`
  - Controller & Overlay: `ImguiMapEditor/Controllers/ReplaceController.{h,cpp}`, `ImguiMapEditor/Presentation/Overlays/ReplacePreviewOverlay.{h,cpp}`, `ImguiMapEditor/Presentation/Overlays/OverlayManager.{h,cpp}`
  - UI & Wiring: `ImguiMapEditor/UI/Dialogs/Replace/*`, `ImguiMapEditor/UI/Dialogs/UnsavedChangesModal.{h,cpp}`, `ImguiMapEditor/Application/ReplaceMediator.{h,cpp}`, `ImguiMapEditor/Application/ReplaceModalCoordinator.{h,cpp}`, `ImguiMapEditor/Presentation/MenuBar.{h,cpp}`, `ImguiMapEditor/UI/Map/MapContextMenu.{h,cpp}`

## Behavioral Contract
- Primary flow:
  1. Open via `Edit -> Replace Items...` (`Ctrl+Shift+F`), `Selection -> Replace Items on Selection`, or Map Context Menu `Replace tiles...` (directly below `Delete` when selection is non-empty).
  2. Non-modal 4-column window (`3 : 4 : 3 : 2`): **Item Library** (`Items`, `Brushes` + `Related Items` + Auto-Match, `Viewport`, `Selection`), **Rule Builder** (`1:1`, `N:1`, `1:N`, `N:M`; `Replace` / `Add` / `Remove`; chances `0..100%`; drag-and-drop & cell moves; 64-deep rule Undo/Redo), **Smart Suggestions** (unified OKLab Hybrid Auto 2-Pass results grid with `Sort:` selector and optional `OklabTuningDialog`), and **Saved Rules** (dedicated `<user_config_dir>/replace_rules.toml`).
  3. Plan-then-apply execution: time-sliced fork-join `ReplacePlanService` (`28 ms` first frame / `12 ms` continuation) produces a pure `ReplacePlan` with deterministic `uint64_t seed` and `map_revision` / `map_mutation_epoch` guards -> confirms match breakdown (`"Up to N item(s) can be replaced"`) -> atomic `ReplaceApplyService::apply(...)` inside one `HistoryManager` undo entry with `SelectionService` reconciliation.
- Modifiers & shortcuts:
  - Global: `Ctrl+Shift+F` opens/raises Advanced Replace Tool (`Domain::Actions::REPLACE_ITEMS`).
  - Inside `ReplaceDialog` (when focused and not editing text): `Ctrl+Z` (rule undo), `Ctrl+Y` / `Ctrl+Shift+Z` (rule redo), `Ctrl+S` (save active rule set), `Ctrl+Shift+S` (save as new), `Ctrl+D` (duplicate selected rule), `Delete` (delete selected cell), `Esc` (request close with dirty-rules guard).
  - Item grids: `Ctrl+Click` toggles multi-select, `Shift+Click` extends range; drag-and-drop emits `TME_ITEM_DRAG` / `TME_RULE_CELL`.
- Stack ordering / mutation semantics:
  - Last rule for a given `from_id` wins (including shadowing by a `0%`-total rule); single-pass without chaining (`A->B` + `B->C` never chains in one pass).
  - 3-phase per-tile application: Phase 1 `Replace` (in-place preserving attributes & `entity_instance_id`, clearing `container_items` if new type is non-container, subtype normalization, Ground <-> Stack slot migration, stable re-sort by `Domain::getItemStackTier()`, skipping `target_id == 0`), Phase 2 `AddToTile` (`ItemFactory::create` + `tile->addItem`), Phase 3 `Remove` (by `entity_instance_id` across ground, stack, and surviving nested containers).
  - Recursive BFS container traversal for `Replace`/`Remove`; `Add` always places onto tile stack (1:1 Redux); `MapItemCollector` reads ground + top-level stack without recursing containers.
  - `SelectionService` reconciled per mutated tile by surviving `entity_instance_id` inside `BatchScope`.

## Edge Cases
- [x] Empty tile / missing ground / `target_id == 0` guard / `Ground <-> Stack` slot migration & `getItemStackTier()` re-sort
- [x] Map boundaries / negative coords / multi-floor `ViewportRegion` parallax (`Core::FloorIterator::calculateRangeWithToggle()` + `getFloorOffset()`)
- [x] Upper floors / parallax (`z < 7`) in both `MapItemCollector` / `ReplacePlanService` and P04 `ReplacePreviewOverlay`
- [x] Undo / redo (map `HistoryManager` + `SelectionService` snapshot reconciliation + optional P10 `post_borderize` in the same single Undo op; independent 64-deep `RuleModel` Undo/Redo)
- [x] Preview / commit parity (P04 non-destructive `ReplacePreviewOverlay` + splitmix64 position-hash RNG guarantees bit-identical rolls between viewport preview and full-map execute)
- [x] All 6 lifecycle boundaries: tab switch, tab close mid-scan/mid-confirm, last tab closed, client unload/reload (catalog/brush epoch invalidation + background `std::jthread` stop/join), map mutation epoch (`StalePlan`), and Editor-only render gate

## Intentional Divergences & Approved Enhancements
- **Safety & Bug Fixes over RME Redux (D1–D14):**
  - `CarpetBrush::findEdgeForItem` restores Carpet Auto-Matching (fixes Redux Q1).
  - `GroundBrush` Auto-Matching recognizes non-ground overlay borders via `BrushRegistry` / `BorderBrush` and avoids corrupting unmatched borders into base ground (fixes Q2).
  - `(catalog_epoch, brush_epoch)` validation in `VisualSimilarityService` prevents stale cross-client suggestions (fixes Q3).
  - `REPLACE_ON_SELECTION_ITEMS` honors `ReplaceScope::Selection` and re-invoking raises/focuses the window (fixes Q4).
  - Ground <-> Stack migration, `getItemStackTier()` re-sort, container cleanup, and `target_id == 0` guard (fixes Q5).
  - `SessionID`-based window state avoids detached zombie windows on tab close (fixes Q6).
  - Dice upper-bound pruning restricted to equal dimensions (fixes Q7); `result_cache_` always caches full top-300 and slices prefix for smaller queries (fixes Q8).
  - `ItemFlag::Corpse`, Protobuf `corpse`/`playerCorpse`, XML `corpseType`, `slotType |=`, and `dat.cloth_slot -> SlotPosition` mapping (D9).
  - Hamilton largest-remainder weight normalization (exact 100% sum, ID dedup), `WallBrush` vs `WallDecorationBrush` strict type isolation, redirect chain traversal, and door `(isOpen, isLocked)` tie-breaker (fixes Q9–Q10).
  - Unified `std::lround` even distribution (`33/34/33`) and guaranteed `sum <= 100` in `placeNewTargets` (fixes Q12).
  - Shared `validateRuleSetName` (`<= 64` chars) across Save As & Rename, `const IBrush*` brush-grid keying (fixes Q14–Q15), and `ISpriteSource::loadDecodedSpriteUncached()` preventing unbounded `SprReader::cache_` growth (D14).
- **Architecture & Approved Opt-In Enhancements:**
  - Dedicated TOML rule persistence at `<user_config_dir>/replace_rules.toml` (`IO/ReplaceRulesTomlCodec`, atomic writes) separate from UI geometry/prefs in `config.toml` (`[replace_tool]`).
  - **P01**: Inline live dry-run badges (`[N hits]`, `[DUP #row]`, `[!GND]`), similarity `%` chips, indexing progress bar, and post-execute toast via `Core::INotificationSink`.
  - **P02**: Inline segmented probability bar + live drag scrubbing (coalesced single Undo) + lightweight chance popover with locks and `[From Brush]` weight restoration.
  - **P04**: Non-destructive `ReplacePreviewOverlay` in `OverlayManager` with ghost sprites / far-zoom highlight fallback, Hold-Before A/B toggle, seed reroll, and bit-exact position-hash seed parity.
  - **P08**: Extracted shared CPU OKLab `Services/Visual/SpriteVisualSignature` (MagicWand-safe defaults + opt-in outline-stripped OKLab options) and unified Smart Suggestions directly onto **OKLab Hybrid V2 Auto 2-Pass Retrieve -> Instant Re-Rank (`< 0.05 ms`)** (removing the 3 legacy classic tabs and Match Mode dropdown): calibrated `MCC_32` + `Con32_1px` + box-coverage `T16_MCC` + 16B `VisualShapeDescriptors` (`SymMCC`, `interior_sym`, contrast-gated `dark_outline_ratio`/`seamless_edge_nsew`, `bbox_fill`, `elongation`/`orientation_bin`), 9-class `SmartMetaTable` (`market_category`/`market_name` + soft multiplicative `Visual * Affinity`, zero hard deletion; `0%` Class Affinity acts as Pure Visual), Primary Gate (`max(min_score, gate * best)`, cap `<= 96`) + Tail in strict Best Match order (`Color` default, `Best Match`, `Shape`, `Same Class First`, `Similar Name`), single `Sort:` dropdown + `ICON_FA_SLIDERS` toggle directly above the results grid, `OklabTuningDialog` (Stage 1 retrieval sliders, Stage 2 sort/gate, Badge % metric, and optional Hard Filter `Similar`/`Exact` via `matchesSuggestionFilter`), and 2-line hover tooltip breakdown (`Match | Shape | Color` + `Class (affinity)`).
  - **P09**: Background `std::jthread` indexer using lock-free `SprReader::createThreadLocalReader()`, content-hash-keyed binary cache (`TMEV` schema **v2** with `tight_mask_16x16` + `shape_desc`, `32x32` `packed_mask` deduplication, FNV-1a checksum, auto-rebuild on v1) in `<exe_dir>/data/visual_similarity_cache/` with `README.md`, and explicit `[Cancel]` button on multi-frame planning bar.
  - **P10**: Extended Auto-Matcher (`DoorBrush`, `DoodadBrush` singles with composite warning, standalone `BorderBrush` / `OptionalBorderBrush`, `strict_door_matching`, `N:1` mixed-role diagnostics, `AutoMatchReport`) and opt-in `post_borderize` (`SelectionActions::borderizeTiles` inside the same Undo op, capped at `25,000` tiles).

## Verification
- Architecture guard: `python -B tools/check_arch.py` (0 violations).
- Headless CTest targets in `ImguiMapEditor/Tests/`:
  - `ReplaceRulesTomlTests`
  - `ReplaceRuleModelTests`
  - `ReplaceEngineTests`
  - `BrushAutoMatcherTests`
  - `VisualSimilarityTests`
  - `ReplaceControllerTests`
  - Plus updated `ItemDatabaseResolverTest`, `CarpetSmoke`, `SpriteAlphaMaskCacheTests`, `UiSpriteFactoryTests`, `DataPacksXmlTests`, `SearchServiceTests`.
