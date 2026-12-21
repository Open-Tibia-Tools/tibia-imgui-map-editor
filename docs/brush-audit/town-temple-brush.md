# TownTempleBrush — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Verdict: Partial (Hybrid Workflow Recommended)**

- ImGui replaces Redux's `TownTempleBrush` with `EditTownsDialog` + `TownPickController`: a non-modal multi-town editor with an embedded minimap preview and live animated pin — objectively **better UX** for editing multiple towns at once (`Intentional Divergence — ImGui Better`).
- However, the current implementation has **two P0 bugs**: (1) `TownPickController` does not consume map clicks (bleeds through to active brush/selection), lacks dialog-occlusion/ground checks, and pressing `Escape` closes the **entire** `EditTownsDialog` (losing unsaved edits) instead of cancelling pick mode; and (2) **no undo/redo** exists for town temple moves or town CRUD (`HistoryManager` is bypassed).
- Key parity gaps remain: `ViewSettings::show_towns` is dead config (no menu binding or main-map overlay), Town ID editing + house-cascade/validation are missing, no quick-access Town Palette exists, and `EditTownsDialog.cpp` orders footer buttons `[Cancel] [Apply] [OK]` (violating `AGENTS.md` Pattern A).

### 2. How It Works in RME Redux

- **Brush shell (callback + direct move):** `source/brushes/town/town_temple_brush.h:26-97`, `town_temple_brush.cpp:25-57`.
  - `canDrag() == false`, `canSmear() == false`, `oneSizeFitsAll() == true`, `getCursor() == BrushCursor::Crosshair`, `getLookID() == 0`.
  - `canDraw(map, position)` (`town_temple_brush.cpp:40-49`): returns `false` if `!map || !position.isValid() || (!hasPlacementCallback() && draw_town == 0)` or if `!tile || !tile->hasGround()`.
  - `draw()`/`undraw()` call `ASSERT(false)`.
  - Supports one-shot `on_placement_callback_` and `on_cancel_callback_` (used by `EditTownDialog` "Pick from Map").
- **Dispatch & undo/redo:** `source/editor/operations/draw_operations.cpp:355-386`.
  - Callback mode invokes `invokePlacementCallback(offset)` and calls `g_gui.SelectPreviousBrush()`.
  - Palette direct mode pushes `Change::Create(town, offset)` (`CHANGE_MOVE_TOWN_TEMPLE`, `source/editor/action.h:47, 60-63`), handled in `source/editor/action.cpp:601-634`: decrements old tile `town_count`, increments new tile `town_count`, swaps `pos`, marks both tiles dirty in change tracker and minimap, then restores previous brush and refreshes palettes.
  - `Escape` (`source/rendering/ui/keyboard_handler.cpp:127-136`) invokes cancel callback and calls `g_gui.SelectPreviousBrush()` (does not clear selection or drop dialog edits). Closing a tab invokes cancel (`source/ui/map_tab.cpp:60-61`).
- **Town Palette:** `source/palette/town/town_palette.h:19-62`, `town_palette.cpp:56-738`. Filterable/sortable NanoVG card list showing `#index`, `TownTemple` icon, name, temple coordinates, and house count; 2×2 buttons (`Add`, `Edit`, `Remove`, `Set Temple`); double-click Go To; right-click context menu. Removing a town with houses warns and unlinks `house->townid = 0` (`town_palette.cpp:678-698`).
- **EditTownDialog (modal per town):** `source/palette/town/edit_town_dialog.cpp:38-341`. Validates non-empty name, valid bounds, and unique ID (`1–65535`). Changing an ID with linked houses opens `TownIdWarningDialog` offering `Update Houses`, `Keep Old IDs`, or `Cancel` (`edit_town_dialog.cpp:38-85, 267-299`). `TownDeleteDialog` exists for cascading delete (`edit_town_dialog.cpp:90-130`).
- **Overlay & preview:** `TileLocation::town_count` (`source/map/map_region.h:99-105`), `ChunkCacheManager` (`chunk_cache_manager.cpp:845-846`), `MarkerDrawer` (`marker_drawer.cpp:28-31`, `TileIndicatorType::TownTemple` "TOWN"), `MapOverlayCollector` tooltip (`map_overlay_collector.cpp:259-272`), and `BrushOverlayDrawer` hover indicator (`brush_overlay_drawer.cpp:553, 583-586`).
- **OTBM serialization:** `source/io/otbm/town_serialization_otbm.cpp:24-90` rejects duplicate IDs, empty names, or `x == 0 || y == 0`; always emits `OTBM_TOWNS`.

