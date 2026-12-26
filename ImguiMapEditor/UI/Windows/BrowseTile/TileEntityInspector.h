#pragma once

#include "Core/Config.h"
#include "Core/INotificationSink.h"
#include "Core/TeleportPreviewTypes.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include <cstdint>
#include <functional>
#include <string_view>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
} // namespace Core

namespace Domain {
class ChunkedMap;
class Tile;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
namespace Properties {
class PropertyUniquenessIndex;
} // namespace Properties
} // namespace Services

namespace UI::BrowseTile {

/**
 * Cohesive inspector collaborator for dockable BrowseTileWindow (Hybrid A1+A3).
 * Owns entity edit buffers, capability cache, validation state, Teleport
 * preview tab/zoom state, Spawn batch timer, and CommitOnDeactivate persistence.
 */
class TileEntityInspector {
public:
  struct Context {
    Domain::ChunkedMap *map = nullptr;
    const Domain::Tile *tile = nullptr;
    Domain::Position tile_pos{};
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    const Services::AppSettings *app_settings = nullptr;
    Services::Properties::PropertyUniquenessIndex *uniqueness_index = nullptr;
    const Core::TeleportPreviewProvider *teleport_preview_provider = nullptr;
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;

    std::function<void(const Services::Properties::PropertyTarget &)>
        on_open_properties;
    std::function<void(const Domain::Position &)> on_jump_to_pos;
    std::function<bool(const UI::MapContextAction &)> on_context_action;
    std::function<void(Core::NotificationLevel, std::string_view)> on_notify;
  };

  void reset() noexcept;

  void sync(const Services::Properties::PropertyTarget &target,
            const Context &ctx, bool force_reload);

  // Returns true when an inline property edit committed to the map this frame.
  [[nodiscard]] bool render(const Services::Properties::PropertyTarget &target,
                            const Context &ctx);

  [[nodiscard]] const Services::Properties::ItemPropertyCapabilities &
  getItemCapabilities() const noexcept {
    return item_caps_;
  }
  [[nodiscard]] const Services::Properties::ItemPropertyEdit &
  getItemEdit() const noexcept {
    return item_edit_;
  }
  [[nodiscard]] const Services::Properties::CreaturePropertyEdit &
  getCreatureEdit() const noexcept {
    return creature_edit_;
  }
  [[nodiscard]] const Services::Properties::SpawnPropertyEdit &
  getSpawnEdit() const noexcept {
    return spawn_edit_;
  }
  [[nodiscard]] const Services::Properties::ValidationResult &
  getValidation() const noexcept {
    return validation_;
  }
  void setTeleportPreviewTab(Properties::TeleportPreviewTab tab) noexcept {
    teleport_preview_state_.selectTab(tab);
  }
  [[nodiscard]] Properties::TeleportPreviewTab
  getTeleportPreviewTab() const noexcept {
    return teleport_preview_state_.active_tab;
  }
  void setBatchSpawnTime(int32_t seconds) noexcept {
    batch_spawn_time_ = seconds;
  }
  [[nodiscard]] int32_t getBatchSpawnTime() const noexcept {
    return batch_spawn_time_;
  }

private:
  [[nodiscard]] bool commitItemEdit(
      const Services::Properties::PropertyTarget &target, const Context &ctx);
  [[nodiscard]] bool commitCreatureEdit(
      const Services::Properties::PropertyTarget &target, const Context &ctx);
  [[nodiscard]] bool commitSpawnEdit(
      const Services::Properties::PropertyTarget &target, const Context &ctx);
  [[nodiscard]] bool deleteSpawnCreature(
      const Services::Properties::PropertyTarget &creature_target,
      const Context &ctx);
  [[nodiscard]] static uint64_t currentMapEpoch(const Context &ctx) noexcept;
  [[nodiscard]] static uint32_t currentMapRevision(const Context &ctx) noexcept;

  Services::Properties::PropertyTarget last_synced_target_{};
  uint64_t last_map_epoch_ = 0;
  uint32_t last_map_rev_ = 0;

  Services::Properties::ItemPropertyCapabilities item_caps_{};
  Services::Properties::ItemPropertyEdit item_edit_{};
  Services::Properties::CreaturePropertyEdit creature_edit_{};
  Services::Properties::SpawnPropertyEdit spawn_edit_{};
  Services::Properties::ValidationResult validation_{};
  int32_t batch_spawn_time_ = Config::Spawn::DEFAULT_SPAWN_TIME;
  Properties::TeleportPreviewState teleport_preview_state_{};
};

} // namespace UI::BrowseTile
} // namespace MapEditor
