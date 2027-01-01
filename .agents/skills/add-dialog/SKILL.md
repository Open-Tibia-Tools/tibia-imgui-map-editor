---
name: add-dialog
description: >-
  Use when adding a new modal or popup dialog (or porting an RME dialog) into
  ImguiMapEditor, ensuring clean UI/Presentation/DialogContainer wiring and
  tme-cta-ui compliance.
---

# Adding a Dialog

1. **ImGui view (`ImguiMapEditor/UI/Dialogs/`)**:
   - Create `MyDialog.h` / `MyDialog.cpp` (ImGui widgets and transient form state only; no map mutation or I/O).
   - Expose `open(...)` / `close()` and `render()` returning a small `enum class Result { None, Confirmed, Cancelled }` (or firing a callback).
   - Reuse `ImguiMapEditor/UI/Utils/UIUtils.h`, `ImguiMapEditor/UI/Core/Theme.h`, `ImguiMapEditor/UI/Core/Typography.h`, `ImguiMapEditor/UI/Widgets/Properties/PropertyFormWidgets.h`, and `ImguiMapEditor/UI/Dialogs/FeedbackModalHost.h` / `ProgressModal.h` where applicable.
   - Follow `.agents/skills/tme-cta-ui/SKILL.md` and `ImguiMapEditor/UI/AGENTS.md` for Pattern A/B CTA ordering, equal sibling sizing (`UI::Utils::computeClusterButtonWidth` / `UI::Utils::alignRightCluster`), icon-only toolbar tooltips, **Verdana** 3-role `Typography::ScopedFont` (never `SetWindowFontScale`), and ASCII-safe labels.
   - Treat `~750` lines/file and `~150` lines/function as **soft guidelines**; extract cohesive sub-view classes instead of splitting one class across multiple `.cpp` files. Wrap loops in `ImGui::PushID`/`PopID`, avoid per-frame `std::vector`/`std::string` allocations, and never `#include` concrete `Application/` or `Presentation/` headers in `UI/`.
   - **Lifetime safety**: non-modal dialogs MUST close or invalidate cleanly on tab switch, tab close, or map reload - never dereference raw `ChunkedMap*`/`Tile*`/`Item*`/`Creature*` pointers without re-validating ownership.
   - **Zero Workarounds & Zero Technical Debt (non-negotiable)**: workarounds, symptom-masking guards, shadow booleans, dead enum/fallback branches, dual sources of truth, and "temporary" band-aids are strictly forbidden. When a dialog, docking, or lifetime defect stems from underlying technical debt, refactor the root cause and eliminate the debt outright (reviewers block violations as `[P0]`/`[P1]`).
   - Use idiomatic **C++20** (`enum class Result`, designated-initializer `Context` structs, `std::string_view`/`std::format`, no adjacent-`bool` parameters or C-style string/cast APIs).
2. **Optional controller (`ImguiMapEditor/Presentation/Dialogs/`)**:
   - If the dialog triggers services, I/O, or map edits, create `MyDialogController.h` / `.cpp` with a designated-initializer `Context` struct of non-owning pointers/refs.
   - Wrap map mutations in `Domain::History::HistoryManager` (`ImguiMapEditor/Domain/History/HistoryManager.h`).
   - Route user notices, alerts, confirmations, and warnings through `Core::UserFeedback::IFeedbackSink` (`ImguiMapEditor/Core/Feedback/IFeedbackSink.h`) / `Services::Feedback::FeedbackService` (`ImguiMapEditor/Services/Feedback/FeedbackService.h`) - do not add ad-hoc toast popups.
3. **Ownership (`ImguiMapEditor/Application/DialogContainer.h`)**:
   - Add `UI::MyDialog` (and optional `Presentation::MyDialogController`) as **value** members (not `std::unique_ptr`).
4. **Rendering & open trigger**:
   - Render in `ImguiMapEditor/Application/Frame/RenderOrchestrator.cpp` (`RenderOrchestrator::renderDialogs()`).
   - Wire menu/ribbon/hotkey open triggers in `ImguiMapEditor/Application/CallbackMediator.cpp`, `ImguiMapEditor/Application/UiCallbackWiring.cpp`, or `ImguiMapEditor/Application/DialogCallbackWiring.cpp`.
   - Never destroy a tab/session or reload a map directly inside `render()` - defer via `SessionLifecycleManager` / `MapOperationHandler`.
5. **CMake & verification**:
   - Register new `.cpp` files in `UI_SOURCES` / `PRESENTATION_SOURCES` in `ImguiMapEditor/CMakeLists.txt`.
   - Run:
     ```powershell
     python -B tools/check_arch.py
     .\tools\build.ps1 TibiaMapEditorCore
     ```
