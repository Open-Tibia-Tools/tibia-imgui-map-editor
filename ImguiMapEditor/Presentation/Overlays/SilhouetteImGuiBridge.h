#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Rendering/Overlays/TileMaskGpuBuffer.h"
#include "Rendering/Overlays/TileMaskOverlayRenderer.h"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <glm/glm.hpp>
#include <imgui.h>
#include <span>
#include <utility>

namespace MapEditor {

namespace Domain {
class ChunkTileMask;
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
 * Pointer-stable per-frame submission queue for deferred GPU overlay callbacks.
 *
 * Auto-clears once per ImGui::GetFrameCount() so multiple concurrent overlays
 * (Committed Selection, Hover/Wand/Bucket, Brush/Paste/Drag Preview, Search
 * Target Pulse, Tile-Mask LOD) can submit into the same ImDrawList frame
 * without overwriting each other's bindings or uniform payloads before
 * ImGui::Render().
 */
template <typename Payload> class DeferredOverlayQueue {
public:
  DeferredOverlayQueue() = default;

  void beginFrame(Rendering::GpuFrameContext *frame_ctx = nullptr) noexcept {
    payloads_.clear();
    frame_ctx_ = frame_ctx;
    last_frame_ = ImGui::GetFrameCount();
  }

  [[nodiscard]] Payload &enqueue(Payload payload) {
    const int frame = ImGui::GetFrameCount();
    if (frame != last_frame_) {
      payloads_.clear();
      last_frame_ = frame;
    }
    if (payload.frame_ctx == nullptr) {
      payload.frame_ctx = frame_ctx_;
    }
    return payloads_.emplace_back(std::move(payload));
  }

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
  std::deque<Payload> payloads_;
  Rendering::GpuFrameContext *frame_ctx_ = nullptr;
  int last_frame_ = -1;
};

using SilhouetteSubmissionQueue = DeferredOverlayQueue<SilhouetteCbPayload>;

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

// ============================================================================
// Unified GPU Tile-Mask Overlay Bridge (Domain::ChunkTileMask -> SDL_GPU)
// ============================================================================

/**
 * Deferred ImDrawList::AddCallback payload referencing the shared
 * TileMaskOverlayRenderer pipeline, a per-layer TileMaskGpuBuffer,
 * and the active Rendering::GpuFrameContext.
 */
struct TileMaskCbPayload {
  const Rendering::TileMaskOverlayRenderer *pipeline = nullptr;
  const Rendering::TileMaskGpuBuffer *gpu_buffer = nullptr;
  const Rendering::GpuFrameContext *frame_ctx = nullptr;
  Rendering::TileMaskDrawParams params{};
};

using TileMaskSubmissionQueue = DeferredOverlayQueue<TileMaskCbPayload>;

/**
 * Visual styling options for submitting a GPU Domain::ChunkTileMask overlay
 * (Modern wash+hatch+halo+core+outset, or Classic wash+outline with
 * halo_color = 0, hatch_color = 0, outset_px = 0).
 */
struct TileMaskOverlayStyle {
  ImU32 outline_color = 0;
  ImU32 halo_color = 0;
  ImU32 hatch_color = 0;
  ImU32 wash_color = 0;
  float halo_width_px = 3.0f;
  float core_width_px = 1.6f;
  float hatch_width_px = 1.0f;
  float hatch_period_world_px = 4.0f;
  float outset_px = 0.0f;
  float non_active_floor_alpha = 0.55f;
  int max_search_radius = 8;
};

struct TileMaskOverlaySubmitInput {
  ImDrawList *draw_list = nullptr;
  const Domain::ICoordinateTransformer *camera = nullptr;
  const Domain::ChunkTileMask *mask = nullptr;
  Domain::Position origin{0, 0, 0}; // {0,0,0} world-space; anchor for rigid
  bool is_world_space = true;
  int16_t active_floor = Config::Map::GROUND_LAYER;
  int16_t visible_start_z = Config::Map::MAX_FLOOR; // deepest visible floor
  int16_t visible_end_z = Config::Map::MIN_FLOOR;   // highest visible floor
  glm::ivec4 map_bounds_tiles{0, 0, 0, 0};          // [minX,minY,maxX,maxY]
  Rendering::TileMaskOverlayRenderer *pipeline = nullptr;
  Rendering::TileMaskGpuBuffer *gpu_buffer = nullptr;
  TileMaskSubmissionQueue *queue = nullptr;
  TileMaskOverlayStyle style{};
  Rendering::GpuFrameContext *frame_ctx = nullptr;
};

[[nodiscard]] TileMaskOverlayStyle
makeTileMaskOverlayStyle(const HighlightOverlayVisuals &visuals,
                         bool allow_hatch = false,
                         float outset_px = 0.0f) noexcept;

void tileMaskOverlayCallback(const ImDrawList *parent, const ImDrawCmd *cmd);

void submitTileMaskOverlayCallback(ImDrawList *draw_list,
                                   TileMaskCbPayload &payload);

/**
 * Syncs `input.mask` incrementally into `input.gpu_buffer`, builds per-floor
 * viewport-clamped quads (back-to-front with exact camera Z-parallax), and
 * submits deferred ImDrawList callbacks using `input.pipeline`.
 * Returns true if at least one visible floor quad was submitted.
 */
[[nodiscard]] bool
submitTileMaskOverlay(const TileMaskOverlaySubmitInput &input);

} // namespace Presentation
} // namespace MapEditor
