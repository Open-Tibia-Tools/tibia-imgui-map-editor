#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include "Services/Map/EntityPropertyService.h"
#include <cstdint>
#include <optional>
#include <string>
#include <variant>

namespace MapEditor {
namespace Domain {
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
struct Spawn;
struct Creature;
class ChunkedMap;
namespace History {
class HistoryManager;
} // namespace History
} // namespace Domain
namespace Services {
class SpriteManager;
} // namespace Services
} // namespace MapEditor

namespace MapEditor::UI::Properties {

/**
 * Panel types for the live property renderer.
 */
enum class PanelType {
  None,
  Container,
  Writeable,
  Splash,
  Depot,
  Door,
  Teleport,
  Podium,
  NormalItem,
  Spawn,
  Creature
};

/**
 * Single renderer class that dynamically displays live properties for the
 * selected item, spawn, or creature. Holds read-only pointers to entities and
 * routes every mutation through Services::Map::EntityPropertyService so live
 * edits share validation, clamping, feature gating, ABA checks, and
 * HistoryManager transactions with the modal property dialogs.
 */
class PropertyPanelRenderer {
public:
  struct Context {
    const Domain::Item *item = nullptr;
    const Domain::Spawn *spawn = nullptr;
    const Domain::Creature *creature = nullptr;
    Domain::Position tile_pos{};
    std::optional<uint32_t> otbm_version;
    Services::SpriteManager *sprite_manager = nullptr;
    uint16_t map_width = 65535;
    uint16_t map_height = 65535;
    Domain::ChunkedMap *map = nullptr;
    Domain::History::HistoryManager *history = nullptr;
  };

  void setContext(const Context &ctx);

  /**
   * Render the active property panel, auto-applying modified fields through
   * EntityPropertyService and rendering visual confirmation feedback.
   */
  void render();

  [[nodiscard]] bool hasChanges() const noexcept { return dirty_; }

  /**
   * Returns true once after EntityPropertyService commits an edit, allowing
   * callers (e.g. BrowseTileWindow) to notify renderers of tile mutations.
   */
  [[nodiscard]] bool consumeApplied() noexcept {
    const bool applied = just_applied_;
    just_applied_ = false;
    return applied;
  }

  [[nodiscard]] PanelType getCurrentPanelType() const noexcept {
    return panel_type_;
  }
  [[nodiscard]] const char *getPanelName() const noexcept;
  [[nodiscard]] const Services::Map::ItemPropertyCapabilities &
  getItemCapabilities() const noexcept {
    return caps_;
  }

  // Typed DTO snapshot accessors and commit entry point
  [[nodiscard]] Services::Map::ItemPropertyEdit getItemEditValues() const;
  void setItemEditValues(const Services::Map::ItemPropertyEdit &edit);
  [[nodiscard]] Services::Map::SpawnPropertyEdit getSpawnEditValues() const;
  void setSpawnEditValues(const Services::Map::SpawnPropertyEdit &edit);
  [[nodiscard]] Services::Map::CreaturePropertyEdit
  getCreatureEditValues() const;
  void setCreatureEditValues(const Services::Map::CreaturePropertyEdit &edit);
  [[nodiscard]] bool applyPendingChanges();

private:
  using ActiveTarget =
      std::variant<std::monostate, const Domain::Item *,
                   const Domain::Creature *, const Domain::Spawn *>;

  [[nodiscard]] static ActiveTarget
  resolveActiveTarget(const Context &ctx) noexcept;
  [[nodiscard]] const Domain::Item *activeItem() const noexcept;
  [[nodiscard]] const Domain::Spawn *activeSpawn() const noexcept;
  void clearActiveTarget() noexcept;

  [[nodiscard]] PanelType detectPanelType() const noexcept;
  void loadValuesFromContext();

  // Section renderers
  void renderItemSection(const Domain::Item &item);
  void renderContainerGrid(const Domain::Item &item);
  void renderDepotFields();
  void renderSpawnSection(const Domain::Spawn &spawn);
  void renderCreatureSection(const Domain::Creature &creature);
  void renderCommonItemFields(const Domain::Item &item);
  void renderApplyIndicator();

  // Context (single discriminated active target; non-owning, read-only handle)
  ActiveTarget target_{};
  const Domain::ItemType *item_type_ = nullptr;
  Services::SpriteManager *sprite_manager_ = nullptr;
  Domain::ChunkedMap *map_ = nullptr;
  Domain::History::HistoryManager *history_ = nullptr;
  Domain::Position tile_pos_{};
  uint64_t target_instance_id_ = 0;
  uint32_t otbm_version_ = 0;
  uint32_t last_map_revision_ = 0;
  uint16_t map_width_ = 65535;
  uint16_t map_height_ = 65535;
  PanelType panel_type_ = PanelType::None;
  Services::Map::ItemPropertyCapabilities caps_{};

  // Value-initialized editable state
  struct EditState {
    int action_id = 0;
    int unique_id = 0;
    int count = 1;
    int tier = 0;
    int charges = 0;
    int door_id = 0;
    int depot_id = 0;
    int fluid_type = 0;
    bool has_teleport = false;
    int tele_x = 0;
    int tele_y = 0;
    int tele_z = Config::Map::GROUND_LAYER;
    int direction = 2;
    int spawn_radius = Config::Spawn::MIN_RADIUS;
    int spawn_npc_radius = 0;
    int spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
    std::string text;
    Services::Map::PodiumPropertyEdit podium{};
  } edit_{};

  bool dirty_ = false;
  bool podium_dirty_ = false;
  bool just_applied_ = false;
  int apply_flash_frames_ = 0;
};

} // namespace MapEditor::UI::Properties
