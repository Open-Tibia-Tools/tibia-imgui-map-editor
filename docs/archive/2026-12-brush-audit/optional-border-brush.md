# OptionalBorderBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Verdict: Partial**

- Ground auto-bordering already reads `<optional id="..."/>`, inline `<optional ground_equivalent="..."/>`, and `solo_optional="true"`, and emits optional borders when `tile.hasOptionalBorder()` is true (`GroundBorderUpdater.cpp:316-322`).
- **Two P0 bugs break the tool in real maps:** (1) `OptionalBorderBrush` has no `canDraw()` override (allows painting `optional_border_` on mountains or arbitrary tiles with no optional-border neighbor), and (2) `OptionalBorderBrush::draw()`/`undraw()` only call `rebuildAround()` when the **target** tile's own ground brush has `hasOptionalBorderRule()` — the exact opposite of how RME data defines optional borders (the **neighbor** mountain/trapdoor owns `<optional>`, not the grass/void tile you click!).
- `GroundBrush::hasOuterZilchBorderRule()` and outer-border checks omit `optionalBorder_.has_value()`, preventing empty/void tiles next to `<optional>`-only brushes (e.g., wooden trapdoors) from materializing borders. Preview uses a flat yellow quad rather than Redux's `canDraw` validity color or live `AutoborderEngine::plan()`.

### 2. How It Works in RME Redux

- **Brush class:** `source/brushes/border/optional_border_brush.h:10-25`, `optional_border_brush.cpp:15-57`.
  - `canDrag() == true`, `getName() == "Optional Border Tool"`, `getLookID() == EDITOR_SPRITE_OPTIONAL_BORDER_TOOL`.
  - `canDraw(map, position)` (`optional_border_brush.cpp:27-49`):
    1. Returns `false` if the target tile itself has a `GroundBrush` with `hasOptionalBorder()` (you do not gravel a mountain tile onto itself).
    2. Scans the 8 neighbors (`offsets`); returns `true` iff at least one neighbor tile has a `GroundBrush` with `hasOptionalBorder()`.
  - `draw()` (`optional_border_brush.cpp:55-57`): sets `tile->setOptionalBorder(true)` (`TILESTATE_OP_BORDER`, `source/map/tile.h:50, 225-233`).
  - `undraw()` (`optional_border_brush.cpp:51-53`): sets `tile->setOptionalBorder(false)`.
- **Draw/undo execution:** `source/editor/operations/draw_operations.cpp:449-475` creates a single `Action`, clones each tile (or allocates a new tile on void when `dodraw == true`), calls `brush->draw()` or `brush->undraw()` (only when `tile->hasOptionalBorder()`), immediately runs `TileOperations::borderize(new_tile.get(), &editor.map)` on that tile, and drops newly allocated void tiles if `new_tile->empty()`.
- **GroundBorderCalculator integration:** `source/brushes/ground/ground_brush.h:91-112` defines:
  - `hasOuterZilchBorder()` = `has_zilch_outer_border || optional_border` (`ground_brush.h:98-100`).
  - `hasOuterBorder()` = `has_outer_border || optional_border` (`ground_brush.h:104-106`).
  - `useSoloOptionalBorder()` = `use_only_optional` (`ground_brush.h:91-93`, loaded from `solo_optional` in `ground_brush_loader.cpp:36-37`).
  - In `source/brushes/ground/ground_border_calculator.cpp:91-101`: on grounded tiles where `other->hasOptionalBorder() && tile->hasOptionalBorder()`, pushes `other->optional_border` at `z = 0x7FFFFFFF` (above all borders), and sets `only_mountain = true` if `other->useSoloOptionalBorder()`.
  - In `ground_border_calculator.cpp:258-268`: on void tiles (`!borderBrush && other && other->hasOuterZilchBorder()`), pushes `other->optional_border` if `other->hasOptionalBorder() && tile->hasOptionalBorder()`; otherwise **auto-clears** `tile->setOptionalBorder(false)`.
- **Preview & cursor:** `source/rendering/drawers/overlays/brush_overlay_drawer.cpp:251, 279-280, 604-606` calls `get_check_color(brush, editor, pos, cfg)` (valid/invalid tint from `canDraw()`) for both hover and square-drag rectangles.

### 3. How It Works in Tibia ImGui

