# WallDecorationBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Parity Verdict: Partial**

- Single-click placement of `WallDecorationBrush` onto a base wall or door works (matching alignment and door type/open state), `undraw()` removes owned decorations, and base `WallBrush::rebuildTile()` keeps and realigns consecutive decorations stacked above a wall.
- Three **P0** bugs severely break runtime usability: **dragging** a `WallDecorationBrush` calls `deco->rebuildAround()` and overwrites the base wall with the decoration item; **Borderize Selection / Move-Borderize** calls `deco->rebuildTile()` with the same base-wall overwrite; and **`AutoborderEngine`** rejects `BrushType::WallDecoration`, producing **zero hover preview tiles** when auto-border is ON.
- Additional **P1** gaps include missing context-sensitive hover alignment (`getPlacementItemId(tile)`), unconditional `connectsTo()` coupling between unrelated walls, missing `lockDoors` preference wiring plus the inherited `selectDoorItem()` lock-rank bug, unnecessary `map.markChanged()` on no-op `draw()`/`undraw()`, and erasing decorations when a door lacks a matching decoration variant.

### 2. How It Works in RME Redux

- **Class & loading**: `WallDecorationBrush : public WallBrush` (`source/brushes/wall/wall_brush.h:74-83`) inherits all `WallBrush` fields, `load()`, `undraw()`, `hasWall()`, `findAlignmentForItem()`, `getRelatedItems()`, `canSmear()` (`false`), and `canDrag()` (`true`). Instantiated in `source/brushes/brush.cpp:143` for `type="wall decoration"`.
- **Placement (`WallDecorationBrush::draw`)**: `source/brushes/wall/wall_brush.cpp:206-295`. Reads `bool prefLocked = g_gui.HasDoorLocked()` (line `211`), calls `TileOperations::cleanWalls(tile, this)` (line `213`), then iterates `tile->items`: skips borders (`216-219`), finds `item->isWall()` excluding other `WallDecorationBrush` items (`221-230`), reads `item->getWallAlignment()` (`233`).
  - If the base item is a brush door (`238-275`), matches `dt.type == doortype`, prefers `IsOpen == open && (open || dt.locked == prefLocked)`, falls back to first close match (`discarded_id`), else skips.
  - If normal wall (`276-284`), calls `items.getRandomWallId(wall_alignment)`, else skips.
  - Inserts the decoration directly above the base wall (`++iter; iter = tile->items.insert(iter, std::move(deco_item));`, lines `290-291`).
- **Base wall rebuild interaction**: `WallBorderCalculator::doWalls()` (`source/brushes/wall/wall_border_calculator.cpp:64-68`) passes standalone `WallDecorationBrush` items through without treating them as base walls. When rebuilding a base wall, consecutive `WallDecorationBrush` items above it are realigned to `bt` (or erased if `getRandomWallId(bt) == 0`, lines `110-138, 175-197`), preserving selection flags. `hasMatchingWallBrushAtTile()` (`lines 16-34`) does **not** give `WallDecorationBrush` special wildcard connectivity — only `wb == wall_brush` or explicit `friendOf`.
- **Door interaction**: `DoorBrush::draw()` (`source/brushes/door/door_brush.cpp:237-284`) walks consecutive `WallDecorationBrush` items above the transformed door, swaps each to the matching `(doortype, open, prefLocked)` decoration variant if found, and leaves the decoration intact if no matching door variant exists (`lines 277-279`).
- **Hover preview**: `WallBrush::getPlacementItemId(const Tile* tile)` (`source/brushes/wall/wall_brush.cpp:296-330`) special-cases `this->is<WallDecorationBrush>()` (lines `297-313`): finds the first non-decoration wall on the hovered tile and returns the first decoration item matching that wall's alignment. Called from `BrushOverlayDrawer` (`source/rendering/drawers/overlays/brush_overlay_drawer.cpp:531-535`).
- **Drag handling**: Because `WallDecorationBrush` subclasses `WallBrush`, `DrawingController` (`source/rendering/ui/drawing_controller.cpp:67-100, 310-325`) routes it through wall outline/perimeter logic; `drawWall()` (`source/editor/operations/draw_operations.cpp:285-294`) calls `TileOperations::wallize()` — which skips `WallDecorationBrush` items at line `64` and realigns the *base wall's* brush, never calling `deco->rebuildTile()`.

