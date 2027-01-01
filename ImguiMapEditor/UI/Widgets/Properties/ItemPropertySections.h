#pragma once

#include "Services/Properties/PropertyTypes.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include <cstdint>
#include <optional>
#include <string_view>

namespace MapEditor {

namespace Core {
struct TeleportPreviewProvider;
} // namespace Core

namespace Domain {
class ChunkedMap;
class Item;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI {
class OutfitPickerWidget;
} // namespace UI

namespace UI::Properties {

struct TeleportPreviewState;

enum class ItemInitialFocus : uint8_t {
  None = 0,
  ActionId,
  UniqueId,
  CountOrCharges,
  Text,
  DoorId,
  TeleportX,
};

struct ItemSectionContext {
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  const Services::AppSettings *app_settings = nullptr;
  OutfitPickerWidget *outfit_picker_widget = nullptr;
  TeleportPreviewState *teleport_preview_state = nullptr;
  const Core::TeleportPreviewProvider *teleport_preview_provider = nullptr;
  const Services::Properties::ValidationResult *validation = nullptr;
  bool show_header = true;
  bool compact_layout = false;
  bool teleport_picking_active = false;
  bool can_pick_teleport = true;
  bool can_add_container_item = true;
  ItemInitialFocus initial_focus = ItemInitialFocus::None;
  std::string_view header_subtitle;
  const char *id_scope = "ItemPropertySections";
};

struct ItemSectionResult {
  bool changed = false;
  bool committed = false;
  bool go_to_teleport = false;
  bool pick_teleport_on_map = false;
  bool add_container_item_requested = false;
  bool multiline_text_active = false;
  std::optional<uint64_t> open_properties_instance_id;
};

// Builds default PodiumData honoring format-resolved direction (South = 2 on
// Canary, North = 0 on TFS) and show_platform = true.
[[nodiscard]] Domain::PodiumData defaultPodiumForCapabilities(
    const Services::Properties::ItemPropertyCapabilities &caps) noexcept;

// Shared additive capability-driven item property section renderer used by both
// EntityPropertiesWindow (full modal) and BrowseTileWindow (compact A1+A3).
[[nodiscard]] ItemSectionResult renderItemPropertySections(
    const Domain::Item &item, Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx);

} // namespace UI::Properties
} // namespace MapEditor