- **Brush class:** `ImguiMapEditor/Brushes/Types/OptionalBorderBrush.h:7-21`, `OptionalBorderBrush.cpp:11-46`.
  - Inherits `BrushBase("Optional Border Tool", 0, true)` (`isDraggable() == true`, inherits `canDraw() == true`).
  - Registered externally in `BrushController.cpp:58-59` with raw pointer `optionalBorderBrush_.setBrushRegistry(registry_)`.
  - `draw()` (`OptionalBorderBrush.cpp:14-29`): returns early if `!tile || !tile->hasGround() || !ctx.brushRegistry`. Sets `tile->setOptionalBorder(true)` and `tile->setOptionalBorderBrushId(ctx.ownerBrushId)`. Then checks `GroundBrush::resolveGroundBrush(*ctx.brushRegistry, *tile)` — **only** calls `rebuildAround()` if the *target* tile's ground brush has `hasOptionalBorderRule()`. Uses unnecessary `const_cast`.
  - `undraw()` (`OptionalBorderBrush.cpp:31-46`): returns early if `!tile || !tile->hasGround()`. Clears `optional_border_` and `optional_border_brush_id`. Checks cached `registry_` and again only calls `rebuildAround()` if the *target* tile has `hasOptionalBorderRule()`.
- **GroundBorderUpdater integration:** `ImguiMapEditor/Brushes/Types/GroundBorderUpdater.cpp:306-327`.
  - Correctly emits `other->optionalBorder_` at `zOrder = INT_MAX` when `tile.hasOptionalBorder() && other->optionalBorder_`, and respects `other->usesSoloOptionalBorder()` and `connectsTo()` friend rules.
  - **Gap 1:** `GroundBorderUpdater.cpp:58-60` returns early if `tile.hasGround() && !borderBrush` (unbrushed ground next to a mountain cannot receive optional borders).
  - **Gap 2:** `GroundBorderUpdater.cpp:161-162` checks `hasBorderRule(neighborBrush, true)` (no `|| neighborBrush->hasOptionalBorderRule()`), and `GroundBrush::hasOuterZilchBorderRule()` (`GroundBrush.cpp:448-452`) checks only `rule.outer && rule.targetNone` (no `|| optionalBorder_.has_value()`).
  - **Gap 3:** Does **not** clear stale `optional_border_` on void tiles when no optional-border neighbor remains.
  - **Gap 4:** `GroundBrush::eraseFromTile()` (`GroundBrush.cpp:374`) clears `optional_border_` but forgets `tile.setOptionalBorderBrushId(InvalidBrushId)`.
