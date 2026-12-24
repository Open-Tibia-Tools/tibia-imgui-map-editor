# Canvas Tool, Brush & Selection State Architecture — Audit & Remediation Plan

- **Date:** 2026-12-24
- **Scope:** Canvas tool/mode lifecycle (`Select`, `Paint`, `Bucket`, `Magic Wand`, `Paste`, `TownTemplePick`, `Alt`-Lasso), `SelectionService` clearing and coexistence policies, hotkey/input dispatch, and multi-tab state restoration across `Core/`, `Brushes/`, `Application/`, `Controllers/`, `Presentation/`, and `UI/`.
- **Related Documents:**
  - `docs/selection-rme-parity-report.md`
  - `docs/context-menu-parity-report.md`
  - `docs/performance-antipatterns-audit.md`
  - `docs/item-database-single-source-of-truth-plan.md`
  - `docs/brush-audit/brush-core.md`
- **Reference Oracle:** Remere's Map Editor Redux (`E:\Github\remeres-map-editor-redux\source\ui\gui.cpp`, `map_tab.cpp`, `brushes\managers\brush_manager.cpp`, `rendering\ui\keyboard_handler.cpp`, `editor\managers\editor_manager.cpp`).
- **Verification Status:** Every file path, line range, and symbol cited below is `[DIRECTLY VERIFIED]` against the working tree on `2026-12-24`.

---

## 1. Context, Incident Post-Mortem & Stabilized Baseline

### 1.1 Why This Problem Exists

Remere's Map Editor Redux operates a strictly modal two-state canvas (`SELECTION_MODE` vs `DRAWING_MODE`), where transitioning into `DRAWING_MODE` unconditionally clears the map selection (`MapTab::OnSwitchEditorMode(DRAWING_MODE)` calls `editor->selection.clear()`).

ImguiMapEditor has grown far beyond a binary toggle into a **6-mechanism interactive tool stack**:

1. **Base Tools:** `Select`, `Paint`, `Bucket` (Flood Fill / Material Swap — both toggle and press-and-hold modes).
2. **Spring-Loaded / Toggled Overrides:** `Tab` Magic Wand (usable *without* dropping the active brush or Bucket mode), `Paste` preview, `TownTemplePick`, and `Alt`-held Lasso.
3. **Selection Masks:** Multi-floor `SelectionService` regions acting as optional fill masks inside `Bucket` mode and for RMB `Fill Selection with <brush>`.
4. **Brush-Specific Keyboard Actions:** `Z`/`X` preview seed stepping (`Ground`/`Carpet`/`Border` feathering and border-art), `Z`/`X` brush variation (`Doodad`/`Creature`), and `Shift+Z`/`Shift+X` in-place doodad variant cycling.
5. **Context Menu Entity Picking:** Right-clicking any map item transiently selects it for `MapContextMenu` (`Copy`, `Delete`, `Properties`, `Rotate`, `Select * Brush`).
6. **Multi-Tab Isolation:** Per-tab `EditorSession` (independent `SelectionService` and `MapBrushSessionState`) sharing a single app-scoped `BrushController`.

Because these capabilities were added incrementally without introducing a single state-transition coordinator, mode ownership fragmented across four classes (`BrushController`, `MapPanelInput`, `EditorSession`, and read-only `CanvasToolRouter`).

### 1.2 Post-Mortem: The RMB `Select Doodadbrush` -> `Z/X` & `Shift+Z/X` Regression

The failure that triggered this audit illustrates the exact cost of implicit cross-layer state coupling:

1. **Commit `165b551` (Dec 23):** Assumed `hasBrush()` and `!selection.isEmpty()` were mutually exclusive in practice (because `WorkspaceController::bindSession()` still cleared `SelectionService` on every `setBrush()`). As a result:
   - `HotkeyController::handleRotationOrVariation()` checked `!session->getSelectionService().isEmpty()` *before* checking the active brush.
   - `HotkeyController::processKey()` gated `Shift+Z`/`Shift+X` doodad cycling behind `session->getSelectionService().isEmpty()`.
2. **Commit `f26d2bc` (Dec 24 — Bucket Fill rework):** Deleted `brush_controller_.setOnBrushActivatedCallback(...)` from `WorkspaceController::bindSession()` so that selection masks would survive brush swaps in Bucket Fill mode.
3. **Collision on Real Mapping Workflow:**
   - User right-clicks a chair on the map -> `MapInputController::onRightClick()` selects that single chair (`applySingleEntrySelection`) to build `MapContextMenu` context.
   - User clicks `Select Doodadbrush` -> `CallbackMediator` calls `selectBrushFromTile()` -> `setBrush()` activates the chair `DoodadBrush` in `Paint` mode, **leaving the chair selected on the map**.
   - User presses `Z`/`X` to rotate the chair under the cursor -> `HotkeyController` sees `!selection.isEmpty()` first and **rotates the selected chair on the map** while ignoring the brush preview under the cursor.
   - User presses `Shift+Z`/`Shift+X` -> `selection.isEmpty()` is `false`, so `Shift+Z` falls through to `SHOW_ZONES` and `Shift+X` falls through to `handleRotationOrVariation(false)` (rotating the selected chair again).

### 1.3 Already-Applied Stabilization Baseline (Do NOT Re-Do or Regress)

A minimal, verified hotfix is already in place on disk (`python tools/check_arch.py` OK, `76/76` headless CTest passing, `plan-auditor` `VERDICT: PASS`):

- **`Application/CallbackMediator.cpp:534-542`:** Wires `ctx.brush_controller->setOnBrushActivatedCallback(...)` to call `session->clearSelection()` whenever `!ctx.brush_controller->isBucketModeActive()`.
- **`Brushes/BrushController.{h,cpp}` & `Brushes/BrushBucketOps.cpp`:** Added `restoreLastBrushForTool(Core::CanvasBaseTool)` so `Select -> Bucket` entry paths (`setActiveTool(Bucket)`, `toggleBucketMode` with `!map_` guard first, `beginBucketHold`, and `toggleSelectionTool` resuming `Bucket`) pre-set `activeTool_ = Bucket` before `applyResolvedSelection`, keeping selection masks intact while `Select -> Paint` clears selection.
- **`Brushes/BrushEntityHistory.cpp:209-219`:** Added a local RAII `ScopedBoolGuard` over `suppressBrushActivatedCallback_` inside `restoreMapScopedBrushState()` so tab switches restoring `House`/`HouseExit`/`Waypoint`/`Zone` brushes do not wipe the target tab's selection.
- **`Controllers/HotkeyController.cpp:231-239, 377-413`:** Prioritized active `Paint`-mode brushes (`!isBucketModeActive()`) ahead of `SelectionActions::rotateSelection` for `Z`/`X` and removed the `selection.isEmpty()` blocker for `Shift+Z`/`Shift+X` on active `Paint`-mode `DoodadBrush`.
- **Regression Coverage:** `Tests/BrushActivationRotationTests.h` (run via `Tests/CanvasToolRouterTests.cpp`) and updated `Tests/DoodadContextSmoke.cpp:319-337`.

