---
status: active
doc_kind: audit
layer: [Domain, Services, Brushes, Rendering, Controllers, Presentation, UI]
owner: Performance
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "Profiler + code inspection"
test_targets: [MagicWandTests, SelectionServiceTests, ItemDatabaseResolverTest, TechnicalHouseParityTests, WallUxFeaturesTests]
---

# Open Hot-Path Performance Items

Distilled list of **still-open** performance items verified against the current codebase on `8092ea9c`.
The full original December 2026 audit (including resolved items) is archived at `docs/archive/2026-12-completed-plans/performance-antipatterns-audit.md`.

## Resolved Since Original Audit (Do Not Re-Do)

- **AP-03** (`PreviewOverlayAtlasRenderer.cpp`): now gates animation invalidation on `atlas_has_animated_items_` / `atlas_has_animated_creatures_`; legacy buffer upload removed.
- **AP-04** (`BrowseTileWindow.cpp`): now checks `ctx.selection->getUniqueTileCount() != 1u` instead of copying `getPositions()`.
- **AP-07** (`BrushSettingsService.cpp`): `getBrushOffsets(` pattern eliminated from `BrushSettingsService.cpp`.
- **AP-09** (`WallBrush.h`): `visitWallRedirectChain` removed from `WallBrush.h`.
- **AP-13** (`SpawnLabelOverlay.cpp`): refactored to `renderFromCollector` (no raw viewport `getTile()` loop).

## Verified Still-Open Items

| ID | Verified Anchor | Issue Summary | Recommended Fix |
| --- | --- | --- | --- |
| **AP-01** | `ImguiMapEditor/Controllers/MapInputController.cpp:446` | Unconditional `key.anim_bucket = anim_time_ms / 100;` plus `mask_count`, `px/py`, `zoom_q` invalidating hover/Magic Wand caches every 100 ms even on static tiles. | Key animation frame only when hovered/candidate entity is animated and animation flags are enabled; gate `mask_count` on `had_missing_masks`; replace `zoom_q` with `(mask_step, hatch_period_px)`. |
| **AP-02** | `ImguiMapEditor/Controllers/MapInputController.cpp:557` | `pickPixelPerfectHoveredItemId` re-runs full pixel-perfect border picking on stationary Bucket-mode hover. | Cache `hovered_border_id` keyed on `(session, map_epoch, sprite_gen, pos, px, py)` (and animated border frame if applicable). |
| **AP-05** | `ImguiMapEditor/Domain/ItemDefinitionStore.cpp:89` | `findAllByClientId(uint32_t)` performs a linear scan over `items_` returning a fresh `std::vector<uint32_t>`. | Build a `client_id -> server_id` lookup index in `ItemDefinitionStore` rebuild and cache resolved preview server IDs per brush epoch. |
| **AP-06** | `ImguiMapEditor/UI/Windows/Palettes/HousePaletteView.cpp:130`, `ImguiMapEditor/Presentation/Overlays/HouseOverlay.cpp:100` | Calls `computeFallbackHouseWalkableSizes(map)` full-map scan on global `map.getRevision()` whenever any house has `tiles.empty()`. | Track house SQM/fallback incrementally or invalidate only mutated house IDs; preserve `fallback_sqm_` across floor switches. |
| **AP-08** | `ImguiMapEditor/Brushes/BrushRegistry.cpp` | **22** remaining non-test `getBrushesForItem(` call sites copy `std::vector<IBrush*>` by value in hot paths. | Migrate non-RAW callers to zero-alloc `getRegisteredBrushesForItem(sid)` (`std::span`) with `getType()` dispatch instead of `dynamic_cast`. |
| **AP-11** | `ImguiMapEditor/Services/Autoborder/DualGridBorderPlanner.cpp:310` | Multiple per-tile `std::mt19937` initializations (2.5 KB state each) inside inner tile loops (`L99, L310, L339, L342, L387, L391, L440, L543, L597, L646`). | Hoist one RNG per batch or use `splitmix64` / PCG32 while preserving deterministic preview/commit seed parity. |
| **AP-12** | `ImguiMapEditor/Brushes/BrushDragShapes.cpp:93` | `computeGeometricDragMetrics` allocates full `drawTiles` vector just to read `.size()` on every Shift-drag frame. | Compute square, hollow perimeter, and circle counts analytically in O(1) (or count without storing positions). |
| **AP-14** | `ImguiMapEditor/Rendering/Passes/SpawnTintPass.cpp:39` | Uncached `forEachTileInRegion` creature recount per spawn tile per frame. | Skip counting when LOD hides badges; cache counts per spawn keyed on overlapping chunk `contentVersion`. |
| **AP-15** | `ImguiMapEditor/Presentation/Overlays/TileFlagOverlay.cpp:214` | Runs `findClusters` BFS/distance transform per frame while idle at `zoom >= 0.375f`. | Cache per-chunk flag masks and cluster badges keyed on `(floor, quantized bounds, chunk versions)`. |
| **AP-16** | `ImguiMapEditor/Presentation/Overlays/SelectionOverlay.cpp:71` | Branches on total `getSelectionCount()` rather than selected spawn count, triggering wide viewport scans for 1 selected spawn + 50k tiles. | Expose `getSelectedSpawnCount()` or iterate selected spawn entries directly. |
| **AP-17** | `ImguiMapEditor/Rendering/Tile/ChunkRenderingStrategy.cpp:243` | Uses global `atlas_sprite_count` for pending-sprite invalidation (`L243, L284, L323, L331, L339, L400`) and scans animated chunks without `next_anim_change_ms`. | Track per-chunk `next_anim_change_ms` and missing sprite IDs instead of global `atlas_sprite_count`. |
| **AP-18** | `ImguiMapEditor/Rendering/Light/PreviewLightMap.cpp:21` | Unculled light pixel loop and unconditional `tile_light_start_.assign(...)` (`L21, L64`) in In-Game Preview. | Scatter each light over its `[x-r..x+r] x [y-r..y+r]` AABB (matching `LightCompute.cpp`) and skip unchanged rebuilds. |
| **AP-19** | `ImguiMapEditor/UI/Panels/Zones/CanaryZonePanelView.cpp:258` | Rebuilds/sorts filtered zone lists without `ImGuiListClipper` and calls `clusterMatchesFilter` (`L258, L294`) with temporary `std::format` strings per cluster. | Cache flattened zone+cluster rows and render via `ImGuiListClipper` with zero-alloc ASCII matching. |

*Note:* Re-verify exact line numbers before patching each item, and benchmark with a fresh profiler capture before tackling lower-severity archived items (`AP-20`–`AP-46`).