### 3. How It Works in Tibia ImGui

- **Architecture:** No `TownTempleBrush` class (and no `BrushType::TownTemple` enum value in `Brushes/Core/IBrush.h:34-52`). Uses `UI::EditTownsDialog` (`UI/Dialogs/EditTownsDialog.h:18-94`, `EditTownsDialog.cpp:1-459`, `EditTownsDialogState.cpp:1-148`) + `Presentation::TownPickController` (`Presentation/Dialogs/TownPickController.h:15-26`, `TownPickController.cpp:6-35`), both owned by value in `Application/DialogContainer.h:33, 43`.
- **Triggers & wiring:** `EDIT_TOWNS` (`Ctrl+T`, `Services/HotkeyRegistry.cpp:192`) wired in `Application/CallbackMediator.cpp:103-117, 369` and `CallbackMediatorUi.cpp:128`. Rendered every frame in `Application/Frame/RenderOrchestrator.cpp:211-213`: `dialogs.edit_towns.render()` followed immediately by `dialogs.town_pick_controller.processPickMode({&dialogs.edit_towns, ctx.map_panel})`.
- **Dialog UX (`EditTownsDialog.cpp`):**
  - Non-modal 3-panel window (`940×580`): Left = Towns list (`Add` / `Remove` with modal `Remove Town?` disabled when `map_->hasTownWithHouses(town_id)`), Center = live `Rendering::MinimapRenderer` with scroll-wheel zoom and animated yellow pin, Right = Name, read-only ID, X/Y/Z inputs (`Z` clamped `0–15`), `Change Temple Position` (`SC::DANGER` red), `Go To Position` (`SC::INFO`).
  - Footer (`EditTownsDialog.cpp:368-415`): hardcoded `button_w = 110.0f` in order **`[Cancel] [Apply] [OK]`**.
  - Pressing `Escape` (`EditTownsDialog.cpp:417-421`) unconditionally sets `is_open_ = false` and `is_picking_position_ = false`, discarding all unsaved edits.
  - Draws a bouncing pin on `ImGui::GetForegroundDrawList()` (`EditTownsDialog.cpp:436-445`) whenever `screen_pos.x >= 0 && screen_pos.y >= 0`, ignoring viewport clipping and active floor `z`.