This hotfix is safe and ships cleanly, **but** it relies on callback ordering, a suppression flag, and pre-set state tricks that mask six underlying architectural defects cataloged below.

---

## 2. Detailed Architectural Findings (`ST-01` .. `ST-06`)

### `ST-01` — Split Tool State Across 4 Uncoordinated Owners

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Status** | `[DIRECTLY VERIFIED]` |
| **Files & Lines** | `ImguiMapEditor/Brushes/BrushController.h:557-570`, `UI/Map/MapPanelInput.h:58-63, 75-100, 175-235`, `Application/EditorSession.h:89-115`, `UI/Map/Tools/CanvasToolRouter.{h,cpp}`, `UI/Map/MapPanel.cpp:140-162` |
| **Anchors** | `BrushController::activeTool_`, `MapPanelInput::magic_wand_toggled_`, `EditorSession::isPasting()`, `resolveActiveToolState()` |
| **Symptom / Trigger** | Every controller independently reconstructs "what mode am I in?" from partial boolean flags instead of consulting one authoritative state machine. |
| **Affected Tests** | `CanvasToolRouterTests`, `WallUxFeaturesTests`, `DoodadContextSmoke` |

- **Mechanism & Evidence:**
  - `BrushController` owns `activeTool_` (`Select`/`Paint`/`Bucket`), `lastPaintOrBucketTool_`, `currentBrush_`, `lastBrushSelection_`, `bucketHoldActive_`, `bucketHoldReturnTool_`, `bucketIgnoreCtrlUntilReleased_`, and `townTempleBrush_`.
  - `MapPanelInput` (in `UI/Map/`) owns `magic_wand_toggled_`, `lasso_mode_`, `is_drag_selecting_`, `is_panning_`, `bucket_hold_suppressed_until_release_`, and `was_bucket_hold_active_`.
  - `EditorSession` owns `isPasting()` and `SelectionService`.
  - `CanvasToolRouter::resolveActiveToolState()` is a **read-only per-frame projection** built only inside `MapPanel::render()` (`MapPanel.cpp:140-156`) for cursor/preview rendering. Neither `HotkeyController`, `MapInputController`, `CallbackMediator`, nor `BrushesPanel` receives or transitions through it.

---

### `ST-02` — Dual Representation of `Select` vs `Paint` (`hasBrush()` vs `activeTool_`) & Destructive `clearBrush()`

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Status** | `[DIRECTLY VERIFIED]` |
| **Files & Lines** | `Brushes/BrushController.h:127, 163-169`, `Brushes/BrushController.cpp:270-325`, `Brushes/BrushBucketOps.cpp:74-140`, `UI/Ribbon/Panels/BrushesPanel.cpp:128-174`, `UI/Map/MapPanel.cpp:175-176`, `UI/Map/MapPanelInput.cpp:422-423`, `UI/Map/MapPanelSelectionInput.cpp:151-152, 189-190` |
| **Anchors** | `BrushController::hasBrush()`, `clearBrush()`, `lastBrushSelection_`, `restoreLastBrushForTool()`, `getEffectiveBrushForFill()` |
| **Symptom / Trigger** | Adding any mode transition requires synchronizing both `currentBrush_` nullability and `activeTool_` enum state across 50+ call sites. |
| **Affected Tests** | `BrushCoreTests`, `CanvasToolRouterTests`, `TechnicalEraserNavTests` |

- **Mechanism & Evidence:**
  - Production code currently has **28 `hasBrush()` call sites** and **23 `getActiveTool()` / `isBucketModeActive()` / `isBucketHoldActive()` call sites** across `Brushes/`, `Controllers/`, `Application/`, `UI/Map/`, `UI/Ribbon/`, and `UI/Windows/Palettes/`.
  - Four UI sites even query `(brush_controller_ && brush_controller_->hasBrush()) || (input_controller && input_controller->hasBrush())` redundantly (`MapPanel.cpp:175-176`, `MapPanelInput.cpp:422-423`, `MapPanelSelectionInput.cpp:151-152, 189-190`), even though `MapInputController::hasBrush()` (`MapInputController.cpp:477`) merely forwards to `brush_controller_->hasBrush()`.
  - Because `clearBrush()` sets `currentBrush_ = nullptr` and snapshots the brush into `lastBrushSelection_`, entering `Select` mode destroys the live brush pointer. Every caller that still needs the remembered brush — `BrushesPanel` (`hasBrush() || canRestoreLastBrush()`), `MapContextMenu` (`getEffectiveBrushForFill()`), `Space` (`toggleSelectionTool()`), `Ctrl+D` (`toggleBucketMode()`, `beginBucketHold()`, `setActiveTool(Bucket)`) — must dance through `lastBrushSelection_` restoration logic.

---

### `ST-03` — Implicit Selection-Clearing Side Effects & Asymmetric Tool Transitions

| Field | Value |
| --- | --- |
| **Severity** | `HIGH` |
| **Status** | `[DIRECTLY VERIFIED]` |
| **Files & Lines** | `Application/CallbackMediator.cpp:534-542`, `Brushes/BrushController.cpp:108-167`, `Brushes/BrushBucketOps.cpp:111-120, 225-233`, `Brushes/BrushEntityHistory.cpp:209-219`, `UI/Ribbon/Panels/BrushesPanel.cpp:146-175` |
| **Anchors** | `onBrushActivated_`, `suppressBrushActivatedCallback_`, `setActiveTool(Paint)`, `cancelBucketMode()` |
| **Symptom / Trigger** | `Select -> Paint` clears selection, whereas `Bucket -> Paint` leaves selection lingering in Paint mode. |
| **Affected Tests** | `CanvasToolRouterTests`, `BrushActivationRotationTests` |