### 3. How It Works in Tibia ImGui

- **Class & loading**: `WallDecorationBrush final : public WallBrush` (`ImguiMapEditor/Brushes/Types/WallDecorationBrush.h:8-16`) overrides only `getType()`, `draw()`, and `undraw()`. Loaded by `BrushXmlReader::parseWallDecorationBrush()` -> `parseWallLikeBrush<WallDecorationBrush>()` (`IO/BrushXmlReaderTypes.cpp:103-109`, `IO/BrushXmlReaderHelpers.h:205-291`).
- **Placement (`WallDecorationBrush::draw`)**: `ImguiMapEditor/Brushes/Types/WallDecorationBrush.cpp:9-54`. Removes items owned by `this` (`line 15`), iterates tile items, resolves `baseBrush = WallBrush::resolveWallBrushForItem(*item, getBrushRegistry())` (`line 23`), skips nulls and `WallDecoration` items (`lines 24-26`), gets `alignment = baseBrush->getAlignmentForItem(item->getServerId())` (`line 28`).
  - If `baseBrush->findDoorForItem(id)` exists (`lines 34-41`), calls `getDoorItemForAlign(*alignment, door->type, door->isOpen, door->isLocked)` (ignores `ctx.brushSettings->getLockDoors()`).
  - Else calls `getWallItemForAlign(*alignment)` (`line 43`).
  - Inserts decoration at `index + 1` (`tile->insertItem`, which marks tile dirty at `Domain/Tile.cpp:207`) and increments `index` (`lines 50-51`). Calls `map.markChanged()` unconditionally (`line 53`).
- **`undraw()`**: `WallDecorationBrush.cpp:56-63` calls `tile->removeItemsIf([this](...) { return ownsItem(item); })` and unconditionally calls `map.markChanged()`.
- **Autoborder & stroke path (BROKEN)**:
  - `WallResolver::canResolve()` (`Services/Autoborder/AutoborderEngine.cpp:101-103`) checks `intent.brush->getType() == BrushType::Wall` only, so `WallDecorationBrush` returns `PlannedMutationResult::Unsupported`.
  - Single-click `BrushController::applyBrush()` -> `paintRecordedPositions()` (`Brushes/BrushStroke.cpp:278-284`) calls `paintTileDirect()` with no `rebuildAround()`, so single-click happens to work.
  - **Drag** `BrushController::continueWallLikeStroke()` (`Brushes/BrushStrokeModes.cpp:169-187`) falls into `Unsupported`, calls `paintTileDirect()`, and then executes `if (auto *wallBrush = dynamic_cast<const WallBrush *>(currentBrush_)) wallBrush->rebuildAround(*map_, p);` (`lines 181-183`). Because `WallDecorationBrush` inherits `WallBrush`, `deco->rebuildTile()` runs with `this = deco`, matches the base wall via `connectsTo()` (`WallBrushRebuild.cpp:187-189`), and **overwrites the base wall's `serverId` and `ownerBrushId` with the decoration item**.
  - **Selection Borderize** `SelectionActions::borderizeTiles()` (`Application/Selection/SelectionActions.cpp:115-118, 196-198`) runs the same unchecked `dynamic_cast<const Brushes::WallBrush*>`, overwriting base walls on any borderized tile carrying a decoration.