- **Undo/redo:** `Domain/History/TileSnapshot.cpp:204, 218, 312, 326-327` snapshots both `optional_border_` and `optional_border_brush_id`.
- **Autoborder & preview:** `Services/Autoborder/AutoborderEngine.cpp:294-299` has **no** `OptionalBorderResolver`. `Services/Preview/BrushPreviewFactory.cpp:30, 122-126` returns a static `ZoneBrushPreviewProvider(0x80D7C45A, settings)`.
- **XML loading:** `IO/BrushXmlReaderTypes.cpp:71-81` parses `<optional ground_equivalent="..."/>`, inline `<borderitem>` children, `<optional id="..."/>`, and reads `solo_optional` from `<brush>`.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| `canDraw()` rejects self-optional & requires optional neighbor | `optional_border_brush.cpp:27-49` | Missing (inherits `return true`) | Missing | P0 |
| Rebuilds tile borders when clicking adjacent non-optional tile | `draw_operations.cpp:458, 463, 469` | `OptionalBorderBrush.cpp:23-26, 39-42` checks *target* tile only | Broken | P0 |
| Works on empty/void tiles next to optional ground | `draw_operations.cpp:466-474` | Blocked by `!tile->hasGround()` (`OptionalBorderBrush.cpp:16, 32`) | Broken | P0 |
| `hasOuterZilchBorder` / `hasOuterBorder` include `optionalBorder_` | `ground_brush.h:98-106` | `GroundBrush.cpp:448-452` & `GroundBorderUpdater.cpp:162` omit it | Missing | P1 |
| Auto-clears stale `optional_border_` on void when no optional neighbor | `ground_border_calculator.cpp:266-268` | Not cleared in `GroundBorderUpdater.cpp` | Missing | P1 |
| Unbrushed grounded tile next to optional brush | Processed (`ground_border_calculator.cpp`) | Early return (`GroundBorderUpdater.cpp:58`) | Partial | P1 |
| `solo_optional` & friend suppression parity | `ground_border_calculator.cpp:73-101` | `GroundBorderUpdater.cpp:308-326` | Full | - |
| `undraw()` removes flag & rebuilds cleanly | `optional_border_brush.cpp:51-53` | Uses raw `registry_` pointer + target-tile check | Partial | P1 |
| `GroundBrush::eraseFromTile` clears brush ID | N/A (no brush ID) | Clears flag only, leaves `optional_border_brush_id` | Partial | P1 |
| Live preview / `canDraw` validity tint | `get_check_color` (`brush_overlay_drawer.cpp:280, 605`) | Static yellow `ZoneBrushPreviewProvider` | Partial | P1 |
| Undo/redo of flag & borders | `Action` tile snapshots | `TileSnapshot` saves flag + brushId + items | Full | - |
| Inline `<optional ground_equivalent="..."/>` | `ground_brush_loader.cpp:88-108` | `BrushXmlReaderTypes.cpp:72-75` + smoke test | Full | - |
| `borders.xml` `type="optional"` attribute | Ignored (read from `<brush>`) | Ignored (`BrushXmlReaderTypes.cpp:71`) | Parity | P2 |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Explicit `optional_border_brush_id` tracking** (`Domain/Tile.h:196-199`) enabling smart brush reselection (`BrushResolutionOps.cpp:224-243`) and lossless undo/redo via `TileSnapshot`.
- **Clean `AutoborderEngine::plan()` pure diff architecture** ready to absorb `OptionalBorderResolver` for exact preview/commit parity.
- **Explicit DI via `DrawContext`** (no `g_brushes` / `g_gui` globals).
- **Rich palette tooltip badges** (`BrushTooltipCollector.cpp:251-252`, `BrushTooltipGrids.cpp:372-375`) that visualize a ground brush's optional border grid directly.
- **Unit tests covering inline `ground_equivalent` optional XML** (`Tests/BrushSmokeGroundA.h:241-297`).

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **[P0] Missing `canDraw()` override** (`Brushes/Types/OptionalBorderBrush.h:7-21`). Allows stamping `optional_border_` on mountain tiles themselves or isolated tiles with no adjacent optional-border brush.
- **[P0] Inverted rebuild condition & void rejection** (`Brushes/Types/OptionalBorderBrush.cpp:16-26, 31-43`). Checks `brush->hasOptionalBorderRule()` on the *clicked* tile rather than scanning the 8 neighbors (or unconditionally calling `rebuildTile(map, tile->getPosition())`). In `data/1098/brushes/brushes.xml:1434`, `mountain` owns `<optional id="29"/>`; clicking an adjacent `grass` tile sets the flag without regenerating any gravel border! Returning early on `!tile->hasGround()` also prevents void-tile optional borders.
- **[P1] `hasOuterZilchBorderRule()` and `hasBorderRule(..., true)` ignore `optionalBorder_`** (`Brushes/Types/GroundBrush.cpp:448-452`; `GroundBorderUpdater.cpp:162`). In `data/1098/brushes/brushes.xml:1761-1788`, `wooden ladder trapdoor`/`hole`/`trapdoor` declare `<optional id="41"/>` with **zero** `<border>` rules, so ImGui refuses to materialize empty neighbor tiles during rebuild.
- **[P1] Missing stale `optional_border_` cleanup & unbrushed-ground bailout** (`GroundBorderUpdater.cpp:58-60, 316-322`). Void tiles keep stale `optional_border_ == true` after removing adjacent mountains, and grounded tiles whose ground item has no brush bail out at line 58 before evaluating neighbor optional borders.
- **[P1] Preview parity gap** (`Services/Preview/BrushPreviewFactory.cpp:122-126`; `Services/Autoborder/AutoborderEngine.cpp:294-299`). Static yellow quad neither shows valid/invalid placement (like Redux `get_check_color`) nor previews the resulting gravel border sprites via `AutoborderEngine::plan()`.
- **[P1] Brittle `registry_` state & unnecessary `const_cast`** (`OptionalBorderBrush.h:17-20`, `OptionalBorderBrush.cpp:25, 41`). `rebuildAround()` is already `const`, and `undraw()` relies on member `registry_` instead of a `DrawContext` or controller-side `AutoborderEngine` resolver.
- **[P1] Stale `optional_border_brush_id` on ground erase** (`Brushes/Types/GroundBrush.cpp:374`). Clears `optional_border_` without clearing `optional_border_brush_id`.
- **[P2] `borders.xml` `type="optional"` ignored** (`IO/BrushXmlReaderTypes.cpp:71`). Only `<optional>` children inside `<brush>` are parsed; matches Redux behavior, but parsing the flag on `BorderBlock` could clarify tooltips/metadata.

