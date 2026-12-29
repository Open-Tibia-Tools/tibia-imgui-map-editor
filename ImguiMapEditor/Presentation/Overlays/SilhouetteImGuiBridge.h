#pragma once

#include "Domain/Position.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <glm/glm.hpp>
#include <imgui.h>
#include <span>

namespace MapEditor {

namespace Domain {
class ICoordinateTransformer;
} // namespace Domain

namespace Rendering {
class GpuFrameContext;
} // namespace Rendering

namespace Services::Selection {
struct ContourSegment;
struct UnifiedMaskData;
} // namespace Services::Selection

namespace Presentation {

struct HighlightOverlayVisuals;

/**
 * Deferred ImDrawList::AddCallback payload referencing the shared
 * SilhouetteOverlayRenderer pipeline, a per-layer SilhouetteMaskTexture,
 * and the active Rendering::GpuFrameContext.
 */
struct SilhouetteCbPayload {
  const Rendering::SilhouetteOverlayRenderer *pipeline = nullptr;
  const Rendering::SilhouetteMaskTexture *mask_texture = nullptr;
  const Rendering::GpuFrameContext *frame_ctx = nullptr;
  Rendering::SilhouetteDrawParams params{};
};

/**
 * Pointer-stable per-frame submission queue for deferred silhouette callbacks.
 *
 * Auto-clears once per ImGui::GetFrameCount() so multiple concurrent overlays
 * (Committed Selection, Hover/Wand/Bucket, Brush/Paste/Drag Preview, Search
 * Target Pulse) can submit into the same ImDrawList frame without overwriting
 * each other's texture bindings or uniform payloads before ImGui::Render().
 */
class SilhouetteSubmissionQueue {
public:
  SilhouetteSubmissionQueue() = default;

  /**
   * Explicitly resets per-frame deferred payloads at the start of a render
   * pass and binds the frame's GpuFrameContext for deferred uploads/draws.
   */
  void beginFrame(Rendering::GpuFrameContext *frame_ctx = nullptr) noexcept;

  [[nodiscard]] SilhouetteCbPayload &
  enqueue(const Rendering::SilhouetteOverlayRenderer &pipeline,
          const Rendering::SilhouetteMaskTexture &mask_texture,
          const Rendering::SilhouetteDrawParams &params,
          const Rendering::GpuFrameContext *frame_ctx = nullptr);

  void clear() noexcept {
    payloads_.clear();
    frame_ctx_ = nullptr;
    last_frame_ = -1;
  }

  [[nodiscard]] size_t size() const noexcept { return payloads_.size(); }
  [[nodiscard]] Rendering::GpuFrameContext *frameContext() const noexcept {
    return frame_ctx_;
  }

private:
  std::deque<SilhouetteCbPayload> payloads_;
  Rendering::GpuFrameContext *frame_ctx_ = nullptr;
  int last_frame_ = -1;
};

/**
 * Tracks the last uploaded UnifiedMaskData texel identity for one overlay
 * layer so steady-state frames (60 FPS pulsing) and rigid translations
 * (changing mask.origin only) skip redundant GPU texture uploads.
 */
struct SilhouetteMaskUploadTracker {
  uint64_t last_rev = 0;
  int last_min_x = 0;
  int last_min_y = 0;
  int last_step = 0;
  int last_w = 0;
  int last_h = 0;
  const uint8_t *last_ptr = nullptr;
  uint64_t upload_seq = 0;

  void reset() noexcept;

  [[nodiscard]] bool
  needsUpload(const Services::Selection::UnifiedMaskData &mask,
              bool texture_has_mask = true) const noexcept;