- **Pick mode (`TownPickController.cpp:6-35`):** Checks `ImGui::IsMouseClicked(0)` inside the raw `vp_pos`/`vp_size` rect without checking window occlusion, without suppressing `MapInputController::onLeftDragStart()`, and without validating `pos` or `tile->hasGround()`.
- **State commit (`EditTownsDialogState.cpp:77-101`):** `applyChangesToMap()` removes deleted towns and calls `map_->updateTown()` for **every** entry (even unmodified ones), directly mutating `ChunkedMap::towns_` with no `HistoryManager` recording and no empty-name / `x == 0 || y == 0` validation. `Add` defaults new towns to `(0, 0, 7)` (`EditTownsDialog.cpp:127`).
- **Overlay & I/O:** `Services/ViewSettings.h:74` declares `bool show_towns = false;` (persisted in `ViewSettings.cpp:71, 136`, cleared in `IngamePreviewRenderer.cpp:53`, listed in `MenuBarTomlTests.cpp:114`), **but has no `MenuBarActions.cpp` binding and no overlay renderer**. OTBM read/write works properly in `IO/Otbm/OtbmFastMetaParser.cpp:50-72` and `OtbmWriterEntry.cpp:227-251` (skips invalid positions with warning).

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| Edit town name & temple X/Y/Z | Modal 1-town dialog | Non-modal multi-town dialog + inline minimap + live pin | Better | Intentional Divergence — ImGui Better |
| Pick temple position on map | `TownTempleBrush` (consumes click, checks ground, Esc cancels pick) | `TownPickController` (bleeds click, no occlusion/ground check, Esc closes dialog) | Broken | P0 |
| Undo / redo temple move & town CRUD | `CHANGE_MOVE_TOWN_TEMPLE` (`action.cpp:601-634`) | None (bypasses `HistoryManager`) | Missing | P0 |
| Main-map temple overlay & tooltips (`SHOW_TOWNS`) | `MarkerDrawer` + `ChunkCacheManager` + `MapOverlayCollector` | `ViewSettings::show_towns` exists, never bound or rendered | Missing | P1 |
| Town ID editing + house-cascade dialog | `TownIdWarningDialog` (`edit_town_dialog.cpp:267-299`) | Read-only ID | Missing | P1 |
| Empty name / `(0,0)` / duplicate ID validation | Validated before commit | Unvalidated; `Add` defaults to invalid `(0, 0, 7)` | Missing | P1 |
| Removing town with houses | Warns and unlinks houses (`town_palette.cpp:678-698`) | Blocked cleanly (`hasTownWithHouses`) with tooltip | Partial (safer default) | P1 |
| Town Palette (quick list, house counts, filter, sort, Set Temple) | `town_palette.cpp:56-738` | None (must open `Ctrl+T` dialog) | Missing | P1 |
| Dialog CTA button order & emphasis | `[OK] [Cancel]` | `[Cancel] [Apply] [OK]` + red `Change Temple Position` | Violation | P1 |
| Viewport-clipped, floor-aware selected pin | World-space indicator | Unclipped `GetForegroundDrawList()`, ignores `z` | Partial | P2 |
| Only mark map dirty when actually changed | Marks dirty on real diff | `updateTown()` called for all towns | Partial | P2 |
| Tab-close safety during pick mode | Invokes cancel callback (`map_tab.cpp:60-61`) | `refreshFromActiveMap()` resets list silently | Partial | P2 |
| OTBM `OTBM_TOWNS` read/write | `town_serialization_otbm.cpp:24-90` | `OtbmFastMetaParser.cpp:50-72`, `OtbmWriterEntry.cpp:227-251` | Full | - |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Multi-town non-modal `EditTownsDialog`** with dirty highlighting (`*` + yellow tint), batch `Apply`/`OK`, and embedded `MinimapRenderer` with scroll-wheel zoom and live pin.
- **Safer deletion default** (`hasTownWithHouses()` blocks accidental orphan houses until user explicitly unlinks or confirms).
- **Decoupled `DialogContainer` value ownership** with explicit `CallbackMediator` wiring — zero globals (`g_gui`, `g_brush_manager`, `g_minimap`).
- **No nested `wxEventLoop`** (`town_palette.cpp:583, 601`) — pick mode runs cleanly inside the main frame loop.
- **No redundant `TileLocation::town_count` counter** that can drift out of sync with `ChunkedMap::towns_`.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **Objective Verdict on `TownTempleBrush` vs `TownPickController`:** Do **not** blindly replace ImGui's pick mode with a permanent `BrushType::TownTemple` brush in the main brush bar. Keep **`EditTownsDialog` + a proper input-consuming pick mode** (hybrid): it gives better multi-town UX, avoids cluttering `BrushRegistry` with a modal one-shot brush, and avoids Redux's nested `wxEventLoop` hazard. Only add a lightweight `TownPalette` quick-trigger that reuses the same `TownPickController` session state (never a second code path).
- **[P0] `TownPickController` click bleed-through, occlusion, ground check, and Esc bug** (`Presentation/Dialogs/TownPickController.cpp:6-35`; `UI/Dialogs/EditTownsDialog.cpp:417-421`). Clicking the map simultaneously paints/selects underneath; clicking inside `EditTownsDialog` over the viewport picks the hidden tile behind it; allows picking void/non-grounded tiles; pressing `Escape` closes the entire dialog and discards unsaved edits instead of cancelling pick mode.
- **[P0] No undo/redo for town temple changes or CRUD** (`UI/Dialogs/EditTownsDialogState.cpp:77-101`). Directly mutates `ChunkedMap::towns_` bypassing `HistoryManager`. Redux supports `CHANGE_MOVE_TOWN_TEMPLE` (`action.cpp:601-634`).
- **[P1] Unimplemented `show_towns` overlay & menu binding** (`Services/ViewSettings.h:74`). Defined, persisted, tested in `MenuBarTomlTests.cpp:114`, and cleared in `IngamePreviewRenderer.cpp:53`, yet neither bound in `MenuBarActions.cpp` nor drawn by any overlay.
- **[P1] Missing validation & Town ID editing / house-cascade** (`EditTownsDialog.cpp:127, 273-278`; `EditTownsDialogState.cpp:77-101`). `Add` initializes `(0, 0, 7)` (dropped on OTBM save at `OtbmWriterEntry.cpp:230`). No empty-name check, no duplicate-ID check, no ID edit with house cascade/unlink option.
- **[P1] `AGENTS.md` / `cta-first-ui` violations** (`UI/Dialogs/EditTownsDialog.cpp:333-341, 368-415`). Footer places `Cancel` first (`[Cancel] [Apply] [OK]`) instead of Pattern A (`[Apply] [OK] [Cancel]`) with uniform width `max(calcW...)`. `Change Temple Position` is non-destructive yet styled in `SC::DANGER` red.
- **[P1] No `TownPalette` panel** (vs Redux `source/palette/town/town_palette.*`). Requires opening `Ctrl+T` even just to jump to a temple or view house counts per town.
- **[P2] Unclipped / floor-agnostic foreground pin & ad-hoc font scaling** (`EditTownsDialog.cpp:230, 430, 436-445`). Draws over docked panels, ignores `tpos.z == current_floor`, checks `screen_pos >= 0` instead of viewport rect, and scales icons by `GetFontSize() * 2.5f` instead of `Typography` / vector drawing.
- **[P2] Unnecessary dirtying & stale tab handling** (`EditTownsDialogState.cpp:29-53, 91-98`). Calls `updateTown()` even for unchanged towns and resets `is_picking_position_` silently only if `active_map != last_map_` next frame.
- **[P2] Unused header include** (`Presentation/Dialogs/TownPickController.h:5`). Includes `ImGuiNotify.hpp` directly in the header though unused there.
- **[Intentional Divergence — ImGui Better]** Multi-town non-modal editor, live embedded minimap preview, and blocking deletion of towns with linked houses by default.