- **Mechanism & Evidence:**
  - `BrushController::setBrush()` has no `ActivationReason` parameter; it cannot tell whether it was invoked by a user clicking a palette tile, a context menu `Select * Brush`, a `Bucket` brush swap, or a tab switch restoring a saved map-scoped brush.
  - To prevent unwanted clears, the codebase currently relies on two implicit conventions:
    1. `CallbackMediator.cpp:536-543` inspects `ctx.brush_controller->isBucketModeActive()` inside the `onBrushActivated_` lambda (requiring `restoreLastBrushForTool()` to pre-set `activeTool_ = Bucket` *before* `setBrush()` runs).
    2. `BrushEntityHistory.cpp:211-219` sets a private `suppressBrushActivatedCallback_` flag during `restoreMapScopedBrushState()`.
  - **Concrete asymmetry still present today:**
    - Clicking Ribbon `[Paint]` from `Select` mode (`BrushesPanel.cpp:154` -> `setActiveTool(Paint)`) sees `currentBrush_ == nullptr` -> calls `restoreLastBrush()` -> `setBrush()` -> fires `onBrushActivated_` -> **clears selection**.
    - Clicking Ribbon `[Paint]` from `Bucket` mode (`BrushBucketOps.cpp:111-120`) or toggling `Ctrl+D` off (`cancelBucketMode()`, `BrushBucketOps.cpp:225-233`) sees `currentBrush_ != nullptr` -> skips `setBrush()` -> **never fires `onBrushActivated_`** -> enters `Paint` mode with the selection mask still active on the map.

---

### `ST-04` — Triple-Overloaded `SelectionService` (Edit Target, Bucket Mask, Transient RMB Context)

| Field | Value |
| --- | --- |
| **Severity** | `MEDIUM-HIGH` |
| **Status** | `[DIRECTLY VERIFIED]` |
| **Files & Lines** | `Controllers/MapInputController.cpp:248-277`, `UI/Map/MapContextMenu.cpp:62-66, 83-140`, `Brushes/BrushBucketOps.cpp:258-262`, `Controllers/MapInputBrushFeedback.cpp:256-271` |
| **Anchors** | `MapInputController::onRightClick`, `preserve_brush`, `applySingleEntrySelection`, `MapContextMenu::render` |
| **Symptom / Trigger** | Right-clicking an item to open `MapContextMenu` mutates `SelectionService` identically to an intentional user selection; any failure to clear it leaks a phantom edit target into Paint mode. |
| **Affected Tests** | `CanvasToolRouterTests`, `SelectionEditRoundTripTests`, `PixelPerfectSelectionTests` |

- **Mechanism & Evidence:**
  - `EditorSession::selection_service_` simultaneously represents:
    1. **Explicit edit selection** (LMB click, `Shift+Drag` box, `Alt` lasso, `Tab` Magic Wand) targeted by Move, Delete, Cut, Copy, Rotate, Borderize, Randomize.
    2. **Bucket Fill clipping mask** (`confirmBucketAt` and `updateBucketPreview` check `selectionService_->isEmpty()` and `isCursorInsideSelectionMask`).
    3. **Transient RMB context target** (`MapInputController::onRightClick()` calls `applySingleEntrySelection()` whenever `!preserve_brush && !shouldPreserveContextSelection(...)`).
  - `MapInputController.cpp:250-257` also embeds tool-transition policy directly inside `onRightClick()`:
    ```cpp
    const bool preserve_brush =
        brush_controller_ && brush_controller_->hasBrush() &&
        !selection.isEmpty() &&
        (brush_controller_->isBucketModeActive() ||
         selection.hasSelectionAt(target_pos));
    if (brush_controller_ && brush_controller_->hasBrush() && !preserve_brush) {
      brush_controller_->clearBrush();
    }
    ```
  - Without a central transition authority, changing selection persistence for role (2) silently broke role (3) and role (1).

---

### `ST-05` — Fragmented `Escape` & Hotkey Priority Cascades

| Field | Value |
| --- | --- |
| **Severity** | `MEDIUM-HIGH` |
| **Status** | `[DIRECTLY VERIFIED]` |
| **Files & Lines** | `Controllers/HotkeyController.cpp:218-240, 377-413, 433-479`, `UI/Map/MapPanelInput.cpp:138-142`, `UI/Map/MapPanelSelectionInput.cpp:70-76, 139-147`, `Presentation/MenuBarActions.cpp:25-28, 128-167` |
| **Anchors** | `HotkeyController::processKey`, `handleRotationOrVariation`, `Domain::Actions::DESELECT`, `MapPanelInput::handlePasteMode`, `MapPanelInput::handleNormalSelectionInput` |
| **Symptom / Trigger** | Each shortcut (`Esc`, `Z/X`, `Shift+Z/X`, `Del`, `Ctrl+C`, `Ctrl+X`) evaluates a different ad-hoc priority order, and `Escape` logic is split across three files. |
| **Affected Tests** | `CanvasToolRouterTests`, `DoodadContextSmoke`, `MenuBarTomlTests` |

- **Mechanism & Evidence:**
  - `Escape` is handled in **four separate places**:
    1. `MapPanelInput::handlePasteMode()` (`L138`): cancels Paste.
    2. `MapPanelSelectionInput::handleLassoInput()` (`L72`): cancels Lasso.
    3. `MapPanelSelectionInput::handleNormalSelectionInput()` (`L139`): cancels active drag/box/stroke.
    4. `HotkeyController::handleAction(DESELECT)` (`L462-479`): checks `isPasting || hasActiveInteraction`, then unwinds `TownTemple -> MagicWandToggle -> Selection -> Bucket`.
    5. Plus `HotkeyController::processKey()` (`L218-224`) duplicates the list of cancelable modes (`TownTemple || Bucket || MagicWandToggle`) to bypass `io.NavVisible`.
  - Meanwhile, `CUT`, `COPY`, and `DELETE_SEL` (`HotkeyController.cpp:433-458`, `MenuBarActions.cpp:128-167`) gate purely on `!selection.isEmpty()`, whereas `Z`/`X` and `Shift+Z`/`Shift+X` check `in_paint_mode`. While allowing `Del`/`Ctrl+C`/`Ctrl+X` on a fresh Magic Wand selection is useful, the policy lives implicitly in scattered `if` statements rather than one documented routing table.

---

### `ST-06` — UI Layer Owning Non-UI Tool State (`MapPanelInput`)

| Field | Value |
| --- | --- |
| **Severity** | `MEDIUM` |
| **Status** | `[DIRECTLY VERIFIED]` |
| **Files & Lines** | `UI/Map/MapPanelInput.h:58-63, 215-225`, `UI/Map/MapPanelToolShortcuts.cpp:11-124`, `UI/Map/MapPanel.h:150-156`, `Controllers/HotkeyController.cpp:223, 470` |
| **Anchors** | `MapPanelInput::magic_wand_toggled_`, `MapPanel::isMagicWandToggleActive()`, `MapPanel::cancelMagicWandToggle()` |
| **Symptom / Trigger** | Application/Controller code (`HotkeyController`) must call into a Dear ImGui view (`UI::MapPanel`) to query and mutate persistent Magic Wand toggle state. |
| **Affected Tests** | `CanvasToolRouterTests` (`testImGuiShortcutsAndEscapeLayering`) |

