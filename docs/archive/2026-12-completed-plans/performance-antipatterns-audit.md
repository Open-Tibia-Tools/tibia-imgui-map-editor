# Performance Anti-Patterns Audit — Tibia ImGui Map Editor

- **Date:** 2026-12-23
- **Branch:** `dev-brushes-2` (base commit `83f38b8` + uncommitted working-tree changes)
- **Origin:** Local Visual Studio `RelWithDebInfo` ETW CPU trace (`Raport20261223-2313.diagsession`, session-local capture not committed to git) of `Ctrl+D` Bucket Fill on a real Tibia map + 4-agent read-only codebase-wide audit covering `ImguiMapEditor/`
- **Scope:** Hot-path performance anti-patterns only (per-frame render/UI, per-mouse-move hover/preview/stroke, flood-fill/autoborder/magic-wand/selection over large regions, and map-wide scans). Cold one-time startup XML parsing, modal clicks, and error logging are excluded.
- **Note on Verification Tags:**
  - `[DIRECTLY VERIFIED]` — exact lines were directly inspected in the originating session.
  - `[PARTIALLY VERIFIED]` — primary anchor lines were directly inspected; secondary companion files were reported by the read-only swarm auditor and should be opened before editing.
  - `[SWARM-AUDITED]` — reported by the read-only swarm auditor with exact `file:line`; re-verify the anchor lines in the fresh session before patching.

---

## 1. Context, Anti-Pattern Classes & Already-Fixed Baseline

### 1.1 The 4 Anti-Pattern Signatures

This audit hunted specifically for the exact failure classes that caused `Ctrl+D` Bucket Fill to drop from **165 FPS -> 10 FPS** while idling or circling inside a single region:

| Class | Name | Failure Pattern |
| --- | --- | --- |
| **A** | **Clock / Sub-Pixel / Global-Counter Cache Bombs** | Cache keys include `anim_time_ms / 100` (10 Hz), unquantized `zoom`, sub-tile `(px, py)`, or ungated global counters (`alpha_mask_count`, `atlas_sprite_count`, `map.getRevision()`), forcing repeated full rebuilds/uploads when the underlying output is unchanged. |
| **B** | **Hidden Heap Allocations & RTTI `dynamic_cast` in Hot Loops** | Per-frame, per-mouse-move, or per-tile loops call helpers returning `std::vector`/`std::string` by value (e.g., `BrushRegistry::getBrushesForItem`, `SelectionService::getPositions`, `ItemDefinitionStore::findAllByClientId`), construct `std::mt19937` (2.5 KB state) per tile, or chain `dynamic_cast` where enum `getType()` dispatch applies. |
| **C** | **Zoom-Out (`16%` = 65k–130k Visible Tiles) & Large-Region Cliffs** | Loops iterate raw `(x, y)` viewport tiles with `map->getTile(pos)` (ignoring empty/zero-count chunks), run uncached BFS/distance transforms every frame, render unclipped ImGui lists without `ImGuiListClipper`, or fall back to $O(N^2)$ scans. |
| **D** | **Thrashing Caches & Wrong Predicate Ordering** | Expensive work (`buildSlots`, `sprite_ids` loops, `type_name` formatting, `Tile::clone()`, full `ChunkedMap` cloning) runs *before* cheap boolean/bitset/AABB rejection, or 1-slot caches / 1-tile pans wipe reusable cached state. |

### 1.2 Already-Fixed Baseline (Do NOT Re-Do)

The following `Ctrl+D` Bucket Fill fixes are **already implemented and verified** in the working tree (historical `79/79` baseline at audit time; the `AnimationRenderParityTests` exclusion was lifted on 2026-12-25; `check_arch.py` OK, `generate_lookup_tables.py --check` OK) and serve as the reference pattern for the remaining items:

- **`Application/Selection/BucketRegionPreview.{h,cpp}` & `Services/Map/Fill/BucketRegionInternal.h`:** Removed 10 Hz `anim_item_bucket`/`anim_creature_bucket` from `env_match`, changed `back_z = target_z`, added 4-region LRU (`1` active + `3` `standby_slots`) guarded by `active_fresh` and per-slot `(alpha_mask_count, had_missing_masks)`.
- **`Application/Selection/UnifiedSilhouetteRaster.{h,cpp}` & `UnifiedSilhouetteMask.cpp`:** Added `all_opaque` fast path (`memset`/`memchr`) for all `step >= 1` with `pad_r = is_sel ? sel_radius : 0` dilation bounds, `32x32` `TargetBlockGrid` coarse occupancy culling, 1-entry `RasterViewCache`, unconditional early return from `tryResolveSimpleGroundSprite`, `out.had_missing_masks` assigned before early `return false`, and `visitTileClassified` (dead `visitTileTemplated` removed).
- **`Application/Selection/TilePartCollector.{h,cpp}`:** Added O(1) algebraic fast path in `mayItemOverlapAabb` before iterating `type->sprite_ids`, plus `visitTileClassified` preserving painter's order.
- **`Brushes/BrushRegistry.{h,cpp}`, `Brushes/BrushRegistryBorders.cpp`, `Services/Autoborder/StructureBarrierFilter.cpp`:** Added lazy 64 KB `registered_border_cache_` for O(1) `isRegisteredBorderItem(uint16_t)` (invalidated on `registerItemBinding`, `unregisterItemBinding`, `registerBorderItemMetadata`, and cleared in `clear()`), and switched `isOptionalBorderItem` and `StructureBarrierFilter` to zero-alloc `getRegisteredBrushesForItem(uint16_t)` (`std::span<IBrush *const>`) + `getType()` checks.
- **`CMakeLists.txt`, `UI/Utils/IconTextureCache.cpp`, `Tests/BrushSettingsTests.cpp`:** Fixed missing `assets/` `POST_BUILD` copy for multi-config `vcproj\RelWithDebInfo\` builds and hardened path resolution.

---

## 2. Fresh-Session Verification Playbook

Run these commands from `e:\Github\tibia-imgui-map-editor` (Windows PowerShell 5.1) before and after any remediation wave.

### 2.1 Repository Invariants & Static Anchor Checks

```powershell
# Architecture, <= 750 lines/file, layer rules, explicit CMakeLists, lookup tables
python tools/check_arch.py
python tools/generate_lookup_tables.py --check

# Re-verify hot-path anti-pattern anchor sites
$src = "e:\Github\tibia-imgui-map-editor\ImguiMapEditor"
Get-ChildItem $src -Recurse -Include *.cpp,*.h | Where-Object { $_.FullName -notmatch '\\Tests\\|\\ext\\' } |
  Select-String -Pattern 'getBrushesForItem\(' | ForEach-Object { "$($_.Filename):$($_.LineNumber): $($_.Line.Trim())" }

Get-ChildItem $src -Recurse -Include *.cpp,*.h | Where-Object { $_.FullName -notmatch '\\Tests\\|\\ext\\' } |
  Select-String -Pattern '(/ 100\b|findAllByClientId|getBrushOffsets\(|std::mt19937\b|computeFallbackHouseWalkableSizes|getPositions\(\))' |
  ForEach-Object { "$($_.Filename):$($_.LineNumber): $($_.Line.Trim())" }
```

### 2.2 Build & CTest Commands

```powershell
# Always check before linking TibiaMapEditor.exe — NEVER kill a running instance!
Get-Process TibiaMapEditor -ErrorAction SilentlyContinue

# Incremental Ninja tests
.\tools\build.ps1 -AllTests
ctest --test-dir build-ninja --output-on-failure