  [[nodiscard]] bool
  syncAndUpload(Rendering::SilhouetteMaskTexture &mask_texture,
                const Services::Selection::UnifiedMaskData &mask,
                Rendering::GpuFrameContext *frame_ctx = nullptr);
};

/**
 * Visual styling options for submitting a packed UnifiedMaskData quad.
 */
struct SilhouetteOverlayStyle {
  ImU32 outline_color = 0;
  ImU32 halo_color = 0;
  ImU32 hatch_color = 0;
  ImU32 wash_color = 0;
  float halo_width_px = 3.0f;
  float core_width_px = 1.6f;
  float hatch_width_px = 1.0f;
  float hatch_period_world_px = 4.0f;
  int max_search_radius = 4;
};

/**
 * Packed parameters for submitting a silhouette layer to the shared GPU
 * pipeline or falling back to 3-layer CPU segment rendering (hatch -> halo ->
 * outline) when GPU rendering is unavailable.
 */
struct SilhouetteLayerRenderInput {
  ImDrawList *draw_list = nullptr;
  const Domain::ICoordinateTransformer *camera = nullptr;
  const Services::Selection::UnifiedMaskData *mask = nullptr;
  std::span<const Services::Selection::ContourSegment> contour_segments;
  std::span<const Services::Selection::ContourSegment> hatch_segments;
  Domain::Position fallback_origin{};
  float zoom = 1.0f;
  bool gpu_ok = false;
  Rendering::SilhouetteOverlayRenderer *pipeline = nullptr;
  Rendering::SilhouetteMaskTexture *mask_texture = nullptr;
  SilhouetteMaskUploadTracker *tracker = nullptr;
  SilhouetteSubmissionQueue *queue = nullptr;
  SilhouetteOverlayStyle style{};
  Rendering::GpuFrameContext *frame_ctx = nullptr;
};

[[nodiscard]] SilhouetteOverlayStyle
makeSilhouetteOverlayStyle(const HighlightOverlayVisuals &visuals,
                           bool allow_hatch = true) noexcept;

[[nodiscard]] glm::vec4 imCol32ToVec4(ImU32 col) noexcept;

/**
 * Viewport-culled CPU fallback line emitter for ContourSegment spans shared
 * across CommittedSelectionOverlay, SelectionOverlay, SearchTargetPulseOverlay,
 * and PreviewOverlaySilhouetteRenderer.
 */
void drawCpuSilhouetteSegments(
    ImDrawList *draw_list, const glm::vec2 &origin, float zoom,
    std::span<const Services::Selection::ContourSegment> segments, ImU32 color,
    float thickness, bool snap_round, const glm::vec2 &vp_pos,
    const glm::vec2 &vp_size);

/**
 * ImDrawCallback entrypoint: delegates to
 * SilhouetteOverlayRenderer::recordImGuiCallback with active swapchain pass.
 */
void silhouetteOverlayCallback(const ImDrawList *parent, const ImDrawCmd *cmd);

/**
 * Enqueues a deferred silhouette draw callback followed by
 * ImGui::GetPlatformIO().DrawCallback_ResetRenderState.
 */
void submitSilhouetteOverlayCallback(ImDrawList *draw_list,
                                     SilhouetteCbPayload &payload);

/**
 * Queues `mask` upload into `mask_texture` if changed, builds viewport-clamped
 * quad/scissor parameters inside `queue`, and submits the deferred ImDrawList
 * callback using the shared `pipeline`. Returns true when a visible quad was
 * submitted.
 */
[[nodiscard]] bool submitUnifiedSilhouetteMask(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::UnifiedMaskData &mask,
    Rendering::SilhouetteOverlayRenderer &pipeline,
    Rendering::SilhouetteMaskTexture &mask_texture,
    SilhouetteMaskUploadTracker &tracker, SilhouetteSubmissionQueue &queue,
    const SilhouetteOverlayStyle &style,
    Rendering::GpuFrameContext *frame_ctx = nullptr);

/**
 * Submits `input.mask` to the GPU silhouette pipeline when `input.gpu_ok` and
 * the mask is valid, or draws the 3-layer CPU fallback (`hatch -> halo ->
 * outline`) from `contour_segments` / `hatch_segments` otherwise.
 */
[[nodiscard]] bool
submitOrDrawSilhouetteLayer(const SilhouetteLayerRenderInput &input);

} // namespace Presentation
} // namespace MapEditor