- **Mechanism & Evidence:**
  - `magic_wand_toggled_` is a persistent editor tool override (surviving across frames, cleared by `Esc` or switching `tool_shortcuts_press_to_hold`), yet it lives inside `UI::MapPanelInput`.
  - Because `HotkeyController` runs in `Controllers/`, it has to poke through `map_panel_->isMagicWandToggleActive()` and `map_panel_->cancelMagicWandToggle()` (`HotkeyController.cpp:223, 470`), inverting the clean `View -> Controller -> Service/Coordinator` dataflow required by `AGENTS.md`.

---

## 3. RME Redux Parity Baseline vs Intentional ImGui Extensions

| Behavior | RME Redux Reference (`remeres-map-editor-redux`) | ImguiMapEditor Contract (Must Preserve) |
| --- | --- | --- |
| **Mode vs Brush pointer** | `BrushManager::current_brush` stays non-null across `SELECTION_MODE` and `DRAWING_MODE` (`gui.cpp:163-206`, `brush_manager.cpp:93-155`). | Target: **Match RME** — keep `selectedBrush_` non-null across `Select`/`Paint`/`Bucket` so `Space`, `Ctrl+D`, Ribbon, and `Fill Selection` never need `lastBrushSelection_` round-trips. |
| **Entering Drawing/Paint mode** | `MapTab::OnSwitchEditorMode(DRAWING_MODE)` (`map_tab.cpp:111-117`) always calls `editor->selection.clear()`. | **Match RME** — entering/activating `Paint` mode clears `SelectionService` (including RMB `Select * Brush`, Palette pick, `Ctrl+Alt+Click`, `Space` to Paint, and Ribbon `[Paint]`). |
| **Bucket Fill & Selection Mask** | No persistent Bucket mode or selection mask (only `Ctrl+D` + click for Ground fill). | **Intentional extension** — `Bucket` mode preserves `SelectionService` as a clipping mask across `Select -> Bucket`, `Bucket` brush swaps, `Bucket -> Space -> Space`, and press-and-hold `Ctrl+D`. |
| **Magic Wand (`Tab`)** | Held `Tab` selects without changing drawing/selection mode (`keyboard_handler.cpp:79-86`). | **Intentional extension** — supports both Toggle (default) and Press-and-Hold modes; works in `Select`, `Paint`, and `Bucket` without dropping the active brush/tool. |
| **`Z`/`X` & `Shift+Z`/`Shift+X`** | `KeyboardHandler::HandleRotationOrVariation` (`keyboard_handler.cpp:223-247`): rotates selection if non-empty, else varies brush in drawing mode, else rotates hovered item. No `Shift+Z`/`Shift+X` doodad cycling or seed stepping. | **Intentional extension** — in `Paint` mode, active brush (`stepPreviewSeed`, `cycleBrushVariation`, and `Shift+Z`/`Shift+X` `cycleDoodadVariantInPlace`) takes priority over any selection; in `Select` mode, `Z`/`X` rotates selection/hovered item and `Shift+Z` toggles `SHOW_ZONES`. |
| **`Cut` / `Copy` / `Delete`** | `EditorManager::DoCut()` / `DoCopy()` (`editor_manager.cpp:445-469`) early-return if `!g_gui.IsSelectionMode()`. | **Documented contract** — operates whenever `!selection.isEmpty()` (so `Tab` Magic Wand selections can be cut/copied/deleted immediately), safe because entering `Paint` clears stale selections first. |
| **Tab Switching** | Independent `MapTab` mode/selection per tab. | Each `EditorSession` owns its own `SelectionService` and `MapBrushSessionState`; tab switches restore map-scoped brushes without clearing the target tab's selection. |

### Non-Negotiable Behavioral Invariants (Zero-Regression Checklist)
1. Activating a brush in `Paint` mode (RMB `Select * Brush`, Palette, Ribbon, `Browse Tile -> Select RAW`, `Ctrl+Alt+Click`, `0-9` brush recall, `Space` returning to `Paint`) **always clears `SelectionService`**.
2. Entering or swapping brushes inside `Bucket` mode (`Ctrl+D`, Ribbon `[Bucket]`, `beginBucketHold`, `Space` returning to `Bucket`, Palette click while in `Bucket`) **always preserves `SelectionService`**.
3. `Tab` Magic Wand updates `SelectionService` in any mode without clearing `selectedBrush_` or leaving `Paint`/`Bucket`.
4. `Z`/`X` and `Shift+Z`/`Shift+X` in `Paint` mode control the brush under the cursor; in `Select` mode they rotate selection/hovered item and `Shift+Z` toggles `SHOW_ZONES`.
5. `Escape` unwinds strictly one layer per press: `ActiveGesture -> Paste -> TownTemplePick -> MagicWandToggle -> Selection -> Bucket`.
6. Tab switch (`restoreMapScopedBrushState`) never clears the destination tab's selection and always cancels `TownTemplePick` / open modals.

---

## 4. Target Architecture: Unified Canvas Mode & Selection Lifecycle

### 4.1 Layer-Compliant Placement (`AGENTS.md` & `tools/check_arch.py`)

`AGENTS.md` forbids `Controllers -> Controllers`, `Services -> UI`, `Services -> Rendering`, `Brushes -> Application`, and `Domain -> outer`. The existing `Application/Coordination/` directory (currently home to `VersionSwitchCoordinator.{h,cpp}`) is the exact architectural layer designed for cross-subsystem coordination:

```text
Core/CanvasToolTypes.h
  (Pure PODs & enums: CanvasBaseTool, CanvasToolOverride,
   BrushActivationReason, SelectionClearPolicy, ActiveCanvasToolState, CanvasCursorSpec)
        ^
        |
Brushes/BrushController              Application/EditorSession (SelectionService, isPasting)
  (selectedBrush_, activeTool_,        ^
   stroke/preview/fill/variation)      |
        ^                              |
        +--------------+---------------+
                       |
        Application/Coordination/CanvasModeCoordinator
          (SINGLE transition & override authority:
           activateBrush, setBaseTool, toggleSelectionTool,
           toggleBucketMode, begin/endBucketHold,
           magicWandToggled, unwindEscapeLayer, resolveActiveState)
                       ^
        +--------------+--------------+--------------+
        |                             |              |
Controllers/HotkeyController   Controllers/MapInputController   UI/Map/MapPanel + MapPanelInput
                                                                UI/Ribbon/BrushesPanel
                                                                UI/Windows/PaletteWindow*
```