### 7. Related data/ & XML Findings

- Across ImGui's `data/` tree: **114 `<optional`** tags and **44 `solo_optional`** attributes across version directories; `data/1098/brushes/brushes.xml` matches Redux line-for-line:
  - Line 1434: `mountain` (`z-order="9900"`) uses `<optional id="29" />` (`data/1098/borders/borders.xml:346-358`, gravel IDs `4468–4479`, `type="optional"`).
  - Lines 1442–1455: `snowy mountain` (`z-order="9901"`) and `icy mountain` (`z-order="9902"`) declare `solo_optional="true"` without `<optional>` (both repos identical).
  - Lines 1767, 1777, 1787: `wooden ladder trapdoor` (427), `wooden ladder hole` (428), and `wooden trapdoor` (429) declare `<optional id="41" />` (`borders.xml:472-484`, IDs `434–445`, `type="optional"`) and **no `<border>` elements** — exposing the `hasOuterZilchBorderRule()` P1 bug directly.
- Neither repo's `data/` currently uses `remove_optional_border` on doodads, though both parse it (`IO/DoodadXmlHelper.cpp:230-238`, Redux `doodad_brush_loader.cpp:62-64`).

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals:**
  1. Match Redux `OptionalBorderBrush::canDraw()` (reject self-optional ground; require >= 1 of 8 neighbors with `hasOptionalBorderRule()`).
  2. Fix border rebuild so applying/removing optional border on any adjacent grounded or void tile immediately rebuilds that tile (and removes newly created empty void tiles).
  3. Include `optionalBorder_.has_value()` in `GroundBrush::hasOuterZilchBorderRule()` and outer-border check in `GroundBorderUpdater.cpp`.
  4. Route `OptionalBorderBrush` through `AutoborderEngine` (`OptionalBorderResolver`) so `AutoborderBrushPreviewProvider` previews the actual gravel/optional border sprites with exact plan-then-apply parity.
  5. Clear stale `optional_border_` on void tiles with no remaining optional neighbor and clear `optional_border_brush_id` in `GroundBrush::eraseFromTile()`.
- **Non-Goals:**
  - Do **not** change XML format in `data/*/brushes/brushes.xml` or `borders.xml`.
  - Do **not** port Redux globals (`g_gui`, `g_brushes`).
  - Do **not** remove `GroundBrush::resolveGroundBrush()` fallback logic.

### 2. Cross-Plan Dependencies

- **`ground-brush.md`:** Shares `GroundBrush::hasOuterZilchBorderRule()`, `GroundBorderUpdater.cpp` (`updateBorderItems`), and `GroundBrush::eraseFromTile()`. Coordinate edits to `GroundBorderUpdater.cpp` (already 474 lines — split optional-border helpers or stay <= 500 lines!) to avoid conflicts and keep `AGENTS.md` file-size limit passing.
- **`eraser-brush.md`:** Once `GroundBrush::eraseFromTile()` and `EraserBrush` rebuild neighbors, erasing a mountain tile will automatically trigger stale `optional_border_` cleanup on adjacent void tiles.
- **Existing test impact:** `Tests/BrushSmokeMainPart2.h:155-173` tests `OptionalBorderBrush` on `wooden floor` at `{22, 20, 7}` with **no optional-border neighbor**! That test **must be updated** to place a `mountain` neighbor (or brush with `<optional>`) so it tests real `canDraw()` + actual gravel border placement.

### 3. Architecture & Layer Compliance