### 7. Related data/ & XML Findings

- Towns are stored purely inside OTBM (`OTBM_TOWNS`/`OTBM_TOWN`); no `data/` XML files or `BrushXmlReader` entries exist in either repo.
- `OtbmFastMetaParser.cpp:50-68` and Redux `town_serialization_otbm.cpp:24-73` share identical rejection rules (duplicate ID, empty name, `x == 0 || y == 0`; ImGui also rejects `z > 15`).

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals:**
  1. Make `TownPickController` modal-safe: consume left clicks before `MapInputController`, honor `ImGui::IsWindowHovered`/occlusion, validate `pos.isValid() && tile && tile->hasGround()`, and intercept `Escape` to cancel pick mode only (keeping `EditTownsDialog` open and unsaved edits intact).
  2. Add reversible undo/redo for town add/update/remove/temple-move in `HistoryManager`.
  3. Wire `ViewSettings::show_towns` in `MenuBarActions.cpp` and add `TownOverlay` (gold marker + tooltip on active floor) in `OverlayManager`.
  4. Fix `EditTownsDialog` validation (non-empty name, `x > 0 && y > 0 && z <= 15`, unique ID), default new town position to active camera center, fix footer order to Pattern A `[Apply] [OK] [Cancel]` with uniform `max(calcW...)`, and replace `SC::DANGER` on `Change Temple Position` with `SC::INFO` or neutral accent.
  5. Clip the live viewport pin to the map viewport and gate by `tpos.z == active_floor`.
  6. Add a concise `UI/Panels/TownPalettePanel` (optional follow-up step) reusing `TownPickController` and `EditTownsDialog`.
