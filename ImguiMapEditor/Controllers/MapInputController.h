#pragma once
#include "Core/IMapBrushFeedbackCoordinator.h"
#include "Core/IMapInputHandler.h"
#include "Domain/Position.h"
#include "Domain/SelectionSettings.h"
#include "Rendering/Selection/ISelectionStrategy.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Selection/FloorScopeHelper.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <utility>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
class ICoordinateTransformer;
} // namespace Domain
namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services
namespace Brushes {
class BrushController;
class BrushRegistry;
class BrushSystem;
} // namespace Brushes
namespace Core {
class ICanvasModeService;
class IEditorSessionView;
class IMapDocumentView;
class ISessionUiState;
} // namespace Core

namespace Rendering {
struct MagicWandPreviewCache;
} // namespace Rendering

namespace Controllers {

/**
 * Handles all map-related mouse and selection input coordination.
 * Extracted from MapPanel for separation of concerns.
 */
class MapInputController : public Core::IMapInputHandler {
public:
  MapInputController(
      Domain::SelectionSettings &settings,
      const Services::ClientDataService *client_data,
      std::unique_ptr<Core::IMapBrushFeedbackCoordinator> brush_feedback =
          nullptr);
  ~MapInputController() override;

  // === Primary Mouse / Selection Actions ===

  void onLeftClick(const Domain::Position &pos, int mods,
                   const glm::vec2 &pixel_offset,
                   Core::IEditorSessionView *session, float zoom = 0.0f,
                   int64_t anim_time_ms = 0) override;

  [[nodiscard]] bool isSomethingSelectedAt(const Domain::Position &pos,
                                           const glm::vec2 &pixel_offset,
                                           Core::IEditorSessionView *session,
                                           float zoom = 0.0f,
                                           int64_t anim_time_ms = 0) override;

  void onLeftDragStart(const Domain::Position &pos, int mods,
                       Core::IMapDocumentView *document) override;

  void onLeftDragEnd(const Domain::Position &pos,
                     Core::IEditorSessionView *session,
                     std::optional<int> release_mods = std::nullopt) override;

  void onMouseMove(const Domain::Position &pos,
                   Core::IMapDocumentView *document,
                   std::optional<int> live_mods = std::nullopt) override;

  void onRightClick(const Domain::Position &pos, int mods,
                    const glm::vec2 &pixel_offset,
                    Core::IEditorSessionView *session, float zoom = 0.0f,
                    int64_t anim_time_ms = 0) override;

  void onDoubleClick(const Domain::Position &pos, const glm::vec2 &pixel_offset,
                     Core::IEditorSessionView *session, float zoom = 0.0f,
                     int64_t anim_time_ms = 0) override;

  /**
   * Apply Shift / Ctrl+Shift / Alt+Shift box selection across active floor scope.
   */
  void applyBoxSelection(const Domain::Position &start_tile,
                         const Domain::Position &end_tile,
                         Services::Selection::SelectionOperationMode mode,
                         Core::IEditorSessionView *session) override;

  /**
   * Tab + Click Magic Wand selection using active strategy & MagicWandMode.
   * @return Number of matched entities affected.
   */
  size_t onMagicWandClick(const Domain::ICoordinateTransformer &camera,
                          const Domain::Position &pos,
                          const glm::vec2 &pixel_offset, int mods,
                          Core::IEditorSessionView *session,
                          int64_t anim_time_ms = 0) override;

  /**
   * Update the cached 0-I/O Tab-hold Magic Wand preview under the cursor.
   */
  void updateMagicWandPreview(const Domain::ICoordinateTransformer &camera,
                              const Domain::Position &pos,
                              const glm::vec2 &pixel_offset, bool additive,
                              Core::IEditorSessionView *session,
                              int64_t anim_time_ms = 0) override;

  void clearMagicWandPreview() noexcept override;

  [[nodiscard]] const Services::Selection::MagicWandPreview *
  getMagicWandPreview() const noexcept override;

  /**
   * Update the cached zero-TileDiff Ctrl+D Bucket Fill preview under cursor.
   */
  void updateBucketPreview(
      const Domain::ICoordinateTransformer &camera, const Domain::Position &pos,
      bool ignore_room_walls, bool erase_mode,
      Core::IEditorSessionView *session, int64_t anim_item_ms = 0,
      int64_t anim_creature_ms = 0,
      std::optional<glm::vec2> pixel_offset = std::nullopt) override;