- `Brushes/Types/OptionalBorderBrush.{h,cpp}`: pure domain/brush logic; remove unnecessary `const_cast`.
- `Brushes/Types/GroundBrush.cpp` & `GroundBorderUpdater.cpp`: watch line count (`GroundBorderUpdater.cpp` is **474 lines** — keep <= 500 lines by moving shared `resolveOuterBorder` / optional-border cleanup helpers if adding > 25 lines!).
- `Services/Autoborder/AutoborderEngine.cpp`: add `OptionalBorderResolver` (356 lines -> ~420 lines, stays <= 500 lines).
- `Services/Preview/BrushPreviewFactory.cpp`: switch `OptionalBorderBrush` from `ZoneBrushPreviewProvider` to `AutoborderBrushPreviewProvider` (or fallback validity tint when `AutoborderBrushPreviewProvider` shows no diff).
- No new `.cpp` required unless splitting `GroundBorderUpdater.cpp` (if split, register in `ImguiMapEditor/CMakeLists.txt`). Check with `python tools/check_arch.py`.

### 4. Ordered Implementation Steps

1. **Fix `GroundBrush` outer/optional predicates (`Brushes/Types/GroundBrush.cpp`):**
   - Update `GroundBrush::hasOuterZilchBorderRule()` (`GroundBrush.cpp:448-452`) to return `optionalBorder_.has_value() || std::ranges::any_of(...)`.
   - In `GroundBorderUpdater.cpp:162`, replace `hasBorderRule(neighborBrush, true)` with `hasBorderRule(neighborBrush, true) || neighborBrush->hasOptionalBorderRule()` (verify interaction with `friend` / `onlyOptionalBorder` in `AutoborderSmoke` and `BrushSmoke`).
   - In `GroundBrush::eraseFromTile()` (`GroundBrush.cpp:374`), add `tile.setOptionalBorderBrushId(InvalidBrushId);`.
2. **Fix `GroundBorderUpdater.cpp` edge cases (stay <= 500 lines):**
   - At line 58 (`if (tile.hasGround() && !borderBrush)`), only skip if `!tile.hasOptionalBorder()` — or allow optional-border pass on unbrushed grounded tiles without altering normal border rules.
   - Track `bool matchedOptionalNeighbor = false;` when processing neighbors (`GroundBorderUpdater.cpp:316-322`); after the loop, if `!borderBrush && !matchedOptionalNeighbor && tile.hasOptionalBorder()`, call `tile.setOptionalBorder(false); tile.setOptionalBorderBrushId(InvalidBrushId);`.
   - In `GroundBrush::rebuildTile()` (`GroundBrush.cpp:420-425`), ensure calling `updateBorderItems(map, *tile)` when `!brush` picks a neighbor optional brush cleanly and deletes `tile` if `createdTile && tile->isEmpty()`.
3. **Implement `OptionalBorderBrush::canDraw()` & fix `draw()`/`undraw()` (`Brushes/Types/OptionalBorderBrush.{h,cpp}`):**
   - Override `bool canDraw(const Domain::ChunkedMap &map, const Domain::Position &pos) const override;` (requires `registry_ != nullptr`):
     - If `const auto *tile = map.getTile(pos); tile != nullptr`: resolve `GroundBrush::resolveGroundBrush(*registry_, *tile)`; if non-null and `hasOptionalBorderRule()`, return `false`.
     - Check 8 `(dx, dy)` neighbors at `pos.z`; return `true` if any neighbor has `GroundBrush::resolveGroundBrush(*registry_, *nt)->hasOptionalBorderRule()`.
     - Otherwise return `false`.
   - In `draw()`: remove `!tile->hasGround()` early exit; guard with `canDraw(map, tile->getPosition())` (when `ctx.brushRegistry` is provided, prefer it over `registry_`); set `tile->setOptionalBorder(true)` and `tile->setOptionalBorderBrushId(ctx.ownerBrushId)`; call `rebuildOptionalTile(map, tile->getPosition(), *reg)` (calling `neighborOptionalBrush->rebuildTile(map, pos)` — **not** checking the target tile!); remove `const_cast`.
   - In `undraw()`: remove `!tile->hasGround()` early exit; if `!tile || !tile->hasOptionalBorder()`, return without calling `markChanged()`; clear `optional_border_` and `optional_border_brush_id`; rebuild via neighbor optional brush; call `map.markChanged()`.
   - Remove empty newly created void tiles in `BrushController` / `OptionalBorderResolver` (matching Redux `draw_operations.cpp:470-472`).