- **Non-Goals:**
  - Do **not** add a `BrushType::TownTemple` brush to `Brushes/Core/IBrush.h` or `BrushRegistry` (keep the hybrid dialog + pick-mode design).
  - Do **not** port Redux's `TileLocation::town_count` counter or nested `wxEventLoop`.
  - Do **not** silently cascade-delete houses when deleting a town (keep explicit user choice: unlink or cancel).

### 2. Cross-Plan Dependencies

- **`waypoint-brush.md`:** Shares the `HistoryEntry` metadata-delta design (`pending_waypoint_deltas_` / `pending_town_deltas_` in `Domain/History/HistoryEntry.h` & `HistoryManager.*`). Implement both delta lists in one clean change to avoid duplicate plumbing.
- **`house-brush`:** Optional Town ID change with house-ID cascade needs `ChunkedMap::updateTownIdForHouses(uint32_t oldId, uint32_t newId)` (plus house-ID snapshot/delta if undoable).
- **`MapInputController` / `RenderOrchestrator`:** Guarding `MapInputController` input while `TownPickController` is active keeps pick mode from painting or dragging.

### 3. Architecture & Layer Compliance

- `Domain/History/`: `TownDelta` struct + `recordTownChange()` (zero outer-layer deps).
- `Domain/ChunkedMap.{h,cpp}`: add `updateTownId()` / `updateTownIdForHouses()` / `isValidTemplePosition(const Position&)` (pure domain).
- `Presentation/Dialogs/TownPickController.{h,cpp}`: remove unused `ImGuiNotify.hpp` include from `.h`; take `EditorSession*` or `const Domain::ChunkedMap*` + `is_map_hovered` callback so ground/occlusion validation is explicit and testable.
- `Presentation/Overlays/TownOverlay.{h,cpp}`: new overlay owned by `OverlayManager` (remember to add `.cpp` to `ImguiMapEditor/CMakeLists.txt`!).
- `UI/Dialogs/EditTownsDialog.cpp`: already **459 lines** — keep <= 500 lines (move pin drawing or footer/validation helpers into `EditTownsDialogState.cpp`, currently 148 lines).
- Follow `AGENTS.md`: Pattern A footer `[Apply] [OK] [Cancel]`, uniform `max(calcW...)` width, ASCII-safe strings, `Typography::ScopedFont`. Verify with `python tools/check_arch.py`.

### 4. Ordered Implementation Steps

1. **Domain helpers (`Domain/ChunkedMap.{h,cpp}`):**
   - Add `static bool isValidTemplePosition(const Position &pos)` (`pos.x > 0 && pos.y > 0 && pos.z >= 0 && pos.z <= Config::Map::MAX_FLOOR`).
   - Add `bool changeTownId(uint32_t oldId, uint32_t newId, bool cascadeHouses);` (rejects duplicate `newId` or missing `oldId`; updates `house->town_id` when `cascadeHouses == true`).
   - Add `size_t countHousesForTown(uint32_t townId) const;` (reusable by dialog & palette).
2. **HistoryManager town deltas (`Domain/History/HistoryEntry.h`, `HistoryManager.{h,cpp}`):**
   - Define `struct TownDelta { std::optional<Domain::Town> before; std::optional<Domain::Town> after; std::vector<uint32_t> cascaded_house_ids; };` (if cascading houses on ID change).
   - Add `recordTownChange(before, after, cascadedHouseIds)` and `undo()`/`redo()` replay in `HistoryManager` (reverse order on undo, forward order on redo; calls `markChanged()`).
