---
name: add-dialog
description: >-
  Use when adding a new modal or popup dialog (or porting an RME dialog) into
  ImguiMapEditor, ensuring clean UI/Presentation/DialogContainer wiring.
---

# Adding a Dialog

1. **ImGui view (`ImguiMapEditor/UI/Dialogs/`)**:
   - Create `MyDialog.h` / `MyDialog.cpp` (ImGui widgets and transient form state only; no map mutation or I/O).
   - Expose `open(...)` / `close()` and a `render()` returning a small `enum class Result { None, Confirmed, Cancelled }` (or firing a callback).
   - Reuse `UI/Utils/UIUtils.h`, `UI/Core/Theme.h`, `UI/Core/Typography.h`, `UI/Widgets/Properties/PropertyWidgets.h`, and `ConfirmationDialog` where applicable.
   - **Context-aware CTA button ordering, uniform sizing & ASCII-safe labels**:
     - **Pattern A (grouped dialog/modal cluster)**: right-aligned tight groups place progressive positive actions left-to-right with `Cancel`/`Close` last on the right (`[Apply] [Save] [Close/Cancel]`, `[Save] [Save & Close] [Close/Cancel]`, `[OK] [Cancel]`, `[Create] [Cancel]`, `[Delete] [Cancel]`, `[Apply] [Defaults] [Close]`). Never place `Cancel`/`Close` immediately left of `Save`/`OK` inside a tight cluster. Sibling footer buttons share identical width and height (`max(calcW...)`).
     - **Pattern B (full-window split footer)**: Startup/Welcome dashboards and split wizard footers separated by a wide status bar/spacer anchor `[Exit]`/`[Back]` on the **far left**, status/progress in the **center**, and modifiers/secondary actions leading into the **primary CTA on the far right** (`[Load Map]`, `[Next]`, `[Finish]`).
     - Use ASCII `-`, `|`, `...` or `ICON_FA_*` icons instead of typographic Unicode glyphs (`—`, `–`, `·`, `…`, `•`) so `?` never appears under fallback fonts.
   - **Toolbar button labeling**: compact panel header toolbars and inline field action buttons use uniform square icon-only buttons (`ICON_FA_*`) with descriptive tooltips on hover (`ImGuiHoveredFlags_AllowWhenDisabled`); top-level window / Startup primary command bars with ample space use **Icon + Text** buttons.
   - **Global editor typography standard**: use **`Verdana`** as the single font family everywhere (never mix font families; ImGui default is only the headless CI fallback if `verdana.ttf` is absent), with at most **3 font sizes** differing by at most 2 pt from default (`Small = Base - 2`, `Body = Base` for all readable text/menus/toolbars/buttons/tables/inputs, `Title = Base + 2` for rare primary titles only). Use `UI/Core/Typography.h` (`Typography::ScopedFont`) tied to the single global base size — **never** call ad-hoc `ImGui::SetWindowFontScale(...)`.
   - Keep `<= 750` lines and functions `<= ~150` lines; extract cohesive helper/sub-view classes rather than splitting one class across multiple `.cpp` files. Wrap all loops in `ImGui::PushID`/`PopID`, avoid per-frame `std::vector`/`std::string` allocations, and never `#include` concrete `Application/` headers in `UI/` (depend on narrow `Core/`/`Services/` interfaces).
   - **Lifetime safety**: non-modal dialogs MUST close or invalidate cleanly on tab switch, tab close, or map reload — never dereference raw `ChunkedMap*`/`Tile*`/`Item*`/`Creature*` pointers without re-validating ownership.
   - Use modern C++20–C++26 (`enum class Result`, designated-initializer `Context` structs, `std::string_view`/`std::format`, no adjacent-`bool` parameters or C-style string/cast APIs).
2. **Optional controller (`ImguiMapEditor/Presentation/Dialogs/`)**:
   - If the dialog triggers services, I/O, or map edits, create `MyDialogController.h` / `.cpp` with a designated-initializer `Context` struct of non-owning pointers/refs.
   - Wrap any map mutation in `Domain::History::HistoryManager`.
   - Use `Presentation/NotificationHelper.h` for toast feedback.
3. **Ownership (`ImguiMapEditor/Application/DialogContainer.h`)**:
   - Add `UI::MyDialog` (and optional `Presentation::MyDialogController`) as **value** members (not `std::unique_ptr`).
4. **Rendering & open trigger**:
   - Render in `Application/Frame/RenderOrchestrator.cpp` (`renderDialogs()`).
   - Wire menu/ribbon/hotkey open triggers in `Application/CallbackMediator.cpp` (or `CallbackMediatorUi.cpp`).
   - Never destroy a tab/session or reload a map directly inside `render()` — defer via `SessionLifecycleManager` / `MapOperationHandler`.
5. **CMake & verification**:
   - Register new `.cpp` files in `UI_SOURCES` / `PRESENTATION_SOURCES` in `ImguiMapEditor/CMakeLists.txt`.
   - Run `python tools/check_arch.py` and `.\tools\build.ps1 TibiaMapEditorCore`.
