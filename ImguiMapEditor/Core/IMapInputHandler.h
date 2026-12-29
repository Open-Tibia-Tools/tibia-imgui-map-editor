#pragma once

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>

namespace MapEditor {

namespace Domain {
class ICoordinateTransformer;
struct Position;
} // namespace Domain

namespace Services::Selection {
enum class SelectionOperationMode : uint8_t;
struct BucketPreviewData;
struct HoverTargetInfo;
struct MagicWandPreview;
} // namespace Services::Selection

namespace Core {

class IEditorSessionView;
class IMapDocumentView;
class ISessionUiState;

/**
 * Narrow canvas input & interactive preview contract implemented by
 * Controllers::MapInputController. Decouples UI/Map/ views from concrete
 * Controllers/ headers.
 */
class IMapInputHandler {
public:
  virtual ~IMapInputHandler() = default;

  // === Primary Mouse / Selection Actions ===

  virtual void onLeftClick(const Domain::Position &pos, int mods,
                           const glm::vec2 &pixel_offset,
                           IEditorSessionView *session, float zoom = 0.0f,
                           int64_t anim_time_ms = 0) = 0;

  [[nodiscard]] virtual bool
  isSomethingSelectedAt(const Domain::Position &pos,
                        const glm::vec2 &pixel_offset,
                        IEditorSessionView *session, float zoom = 0.0f,
                        int64_t anim_time_ms = 0) = 0;

  virtual void onLeftDragStart(const Domain::Position &pos, int mods,
                               IMapDocumentView *document) = 0;

  virtual void onLeftDragEnd(const Domain::Position &pos,
                             IEditorSessionView *session,
                             std::optional<int> release_mods = std::nullopt) = 0;

  virtual void onMouseMove(const Domain::Position &pos,
                           IMapDocumentView *document,
                           std::optional<int> live_mods = std::nullopt) = 0;

  virtual void onRightClick(const Domain::Position &pos, int mods,
                            const glm::vec2 &pixel_offset,
                            IEditorSessionView *session, float zoom = 0.0f,
                            int64_t anim_time_ms = 0) = 0;

  virtual void onDoubleClick(const Domain::Position &pos,
                             const glm::vec2 &pixel_offset,
                             IEditorSessionView *session, float zoom = 0.0f,
                             int64_t anim_time_ms = 0) = 0;

  virtual void applyBoxSelection(const Domain::Position &start_tile,
                                 const Domain::Position &end_tile,
                                 Services::Selection::SelectionOperationMode mode,
                                 IEditorSessionView *session) = 0;

  virtual size_t onMagicWandClick(const Domain::ICoordinateTransformer &camera,
                                  const Domain::Position &pos,
                                  const glm::vec2 &pixel_offset, int mods,
                                  IEditorSessionView *session,
                                  int64_t anim_time_ms = 0) = 0;

  virtual void updateMagicWandPreview(
      const Domain::ICoordinateTransformer &camera,
      const Domain::Position &pos, const glm::vec2 &pixel_offset, bool additive,
      IEditorSessionView *session, int64_t anim_time_ms = 0) = 0;

  virtual void clearMagicWandPreview() noexcept = 0;

  [[nodiscard]] virtual const Services::Selection::MagicWandPreview *
  getMagicWandPreview() const noexcept = 0;

  virtual void updateBucketPreview(
      const Domain::ICoordinateTransformer &camera, const Domain::Position &pos,
      bool ignore_room_walls, bool erase_mode, IEditorSessionView *session,
      int64_t anim_item_ms = 0, int64_t anim_creature_ms = 0,
      std::optional<glm::vec2> pixel_offset = std::nullopt) = 0;

  virtual void clearBucketPreview() noexcept = 0;

  [[nodiscard]] virtual const Services::Selection::BucketPreviewData *
  getBucketPreview() const noexcept = 0;

  // === State Reset & Hover Target ===

  virtual void cancelActiveDrag(ISessionUiState *ui_state = nullptr) = 0;

  virtual void resetInputState(ISessionUiState *ui_state = nullptr) = 0;

  virtual void updateHoverTarget(const Domain::Position &pos,
                                 const glm::vec2 &pixel_offset,
                                 const IMapDocumentView *document,
                                 float zoom = 0.0f,
                                 int64_t anim_time_ms = 0) = 0;

  [[nodiscard]] virtual uint16_t
  pickPixelPerfectHoveredItemId(const Domain::Position &pos,
                                const glm::vec2 &pixel_offset,
                                const IMapDocumentView *document,
                                float zoom = 0.0f,
                                int64_t anim_time_ms = 0) = 0;

  virtual void clearHoverTarget() noexcept = 0;

  [[nodiscard]] virtual const Services::Selection::HoverTargetInfo &
  getHoverTarget() const noexcept = 0;

  // === Teleport Eyedropper Hooks ===

  [[nodiscard]] virtual bool isTeleportPicking() const noexcept = 0;
  [[nodiscard]] virtual bool
  handleTeleportPickClick(const Domain::Position &pos) = 0;
  virtual void cancelTeleportPicking() = 0;

  // === Context Menu & Animation Time ===

  [[nodiscard]] virtual bool shouldShowContextMenu() const noexcept = 0;
  virtual void clearContextMenuFlag() noexcept = 0;
  [[nodiscard]] virtual const Domain::Position &
  getContextMenuPosition() const noexcept = 0;
  virtual void setAnimationTime(int64_t item_ms,
                                int64_t creature_ms) noexcept = 0;

protected:
  IMapInputHandler() = default;
  IMapInputHandler(const IMapInputHandler &) = default;
  IMapInputHandler &operator=(const IMapInputHandler &) = default;
  IMapInputHandler(IMapInputHandler &&) = default;
  IMapInputHandler &operator=(IMapInputHandler &&) = default;
};

} // namespace Core
} // namespace MapEditor
