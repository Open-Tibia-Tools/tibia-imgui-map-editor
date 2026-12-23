# RME-Compatible Doodad Brush Parity Report

This document reflects the current `DoodadBrush` architecture on `dev-brushes-2` after closing all P0/P1/P2 audit defects and adding Upgrades #1 (atomic composites), #3 (weighted randomization with seed history), #4 (live `Ctrl`-erase preview + always-draggable erase), and #9 (`ownerBrushId` layer protection, duplicate brush disambiguation, and fluid/XML diagnostics).

---

## 1. Key Implementation Files

- `ImguiMapEditor/Brushes/Data/DoodadAlternative.h/.cpp` - `SingleItem` (`std::optional<uint16_t> subtype`), `CompositeItem`, weighted selection.
- `ImguiMapEditor/Brushes/Types/DoodadBrush.h/.cpp` - data model, rational thickness ratio (`numerator`/`denominator`), flattened 4-pass variant indexing (`getTotalVariants`, `buildVariantLayout`, `selectWeightedVariantIndex`, `findVariantIndexForItem`), full-footprint `buildErasePlan`.
- `ImguiMapEditor/Brushes/Types/DoodadBrushApplyOps.cpp` - snapshot-safe two-phase `rebuildBrushesAtPosition` (eliminating iterator invalidation and heap UAF), `WallBrush`-based duplicate-wall cleanup, `map.markChanged()` on placement, ground metadata clearing and empty-tile pruning, `undraw(..., DrawContext)`.
- `ImguiMapEditor/Brushes/Types/DoodadPlacementPlanner.h/.cpp` & `DoodadPlacementPlannerEval.cpp` - pure two-phase stamp planner, Fisher-Yates full-density scatter, exact rational thickness calculation, and shared `evaluateRawStamp` atomic composite evaluator.
- `ImguiMapEditor/Brushes/Types/DoodadRedoBorderPlanner.h/.cpp` - bounds-checked redo-border neighbor expansion (3x3 ground, 4-cardinal wall).
- `ImguiMapEditor/Brushes/Types/DoodadSeedHistory.h` - per-doodad `{nonce, variation}` ring buffer (max 64 entries) supporting exact `Z`/`X` seed/history stepping and in-place `Shift+Z`/`Shift+X` variant updates.
- `ImguiMapEditor/Brushes/BrushStrokeDoodadOps.cpp` - extracted doodad stroke loop (`visitedStrokeCenters_` preventing Bresenham center skipping, live mid-stroke modifiers, always-draggable `Ctrl+Drag` erase, weighted `rerollDoodadPreview`).
- `ImguiMapEditor/Services/Preview/DoodadBrushPreviewProvider.h/.cpp` - always-visible preview sharing `evaluateRawStamp` (`on_blocking`, `on_duplicate`, `OutOfBounds`, atomic composite rejection), `map->getRevision()` tracking, `getContentRevision()` frame caching, and live `Ctrl`-erase preview highlighting doomed vs protected items.
- `ImguiMapEditor/IO/BrushXmlCommon.h` & `DoodadXmlHelper.cpp` - `parseThicknessRatio` validation/clamping, case-insensitive XML child tags, optional `subtype`/`count` preserving `std::nullopt` (empty fluid `LIQUID_NONE`) and explicit `0`, duplicate doodad disambiguation (`"spikes"` -> `"spikes 2"`) with `BrushRegistry` alias propagation into `TilesetXmlReader`.
- `ImguiMapEditor/Services/TilesetService.cpp` - `logDoodadDataDiagnostics` reporting total doodads, duplicate aliases, unresolved `lookid`/`server_lookid`, and fluid items defaulting to empty (`LIQUID_NONE`).
- `ImguiMapEditor/UI/Panels/BrushSettingsOtherSection.cpp` & `UI/Helpers/BrushToolOptionsModel.cpp` - session-only custom thickness toggle seeded from XML default, disabled thickness slider on 1x1/`one_size` doodads, `Automated Bordering (A)` exposed for `redo_borders` doodads, single `%d%%` readout, and tooltips for `Randomize Doodads` and `Erase matching doodad only`.

---

## 2. XML Parsing, Duplicate Disambiguation & Fluid Defaults

