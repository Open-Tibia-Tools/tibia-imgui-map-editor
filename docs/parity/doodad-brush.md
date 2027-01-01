---
status: active
doc_kind: parity-contract
layer: [Brushes, Services, IO, UI]
owner: Brushes
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "RME Redux"
test_targets: [DoodadParityTests, DoodadXmlSmoke, DoodadPlanningSmoke, DoodadBorderSmoke, DoodadContextSmoke, DoodadPreviewSmoke, DataPacksXmlTests]
---

# Doodad Brush — RME Parity Contract

Current `DoodadBrush` architecture covering atomic composites, weighted randomization with seed history, live `Ctrl`-erase preview, `ownerBrushId` layer protection, duplicate brush disambiguation, and fluid/XML diagnostics.

---

## 1. Key Implementation Files

- `ImguiMapEditor/Brushes/Data/DoodadAlternative.h` - `SingleItem` (`std::optional<uint16_t> subtype`), `CompositeItem`, weighted selection.
- `ImguiMapEditor/Brushes/Types/DoodadBrush.h` - data model, rational thickness ratio (`numerator`/`denominator`), flattened 4-pass variant indexing (`getTotalVariants`, `buildVariantLayout`, `selectWeightedVariantIndex`, `findVariantIndexForItem`), full-footprint `buildErasePlan`.
- `ImguiMapEditor/Brushes/Types/DoodadTileApplier.cpp` - snapshot-safe two-phase `rebuildBrushesAtPosition`, `WallBrush`-based duplicate-wall cleanup, `map.markChanged()` on placement, ground metadata clearing and empty-tile pruning, `undraw(..., DrawContext)`.
- `ImguiMapEditor/Brushes/Types/DoodadPlacementPlanner.h` - pure two-phase stamp planner, Fisher-Yates full-density scatter, exact rational thickness calculation, and shared `evaluateRawStamp` atomic composite evaluator.
- `ImguiMapEditor/Brushes/Types/DoodadRedoBorderPlanner.h` - bounds-checked redo-border neighbor expansion (3x3 ground, 4-cardinal wall).
- `ImguiMapEditor/Brushes/Types/DoodadSeedHistory.h` - per-doodad `{nonce, variation}` ring buffer (max 64 entries) supporting exact `Z`/`X` seed/history stepping and in-place `Shift+Z`/`Shift+X` variant updates.
- `ImguiMapEditor/Brushes/DoodadVariationController.cpp` - doodad variation/seed stepping, weighted `rerollDoodadPreview`, and in-place cycling.
- `ImguiMapEditor/Brushes/BrushStrokeSession.cpp` - stroke loop (`visitedStrokeCenters_`, live mid-stroke modifiers, always-draggable `Ctrl+Drag` erase).
- `ImguiMapEditor/Services/Preview/DoodadBrushPreviewProvider.h` - always-visible preview sharing `evaluateRawStamp` (`on_blocking`, `on_duplicate`, `OutOfBounds`, atomic composite rejection), `map->getRevision()` tracking, `getContentRevision()` frame caching, and live `Ctrl`-erase preview.
- `ImguiMapEditor/Brushes/Xml/BrushXmlCommon.h` and `ImguiMapEditor/Brushes/Xml/BrushXmlReader.cpp` - `parseThicknessRatio` validation/clamping, case-insensitive XML child tags, optional `subtype`/`count` preserving `std::nullopt` (empty fluid `LIQUID_NONE`) and explicit `0`, duplicate doodad disambiguation (`"spikes"` -> `"spikes 2"`).
- `ImguiMapEditor/Services/TilesetService.cpp` - `logDoodadDataDiagnostics` reporting total doodads, duplicate aliases, unresolved `lookid`/`server_lookid`, and fluid items defaulting to empty (`LIQUID_NONE`).
- `ImguiMapEditor/UI/Panels/BrushSettingsPanel.cpp` and `ImguiMapEditor/UI/Helpers/BrushToolOptionsModel.cpp` - session-only custom thickness toggle seeded from XML default, disabled thickness slider on 1x1/`one_size` doodads, `Automated Bordering (A)` exposed for `redo_borders` doodads.

---

## 2. XML Parsing, Duplicate Disambiguation & Fluid Defaults