- **Zero forbidden includes:** `Controllers/` and `UI/` already include `Application/` headers (`EditorSession.h`, `MapTabManager.h`). No controller includes another controller; `Brushes/` never includes `Application/`; `UI/` stops owning `magic_wand_toggled_`.
- **Ownership:** App-scoped value/unique member in `Application`, injected via `UIFactoryContext` and `CallbackMediator::Context` (no singletons or globals).

### 4.2 Pillar 1 — Decouple `selectedBrush_` from `activeTool_`

Mirror RME Redux inside `BrushController`:

- Replace `currentBrush_` + `lastBrushSelection_` with:
  - `IBrush *selectedBrush_ = nullptr;` (remembered across `Select <-> Paint <-> Bucket`, cleared only on `BrushRegistry::clear()` epoch mismatch or explicit map-scoped invalidation).
  - `Core::CanvasBaseTool activeTool_ = Core::CanvasBaseTool::Select;`
  - `Core::CanvasBaseTool lastBrushTool_ = Core::CanvasBaseTool::Paint;` (`Paint` or `Bucket` for `Space` resume).
- Expose explicit, unmistakable queries instead of ambiguous `hasBrush()`:
  ```cpp
  [[nodiscard]] Core::CanvasBaseTool getActiveTool() const noexcept;
  [[nodiscard]] bool isSelectMode() const noexcept { return activeTool_ == Core::CanvasBaseTool::Select; }
  [[nodiscard]] bool isPaintMode() const noexcept { return activeTool_ == Core::CanvasBaseTool::Paint && selectedBrush_ != nullptr; }
  [[nodiscard]] bool isBucketMode() const noexcept { return activeTool_ == Core::CanvasBaseTool::Bucket && selectedBrush_ != nullptr; }

  // Remembered brush regardless of active tool (replaces lastBrushSelection_ & getEffectiveBrushForFill()).
  [[nodiscard]] const IBrush *getSelectedBrush() const noexcept;
  // Non-null ONLY when actively painting with a brush preview on the canvas.
  [[nodiscard]] const IBrush *getActivePaintBrush() const noexcept { return isPaintMode() ? selectedBrush_ : nullptr; }
  // Non-null ONLY when in Bucket Fill mode.
  [[nodiscard]] const IBrush *getActiveBucketBrush() const noexcept { return isBucketMode() ? selectedBrush_ : nullptr; }
  ```
- **What disappears immediately:**
  - `lastBrushSelection_`, `lastBrushRegistryClearEpoch_`, `canRestoreLastBrush()`, `restoreLastBrush()`, `restoreLastBrushForTool()`.
  - `getEffectiveBrushForFill()` collapses to `return getSelectedBrush()` (filtering `townTempleBrush_`).
  - `BrushesPanel.cpp:130` (`hasBrush() || canRestoreLastBrush()`) becomes `getSelectedBrush() != nullptr`.
  - Redundant `(brush_controller_->hasBrush() || input_controller_->hasBrush())` checks across `MapPanel*` collapse to a single `isPaintMode()` / `activeTool` check.
- **Preview invariant:** `refreshPreviewProvider()` activates a brush preview provider **iff** `isPaintMode()`; both `Select` and `Bucket` keep `PreviewService` cleared.

### 4.3 Pillar 2 — Explicit `BrushActivationReason` & Transition Policy Table

Add to `Core/CanvasToolTypes.h`:

```cpp
enum class BrushActivationReason : uint8_t {
  UserPick,        // Palette, Ribbon, BrushSettings, Bookmark 0-9, BrowseTile Select RAW
  ContextMenuPick, // MapContextMenu "Select * Brush" / "Select Groundbrush -> ..."
  Eyedropper,      // Ctrl+Alt+Click smart brush pick on canvas
  TownTemplePick,  // EditTownDialog / TownPalette temple placement override
  TabRestore,      // SessionWiringService switching active map tab
};

enum class SelectionPolicy : uint8_t {
  Preserve,
  Clear,
};
```

Every state transition goes through `CanvasModeCoordinator` following one deterministic table:

| Current Tool | Trigger / Reason | Next Tool | `selectedBrush_` | Selection Policy | Preview Policy |
| --- | --- | --- | --- | --- | --- |
| `Select` | `activateBrush(b, UserPick / ContextMenuPick / Eyedropper)` | `Paint` | `b` | **Clear** | Brush preview ON |
| `Paint` | `activateBrush(b, UserPick / ContextMenuPick / Eyedropper)` | `Paint` | `b` | **Clear** | Brush preview ON |
| `Bucket` | `activateBrush(b, UserPick / Eyedropper)` | `Bucket` | `b` | **Preserve** (mask) | Cleared (Bucket overlay) |
| `Bucket` | `activateBrush(b, ContextMenuPick)` | `Bucket` if `canFillBrush(b)`, else `Paint` | `b` | **Preserve** if stays `Bucket`, else **Clear** | Bucket or Brush preview |
| Any | `activateBrush(&townTemple, TownTemplePick)` | `Paint` (override `TownTemplePick`) | `&townTemple` (return brush saved) | **Preserve** (restored on cancel) | Temple preview |
| Any | `restoreTabBrushState(...)` (`TabRestore`) | Restored per-tab tool | Restored map-scoped / kept global | **Preserve** | Synced to restored tool |
| `Select` | `setBaseTool(Paint)` / `Space` (last=`Paint`) | `Paint` | Kept (`selectedBrush_`) | **Clear** | Brush preview ON |
| `Bucket` | `setBaseTool(Paint)` / `cancelBucketMode()` (`Ctrl+D` toggle off) | `Paint` | Kept (`selectedBrush_`) | **Clear** *(resolves `ST-03` asymmetry!)* | Brush preview ON |
| `Select` | `setBaseTool(Bucket)` / `toggleBucketMode()` / `beginBucketHold()` / `Space` (last=`Bucket`) | `Bucket` | Kept (`selectedBrush_`) | **Preserve** (mask) | Cleared |
| `Paint` | `toggleBucketMode()` / `beginBucketHold()` | `Bucket` | Kept (`selectedBrush_`) | **Preserve** (mask) | Cleared |
| `Paint` / `Bucket` | `setBaseTool(Select)` / `Space` | `Select` | Kept (`selectedBrush_`) | **Preserve** | Cleared |
| `Paint` | `RMB` on unselected tile (not over active selection) | `Select` | Kept (`selectedBrush_`) | Replace with clicked entity | Cleared |
| `Bucket` | `RMB` with non-empty selection | `Bucket` | Kept (`selectedBrush_`) | **Preserve** (opens menu with `Fill Selection`) | Cleared |
| `Bucket` | `RMB` with empty selection | `Paint` (exits Bucket) | Kept (`selectedBrush_`) | Empty | Brush preview ON |

