# Brush Parity & Data Audit — Master Roadmap (ImGui vs RME Redux)

> **Implementation Status (Phases 0–3 Complete on `dev-brushes-2`):** Phases 0, 1, 2A, 2B, and 3 are implemented — covering brush-core/XML foundations, pluggable `MapFormatProfile`/zones, Wall/WallDecoration/Door/Ground/OptionalBorder/Doodad/Carpet/Table/Raw/Eraser/Creature/Spawn/Flag/House/HouseExit/Waypoint/TownTemple/Zone parity, full 37-pack `data/` sync + `DataPacksXmlTests`, size hotkeys (`[`/`]`/`+`/`-`), Square/Circle + 7 preset buttons in `BrushSettingsPanel`, persistent dual `0..9` brush/position bookmarks, `BrushDisplayIdentity` separation, `Shift`-drag geometric shapes, `Draw on floor below`, and refreshed parity docs (`AGENTS.md`, `wall-brush-rme-parity-report.md`, `hangables-parity-report.md`, `ground-brush-architecture.md`). The audit baseline below is preserved for traceability.

## 1. Executive Summary

- **Scope & Oracle**: Strictly read-only, code-verified audit comparing `e:\Github\tibia-imgui-map-editor` (ImGui) against `e:\Github\remeres-map-editor-redux` (RME Redux) across all 17 `BrushType` entries, missing Redux brushes (`ZoneBrush`, `TownTempleBrush` comparison), cross-cutting brush engine/UX, `data/` version packs, and the `IO/` XML loading pipeline. Zero C++, header, `CMakeLists.txt`, shader, `tools/`, or `data/` files were modified.
- **Verdict Distribution (20 Topics)**: **0 Full**, **1 High** (`table-brush`), **18 Partial** (including `town-temple-brush` hybrid recommendation), **1 Missing** (`zone-brush`).
- **Finding Totals (Verified)**: **66 P0**, **127 P1**, **94 P2** (**287** tracked parity bugs, gaps, and cleanup items).
- **Top Systemic Discoveries**:
  1. **Preview/Commit & RNG purity gap** (`ground`, `wall`, `wall-decoration`, `table`, `carpet`, `door`): `AutoborderBrushPreviewProvider::buildPreview()` drops `brushRegistry`, `ownerBrushId`, `clientData`, `modifiers`, and `altReplace`, rejects `WallDecoration`, and `const_cast`-calls `DoorBrush::draw()` -> `map.markChanged()` on hover; `AutoborderEngine::plan()` mutates `BrushRegistry::rng_` inside `const`.
  2. **Broken core brush routing & variation lifecycle** (`brush-core`, `doodad-brush`, `house-brush`, `spawn-brush`): `Ctrl+0` and `Q` hotkey collisions, `cycleBrushVariation`/`setBrushVariation`/`setBrushThickness` triggering full `setBrush()` reset (clearing selection & preview nonce), `Q` overwriting `lastBrushSelection_` with the *new* brush, single overwritten `BrushSettingsService` callback, `variation_ = -1` init clamping to `maxVar - 1`, and `HouseBrush` / `SpawnBrush` size/preview mismatches.
  3. **Silent data/XML loss** (`data-and-xml`, `carpet-brush`, `wall-brush`, `door-brush`, `creature-brush`): truncated `data/1271/` (19/63 files), 10 missing version dirs, `CreatureXmlReader` rejecting `<monsters>`/`<npcs>` roots in `1525-CrystalServer`, `<door type="window">` missing `open` defaulting to `false` (1,362 hits), `borders.xml` dropping `type="optional"` (136 hits), `BrushRegistry::addBrush()` overwriting duplicate brush names instead of merging, and 518/853 carpet brushes missing `align="center"` causing empty-plan wipes.
  4. **Silent map-metadata corruption** (`eraser-brush`, `house-brush`, `house-exit-brush`, `flag-brush`, `zone-brush`, `waypoint-brush`, `town-temple-brush`): `EraserBrush` unconditionally wipes flags, houses, exits, and un-undoable waypoints; `House::tiles` is never synced on draw/erase/undo; `HouseExit`, `Waypoint`, and `Town` mutations lack `HistoryManager` undo/redo; `ClipboardService` and `MapEditingService::moveItems` drop `TileFlag`s (and OTBM 5 `zone_ids` lacks brush/index/UI).
  5. **Hardcoded runtime bypasses & ranking bugs**: `DoodadBrush` `on_blocking` disabled by hardcoded `forcePlace = true` in 3 callers; `WallBrush::selectDoorItem()` returning locked normal doors when `preferLocked == false` (48 pairs in `1098`); `DoorBrush` stamping/retaining its `ownerBrushId` on wall items; `createTypedItem()` defaulting `subtype = 1` instead of `std::nullopt`.
