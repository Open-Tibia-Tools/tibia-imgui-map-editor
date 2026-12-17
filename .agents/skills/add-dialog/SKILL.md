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
   - Reuse `UI/Utils/UIUtils.h`, `UI/Core/Theme.h`, `UI/Widgets/Properties/PropertyWidgets.h`, and `ConfirmationDialog` where applicable.
   - Keep `<= 500` lines; wrap all loops in `ImGui::PushID`/`PopID`.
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