  void clearBucketPreview() noexcept override;

  [[nodiscard]] const Services::Selection::BucketPreviewData *
  getBucketPreview() const noexcept override;

  // === State Reset & Hover Target ===

  /**
   * Cancel any in-progress item drag or brush stroke cleanly (e.g. on Escape).
   */
  void cancelActiveDrag(Core::ISessionUiState *ui_state = nullptr) override;

  /**
   * Reset all transient input/drag/context/hover state (e.g. on tab switch).
   */
  void resetInputState(Core::ISessionUiState *ui_state = nullptr) override;

  /**
   * Update the 0-I/O Pixel-Perfect hover target under the cursor.
   * Clears hover_target_ when disabled or no valid entity is under cursor.
   */
  void updateHoverTarget(const Domain::Position &pos,
                         const glm::vec2 &pixel_offset,
                         const Core::IMapDocumentView *document,
                         float zoom = 0.0f, int64_t anim_time_ms = 0) override;

  /**
   * 0-I/O Pixel-Perfect lookup of the hovered stack item ID at `pos`.
   * Returns 0 when Pixel-Perfect mode is disabled or when no stack item on
   * `pos` itself is hit.
   */
  [[nodiscard]] uint16_t
  pickPixelPerfectHoveredItemId(const Domain::Position &pos,
                                const glm::vec2 &pixel_offset,
                                const Core::IMapDocumentView *document,
                                float zoom = 0.0f,
                                int64_t anim_time_ms = 0) override;

  void clearHoverTarget() noexcept override {
    hover_target_.clear();
    hover_cache_key_.valid = false;
  }

  [[nodiscard]] const Services::Selection::HoverTargetInfo &
  getHoverTarget() const noexcept override {
    return hover_target_;
  }

  [[nodiscard]] bool isDraggingSelection() const noexcept {
    return brush_feedback_ && brush_feedback_->isDraggingSelection();
  }
  [[nodiscard]] bool isBrushDragging() const noexcept {
    return brush_feedback_ && brush_feedback_->isBrushDragging();
  }

  // === Property Target & FE-3 Teleport Eyedropper Hooks ===

  using OpenPropertyTargetCallback =
      std::function<void(const Services::Properties::PropertyTarget &)>;

  struct TeleportPickHooks {
    std::function<bool()> is_picking;
    std::function<bool(const Domain::Position &)> on_pick;
    std::function<void()> on_cancel;
  };

  void setOpenPropertyTargetCallback(OpenPropertyTargetCallback cb) {
    open_property_target_callback_ = std::move(cb);
  }
  void setTeleportPickHooks(TeleportPickHooks hooks) {
    teleport_pick_hooks_ = std::move(hooks);
  }
  [[nodiscard]] bool isTeleportPicking() const noexcept override {
    return teleport_pick_hooks_.is_picking &&
           teleport_pick_hooks_.is_picking();
  }
  [[nodiscard]] bool
  handleTeleportPickClick(const Domain::Position &pos) override;
  void cancelTeleportPicking() override;

  // === Context Menu Queries ===

  [[nodiscard]] bool shouldShowContextMenu() const noexcept override {
    return show_context_menu_;
  }
  void clearContextMenuFlag() noexcept override { show_context_menu_ = false; }

  [[nodiscard]] const Domain::Position &
  getContextMenuPosition() const noexcept override {
    return context_menu_pos_;
  }

  // === Dependency Injection ===

  void setClientDataService(const Services::ClientDataService *client_data);
  void setSpriteManager(Services::SpriteManager *sprite_manager) noexcept;
  void setAppSettings(const Services::AppSettings *app_settings) noexcept {
    app_settings_ = app_settings;
  }
  void setViewSettings(Services::ViewSettings *view_settings) noexcept {
    view_settings_ = view_settings;
  }
  void setBrushSystem(Brushes::BrushSystem *brush_system) noexcept {
    brush_system_ = brush_system;
  }
  void setBrushController(Brushes::BrushController *brush_controller) noexcept {
    brush_controller_ = brush_controller;
  }
  void setModeCoordinator(Core::ICanvasModeService *mode_coordinator) noexcept {
    mode_coordinator_ = mode_coordinator;
  }
  void setAnimationTime(int64_t item_ms, int64_t creature_ms) noexcept override {
    last_item_anim_ms_ = item_ms;
    last_creature_anim_ms_ = creature_ms;
  }

