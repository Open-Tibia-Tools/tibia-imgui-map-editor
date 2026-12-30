#pragma once

#include "Application/AppWiringContext.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Presentation/BackgroundRenderer.h"
#include <cstdint>

namespace MapEditor {

namespace AppLogic {
class EditorSession;
} // namespace AppLogic

namespace Rendering {
struct AnimationTicks;
} // namespace Rendering

/**
 * Orchestrates the render loop, delegating UI rendering to components.
 * Accepts AppWiringContext directly to keep Application::render() minimal
 * and avoid per-frame Context repacking or callback allocations.
 */
class RenderOrchestrator {
public:
  /**
   * Execute one render frame.
   */
  void render(const AppWiringContext &ctx);

  /**
   * Release owned GPU resources (e.g. startup background texture).
   */
  void shutdown() noexcept;

private:
  [[nodiscard]] bool beginFrame(const AppWiringContext &ctx,
                                bool block_hotkeys);
  void renderEditorState(const AppWiringContext &ctx,
                         AppLogic::EditorSession *session,
                         int64_t ui_elapsed_ms,
                         const Rendering::AnimationTicks *anim_ticks,
                         bool top_modal_active, bool read_frozen);
  void renderDialogs(const AppWiringContext &ctx,
                     const Rendering::AnimationTicks *anim_ticks,
                     bool blocking_ui, bool top_modal_active,
                     bool read_frozen);
  void endFrame(const AppWiringContext &ctx);

  Presentation::BackgroundRenderer background_renderer_;
  uint64_t progress_snapshot_job_id_ = 0;
  uint64_t progress_snapshot_version_ = 0;
  Core::UserFeedback::ProgressSnapshot progress_snapshot_;
};

} // namespace MapEditor