- **Preview path (BROKEN)**: `BrushPreviewFactory::createProvider()` (`Services/Preview/BrushPreviewFactory.cpp:94-98`) matches `dynamic_cast<const WallBrush*>(brush)` and creates `AutoborderBrushPreviewProvider`. When `auto_border == true`, `AutoborderBrushPreviewProvider::buildPreview()` calls `engine_.plan(*map_, intent)` (`AutoborderBrushPreviewProvider.cpp:165`), which returns `{}` (zero preview tiles). When `auto_border == false`, it calls `WallDecorationBrush::draw()` on a `tempTile` with `const_cast<ChunkedMap&>(*map_)` (`line 153`), calling `map.markChanged()` on the live map and omitting `brushRegistry`.
- **Base wall rebuild interaction**: `WallBrush::updateConsecutiveDecorations()` (`WallBrush.cpp:39-91`) updates consecutive `WallDecoration` items stacked above a rebuilt base wall or door. In `WallBrush::rebuildTile()` (`WallBrushRebuild.cpp:147-164`), if `currentDoorType != DoorType::Undefined` and `decorationBrush.getDoorItemForAlign(...)` returns `std::nullopt`, the lambda returns `0` and the decoration is **removed** (`WallBrush.cpp:82-89`).
- **Context picking**: `matchesBrushType()` (`Brushes/BrushResolutionInternal.h:25-28`) treats `WallDecoration` as `BrushType::Wall` for `BrushPickMode::Wall` and `Smart` picking (`BrushResolutionDispatch.cpp:211-228`).

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| Single-click draw onto aligned base wall | `wall_brush.cpp:206-295` | `WallDecorationBrush.cpp:9-54` | Full | — |
| Single-click draw onto door/window matching type & open state | `wall_brush.cpp:238-275` | `WallDecorationBrush.cpp:34-41` | Full | — |
| `undraw()` removes owned decorations only | `wall_brush.cpp:39-41` | `WallDecorationBrush.cpp:56-63` | Full | — |
| Base wall rebuild updates consecutive stacked decorations | `wall_border_calculator.cpp:110-138,175-197` | `WallBrush.cpp:39-91`, `WallBrushRebuild.cpp:147-164` | Full | — |
| Drag-painting preserves base wall (does not run `deco->rebuildAround`) | `wall_border_calculator.cpp:64-68` skips deco | `BrushStrokeModes.cpp:181-183` overwrites base wall | Broken | P0 |
| Borderize Selection / Move-Borderize preserves base wall | `wall_border_calculator.cpp:64-68` skips deco | `SelectionActions.cpp:115-118,196-198` overwrites base wall | Broken | P0 |
| Hover preview active with auto-border ON | `brush_overlay_drawer.cpp:531-535` | `AutoborderEngine.cpp:102` rejects `WallDecoration` -> 0 tiles | Broken | P0 |
| Context-sensitive hover alignment to hovered tile's wall/door | `wall_brush.cpp:296-330` | Not implemented | Missing | P1 |
| Connection isolation from unrelated walls | `wall_border_calculator.cpp:22-30` (explicit `friendOf`) | `WallBrushRebuild.cpp:187-189` unconditionally `true` | Broken | P1 |
| Door lock preference on placement | `wall_brush.cpp:211,256` (`HasDoorLocked()`) | Uses `door->isLocked` only + `selectDoorItem()` rank bug (`WallBrushDoor.cpp:328-330`) | Broken | P1 |
| No-op `draw()` / `undraw()` avoids `map.markChanged()` | Handled via action queue change check | Unconditional `map.markChanged()` (`WallDecorationBrush.cpp:53,62`) | Partial | P1 |
| Door with no matching decoration variant preserves deco | `door_brush.cpp:277-279` keeps item | `WallBrushRebuild.cpp:151-160` + `WallBrush.cpp:82-89` deletes deco | Partial | P1 |
| `ALT` variant swap on base wall updates stacked decos | Does not update decos (`wall_brush.cpp:66-69`) | Does not update decos (`WallBrush.cpp:159-164`) | Full (both skip) | — |
| `Autoborder` preview/commit const-safety (no live `markChanged`) | Buffer map | `AutoborderBrushPreviewProvider.cpp:153` `const_cast` on live `map_` | Broken | P0/P1 (tracked in Step 2) |
| Dedicated automated tests (drag, borderize, preview, door-on-deco, `undraw`) | Manual / GUI | Only single-click `applyBrush` (`AutoborderSmoke.cpp:299-311`) | Missing | P2 |
| Clean API boundary (prevent `WallBrush` misuse on deco) | `is<WallDecorationBrush>()` guards | Public `WallBrush` inheritance w/o type guards (`WallDecorationBrush.h:8`) | Fragile | P2 |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Clean `final` override & single-responsibility split**: `WallDecorationBrush.cpp` is 65 focused lines reusing `WallBrush`'s item/door tables and `BrushRegistry` lookup with zero globals (`g_gui`, `g_item_definitions`).
- **Redirect-aware lookups**: `getWallItemForAlign()` and `getDoorItemForAlign()` follow `visitWallRedirectChain()`, whereas Redux `WallDecorationBrush::draw()` (`wall_brush.cpp:245,278`) only queries `this->items` directly.
- **Preserves `door->isLocked` when copying an existing door's state**: `WallDecorationBrush.cpp:36-38` respects the placed base door's lock state rather than blindly overriding it with a global toggle (keep this as primary, using `ctx.brushSettings->getLockDoors()` only as tie-breaker/fallback).
- **Plan-then-apply architecture readiness**: Once `WallDecorationResolver` is added to `AutoborderEngine`, hover preview, single-click, drag, and atomic `HistoryManager` undo/redo automatically share one pure planning path.