> **Resolving `ST-03` cleanly:** Transitioning `Bucket -> Paint` via Ribbon `[Paint]` or `Ctrl+D` toggle-off clears the Bucket selection mask when returning to `Paint` (unless the user explicitly presses `Space` to go `Bucket -> Select`, which preserves the selection!). If a user wants to adjust the mask, they press `Space` (`Select`) or `Tab` (`MagicWand`). **Alternative if users prefer keeping mask after `Ctrl+D` off:** make only `setBaseTool(Paint)` (Ribbon click) clear and document `cancelBucketMode()` as `Preserve` — because the policy sits in ONE table in `CanvasModeCoordinator`, changing or testing it is a 1-line edit.

- **What disappears immediately:** `onBrushActivated_`, `setOnBrushActivatedCallback()`, `suppressBrushActivatedCallback_`, `ScopedBoolGuard` in `BrushEntityHistory.cpp`, and the closure in `CallbackMediator.cpp:534-542`.

### 4.4 Pillar 3 — `CanvasModeCoordinator` API & Single `Escape` Unwind

Sketch of `ImguiMapEditor/Application/Coordination/CanvasModeCoordinator.h`:

```cpp
namespace MapEditor::AppLogic {

class CanvasModeCoordinator {
public:
  CanvasModeCoordinator(Brushes::BrushController &brushController,
                        MapTabManager &tabManager) noexcept;

  // Brush & Base-Tool Transitions
  bool activateBrush(Brushes::IBrush *brush,
                     Core::BrushActivationReason reason);
  bool selectBrushFromTile(const Domain::Tile &tile,
                           Brushes::BrushPickMode mode,
                           const Domain::Item *preferredItem,
                           Core::BrushActivationReason reason);
  bool setBaseTool(Core::CanvasBaseTool tool);
  bool toggleSelectionTool();                  // Space
  bool toggleBucketMode(bool ignoreCtrl);      // Ctrl+D (toggle mode)
  bool beginBucketHold();                      // Ctrl+D (press & hold)
  void endBucketHold();
  void cancelBucketMode();

  // Persistent Tool Overrides (moved out of UI::MapPanelInput)
  void toggleMagicWand() noexcept;
  bool cancelMagicWandToggle() noexcept;
  [[nodiscard]] bool isMagicWandToggled() const noexcept;
  void setMagicWandToggled(bool enabled) noexcept;

  // Unified Escape Cascade (strictly 1 layer per press)
  // Order: ActiveGesture (caller) -> Paste -> TownTemplePick
  //        -> MagicWandToggle -> Selection -> Bucket
  bool unwindEscapeLayer(bool hasActiveGesture);

  // Unified Read-Only Snapshot (replaces ad-hoc checks across controllers & UI)
  [[nodiscard]] Core::ActiveCanvasToolState resolveState(
      bool isHovered, bool wantTextInput, bool appFocusLost,
      bool magicWandInputActive, bool hasActiveGesture,
      bool isPanning, bool isLassoActive, bool isItemDragging,
      bool isBoxSelecting) const noexcept;

  // Tab switch hook (preserves target tab selection & cancels transient overrides)
  void onTabSwitched(EditorSession *oldSession, EditorSession *newSession);

private:
  void applySelectionPolicy(Core::SelectionPolicy policy);

  Brushes::BrushController &brushController_;
  MapTabManager &tabManager_;
  bool magicWandToggled_ = false;
};

} // namespace MapEditor::AppLogic
```

- `HotkeyController::processKey()` (`L218-224` nav bypass) and `handleAction(DESELECT)` (`L462-479`) both delegate directly to `CanvasModeCoordinator::unwindEscapeLayer(...)` and `hasCancelableOverride()`.
- `MapPanelInput` retains ONLY genuinely transient pointer-gesture state (`is_panning_`, `is_drag_selecting_`, `lasso_mode_`, `swallow_left_release_`) and stops owning `magic_wand_toggled_`.

### 4.5 Pillar 4 — Unified Hotkey & Input Routing Matrix

Every keyboard and mouse action resolves from `ActiveCanvasToolState` + `SelectionService::isEmpty()`:

| Action | `Select` | `Paint` (no sel) | `Paint` + MagicWand Sel | `Bucket` (no mask) | `Bucket` + Mask | `Paste` | `TownTemplePick` |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `LMB` Click/Drag | Select / Move / Box / Lasso | Paint stroke | Paint stroke | Flood fill | Masked fill (inside) / Unmasked (outside) | Confirm paste | Pick temple pos |
| `Tab` + `LMB` (or MagicWand ON) | Magic Wand select | Magic Wand select (keeps Paint) | Magic Wand select (keeps Paint) | Magic Wand select (keeps Bucket) | Magic Wand select (keeps Bucket) | Blocked | Blocked |
| `RMB` | Select entity + Context menu | Switch to `Select` + select entity + menu | Preserve brush if on selected tile + menu | Exit Bucket -> `Paint` | Preserve Bucket + menu (`Fill Selection`) | Cancel paste | Cancel temple pick |
| `Ctrl+Alt+LMB` | Smart pick -> `Paint` (clear sel) | Smart pick -> `Paint` | Smart pick -> `Paint` (clear sel) | Smart pick -> `Bucket` (keep mask) | Smart pick -> `Bucket` (keep mask) | Ignored | Ignored |
| `Z` / `X` | Rotate selection, else hovered item | Seed step -> Brush variation -> Hovered item | **Seed step -> Brush variation** -> Rotate selection | Hovered item | Rotate selection | — | — |
| `Shift+Z` | `SHOW_ZONES` | Doodad in-place (`-1`), else `SHOW_ZONES` | **Doodad in-place (`-1`)**, else `SHOW_ZONES` | `SHOW_ZONES` | `SHOW_ZONES` | `SHOW_ZONES` | `SHOW_ZONES` |
| `Shift+X` | Rotate selection CW / hovered | Doodad in-place (`+1`), else `X` | **Doodad in-place (`+1`)**, else `X` | `X` | `X` | — | — |
| `Del` / `Ctrl+C` / `Ctrl+X` | Operate on selection | No-op (empty) | Operate on MagicWand selection | No-op (empty) | Operate on selection | — | — |
| `Space` | Resume `lastBrushTool_` (`Paint` clears sel; `Bucket` preserves) | `Select` (keeps `selectedBrush_`) | `Select` (keeps `selectedBrush_` & sel) | `Select` (keeps `selectedBrush_`) | `Select` (keeps `selectedBrush_` & mask) | — | Cancel pick -> `Select` |
| `Ctrl+D` | Enter `Bucket` (preserves sel) | Enter `Bucket` | Enter `Bucket` (preserves sel) | Exit `Bucket` -> `Paint` | Exit `Bucket` -> `Paint` | Blocked | Blocked |
| `Esc` (1 layer) | Clear selection | No-op (or cancel gesture) | Clear selection | Exit `Bucket` | 1st: Clear mask, 2nd: Exit `Bucket` | Cancel paste | Cancel temple pick |
| `Alt`/`Shift` + Wheel | Zoom | Step brush size | Step brush size | Zoom | Zoom | Zoom | Zoom |