- **Stale Documentation Corrections Found During Audit**:
  - `docs/ground-brush-architecture.md`: cites nonexistent `WeightedSelection::ScopedSeed`, obsolete pre-split line numbers, contradicts itself on drag batching, and prematurely claims preview/commit parity.
  - `docs/doodad-brush-rme-parity-report.md`: overstates blocking/duplicate/erase parity and `DoodadBorderSmoke` coverage (`DoodadBorderSmoke.cpp:88-95` has zero post-mutation assertions).
  - `docs/wall-brush-rme-parity-report.md`: overstates `WallBrushSmoke` assertions.
  - `docs/hangables-parity-report.md`: all 4 reported bugs are already fixed.
  - `AGENTS.md`: references `clients_templates.json`, whereas the active bundled file is `ImguiMapEditor/clients_templates.toml` (`CMakeLists.txt:720` rightly keeps the legacy `.json` exclusion).

---

## 2. Complete 20-Topic Parity Summary Table

| Topic | Audit & Plan File | Verdict | P0 | P1 | P2 | Key Gaps / Highlights |
| --- | --- | --- | ---: | ---: | ---: | --- |
| GroundBrush & Auto-Border | [ground-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/ground-brush.md) | Partial | 5 | 6 | 7 | `AutoborderBrushPreviewProvider` drops DI/modifiers/altReplace + `plan()` mutates `rng_`; cluster merge by ptr not template ID & wrong inner z-order; `hasOuterZilchBorderRule()` omits `optionalBorder_`; unsafe `eraseFromTile()`; multi-tile ALT-replace mis-locks; missing `Ctrl+D` flood fill. |
| WallBrush | [wall-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/wall-brush.md) | Partial | 5 | 8 | 5 | `Untouchable` overwritten on rebuild; `WallHateMe` uses `continue;` instead of breaking; `connectsTo()` returns `true` for any `WallDecorationBrush`; `rebuildTile()` deletes stacked secondary walls; `selectDoorItem()` lock-rank bug (`6252` before `6253`). |
| WallDecorationBrush | [wall-decoration-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/wall-decoration-brush.md) | Partial | 3 | 5 | 4 | Dragging overwrites base wall (`BrushStrokeModes.cpp:181-183`); `SelectionActions::borderizeTiles()` overwrites base wall; `AutoborderEngine` rejects `WallDecoration` -> 0 hover preview tiles with auto-border ON. |
| DoodadBrush | [doodad-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/doodad-brush.md) | Partial | 4 | 9 | 8 | `on_blocking` bypassed by hardcoded `forcePlace = true` in 3 callers; `forcePlace` skips `on_duplicate` + missing `Modifiers::Shift`; `variation_ = -1` init & selection-clearing refresh; `getMaxVariation()` blocks 3,065 single-alt multi-item doodads & 245 `chance="0"` items. |
| TableBrush | [table-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/table-brush.md) | High | 1 | 5 | 4 | `TableLookupTable.inc` 256/256 identical; `AutoborderBrushPreviewProvider` omits registry/clientData/ownerBrushId; no `TableSmoke` target; XML unknown `align` -> `Alone`; `chance="0"` -> `1u`. |
| CarpetBrush | [carpet-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/carpet-brush.md) | Partial | 2 | 6 | 4 | `CarpetLookupTable.inc` 256/256 identical; **518/853** carpet brushes (60.7%, incl. 128/150 in `1290..1330`) lack `align="center"` and are undrawable (empty plan wipes existing items); same `AutoborderBrushPreviewProvider` bug. |
| DoorBrush | [door-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/door-brush.md) | Partial | 3 | 8 | 6 | `selectDoorItem()` returns locked normal doors when `preferLocked == false` (48 pairs in `1098`); `AutoborderBrushPreviewProvider` `const_cast` triggers `map.markChanged()` on hover with no invalid tint; `applyDoor`/`removeDoor` stamp & retain `DoorBrush` `ownerBrushId`. |
| RawBrush | [raw-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/raw-brush.md) | Partial | 2 | 7 | 8 | `Tile::addItem()` replaces `ground_` without syncing `extra_->ground_brush_id`; `createTypedItem()` & `BrushRegistry::createItem()` default `subtype = 1` instead of `std::optional<uint16_t>` (breaking fluid/splash/charges + preview). |
| CreatureBrush | [creature-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/creature-brush.md) | Partial | 3 | 5 | 4 | Keep unified `CreatureBrush` + `isNpc_` (Redux split dropped `setDirection()`). `is_npc` dropped in 3 callers; missing `canDraw()` (blocking, PZ for monsters, spawn/`auto_create_spawn`); OTBM 5 `weight`/`alternatives`/`Spawn::Kind`/`npc_size` dropped. |
| SpawnBrush | [spawn-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/spawn-brush.md) | Partial | 3 | 5 | 4 | Preview/commit radius desync (`default_spawn_radius_` r=3 vs `getStandardSize()` r=1); no click-drag rectangle placement (Bresenham smears every tile); missing OTBM 5 `Spawn::Kind` & `npc_size`; 4 conflicting radius caps (`10`, `15`, `30`, unbounded). |
| HouseBrush | [house-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/house-brush.md) | Partial | 4 | 8 | 3 | No House Palette / Edit House UI (`MenuBar.cpp:329-330` stub); multi-tile preview vs 1-tile `PointLike` commit; `House::tiles` never synced on draw/undraw/erase/undo/redo; lazy `Domain::House` creation never rolled back on undo. |
| HouseExitBrush | [house-exit-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/house-exit-brush.md) | Partial | 4 | 7 | 3 | No undo/redo for `House::entry_position` & `previousTile`; no House Palette `"Select exit"` UI; missing `canDraw()` & blocking check; scalar `house_exit_house_id` breaks shared exits across multiple houses. |
| FlagBrush | [flag-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/flag-brush.md) | Partial | 3 | 7 | 6 | Missing `canDraw()` ground check (allocates void tiles with flags); `ClipboardService` copy/cut/paste drops `TileFlag`s & leaves stale flags in `replace_mode`; `MapEditingService::moveItems` drops flags. (No `World`/`NoRefill` flags in either repo.) |
| ZoneBrush (OTBM 5) | [zone-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/zone-brush.md) | Missing | 4 | 6 | 5 | OTBM 5/XML/LZ4 storage exists; missing `BrushType::Zone` + `ZoneBrush`, `Domain::ZoneIndex` (8-connected DSU), `ChunkedMap` auto-ID/unique-name/tile-stripping `removeZone`, `ClipboardService` `zone_ids`, `ZonePaletteWindow`, `ZoneOverlay`, `show_zones` binding. |
| WaypointBrush | [waypoint-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/waypoint-brush.md) | Partial | 2 | 4 | 2 | No undo/redo for `ChunkedMap::waypoints_`; no Waypoint Palette UI (`setWaypointName()` has 0 UI callers; missing `renameWaypoint()`). |
| OptionalBorderBrush | [optional-border-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/optional-border-brush.md) | Partial | 2 | 5 | 1 | Missing `canDraw()` override; inverted rebuild check (inspects *target* tile instead of *neighbor* optional ground) & blocks void tiles (`!tile->hasGround()`). |
| EraserBrush | [eraser-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/eraser-brush.md) | Partial | 3 | 4 | 1 | Ignores `getEraserLeaveUniqueItems()`; `undraw()` (Ctrl super-undraw) is empty no-op & `eraseGround_ = false`; unconditionally wipes all 5 flags, houses, exits & un-undoable waypoints. |
| TownTempleBrush (Hybrid) | [town-temple-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/town-temple-brush.md) | Partial (Hybrid) | 2 | 4 | 3 | Recommends keeping `EditTownsDialog` + fixed `TownPickController` (NOT `BrushType::TownTemple`). P0s: click bleed-through / no occlusion or ground check / `Escape` closes whole dialog; no undo/redo in `HistoryManager`. Also dead `show_towns` & non-Pattern-A footer. |
| Brush Core Engine & UX | [brush-core.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/brush-core.md) | Partial | 5 | 10 | 11 | `Ctrl+0` & `Q` hotkey collisions; variation/thickness calls `refreshCurrentBrush()`->`setBrush()`; `Q` overwrites `lastBrushSelection_` with *new* brush; `Z`/`X`/`R` mismatch; single overwritten callback, `HouseBrush` preview mismatch, spawn-size clobber. |
| Data Packs & XML Pipeline | [data-and-xml.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/data-and-xml.md) | Partial | 6 | 8 | 5 | `data/1271/` truncated (19/63); 10 missing client version dirs; `CreatureXmlReader` fails on `1525` `monsters.xml`/`npcs.xml` + `lookaddons`/camelCase; `<door type="window">` `open` defaults `false` (1,362 hits); `border/@type="optional"` dropped; duplicate overwrite; dead `IO -> Services` fwd decls. |
| **TOTAL (20 Topics)** | **20 standalone plans** | **0 Full / 1 High / 18 Partial / 1 Missing** | **66** | **127** | **94** | **287 total findings** (verify each plan's Definition of Done independently). |

---

## 3. Recommended Phased Implementation Order

Execute strictly in phase order to eliminate rework and keep every PR buildable, headless-testable, and `check_arch.py`-clean.

### Phase 0 — Prerequisites & Shared Foundations

Land these cross-cutting fixes first because nearly every brush plan depends on them:

1. **[brush-core.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/brush-core.md) (P0 subset)**:
   - Eliminate `Ctrl+0` (`ZOOM_RESET` vs `BRUSH_STORE_SLOT_0`) and `Q` (`SHOW_SHADE` vs `BRUSH_RESTORE_LAST`) collisions in `data/hotkeys.toml` and `HotkeyRegistry::createDefaults()`.
   - Add `IBrush::Modifiers::Shift` (`0x0001`) + `isForcePlace(mods)` helper and optional `IBrush` capability queries (`oneSizeFitsAll()`, `canSmear()`, `supportsUnboundedVariation()`, `getVariation()`).
   - Add multi-listener `addSettingsChangedListener()` / `removeSettingsChangedListener()` on `BrushSettingsService`; isolate `default_spawn_radius_` from `setStandardSize()`; fix `BrushController::variation_` init (`-1` -> `0`) and `Q` previous-brush save order. *(Superseded note: `Ctrl+Space` / `BRUSH_REFRESH_CURRENT` / `refreshPreviewOnly()` was later removed per user feedback.)*
   - Move `BrushType::House` to `GroundLike` (matching multi-tile preview) and fix `WallDecoration` action family (no perimeter expansion).
   - Split headless `BrushCoreTests` out of `gl`-tagged `BrushSettingsTests`.
2. **[data-and-xml.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/data-and-xml.md) — Step 1 (XML loaders & registry, before data sync)**:
   - Remove dead `Services::Brushes::*` forward declarations from `IO/MaterialsXmlReader.h` and add `<metaitem>` `DataHooks` callback.
   - Propagate `border/@type="optional"` onto `BorderBlock`.
   - Consolidate the 9 duplicated helpers between `IO/BrushXmlReaderHelpers.h` and `IO/DoodadXmlHelper.cpp`.
   - Merge duplicate `<brush name="...">` entries instead of overwriting in `BrushXmlReader` (keep `BrushRegistry::addBrush` explicit-replace safe), reject reserved `"all"`/`"none"`.
   - Default `<door type="window">` missing `open` to `true`; support `<friend id="..." redirect="true"/>`; fix `use_local_id` guard in `parseCarpetBrush`; remove dead `SpecificCaseRule`.
   - Update `CreatureXmlReader` for `<monsters>`/`<npcs>` roots, `lookaddons`, and case-insensitive camelCase look attrs.
   - Harden `ItemXmlReader` (`uint32_t` loop safe at `65535`, `std::from_chars` non-throwing, missing editor flags).
   - Fix `TilesetXmlReader` (`isNpc`, `lookitem`, creature placeholder disambiguation, palette-driven `isCollection`).
3. **Shared `AutoborderEngine` local RNG + Preview DI** (coordinated across `ground-brush.md`, `wall-brush.md`, `wall-decoration-brush.md`, `table-brush.md`, `carpet-brush.md`, `door-brush.md`, `brush-core.md`):
   - Add `mutable std::mt19937 *rng = nullptr;` to `DrawContext`; construct local `std::mt19937` inside `AutoborderEngine::plan()` so `plan()` never mutates `BrushRegistry::rng_`.
   - Inject `const BrushRegistry*`, `const ClientDataService*`, live `modifiers`, and cursor-locked `AltGroundReplaceState` into `AutoborderBrushPreviewProvider`.
   - Extract read-only `DoorBrushPreviewProvider` (zero `const_cast`, zero `map.markChanged()`, valid single-door preview + fallback & invalid tint).
4. **Shared `raw-brush.md` P0-2 (`subtype`)**:
   - Change `Types::createTypedItem()` and `BrushRegistry::createItem()` default from `uint16_t subtype = 1` to `std::optional<uint16_t> subtype = std::nullopt`.
5. **Shared `Domain` / `History` / `IO` metadata foundations** (do once, avoid changing LZ4 binary `TileSnapshot` layout):
   - Add `HistoryEntry` metadata deltas covering `waypoint_deltas` (`waypoint-brush.md`), `town_deltas` (`town-temple-brush.md`), `house_exit_changes_` (`house-exit-brush.md`), and `House::tiles` sync (`house-brush.md`).
   - Add OTBM 5 Creature/Spawn schema (`Config::Spawn::MAX_RADIUS = 30`, `Spawn::{kinds, npc_size}`, `Creature::{weight, alternatives}`) shared by `creature-brush.md` and `spawn-brush.md`.
   - Extend `ClipboardService` and `MapEditingService::moveItems` to preserve `TileFlag`s (`flag-brush.md`) and OTBM 5 `zone_ids` (`zone-brush.md`).

### Phase 1 — High-Impact P0 Brush Fixes

Start with the highest-leverage core editing brushes:

1. **Wall / WallDecoration / Door triad (land together)** — [wall-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/wall-brush.md), [wall-decoration-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/wall-decoration-brush.md), [door-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/door-brush.md):
   - Fix `selectDoorItem()` lock-rank bug (unlocks `1098` normal doors + `forEachDoorTogglePair` in-game preview), preserve `WallBrush` `ownerBrushId` on `applyDoor`/`removeDoor`, promote `WallHateMe` to item-level lookup, fix `Untouchable` overwrite, fix `connectsTo()` isolation, preserve stacked secondary walls, stop deleting unmatched decorations, stop `WallDecoration` drag/borderize from overwriting base walls, add `WallDecoration` resolver/preview, add `Alt` toggle, `AUTO_ASSIGN_DOORID`, `DoorIndicatorOverlay`, Ribbon `Hatch Window`, and hide `Size` for `DoorBrush`.
2. **Ground & OptionalBorder (pair together)** — [ground-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/ground-brush.md), [optional-border-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/optional-border-brush.md):
   - Extract `GroundSpecificCases.cpp` out of `GroundBorderUpdater.cpp` (474L).
   - Fix cluster merge key (by template ID) & neighbor z-order, `hasOuterZilchBorderRule()` + stale flag clear, safe `eraseFromTile()`, cursor-locked multi-tile ALT-replace, single-side diagonal fallback, multi-brush border scan, `match_group`-only specific cases, eyedropper parity, bounded iterative `Ctrl+D` flood fill, and `OptionalBorderBrush::canDraw()` / neighbor-check fix.
3. **DoodadBrush** — [doodad-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/doodad-brush.md):
   - Split `DoodadBrushApplyOps.cpp` out of `DoodadBrush.cpp` (493L).
   - Remove hardcoded `forcePlace = true` in all 3 callers, honor `Alt`/`Shift` for both `on_blocking` and `on_duplicate`, add `getTotalVariants()`/`getVariant(index)` + `supportsUnboundedVariation()`, non-mutating custom thickness modifier (`0.0f` omitted default), `RANDOMIZE_DOODADS` (default `false`), `DOODAD_BRUSH_ERASE_LIKE`, floor bounds clamping on composite `dz`, `WallBrush`-based duplicate-wall cleanup, batched erase reborder, and real assertions in `DoodadBorderSmoke.cpp:88-95`.
4. **Carpet & Table** — [carpet-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/carpet-brush.md), [table-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/table-brush.md):
   - Guard empty-plan item wipes on 518/853 carpets lacking `align="center"`, fix unknown `align` -> `Alone` and `chance="0"` -> `1u` handling, and add standalone `TableSmoke` CTest target.
5. **RawBrush P0-1** — [raw-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/raw-brush.md):
   - Sync `extra_->ground_brush_id` inside `Tile::addItem()` when replacing `ground_`, and finish remaining preview/picking/palette P1s.
6. **EraserBrush** — [eraser-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/eraser-brush.md):
   - Honor `getEraserLeaveUniqueItems()`, implement `Ctrl` super-undraw (`eraseGround_`), preserve flags, houses, exits, waypoints, creatures, spawns, and OTBM 5 `zone_ids` by default (matching Redux; update `BrushSmokeMainPart3.h:246-252` test expectation deliberately).

### Pre-Phase-2 Architecture Foundation — Map Format Profiles, Mapping Intent & Pluggable Zones

Prerequisite before Phase 2 entity/zone brushes (`creature-brush.md`, `spawn-brush.md`, `zone-brush.md`):

- **[map-format-and-zones-architecture.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/map-format-and-zones-architecture.md)** (Steps M1–M6):
  - Decouples `otbm_version` (`V1..V5`), `SpawnStorageMode` (`Unified` vs `SplitMonsterNpc`), and pluggable `ZoneSystemId` (`""`, `"canary"`, `"tfs"`, future structurally different 3rd systems) via `Domain::MapFormatProfile`.
  - Replaces hardcoded `is_v5` checks with `IZoneStore` / `IZoneDelta` / `IZoneClipboardPayload` / `ZoneOverlayPrimitive` and DI-injected `IO::ZoneCodecRegistry` + `IO::MapFormatDetector`, and fixes `SpawnXmlWriter` omitting `weight`/`alternatives` in `Unified` mode.
  - Adds strict session-wide **Workspace Mapping Intent** in `ClientVersionManager` (locked on first map, inherited by `NewMapDialog`/`Ctrl+N`, enforced by `checkMapCompatibility()`, reset on close-all / switch-client).
  - Steps M1–M4 are unblocked immediately; Step M5 awaits confirmation of the target TFS zone on-disk format.

### Phase 2 — Entity, House, Zone & Utility Completeness

1. **Creature & Spawn** — [creature-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/creature-brush.md), [spawn-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/spawn-brush.md):
   - Keep ImGui's unified `CreatureBrush` + `isNpc_` (preserving `setDirection()`!). Wire `is_npc` in all 3 callers, add `canDraw()` (blocking, PZ for monsters, spawn / `auto_create_spawn`), fix Spawn preview/commit radius sync, add click-drag rectangle placement, unify radius cap (`30`), fix chunk-wide creature count badge, and gate Canary `Spawn::Kind` / `npc_size` / `weight` strictly on `profile.usesSplitSpawns()`.
2. **House & HouseExit** — [house-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/house-brush.md), [house-exit-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/house-exit-brush.md):
   - Sync `House::tiles` on all mutations/undo/redo, roll back lazy `Domain::House` creation on undo, add undo/redo for `House::entry_position` & `previousTile`, handle shared exits across multiple houses, add `canDraw()` & blocking checks, and build House Palette + Edit House UI (`MenuBar.cpp:329-330`).
3. **Flag & Zone (Pluggable)** — [flag-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/flag-brush.md), [zone-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/zone-brush.md):
   - Add `FlagBrush::canDraw()` ground check; implement `BrushType::Zone` + `ZoneBrush`, `CanaryZoneStore` (absorbing `Domain::ZoneIndex` 8-connected DSU + auto-ID/unique-name/tile-stripping `removeZone`), `ZonePaletteWindow` (via `IZonePanelView`), generic `ZoneOverlay`, and `always_show_zones` / `show_zones` binding (`MenuBarTomlTests.cpp:115`).
4. **Waypoint & TownTemple (Hybrid)** — [waypoint-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/waypoint-brush.md), [town-temple-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/town-temple-brush.md):
   - Add Waypoint Palette UI + `renameWaypoint()` (backed by Phase 0 `waypoint_deltas` undo/redo).
   - Keep `EditTownsDialog` + fixed `TownPickController` (fix click bleed-through, occlusion/ground check, `Escape` handling, `town_deltas` undo/redo, dead `show_towns`, and convert footer `[Cancel] [Apply] [OK]` to Pattern A `[Apply] [OK] [Cancel]`).

### Phase 3 — Safe `data/` Sync, Polish & Full Validation

1. **[data-and-xml.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/data-and-xml.md) — Step 2 (Safe `data/` Sync)**:
   - Preserve all ImGui-native assets untouched (`data/fonts/`, `data/shaders/`, `data/background.jpg`, `data/hotkeys.toml`, `data/menubar.toml`, `data/mounts.xml`).
   - Repair `data/1271/` (43 missing files, excluding `conversion_report.json`), update `data/1098/palettes.xml`, and copy the 10 missing version dirs (`1010`, `1020`, `1021`, `1030`, `1031`, `1035`, `1041`, `1077`, `10100`, `1525-CrystalServer`, excluding `conversion_report.json`).
   - Surgically update `ImguiMapEditor/clients_templates.toml` (`15.25` -> `1525-CrystalServer`; verify official `12.86` & `10.x` transparency/signatures before modifying).
2. **[data-and-xml.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/data-and-xml.md) — Step 3 (`DataPacksXmlTests`)**:
   - Add headless `DataPacksXmlTests` validating all 37 bundled versions, `<metaitem>`, `border/@type="optional"`, duplicate brush merge, window `open=true`, `<friend id>`, nested `<alternate>`, `CreatureXmlReader` (`1525`), `ItemXmlReader` safety, `TilesetXmlReader` disambiguation, and ImGui-native asset presence.
3. **Remaining P1/P2 Polish & Doc Refresh**:
   - `[`/`]`/`+`/`-` size hotkeys & `formatShortcut()`, `Shift`-drag geometric draw shapes (`BrushDragShapes.cpp`), `Draw on floor below`, `BrushShape` & 7 size preset controls, `0..9` position bookmarks, `BrushDisplayIdentity` (`server_lookid` vs `lookid`), `BrushesPanel` Ground/Raw buttons, `All items` palette, and refresh stale parity docs + `AGENTS.md` (`clients_templates.json` -> `clients_templates.toml`).
   - Run full verification: `python tools/check_arch.py`, `python tools/generate_lookup_tables.py --check`, and `ctest --test-dir build-ninja -LE gl --output-on-failure` (plus `BrushSettingsTests` on GL-capable runners).

---

## 4. Cross-Cutting Consistency Notes & Watchlist

### Reconciled Cross-Plan Contracts

1. **Preview DI & Pure `AutoborderEngine::plan()`**: `AutoborderBrushPreviewProvider` receives non-owning `const Brushes::BrushRegistry*`, `const Services::ClientDataService*`, and live `modifiers` (+ cursor-locked `AltGroundReplaceState`). `AutoborderEngine::plan()` uses a local `std::mt19937` so `BrushRegistry::rng_` is never mutated inside `const`. `DoorBrush` gets its own read-only `DoorBrushPreviewProvider`.
2. **Doodad Variation/Rotation & `BrushCore` Ownership**: `brush-core.md` owns hotkey routing (`Z`/`X`, `Shift+Z`/`Shift+X`, per-brush variation memory; `Ctrl+Space` / `refreshPreviewOnly()` was later removed per user feedback). `DoodadBrush` owns `activeVariation_`, XML `thickness_`, and exposes **both** `getTotalVariants()`/`getVariant(index)` (bounded single-alt / non-scatter cycling) **and** `supportsUnboundedVariation()` (scatter seed cycling without breaking `alternatives_` bounds). `randomize_doodads` defaults to `false` (matching Redux `source/app/settings.cpp:492`).
3. **`data/` Directory Count & Config Filename Normalization**: ImGui ships **27** client version directories (26 complete + truncated `1271`, plus `fonts/` and `shaders/` = 29 directories total). Redux ships **37** client version directories (plus `__pycache__/` = 38 directories total). (Note: `creature-brush.md` cites 29 vs 38 total dirs; `ground-brush.md` refers to `data-and-xml.md` as `data-sync`.) Active client config file is `ImguiMapEditor/clients_templates.toml` (not `.json`).
4. **Shared `Domain`/`History`/`IO`/`Clipboard` Boundaries**: Coordinate `HistoryEntry` metadata deltas (`waypoint`, `town`, `house_exit`, `House::tiles`), OTBM 5 Creature/Spawn schema, `ClipboardService`/`MapEditingService` flags+zones, `EraserBrush` preservation contract, `WallBrush`/`WallDecoration`/`Door` shared helpers, and `createTypedItem()` `std::optional<uint16_t> subtype = std::nullopt` in single PRs rather than duplicate per-brush patches.

### 500-Line File-Size Watchlist (`python tools/check_arch.py`)

Do NOT grow these files past 500 lines — split new helpers into dedicated `*Ops.cpp` / `*Cases.cpp` / `*Shapes.cpp` files registered explicitly in `ImguiMapEditor/CMakeLists.txt`:

| File | Current Lines | Planned Extraction |
| --- | ---: | --- |
| `Brushes/Types/DoodadBrush.cpp` | 493 | `DoodadBrushApplyOps.cpp` |
| `Controllers/MapInputController.cpp` | 487 | Delegate flood fill / drag shapes to `Brushes/` |
| `Brushes/BrushController.h` | 485 | Keep additions minimal; move inline getters to `.cpp` |
| `Brushes/Types/GroundBrush.cpp` | 484 | Keep edits surgical |
| `Rendering/Tile/TileRenderer.cpp` | 475 | Avoid growth during overlay work |
| `Brushes/Types/GroundBorderUpdater.cpp` | 474 | `GroundSpecificCases.cpp` |
| `Domain/ChunkedMap.cpp` | 468 | Extract zone/metadata helpers if needed |
| `UI/Dialogs/EditTownsDialog.cpp` | 459 | Keep Pattern A footer fix minimal |
| `Presentation/Overlays/PreviewOverlay.cpp` | 446 | Add new overlays in `OverlayManager` |
| `Brushes/BrushRegistry.cpp` | 442 | Keep merge logic in `BrushXmlReader` |
| `Brushes/BrushStroke.cpp` | 439 | `BrushDragShapes.cpp`, `BrushFloodFill.cpp` |
| `Services/BrushSettingsService.cpp` | 428 | Watch additions across doodad/door/spawn/core plans |
| `Brushes/Types/WallBrush.cpp` | 421 | Keep edits minimal (~10 lines) |

---

## 5. ImGui Architectural Strengths to Protect Across All Phases

Every execution PR must preserve these superior ImGui invariants (from `AGENTS.md`):

- **Zero globals or singletons**: never port Redux `g_gui`, `g_brushes`, `g_settings`, `g_doodad_preview`, `g_autoborder_preview`, `g_creatures`, `g_materials`, or `g_hotkeys`. Keep constructor / `Context` struct DI everywhere.
- **Pure plan-then-apply & deterministic `PreviewService`**: `AutoborderEngine::plan()` and `DoodadPlacementPlanner::buildPlan()` stay side-effect-free (no `ChunkedMap` mutation, no `BrushRegistry::rng_` mutation, no `const_cast` `markChanged()`). Commit reads `PreviewService::getCurrentSeed()`.
- **Single source of truth for item metadata**: `IO/ItemXmlReader` emits pure `XmlItemFragment`s; `Services::ItemDefinitionResolver` remains the sole merger into `Domain::ItemDefinitionStore`.
- **Unified `CreatureBrush` + `isNpc_`**: keep `setDirection()` intact instead of copying Redux's split `MonsterBrush`/`NpcBrush` regression.
- **Hybrid `EditTownsDialog` + `TownPickController`**: fix pick UX and add undo/redo rather than inventing an unnecessary `BrushType::TownTemple`.
- **ImGui-only strengths**: unbiased `WeightedSelection::select()`, weighted multi-variant `BorderBlock` edges, `PlaceholderBrush`, Bresenham stroke interpolation, 19-mode smart pick, `WallBrush` double-archway alternation & door preservation on rebuild, `WallBrush::forEachDoorTogglePair` in-game preview integration, working `remove_optional_border`, `Tile` `ownerBrushId` disambiguation, and LZ4-compressed `HistoryManager` undo/redo.
- **Strict layer boundaries & tooling**: `Rendering` stays 100% ImGui-free; `IO` has zero `Services` references; `Services` stays UI/Rendering-free; generated `*LookupTable.inc` files stay generator-owned (`tools/generate_lookup_tables.py --check`); all new `.cpp` files are registered explicitly in `ImguiMapEditor/CMakeLists.txt`; every new test uses standalone throw-on-failure `require(...)` registered via `add_tme_test(...)`.
