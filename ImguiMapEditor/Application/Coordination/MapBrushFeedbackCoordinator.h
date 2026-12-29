#pragma once

#include "Core/IMapBrushFeedbackCoordinator.h"
#include "Domain/Position.h"
#include "Domain/SelectionSettings.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushSystem;
} // namespace Brushes

namespace Core {
class IEditorSessionView;
class IMapDocumentView;
class ISessionUiState;
} // namespace Core

namespace Domain {
class ICoordinateTransformer;
} // namespace Domain

namespace Rendering {
struct BucketRegionPreviewCache;
} // namespace Rendering

namespace Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace AppLogic {

/**
 * Coordinates brush clicks/strokes, selection drag-moves, brush diagnostic
 * feedback, and cached Ctrl+D bucket fill previews + cursor hints.
 */
class MapBrushFeedbackCoordinator : public Core::IMapBrushFeedbackCoordinator {
public:
  using Context = Core::IMapBrushFeedbackCoordinator::Context;
  using HoveredItemPicker =
      Core::IMapBrushFeedbackCoordinator::HoveredItemPicker;
  using DragStartKind = Core::IMapBrushFeedbackCoordinator::DragStartKind;

  MapBrushFeedbackCoordinator();
  ~MapBrushFeedbackCoordinator() override;

  MapBrushFeedbackCoordinator(const MapBrushFeedbackCoordinator &) = delete;
  MapBrushFeedbackCoordinator &
  operator=(const MapBrushFeedbackCoordinator &) = delete;

  bool applySingleBrushClick(const Context &ctx, const Domain::Position &pos,
                             int mods,
                             Core::IMapDocumentView *document) override;

  DragStartKind beginDrag(const Context &ctx, const Domain::Position &pos,
                          int mods, Core::IMapDocumentView *document) override;

  void continueBrushDrag(const Context &ctx, const Domain::Position &pos,
                         Core::IMapDocumentView *document,
                         std::optional<int> live_mods = std::nullopt) override;

  void endDrag(const Context &ctx, const Domain::Position &pos,
               Core::IEditorSessionView *session,
               std::optional<int> release_mods = std::nullopt) override;

  void cancelActiveDrag(Brushes::BrushController *brush_controller,
                        Core::ISessionUiState *ui_state = nullptr) override;

  void updateBucketPreview(
      const Context &ctx, const Domain::ICoordinateTransformer &camera,
      const Domain::Position &pos, bool ignore_room_walls, bool erase_mode,
      Core::IEditorSessionView *session, int64_t anim_item_ms = 0,
      int64_t anim_creature_ms = 0,
      std::optional<glm::vec2> pixel_offset = std::nullopt,
      HoveredItemPicker hovered_item_picker = {}) override;

  void clearBucketPreview(
      Brushes::BrushController *brush_controller) noexcept override;

  [[nodiscard]] const Services::Selection::BucketPreviewData *
  getBucketPreview() const noexcept override;

  [[nodiscard]] bool isDraggingSelection() const noexcept override {
    return is_dragging_;
  }
  [[nodiscard]] bool isBrushDragging() const noexcept override {
    return is_brush_dragging_;
  }

private:
  bool is_dragging_ = false;
  Domain::Position drag_start_pos_;

  bool is_brush_dragging_ = false;
  Domain::Position last_brush_pos_;

  std::unique_ptr<Rendering::BucketRegionPreviewCache> bucket_preview_cache_;
  uint64_t bucket_sel_cache_rev_ = 0;
  bool bucket_sel_cache_valid_ = false;
  std::vector<Domain::Position> bucket_sel_cache_positions_;
};

} // namespace AppLogic
} // namespace MapEditor
