#pragma once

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

namespace Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace AppLogic {

struct BucketRegionPreviewCache;

/**
 * Coordinates brush clicks/strokes, selection drag-moves, brush diagnostic
 * feedback, and cached Ctrl+D bucket fill previews + cursor hints.
 */
class MapBrushFeedbackCoordinator {
public:
  struct Context {
    const Domain::SelectionSettings *selection_settings = nullptr;
    Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    Services::ViewSettings *view_settings = nullptr;
    Brushes::BrushSystem *brush_system = nullptr;
    Brushes::BrushController *brush_controller = nullptr;
    int64_t last_item_anim_ms = 0;
    int64_t last_creature_anim_ms = 0;
  };

  struct HoveredItemPicker {
    void *context = nullptr;
    uint16_t (*pick)(void *context, const Domain::Position &pos,
                     const glm::vec2 &pixel_offset,
                     const Core::IMapDocumentView *document, float zoom,
                     int64_t anim_time_ms) = nullptr;

    [[nodiscard]] uint16_t operator()(const Domain::Position &pos,
                                      const glm::vec2 &pixel_offset,
                                      const Core::IMapDocumentView *document,
                                      float zoom,
                                      int64_t anim_time_ms) const {
      return pick ? pick(context, pos, pixel_offset, document, zoom,
                         anim_time_ms)
                  : uint16_t{0};
    }
  };

  enum class DragStartKind {
    None,
    BrushClick,
    BrushStroke,
    SelectionDrag,
  };

  MapBrushFeedbackCoordinator();
  ~MapBrushFeedbackCoordinator();

  MapBrushFeedbackCoordinator(const MapBrushFeedbackCoordinator &) = delete;
  MapBrushFeedbackCoordinator &
  operator=(const MapBrushFeedbackCoordinator &) = delete;

  bool applySingleBrushClick(const Context &ctx, const Domain::Position &pos,
                             int mods, Core::IMapDocumentView *document);

  DragStartKind beginDrag(const Context &ctx, const Domain::Position &pos,
                          int mods, Core::IMapDocumentView *document);

  void continueBrushDrag(const Context &ctx, const Domain::Position &pos,
                         Core::IMapDocumentView *document,
                         std::optional<int> live_mods = std::nullopt);

  void endDrag(const Context &ctx, const Domain::Position &pos,
               Core::IEditorSessionView *session,
               std::optional<int> release_mods = std::nullopt);

  void cancelActiveDrag(Brushes::BrushController *brush_controller,
                        Core::ISessionUiState *ui_state = nullptr);

  void updateBucketPreview(
      const Context &ctx, const Domain::ICoordinateTransformer &camera,
      const Domain::Position &pos, bool ignore_room_walls, bool erase_mode,
      Core::IEditorSessionView *session, int64_t anim_item_ms = 0,
      int64_t anim_creature_ms = 0,
      std::optional<glm::vec2> pixel_offset = std::nullopt,
      HoveredItemPicker hovered_item_picker = {});

  void clearBucketPreview(Brushes::BrushController *brush_controller) noexcept;

  [[nodiscard]] const Services::Selection::BucketPreviewData *
  getBucketPreview() const noexcept;

  [[nodiscard]] bool isDraggingSelection() const noexcept {
    return is_dragging_;
  }
  [[nodiscard]] bool isBrushDragging() const noexcept {
    return is_brush_dragging_;
  }

private:
  bool is_dragging_ = false;
  Domain::Position drag_start_pos_;

  bool is_brush_dragging_ = false;
  Domain::Position last_brush_pos_;

  std::unique_ptr<BucketRegionPreviewCache> bucket_preview_cache_;
  uint64_t bucket_sel_cache_rev_ = 0;
  bool bucket_sel_cache_valid_ = false;
  std::vector<Domain::Position> bucket_sel_cache_positions_;
};

} // namespace AppLogic
} // namespace MapEditor