  [[nodiscard]] Domain::SelectionSettings &getSelectionSettings() noexcept {
    return settings_;
  }
  [[nodiscard]] const Domain::SelectionSettings &
  getSelectionSettings() const noexcept {
    return settings_;
  }

private:
  void ensureCorrectStrategy(const Core::IMapDocumentView *document = nullptr);
  [[nodiscard]] Rendering::SelectionPickContext
  buildPickContext(const Domain::Position &pos, float zoom,
                   int64_t anim_time_ms, bool allow_lazy_decode,
                   const Core::IMapDocumentView *document = nullptr) const;
  [[nodiscard]] Core::IMapBrushFeedbackCoordinator::Context
  buildBrushFeedbackContext() const noexcept;

  Domain::SelectionSettings &settings_;
  const Services::AppSettings *app_settings_ = nullptr;
  const Services::ClientDataService *client_data_ = nullptr;
  Services::SpriteManager *sprite_manager_ = nullptr;
  Services::ViewSettings *view_settings_ = nullptr;
  Brushes::BrushSystem *brush_system_ = nullptr;

  std::unique_ptr<Rendering::ISelectionStrategy> current_strategy_;
  bool strategy_is_pixel_perfect_ = false;
  const Services::ClientDataService *strategy_client_data_ = nullptr;

  // Context menu state
  bool show_context_menu_ = false;
  Domain::Position context_menu_pos_;

  // Hover preview target (0-I/O) and Magic Wand Tab-hold preview cache
  Services::Selection::HoverTargetInfo hover_target_;
  uint64_t hover_mask_revision_ = 0;
  struct PickCacheBaseKey {
    bool valid = false;
    const Core::IMapDocumentView *document = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    uint64_t map_epoch = 0;
    uint64_t sprite_gen = 0;
    size_t mask_count = 0;
    Domain::Position pos{};
    int px = 0;
    int py = 0;
    int zoom_q = 0;
    int64_t anim_bucket = 0;
    bool pixel_perfect = false;
    bool show_all_floors = true;
    bool show_creatures = true;
    bool show_spawns = true;
    int vis_mode = 0;
    bool animate_items = true;
    bool animate_creatures = true;

    bool operator==(const PickCacheBaseKey &) const noexcept = default;
  };
  [[nodiscard]] PickCacheBaseKey buildPickCacheBaseKey(
      const Domain::Position &pos, const glm::vec2 &pixel_offset, float zoom,
      int64_t anim_time_ms, const Core::IMapDocumentView *document,
      const Rendering::SelectionPickContext &pick_ctx) const;
  PickCacheBaseKey hover_cache_key_{};
  struct WandCallCacheKey : PickCacheBaseKey {
    const Brushes::BrushRegistry *registry = nullptr;
    uint64_t registry_epoch = 0;
    int mode = 0;
    int floor_scope = 0;
    bool compensated = true;
    bool constrain_to_room = false;
    bool visual_similarity = false;
    int visual_similarity_threshold = 75;
    int32_t vp_min_x = 0;
    int32_t vp_min_y = 0;
    int32_t vp_max_x = 0;
    int32_t vp_max_y = 0;

    bool operator==(const WandCallCacheKey &) const noexcept = default;
  } wand_call_cache_key_{};
  std::unique_ptr<Rendering::MagicWandPreviewCache> magic_wand_preview_cache_;
  std::unique_ptr<Core::IMapBrushFeedbackCoordinator> brush_feedback_;
  int64_t last_item_anim_ms_ = 0;
  int64_t last_creature_anim_ms_ = 0;

  OpenPropertyTargetCallback open_property_target_callback_;
  TeleportPickHooks teleport_pick_hooks_;

  // Brush painting & mode coordination (non-owning)
  Brushes::BrushController *brush_controller_ = nullptr;
  Core::ICanvasModeService *mode_coordinator_ = nullptr;
};

} // namespace Controllers
} // namespace MapEditor