### 4.6 Pillar 5 — `SelectionService` Roles & Optional `SelectionOrigin`

Once Pillars 1–3 are in place, **the RMB chair bug becomes structurally impossible**:
- RMB on a chair enters `Select` and selects the chair (preserving full RME Redux context-menu parity so `Copy`, `Delete`, `Properties`, `Rotate` all work seamlessly).
- Clicking any `Select * Brush` calls `CanvasModeCoordinator::selectBrushFromTile(..., BrushActivationReason::ContextMenuPick)` -> transitions to `Paint` -> **deterministically clears `SelectionService`**.
- Clicking any palette brush calls `CanvasModeCoordinator::activateBrush(..., BrushActivationReason::UserPick)` -> transitions to `Paint` -> **deterministically clears `SelectionService`**.

**Optional future enhancement (not required for Waves 1–4):** If users ever want dismissing `MapContextMenu` with `Esc` or an outside click (without picking any action) to revert the single-tile RMB selection, add a lightweight `enum class SelectionOrigin { Explicit, ContextMenuTransient }` field on `SelectionService` (zero per-entity overhead). Because RME Redux intentionally keeps the right-clicked tile selected after closing the menu, keep RME parity as the default unless explicitly requested.

---

## 5. Phased Refactoring Roadmap (Waves 1–4)

Each wave is independently shippable, compiles cleanly with zero warnings, passes `python tools/check_arch.py`, and keeps all files `<= 750` lines.

### Wave 1 — Decouple `selectedBrush_` from `activeTool_` in `BrushController`
- **Goal:** Eliminate destructive `clearBrush()` nullification and `lastBrushSelection_` round-trip machinery.
- **Files to Touch:**
  - `ImguiMapEditor/Brushes/BrushController.h`
  - `ImguiMapEditor/Brushes/BrushController.cpp`
  - `ImguiMapEditor/Brushes/BrushBucketOps.cpp`
  - `ImguiMapEditor/Brushes/BrushEntityHistory.cpp`
  - `ImguiMapEditor/Brushes/BrushVariationOps.cpp`
  - Callers of `hasBrush()` / `getCurrentBrush()` across `Controllers/`, `UI/Map/`, `UI/Ribbon/Panels/BrushesPanel.cpp`, `UI/Windows/Palettes/*PaletteView.cpp`.
- **Key Changes:**
  - Keep `selectedBrush_` across `Select` mode; validate against `registry_->getClearEpoch()` on registry reset (`setBrushRegistry` / `getSelectedBrush`).
  - Add `isSelectMode()`, `isPaintMode()`, `isBucketMode()`, `getSelectedBrush()`, `getActivePaintBrush()`, `getActiveBucketBrush()`.
  - Remove `lastBrushSelection_`, `canRestoreLastBrush()`, `restoreLastBrush()`, and `restoreLastBrushForTool()`.
  - Simplify `getEffectiveBrushForFill()` to return `getSelectedBrush()` (excluding `townTempleBrush_`).
  - Remove redundant `MapInputController::hasBrush()` dual checks in `MapPanel.cpp`, `MapPanelInput.cpp`, `MapPanelSelectionInput.cpp`.
- **Pitfalls to Guard:**
  - `TownTempleBrush` must still store its own `townTempleReturnBrush_` and restore it on cancel/completion without overwriting `selectedBrush_`.
  - Palette highlight sync (`HousePaletteView`, `TownPaletteView`, `WaypointPaletteView`, `ZonePaletteView`) must check `isPaintMode() || isBucketMode()` (or `getActivePaintBrush()`) so entering `Select` mode does not falsely imply active painting if those views distinguish `Select` vs active brush.
- **Verification:** `BrushCoreTests`, `CanvasToolRouterTests`, `DoodadContextSmoke`, `PaletteHardcodedTests`, `TechnicalEraserNavTests`, `WallUxFeaturesTests`.

### Wave 2 — Introduce `CanvasModeCoordinator` & Explicit Transition / Selection Policy
- **Goal:** Centralize all brush activation and tool-mode transitions into one `Application/Coordination/` owner; delete callback and suppression-flag hacks.
- **Files to Add / Touch:**
  - Add `ImguiMapEditor/Application/Coordination/CanvasModeCoordinator.{h,cpp}` and register `CanvasModeCoordinator.cpp` in `ImguiMapEditor/CMakeLists.txt` (`APPLICATION_SOURCES`).
  - Update `ImguiMapEditor/Core/CanvasToolTypes.h` (`BrushActivationReason`, `SelectionPolicy`).
  - Wire coordinator in `Application.h`, `Application.cpp`, `Application/UIFactory.{h,cpp}`, `Application/CallbackMediator.cpp`, `Application/CallbackMediatorUi.cpp`, `Application/SessionWiringService.cpp`.
  - Route brush picks in `UI/Widgets/TilesetGridWidget.cpp`, `UI/Windows/PaletteWindow.cpp`, `UI/Windows/Palettes/*`, `UI/Panels/BrushSettingsPanel.cpp`, `UI/Ribbon/Panels/BrushesPanel.cpp`, `Controllers/HotkeyController.cpp`, `Controllers/MapInputController.cpp` through `CanvasModeCoordinator` (with safe fallback or direct coordinator injection).
  - Delete `onBrushActivated_`, `setOnBrushActivatedCallback()`, and `suppressBrushActivatedCallback_` from `BrushController.{h,cpp}` and `BrushEntityHistory.cpp`.
- **Key Changes:**
  - Implement the Section 4.3 transition & selection policy table in one place.
  - Resolve `ST-03` asymmetry (`Bucket -> Paint` vs `Select -> Paint`).
