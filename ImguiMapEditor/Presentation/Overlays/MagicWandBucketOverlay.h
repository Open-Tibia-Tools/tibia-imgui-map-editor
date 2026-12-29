#pragma once

#include "Core/HighlightSettings.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/OuterAreaPerimeterRenderer.h"
#include "Presentation/Overlays/SilhouetteImGuiBridge.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <unordered_set>
#include <vector>

namespace MapEditor::Presentation {

class SelectionGestureOverlay;

/**
 * Cohesive overlay collaborator owning GPU Slot-2 mask state and tile-span
 * fallback scratch buffers for live Magic Wand and Bucket Fill previews.
 */
class MagicWandBucketOverlay {
public:
  MagicWandBucketOverlay() = default;

  void setSilhouettePipeline(Rendering::SilhouetteOverlayRenderer *pipeline,
                             SilhouetteSubmissionQueue *queue) noexcept {
    silhouette_pipeline_ = pipeline;
    silhouette_queue_ = queue;
  }

  void clearCache() noexcept {
    mask_upload_tracker_.reset();
    mask_texture_.reset();
  }

  [[nodiscard]] const Rendering::SilhouetteMaskTexture &
  getMaskTexture() const noexcept {
    return mask_texture_;
  }

  [[nodiscard]] bool isGpuSilhouetteAvailable() const noexcept {
    return silhouette_pipeline_ && silhouette_queue_ &&
           silhouette_pipeline_->isInitialized();
  }

  void renderMagicWandPreview(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const Services::Selection::MagicWandPreview &preview,
      const glm::vec2 &mouse_screen,
      const Core::HighlightSettings *highlight_settings,
      const SelectionGestureOverlay &gesture_overlay);

  void renderBucketPreview(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const Services::Selection::BucketPreviewData &preview,
      const Core::HighlightSettings *highlight_settings);

  void renderBucketPreview(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const Services::Selection::BucketPreviewData &preview,
      const SilhouetteOverlayStyle &style, bool draw_outline = true);

  void renderBucketPreview(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const Services::Selection::BucketPreviewData &preview,
      ImU32 outline_color, ImU32 hatch_color, ImU32 wash_color,
      bool draw_outline = true);

private:
  struct PreviewTileEdge {
    int16_t z = 7;
    int32_t x0 = 0;
    int32_t y0 = 0;
    int32_t x1 = 0;
    int32_t y1 = 0;
  };

  bool emitUnifiedMaskGpu(ImDrawList *draw_list,
                          const Domain::ICoordinateTransformer &camera,
                          const Services::Selection::UnifiedMaskData &m,
                          float zoom, const SilhouetteOverlayStyle &style);

  void drawTileSpanFallback(ImDrawList *draw_list,
                            const Domain::ICoordinateTransformer &camera,
                            const std::vector<Domain::Position> &tiles,
                            uint64_t rev, const Domain::Position &origin,
                            float zoom, bool snap_round,
                            const SilhouetteOverlayStyle &style);

  Rendering::SilhouetteMaskTexture mask_texture_;
  SilhouetteMaskUploadTracker mask_upload_tracker_{};
  Rendering::SilhouetteOverlayRenderer *silhouette_pipeline_ = nullptr;
  SilhouetteSubmissionQueue *silhouette_queue_ = nullptr;

  std::unordered_set<uint64_t> preview_tile_set_;
  std::vector<AreaTileSpan> preview_spans_;
  std::vector<PreviewTileEdge> preview_edges_;
  uint64_t preview_cached_rev_ = 0;
  Domain::Position preview_cached_origin_;
  size_t preview_cached_count_ = 0;
};

} // namespace MapEditor::Presentation
