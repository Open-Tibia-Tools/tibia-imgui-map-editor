---
status: active
doc_kind: parity-contract
layer: [Domain, IO, Services, Brushes, Controllers, Application, Presentation, UI]
owner: Replace / Services
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "REDUX-WX"
test_targets: [ReplaceRulesTomlTests, ReplaceRuleModelTests, ReplaceEngineTests, BrushAutoMatcherTests, VisualSimilarityTests, ReplaceControllerTests]
---

# Replace Tool, Brush Auto-Matching & Find Similar Items — RME Parity Contract

## Reference

- Oracle: RME Redux replace tool (`source/editor/replace_tool/*`, `source/ui/replace_tool/*`, `data/menubar.xml`, `source/ui/map_popup_menu.cpp`).
- Primary modules in TIME:
  - Pure domain: `ImguiMapEditor/Domain/Replace/ReplaceTypes.h`, `ImguiMapEditor/Domain/ItemType.h` (`ItemFlag::Corpse`)
  - Persistence & Sprite IO: `ImguiMapEditor/IO/ReplaceRulesTomlCodec.h`, `ImguiMapEditor/IO/VisualIndexCacheCodec.h`, `ImguiMapEditor/IO/ISpriteSource.h`, `ImguiMapEditor/IO/SprReader.h`, `ImguiMapEditor/IO/Protobuf/ProtobufSpriteStore.h`
  - Pure-CPU rasterizer & OKLab core: `ImguiMapEditor/Services/Visual/ItemSpriteRasterizer.h`, `ImguiMapEditor/Services/Visual/SpriteVisualSignature.h`
  - Brush lookup: `ImguiMapEditor/Brushes/Types/CarpetBrush.h` (`findEdgeForItem`), `ImguiMapEditor/Brushes/Types/WallBrush.h`
  - Headless services: `ImguiMapEditor/Services/Replace/ReplaceApplyService.cpp`, `ImguiMapEditor/Services/Replace/ReplacePlanService.h`, `ImguiMapEditor/Services/Replace/ReplacePreviewTileMap.h`, `ImguiMapEditor/Services/Replace/BrushAutoMatcher.h`, `ImguiMapEditor/Services/Replace/VisualSimilarityService.h`, `ImguiMapEditor/Services/StoragePaths.h`, `ImguiMapEditor/Services/AppSettings.h`
  - Controller & Wiring: `ImguiMapEditor/Controllers/ReplaceController.h`, `ImguiMapEditor/Application/ReplaceMediator.h`, `ImguiMapEditor/Application/ReplaceModalCoordinator.h`, `ImguiMapEditor/Presentation/MenuBar.h`, `ImguiMapEditor/UI/Map/MapContextMenu.h`, `ImguiMapEditor/UI/Dialogs/Replace/`, `ImguiMapEditor/UI/Dialogs/FeedbackModalHost.h`

---

## Behavioral Contract

- **Primary flow**:
  1. Open via `Edit -> Replace Items...` (`Ctrl+Shift+F`), `Selection -> Replace Items on Selection`, or Map Context Menu `Replace tiles...` (directly below `Delete` when selection is non-empty).
  2. Non-modal 4-column window (`3 : 4 : 3 : 2`): **Item Library** (`Items`, `Brushes` + `Related Items` + Auto-Match, `Viewport`, `Selection`), **Rule Builder** (`1:1`, `N:1`, `1:N`, `N:M`; `Replace` / `Add` / `Remove`; chances `0..100%`; drag-and-drop; 64-deep rule Undo/Redo), **Smart Suggestions** (unified OKLab Hybrid Auto 2-Pass results grid with `Sort:` selector and optional `OklabTuningDialog`), and **Saved Rules** (`<user_config_dir>/replace_rules.toml`).
  3. Plan-then-apply execution: time-sliced fork-join `ReplacePlanService` (`28 ms` first frame / `12 ms` continuation) produces a pure `ReplacePlan` with deterministic `uint64_t seed` and `map_revision` / `map_mutation_epoch` guards -> confirm match breakdown -> atomic `ReplaceApplyService::apply(...)` inside one `HistoryManager` undo entry with `SelectionService` reconciliation.
- **Shortcuts**:
  - Global: `Ctrl+Shift+F` (`Domain::Actions::REPLACE_ITEMS`).
  - Inside focused `ReplaceDialog` (outside text edit): `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z` (rule Undo/Redo), `Ctrl+S` / `Ctrl+Shift+S` (save/save-as), `Ctrl+D` (duplicate rule), `Delete` (delete cell), `Esc` (close with dirty-rules guard).
  - Item grids: `Ctrl+Click` multi-select, `Shift+Click` range extend, drag-and-drop payloads `TME_ITEM_DRAG` / `TME_RULE_CELL`.