- **`draggable`**: defaults to `false`; stored as `const` on `BrushBase` so disambiguated duplicates retain distinct flags.
- **`thickness`**: omitted defaults to `0/0` (`0.0f`, placing 1 object in scatter mode). `parseThicknessRatio` trims whitespace, rejects `den <= 0`, clamps negative values to `0`, clamps `num > den` to `1.0`, parses decimal floats, treats integers uniformly as `0..100%`, and logs warnings on clamping.
- **`subtype` / `count`**: stored as `std::optional<uint16_t>`. Omitted remains `std::nullopt` (empty fluid `LIQUID_NONE = 0` and default item charges); explicit `subtype="0"` is preserved; `count` falls back when `subtype` is absent.
- **Duplicate doodads**: duplicate `<brush type="doodad" name="X">` entries register as `"X 2"`, `"X 3"`, ... (preserving each entry's own `draggable`, `lookid`, `thickness`, and single-alt items), logged via `spdlog::warn` and appended alongside the original in `TilesetXmlReader`.
- **Nested `<alternate>`**: empty `<alternate/>` separators remain supported (`white caravan wagon`).
- **Binding priority**: `BrushRegistry::registerItemBinding()` prioritizes structural brushes (`Ground`, `Wall`, `WallDecoration`, `Table`, `Carpet`, `Door`) over `Doodad`.

---

## 3. Atomic Placement, Blocking, `forcePlace` & Erase

- **Two-phase pure planning + atomic composites**:
  - `generateRawStamp()` uses Fisher-Yates shuffling over the brush footprint with exact rational thickness math (true 100% fill at `100/100`, no IEEE-754 truncation like `7/100 * 100 = 6`).
  - `evaluateRawStamp()` (shared by `buildPlan()` and `DoodadBrushPreviewProvider`) enforces map X/Y/Z bounds (`OutOfBounds`, never bypassed by `forcePlace`), `on_blocking`, and `on_duplicate`, propagating failures atomically across every sibling sharing `composite_group_id`.
  - `Alt`/`Shift` (`Modifiers::isForcePlace`) bypasses `BlockingTile` and `DuplicateOwnItem` in both preview and commit while keeping `OutOfBounds` rejected.
- **Live `Ctrl`-erase preview + full-footprint erase**:
  - `buildErasePlan()` uses the full brush footprint (unioning active composite offsets on 1x1/`one_size`), clipped to map bounds.
  - `BrushController::eraseBrush()` allows void-center erasing for `DoodadLike` brushes; `Ctrl+Drag` erase works even when `draggable="false"`.
- **Layer & unique protection**:
  - `ERASER_LEAVE_UNIQUE` protects complex ground tiles (`ActionID`/`UniqueID`) as well as non-ground items.
  - When `doodad_brush_erase_like == false`, items with a non-doodad `ownerBrushId` are never erased even if they share a server ID.

---

## 4. Variants, Weighted Randomize, Redo Borders & UX

- **Flattened 4-pass multi-alt cycling**: positive singles -> positive composites -> zero-chance singles -> zero-chance composites. Default variant `0` skips `chance="0"` when positive entries exist; `Z`/`X` reach all variants including `chance="0"`.
- **Weighted `Randomize Doodads` + seed history**: `rerollDoodadPreview()` records `{nonce, variation}` in `DoodadSeedHistory`. Scatter mode `Z`/`X` steps seeds keeping variant; 1x1 mode cycles variants with wrap.
- **In-place `Shift+Z`/`Shift+X`**: updates active variant via `setCurrentVariation()` without changing `previewNonce_` or scatter layout.
- **`Ctrl+Space` removed**: `BRUSH_REFRESH_CURRENT` and `refreshPreviewOnly()` are removed and pruned from legacy `hotkeys.toml`.
- **Snapshot-safe `redo_borders`**: `rebuildBrushesAtPosition()` snapshots `GroundBrush*`s (plus 8 surrounding ground neighbors) before `rebuildTile`, then re-fetches the tile and snapshots non-decoration `WallBrush*`s.
- **Session-only custom thickness**: not persisted across restarts; toggling ON seeds from the active doodad's XML default thickness.

---

## 5. Verification

`DoodadParityTests`, `DoodadXmlSmoke`, `DoodadPlanningSmoke`, `DoodadBorderSmoke`, `DoodadContextSmoke`, `DoodadPreviewSmoke`, `DataPacksXmlTests`, `XmlLoadersFoundationTests`, `BrushCoreTests`, `BrushSmoke`, `BrushSettingsTests`.
