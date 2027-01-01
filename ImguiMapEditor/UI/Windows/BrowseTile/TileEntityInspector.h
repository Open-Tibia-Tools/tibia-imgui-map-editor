#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Map/MapContextAction.h"
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
class Tile;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI::BrowseTile {

/**
 * Pure UI view & edit-buffer collaborator for dockable BrowseTileWindow.
 * Owns entity edit buffers, last-loaded snapshots (for unrelated-tile epoch
 * resilience), capability cache, validation display state, and Spawn batch
 * timer. Emits typed InspectorAction values and never mutates the map.
 */
class TileEntityInspector {
public:
  struct Context {
    const Domain::ChunkedMap *map = nullptr;
    const Domain::Tile *tile = nullptr;
    Domain::Position tile_pos{};
    const Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    const Services::AppSettings *app_settings = nullptr;
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;
    uint64_t map_mutation_epoch = 0;
    bool can_pick_teleport = false;
    bool can_add_container_item = false;
  };

  struct InspectorAction {
    bool commit_item = false;
    bool commit_creature = false;
    bool commit_spawn = false;
    std::optional<Services::Properties::PropertyTarget> delete_spawn_creature;
    std::optional<Services::Properties::PropertyTarget> open_properties;
    std::optional<Domain::Position> jump_to_pos;
    std::optional<Services::Properties::PropertyTarget> pick_teleport_on_map;
    std::optional<std::pair<Domain::Position, uint64_t>> open_container_add;
    UI::MapContextAction context_action{};

    [[nodiscard]] bool hasAction() const noexcept {
      return commit_item || commit_creature || commit_spawn ||
             delete_spawn_creature.has_value() || open_properties.has_value() ||
             jump_to_pos.has_value() || pick_teleport_on_map.has_value() ||
             open_container_add.has_value() ||
             !std::holds_alternative<std::monostate>(context_action);
    }
  };

  void reset() noexcept;

  void sync(const Services::Properties::PropertyTarget &target,
            const Context &ctx, bool force_reload);

  // Refreshes buffers & snapshots after BrowseTileController commits an edit.
  void markSyncedAfterCommit(const Services::Properties::PropertyTarget &target,
                             const Context &ctx);

  [[nodiscard]] bool hasUncommittedEdit(
      const Services::Properties::PropertyTarget &target) const noexcept;

  [[nodiscard]] InspectorAction
  render(const Services::Properties::PropertyTarget &target,
         const Context &ctx);

  void setValidation(Services::Properties::ValidationResult validation) {
    validation_ = std::move(validation);
  }
  void clearValidation() noexcept { validation_.issues.clear(); }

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
  void setBatchSpawnTime(int32_t seconds) noexcept {
    batch_spawn_time_ = seconds;
  }
  [[nodiscard]] int32_t getBatchSpawnTime() const noexcept {
    return batch_spawn_time_;
  }

private:
  Services::Properties::PropertyTarget last_synced_target_{};
  uint64_t last_map_epoch_ = 0;
  uint32_t last_map_rev_ = 0;

  Services::Properties::ItemPropertyCapabilities item_caps_{};
  Services::Properties::ItemPropertyEdit item_edit_{};
  Services::Properties::ItemPropertyEdit last_loaded_item_edit_{};
  Services::Properties::CreaturePropertyEdit creature_edit_{};
  Services::Properties::CreaturePropertyEdit last_loaded_creature_edit_{};
  Services::Properties::SpawnPropertyEdit spawn_edit_{};
  Services::Properties::SpawnPropertyEdit last_loaded_spawn_edit_{};
  Services::Properties::ValidationResult validation_{};
  int32_t batch_spawn_time_ = Config::Spawn::DEFAULT_SPAWN_TIME;
};

} // namespace UI::BrowseTile
} // namespace MapEditor