# Visual Studio RelWithDebInfo build (editor-only startup project, no reload needed if CMakeLists.txt is untouched)
cmake --build vcproj --config RelWithDebInfo --target TibiaMapEditor --parallel
```

> **Note:** Do not run `vcproj\generate_vcproj.bat` while Visual Studio (`devenv.exe`) has the solution open. Historical file exclusions from Section 4 and the `AnimationRenderParityTests` CTest filter were lifted on 2026-12-25.

---

## 3. Detailed Findings Catalog

### Tier 1 — `HIGH` Severity (19 Findings)

#### AP-01 — 10 Hz `anim_bucket`, ungated `mask_count`, `px/py` & `zoom_q` invalidation bombs in `Tab` Magic Wand & Hover Highlight

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | A (Clock / Sub-Pixel / Global-Counter Cache Bomb) |
| **Status** | `[DIRECTLY VERIFIED]` (`MapInputController.cpp`); `[SWARM-AUDITED]` (`MagicWandSelector.cpp:169,188,203-204`) |
| **Files & Lines** | `ImguiMapEditor/Controllers/MapInputController.cpp:364-425`, `MapInputController.cpp:440-480`, `ImguiMapEditor/Application/Selection/MagicWandSelector.cpp:169, 188, 203-204` |
| **Anchors** | `MapInputController::updateMagicWandPreview`, `MapInputController::updateHoverTarget`, `populatePreviewCache` |
| **Trigger** | Every 100 ms while holding `Tab` or hovering with `hover_highlight=true`, every async sprite upload batch, every 1 px cursor jitter inside a tile, and every 1% scroll step |
| **Tests** | `MagicWandTests`, `MagicWandSilhouetteTests`, `PixelPerfectSelectionTests` |

- **Mechanism & Evidence:**
  - `MapInputController.cpp:368` (`updateMagicWandPreview`) and `:453` (`updateHoverTarget`) compute `const int64_t anim_bucket = anim_time_ms / 100;` and include it in `wand_call_cache_key_` and `hover_cache_key_` **unconditionally** — even when hovering static tiles or when `animate_items == false && animate_creatures == false`.
  - On cache miss, `updateHoverTarget` re-runs the up-to-225-tile diagonal sweep plus `HoverContourOcclusion::buildOccludedContour` with fresh vector allocations; `updateMagicWandPreview` re-runs `pickMagicWandSeed` (225+ tiles per floor when `floor_scope != CurrentFloor`).
  - `mask_count` (`sprite_manager_->getAlphaMaskCache().size()`) is **not** gated on `had_missing_masks` (unlike `BucketRegionPreview`), so unrelated async sprite streaming busts `hover_cache_key_`, `wand_call_cache_key_`, and `MagicWandPreviewCache::env_match` across 65k–130k tiles.
  - `px = floor(pixel_offset.x)` and `py = floor(pixel_offset.y)` bust both outer caches on every 1 px jitter inside the same 32x32 tile even when the hit entity is unchanged.
  - `zoom_q = lround(zoom * 100)` busts both outer caches on every 1% scroll step even though `computeMaskStep(zoom) == 1` for `zoom >= 0.5f` and `computeHatchPeriodPx(zoom) == 4` for `zoom >= 1.0f` (and hatch period is unused when GPU silhouette is active or hatch is disabled).
- **How to Confirm:** Open `MapInputController.cpp:360-480` and inspect `anim_bucket`, `mask_count`, `px/py`, `zoom_q`; open `MagicWandSelector.cpp:160-230` for `env_match`.
- **Recommended Fix:**
  - Remove unconditional `anim_bucket` invalidation (key animation frame only if the hit/candidate entity or tile actually contains animated frames, and respect `animate_items`/`animate_creatures` flags).
  - Gate `mask_count` invalidation on a `had_missing_masks` flag (or tracked missing sprite IDs).
  - Replace `zoom_q` with `(mask_step, needs_cpu_hatch ? hatch_period_px : 0)`.
  - For `updateHoverTarget`, keep a lightweight pick-only hit check or skip `HoverContourOcclusion` rebuild when the resolved `EntityId` and occlusion inputs are unchanged.

---

#### AP-02 — Uncached per-frame pixel-perfect border pick in `Ctrl+D` Bucket preview

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | D (Expensive Work Before Cheap Cache Hit) |
| **Status** | `[DIRECTLY VERIFIED]` |
| **Files & Lines** | `ImguiMapEditor/Controllers/MapInputBrushFeedback.cpp:310-329`, `ImguiMapEditor/Controllers/MapInputController.cpp:481` |
| **Anchors** | `MapInputController::updateBucketPreview`, `pickPixelPerfectHoveredItemId` |
| **Trigger** | **Every frame** in Bucket mode (`Ground` brush, `use_pixel_perfect == true`) while hovering any tile containing a registered border item — even when the mouse is completely stationary |
| **Tests** | `FillSilhouetteTests`, `BucketRegionPreviewTests`, `BucketGroundFillTests` |

- **Mechanism & Evidence:**
  - Before calling `BucketRegionPreview::update(req, *bucket_preview_cache_)`, `MapInputBrushFeedback.cpp:323-328` calls `pickPixelPerfectHoveredItemId(pos, *pixel_offset, session, req.zoom, req.anim_item_ms)` whenever `tile` contains any registered border item.
  - That delegates to `PixelPerfectSelectionStrategy::selectAt`, sweeping up to 225 `map->getTile` lookups and full `findHitOnTile` slot builds every frame just to recover `hovered_border_id`.
- **How to Confirm:** Read `MapInputBrushFeedback.cpp:305-338` and trace `pickPixelPerfectHoveredItemId` in `MapInputController.cpp`.
- **Recommended Fix:** Cache `hovered_border_id` on `MapInputController` keyed by `(session, map_epoch, sprite_gen, pos, px, py)` (and include animation frame only if a border item on `pos` has `frames > 1`). Reset when leaving Bucket mode or when `clearBucketPreview()` runs.

---

#### AP-03 — 10 Hz `global_ms / 100` GPU buffer rebuild bomb in Brush Preview Atlas

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | A (Clock Cache Invalidation Bomb) |
| **Status** | `[DIRECTLY VERIFIED]` |
| **Files & Lines** | `ImguiMapEditor/Presentation/Overlays/PreviewOverlayAtlas.cpp:261-274, 394` |
| **Anchors** | `PreviewOverlay::tryRenderViaAtlasBatch` (confirm exact enclosing method name at `:255-275`) |
| **Trigger** | Every 100 ms while any brush/paste preview is visible with `animate_items == true` — even when the preview contains zero animated items (and `LEGACY_ITEM_FRAME_MS` is 500 ms) |
| **Tests** | `UiSpriteFactoryTests`, `RenderCacheParityTests`, manual GPU capture |

- **Mechanism & Evidence:**
  - `PreviewOverlayAtlas.cpp:261`:
    ```cpp
    const int64_t animBucket = (animateItems && animTicks) ? (animTicks->global_ms / 100) : 0;
    ```
  - `:269` puts `atlas_cached_anim_bucket_ == animBucket` directly into `cacheHit`, rebuilding `atlas_instances_` and re-uploading via `glBufferSubData` (`:394`) 10 times per second unconditionally.
- **How to Confirm:** Read `PreviewOverlayAtlas.cpp:255-285` and `:385-410`.
- **Recommended Fix:** Track `atlas_has_animated_items_` during batch build. When `false`, ignore `animBucket` completely. When `true`, compute the next frame-transition timestamp (`next_anim_change_ms_`) or only invalidate when an animated item's resolved frame index actually changes.

---

#### AP-04 — Full selection `Position` vector copy every frame in `BrowseTileWindow`

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | B (Hidden Heap Allocation) / C (Large-Selection Cliff) |
| **Status** | `[DIRECTLY VERIFIED]` (`BrowseTileWindow.cpp`); `[SWARM-AUDITED]` (`SelectionService.cpp:413`, `SelectionBucket.cpp:272-280`) |
| **Files & Lines** | `ImguiMapEditor/UI/Windows/BrowseTile/BrowseTileWindow.cpp:120-136, 180`, `ImguiMapEditor/Services/Selection/SelectionService.cpp:413`, `ImguiMapEditor/Domain/Selection/SelectionBucket.cpp:272-280` |
| **Anchors** | `BrowseTileWindow::refreshFromSelection`, `BrowseTileWindow::render` |
| **Trigger** | **Every frame** while the *Browse Tile* window is open (e.g., 50k selected tiles = ~600 KB allocation + full hash-table copy every single frame just to test `positions.size() != 1`) |
| **Tests** | `SelectionServiceTests` |

- **Mechanism & Evidence:**
  - `BrowseTileWindow.cpp:127-129`:
    ```cpp
    auto positions = selection_->getPositions();
    if (positions.size() != 1) {
      return;
    }
    ```
  - `render()` calls `refreshFromSelection()` unconditionally every frame at `:180`.
- **How to Confirm:** Read `BrowseTileWindow.cpp:118-136` and `:175-185`; confirm `SelectionService::getUniqueTileCount()` exists in `Services/Selection/SelectionService.h:173`.
- **Recommended Fix:** Check `if (selection_->getUniqueTileCount() != 1) return;` first (O(1), zero-alloc). Add a zero-alloc `std::optional<Domain::Position> getSinglePosition() const` helper on `SelectionService`/`SelectionBucket` (or read `getMinBound()` if guaranteed consistent, though `getSinglePosition()` is safest) so zero heap allocations occur even when 1 tile is selected.

---

#### AP-05 — Per-frame O(N) linear scan of entire `ItemDefinitionStore` per visible palette cell

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | B (Hidden Heap Allocation) / C (O(N) Scan Every Frame) |
| **Status** | `[DIRECTLY VERIFIED]` (`BrushPreviewResolver.cpp`, `ItemDefinitionStore.cpp`); `[SWARM-AUDITED]` (`TilesetGridRender.cpp:223,309`) |
| **Files & Lines** | `ImguiMapEditor/UI/Widgets/TilesetGridRender.cpp:223, 309`, `ImguiMapEditor/UI/Utils/BrushPreviewResolver.cpp:85-107, 203`, `ImguiMapEditor/Domain/ItemDefinitionStore.cpp:41-52` |
| **Anchors** | `resolveUnambiguousServerIdForClientId`, `ItemDefinitionStore::findAllByClientId`, `fallbackLabelForBrush` |
| **Trigger** | **Every frame** per visible palette slot using `BrushPreviewKind::ClientItem` (50–100 visible slots x 30k–50k `ItemDefinition` structs = millions of structs scanned per frame + vector alloc per slot) |
| **Tests** | `ItemDatabaseResolverTest`, `PaletteGridModelTests`, `UiSpriteFactoryTests` |

- **Mechanism & Evidence:**
  - `ItemDefinitionStore.cpp:41-52` linearly scans the entire `items_` vector in `findAllByClientId(uint32_t client_id)` and returns a freshly allocated `std::vector<uint32_t>`.
  - `BrushPreviewResolver.cpp:91` calls `store.findAllByClientId(clientId)` inside `resolveUnambiguousServerIdForClientId` with no index or cache, and `fallbackLabelForBrush` unconditionally copies `brush.getName()` even when a sprite texture exists.
- **How to Confirm:** Open `ItemDefinitionStore.cpp:40-60`, `BrushPreviewResolver.cpp:80-115, 195-215`, and `TilesetGridRender.cpp:215-320`.
- **Recommended Fix:**
  - Precompute an unambiguous `client_id -> server_id` lookup vector (or `client_id -> vector<uint32_t>` index) once in `ItemDefinitionStore::rebuildIndexes()`.
  - Cache resolved brush preview server IDs per brush keyed on client-data generation / brush registry clear epoch, and only build `fallbackLabel` when no texture is returned.

---

#### AP-06 — Full-map `forEachTile` scan on UI thread on *any* tile edit when *any* house is empty

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | A (Global Revision Cache Bomb) / C (Full-Map Scan on UI Thread) |
| **Status** | `[DIRECTLY VERIFIED]` (`HousePaletteView.cpp`); `[SWARM-AUDITED]` (`HouseOverlay.cpp:71,100,154`, `Domain/HouseMetrics.cpp:51-61`) |
| **Files & Lines** | `ImguiMapEditor/UI/Windows/Palettes/HousePaletteView.cpp:124-150`, `ImguiMapEditor/Presentation/Overlays/HouseOverlay.cpp:71, 100, 154, 198-200`, `ImguiMapEditor/Domain/HouseMetrics.cpp:51-61` |
| **Anchors** | `HousePaletteView::getCachedSqm`, `computeFallbackHouseWalkableSizes`, `computeHouseWalkableSize` |
| **Trigger** | Any `map.markChanged()` (e.g., painting 1 tile anywhere on a real map) while House palette or House overlay is active and **even one** house has `tiles.empty()` |
| **Tests** | `TechnicalHouseParityTests` |

- **Mechanism & Evidence:**
  - `HousePaletteView.cpp:131-145`: on any `cachedRevision_ != map.getRevision()`, it clears `cachedSqm_` and `cachedFallbackSqm_`, checks if *any* house has `ptr->tiles.empty()`, and if so invokes `Domain::computeFallbackHouseWalkableSizes(map)` (full map `forEachTile` scan) right inside ImGui rendering.
  - Even when zero houses are empty, every visible house re-computes walkable SQM by copying/sorting/deduping `house.tiles` and calling `map.getTile` for each tile.
  - Per swarm audit, `HouseOverlay.cpp` repeats the same `map.getRevision()` cache invalidation + `computeFallbackHouseWalkableSizes(map)` on floor switch or any edit, plus calls `ImGui::CalcTextSize` twice per visible badge every frame.
- **How to Confirm:** Read `HousePaletteView.cpp:125-155`, `HouseOverlay.cpp:65-205`, and `Domain/HouseMetrics.cpp:45-65`.
- **Recommended Fix:** Maintain house SQM and fallback counts incrementally (or invalidate only houses owning mutated tiles via a house-mutation epoch/dirty set, never global `map.getRevision()`). Preserve `fallback_sqm_` across floor switches in `HouseOverlay` and cache badge text sizes per font size.

---

#### AP-07 — Per-frame `BrushSettingsService::getBrushOffsets()` vector allocation & ellipse math

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | B (Hidden Heap Allocation) |
| **Status** | `[DIRECTLY VERIFIED]` (`BrushSettingsService.cpp`); `[SWARM-AUDITED]` (4 preview provider call sites) |
| **Files & Lines** | `ImguiMapEditor/Services/BrushSettingsService.cpp:255-285`, `ImguiMapEditor/Services/Preview/DoodadBrushPreviewProvider.cpp:71`, `RawBrushPreviewProvider.cpp:33`, `ZoneBrushPreviewProvider.cpp:69`, `MultiItemBrushPreviewProvider.cpp:37` |
| **Anchors** | `BrushSettingsService::getBrushOffsets`, `BrushSettingsService::getSquareBrushOffsets`, `BrushSettingsService::getBrushPositions` |
| **Trigger** | Every frame inside `getTiles()` while `Doodad`, `Raw`, `Zone`, or `MultiItem` brush is active (up to `100 x 100 = 10,000` iterations + `double` ellipse math + heap allocation) |
| **Tests** | `DoodadPreviewSmoke`, `BrushSmoke`, `BrushCoreTests`, `BrushSettingsTests` |

- **Mechanism & Evidence:** `getBrushOffsets` allocates and fills a new `std::vector<std::pair<int, int>>` on every call with no caching on footprint parameters.
- **How to Confirm:** Read `BrushSettingsService.cpp:240-285` and grep callers of `getBrushOffsets(`.
- **Recommended Fix:** Cache the computed offset vectors (normal and forced-square) on `BrushSettingsService` (or inside a small cache struct keyed on `(shape, sizeX, sizeY, exact, aspectLocked)`), returning `std::span<const std::pair<int, int>>` (keep existing vector overload only if an external caller requires ownership).

---

#### AP-08 — Remaining hot-path callers of heap-allocating `BrushRegistry::getBrushesForItem` + `dynamic_cast`

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | B (Hidden Heap Allocation + RTTI `dynamic_cast`) |
| **Status** | `[DIRECTLY VERIFIED]` (full `Select-String` caller inventory + `DoorIndicatorOverlay.cpp:111`) |
| **Files & Lines** | Definition: `ImguiMapEditor/Brushes/BrushRegistry.cpp:306-315`. Hot call sites: `Presentation/Overlays/DoorIndicatorOverlay.cpp:111`, `Brushes/Types/WallBrush.cpp:45, 384`, `Brushes/Types/CarpetBrush.cpp:116, 158`, `Services/Autoborder/AutoborderEngine.cpp:253`, `Services/Autoborder/AutoborderResolvers.cpp:349`, `Brushes/Types/DoodadBrushApplyOps.cpp:32, 58, 185, 341`, `Brushes/Types/DoodadBrush.cpp:74`, `Brushes/Types/DoodadPlacementPlanner.cpp:321`, `Services/Map/WallMaterialSwap.cpp:63`, `Services/Map/MapEditingService.cpp:36`, `Application/Selection/MagicWandVisualMatcher.cpp:89, 115, 438, 474`, `Application/Selection/SelectionActions.cpp:45, 142` |
| **Anchors** | `BrushRegistry::getBrushesForItem`, `BrushRegistry::getRegisteredBrushesForItem` |
| **Trigger** | Every frame/chunk rebuild (`DoorIndicatorOverlay`), every hover preview replan, brush stroke tile, flood fill, wall swap/push-pull, magic-wand visual match, and item move |
| **Tests** | `WallBrushSmoke`, `WallTriadParityTests`, `CarpetSmoke`, `DoodadParityTests`, `AutoborderSmoke`, `MagicWandVisualSimilarityTests`, `SelectionEditRoundTripTests` |

- **Mechanism & Evidence:** `BrushRegistry::getBrushesForItem(uint16_t itemId)` copies `std::vector<IBrush *>` by value on every hit (same root cause that cost ~12.5% CPU in the local `Raport20261223-2313.diagsession` capture via `isRegisteredBorderItem`). Meanwhile, zero-alloc `getRegisteredBrushesForItem(uint16_t)` returning `std::span<IBrush *const>` already exists at `BrushRegistry.cpp:311`.
  - Note: `WallMaterialSwap.cpp:63` calls `resolveWallBrushForItem` then `getBrushesForItem` a second time on fallback.
  - Note: `DoodadBrushApplyOps.cpp:32` (`collectNonDecoWallBrushes`) also returns a heap `std::vector` by value for every existing item on placed tiles.
- **How to Confirm:** Run the `Select-String -Pattern 'getBrushesForItem\('` command from Section 2.1.
- **Recommended Fix:** Replace every non-RAW caller with `getRegisteredBrushesForItem(sid)` (`std::span`) and check `b && b->getType() == BrushType::X` followed by `static_cast` instead of `dynamic_cast`. (Verify no caller specifically depends on `RawBrush` fallback before switching.)

---

#### AP-09 — `WallBrush::visitWallRedirectChain` unconditionally allocates `vector` + `unordered_set`

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | B (Hidden Heap Allocation) |
| **Status** | `[DIRECTLY VERIFIED]` |
| **Files & Lines** | `ImguiMapEditor/Brushes/Types/WallBrush.h:135-157` |
| **Anchors** | `WallBrush::visitWallRedirectChain` |
| **Trigger** | Every `ownsItem`, `findAlignmentForItem`, `findDoorForItem`, `selectWallItem`, `selectDoorItem`, `selectArchwayDoor` call — even when the wall has zero redirects (the common case) |
| **Tests** | `WallBrushSmoke`, `WallTriadParityTests`, `WallUxFeaturesTests`, `WallPushPullTests` |

- **Mechanism & Evidence:** Lines `137-138` construct `std::vector<const WallBrush *> pending{this};` and `std::unordered_set<const WallBrush *> visited;` before checking whether `getRedirectBrushes()` is empty.
- **How to Confirm:** Read `Brushes/Types/WallBrush.h:134-160`.
- **Recommended Fix:** Fast-path `if (redirectBrushes_.empty()) return std::invoke(fn, *this);` (verify exact member name in `WallBrush.h`, or check `getRedirectBrushes().empty()`). For short redirect chains (<= 8), use a stack `std::array<const WallBrush *, 8>` with linear visited check before spilling to heap containers.

---

#### AP-10 — `BrushRegistry::getAllBrushes()` full-registry copy + `dynamic_cast` linear scan on hot lookups

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | B (Hidden Heap Allocation) / C (O(total_brushes) Scan) |
| **Status** | `[SWARM-AUDITED]` |
| **Files & Lines** | `ImguiMapEditor/Brushes/BrushRegistryBorders.cpp:243-257`, `Brushes/Types/WallBrushRebuild.cpp:276`, `Services/Map/GroundFloodFillTarget.cpp:108`, `Brushes/Types/WallBrush.cpp:370`, `Brushes/Types/DoorBrush.cpp:140, 165`, `Brushes/BrushRegistry.cpp:161` |
| **Anchors** | `BrushRegistry::getAllBrushes`, `isHateItemForGroup`, `findMatchingGroundBrushVisualOrName` |
| **Trigger** | Per hate-me item on every neighbor tile during wall rebuild; up to 2x per unbrushed ground tile hovered in Bucket mode; cache invalidation whenever `getOrCreateRAWBrush` bumps `brush_mutation_epoch_` |
| **Tests** | `WallBrushSmoke`, `WallTriadParityTests`, `BucketFillParityAndBorderTests` |

- **Mechanism & Evidence:** Calling `getAllBrushes()` allocates and populates a vector of every brush in the registry just to filter for one `BrushType`. Creating any new RAW brush also bumps `brush_mutation_epoch_`, invalidating unrelated `WallBrush`/`DoorBrush` caches.
- **How to Confirm:** Read `BrushRegistryBorders.cpp:240-260`, `WallBrushRebuild.cpp:265-290`, and `GroundFloodFillTarget.cpp:95-130`.
- **Recommended Fix:** Expose zero-alloc `forEachBrush(BrushType, fn)` or pre-indexed `ground_brushes_` / `wall_brushes_` vectors on `BrushRegistry`, and separate structural mutation epoch (named/border brushes) from on-demand RAW brush creation.

---

#### AP-11 — Per-tile `std::mt19937` (2.5 KB state initialization) inside inner tile loops

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | B (Hidden Heavy CPU Work Per Tile) |
| **Status** | `[DIRECTLY VERIFIED]` (`DualGridBorderPlanner.cpp`); `[SWARM-AUDITED]` (other 5 files) |
| **Files & Lines** | `ImguiMapEditor/Services/Autoborder/DualGridBorderPlanner.cpp:302, 381, 385` (twice per tile in `plan25DCliffBorderArt`!), `Services/Map/WallMaterialSwap.cpp:315`, `Services/Map/Fill/SurfaceFillStrategies.cpp:458`, `Services/Map/Fill/ScatterEraseFillStrategies.cpp:274`, `Brushes/Types/DoodadPlacementPlanner.cpp:367`, `Brushes/WallHollowStroke.cpp:265` |
| **Anchors** | `plan25DCliffBorderArt`, `std::mt19937` |
| **Trigger** | Every dual-grid hover/stroke, wall swap (up to 4,096 tiles = ~10 MB Mersenne state init), wall-deco fill (4,096 tiles), doodad scatter fill (2,048 tiles x 2 RNGs per tile), wall hollow drag |
| **Tests** | `DualGridBorderArtTests`, `DualGridExtendedTests`, `DoodadPlanningSmoke`, `BucketSurfaceAndRoomFillTests` |

- **Mechanism & Evidence:** `DualGridBorderPlanner.cpp:302`, `:381`, and `:385` instantiate `std::mt19937 rng(makeTileSeed(...));` inside per-tile loops (in `:381` and `:385`, twice per tile). Initializing the 624-word (2,496-byte) Mersenne Twister state table dominates deterministic per-tile RNG work.
- **How to Confirm:** Run `Select-String -Pattern 'std::mt19937\b'` across `ImguiMapEditor/`.
- **Recommended Fix:** Reuse one `std::mt19937` per batch (re-seeding only when deterministic per-tile seeding is needed) or replace per-tile deterministic picking with a 64-bit `splitmix64` / PCG32 helper (16 bytes of state, ~2 ns init). Note: preserve deterministic preview/commit seed parity required by `AGENTS.md`!

---

#### AP-12 — Per-frame full shape allocation (up to 66,049 `Position`s) discarded for `.size()`

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | B (Hidden Heap Allocation) |
| **Status** | `[DIRECTLY VERIFIED]` (`BrushDragShapes.cpp`); `[SWARM-AUDITED]` (`WallUxModes.cpp:277`) |
| **Files & Lines** | `ImguiMapEditor/Brushes/BrushDragShapes.cpp:122-133`, `ImguiMapEditor/Brushes/WallUxModes.cpp:277` |
| **Anchors** | `computeGeometricDragMetrics`, `computeGeometricDragTiles` |
| **Trigger** | Every frame while Shift-dragging a geometric shape (up to `257 x 257 = 66,049` `Position` structs allocated and freed solely to read `.drawTiles.size()`) |
| **Tests** | `WallUxFeaturesTests` |

- **Mechanism & Evidence:** `BrushDragShapes.cpp:130-131`:
  ```cpp
  metrics.tileCount =
      computeGeometricDragTiles(brush, shape, start, clampedEnd).drawTiles.size();
  ```
- **How to Confirm:** Read `Brushes/BrushDragShapes.cpp:1-140` and `Brushes/WallUxModes.cpp:265-290`.
- **Recommended Fix:** Compute square area (`w * h`), hollow wall perimeter (`2 * (w + h) - 4` for `w,h > 1`), and circle/ellipse counts analytically in O(1) (or accumulate a counter without building `drawTiles` for non-trivial shapes).

---

#### AP-13 — Zoom-out raw `(x, y)` viewport `map->getTile(pos)` loop in `SpawnLabelOverlay`

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | C (Zoom-Out Per-Frame CPU Cliff) |
| **Status** | `[DIRECTLY VERIFIED]` |
| **Files & Lines** | `ImguiMapEditor/Presentation/Overlays/SpawnLabelOverlay.cpp:79-115` |
| **Anchors** | `SpawnLabelOverlay::render` |
| **Trigger** | **Every frame** when `show_creatures == true && zoom > 0.2` (at ~21% zoom on 1080p = ~46,000 `map->getTile` hash lookups/frame) |
| **Tests** | `CreatureSpawnFlagTests`, `TileIndicatorTests` |

- **Mechanism & Evidence:** `SpawnLabelOverlay.cpp:89-93` runs a nested `for (y) for (x)` across the entire visible rectangle calling `map->getTile(Domain::Position(x, y, floor))` on every tile (empty or occupied), ignoring chunks and `chunk->getCreatureCount()`.
- **How to Confirm:** Read `Presentation/Overlays/SpawnLabelOverlay.cpp:70-120`.
- **Recommended Fix:** Use `map->getVisibleChunks(...)` (with a hoisted reusable chunk vector), skip any chunk where `!chunk || chunk->getCreatureCount() == 0`, and iterate only tiles inside the clipped chunk bounds (or collect visible creatures once in `OverlayCollector`).

---

#### AP-14 — Per-frame, per-floor uncached spawn-radius creature recount in `SpawnTintPass`

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | C (Zoom-Out Per-Frame CPU Cliff) |
| **Status** | `[DIRECTLY VERIFIED]` (`SpawnTintPass.cpp`); `[SWARM-AUDITED]` (`TerrainPass.cpp:103`) |
| **Files & Lines** | `ImguiMapEditor/Rendering/Passes/SpawnTintPass.cpp:85-138`, `ImguiMapEditor/Rendering/Passes/TerrainPass.cpp:103` |
| **Anchors** | `SpawnTintPass::collectSpawns` |
| **Trigger** | **Every frame**, on every visible floor, when `show_spawns == true` (even at 16% zoom or when LOD hides badges) |
| **Tests** | `CreatureSpawnFlagTests`, `TileIndicatorTests`, `TileIndicatorGpuParityTests` |

- **Mechanism & Evidence:** Even though `SpawnTintPass` properly skips chunks where `!chunk->hasSpawns()`, for *every* spawn tile it loops `[cx-r..cx+r] x [cy-r..cy+r]` calling `map.getChunk` and `forEachTileInRegion` every single frame just to recount `creature_count` (even when no chunk changed or when radius/badges are hidden).
- **How to Confirm:** Read `Rendering/Passes/SpawnTintPass.cpp:80-142`.
- **Recommended Fix:** Skip counting entirely when LOD or `!settings.show_spawn_radius` suppresses the count/badge; cache `creature_count` per spawn tile keyed on the `contentVersion` of the overlapping chunks (usually 1–4 chunks).

---

#### AP-15 — Zoom-out uncached per-frame tile flag scan & BFS/distance-transform clustering

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | C (Zoom-Out Per-Frame CPU Cliff) |
| **Status** | `[DIRECTLY VERIFIED]` (`TileFlagOverlay.cpp`); `[SWARM-AUDITED]` (`TileFlagClusters.cpp:14-120`) |
| **Files & Lines** | `ImguiMapEditor/Presentation/Overlays/TileFlagOverlay.cpp:94-215`, `ImguiMapEditor/Utils/TileFlagClusters.cpp:14-120` |
| **Anchors** | `TileFlagOverlay::render`, `findClusters` |
| **Trigger** | **Every frame** when `show_special_tiles == true && zoom >= 0.1f` (includes 16% zoom = 65k–130k tiles); BFS + distance transform runs every frame at `tile_px >= 12` (`zoom >= 0.375f`) even while completely idle |
| **Tests** | `TileIndicatorTests`, `TileIndicatorGpuParityTests`, `TechnicalZoneSpawnTests` |

- **Mechanism & Evidence:**
  - `TileFlagOverlay.cpp:97-125` zeroes `mask_grid_`, iterates every visible tile in every visible chunk, rebuilds `visible_tiles_`, emits per-tile washes (`AddRectFilled`/`AddTriangleFilled`) and borders every frame.
  - `:206-210` runs `cluster_finder_.findClusters(floor, bounds, visible_tiles_)` unconditionally whenever `tile_px >= 12.0f`.
- **How to Confirm:** Read `TileFlagOverlay.cpp:85-225` and `Utils/TileFlagClusters.cpp:1-125`.
- **Recommended Fix:** Cache per-chunk flag masks and horizontal coalesced edge/wash spans keyed on `chunk->getContentVersion()` (skip chunks with zero flags). Cache `cluster_finder_` badges keyed on `(floor, quantized bounds, aggregate chunk versions)`.

---

#### AP-16 — Large-selection zoom-out cliffs in `SelectionOverlay` & global `sel_rev` VBO churn in `TerrainPass`

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | C (Large-Selection Zoom-Out Cliff) / A (Over-Broad Revision Invalidation) |
| **Status** | `[DIRECTLY VERIFIED]` (`SelectionOverlay.cpp:115-140`, `TerrainPass.cpp:140-170`); `[SWARM-AUDITED]` (`SelectionOverlay.cpp:450-482`) |
| **Files & Lines** | `ImguiMapEditor/Presentation/Overlays/SelectionOverlay.cpp:118-135, 450-482`, `ImguiMapEditor/Rendering/Passes/TerrainPass.cpp:143-163` |
| **Anchors** | `SelectionOverlay::renderSelectionViewport`, `TerrainPass` chunk loop |
| **Trigger** | Large selections (~50k tiles after `Tab`+click) at 16% zoom, or adding/toggling 1 tile in a large selection |
| **Tests** | `SelectionServiceTests`, `RenderCacheParityTests`, `RenderCacheEdgeCaseTests`, `LargeViewportLightStrokeTests` |

- **Mechanism & Evidence:**
  - `SelectionOverlay.cpp:129-132`: `const bool use_viewport_scan = provider->getSelectionCount() > visible_tiles_count;` branches on **total** selection count (e.g. 50,000 ground tiles + 1 spawn) instead of the count of *selected spawns*, triggering a 65k–130k-tile `isSpawnSelected` viewport scan per floor.
  - `TerrainPass.cpp:143-161` sets `chunk_ctx.selection_revision = chunk_has_sel ? sel_rev : 0u;` using the **global** `sel_rev`, so modifying selection on 1 tile invalidates and re-bakes *every* selected chunk's VBO (and forces new arena slices via `ChunkSpriteCache.cpp:386-389`). (Note: `sel_rev == 0u` at `:152` intentionally exists only for `ForceDynamic` parity-test mocks, not live sessions.)
- **How to Confirm:** Read `SelectionOverlay.cpp:115-145, 445-485` and `TerrainPass.cpp:140-175`.
- **Recommended Fix:** Expose `getSelectedSpawnCount()` (or iterate directly over selected spawn entries) in `SelectionOverlay`. Track per-chunk selection revisions in `SelectionBucket`/`SelectionService` (or draw selection tint in a lightweight overlay/flag pass) so toggling 1 tile only rebakes 1 chunk.

---

#### AP-17 — Per-frame animated-chunk patch scans & global `atlas_sprite_count` VBO rebuild storm

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | A (Clock / Global-Counter Cache Invalidation Bomb) |
| **Status** | `[PARTIALLY VERIFIED]` (`ChunkRenderingStrategy.cpp:195-220`); `[SWARM-AUDITED]` (`:313-338`, `ChunkAnimationPatcher.cpp`, `ChunkSpriteCache.cpp:386-389`) |
| **Files & Lines** | `ImguiMapEditor/Rendering/Tile/ChunkRenderingStrategy.cpp:200-211, 313-338`, `ImguiMapEditor/Rendering/Tile/ChunkAnimationPatcher.cpp:26-148`, `ImguiMapEditor/Rendering/Tile/ChunkSpriteCache.cpp:386-389` |
| **Anchors** | `ChunkRenderingStrategy` prewarm/render loop, `ChunkAnimationPatcher` |
| **Trigger** | (a) Every frame (60+ Hz) for every visible chunk with >= 1 animated item/creature; (b) every async sprite upload batch while any visible chunk has `has_pending_sprites` |
| **Tests** | `RenderCacheParityTests`, `RenderCacheEdgeCaseTests`, `AnimationParityTests`, `AnimationRenderParityTests` |

- **Mechanism & Evidence:**
  - Any chunk with `existing->has_pending_sprites` fails validity whenever global `existing->atlas_sprite_count != current_atlas_count` (`ChunkRenderingStrategy.cpp:209-210`), rebuilding its entire VBO even when the newly uploaded sprites are unrelated to that chunk.
  - Per swarm audit, animated chunks run full patch scans whenever `global_ms != cached->last_anim_ms` / `creature_ms` without tracking `next_anim_change_ms` (and GL 3.3 issues per-patch 4-byte `glBufferSubData`), while `ChunkSpriteCache.cpp:386-389` blocks in-place slice reuse for 2 frames, fragmenting slabs and risking `glFinish()` (`:332`).
- **How to Confirm:** Read `ChunkRenderingStrategy.cpp:195-345` and `ChunkAnimationPatcher.cpp:25-150`.
- **Recommended Fix:** Store per-chunk `next_anim_change_ms` to skip patch loops until a transition is actually due; coalesce pending-sprite chunk rebuilds or track a small set of missing sprite IDs instead of keying on global `atlas_sprite_count`.

---

#### AP-18 — $O(W \times H \times L)$ unculled lighting + double full-grid `map.getTile` in In-Game Preview

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | C (Zoom-Out CPU Cliff) / D (Missing AABB Culling) |
| **Status** | `[DIRECTLY VERIFIED]` (`PreviewLightMap.cpp`); `[SWARM-AUDITED]` (`IngamePreviewTilePass.cpp:137-269`) |
| **Files & Lines** | `ImguiMapEditor/Rendering/Light/PreviewLightMap.cpp:45-49, 95-140`, `ImguiMapEditor/Rendering/Passes/IngamePreviewTilePass.cpp:137-269` |
| **Anchors** | `PreviewLightMap::resolvePixels`, `IngamePreviewTilePass::renderFloorTiles` |
| **Trigger** | Every frame while *In-Game Preview* is open (clamped `zoom >= 0.1f` can cover ~202k tiles at 1080p) |
| **Tests** | `GamePreviewSimulationTests`, `IngamePreviewGlTests`, `LightingParityTests` |

- **Mechanism & Evidence:** `PreviewLightMap::resolvePixels()` (`:97-130`) iterates every grid pixel `(y, x)` and tests every light `[tile_light_start_[index]..light_count)` with no light-radius AABB culling; `reset`/`begin` calls `tile_light_start_.assign(area, 0u)` unconditionally (`:47`). Compare with the existing AABB scatter pattern in `Rendering/Light/LightCompute.cpp:78-84`. Per swarm audit, `IngamePreviewTilePass` also scans the entire grid twice calling `map.getTile`.
- **How to Confirm:** Read `PreviewLightMap.cpp:40-145`, `LightCompute.cpp:70-95`, and `IngamePreviewTilePass.cpp:135-270`.
- **Recommended Fix:** Scatter each light only over its `[x-r..x+r] x [y-r..y+r]` AABB (matching `LightCompute.cpp`), skip `assign`/recompute when grid/lights/ambient haven't changed, and reuse chunk lookups across diagonals in `IngamePreviewTilePass`.

---

#### AP-19 — Zoom-out & pre-filter gaps in `MagicWandUnifiedMask`, `TilePartCollector`, `PixelPerfectHitTester`, Zone Panels & `MapSearchService`

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Class** | C (Zoom-Out / Unclipped List Cliff) / D (Expensive Work Before Cheap Rejection) |
| **Status** | `[PARTIALLY VERIFIED]` (`CanaryZonePanelView.cpp`, `MapSearchService.cpp`, `TilePartCollector.h`); `[SWARM-AUDITED]` (`MagicWandUnifiedMask.cpp`, `PixelPerfectHitTester.cpp`, `TfsZonePanelView.cpp`, `SearchController.cpp`, `MagicWandMatcher.cpp`) |
| **Files & Lines** | `ImguiMapEditor/Application/Selection/MagicWandUnifiedMask.cpp:80-95`, `Application/Selection/MagicWandMatcher.cpp:195, 209-212`, `Application/Selection/TilePartCollector.h:95-149`, `Application/Selection/PixelPerfectHitTester.cpp:309-353`, `UI/Panels/Zones/CanaryZonePanelView.cpp:67-86, 166-195, 226, 321`, `UI/Panels/Zones/TfsZonePanelView.cpp:50-70, 181-208, 223, 322`, `Services/Map/MapSearchService.cpp:115-160, 249, 284-314`, `Controllers/SearchController.cpp:15, 160` |
| **Anchors** | `MagicWandUnifiedMask::build`, `TilePartCollector::visitTileClassified`, `PixelPerfectHitTester::findHitOnTile`, `CanaryZonePanelView::renderBody`, `MapSearchService::evaluateSearchCondition`, `MapSearchService::searchChunkMulti`, `SearchController::finishActiveSearch` |
| **Trigger** | Far-zoom Magic Wand (`16%`), hover/click picks (`search_range` up to 14), open Zone panels, and active map searches |
| **Tests** | `MagicWandSilhouetteTests`, `MagicWandTests`, `PixelPerfectSelectionTests`, `TechnicalZoneSpawnTests`, `MapFormatAndZonesTests` |

- **Sub-items & Evidence:**
  1. **`MagicWandUnifiedMask` / `UnifiedSilhouetteMask` / `MagicWandMatcher`:** `MagicWandUnifiedMask` never sets `has_viewport_clip_px` (falling into `kMaxMaskDim=2560`/`kMaxMaskPixels=4M`), `UnifiedSilhouetteMask` Pass 1 does per-tile `in.map->getTile(pos)` over `seed_tiles` instead of chunk-grouped traversal, and `MagicWandMatcher` runs per-floor `buildRoomRegion` BFS + full viewport scan with no zoom-out fast path.
  2. **`TilePartCollector::visitTileClassified` & `PixelPerfectHitTester::findHitOnTile`:** Both execute full `buildSlots` (hook accumulation, `resolveItemType`, `isBlockingMultiTileCommon` -> `dims.resolve`, 5 vector fills) *before* checking tile/item AABB rejection.
  3. **`CanaryZonePanelView` & `TfsZonePanelView`:** Rebuild and sort `filtered` every frame with no `ImGuiListClipper`; `clusterMatchesFilter` (`CanaryZonePanelView.cpp:67-76`) allocates 3 `std::format` strings + 3 `std::search` calls per cluster (and runs twice per cluster when searching).
  4. **`MapSearchService` & `SearchController`:** `evaluateSearchCondition` (`MapSearchService.cpp:284-288`) formats `std::string type_name` *before* checking `uid`/`aid`/`isContainer`/`text`; `searchChunkMulti` (`:115`) constructs `std::function checkAndAdd` per tile, calls heap-copying `toLower` inside `matchesFuzzy`, does `seen.count` then `seen.insert` on an unreserved `std::unordered_set`; `finishActiveSearch` sorts up to 100k results synchronously on the main thread with per-char `std::tolower`.
- **How to Confirm:** Open each file at the cited lines (all directly listed above).
- **Recommended Fix:** Set `has_viewport_clip_px` in `MagicWandUnifiedMask` and group `seed_tiles` by chunk; add cheap tile/item AABB rejection before `buildSlots`; cache flattened zone+cluster rows and render with `ImGuiListClipper`; move `type_name` formatting inside matched branches, replace `std::function` with a local helper/lambda outside `forEachTile`, use zero-alloc ASCII case-insensitive matching, `seen.insert(key).second`, and time-slice/precompute lowercase sort keys in `SearchController`.

---

### Tier 2 — `MEDIUM` Severity (18 Findings)

All items below were identified by the 4 read-only swarm auditors (`[SWARM-AUDITED]`, except `AP-29` & `AP-30` partially verified during cross-checks). Re-verify exact line numbers before editing.

| ID | Files & Lines | Anchor / Issue | Trigger | Recommended Fix |
| --- | --- | --- | --- | --- |
| **AP-20** | `Services/Map/Fill/BucketRegionCollector.cpp:122-182`, `Services/Map/Fill/BucketRegionNonGround.cpp:144, 272-279, 386-423`, `Services/Map/GroundFloodFill.cpp:236-250` | Repeated `matchesGround` + `isWallOrDoorTile` + `tileHasTargetBorder` evaluations on same orthogonal neighbors in BFS; `BucketRegionNonGround` collects full room then `erase_if` + clears whole flat bitset + reinserts; calls `zb->canDraw` per tile | Large-region Bucket hover/fill at 16% zoom | Cache per-tile wall/border/match flags in a byte mask during BFS; hoist `zb->canDraw`; filter during BFS instead of collect-then-erase |
| **AP-21** | `Controllers/MapInputBrushFeedback.cpp:278-284`, `Services/Map/Fill/BucketRegionNonGround.cpp:144`, `Services/Map/Fill/*Strategy.cpp` | Per-frame linear `isCursorInsideSelectionMask` scan when cursor is off-selection + redundant `normalizeSelectionMask` copy/sort/unique on already-normalized mask | Bucket mode with non-empty selection | Check O(1) `selection.hasSelectionAt(pos)` + cached `uint16_t floor_mask` first; pass `already_normalized` flag |
| **AP-22** | `Application/Selection/BucketRegionPreview.cpp:199, 203-204, 229-231` | 1-tile camera pan shifts `clamped` bounds -> fails `env_match` -> wipes active + all 3 `standby_slots`; global `alpha_mask_count` busts missing-mask slots on unrelated uploads | Panning 1 tile in Bucket mode or streaming distant sprites | Store `bounds` per standby slot instead of wiping all on pan; track missing sprite IDs instead of global `alpha_mask_count` |
| **AP-23** | `Application/Selection/HoverContourOcclusion.cpp:60-115`, `SpriteContourBuilder.cpp:113, 171-173` | 4–5 fresh vector allocations per call (`hit_parts`, `raw_same_tile_occ`, `occluders`, `hit_mask`, `occ_mask`) + wide rectangular `map.getTile` scan (~136+ tiles at `search_range=14`) | Hover contour cache misses / Wand Path B silhouettes | Reuse scratch vectors on strategy/contour builder; tighten scan bounds |
| **AP-24** | `Application/Selection/SelectionActions.cpp:40, 203, 260-333`, `SelectionRotateAction.cpp:38, 53` | `borderizeTiles` deep-clones every tile (`before_tile->clone()`) to diff state; `borderizeSelection` builds nested `std::unordered_map`s + linear `find_if`/`erase` ($O(K^2)$); `SelectionRotateAction` allocates `std::unordered_set<Position>` | Move/Paste/Borderize/Randomize/Rotate on large selections | Use lightweight change flags/hashes, `Core::FlatHashMap`/`FlatHashSet`, and swap-and-pop / sorted merge |
| **AP-25** | `Services/Autoborder/AutoborderEngine.cpp:456, 463`, `StructureBarrierFilter.cpp:173-270`, `Brushes/BrushStrokeModes.cpp:166-175, 300-308` | Duplicate `filterProtectedPositions` BFS (up to `513x513 = 263,169` cells) run once for `positions` and again for `affected` (and per line point during drag) | Drawing/previewing with `protectWalls` or `protectMountains` ON | Compute reachability bitmap once per batch and query it for both `positions` and `affected` |
| **AP-26** | `Services/Autoborder/AutoborderEngine.cpp:473-475`, `Services/Preview/AutoborderBrushPreviewProvider.cpp:299` | `planInternal` clones full double-halo `ChunkedMap` (`104x104 = 10,816` `Tile`s + every `Item` at brush size 100) into scratch map on hover | Every tile move while hovering Ground/Wall/Carpet/Table/Eraser | Reuse persistent scratch map/pool on `AutoborderEngine`; skip cloning unchanged exterior tiles |
| **AP-27** | `Services/Map/Fill/ScatterEraseFillStrategies.cpp:274-306`, `Brushes/Types/DoodadPlacementPlannerEval.cpp:47, 94-95, 158` | `DoodadFillStrategy::plan` allocates 4 hash maps/sets + `std::mt19937` per tile (`groupSkips`, `occupiedAbs`, `compositeGroups`, `touchIndexes`) | Doodad bucket fill/preview (up to 1,024–2,048 tiles) | Pass caller's RNG down; fast-path single-tile non-composite stamps with zero hash-map allocations |
| **AP-28** | `Brushes/WallHollowStroke.cpp:192-215`, `Services/Map/GroundFloodFill.cpp:64-92`, `Services/Autoborder/AutoborderFootprintOps.cpp:309-319`, `AutoborderResolvers.cpp:239, 367`, `Services/Map/WallPushPullHelpers.h:112-113, 168` | `WallHollowStroke` copies full union + up to 1 MB mask + `unordered_set` every drag step; `TieredVisitedGrid` jumps `64 -> 512` (1.05 MB) instantly; quadratic frontier scan in `applyAnchorGridFeathering`; $O(N^2)$ `std::find` / `removeItem(0)` shifts | Large brush drags, corridors > 64 tiles, feathered brushes, wall push/pull | Incremental 3x3 boundary update; progressive `64->128->256->512` tiers; `std::priority_queue` max-heap; sorted binary search / single-pass item filter |
| **AP-29** | `Services/Map/Fill/RoomOverlayFillStrategy.cpp:82-87, 239`, `Services/Map/Fill/BucketRegionInternal.h:48-53` | Per-tile `dynamic_cast` on `IZoneStore` (`TfsZoneStore`/`CanaryZoneStore`) and unhoisted `zoneBrush->canDraw` check inside fill loop | Zone bucket fill/plan (up to 4,096 tiles) | Add virtual `hasZoneId` / `needsZoneChange` on `IZoneStore` or dispatch once outside loop; hoist `canDraw` |
| **AP-30** | `Presentation/Overlays/DoorIndicatorOverlay.cpp:160-169` | Clears entire `chunk_doors_` cache on floor switch (even though `packChunkKey` encodes `floor`) or when `size() > 512` | Switching floors or panning > 512 chunks at `zoom >= 0.35f` | Use per-chunk LRU eviction preserving cached floors |
| **AP-31** | `Presentation/Overlays/ZoneOverlay.cpp:42, 62-65, 87-138`, `Domain/Zones/TileZoneStoreBase.cpp:168, 269`, `CanaryZoneStore.cpp:406-472`, `TfsZoneStore.cpp:217-297` | Uncached per-frame `collectOverlayPrimitivesForActiveZone`, 4 `pos_to_zones_` hash probes + `binary_search` per zoned tile, per-frame label string copies, `ImGui::CalcTextSize` per label, per-tile `AddRectFilled` at 16% zoom | Every frame when Zones overlay is visible (`zoom >= 0.1f`) | Cache primitives by `(zone_store_rev, floor, active_zone_id, bounds)`, return `std::string_view` / cache labels, coalesce horizontal fill spans |
| **AP-32** | `Presentation/Overlays/PreviewOverlay.cpp:272-277`, `PreviewOverlayAtlas.cpp:424-459`, `PreviewOverlayDraw.cpp:424`, `Rendering/Overlays/OverlaySpriteCache.cpp:32-55`, `Rendering/Sprites/CreatureSpriteService.cpp:40-78, 130-185` | Preview invalidates on global `sprCount`; `AddCallback`+`ResetRenderState` per creature breaks batching; `OverlaySpriteCache` does sync main-thread disk decode + `glTexImage2D` + `std::list` LRU; `getColorizedOutfitRegionWithId` mutates atlas mid-`beginTileBatch()` | Async uploads, creature previews, overlay cache misses | Invalidate only on pending-sprite completion/`sprGen`/`atlasVer`; batch creatures separately when z-order allows; route overlay misses through async loader + intrusive LRU |
| **AP-33** | `Presentation/Overlays/OutfitOverlay.cpp:195-203`, `Rendering/Frame/FrameDataCollector.cpp:28-64`, `Rendering/Sprites/SpriteManager.cpp:104` | `OutfitOverlay` allocates `std::vector<int> y_order` (existing `fillOutfitAddonOrder` uses `std::array<int, 32>`); `FrameDataCollector` does $O(W \times T)$ waypoint-tooltip linear merge; `SpriteManager` runs `dynamic_cast<IO::SprReader *>` across 8 worker threads on immutable pointer | Every outfit draw; every frame with tooltips+waypoints; every sprite decode | Reuse `fillOutfitAddonOrder`; merge via reused `Core::FlatHashMap<const Tile *, size_t>`; cache `IO::SprReader *spr_reader_raw_` once in constructor |
| **AP-34** | `Rendering/Light/LightGatherer.cpp:277-280`, `LightManager.cpp:58-72, 209-250`, `Rendering/Passes/WallOutlineRenderer.cpp:95-156, 176-179, 254-273`, `Rendering/Minimap/MinimapRenderer.cpp:295-303, 380-390`, `MinimapPageCache.cpp:144-160`, `MinimapOverviewCache.cpp:193-210` | `LightGatherer` clears all 32,768 chunks on cap + resets radius to 31; `LightManager` unions edits into one giant AABB; `WallOutlineRenderer` allocates `visible_chunks` + rebuilds `GL_STATIC_DRAW` VBO on 1-tile pan; `MinimapRenderer` refreshes FBO at 5 Hz without checking `map->getRevision()`, recreates `fallback_tex_`, and leaks `GL_UNPACK_ALIGNMENT = 1` | Large-map panning, distant edits, wall outline enabled, minimap open | Intrusive LRU in `LightGatherer`, small dirty-rect list in `LightManager`; hoisted buffer + chunk overscan + `GL_DYNAMIC_DRAW` in `WallOutlineRenderer`; gate minimap dirty refresh on `map->getRevision()`, reuse `fallback_tex_` via `glTexSubImage2D`, restore `GL_UNPACK_ALIGNMENT` |
| **AP-35** | `UI/Windows/Palettes/TownPaletteView.cpp:164, 208`, `Domain/ChunkedMapEntities.cpp:87`, `HousePaletteView.cpp:211, 247`, `WaypointPaletteView.cpp:148`, `UI/Windows/PaletteWindow.cpp:318-327`, `PaletteWindowRender.cpp:19, 41, 44, 114, 157, 164, 301` | Per-frame filter+sort vector rebuilds in House/Town/Waypoint palettes; `countHousesForTown` linearly scans `houses_` per visible town ($O(T \times H)$); `getTilesetDisplayLabel` runs `std::count` ($O(T^2)$) + `std::format` every frame with no clipper | Every frame while respective palette is open | Cache filtered lists keyed on `(map, revision, filter, sortMode)`; cache `townId -> houseCount`; precompute `tilesetDisplayLabels_` in `refreshTilesetList()` |
| **AP-36** | `Domain/History/TileSnapshot.cpp:68-69, 188`, `HistoryManager.cpp:166-172`, `HistoryEntry.cpp:184` | `serializeItem` copies `text`/`desc` strings by value; `serializeTile` reserves 256 B per tile unconditionally; `endOperation` re-serializes every neighbor just to diff; `applySnapshots` copies uncompressed `TileSnapshot` before checking compression | Every brush stroke/fill tile and undo/redo step | Bind `const std::string &`; reuse scratch buffer in `HistoryManager`; pass span/ref into `TileSnapshotCodec::decompress` |
| **AP-37** | `Domain/House.h:24-34`, `Domain/ChunkedMapEntities.cpp:147, 170, 227`, `UI/Panels/BrushSettingsPanel.cpp:130-143, 185`, `BrushSettingsSizeSection.cpp:102`, `BrushSettingsOtherSection.cpp:236-271` | $O(N)$ `std::find` in `House::addTile`/`removeTile` ($O(N^2)$ bulk insert); per-frame `toLowerAscii` alloc in `getWaypointByName`; per-frame `std::vector<ToolItem>` (14 items x 2 strings + `"##" + name`) and eager tooltip `std::format` in `BrushSettingsPanel` | Painting/loading large houses; Waypoint footer; every frame with `Brush settings` open | Parallel hash set for `House::tiles`; stack/transparent CI lookup for waypoints; `static constexpr std::array` of `std::string_view`, lazy tooltips inside `IsItemHovered()`, `std::string_view` in `IconTextureCache::getIcon` |

---

### Tier 3 — `LOW` Severity (9 Concise Entries)

- **AP-38 — Remaining semi-hot `getBrushesForItem`, `dynamic_cast`, & `normalizeKey` sites:** `Brushes/BrushResolutionInternal.h:42, 57, 123`, `BrushResolutionOps.cpp:88`, `Helpers/DoorResolveUtils.h:68`, `Types/DoorBrush.cpp:232`, `BrushRegistry.cpp:23-28, 362`, `GroundBrush.cpp:52, 64, 72, 83`, `AutoborderEngine.cpp:185-432`. Switch to `getRegisteredBrushesForItem`, `getType()` checks, and transparent CI hashing.
- **AP-39 — Flood-fill & floor-below minor allocations:** `Services/Map/GroundFloodFillBorderOps.cpp:142-190, 234-235` (node-based `std::unordered_set` + `removeItem`/`insertItem` shift); `Services/Map/GroundFloodFillPlanner.cpp:161-235` (dual dense masks + unchanged interior tile cloning); `Services/Preview/AutoborderBrushPreviewHelpers.cpp:85-171` & `Brushes/BrushFloorBelowOps.cpp:96-119, 198-213` (`std::set<Position>`); `DoodadBrushApplyOps.cpp:100, 141` (`unordered_set` per redo tile); `Services/Map/WallPushPull.cpp:208-211` (second `midMap` clone).
- **AP-40 — Extreme-scale selection fallbacks & context-menu copies:** `Application/Selection/LassoSelectionProcessor.cpp:207-260, 311` (> 4,194,304 tiles falls back to $O(\text{tiles} \times V)$ polygon check; double scanline pass); `MagicWandMatcher.cpp:38, 70, 79` & `BucketRegionCollector.h` (`std::unordered_set` sparse fallback > 2M tiles -> use `Core::FlatHashSet<uint64_t>`); `MapContextMenu.cpp:54` & `MapContextMenuHelpers.h:51, 121` (`getPositions()` while popup open); `MagicWandSelector.cpp:258-277` & `MagicWandUnifiedMask.cpp:63-69` (duplicate `selected_set` alongside `cached_entry_ids`).
- **AP-41 — `IngameBoxWindow` idle GL query & redraw:** `UI/Windows/IngameBoxWindow.cpp:249-260`, `IngameBoxToolbar.cpp:355-372` (`glGetIntegerv(GL_VIEWPORT)` every frame, unconditional status `std::format`, FBO redraw when stationary with animations off).
- **AP-42 — Minor UI string formatting:** `UI/Windows/Palettes/AllItemsPaletteView.cpp:343, 414` (formats `fallbackLabel` even when texture exists); `Presentation/MenuBar.cpp:142, 227, 357` (shortcut string allocs while menu popup is open).
- **AP-43 — `StatusOverlay` per-frame string churn:** `Presentation/Overlays/StatusOverlay.cpp:41-59, 98-107` (repeated `std::format` / `+=`; use `std::format_to` into hoisted member buffer + static tooltip literal).
- **AP-44 — `Shader::set*` & minor GL batch/uniform churn:** `Rendering/Core/Shader.cpp:80-118` (temporary `std::string` constructed from literal per uniform set -> use `std::string_view` transparent hash or cached `GLint` locations); `Rendering/Passes/TerrainPass.cpp:135-262` (unconditional `end()`/`begin()` even when all chunks are cached Tile mode + linear town/waypoint loops per floor). *(Note: `Rendering/Overlays/OverlayAtlasBatch.cpp` constant filter uniforms are already hoisted into `ensureInitialized()` at lines 74-83.)*
- **AP-45 — `SpriteManager` / `SpriteLoadQueue` double sort/dedup:** `Rendering/Sprites/SpriteManager.cpp:182-200`, `SpriteLoadQueue.cpp:54-75` (`FrameDataCollector.cpp:69-72` already sorts/dedups; pass pre-sorted span and reuse scratch vectors).
- **AP-46 — Rare `glFinish()` stalls & free-list scan:** `Rendering/Tile/ChunkSpriteCache.cpp:295-340, 386-389` (linear free-list scan + emergency `glFinish()` on reclaim); `Rendering/Resources/TextureAtlas.cpp:229` (`glFinish()` on layer-count doubling 32->64->128 -> defer old texture deletion via fence sync).

---

## 4. Findings in Formerly Deferred Files (Exclusions Lifted 2026-12-25)

During the originating 2026-12-23 session, these files (`TooltipOverlay.cpp`, `TooltipBubbleRenderer.*`, `CreatureRenderer.cpp`, `AnimationRenderParityTests.cpp`) were temporarily deferred. Those historical exclusions were lifted on 2026-12-25; active remediation is tracked in [post-dev-brushes-2-debt-cleanup-plan.md](brush-audit/post-dev-brushes-2-debt-cleanup-plan.md). *(Note: `ImguiMapEditor/Services/Brushes/WallLookupTable.inc` remains generated-only — edit `tools/generate_lookup_tables.py` instead of hand-editing `.inc` files.)*

- **`Presentation/Overlays/TooltipOverlay.cpp:39-96, 150-200`** `[DIRECTLY VERIFIED]` — Allocates fresh `std::string tooltip_text` + temporary `std::to_string` concatenations per visible tooltip entry every frame (plus `std::stringstream` on hover). At `zoom > 0.2` over dense attributed tiles this generates thousands of heap allocations/frame. Fix: hoist reusable buffer with `std::format_to` or cache per tile version.
- **`Presentation/Overlays/TooltipBubbleRenderer.cpp:141, 158, 163-167`** `[DIRECTLY VERIFIED]` — Copies `std::string text` by value into `PendingBubble` every frame; `endBubbles` runs synchronous `glIsEnabled`/`glGetIntegerv` state queries every frame; `glBufferSubData` without orphaning may stall on in-flight frames.
- **`Rendering/Tile/CreatureRenderer.cpp:358-380`** `[SWARM-AUDITED]` — **Verified CLEAN** on common path (`STACK_SLOTS = 256` / `STACK_AXES = 16` stack guards avoid heap allocations).

---

## 5. Verified-Clean Subsystems (Do Not Re-Audit)

- `Services/Preview/*` (clock/sub-pixel/zoom invalidation): zero references to `anim_time_ms`, timers, or unquantized `zoom`; `updateFractionalPosition` is a no-op; `AutoborderBrushPreviewProvider` gates cleanly on scalar settings, integer `anchor_`, and `map_->getRevision()`.
- `Services/Preview/PreviewOcclusionCollector.cpp`: generation-stamped open-address tables, 32-item stack buffer, `kMaxOccluderPreviewTiles` cap.
- `Services/Brushes/*LookupService`: empty default ctors over generated static tables.
- `Domain/Selection/SelectionBucket.cpp`: `FlatHashMap`, `uint64_t` bitset, chunk refcounts, lazy AABB.
- `Domain/ChunkedMap.cpp`: `getChunksInRegion` 2-level bitmask traversal.
- `UI/Windows/Palettes/AllItemsPaletteView.cpp` & `UI/Widgets/TilesetGridRender.cpp`: both properly use `ImGuiListClipper` (palette slowness is `AP-05`, not missing clipping).
- `Presentation/MenuBar.cpp`: closed-menu path only iterates ~8 `BeginMenu` headers.
- `UI/Windows/PaletteWindow.cpp`: `syncActiveBrushSelection` early-outs on pointer equality.

---

## 6. Recommended 4-Wave Remediation Roadmap

Execute one wave per session/commit-ready milestone, verifying with `python tools/check_arch.py`, `python tools/generate_lookup_tables.py --check`, and targeted CTests after each wave.

### Wave 1 — Frame-Loop Cache Bombs & Zero-Risk O(1) Quick Wins
- **Items:** `AP-01`, `AP-02`, `AP-03`, `AP-04`, `AP-05`, `AP-06`, `AP-07`, `AP-09`, `AP-12`
- **Why first:** Directly eliminates the remaining 10 Hz rebuilds (`Tab`, hover highlight, brush preview GPU upload), eliminates per-frame 50k-tile/item scans (`BrowseTileWindow`, `ItemDefinitionStore`, `HousePaletteView`, `BrushSettingsService`, `BrushDragShapes`), and removes the unconditional `WallBrush` redirect heap alloc with minimal behavioral risk.
- **Verification:** `MagicWandTests`, `MagicWandSilhouetteTests`, `FillSilhouetteTests`, `PixelPerfectSelectionTests`, `SelectionServiceTests`, `ItemDatabaseResolverTest`, `PaletteGridModelTests`, `TechnicalHouseParityTests`, `WallBrushSmoke`, `WallUxFeaturesTests`, `DoodadPreviewSmoke`, `BucketRegionPreviewTests`.

### Wave 2 — Zero-Alloc `BrushRegistry` / `mt19937` Sweep & Zoom-Out Overlays
- **Items:** `AP-08`, `AP-10`, `AP-11`, `AP-13`, `AP-14`, `AP-15`, `AP-16`, `AP-30`, `AP-33`
- **Why second:** Removes the last hot-path `getBrushesForItem` / `getAllBrushes` / `std::mt19937` bottlenecks and eliminates zoom-out per-frame tile scans across `SpawnLabelOverlay`, `SpawnTintPass`, `TileFlagOverlay`, `SelectionOverlay`, and `TerrainPass`.
- **Verification:** Full CTest (`ctest --test-dir build-ninja --output-on-failure`) + visual check of spawns, tile flags, door indicators, and 50k-tile selections at 16% zoom.

### Wave 3 — GPU Chunk Cache, Async Streaming, Lighting & Zone Panels
- **Items:** `AP-17`, `AP-18`, `AP-19`, `AP-31`, `AP-32`, `AP-34`
- **Why third:** Stabilizes frame pacing during async sprite streaming, animated maps, In-Game Preview, Zone overlays/panels, wall outlines, and minimap updates; requires closer parity testing.
- **Verification:** `RenderCacheParityTests`, `RenderCacheEdgeCaseTests`, `LargeViewportLightStrokeTests`, `LightingParityTests`, `IngamePreviewGlTests`, `MinimapGlTests`, `MagicWandSilhouetteTests`, `TechnicalZoneSpawnTests`, plus RenderDoc / VS `Alt+F2` trace.

### Wave 4 — Brush/Fill/History/UI Polish & Remaining Medium/Low Items
- **Items:** `AP-20`..`AP-29`, `AP-35`..`AP-46`
- **Why fourth:** Deepening optimizations for large brush strokes, flood fills, undo/redo snapshots, palette filtering, and rare `glFinish()` stalls. Measure with a fresh `.diagsession` before/after to prioritize only items that show up in real profiling.