### 6. What Redux Does Better & Missing Parity Features / Bugs

#### P0 — Critical Correctness Bugs
1. **Dragging `WallDecorationBrush` overwrites the base wall with the decoration** (`ImguiMapEditor/Brushes/BrushStrokeModes.cpp:169-186`, `WallBrushRebuild.cpp:41-44, 144-145, 187-189`): `AutoborderEngine` returns `Unsupported` for `BrushType::WallDecoration` (`AutoborderEngine.cpp:102`), so `continueWallLikeStroke()` falls back to `paintTileDirect()` and then calls `dynamic_cast<const WallBrush*>(currentBrush_)->rebuildAround(*map_, p)`. Because `WallDecorationBrush` inherits `WallBrush`, `rebuildTile()` matches the base wall via `connectsTo()` and replaces its `serverId` and `ownerBrushId` with the decoration.
2. **Borderize Selection / Move-Borderize overwrites the base wall with the decoration** (`ImguiMapEditor/Application/Selection/SelectionActions.cpp:115-118, 196-198`): `collectAlignedBrushesOnTile()` matches `WallDecorationBrush` via `dynamic_cast<const Brushes::WallBrush*>` and invokes `deco->rebuildTile(map, pos)`, destroying the base wall on any borderized tile with a decoration.
3. **Zero hover preview when auto-border is ON** (`ImguiMapEditor/Services/Autoborder/AutoborderEngine.cpp:102`, `Services/Preview/BrushPreviewFactory.cpp:94-98`, `Services/Preview/AutoborderBrushPreviewProvider.cpp:165`): `WallDecorationBrush` is routed to `AutoborderBrushPreviewProvider`, which calls `engine_.plan(*map_, intent)` and gets `{}` because `WallResolver::canResolve()` accepts `BrushType::Wall` only.

#### P1 — High-Impact Parity Gaps & Bugs
1. **Missing context-sensitive hover alignment preview**: Redux `WallBrush::getPlacementItemId(const Tile*)` (`wall_brush.cpp:296-313`, `brush_overlay_drawer.cpp:531-535`) aligns the ghost decoration to the hovered tile's base wall. ImGui lacks this (and when `auto_border == false`, `AutoborderBrushPreviewProvider.cpp:153` `const_cast`-calls `map.markChanged()` on the live map).
2. **Unconditional `connectsTo()` breaks unrelated wall isolation** (`WallBrushRebuild.cpp:187-189`): any tile holding a `WallDecorationBrush` causes unrelated walls (e.g., `stone wall` and `brick wall`) to connect to each other. Redux checks `wb == wall_brush` or explicit `friendOf` (`wall_border_calculator.cpp:22-30`).
3. **Door lock-preference gap & inherited rank bug** (`WallDecorationBrush.cpp:34-39`, `WallBrushDoor.cpp:328-330`): `WallDecorationBrush::draw()` never inspects `ctx.brushSettings->getLockDoors()`, and `WallBrush::selectDoorItem()` ranks locked and unlocked doors equally (rank `3`) when `preferLocked == false`.
4. **Unconditional `map.markChanged()` on no-op `draw()` / `undraw()`** (`WallDecorationBrush.cpp:53, 62`): clicking empty ground (no base wall) or erasing a tile with no owned decoration still marks the map dirty.
5. **Decoration deletion when door lacks decoration variant** (`WallBrushRebuild.cpp:147-164` + `WallBrush.cpp:82-89`): rebuilding a base wall carrying a `normal` door with `mossy wall` (which only defines `any window`) returns `0` and erases the decoration. Redux `DoorBrush::draw()` (`door_brush.cpp:277-279`) leaves unmatched decorations intact (note: Redux `wall_border_calculator.cpp:178-189` does erase unmatched decorations on non-door alignment changes; keeping unmatched decorations on door changes matches `DoorBrush::draw()`).