- **Stack ordering / mutation semantics**:
  - Last rule for a given `from_id` wins (including `0%`-total shadowing); single-pass without chaining (`A->B` + `B->C` never chains in one pass).
  - 3-phase per-tile application: Phase 1 `Replace` (in-place preserving attributes and `entity_instance_id`, clearing `container_items` if new type is non-container, subtype normalization, Ground <-> Stack slot migration, stable re-sort by `Domain::getItemStackTier()`, skipping `target_id == 0`), Phase 2 `AddToTile`, Phase 3 `Remove` (by `entity_instance_id`).
  - Recursive BFS container traversal for `Replace`/`Remove`; `Add` always places onto tile stack; `MapItemCollector` reads ground + top-level stack without recursing containers.
  - `SelectionService` reconciled per mutated tile by surviving `entity_instance_id` inside `BatchScope`.

---

## Edge Cases

- [x] Empty tile / missing ground / `target_id == 0` guard / `Ground <-> Stack` slot migration & `getItemStackTier()` re-sort
- [x] Map boundaries / negative coords / multi-floor `ViewportRegion` parallax (`Core::FloorIterator::calculateRangeWithToggle()` + `getFloorOffset()`)
- [x] Upper floors / parallax (`z < 7`) in collectors, planners, and `ReplacePreviewTileMap`
- [x] Undo / redo (map `HistoryManager` + `SelectionService` snapshot reconciliation + optional `post_borderize` in one Undo op; independent 64-deep `RuleModel` Undo/Redo)
- [x] Preview / commit parity (splitmix64 position-hash RNG guarantees bit-identical rolls between viewport preview and full-map execute)
- [x] Lifecycle boundaries: tab switch, tab close mid-scan/mid-confirm, last tab closed, client unload/reload (`std::jthread` stop/join), map mutation epoch (`StalePlan`), Editor-only render gate

---

## Intentional Divergences & Enhancements

- **Safety fixes over RME Redux (D1-D14)**: `CarpetBrush::findEdgeForItem` auto-match restoration; `GroundBrush` non-ground border recognition; `(catalog_epoch, brush_epoch)` cache validation; `REPLACE_ON_SELECTION_ITEMS` scope honoring; Ground <-> Stack migration and `target_id == 0` guard; `SessionID`-scoped window state; equal-dimension Dice upper-bound pruning; top-300 prefix caching; `ItemFlag::Corpse` and `dat.cloth_slot -> SlotPosition` mapping; Hamilton largest-remainder weight normalization; `WallBrush` vs `WallDecorationBrush` strict isolation; `std::lround` even distribution; shared `validateRuleSetName` (`<= 64` chars); uncached sprite reads preventing unbounded `SprReader::cache_` growth.
- **Enhancements**:
  - Dedicated `<user_config_dir>/replace_rules.toml` persistence separate from `config.toml` (`[replace_tool]`).
  - Inline dry-run badges, similarity `%` chips, indexing progress bar, feedback via `Core::UserFeedback::IFeedbackSink`.
  - Segmented probability bar with live drag scrubbing and `[From Brush]` weight restoration.
  - Non-destructive `ReplacePreviewTileMap` preview with Hold-Before A/B toggle and seed reroll.
  - OKLab Hybrid V2 Auto 2-Pass Retrieve -> Instant Re-Rank (`< 0.05 ms`), 9-class `SmartMetaTable`, `OklabTuningDialog`, background `std::jthread` indexer with content-hash-keyed `TMEV` v2 binary cache in `data/visual_similarity_cache/`.
  - Extended Auto-Matcher (`DoorBrush`, `DoodadBrush` singles, standalone `BorderBrush`/`OptionalBorderBrush`, `strict_door_matching`) and opt-in `post_borderize` (capped at `25,000` tiles).

## Verification

- `python -B tools/check_arch.py` and `python -B tools/check_docs.py`.
- Headless CTest targets: `ReplaceRulesTomlTests`, `ReplaceRuleModelTests`, `ReplaceEngineTests`, `BrushAutoMatcherTests`, `VisualSimilarityTests`, `ReplaceControllerTests`, plus `ItemDatabaseResolverTest`, `CarpetSmoke`, `SpriteAlphaMaskCacheTests`, `UiSpriteFactoryTests`, `DataPacksXmlTests`, `SearchServiceTests`.
