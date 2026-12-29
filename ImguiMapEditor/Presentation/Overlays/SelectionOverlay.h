#pragma once
#include "Core/FloorVisibilityMode.h"
#include "Core/HighlightSettings.h"
#include "Core/TextureHandle.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Presentation/Overlays/MagicWandBucketOverlay.h"
#include "Presentation/Overlays/SelectionGestureOverlay.h"
#include "Presentation/Overlays/SilhouetteImGuiBridge.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Services/Selection/FloorScopeHelper.h"
#include "Services/Selection/ISelectionObserver.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <string_view>
#include <vector>

namespace MapEditor {

namespace Rendering {

class ISelectionDataProvider;

/**
 * Facade rendering Classic spawn highlights and hover target outlines while
 * composing dedicated Presentation collaborators for selection gestures
 * (SelectionGestureOverlay) and Magic Wand / Bucket previews
 * (MagicWandBucketOverlay).
 *
 * Uses the shared SilhouetteOverlayRenderer pipeline + SilhouetteSubmissionQueue
 * with isolated SilhouetteMaskTexture slots (Hover isolated from Magic Wand /
 * Bucket) so concurrent overlays never collide.
 */
class SelectionOverlay : public Services::Selection::ISelectionObserver {
public:
  SelectionOverlay() = default;
  ~SelectionOverlay() override = default;

  void setSilhouettePipeline(
      SilhouetteOverlayRenderer *pipeline,
      Presentation::SilhouetteSubmissionQueue *queue) noexcept {
    silhouette_pipeline_ = pipeline;
    silhouette_queue_ = queue;
    magic_wand_bucket_overlay_.setSilhouettePipeline(pipeline, queue);
  }

  void clearSilhouetteCache() noexcept {
    magic_wand_bucket_overlay_.clearCache();
    hover_upload_tracker_.reset();
    hover_mask_texture_.reset();
  }

  /**
   * Render Classic multi-floor spawn selection highlights across visible floors.
   * Suppressed in Modern mode where CommittedSelectionOverlay owns selected
   * spawn highlights.
   */
  void render(ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
              const ISelectionDataProvider *selection_provider,
              bool show_all_floors = true,
              Core::FloorVisibilityMode floor_visibility_mode =
                  Core::FloorVisibilityMode::ClientVisible,
              const Core::HighlightSettings *highlight_settings = nullptr);

  /**
   * Render drag selection marquee box tinted by active operation mode and
   * Classic/Modern highlight settings.
   */
  void renderDragBox(
      ImDrawList *draw_list, const glm::vec2 &start_screen,
      const glm::vec2 &current_screen,
      Services::Selection::SelectionOperationMode mode =
          Services::Selection::SelectionOperationMode::Replace,
      const Core::HighlightSettings *highlight_settings = nullptr);

  /**
   * Render lasso selection polygon outline using a hoisted scratch buffer.
   */
  void renderLassoOverlay(
      ImDrawList *draw_list, const std::vector<glm::vec2> &points,
      const glm::vec2 &current_mouse,
      Services::Selection::SelectionOperationMode mode =
          Services::Selection::SelectionOperationMode::Replace,
      bool show_handles = true,
      const Core::HighlightSettings *highlight_settings = nullptr);

  /**
   * Render drag selection dimensions and honest [Replace]/[Add]/[Subtract] badge.
   */
  void renderDragDimensions(
      ImDrawList *draw_list, const glm::vec2 &start_screen,
      const glm::vec2 &current_screen,
      const Domain::ICoordinateTransformer &camera,
      Services::Selection::SelectionOperationMode mode,
      const Core::HighlightSettings *highlight_settings = nullptr);

  void renderCursorBadge(ImDrawList *draw_list,
                         const glm::vec2 &cursor_screen,
                         const Domain::ICoordinateTransformer &camera,
                         std::string_view text, uint32_t accent_color_argb,
                         const char *icon_glyph = nullptr,
                         Core::TextureHandle swatch_tex = {});

  /**
   * Render a hover target outline in Selection Mode (GPU Slot 2 using
   * hover_mask when provided or hover_target.mask when valid and GPU pipeline
   * is initialized; crisp CPU segments fallback otherwise).
   */
  void renderHoverTarget(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const Services::Selection::HoverTargetInfo &hover_target,
      const Core::HighlightSettings *highlight_settings = nullptr,
      const Services::Selection::UnifiedMaskData *hover_mask = nullptr);

  void renderMagicWandPreview(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const Services::Selection::MagicWandPreview &preview,
      const glm::vec2 &mouse_screen,
      const Core::HighlightSettings *highlight_settings = nullptr);

  void renderBucketPreview(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const Services::Selection::BucketPreviewData &preview,
      const Core::HighlightSettings *highlight_settings = nullptr);

  void renderBucketPreview(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const Services::Selection::BucketPreviewData &preview,
      const Presentation::SilhouetteOverlayStyle &style,
      bool draw_outline = true);

  void renderBucketPreview(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const Services::Selection::BucketPreviewData &preview,
      ImU32 outline_color, ImU32 hatch_color, ImU32 wash_color,
      bool draw_outline = true);

  // === ISelectionObserver interface ===

  void onSelectionChanged(
      const std::vector<Domain::Selection::SelectionEntry> &added,
      const std::vector<Domain::Selection::SelectionEntry> &removed) override;

  void onSelectionCleared() override;

  bool isDirty() const { return dirty_; }
  void clearDirty() { dirty_ = false; }
  [[nodiscard]] bool isGpuSilhouetteAvailable() const noexcept {
    return silhouette_pipeline_ && silhouette_queue_ &&
           silhouette_pipeline_->isInitialized();
  }
  [[nodiscard]] const SilhouetteMaskTexture &
  getHoverMaskTexture() const noexcept {
    return hover_mask_texture_;
  }
  [[nodiscard]] const SilhouetteMaskTexture &
  getPreviewMaskTexture() const noexcept {
    return magic_wand_bucket_overlay_.getMaskTexture();
  }

private:
  void renderSelectionIterative(ImDrawList *draw_list,
                                const Domain::ICoordinateTransformer &camera,
                                const ISelectionDataProvider *provider,
                                int floor, float tile_screen_size);

  void renderSelectionViewport(ImDrawList *draw_list,
                               const Domain::ICoordinateTransformer &camera,
                               const ISelectionDataProvider *provider,
                               int floor, float tile_screen_size);

  Presentation::SelectionGestureOverlay gesture_overlay_;
  Presentation::MagicWandBucketOverlay magic_wand_bucket_overlay_;

  SilhouetteMaskTexture hover_mask_texture_;
  Presentation::SilhouetteMaskUploadTracker hover_upload_tracker_{};
  SilhouetteOverlayRenderer *silhouette_pipeline_ = nullptr;
  Presentation::SilhouetteSubmissionQueue *silhouette_queue_ = nullptr;

  bool dirty_ = false;
};

} // namespace Rendering
} // namespace MapEditor
