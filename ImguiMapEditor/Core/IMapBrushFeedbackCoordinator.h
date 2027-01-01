#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <optional>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushSystem;
} // namespace Brushes

namespace Domain {
class ICoordinateTransformer;
struct Position;
struct SelectionSettings;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
namespace Selection {
struct BucketPreviewData;
} // namespace Selection
} // namespace Services

namespace Core {

class IEditorSessionView;
class IMapDocumentView;
class ISessionUiState;

/**
 * Narrow brush-click, drag-move, and bucket-preview feedback contract
 * implemented by AppLogic::MapBrushFeedbackCoordinator. Decouples
 * Controllers/MapInputController from concrete Application/Coordination/.
 */
class IMapBrushFeedbackCoordinator {
public:
  struct Context {
    const Domain::SelectionSettings *selection_settings = nullptr;
    const Services::ClientDataService *client_data = nullptr;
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
                     const IMapDocumentView *document, float zoom,
                     int64_t anim_time_ms) = nullptr;

    [[nodiscard]] uint16_t operator()(const Domain::Position &pos,
                                      const glm::vec2 &pixel_offset,
                                      const IMapDocumentView *document,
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

  virtual ~IMapBrushFeedbackCoordinator() = default;

  virtual bool applySingleBrushClick(const Context &ctx,
                                     const Domain::Position &pos, int mods,
                                     IMapDocumentView *document) = 0;

  virtual DragStartKind beginDrag(const Context &ctx,
                                  const Domain::Position &pos, int mods,
                                  IMapDocumentView *document) = 0;

  virtual void continueBrushDrag(
      const Context &ctx, const Domain::Position &pos,
      IMapDocumentView *document,
      std::optional<int> live_mods = std::nullopt) = 0;

  virtual void endDrag(const Context &ctx, const Domain::Position &pos,
                       IEditorSessionView *session,
                       std::optional<int> release_mods = std::nullopt) = 0;

  virtual void cancelActiveDrag(Brushes::BrushController *brush_controller,
                                ISessionUiState *ui_state = nullptr) = 0;

  virtual void updateBucketPreview(
      const Context &ctx, const Domain::ICoordinateTransformer &camera,
      const Domain::Position &pos, bool ignore_room_walls, bool erase_mode,
      IEditorSessionView *session, int64_t anim_item_ms = 0,
      int64_t anim_creature_ms = 0,
      std::optional<glm::vec2> pixel_offset = std::nullopt,
      HoveredItemPicker hovered_item_picker = {}) = 0;

  virtual void
  clearBucketPreview(Brushes::BrushController *brush_controller) noexcept = 0;

  [[nodiscard]] virtual const Services::Selection::BucketPreviewData *
  getBucketPreview() const noexcept = 0;

  [[nodiscard]] virtual bool isDraggingSelection() const noexcept = 0;
  [[nodiscard]] virtual bool isBrushDragging() const noexcept = 0;

protected:
  IMapBrushFeedbackCoordinator() = default;
  IMapBrushFeedbackCoordinator(const IMapBrushFeedbackCoordinator &) = default;
  IMapBrushFeedbackCoordinator &
  operator=(const IMapBrushFeedbackCoordinator &) = default;
  IMapBrushFeedbackCoordinator(IMapBrushFeedbackCoordinator &&) = default;
  IMapBrushFeedbackCoordinator &
  operator=(IMapBrushFeedbackCoordinator &&) = default;
};

} // namespace Core
} // namespace MapEditor