#### P2 — Cleanup, Fragility & Test Debt
1. **Insufficient test coverage**: `AutoborderSmoke.cpp:299-311` only calls single-click `applyBrush()` and checks `countOwnedItems > 0` — never drag-painting, borderize selection, preview with auto-border ON, `undraw()`, or door-on-decorated-wall.
2. **Fragile `WallBrush` inheritance**: `WallDecorationBrush.h:8` exposes `placeWallTile()` / `rebuildTile()` / `rebuildAround()` publicly, enabling accidental `dynamic_cast<WallBrush*>` bugs across callers.
3. **Minor cleanup**: redundant `dynamic_cast<const WallBrush*>(itemBrush)` at `WallBrush.cpp:66` (`itemBrush` is already `const WallBrush*`); missing explicit `if (itemBrush->getType() == BrushType::WallDecoration)` guard inside `WallBrush::rebuildTile()` and `WallBrush::rebuildAround()` as defense-in-depth.
4. **XML metadata noise**: `green fungi` and `mossy wall` carry unused doodad attribute `on_blocking="true"` (`data/1098/brushes/brushes.xml:7644, 7662`).

#### Intentional Divergences — ImGui Better
- Redirect-aware `getWallItemForAlign()` / `getDoorItemForAlign()` lookup (vs Redux direct `this->items` lookup).
- Preferring the existing base door's `isLocked` state when matching a decoration door, falling back to `ctx.brushSettings->getLockDoors()`.

#### Audit Corrections to Existing Docs
- `docs/wall-brush-rme-parity-report.md` §2 cites `WallBrushSmoke::requireRedirectsAndHateFlags()` as verifying `mossy wall` redirect friends — verified **false**: `mossy wall` has zero `<friend>` nodes in `data/1098/brushes/brushes.xml:7662-7679`; that test only passes because of the P1 `connectsTo()` wildcard bug.

### 7. Related `data/` & XML Findings

Scan across all **26** ImGui and **37** Redux `data/*/brushes/*.xml` files:

| Brush / Version | Alignments | `<door>` entries | `<friend>` / `redirect` | Notable XML quirks |
| --- | --- | --- | --- | --- |
| `plant wall` (`1098:2700-2726`, `810`–`1330`, Redux `1010`–`1271`; **absent in Redux `1525-CrystalServer`**) | `horizontal`, `vertical`, `corner`, `pole` (4 of 17) | `H`: `6236` archway, `6234` any door, `6236` any window; `V`: `6237` archway, `6235` any door, `6237` any window (`open="false"`) | None | Double-registers `6236`/`6237` as both `archway` and `any window` (`try_emplace` keeps `archway` only); `chance="0"` variants `6241/6247/6243/6245/6244/6246/6248` |
| `green fungi` (`1098:7644-7661`, all versions except `760`/`800`) | `horizontal`, `vertical`, `corner`, `pole` | `H`: `1924` any window; `V`: `1930` any window (`open="false"`) | None | Unused doodad attribute `on_blocking="true"`; no `normal`/`locked`/`quest`/`magic`/`archway` door entries |
| `mossy wall` (`1098:7662-7679`, all versions except `760`/`800`) | `horizontal`, `vertical`, `corner`, `pole` | `H`: `1941` any window; `V`: `1944` any window (`open="false"`) | None | Unused doodad attribute `on_blocking="true"`; `chance="0"` variants `1934/1938`; no non-window door entries |
| `760` & `800` | 0 `wall decoration` brushes | — | — | Not defined in 7.60/8.00 XML (7.40 has 2: `green fungi`, `mossy wall`) |
| `1271` | ImGui lacks `data/1271/brushes/brushes.xml` | — | — | Redux has `data/1271/brushes/brushes.xml` with 3 decorations |

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**: Fix all 3 P0 bugs (drag overwrite, borderize overwrite, missing auto-border preview) by introducing a pure `WallDecorationResolver` in `AutoborderEngine` and guarding all `WallBrush`-typed dispatch sites against `BrushType::WallDecoration`; enable context-sensitive hover alignment preview matching the hovered tile's wall/door; fix `markChanged()` no-op behavior, lock-door fallback, and door-variant-missing decoration preservation; add comprehensive smoke tests.
- **Non-Goals**: Do NOT change `WallDecorationBrush` XML format or copy Redux's `on_blocking` attribute into wall loaders. Do NOT refactor `WallDecorationBrush` away from `WallBrush` inheritance in the same commit unless desired as a follow-up (guards + `WallDecorationResolver` + `final` are sufficient and minimal-risk).