3. **Fix `TownPickController` & `MapInputController` isolation:**
   - Remove `#include "ImGuiNotify.hpp"` from `TownPickController.h:5`.
   - Extend `TownPickController::Context` with `const Domain::ChunkedMap *map`, `bool is_viewport_hovered`, and `std::function<void()> on_cancel`.
   - In `Application/Frame/RenderOrchestrator.cpp:211-213`, evaluate pick mode **before** (or pass `isPickingPosition()` guard into) `MapInputController`: when `isPickingPosition()` is true, `MapInputController::onLeftDragStart()` must early-return without brushing or dragging.
   - Inside `TownPickController::processPickMode()`:
     - If `ImGui::IsKeyPressed(ImGuiKey_Escape)`: call `ctx.dialog->cancelPickMode()` (leaves `is_open_ = true`!) and show brief info toast `"Temple pick cancelled"`.
     - Check `ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ctx.is_viewport_hovered && in_viewport` (uses ImGui hit-testing so overlapping dialogs block picking!).
     - Validate `Domain::ChunkedMap::isValidTemplePosition(tile_pos)` and `tile && tile->hasGround()`; if invalid, keep picking active and call `showWarning("Cannot set temple position here: tile must have ground.")`.
     - On valid click, call `ctx.dialog->setPickedPosition(tile_pos)`.
4. **Fix `EditTownsDialog` validation, UX, pin clipping, & undo (`UI/Dialogs/EditTownsDialog.{h,cpp}`, `EditTownsDialogState.cpp`):**
   - Add `void cancelPickMode() { is_picking_position_ = false; }`; on `Escape` inside `EditTownsDialog::render()` (`EditTownsDialog.cpp:417-421`), cancel pick mode first and consume; only close dialog when `!is_picking_position_`.
   - Default `Add` town `temple_position` to active camera center (`on_get_camera_center_` callback) instead of `(0, 0, 7)`.
   - In `applyChangesToMap()` (`EditTownsDialogState.cpp:77-101`):
     - Validate every entry: non-empty trimmed name, `isValidTemplePosition(pos)`, unique ID. If invalid, show inline error and refuse `OK`/commit (do not close).
     - Wrap actual diffs (add, remove, modified name/pos/ID) in a single `history->beginOperation("Edit Towns", ...)` / `recordTownChange(...)` / `endOperation(...)` — skip unchanged entries!
   - Fix footer order (`EditTownsDialog.cpp:368-415`) to **Pattern A**: `[Apply] [OK] [Cancel]` right-aligned, computing `button_w = max(calcW(Apply), calcW(OK), calcW(Cancel)) + padding`.
   - Replace `SC::DANGER` on `Change Temple Position` (`EditTownsDialog.cpp:333-335`) with neutral or `SC::INFO` / `SC::WARNING` accent (reserve `SC::DANGER` strictly for destructive `Remove`).
   - Clip the viewport temple pin (`EditTownsDialog.cpp:436-445`) to `[vp_pos, vp_pos + vp_size]`, check `tpos.z == active_floor`, and use `ImDrawList` vector pin or bounded `Typography` size.
   - Keep `EditTownsDialog.cpp` <= 500 lines by moving validation/footer helpers into `EditTownsDialogState.cpp`.
5. **Implement `TownOverlay` & bind `SHOW_TOWNS`:**
   - Create `Presentation/Overlays/TownOverlay.{h,cpp}` (add `.cpp` to `CMakeLists.txt`). Register in `OverlayManager` gated by `settings.show_towns && !skip_detailed_overlays`.
   - Render gold `"TOWN"` tile frame/wash + town name label (outline, `Typography::ScopedFont`) for each `town` in `map.getTowns()` on `current_floor` inside `VisibleBounds`. Add optional hover tooltip entry when `settings.show_tooltips`.
   - Bind `"SHOW_TOWNS"` to `&view_settings_.show_towns` in `Presentation/MenuBarActions.cpp` right next to `"SHOW_WAYPOINTS"` (line 312).
