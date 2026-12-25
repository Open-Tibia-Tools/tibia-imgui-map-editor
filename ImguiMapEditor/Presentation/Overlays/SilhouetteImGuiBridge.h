#pragma once

#include "Domain/Position.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>

namespace MapEditor {

namespace Domain {
class ICoordinateTransformer;
} // namespace Domain

namespace Services::Selection {
struct UnifiedMaskData;
} // namespace Services::Selection

namespace Presentation {

/**
 * Deferred ImDrawList::AddCallback payload for Rendering::SilhouetteOverlayRenderer.
 *
 * IMPORTANT: ImDrawList callbacks execute later during ImGui::Render() /
 * renderDrawData(). Every overlay instance (e.g. SelectionOverlay and
 * SearchTargetPulseOverlay) MUST own its own SilhouetteOverlayRenderer and
 * SilhouetteCbPayload member so concurrent overlays in the same frame never
 * overwrite each other's texture or uniforms before replay.
 */
struct SilhouetteCbPayload {
  Rendering::SilhouetteOverlayRenderer *renderer = nullptr;
  Rendering::SilhouetteDrawParams params{};
};

/**
 * Tracks the last uploaded UnifiedMaskData identity for one overlay instance
 * so steady-state frames (such as 60 FPS uniform-only pulsing) skip redundant
 * GPU texture uploads.
 */
struct SilhouetteMaskUploadTracker {
  uint64_t last_rev = 0;
  Domain::Position last_origin{};
  int last_min_x = 0;
  int last_min_y = 0;
  int last_step = 0;
  int last_w = 0;
  int last_h = 0;
  const uint8_t *last_ptr = nullptr;
  uint64_t upload_seq = 0;

  void reset() noexcept;

  [[nodiscard]] bool
  syncAndUpload(Rendering::SilhouetteOverlayRenderer &renderer,
                const Services::Selection::UnifiedMaskData &mask);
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

[[nodiscard]] glm::vec4 imCol32ToVec4(ImU32 col) noexcept;

/**
 * ImDrawCallback entrypoint: saves/restores OpenGL viewport, scissor, blend,
 * program, texture/sampler, and VAO state around SilhouetteOverlayRenderer::draw.
 */
void silhouetteOverlayCallback(const ImDrawList *parent, const ImDrawCmd *cmd);

/**
 * Enqueues a deferred silhouette draw callback followed by
 * ImDrawCallback_ResetRenderState.
 */
void submitSilhouetteOverlayCallback(ImDrawList *draw_list,
                                     SilhouetteCbPayload &payload);

/**
 * Uploads `mask` if changed, builds viewport-clamped quad/scissor parameters in
 * `payload`, and submits the deferred ImDrawList callback. Returns true when a
 * visible quad was submitted.
 */
[[nodiscard]] bool submitUnifiedSilhouetteMask(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Services::Selection::UnifiedMaskData &mask,
    Rendering::SilhouetteOverlayRenderer &renderer,
    SilhouetteMaskUploadTracker &tracker, SilhouetteCbPayload &payload,
    const SilhouetteOverlayStyle &style);

} // namespace Presentation
} // namespace MapEditor
