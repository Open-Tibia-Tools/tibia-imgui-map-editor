---
status: active
doc_kind: parity-contract
layer: [Core, Domain, Services, Rendering, Application, Controllers, Presentation, UI]
owner: Selection
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "REDUX-WX"
test_targets: [SelectionServiceTests, SpriteAlphaMaskCacheTests, PixelPerfectSelectionTests, SelectionEditRoundTripTests, MagicWandTests, MagicWandSilhouetteTests, MultiFloorSelectionTests, MagicWandVisualSimilarityTests, MenuBarTomlTests]
---

# Selection & Pixel-Perfect Overhaul — RME Redux Parity Contract

## Reference

- Oracle: RME Redux (`REDUX-WX`) selection architecture (`selection.*`, `selection_picker.*`, `selection_floor_scope.h`, `map_display.*`, `map_drawer.*`, `copybuffer.*`).
- Primary modules:
  - **Core & Domain**: `ImguiMapEditor/Core/FloorVisibilityMode.h`, `ImguiMapEditor/Domain/SelectionMode.h`, `ImguiMapEditor/Domain/SelectionSettings.h`, `ImguiMapEditor/Domain/Selection/SelectionEntry.h`, `ImguiMapEditor/Domain/Selection/SelectionBucket.h`, `ImguiMapEditor/Domain/Selection/SelectionSnapshot.h`
  - **Services**: `ImguiMapEditor/Services/Selection/SelectionService.h`, `ImguiMapEditor/Services/Selection/SelectionService.cpp`, `ImguiMapEditor/Services/Map/MapEditingService.h`, `ImguiMapEditor/Services/ClipboardService.h`, `ImguiMapEditor/Services/Preview/DragPreviewProvider.h`, `ImguiMapEditor/Services/SettingsRegistry.h`
  - **Rendering**: `ImguiMapEditor/Rendering/Sprites/SpriteAlphaMaskCache.h`, `ImguiMapEditor/Rendering/Sprites/SpriteVisualSignatureCache.h`, `ImguiMapEditor/Rendering/Tile/SpriteGeometry.h`, `ImguiMapEditor/Rendering/Selection/ISelectionDataProvider.h`, `ImguiMapEditor/Rendering/Selection/ISelectionStrategy.h`, `ImguiMapEditor/Rendering/Map/TileRenderer.h`, `ImguiMapEditor/Rendering/Tile/ItemRenderer.h`, `ImguiMapEditor/Rendering/Tile/CreatureRenderer.h`, `ImguiMapEditor/Rendering/Tile/ChunkRenderingStrategy.cpp`, `ImguiMapEditor/Rendering/Passes/TerrainPass.cpp`, `ImguiMapEditor/Rendering/Passes/GhostFloorRenderer.cpp`
  - **Services & Rendering Selection**: `ImguiMapEditor/Services/Selection/FloorScopeHelper.h`, `ImguiMapEditor/Services/Selection/LassoSelectionProcessor.h`, `ImguiMapEditor/Services/Selection/SelectionActions.h`, `ImguiMapEditor/Rendering/Selection/PixelPerfectHitTester.h`, `ImguiMapEditor/Rendering/Selection/HoverContourOcclusion.h`, `ImguiMapEditor/Rendering/Selection/MagicWandSelector.h`, `ImguiMapEditor/Rendering/Selection/MagicWandTargetResolver.h`, `ImguiMapEditor/Rendering/Selection/MagicWandVisualMatcher.h`, `ImguiMapEditor/Application/EditorSession.h`, `ImguiMapEditor/Application/CallbackMediator.h`, `ImguiMapEditor/Controllers/MapInputController.h`, `ImguiMapEditor/Controllers/HotkeyController.cpp`, `ImguiMapEditor/Controllers/WorkspaceController.h`
  - **Presentation & UI**: `ImguiMapEditor/Presentation/MenuBarActionRegistrar.cpp`, `ImguiMapEditor/Presentation/Overlays/SelectionOverlay.h`, `ImguiMapEditor/Presentation/Overlays/PreviewOverlay.h`, `ImguiMapEditor/Presentation/Overlays/SpawnLabelOverlay.h`, `ImguiMapEditor/Presentation/Overlays/StatusOverlay.h`, `ImguiMapEditor/Presentation/Overlays/OverlayManager.h`, `ImguiMapEditor/UI/Map/MapPanel.h`, `ImguiMapEditor/UI/Map/MapContextMenu.cpp`, `ImguiMapEditor/UI/PreferencesDialog.cpp`, `ImguiMapEditor/UI/Windows/BrowseTile/BrowseTileWindow.cpp`

---

## Behavioral Contract & Architecture

