# AGENTS.md - UI Layer (`ImguiMapEditor/UI/`)

Dear ImGui `v1.93.1-docking` view layer. Inherits root [AGENTS.md](../../AGENTS.md). See `.agents/skills/tme-cta-ui/SKILL.md` for full CTA/toolbar tables.

- **Zero Workarounds & Zero Technical Debt (non-negotiable)**: workarounds, symptom-masking guards, shadow booleans, dead enum/fallback branches, dual sources of truth, and "temporary" band-aids are strictly forbidden. When a UI, docking, or lifetime bug originates from technical debt, refactor the root cause and delete the debt outright; reviewers block violations as `[P0]`/`[P1]`.
- **Strict layer boundary**: ImGui widgets and transient form state only - no map mutations, no I/O, no `Application/` or `Presentation/` headers, and no `<SDL3/*.h>`/`<SDL3/SDL_gpu.h>`. Depend on narrow `Core/`/`Services/` interfaces.
- **CTA & toolbar standards**:
  - **Pattern A (dialog/modal clusters)**: right-aligned progressive positive actions left-to-right, `Cancel`/`Close` strictly last; equal width & height via `UI::Utils::computeClusterButtonWidth` / `UI::Utils::alignRightCluster` (`UI/Utils/UIUtils.h`).
  - **Pattern B (full-window split footers)**: `[Exit]`/`[Back]` far left, status centered, modifiers + primary CTA far right.
  - Compact headers/inline buttons use uniform square `ICON_FA_*` icon-only buttons with tooltips (`ImGuiHoveredFlags_AllowWhenDisabled`); top-level/Startup bars use Icon + Text.
- **Typography & strings**: single font family **`Verdana`** with max 3 sizes via `UI/Core/Typography.h` (`Typography::ScopedFont`: `Small = Base - 2`, `Body = Base`, `Title = Base + 2`). Never call `ImGui::SetWindowFontScale(...)`. Keep UI text ASCII-safe (`-`, `|`, `...`, `ICON_FA_*`) and sanitize dynamic labels via `escapeImGuiLabel`.
- **ImGui & lifetime safety**: wrap all loops in `ImGui::PushID`/`PopID`; use `std::format`/`fmt` + `ImGui::TextUnformatted`; avoid per-frame `std::vector`/`std::string` allocations. Non-modal dialogs must close/invalidate on tab switch, tab close, or map reload; never hold unvalidated raw `ChunkedMap*`/`Tile*`/`Item*`/`Creature*` pointers.
- **Feedback & dialogs**: use `Core::UserFeedback::IFeedbackSink` / `FeedbackModalHost` / `ProgressModal` (no toast popups). `MapViewCamera` uses `Core::FloorIterator::getFloorOffset`.
