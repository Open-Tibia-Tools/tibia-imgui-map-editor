#pragma once

#include "Core/Config.h"
#include "Core/INotificationSink.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Widgets/Outfit/OutfitPickerWidget.h"
#include "UI/Widgets/Properties/ContainerGridWidget.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
struct TeleportPreviewProvider;
} // namespace Core

namespace Domain {
class ChunkedMap;
class Item;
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
 * Cohesive right-column inspector collaborator for dockable BrowseTileWindow.
 * Owns entity edit buffers, capability cache, inline container clipboard,
 * validation state, and CommitOnDeactivate persistence via Services/Properties.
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
    const Services::AppSettings *app_settings = nullptr;
    Services::Properties::PropertyUniquenessIndex *uniqueness_index = nullptr;
    const Core::TeleportPreviewProvider *teleport_preview_provider = nullptr;
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;

    std::function<void(const Services::Properties::PropertyTarget &)>
        on_open_properties;
    std::function<void(const Domain::Position &, uint64_t,
                       std::optional<size_t>)>
        on_open_container_add;
    std::function<bool(const Domain::Position &, uint64_t, size_t)>
        on_remove_container_item;
    std::function<void(const Domain::Position &)> on_jump_to_pos;
    std::function<void(const Services::Properties::PropertyTarget &)>
        on_pick_teleport_on_map;
    std::function<void(Core::NotificationLevel, std::string_view)> on_notify;
  };

  void reset() noexcept;

  void sync(const Services::Properties::PropertyTarget &target,
            const Context &ctx, bool force_reload);

  void render(const Services::Properties::PropertyTarget &target,
              const Context &ctx);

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

private:
  void commitItemEdit(const Services::Properties::PropertyTarget &target,
                      const Context &ctx);
  void commitCreatureEdit(const Services::Properties::PropertyTarget &target,
                          const Context &ctx);
  void commitSpawnEdit(const Services::Properties::PropertyTarget &target,
                       const Context &ctx);
  void handleInlineContainerAction(const Domain::Item &container,
                                   const Properties::ContainerGridAction &act,
                                   const Context &ctx);
  void notifyUser(const Context &ctx, Core::NotificationLevel level,
                  std::string_view msg) const;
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
  OutfitPickerWidget outfit_picker_{};
  std::vector<std::unique_ptr<Domain::Item>> container_clipboard_;
};

} // namespace UI::BrowseTile
} // namespace MapEditor