### 2. Cross-Plan Dependencies

- **`wall-brush.md` (must coordinate / land together)**:
  - Removing unconditional `WallDecoration` match from `WallBrush::connectsTo()` (`WallBrushRebuild.cpp:187-189`) depends on fixing `WallBrushSmoke::requireRedirectsAndHateFlags()` (which falsely relied on `mossy wall`).
  - `WallBrush::selectDoorItem()` lock-rank fix (`WallBrushDoor.cpp:328-330`) directly fixes `WallDecorationBrush`'s door-lock selection.
  - `AutoborderBrushPreviewProvider` passing `brushRegistry`/`clientData`/`ownerBrushId` and using a scratch `ChunkedMap` clone (instead of `const_cast`) is shared with `WallDecorationBrush` preview.
- **Selection / Borderize**: `Application/Selection/SelectionActions.cpp:115-118` must exclude `BrushType::WallDecoration` alongside `BrushStrokeModes.cpp:181-183`.

### 3. Architecture & Layer Compliance

- Pure domain/service separation per `AGENTS.md`: `WallDecorationResolver` lives in `Services/Autoborder/AutoborderEngine.cpp` (or split into `Services/Autoborder/WallDecorationResolver.h/.cpp` registered in `ImguiMapEditor/CMakeLists.txt` if `AutoborderEngine.cpp` would exceed 500 lines — currently 356L, so adding ~45L stays comfortably under 500L).
- No `Services → UI/Rendering`, no globals, explicit `DrawContext` injection, atomic `HistoryManager` undo/redo through `applyPlannedIntentWithHistory()`.
- Zero changes to `Services/Brushes/WallLookupTable.inc`.

### 4. Ordered Implementation Steps

1. **Add defense-in-depth guard inside `WallBrush::rebuildTile()` and `rebuildAround()`** (`ImguiMapEditor/Brushes/Types/WallBrushRebuild.cpp`, `WallBrush.cpp`):
   - At top of `WallBrush::rebuildTile()` (`WallBrushRebuild.cpp:22`): `if (getType() == BrushType::WallDecoration) return;` (also guard `rebuildAround()` / `rebuildTiles()` / `rebuildNeighbors()` in `WallBrush.cpp:278-305`).
   - Ensures no caller can ever corrupt a base wall through a `WallDecorationBrush*` cast as `WallBrush*`.
2. **Exclude `BrushType::WallDecoration` from `WallBrush` dispatch sites**:
   - `ImguiMapEditor/Brushes/BrushStrokeModes.cpp:181-183`: change guard to `if (auto *wallBrush = dynamic_cast<const WallBrush *>(currentBrush_); wallBrush && wallBrush->getType() == BrushType::Wall)`.
   - `ImguiMapEditor/Application/Selection/SelectionActions.cpp:115-118`: change guard to `if (const auto *wb = dynamic_cast<const Brushes::WallBrush *>(brush); wb && wb->getType() == Brushes::BrushType::Wall)`.