6. **(Optional follow-up) Add `UI/Panels/TownPalettePanel.{h,cpp}`:**
   - Mirror `WaypointPalettePanel` with filter, sort, house-count badge, double-click Go To, and compact icon-only actions (`Add`, `Edit`, `Remove`, `Set Temple` reusing `TownPickController`).

### 5. Data / XML Updates

None required.

### 6. Verification & Test Plan

- **Architecture guard:** `python tools/check_arch.py` (confirm `EditTownsDialog.cpp` <= 500 lines and `TownOverlay.cpp` registered in `CMakeLists.txt`).
- **Build & run tests:**
  - `.\tools\build.ps1 ChunkedMapTests -Test`
  - `.\tools\build.ps1 HistoryManagerTests -Test`
  - `.\tools\build.ps1 OtbmRoundTripTests -Test`
  - `.\tools\build.ps1 MenuBarTomlTests -Test`
- **Concrete `require(...)` cases:**
  - `ChunkedMapTests.cpp`:
    - `isValidTemplePosition({0, 10, 7}) == false`, `{10, 0, 7} == false`, `{10, 10, 16} == false`, `{100, 100, 7} == true`.
    - `changeTownId(1, 5, true)` updates town ID and cascades linked houses; `changeTownId(1, 2, false)` fails when town `2` exists.
    - `countHousesForTown(id)` matches linked house count.
  - `HistoryManagerTests.cpp`:
    - Move town temple `(100, 100, 7)` -> `(120, 105, 7)` -> `undo()` restores `(100, 100, 7)` -> `redo()` restores `(120, 105, 7)`.
    - Add town -> `undo()` removes town -> `redo()` re-adds town.
    - Rename town + change ID with `cascadeHouses = true` -> `undo()` restores old town ID/name and reverts house `town_id` -> `redo()` reapplies both.
  - `MenuBarTomlTests.cpp`: verify `SHOW_TOWNS` remains valid and bound (add binding assertion if helper exposes it).
  - Manual smoke checklist (ImGui UI):
    1. Open `Ctrl+T`, click `Change Temple Position`, press `Escape` -> pick mode cancels, dialog stays open with unsaved edits intact.
    2. Click on void tile during pick mode -> rejected with warning, pick mode stays active.
    3. Click inside `EditTownsDialog` over map -> does not pick tile behind dialog.
    4. Click valid grounded tile -> temple updates, active brush does **not** paint that tile.
    5. Toggle `SHOW_TOWNS` in View menu -> gold temple marker appears on active floor only.
    6. Press `Ctrl+Z` after `Apply` -> reverts temple position.

### 7. Definition of Done

- [ ] `TownPickController` consumes left clicks, respects dialog occlusion, validates `hasGround()` + valid coords, and handles `Escape` without closing `EditTownsDialog`.
- [ ] `HistoryManager` undo/redo covers town add, remove, rename, temple move, and ID change (including cascaded houses).
- [ ] `SHOW_TOWNS` is bound in `MenuBarActions.cpp` and rendered by `TownOverlay` in `OverlayManager`.
- [ ] `EditTownsDialog` validates name/pos/ID, defaults new town to camera center, skips dirtying unmodified towns, clips pin to viewport + floor, uses Pattern A `[Apply] [OK] [Cancel]` equal-width buttons, and removes `SC::DANGER` from `Change Temple Position`.
- [ ] Unused `ImGuiNotify.hpp` removed from `TownPickController.h`.
- [ ] `TownOverlay.cpp` added to `ImguiMapEditor/CMakeLists.txt`; all files <= 500 lines.
- [ ] `python tools/check_arch.py` passes.
- [ ] `ChunkedMapTests`, `HistoryManagerTests`, `OtbmRoundTripTests`, and `MenuBarTomlTests` pass via `.\tools\build.ps1 <Target> -Test`.
