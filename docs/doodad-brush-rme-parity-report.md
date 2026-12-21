# RME-Compatible Doodad Brush Parity Report

This document reflects the current `DoodadBrush` architecture and Phase 1 parity status against Remere's Map Editor (RME Redux).

---

## 1. Overview & Architecture

The doodad subsystem preserves ImGui's strengths (pure planning without global staging maps, deterministic `PreviewService` seeds, Bresenham drag interpolation, explicit DI, LZ4 `HistoryManager`) while closing Phase 1 behavioral gaps in blocking checks, `Alt`/`Shift` force-place, single-alt variant cycling, thickness handling, erase options, and redo-border gating.

Key implementation files:
- `ImguiMapEditor/Brushes/Types/DoodadBrush.h/.cpp` — data model, variant ordering (`buildVariantLayout`), placement/erase plan entry points.
- `ImguiMapEditor/Brushes/Types/DoodadBrushApplyOps.cpp` — extracted apply/erase execution (`applyPlacementPlan`, `applyErasePlan`, `undraw`, `rebuildBrushesAtPosition`).
- `ImguiMapEditor/Brushes/Types/DoodadPlacementPlanner.cpp` — pure two-phase stamp planner (`generateRawStamp`, `buildPlan`, `tileIsBlockingForDoodad`, `dz` bounds checks).
- `ImguiMapEditor/Brushes/Types/DoodadRedoBorderPlanner.cpp` — redo-border touch expansion (3x3 ground, 4-cardinal wall).
- `ImguiMapEditor/Services/Preview/DoodadBrushPreviewProvider.h/.cpp` — always-visible preview tracking custom thickness and `forcePlace` modifiers, marking blocked/out-of-bounds tiles `is_invalid = true` without `Alt`, with deterministic base nonce `1337u`.
- `ImguiMapEditor/Services/BrushSettingsService.h/.cpp` & `BrushSettingsPersistence.cpp` — `use_custom_thickness`, `custom_thickness_mod`, `randomize_doodads`, `doodad_brush_erase_like`.

---

## 2. XML Parsing & Brush Model

- `draggable` defaults to `false`.
- `thickness` defaults to **`0.0f`** when omitted (matching Redux `0/0`, placing 1 object in scatter mode).
- `chance` is validated and negative values clamp to `0`; `chance="0"` items remain owned and are never randomly rolled when positive-chance items exist.
- Composite `<tile>` offsets validate `x`/`y` and `z`; runtime projection enforces `z in [Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR]` and skips out-of-range tiles with `PlacementSkipReason::OutOfBounds`.

---

## 3. Placement, Blocking & `forcePlace`

### Two-Phase Pure Planning (`DoodadPlacementPlanner`)
1. **`generateRawStamp()`**: independent of map contents; uses deterministic seed shared with `PreviewService::getCurrentSeed()`.
2. **`buildPlan()`**: projects the raw stamp onto `ChunkedMap`, enforcing:
   - **Floor bounds**: skips composite tiles outside `[MIN_FLOOR, MAX_FLOOR]` with `PlacementSkipReason::OutOfBounds`.
   - **`on_blocking`**: enforced whenever `!request.forcePlace && !request.brush.onBlocking_`. Matches Redux by treating **void/empty tiles** (`!tile || (!tile->hasGround() && tile->getItemCount() == 0)`) and blocking contents (`Types::tileHasBlockingContents(tile)`) as `PlacementSkipReason::BlockingTile`.
   - **`on_duplicate`**: enforced whenever `!request.forcePlace && !request.brush.onDuplicate_` (`PlacementSkipReason::DuplicateOwnItem`).
   - **`Alt` / `Shift` override**: `Modifiers::isForcePlace(modifiers)` bypasses both blocking and duplicate checks in commit **and** live preview (`DoodadBrushPreviewProvider::updateModifiers()`).

---

## 4. Variants, Thickness & Settings

- **Single-alt variant cycling (`Z`/`X`)**:
  - `getAlternativeCount()` returns `alternatives_.size()`.
  - `getTotalVariants()` returns `alternatives_.size()` for multi-alt brushes, or `singles.size() + composites.size()` for single-alt brushes.
  - `buildVariantLayout()` orders **positive-chance singles -> positive-chance composites -> zero-chance singles -> zero-chance composites**, so default variant `0` never lands on a `chance="0"` item when any positive-chance entry exists, while `Z`/`X` cycling can still reach `chance="0"` items.
  - Non-scatter mode uses `buildVariantLayout()` deterministically for single-alt multi-item brushes.
- **Non-mutating custom thickness**:
  - `BrushSettingsService` stores `use_custom_thickness_` and `custom_thickness_mod_` (never mutates `DoodadBrush::thickness_`).
  - `BrushSettingsPanel` toggles between XML default thickness and custom override (`0..100%` slider).
- **Randomize Doodads (`randomize_doodads`)**:
  - `BrushStroke.cpp` calls `cycleBrushVariation(1)` after stamping when `getRandomizeDoodads()` is enabled (preserving `previewNonce_` so `Z`/`X` returns to the exact placed variant); erasing does not scramble or advance variation, and with the option disabled the preview seed stays stable across stamps.
- **Erase Like (`doodad_brush_erase_like`)**:
  - `false` (default, matching Redux) erases any doodad brush item in the stamp footprint; `true` restricts erase to the active doodad brush.

---

## 5. Erase & Redo Borders (`DoodadBrushApplyOps.cpp`)

- **Batched `applyErasePlan()`**: erases all raw stamp positions before rebuilding neighbors once (no premature mid-loop neighbor rebuilds).
- **`autoBorder` gating**: redo-border rebuilds run only when `redoBorders_ && autoBorder` on both placement and erase (`undraw` / `applyErasePlan`).
- **`removeOptionalBorder`**: clears `optional_border` and `optional_border_brush_id` only when `redoBorders_` is enabled.
- **Duplicate wall cleanup**: removes existing walls belonging to the same `WallBrush` (excluding `WallDecoration`) rather than comparing doodad `ownerBrushId`, preserving unrelated walls.
- **Neighbor rebuild filtering**: `rebuildBrushesAtPosition()` rebuilds `GroundBrush` and non-decoration `WallBrush` only, leaving `TableBrush` and `WallDecorationBrush` untouched.

---

## 6. Verification & Testing

- `DoodadXmlSmoke` - draggable defaults, chance clamping, composite offset validation, omitted `thickness == 0.0f`.
- `DoodadPlanningSmoke` - void & unpassable blocking checks, `forcePlace` blocking/duplicate bypass, `dz` `OutOfBounds`, single-alt variant ordering (`chance="0"` reachable at index 1), non-mutating custom thickness in scatter mode.
- `DoodadBorderSmoke` - real assertions for `GroundBrush` and `WallBrush` redo-border rebuilds, `TableBrush` & `WallDecorationBrush` exclusion, `autoBorder == false` gating on place and erase, same-`WallBrush` duplicate-wall cleanup, and `removeOptionalBorder` gating.
- `DoodadContextSmoke` - `getAlternativeCount()` vs `getMaxVariation()`, context picking, duplicate protection, `doodadBrushEraseLike`, `randomizeDoodads` seed behavior.
- `DoodadPreviewSmoke` - cursor-move seed stability, ground-backed density checks for `on_blocking="false"` (`grass tufts`), `updateModifiers(Modifiers::Alt)` on void tiles.