- **Pitfalls to Guard:**
  - Keep `BrushController` unit-testable standalone without requiring `Application/` (only `CanvasModeCoordinator` depends on both `BrushController` and `MapTabManager`).
  - Update `BrushCoreTests.cpp:352` (which currently tests `setOnBrushActivatedCallback` directly) to assert pure `BrushController` state transitions instead.
- **Verification:** `check_arch.py` (strictly verify zero `Brushes -> Application` or `Controllers -> Controllers` edges), `BrushCoreTests`, `CanvasToolRouterTests`, `PaletteModalDrainTests`, `DoodadContextSmoke`.

### Wave 3 — Unify Overrides (`MagicWandToggled`), `Escape` Cascade & Hotkey State
- **Goal:** Eliminate UI-layer ownership of persistent tool overrides (`ST-06`) and fragmented `Escape` chains (`ST-05`).
- **Files to Touch:**
  - `ImguiMapEditor/Application/Coordination/CanvasModeCoordinator.{h,cpp}`
  - `ImguiMapEditor/UI/Map/MapPanelInput.{h,cpp}`, `MapPanelToolShortcuts.cpp`, `MapPanelSelectionInput.cpp`
  - `ImguiMapEditor/UI/Map/MapPanel.{h,cpp}`
  - `ImguiMapEditor/UI/Map/Tools/CanvasToolRouter.{h,cpp}` (move `ActiveCanvasToolState` into `Core/CanvasToolTypes.h` or delegate state assembly to `CanvasModeCoordinator::resolveState`)
  - `ImguiMapEditor/Controllers/HotkeyController.{h,cpp}`
- **Key Changes:**
  - Move `magic_wand_toggled_` from `UI::MapPanelInput` into `CanvasModeCoordinator`.
  - Remove `MapPanel::isMagicWandToggleActive()` / `MapPanel::cancelMagicWandToggle()` forwarding shims used by `HotkeyController`.
  - Route `HotkeyController::handleAction(DESELECT)` and `navBypass` check through `CanvasModeCoordinator::unwindEscapeLayer(...)` and `hasCancelableOverride()`.
  - Consolidate `MapPanelInput::handlePasteMode()` `Escape` handling so there is zero double-consume risk between ImGui key polling and GLFW `HotkeyController`.
- **Verification:** `CanvasToolRouterTests` (`testImGuiShortcutsAndEscapeLayering`, `testToolShortcutsPreferenceAndHotkeyModes`), `MagicWandTests`, `WallUxFeaturesTests`.

### Wave 4 — Full State-Matrix Test Suite & Dead-Code Cleanup
- **Goal:** Lock every cell of the Section 4.3 and 4.5 matrices in automated headless tests so regressions like `f26d2bc` cannot recur silently.
- **Files to Add / Touch:**
  - Add `ImguiMapEditor/Tests/CanvasModeCoordinatorTests.cpp` (register with `add_tme_test` in `ImguiMapEditor/CMakeLists.txt`).
  - Extend `ImguiMapEditor/Tests/BrushActivationRotationTests.h` with Bucket-mode `Z`/`X`/`Shift+Z` and non-variable Paint-brush (`RawBrush` / `WallBrush`) `Z`/`X` fallthrough assertions.
  - Audit and delete dead helpers (`MapInputController::hasBrush()`, obsolete `lastBrushSelection_` comments/fields).
- **Verification:** Full `check_arch.py` + `build.ps1 -AllTests` + `ctest --test-dir build-ninja -LE gl --output-on-failure` + `build.ps1 -App` + `plan-auditor`.

---

## 6. Fresh-Session Verification Playbook & Manual QA Matrix

### 6.1 Automated Commands (Windows PowerShell 5.1)

```powershell
# 1. Repository & architecture invariants (layer rules, <= 750 lines, explicit CMakeLists)
python tools/check_arch.py
python tools/generate_lookup_tables.py --check

# 2. Build all tests (incremental Ninja)
.\tools\build.ps1 -AllTests

# 3. Run full headless test suite
ctest --test-dir build-ninja -LE gl --output-on-failure

# 4. Fast targeted loop during Waves 1-4
ctest --test-dir build-ninja -R "CanvasToolRouter|CanvasModeCoordinator|BrushCore|DoodadContext|DoodadParity|SelectionService|SelectionEditRoundTrip|MagicWand|WallUxFeatures|PaletteHardcoded|TechnicalEraserNav" --output-on-failure

# 5. Build editor binary ONLY if TibiaMapEditor.exe is not currently running (NEVER kill user app!)
$proc = Get-Process TibiaMapEditor -ErrorAction SilentlyContinue
if (-not $proc) { .\tools\build.ps1 -App } else { Write-Warning "Close TibiaMapEditor.exe (PID $($proc.Id)) before rebuilding." }
```

### 6.2 Manual QA Matrix (Verify Before Merging Any Wave)

| # | Scenario | Expected Behavior |
| --- | --- | --- |
| 1 | RMB on chair -> `Select Doodadbrush` -> press `Z` / `X` and `Shift+Z` / `Shift+X` | Chair on map is **deselected** immediately; `Z`/`X` and `Shift+Z`/`Shift+X` rotate/cycle the chair preview under cursor; chair on map does not move or rotate; `Shift+Z` does NOT toggle Zones. |
| 2 | LMB select chair -> click Grass in Terrain palette -> press `Delete` | Chair is deselected when Grass activates; pressing `Delete` does nothing (never deletes the chair). |
| 3 | LMB select chair (Select mode) -> press `X`, `Z`, `Shift+Z` | `X` rotates chair CW, `Z` rotates CCW, `Shift+Z` toggles Zones overlay. |
| 4 | `Shift+Drag` 5x5 region -> `Ctrl+D` (`Bucket`) -> swap Grass to Sand in palette -> LMB inside mask | Selection mask survives `Ctrl+D` and palette swap; click inside fills only masked tiles. |
| 5 | In `Bucket` with mask -> press `Space` (`Select`) -> press `Space` again | Returns to `Bucket` with selection mask still intact. |
| 6 | In `Paint` with Doodad -> press `Tab` (Magic Wand) -> LMB select cluster -> press `Z`/`X` and `Shift+Z`/`Shift+X` | Doodad stays active; `Z`/`X` and `Shift+Z`/`Shift+X` cycle doodad under cursor (not the wand selection); `Esc` 1st cancels Magic Wand, 2nd clears selection. |
| 7 | Open 2 tabs -> select tiles + House brush on Tab A -> switch to Tab B -> switch back to Tab A | Tab A keeps its selection and House brush; Tab B's selection is untouched. |
| 8 | Start `Paste` (`Ctrl+V`) or `TownTemplePick` -> press `Esc` | Cancels only the top override layer without unexpectedly dropping unrelated state. |