4. **Add `OptionalBorderResolver` (`Services/Autoborder/AutoborderEngine.cpp`):**
   - Subclass `AutoborderResolver` with `expandAffectedPositions(intent)` returning `Utils::dedupeAndSortPositions(intent.positions)` (only target tiles change, matching Redux `draw_operations.cpp:450`).
   - `canResolve`: `intent.brush && intent.brush->getType() == BrushType::OptionalBorder`.
   - `applyIntent`: on `Draw`, check `optBrush->canDraw(sourceMap, pos)` (use `sourceMap`!), create/clone tile in `scratchMap`, set flag + `ownerBrushId`. On `Erase`, clone existing tile with `hasOptionalBorder()`, clear flag + `InvalidBrushId`.
   - `resolve`: rebuild each `pos` in `affected` using the first adjacent `GroundBrush` with `hasOptionalBorderRule()` (or `tile`'s own brush if any); if `after->isEmpty()`, remove from `scratchMap`.
   - **Check:** verify `AutoborderEngine::canPlan()` behavior when `auto_border` is OFF — if user disables auto-border, fallback direct path in `OptionalBorderBrush::draw()`/`undraw()` still works cleanly!
5. **Switch preview provider (`Services/Preview/BrushPreviewFactory.cpp:122-126`):**
   - Replace `ZoneBrushPreviewProvider(kOptionalBorderColor, settings)` with `AutoborderBrushPreviewProvider(brush, settings, map)` so hovering adjacent to a mountain previews the exact gravel border sprites.
   - Note: `AutoborderBrushPreviewProvider` shows nothing on invalid tiles (or add a thin red `canDraw == false` outline in `PreviewOverlay` if desired for explicit invalid feedback — optional P2 polish).

### 5. Data / XML Updates

None required. Existing `data/*/brushes/brushes.xml` (`<optional id="29"/>`, `<optional id="41"/>`, `solo_optional="true"`) and `borders.xml` already match Redux 100% in `1098`.

### 6. Verification & Test Plan

- **Architecture guard:** `python tools/check_arch.py` (confirm `GroundBorderUpdater.cpp` <= 500 lines and `AutoborderEngine.cpp` <= 500 lines).
- **Build & run tests:**
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 AutoborderSmoke -Test`
  - `.\tools\build.ps1 DoodadBorderSmoke -Test`
- **Concrete `require(...)` cases:**
  - Update `Tests/BrushSmokeMainPart2.h:155-173`: place `mountain` at `{21, 20, 7}` and `wooden floor` at `{22, 20, 7}`; assert `canDraw({21,20,7}) == false`, `canDraw({22,20,7}) == true`, `canDraw({30,30,7}) == false`; apply `OptionalBorderBrush` at `{22,20,7}` and assert gravel border item (`4468..4479`) actually appeared on `{22,20,7}` (not just the bool flag!).
  - Void-tile test: apply `OptionalBorderBrush` on empty `{20, 20, 7}` adjacent to `mountain` `{21, 20, 7}` -> tile materializes with gravel border; `undraw()` removes border and clears flag.
  - Optional-only brush test (`wooden ladder trapdoor` 427 with `<optional id="41"/>`, no `<border>`): assert `hasOuterZilchBorderRule() == true` and empty neighbor receives border `434..445`.
  - Auto-clear test: remove `mountain` neighbor and rebuild empty optional tile -> `tile->hasOptionalBorder() == false`.
  - `GroundBrush::eraseFromTile()` test: clears `optional_border_brush_id == InvalidBrushId`.
  - `AutoborderSmoke.cpp`: `AutoborderEngine::plan()` on `OptionalBorderBrush` returns non-empty diff with gravel border item and leaves source map untouched.

### 7. Definition of Done

- [ ] `OptionalBorderBrush::canDraw()` matches Redux (`optional_border_brush.cpp:27-49`).
- [ ] Painting/erasing optional border on grass or void adjacent to `mountain` immediately adds/removes gravel border items (`4468..4479`).
- [ ] `hasOuterZilchBorderRule()` and outer-border check include `optionalBorder_.has_value()`.
- [ ] Stale `optional_border_` clears on void rebuild; `GroundBrush::eraseFromTile()` clears `optional_border_brush_id`.
- [ ] `OptionalBorderResolver` wired in `AutoborderEngine` and `AutoborderBrushPreviewProvider` used in `BrushPreviewFactory`.
- [ ] No `const_cast` in `OptionalBorderBrush.cpp`; all files <= 500 lines.
- [ ] `python tools/check_arch.py` passes.
- [ ] `BrushSmoke`, `AutoborderSmoke`, and `DoodadBorderSmoke` pass via `.\tools\build.ps1 <Target> -Test`.