### 1. Pointer-Free Selection Model & Zero-Alloc Rendering Queries
- **Canonical Entity Identity (`EntityId`)**: `{Position position, EntityType type, uint32_t stack_index}` stored strictly by value inside `SelectionEntry` — zero raw pointers, making Undo/Redo and map-mutation UAFs structurally impossible.
- **Exact-Key `SelectionBucket`**: `Core::FlatHashMap<EntityId, SelectionEntry>` with compact per-tile state (`ground`/`creature`/`spawn` flags + 64-bit `item_mask` + sorted `overflow_items`), chunk refcounts (`chunk_counts_`), and lazy dirty-tracked AABB.
- **Zero-Alloc `ISelectionDataProvider`**: `isGroundSelected`, `isItemSelected`, `isCreatureSelected`, `isSpawnSelected`, `hasSelectionInChunk`, `getUniqueTileCount`, `getMinBound`, `getMaxBound`, and `forEachEntryOnFloor`.
- **Static GPU Vertex Cache Protection**: `TileRenderer::ScopedSelectionClear` clears `selection_provider_` inside ghost/static chunk cache generation so selection tint never bakes into cached GPU vertex buffers.

### 2. Pixel-Perfect Picking Engine
- **CPU 1-Bit Alpha Mask Cache (`SpriteAlphaMaskCache`) & Color Signatures (`SpriteVisualSignatureCache`)**: adaptive threshold (`alpha > 32`; fallback `alpha > 2` when `max_alpha <= 32`; empty sprites `max_alpha <= 2` consume 0 bit-slab words). Flat `uint64_t` bit slab (`kDirectLookupLimit = 262144u`) + sparse overflow, Chebyshev radius-4 fluid tolerance, and OKLab color-palette histograms (`kMaxEntries = 32768u`).
- **Shared Geometry (`SpriteGeometry`)**: single source of truth across `ItemRenderer`, `CreatureRenderer`, and `PixelPerfectHitTester` covering multi-tile `.dat`, Protobuf SE-anchored layouts, draw offsets, clamped elevation (`<= 24 px`), hangables, fluids/splashes, animated frames, mounts, and outfit addons.
- **Reverse Painter's Order**: dynamic SE overhang search range (`[4, 14]` click, `[4, 8]` hover), front-to-back floors via `FloorIterator::calculateRangeWithToggle`, reverse diagonal sweep, and reverse 4-stage tile priority (`OnTop > Creature > blocking multi-tile Common > Common > OnBottom > Spawn > Ground`). Hover target enforces zero I/O (`allow_lazy_decode = false`).

### 3. Standard Selection, Floor Scope, Magic Wand & Batch Actions
- **`FloorScopeHelper`**: `CurrentFloor`, `VisibleFloors`, `AllFloors` ("Floors Below"), plus `Compensate Selection` (RME underground clamp at surface viewpoints; underground viewpoints always return shift `0`).
- **`BORDER_IS_GROUND`**: selecting/deselecting a border-layer item groups Ground + all border-layer items on that tile.
- **Marquee Box & Lasso**: `Shift+Drag` (Replace), `Ctrl+Shift+Drag` (Add), `Alt+Shift+Drag` (Subtract) with `5 px` item / `3 px` box deadzones, ImGui canvas capture, release-outside-viewport recovery, and `Esc` cancel.
- **Magic Wand (`Tab`)**: `Viewport` and unlimited viewport-bounded 8-connected `Neighbour` BFS (`PlanarTileSet`), symmetric border-bridge pull-in, 3D multi-floor BFS, wall friend/redirect families, optional room constraint (`magic_wand_constrain_to_room`), optional category-gated OKLab visual similarity (`magic_wand_visual_similarity`, default threshold `75%`, clamped `50..95%`), and unified occluded silhouette preview.
- **Batch Actions & Editing**: single-undo `Borderize`, `Randomize`, and `Rotate Selection`; pointer-free `MapEditingService::moveItems`; undoable `ClipboardService::cut()`/`copy()`/`commitTiles()`.
- **Persistence**: all 19 `selection.*` keys persisted in `config.toml` via `SettingsRegistry`.

---

## Intentional Improvements Over REDUX-WX

1. Entity-level granularity (`Ground`, individual `Item` stack index, `Creature`, `Spawn`) in one bucket.
2. Renderer-faithful `24 px` clamped elevation and blocking multi-tile occlusion.
3. Adaptive translucent alpha fallback (`> 2` when `max_alpha <= 32`).
4. Zero-I/O hover outline (`hover_highlight = false` default).

---

## Verification

Headless CTest suites (all run under `-LE gpu`, zero GPU context required):
- `SelectionServiceTests`, `SpriteAlphaMaskCacheTests`, `PixelPerfectSelectionTests`, `SelectionEditRoundTripTests`, `MagicWandTests`, `MagicWandSilhouetteTests`, `MultiFloorSelectionTests`, `MagicWandVisualSimilarityTests`, `MenuBarTomlTests`.
- `python -B tools/check_arch.py` and `python -B tools/check_docs.py`.
