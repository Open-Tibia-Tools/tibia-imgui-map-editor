#pragma once

#include "Core/Config.h"
#include "Core/ScopedOwnerToken.h"
#include "Domain/Position.h"
#include "Presentation/Dialogs/ValidationWarningQueue.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include <cstdint>
#include <functional>
#include <optional>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
namespace UserFeedback {
class IFeedbackSink;
}
} // namespace Core

namespace Domain {
struct SelectionSettings;
class Tile;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
namespace Properties {
class PropertyUniquenessIndex;
} // namespace Properties
} // namespace Services

namespace Presentation {

/**
 * Value-ownable Presentation controller for the dockable BrowseTileWindow
 * ("Tile Properties"). Orchestrates view rendering and owns ALL map/history
 * mutations, validation warning confirmations via IFeedbackSink (with
 * "Go To Conflict" camera jump), and session-scoped cleanup.
 */
class BrowseTileController {
public:
  using SessionID = uint64_t;

  struct ProcessContext {
    UI::BrowseTileWindow *window = nullptr;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    Brushes::BrushRegistry *mutable_brushes = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    const Services::AppSettings *app_settings = nullptr;
    const Services::ViewSettings *view_settings = nullptr;
    const Domain::SelectionSettings *selection_settings = nullptr;
    Services::Properties::PropertyUniquenessIndex *uniqueness_index = nullptr;
    SessionID active_session_id = 0;
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;
    bool *p_visible = nullptr;

    std::function<void(const Services::Properties::PropertyTarget &)>
        on_open_properties;
    std::function<void(const Domain::Position &)> on_jump_to_pos;
    std::function<void(const Services::Properties::PropertyTarget &)>
        on_pick_teleport_on_map;
    std::function<void(const Domain::Position &, uint64_t)>
        on_open_container_add;
    std::function<void(uint16_t)> on_select_raw;
    std::function<bool(const UI::MapContextAction &)> on_context_action;
    bool show_notifications = true;
    bool read_only = false;
    bool registries_busy = false;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *feedback) noexcept {
    injected_feedback_ = feedback;
  }

  void cancel() noexcept;
  void cancelIfSession(SessionID session_id) noexcept;

  void processFrame(const ProcessContext &ctx);
  bool flushPendingEdit(const ProcessContext &ctx);

  [[nodiscard]] bool hasPendingWarning() const noexcept {
    return warning_queue_.hasPending();
  }

private:
  struct PendingItemCommit {
    SessionID session_id = 0;
    Services::Properties::PropertyTarget target{};
    Services::Properties::ItemPropertyCapabilities caps{};
    Services::Properties::ItemPropertyEdit edit{};
    Services::Properties::ItemPropertyEdit baseline_live_edit{};
    uint64_t expected_map_epoch = 0;
  };

  struct BoundWarningContext {
    UI::BrowseTileWindow *window = nullptr;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    const Services::AppSettings *app_settings = nullptr;
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;
    bool can_pick_teleport = false;
    bool can_add_container_item = false;
    std::function<void(const Domain::Position &)> on_jump_to_pos;
    bool show_notifications = true;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  [[nodiscard]] Core::UserFeedback::IFeedbackSink *effectiveFeedback(
      Core::UserFeedback::IFeedbackSink *frame_feedback) const noexcept;
  [[nodiscard]] static BoundWarningContext
  buildBoundWarningContext(const ProcessContext &ctx,
                           Core::UserFeedback::IFeedbackSink *sink);

  void handleFrameAction(const UI::BrowseTileWindow::FrameAction &action,
                         const ProcessContext &ctx);
  void handleStackAction(const UI::Properties::TileStackAction &action,
                         const ProcessContext &ctx);
  void handleInspectorAction(
      const UI::BrowseTile::TileEntityInspector::InspectorAction &action,
      const ProcessContext &ctx);
  bool deleteTarget(const Services::Properties::PropertyTarget &target,
                    const ProcessContext &ctx);
  void submitItemCommit(const ProcessContext &ctx);
  void commitItemPlan(const PendingItemCommit &commit,
                      const BoundWarningContext &ctx);
  void submitCreatureCommit(const ProcessContext &ctx);
  void submitSpawnCommit(const ProcessContext &ctx);
  void deleteSpawnCreature(
      const Services::Properties::PropertyTarget &creature_target,
      const ProcessContext &ctx);
  void handleWarningOutcome(const ValidationWarningQueue::Outcome &outcome);
  [[nodiscard]] static UI::BrowseTile::TileEntityInspector::Context
  buildInspectorContext(const ProcessContext &ctx, const Domain::Position &pos,
                        const Domain::Tile *tile) noexcept;
  [[nodiscard]] static UI::BrowseTile::TileEntityInspector::Context
  buildInspectorContextFromBound(const BoundWarningContext &ctx,
                                 const Domain::Position &pos,
                                 const Domain::Tile *tile) noexcept;

  Core::UserFeedback::IFeedbackSink *injected_feedback_ = nullptr;
  SessionID last_active_session_id_ = 0;
  Core::ScopedOwner owner_{};
  ValidationWarningQueue warning_queue_{};
  std::optional<PendingItemCommit> pending_item_commit_;
  BoundWarningContext bound_warning_ctx_{};
};

} // namespace Presentation
} // namespace MapEditor