3. **Add `WallDecorationResolver` to `AutoborderEngine`** (`ImguiMapEditor/Services/Autoborder/AutoborderEngine.cpp`):
   - Register `WallDecorationResolver` *before* or alongside `WallResolver` (`lines 294-299`).
   - `canResolve(intent)`: `intent.brush && intent.brush->getType() == BrushType::WallDecoration`.
   - `expandAffectedPositions(intent)`: return `Utils::dedupeAndSortPositions(intent.positions)` (radius 0 — decorations never alter neighbor wall alignments!).
   - `applyIntent(scratchMap, sourceMap, intent)`:
     - On `PlacementMode::Draw`: only call `getOrCloneTile(scratchMap, sourceMap, pos)` (do NOT `getOrCreateTile` on empty void — decorations require an existing base wall!). If `tile != nullptr`, call `decoBrush->applyToTile(*tile, intent.context)`.
     - On `PlacementMode::Erase`: if `tile != nullptr`, call `decoBrush->removeFromTile(*tile)`.
   - `resolve(...)`: no-op (base wall already has its alignment; do NOT call `rebuildTiles`!).
   - Result: hover preview (`AutoborderBrushPreviewProvider`), single-click, drag, and `HistoryManager` undo/redo all share one pure plan-then-apply path and automatically produce **context-sensitive alignment preview** on hovered walls/doors when `auto_border == true`!
