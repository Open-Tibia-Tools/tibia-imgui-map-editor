#pragma once
#include "Application/Selection/FloorScopeHelper.h"
#include "Application/Selection/ISelectionStrategy.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Services/Selection/ISelectionObserver.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <imgui.h>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace MapEditor {
namespace AppLogic {
class EditorSession;
struct MagicWandPreview;
}

namespace Rendering {

// Forward declaration
class ISelectionDataProvider;

/**
 * Renders selection highlights, dashed marquee boxes, lasso outlines,
 * and optional Pixel-Perfect hover target outlines.
 *
 * Single responsibility: selection visualization.
 * Uses ISelectionDataProvider interface for clean separation from
 * SelectionService and avoids per-frame heap allocations.
 */
class SelectionOverlay : public Services::Selection::ISelectionObserver {
public:
  SelectionOverlay() = default;
  ~SelectionOverlay() override = default;

  /**
   * Render multi-floor spawn selection highlights across visible floors.
   */
  void render(ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
              const ISelectionDataProvider *selection_provider,
              bool show_all_floors = true,
              Core::FloorVisibilityMode floor_visibility_mode =
                  Core::FloorVisibilityMode::ClientVisible);

  /**
   * Render dashed drag selection marquee box tinted by active operation mode.
   */
  void renderDragBox(
      ImDrawList *draw_list, const glm::vec2 &start_screen,
      const glm::vec2 &current_screen,
      AppLogic::SelectionOperationMode mode =
          AppLogic::SelectionOperationMode::Replace);

  /**
   * Render lasso selection polygon outline using a hoisted scratch buffer.
   */
  void renderLassoOverlay(
      ImDrawList *draw_list, const std::vector<glm::vec2> &points,
      const glm::vec2 &current_mouse,
      AppLogic::SelectionOperationMode mode =
          AppLogic::SelectionOperationMode::Replace,
      bool show_handles = true);

  /**
   * Render drag selection dimensions and honest [Replace]/[Add]/[Subtract] badge.
   */
  void renderDragDimensions(ImDrawList *draw_list,
                            const glm::vec2 &start_screen,
                            const glm::vec2 &current_screen,
                            const Domain::ICoordinateTransformer &camera,
                            AppLogic::SelectionOperationMode mode);

  void renderCursorBadge(ImDrawList *draw_list,
                         const glm::vec2 &cursor_screen,
                         const Domain::ICoordinateTransformer &camera,
                         std::string_view text, uint32_t accent_color_argb);

  /**
   * Render a subtle Pixel-Perfect hover target outline when hover_highlight is ON.
   */
  void renderHoverTarget(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const AppLogic::HoverTargetInfo &hover_target,
      ImU32 outline_color = IM_COL32(115, 235, 255, 245),
      ImU32 hatch_color = 0);

  /**
   * Render live Tab-hold Magic Wand preview (fill/hatch, merged perimeter, badge).
   */
  void renderMagicWandPreview(
      ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
      const AppLogic::MagicWandPreview &preview, const glm::vec2 &mouse_screen,
      ImU32 outline_color = IM_COL32(115, 235, 255, 235),
      ImU32 hatch_color = 0);

  // === ISelectionObserver interface ===

  void onSelectionChanged(
      const std::vector<Domain::Selection::SelectionEntry> &added,
      const std::vector<Domain::Selection::SelectionEntry> &removed) override;

  void onSelectionCleared() override;

  bool isDirty() const { return dirty_; }
  void clearDirty() { dirty_ = false; }

private:
  void renderSelectionIterative(ImDrawList *draw_list,
                                const Domain::ICoordinateTransformer &camera,
                                const ISelectionDataProvider *provider,
                                int floor, float tile_screen_size);

  void renderSelectionViewport(ImDrawList *draw_list,
                               const Domain::ICoordinateTransformer &camera,
                               const ISelectionDataProvider *provider,
                               int floor, float tile_screen_size);

  // Hoisted scratch buffers to guarantee zero per-frame allocations
  struct WandTileSpan { int16_t z; int32_t y; int32_t x0; int32_t x1; };
  struct WandTileEdge { int16_t z; int32_t x0; int32_t y0; int32_t x1; int32_t y1; };
  std::vector<ImVec2> lasso_scratch_points_;
  std::unordered_set<uint64_t> wand_preview_tile_set_;
  std::vector<WandTileSpan> wand_preview_spans_;
  std::vector<WandTileEdge> wand_preview_edges_;
  uint64_t wand_preview_cached_rev_ = 0;
  Domain::Position wand_preview_cached_origin_;
  size_t wand_preview_cached_count_ = 0;

  // Dirty flag - set by observer callbacks, cleared after render
  bool dirty_ = false;
};

} // namespace Rendering
} // namespace MapEditor

