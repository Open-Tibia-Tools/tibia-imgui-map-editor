# RME Redux Migration Tracker

Tracks features ported from the read-only RME Redux reference tree (`$RME_REF_DIR` or `../remeres-map-editor-redux`).
Follow `.agents/skills/rme-migrate/SKILL.md` for each item (1 feature = 1 small commit/PR).

## Status Legend
- `todo` — planned, not started
- `in-progress` — actively being ported
- `partial` — core works, follow-up gaps remain
- `done` — implemented, parity report written, tests passing

## Features

| Feature | RME Redux Source | Status | Parity Doc | Test Target | Notes |
| --- | --- | --- | --- | --- | --- |
| Ground brush & auto-border | `source/ground_brush.*` | `done` | `docs/ground-brush-architecture.md` | `BrushSmoke`, `AutoborderSmoke` | Plan-then-apply |
| Wall brush & alignment | `source/wall_brush.*` | `done` | `docs/wall-brush-rme-parity-report.md` | `WallBrushSmoke` | Real-time drag + doors |
| Doodad brush | `source/doodad_brush.*` | `done` | `docs/doodad-brush-rme-parity-report.md` | `Doodad*Smoke` | Variations & composites |
| Wall hangables & hooks | `source/map_drawer.*` | `done` | `docs/hangables-parity-report.md` | `BrushSmoke` | Hook detection |
| Right-click context menu | `source/map_popup_menu.*` | `done` | `docs/context-menu-parity-report.md` | `BrushSmoke` | Brush picking & actions |
| Palette & tileset UI | `REDUX-WX` palette/tileset UI | `done` | `docs/palette-tileset-parity-report.md` | `PaletteGridModelTests`, `PaletteTooltipModelTests` | Sunken slots, dog-ear, decay, toolbar, list/grid, filter-all, tooltip card |
| Selection & Pixel-Perfect picking | `source/selection.*`, `selection_picker.*`, `selection_floor_scope.h`, `copybuffer.*` | `done` | `docs/selection-rme-parity-report.md` | `SelectionServiceTests`, `SpriteAlphaMaskCacheTests`, `PixelPerfectSelectionTests`, `SelectionEditRoundTripTests`, `MagicWandTests`, `MagicWandSilhouetteTests`, `MultiFloorSelectionTests`, `MagicWandVisualSimilarityTests` | Pointer-free `EntityId`, 1-bit alpha masks, `SpriteGeometry`, reverse 4-stage picking, Compensate Selection, `BORDER_IS_GROUND`, Magic Wand, undoable Cut/Move/Actions |
| Search & Find | `REDUX-WX` @ `7ee36a61` (`search_query.*`, `missing_ground*`, `find_item_window*`, `search_result_model.*`, `result_window.*`) | `done` | `docs/search-find-parity-report.md` | `SearchServiceTests`, `SearchEnhancementsTests`, `SearchInteractionTests`, `ItemDatabaseResolverTest`, `MenuBarTomlTests` | Greenfield rewrite: 10+10 finders (incl. Missing Grounds & `Show Missing Ground` overlay), 37 OR/AND filters, dual-mode `FindItemDialog`, grouped `SearchResultsPanel` with container strips, multi-select + atomic `Clear Item Properties`, incremental live-tracking, smart silhouette pulse, map context menu `Find Item/Creature on Map`, parallel time-sliced scans |
| Replace Tool, Brush Auto-Matching & Find Similar Items | `REDUX-WX` (`source/editor/replace_tool/*`, `source/ui/replace_tool/*`) | `done` | `docs/replace-tool-parity-report.md` | `ReplaceRulesTomlTests`, `ReplaceRuleModelTests`, `ReplaceEngineTests`, `BrushAutoMatcherTests`, `VisualSimilarityTests`, `ReplaceControllerTests` | 4-column Advanced Replace Tool (`1:1`/`N:1`/`1:N`/`N:M`, `Replace`/`Add`/`Remove`, chances, `replace_rules.toml`), plan-then-apply fork-join engine + atomic Undo/Selection reconciliation, extended Brush Auto-Matcher (`Wall`/`Carpet`/`Table`/`Ground`+borders/`Door`/`Doodad`/`Border` + opt-in `post_borderize`), Find Similar Items (Redux classic + OKLab Hybrid 4th tab, background `std::jthread` indexer & hash-keyed `data/visual_similarity_cache/`), live telemetry/scrubbing/non-destructive `ReplacePreviewOverlay` |
| *(Add next feature here)* | — | `todo` | — | — | — |