4. **Refactor `WallDecorationBrush` pure tile operations + no-op dirty guard** (`ImguiMapEditor/Brushes/Types/WallDecorationBrush.h/.cpp`):
   - Add `bool applyToTile(Domain::Tile &tile, const DrawContext &ctx) const;` and `bool removeFromTile(Domain::Tile &tile) const;` (declared on `WallDecorationBrush`, keeping `draw()`/`undraw()` delegating to them and calling `map.markChanged()` **only** when `true` is returned).
   - In `applyToTile()`:
     - Remove existing items owned by `this` first only when a matching base wall/door exists (if owned decoration is orphaned with no base wall, remove it and return `true`; if neither base wall nor owned decoration exists, return `false`).
     - Match base wall via `WallBrush::resolveWallBrushForItem()` excluding `BrushType::WallDecoration`.
     - For door base items: pass `door->isLocked` directly to `getDoorItemForAlign(*alignment, door->type, door->isOpen, door->isLocked)` (preserving the placed base door's lock state; relies on the fixed `selectDoorItem()` rank in `wall-brush.md` Step 1).
     - Only insert & return `true` when `decorationId != 0`.
   - Override `uint16_t getPreviewItemId() const override;` to return the first non-zero alignment item (fallback `lookId_`).
5. **Fix `WallBrush::updateConsecutiveDecorations()` door-missing preservation & cleanup** (`ImguiMapEditor/Brushes/Types/WallBrush.cpp:39-91`, `WallBrushRebuild.cpp:147-164`):
   - Distinguish `keep` vs `remove` from the resolver callback (e.g. return `std::optional<uint16_t>`: `std::nullopt` = keep existing item unchanged, `0` = remove, `> 0` = replace).
   - In `WallBrushRebuild.cpp:151-161`: when `currentDoorType != DoorType::Undefined` and `decorationBrush.getDoorItemForAlign(...)` returns `std::nullopt`, return `std::nullopt` (leave the decoration intact, matching Redux `DoorBrush::draw()` `door_brush.cpp:277-279`). On normal wall alignment changes (`line 163`), continue returning `0` when missing so mismatched wall shapes aren't left dangling.
   - Remove redundant `dynamic_cast<const WallBrush*>(itemBrush)` at `WallBrush.cpp:66`.
6. **Ensure `AutoborderBrushPreviewProvider` passes `registry`/`clientData`/`ownerBrushId` & avoids `const_cast` mutation** (shared with `wall-brush.md` Step 5):
   - When `auto_border == false`, clone `tempTile` into a local scratch `ChunkedMap` and invoke `decoBrush->applyToTile(tempTile, intent.context)` (never `map.markChanged()` on live `map_`).

### 5. Data / XML Updates

- Optional hygiene (coordinate with XML task, do not block C++ fixes):
  1. Remove unused `on_blocking="true"` from `green fungi` (`data/1098/brushes/brushes.xml:7644`) and `mossy wall` (`line 7662`) and matching version files.
  2. Investigate whether `plant wall` IDs `6236`/`6237` (`lines 2705-2707, 2713-2715`) should remain dual-registered or split; currently `try_emplace` silently keeps `archway`.
  3. Confirm whether Redux `1525-CrystalServer`'s omission of `plant wall` is intentional before any future data sync.

### 6. Verification & Test Plan

- **Architecture guard**: `python tools/check_arch.py`
- **Build & CTest targets**:
  - `.\tools\build.ps1 TibiaMapEditorCore`
  - `.\tools\build.ps1 AutoborderSmoke -Test`
  - `.\tools\build.ps1 WallBrushSmoke -Test`
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 SelectionEditRoundTripTests -Test`
  - `ctest --test-dir build-ninja -LE gl --output-on-failure`
- **Concrete `require(...)` cases to add in `Tests/AutoborderSmoke.cpp` (and/or `Tests/WallBrushSmoke.cpp`)**:
  1. **Drag preserves base wall**: place `stone wall` along `(140,20,7)..(142,20,7)`, drag `mossy wall` across them with `beginStroke()`/`continueStroke()`/`endStroke()`; assert every tile STILL contains its `stone wall` item with `ownerBrushId == stoneWallId` AND a `mossy wall` item stacked immediately after it (index `+ 1`).
  2. **Borderize Selection preserves base wall**: call `SelectionActions::borderizeTiles()` on a tile containing `[stoneWall, mossyWall]`; assert `stoneWall` is intact and not replaced by `mossyWall`.
  3. **Preview with auto-border ON**: create `AutoborderBrushPreviewProvider(mossyWall, &settings, &map, &registry)` over a horizontal `stone wall` and over a vertical `stone wall`; assert `!tiles.empty()`, horizontal returns `1933`/`1934`, vertical returns `1937`/`1938`, and empty ground returns `0` preview items.
  4. **Preview does not dirty live map**: record `map.getRevision()` / dirty state before hover preview with `auto_border == false` and `auto_border == true`; assert unchanged.
  5. **No-op `draw()` / `undraw()`**: `mossyWall->draw(map, emptyTile, ctx)` and `undraw(map, tileWithoutDeco)` return `false` from `applyToTile`/`removeFromTile` and leave map revision unchanged.
  6. **Door-missing preservation**: place `stone wall` + `normal` door (`6253`) + `mossy wall` decoration; rebuild neighboring wall; assert `mossy wall` item is still present on the door tile (not deleted).
  7. **`WallDecoration` `undraw()` & undo/redo**: `eraseBrush()` removes only `mossy wall`, keeping `stone wall`; `history.undo()` restores both, `history.redo()` removes only `mossy wall`.
  8. **Unrelated wall isolation**: `stone wall` at `(150,20,7)` and `brick wall` + `mossy wall` at `(151,20,7)`; rebuild `(150,20,7)` and assert `stone wall` resolves to `WallAlign::Pole` (not `WestEnd`).
  9. **Defense-in-depth `rebuildTile()`**: calling `mossyWall->rebuildTile(map, pos)` directly on a `[stoneWall, mossyWall]` tile is a strict no-op.

### 7. Definition of Done

- [ ] Dragging `WallDecorationBrush` never overwrites or re-owns the base wall.
- [ ] `SelectionActions::borderizeTiles()` never overwrites or re-owns the base wall when a decoration is present.
- [ ] `WallDecorationBrush::rebuildTile()` / `rebuildAround()` guard returns early for `BrushType::WallDecoration`.
- [ ] `WallDecorationResolver` registered in `AutoborderEngine`; hover preview aligns to hovered horizontal/vertical/corner/pole walls and doors with `auto_border == true`.
- [ ] `WallBrush::connectsTo()` no longer unconditionally returns `true` for `WallDecorationBrush`.
- [ ] `applyToTile()` / `removeFromTile()` avoid calling `map.markChanged()` on no-ops; preview never `const_cast`-mutates live `map_`.
- [ ] `updateConsecutiveDecorations()` preserves stacked decorations when a base door type has no matching decoration variant.
- [ ] All 9 new `require(...)` tests pass; `python tools/check_arch.py` exits 0; `AutoborderSmoke`, `WallBrushSmoke`, `BrushSmoke`, `SelectionEditRoundTripTests`, and `ctest --test-dir build-ninja -LE gl --output-on-failure` pass.
