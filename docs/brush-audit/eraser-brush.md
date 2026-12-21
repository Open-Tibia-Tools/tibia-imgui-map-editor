# EraserBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Verdict: Partial**

- `EraserBrush` is wired into the ribbon, brush settings panel, brush registry, and `BrushSmokeMainPart3.h`, and preserves ground borders by default.
- **Three P0 parity bugs cause real data loss or broken functionality:**
  1. `EraserBrush::draw()` **completely ignores `BrushSettingsService::getEraserLeaveUniqueItems()`** — deleting containers with contents, action/unique IDs, text, teleports, depots, and charges unconditionally.
  2. **`EraserBrush::undraw()` (Ctrl super-undraw) is an empty no-op** and `eraseGround_` is hardcoded `false`, so ground and (under leave-unique) borders cannot be erased.
  3. `draw()` **unconditionally wipes all 5 tile flags, houses, house exits, and waypoints** (and waypoint erasure is **un-undoable** in `HistoryManager`!), while leaving OTBM 5 `zone_ids` untouched; `BrushSmokeMainPart3.h:246-252` currently asserts this divergent wipe.
- `ItemType::isBorder()` actually checks Redux's `isBorderLayer()` (`AlwaysOnBottom && topOrder == 1`), not `ItemFlag::IsBorder`, and erasing never triggers neighbor `wallize`/`tableize`/`carpetize`/`borderize` rebuilds.

### 2. How It Works in RME Redux

- **Brush implementation:** `source/brushes/eraser/eraser_brush.cpp:28-75` (declared in `source/brushes/brush.h:272-275`).
  - `canDraw()` always returns `true`. `getLookID() == EDITOR_SPRITE_ERASER`.
  - **`draw()` (left-drag, "undraw")** (`eraser_brush.cpp:67-75`): erases `tile->items`, preserving any item where `(item->isComplex() || item->isBorder()) && g_settings.getInteger(Config::ERASER_LEAVE_UNIQUE)`. Does **not** remove `tile->ground`.
  - **`undraw()` (Ctrl-drag, "super-undraw")** (`eraser_brush.cpp:48-65`): erases `tile->items` preserving only `item->isComplex() && ERASER_LEAVE_UNIQUE` (so **borders are erased**). Also sets `tile->ground = nullptr` unless `ERASER_LEAVE_UNIQUE && tile->ground->isComplex()`.
  - **What Redux never touches in `EraserBrush`:** tile flags (`PZ`/`NoPVP`/`NoLogout`/`PVPZone`), house ID, house exits, waypoints, creatures, spawns, and OTBM 5 `zone_ids`. Each has its own tool/undraw.
- **Key item predicates:** `source/game/item.h:441-448, 530-532`:
  - `isBorder()` checks `ItemFlag::IsBorder` (piece of a border brush from `borders.xml` — *not* generic clip items).
  - `isBorderLayer()` checks `isBorder() || (isAlwaysOnBottom() && getTopOrder() == 1)` (render-layer concept, distinct from `isBorder()`).
  - `isComplex()` checks `attributes && attributes->size()`.
- **Setting:** `Config::ERASER_LEAVE_UNIQUE` defaults to `true` (`source/app/settings.cpp:425`), exposed in `source/app/preferences/editor_page.cpp:90-94, 164`.
- **Neighbor rebuild & automagic:** `source/editor/operations/draw_operations.cpp:151-207`. Before `draw`/`undraw`, calls `TileOperations::cleanBorders()` if `USE_AUTOMAGIC`. After commit, on `tilestoborder` (when `USE_AUTOMAGIC`), runs `wallize`, `tableize`, `carpetize`, and `borderize`.
- **Preview:** `source/brushes/managers/autoborder_preview_manager.cpp:143, 154-158` mirrors `wallize`/`tableize`/`carpetize`/`borderize` in the preview buffer, and `brush_overlay_drawer.cpp:151-152` tints the cursor with `COLOR_ERASER`.

### 3. How It Works in Tibia ImGui