- **`draggable`**: defaults to `false`; stored as `const` on `BrushBase` and passed at construction so distinct duplicate brushes keep their exact flags (while `setLookId()` remains mutable for XML metadata resolution).
- **`thickness`**: omitted defaults to `0/0` (`0.0f`, placing 1 object in scatter mode). `parseThicknessRatio` trims whitespace, rejects `den <= 0`, clamps negative values to `0`, clamps `num > den` to `1.0`, parses decimal floats, treats integer values uniformly as `0..100%`, and logs warnings on invalid/clamped values.
- **`subtype` / `count`**: stored as `std::optional<uint16_t>`. Omitted stays `std::nullopt` so `ItemFactory::create` and `PreviewOverlayDraw` treat omitted fluid containers as empty (`LIQUID_NONE = 0`) and preserve item default charges; explicit `subtype="0"` is preserved verbatim; `count` acts as fallback when `subtype` is absent.
- **Duplicate doodads (Upgrade #9)**: duplicate `<brush type="doodad" name="X">` entries are registered separately as `"X 2"`, `"X 3"`, ... (preserving each entry's own `draggable`, `lookid`, `thickness`, and single-alt items such as `mossy stone` / `mossy stone 2` and `spikes` / `spikes 2`), logged via `spdlog::warn`, and appended alongside the original brush in `TilesetXmlReader`.
- **Nested `<alternate>`**: empty `<alternate/>` separators remain supported (`white caravan wagon`).
- **Diagnostics (Upgrade #9)**: `TilesetService::loadMaterials()` logs unresolved `lookid`/`server_lookid` descriptors and fluid items lacking `subtype` (defaulting to empty).
- **Binding priority**: `BrushRegistry::registerItemBinding()` gives structural brushes (`Ground`, `Wall`, `WallDecoration`, `Table`, `Carpet`, `Door`) higher primary binding priority than `Doodad`, preventing doodads from overriding terrain/wall lookups.

---

## 3. Atomic Placement, Blocking, `forcePlace` & Erase

- **Two-phase pure planning + atomic composites (Upgrade #1)**:
  - `generateRawStamp()` uses Fisher-Yates shuffling over the brush footprint with exact rational thickness math (achieving true 100% fill at `100/100` and eliminating IEEE-754 under-truncation such as `7/100 * 100 = 6`).
  - `evaluateRawStamp()` (shared by `buildPlan()` and `DoodadBrushPreviewProvider`) enforces map X/Y/Z bounds (`OutOfBounds`, never bypassed by `forcePlace`), `on_blocking` (void/empty tiles and `Unpassable`), and `on_duplicate` (`tileHasOwnItem`), then propagates failures atomically across every sibling tile sharing a `composite_group_id`.
  - `Alt`/`Shift` (`Modifiers::isForcePlace`) bypasses `BlockingTile` and `DuplicateOwnItem` in both preview and commit, while keeping `OutOfBounds` rejected.
- **Live `Ctrl`-erase preview + full-footprint erase (Upgrade #4)**:
  - `buildErasePlan()` uses the full brush footprint (`brushSettings->getBrushOffsets()`, respecting `oneSize_`), unions active composite offsets on 1x1/`one_size` footprints, and clips strictly to map bounds (`x, y, z`).
  - `BrushController::eraseBrush()` allows void-center erasing for `DoodadLike` brushes, and `Ctrl+Drag` erase works even when `draggable="false"`.
  - Holding `Ctrl` switches `DoodadBrushPreviewProvider` to full-footprint erase preview, highlighting doomed items in red and dimming protected/non-matching doodad tiles.
- **Layer & unique protection (Upgrade #9)**:
  - `ERASER_LEAVE_UNIQUE` protects complex ground tiles (e.g., `ActionID`/`UniqueID`) as well as non-ground items.
  - When `doodad_brush_erase_like == false`, items with a non-doodad `ownerBrushId` (`GroundBrush`, `WallBrush`, etc.) are never erased even if they share a server ID with a doodad.

---

## 4. Variants, Weighted Randomize, Redo Borders & UX

- **Flattened multi-alt `Z`/`X` cycling**: `getTotalVariants()` and `buildVariantLayout()` flatten all alternatives in 4-pass order (positive singles -> positive composites -> zero-chance singles -> zero-chance composites). Default variant `0` never lands on `chance="0"` when positive entries exist, while all 439 multi-alt brushes and `chance="0"` items remain reachable via `Z`/`X`.
- **Weighted `Randomize Doodads` + seed history (Upgrade #3)**: `rerollDoodadPreview()` (used on stamp when `randomize_doodads` is ON) rolls a fresh nonce recorded in `DoodadSeedHistory` (picking weighted variants excluding `chance="0"` in 1x1/`one_size`, or keeping the chosen variant in scatter mode). In scatter mode `Z`/`X` step back/forward or roll new scatter seeds while keeping the active variant; in 1x1 mode `Z`/`X` cycle variants with wrapping.
- **In-place `Shift+Z`/`Shift+X` variant cycling**: `cycleDoodadVariantInPlace()` updates only the active variant/item (including `chance="0"` items) via `setCurrentVariation()` without modifying `previewNonce_` or scatter coordinates, because `buildStableSeed()`/`buildSeed()` exclude `variation`. For multi-weighted single-alt doodads in scatter mode, slot `0` stays mixed and `1..N` lock each item; single-weighted brushes (e.g., `webbed cocoon`) lock `0..N-1` directly.
- **`Ctrl+Space` removed**: `BRUSH_REFRESH_CURRENT` and `refreshPreviewOnly()` were removed from defaults, `data/hotkeys.toml`, and `HotkeyController`, and legacy user `hotkeys.toml` entries are pruned on load; `Ctrl+Space` is ignored so it never falls through to plain `Space`.
- **Snapshot-safe `redo_borders`**: `rebuildBrushesAtPosition()` snapshots `GroundBrush*`s (including 8 surrounding ground neighbors for void/groundless outer-zilch borders and stale-border cleanup) before calling `rebuildTile`, then re-fetches the tile and snapshots non-decoration `WallBrush*`s. All wall checks use `WallBrush` membership instead of `ItemType::isWall()`, fixing wall archways and preventing accidental deletion of non-wall doodads under `forcePlace`.
- **Cross-brush erase rebordering**: erasing a `redo_borders="true"` doodad rebuilds affected neighbors even if the active doodad brush has `redo_borders="false"`, provided `autoBorder` is enabled.
- **Input, hotkeys & context pick**: immediate mouse-down brush placement, live mid-stroke `updateStrokeModifiers`, `visitedStrokeCenters_` Bresenham continuity, `Shift+Z`/`Shift+X` cycling on doodads without toggling `SHOW_ZONES`, viewport-hover guard on item hover rotation, `PreviewOverlay::tileToScreen` parallax fix across `z=7/8`, doodad ground-slot and variant-aware eyedropper with automatic `PaletteWindowManager::jumpToBrush()`.
- **Session-only custom thickness**: `use_custom_thickness` and `custom_thickness_mod` are no longer persisted across app restarts; toggling custom override ON seeds from the active doodad's XML default thickness.

---

## 5. Verification & Test Suite

- `DoodadParityTests` - UAF regression, wall archway & non-wall `forcePlace`, `map.markChanged()`, full-footprint void-center `Ctrl+Erase`, `ERASER_LEAVE_UNIQUE` on ground, `ownerBrushId` layer protection, cross-brush erase & empty-tile prune, preview `on_duplicate` + `map->getRevision()` + `getContentRevision()` + live `Ctrl`-erase preview, X/Y/Z bounds, multi-alt `Z`/`X`, weighted `Randomize Doodads`, `Shift+X` in-place variant cycling without seed changes, legacy `BRUSH_REFRESH_CURRENT` pruning, Fisher-Yates 100% fill, rational `7/100`, `parseThicknessRatio`, XML `subtype` omitted/`0`/`count`, duplicate rename (`vial_dup 2`), drag stroke Undo/Redo, UI model, session-only custom thickness.
- `DoodadXmlSmoke` - draggable defaults, chance clamping, composite offset validation, omitted `thickness == 0.0f`.
- `DoodadPlanningSmoke` - void & unpassable blocking, atomic composite rejection (`BlockingTile`, `DuplicateOwnItem`, `OutOfBounds`), `forcePlace`, variant ordering, non-mutating custom thickness.
- `DoodadBorderSmoke` - `GroundBrush` & `WallBrush` rebuilds, `TableBrush` skip, consecutive `WallDecorationBrush` realignment, `autoBorder == false` gating, same-`WallBrush` duplicate-wall cleanup, `removeOptionalBorder` gating.
- `DoodadContextSmoke` - flattened `getMaxVariation()`, context picking, duplicate protection, `doodadBrushEraseLike`, `randomizeDoodads` seed restore.
- `DoodadPreviewSmoke` - cursor-move stability, density range, void `is_invalid` + `Alt`, `FullTile` vs `Unpassable`, `Z`/`X` seed history across brush switches.
- `DataPacksXmlTests` - all 37 packs load cleanly, `1098` `mossy stone`/`mossy stone 2` + tileset presence + empty `bottles`, `1525-CrystalServer` `spikes`/`spikes 2` distinct `draggable` + `>= 186` `lookid`-only + `>= 100` IDs `>= 32768`.
- `XmlLoadersFoundationTests`, `BrushCoreTests` (fixed non-tautological thickness preview check), `BrushSmoke`, `BrushSettingsTests`.