- **Brush implementation:** `ImguiMapEditor/Brushes/Types/EraserBrush.h:16-38`, `EraserBrush.cpp:12-99`.
  - Hardcoded private members with no getters/setters: `eraseGround_ = false`, `eraseItems_ = true`, `eraseCreatures_ = true`, `eraseSpawns_ = true`.
  - `draw()` (`EraserBrush.cpp:14-94`):
    - Skips ground (`eraseGround_` is `false`).
    - Removes `tile->items` unless: (1) `type && type->isBorder()` (`Domain/ItemType.h:373-375` defines `isBorder()` as `AlwaysOnBottom && always_on_top_order == 1` — Redux's `isBorderLayer()`!), OR (2) `ctx.brushRegistry->getBorderItemMetadata(id) != nullptr`, OR (3) a `GroundBrush` for that item reports `isBorderItem(id)`. **Never checks `item->isComplex()` or `ctx.brushSettings->getEraserLeaveUniqueItems()`!**
    - Erases `creature` and `spawn` (clearing their brush IDs).
    - **Unconditionally** clears all 5 `TileFlag` bits (`ProtectionZone`, `NoPvp`, `NoLogout`, `PvpZone`, `Refresh`) and their brush IDs (`EraserBrush.cpp:77-82`).
    - **Unconditionally** calls `map.removeWaypointAt(tile->getPosition())` and clears `waypoint_brush_id` (`EraserBrush.cpp:84-85`).
    - **Unconditionally** clears `house_id`, `house_brush_id`, `house_exit_brush_id`, `house_exit_house_id` (`EraserBrush.cpp:86-89`).
    - Does **not** call `tile->clearZoneIds()` (OTBM 5 `zone_ids` survive).
    - Calls `map.markChanged()` unconditionally (`EraserBrush.cpp:90`).
  - `undraw()` (`EraserBrush.cpp:96-99`): **completely empty** (comment says "history system handles undo", conflating Ctrl-undraw with Ctrl+Z undo!).
- **Settings:** `Services/BrushSettingsService.h:100-103, 136` and `BrushSettingsService.cpp:20-21, 328-333, 382-383, 403` persist `brush.eraser_leave_unique_items` (default `true`). Currently consumed **only** by `DoodadBrush` (`Brushes/BrushStroke.cpp:398`, `Brushes/Types/DoodadBrush.cpp:190`). `UI/PreferencesDialog.cpp:265-276` tooltip explicitly says *"Preserve complex stacked doodad items..."*.
- **Complex item predicate:** `Domain/Item.h:200-210` already implements `Item::isComplex()` accurately (`server_id_ > 0xFFFF`, `action_id > 0`, `unique_id > 0`, `count != 1`, `charges > 0`, `duration > 0`, `tier > 0`, or `extended_ != nullptr`).
- **Stroke & preview:** `BrushStroke.cpp:117` assigns `BrushType::Eraser` to `GroundLike`. `MapInputController.cpp:240, 249` routes `Ctrl` to `erase_mode = true`, calling `EraserBrush::undraw()` (no-op!). `Services/Autoborder/AutoborderEngine.cpp:294-299` has no `EraserResolver`. `Services/Preview/BrushPreviewFactory.cpp:33, 143-148` uses a static red `ZoneBrushPreviewProvider(0x80FF4444)`.
- **Undo/redo:** `Domain/History/TileSnapshot.cpp` restores ground, items, flags, house ID, zone IDs, spawn, creature, and brush IDs — but **not** `ChunkedMap::waypoints_`.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| Respect `ERASER_LEAVE_UNIQUE` on items (`isComplex()`) | `eraser_brush.cpp:50, 70` | Ignored completely (only `DoodadBrush` reads it) | Missing | P0 |
| `draw()` keeps ground; `undraw()` (Ctrl) erases ground (respecting leave-unique) | `eraser_brush.cpp:56-64` | `eraseGround_ = false`; `undraw()` is empty no-op | Missing | P0 |
| `draw()` keeps borders if leave-unique; `undraw()` erases borders | `eraser_brush.cpp:49-54, 69-74` | Always keeps borders; `undraw()` is no-op | Broken | P0 |
| Border check uses border-brush flag, not clip render layer | `Item::isBorder()` (`ItemFlag::IsBorder`) | `ItemType::isBorder()` (`AlwaysOnBottom && topOrder == 1`) | Divergent | P1 |
| Preserve flags / houses / house exits / waypoints on erase | Not touched by `EraserBrush` | Unconditionally wiped (waypoint erase is un-undoable!) | Bug / Data Loss | P0 |
| OTBM 5 `zone_ids` handling | Not touched by `EraserBrush` | Not touched by `EraserBrush` | Parity | - |
| Creature / spawn handling | Not touched by `EraserBrush` | Hardcoded `eraseCreatures_ = true`, `eraseSpawns_ = true` | Divergent | P1 |
| Neighbor rebuild (`wallize`/`tableize`/`carpetize`/`borderize`) | `draw_operations.cpp:185-190` | None (`AutoborderEngine` lacks `EraserResolver`) | Missing | P1 |
| Live erase preview (diff of removed items + rebuilt neighbors) | `autoborder_preview_manager.cpp:143, 154-158` | Static red `ZoneBrushPreviewProvider` | Partial | P1 |
| Preferences UI tooltip accuracy | Covers eraser + doodad | Says "doodad items" only (`PreferencesDialog.cpp:273-275`) | Partial | P1 |
| Undo/redo of erased tile state | `Action` tile snapshots | `TileSnapshot` full except `ChunkedMap::waypoints_` | Partial (P0 for wp) | P0 |
| Dirty flag only when tile changes | `Action` change tracking | Unconditional `map.markChanged()` (`EraserBrush.cpp:90`) | Partial | P2 |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Accurate `Domain::Item::isComplex()`** (`Domain/Item.h:200-210`) covering inline fields (`action_id`, `unique_id`, `count`, `charges`, `duration`, `tier`, `server_id_ > 0xFFFF`) plus `extended_` (containers, opaque attributes, invalid OTBM data).
- **Explicit `BrushSettingsService` DI** persisting `brush.eraser_leave_unique_items` (default `true`) without `g_settings`.
- **Brush registry border-item metadata lookup** (`ctx.brushRegistry->getBorderItemMetadata(id)` and `GroundBrush::isBorderItem(id)`), which avoids needing a separate `ItemFlag::IsBorder` bit if consulted as the primary oracle.
- **`AutoborderEngine::plan()` pure diff architecture**, making an `EraserResolver` clean and deterministic for both preview and commit.
- **`TileSnapshot` automatically serializes OTBM 5 `zone_ids`, opaque data, and all brush IDs** for lossless undo/redo of tile contents.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **[P0] Ignores `getEraserLeaveUniqueItems()`** (`Brushes/Types/EraserBrush.cpp:28-63`). Even though the preference defaults to `true` in `BrushSettingsService.h:136`, `EraserBrush` deletes containers with loot, quest doors/chests with `action_id`/`unique_id`, teleports, signs, depots, and invalid/opaque OTBM items.
- **[P0] Missing `undraw()` / Ctrl super-undraw** (`Brushes/Types/EraserBrush.cpp:96-99`). Left-drag cannot erase ground, and `Ctrl+Click` / `Ctrl+Drag` calls an empty `undraw()` instead of removing ground and borders (while still respecting `leaveUnique` for complex items/ground).
- **[P0] Unintended metadata wipes + un-undoable waypoint deletion** (`Brushes/Types/EraserBrush.cpp:77-89`). Wipes all 5 tile flags (including `Refresh`), `house_id`, `house_exit_house_id`, and `waypoints` with zero toggles or warnings. Because `HistoryManager` does not snapshot `ChunkedMap::waypoints_`, erased waypoints are permanently lost even after Ctrl+Z. Note: `Tests/BrushSmokeMainPart3.h:246-252` currently locks in this divergent behavior and must be updated!
- **[P1] Wrong border predicate & unconditional border preservation** (`Domain/ItemType.h:373-375`; `Brushes/Types/EraserBrush.cpp:39-59`). `ItemType::isBorder()` checks `AlwaysOnBottom && always_on_top_order == 1` (Redux `isBorderLayer()`), so hand-placed always-on-bottom clip items are falsely protected as borders, and real borders cannot be erased even with `eraserLeaveUniqueItems == false`.
- **[P1] Missing neighbor rebuild & `EraserResolver`** (`Services/Autoborder/AutoborderEngine.cpp:294-299`; `BrushPreviewFactory.cpp:143-148`). Erasing items/walls/tables/carpets/ground leaves broken borders and alignments; preview is a flat red overlay instead of showing actual removals and re-bordering.
- **[P1] Hardcoded `eraseCreatures_` / `eraseSpawns_`** (`Brushes/Types/EraserBrush.h:36-37`). Diverges from Redux (which preserves creatures/spawns unless using their dedicated brushes) and exposes no UI controls or setters.
- **[P1] Misleading Preferences tooltip** (`UI/PreferencesDialog.cpp:273-275`). Reads *"Preserve complex stacked doodad items..."* instead of covering eraser items, ground, and borders.
- **[P2] Unconditional `map.markChanged()`** (`Brushes/Types/EraserBrush.cpp:90`). Marks map dirty even when erasing an already empty tile or a tile holding only preserved complex items.

### 7. Related data/ & XML Findings

- `EraserBrush` is hardcoded and has no brush XML entries in either repo.
- `BorderBlock` metadata registered in `BrushRegistry::getBorderItemMetadata()` (`GroundBrush.cpp:202, 304`) comes directly from `data/*/borders/borders.xml` and inline `<border>` blocks, making it a faithful equivalent of Redux's `ItemFlag::IsBorder` (unlike `ItemType::isBorder()`).
- Verify whether `data/*/items/items.xml` carries any border flag — currently ImGui uses `AlwaysOnBottom && always_on_top_order == 1` (`ItemType.h:373-375`), which is a rendering-layer heuristic, not brush-border membership.

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals:**
  1. Make `EraserBrush::draw()` and `EraserBrush::undraw()` (Ctrl super-undraw) match Redux `eraser_brush.cpp:48-75` and respect `BrushSettingsService::getEraserLeaveUniqueItems()`.
  2. Stop `EraserBrush` from wiping flags, houses, house exits, waypoints, creatures, spawns, and OTBM 5 `zone_ids` by default (expose optional explicit flags in `EraserBrush` only if a tool-options filter UI is requested later; default to RME parity = items/borders/ground only).
  3. Distinguish brush borders (`BrushRegistry::getBorderItemMetadata()` / `GroundBrush::isBorderItem()`) from generic render-layer clip items (`ItemType::isBorder()`), without breaking rendering callers that expect `isBorder()` to mean `isBorderLayer()`.
  4. Add `EraserResolver` in `AutoborderEngine` to trigger neighbor `wallize`/`tableize`/`carpetize`/`borderize` (when `auto_border` is enabled) and wire live preview via `AutoborderBrushPreviewProvider`.
  5. Update the misleading tooltip in `PreferencesDialog.cpp:273-275` and update `Tests/BrushSmokeMainPart3.h:216-256`.
- **Non-Goals:**
  - Do **not** change `ItemType::isBorder()` blindly across `Rendering/` (audit callers or introduce a separate `isBrushBorder` check via `BrushRegistry`, matching Redux's `isBorder()` vs `isBorderLayer()` split).
  - Do **not** add house/flag/zone-wiping checkboxes unless separately scoped (avoid scope creep; Redux keeps `EraserBrush` focused on items/borders/ground).
  - Do **not** port Redux globals (`g_settings`).

### 2. Cross-Plan Dependencies

- **`waypoint-brush.md`:** If any future "erase metadata" option wipes waypoints, it depends on `HistoryManager` waypoint deltas from `waypoint-brush.md`. Default RME-parity behavior removes that data-loss bug immediately by not erasing waypoints.
- **`zone-brush` / `flag-brush` / `creature-brush` / `spawn-brush` / `house-brush`:** Users erase flags, OTBM 5 zones, creatures, spawns, and houses using those brushes' `Ctrl` undraw modes — verify each has working `undraw()` (note: `HouseBrush` and `FlagBrush` already exist).
- **`ground-brush.md` / `wall-brush.md` / `table-brush` / `carpet-brush`:** `EraserResolver::resolve()` invokes `GroundBrush::rebuildTile()`, `WallBrush::rebuildTiles()`, `TableBrush::rebuildTile()`, and `CarpetBrush::rebuildTile()` on `affected` (3×3 neighborhood).
- **`optional-border-brush.md`:** Erasing a mountain tile's ground during `Ctrl+Eraser` triggers `GroundBrush::rebuildTile()`, which automatically cleans stale `optional_border_` flags on adjacent void tiles once `optional-border-brush.md` lands.

### 3. Architecture & Layer Compliance

- `Brushes/Types/EraserBrush.{h,cpp}`: pure brush logic reading `DrawContext` (`ctx.brushSettings`, `ctx.brushRegistry`, `ctx.clientData`, `ctx.specialAction`). No UI or Rendering includes.
- `Services/Autoborder/AutoborderEngine.cpp`: add `EraserResolver` (note: keep file <= 500 lines; if combining with `OptionalBorderResolver` pushes `AutoborderEngine.cpp` over 500 lines, extract resolvers into `Services/Autoborder/AutoborderResolvers.cpp` and add to `CMakeLists.txt`).
- `Services/Preview/BrushPreviewFactory.cpp`: optional `AutoborderBrushPreviewProvider` (or hybrid showing red tint + removed/rebuilt preview).
- `UI/PreferencesDialog.cpp`: tooltip text update only.
- Run `python tools/check_arch.py` after edits.

### 4. Ordered Implementation Steps

1. **Add clean brush-border predicate helper (`Brushes/Types/EraserBrush.cpp` or `BrushRegistry`):**
   - Add `bool BrushRegistry::isRegisteredBorderItem(uint16_t itemId) const` checking `getBorderItemMetadata(itemId) != nullptr` or any `GroundBrush` owning it with `isBorderItem(itemId)`.
   - Leave `Domain::ItemType::isBorder()` untouched for rendering (or rename in a separate refactor if desired — out of scope here) and **stop calling `type->isBorder()` inside `EraserBrush`**.
2. **Rewrite `EraserBrush::draw()` & `EraserBrush::undraw()` (`Brushes/Types/EraserBrush.{h,cpp}`):**
   - Add `struct EraseOptions { bool eraseGround = false; bool leaveUnique = true; };` (or `void undraw(Domain::ChunkedMap &map, Domain::Tile *tile, const DrawContext &ctx)` helper called by `EraserResolver` and `BrushController` — keeping `IBrush::undraw(map, tile)` override delegating with safe defaults `{.eraseGround = true, .leaveUnique = true}` or using stored `registry_`/`settings_` pointers only as fallback).
   - **Preferred clean API (no hidden mutable globals):** add `void applyErase(Domain::Tile &tile, const DrawContext &ctx, bool superUndraw) const;` on `EraserBrush`.
     - `const bool leaveUnique = ctx.brushSettings ? ctx.brushSettings->getEraserLeaveUniqueItems() : true;`
     - Remove from `tile.items`:
       - If `!superUndraw` (`draw()`): preserve when `leaveUnique && (item->isComplex() || isBrushBorder(item, ctx))`.
       - If `superUndraw` (`undraw()`): preserve when `leaveUnique && item->isComplex()` (borders **are** erased!).
     - Ground (only when `superUndraw`):
       - If `auto *g = tile.getGround()`: remove if `!leaveUnique || !g->isComplex()`, clearing `ground_brush_id`, `optional_border_`, `optional_border_brush_id`.
     - Do **not** wipe flags, `zone_ids`, `house_id`, `house_exit`, `waypoints`, `creature`, or `spawn`.
     - Return `bool changed` from `applyErase()` and call `map.markChanged()` only when `changed == true`.
   - Remove dead hardcoded `eraseGround_`, `eraseItems_`, `eraseCreatures_`, `eraseSpawns_` fields (or convert to explicit documented defaults matching RME).
3. **Wire `superUndraw` in `BrushController` (`Brushes/BrushStroke.cpp`, `BrushStrokeModes.cpp`):**
   - In `eraseRecordedPosition()` / `eraseRecordedPositions()`, `PlacementMode::Erase` already flows through `AutoborderEngine::plan()`. When `AutoborderEngine` returns `Unsupported` (e.g., `auto_border == false`), call `eraserBrush->applyErase(*tile, createDrawContext(strokeModifiers_), true)` instead of `undraw()` without `DrawContext`.
   - Also check `paintRecordedPosition()` / `paintRecordedPositions()` when `auto_border == false`: calls `draw()` with `superUndraw = false`.
4. **Add `EraserResolver` (`Services/Autoborder/AutoborderEngine.cpp`):**
   - `canResolve`: `intent.brush && intent.brush->getType() == BrushType::Eraser`.
   - `applyIntent`: clone tile from `sourceMap` into `scratchMap` (never create empty tiles); call `eraserBrush->applyErase(*tile, intent.context, intent.mode == PlacementMode::Erase)`.
   - `resolve`: on every `pos` in `affected` (3×3 neighborhood):
     - If `!tile`, continue.
     - Rebuild borders/walls/tables/carpets present on `tile` or neighbors via registry lookups: `WallBrush::rebuildTile`, `TableBrush::rebuildTile`, `CarpetBrush::rebuildTile`, and `GroundBrush::rebuildTile` (matches Redux `draw_operations.cpp:185-190` order: wall -> table -> carpet -> ground border!).
     - Remove `tile` from `scratchMap` if `tile->isEmpty()`.
   - Verify `AutoborderEngine::plan()` leaves `map` unmutated and `sameTileState` prunes unchanged tiles.
   - Guard line count <= 500 (split `AutoborderResolvers.cpp` if adding both `OptionalBorderResolver` and `EraserResolver`).
5. **Update preview & tooltip:**
   - `Services/Preview/BrushPreviewFactory.cpp:143-148`: evaluate switching `EraserBrush` to `AutoborderBrushPreviewProvider` (note: removing items yields a tile diff showing the bare ground/rebuilt borders; verify `PreviewOverlay` visually distinguishes deletions clearly, or keep a subtle red border tint around affected tiles).
   - `UI/PreferencesDialog.cpp:273-275`: update tooltip to `"Preserve complex items (containers with contents, action/unique IDs, text, teleports, charges), borders on left-drag, and complex ground on Ctrl-drag for Eraser and Doodad brushes."`
6. **Update `Tests/BrushSmokeMainPart3.h:216-256`:**
   - Replace the old assertion expecting flags/house/waypoint/spawn/ground wipes with assertions matching the new RME-parity contract.

### 5. Data / XML Updates

None required.

### 6. Verification & Test Plan

- **Architecture guard:** `python tools/check_arch.py`
- **Build & run tests:**
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 AutoborderSmoke -Test`
  - `.\tools\build.ps1 DoodadContextSmoke -Test`
  - `.\tools\build.ps1 OtbmV5GzipTests -Test`
- **Concrete `require(...)` cases:**
  - `EraserBrush::draw()` with `leaveUnique = true`:
    - Removes plain stacked item; preserves `action_id > 0` item, `unique_id > 0` item, container with child item, registered border item (`BorderBlock` metadata); preserves ground, spawn, creature, `ProtectionZone`, `house_id`, waypoint, and OTBM 5 `zone_ids`.
    - Removes non-border clip item (`AlwaysOnBottom && topOrder == 1` NOT in `BrushRegistry` border metadata) — verifies `isBorder()` vs `isBorderLayer()` fix!
  - `EraserBrush::draw()` with `leaveUnique = false`:
    - Removes plain item, complex item (`action_id > 0`), and registered border item; still keeps ground, flags, houses, waypoints, `zone_ids`.
  - `EraserBrush::undraw()` (`Ctrl` super-undraw) with `leaveUnique = true`:
    - Removes plain item, plain border item, and plain ground; preserves complex item and complex ground (`ground->action_id > 0`).
  - `EraserBrush::undraw()` with `leaveUnique = false`:
    - Removes plain ground, complex ground, borders, and complex items; still preserves tile flags / `zone_ids` / houses / waypoints (or leaves tile intact if metadata remains).
  - `AutoborderEngine::plan()` with `EraserBrush`:
    - Erasing ground on a tile next to another ground with borders updates neighbor borders in the returned `TileDiffList` without mutating source map.
    - Erasing one wall/table/carpet segment realigns adjacent neighbor segments.
  - No-op erase on empty tile returns `changed == false` and does not call `map.markChanged()`.

### 7. Definition of Done

- [ ] `EraserBrush` respects `BrushSettingsService::getEraserLeaveUniqueItems()` for items, borders, and ground.
- [ ] `Ctrl` super-undraw erases ground and borders (preserving complex items/ground when `leaveUnique == true`).
- [ ] `EraserBrush` no longer wipes flags, houses, house exits, waypoints, creatures, spawns, or OTBM 5 `zone_ids`.
- [ ] Border preservation checks `BrushRegistry` border metadata (not `ItemType::isBorder()` clip heuristic).
- [ ] `EraserResolver` rebuilds adjacent walls, tables, carpets, and ground borders on both preview and commit.
- [ ] `PreferencesDialog.cpp:273-275` tooltip updated accurately.
- [ ] `Tests/BrushSmokeMainPart3.h` updated and `python tools/check_arch.py` passes (all files <= 500 lines).
- [ ] `BrushSmoke`, `AutoborderSmoke`, `DoodadContextSmoke`, and `OtbmV5GzipTests` pass via `.\tools\build.ps1 <Target> -Test`.
