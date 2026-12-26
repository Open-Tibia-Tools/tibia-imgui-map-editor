#pragma once

#include "Services/Properties/PropertyTypes.h"
#include "UI/Widgets/Properties/ContainerGridWidget.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include <cstdint>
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
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  const Services::AppSettings *app_settings = nullptr;
  OutfitPickerWidget *outfit_picker_widget = nullptr;
  TeleportPreviewState *teleport_preview_state = nullptr;
  const Core::TeleportPreviewProvider *teleport_preview_provider = nullptr;
  const Services::Properties::ValidationResult *validation = nullptr;
  bool show_header = true;
  // Inline ContainerGridWidget (ONLY true for dockable BrowseTileWindow).
  bool show_inline_container = false;
  bool compact_layout = false;
  bool use_large_container_icons = true;
  bool teleport_picking_active = false;
  bool container_has_clipboard = false;
  ItemInitialFocus initial_focus = ItemInitialFocus::None;
  std::string_view header_subtitle;
  const char *id_scope = "ItemPropertySections";
};

struct ItemSectionResult {
  bool changed = false;
  bool committed = false;
  bool go_to_teleport = false;
  bool pick_teleport_on_map = false;
  ContainerGridAction container_action{};
  bool multiline_text_active = false;
};

// Shared additive capability-driven item property section renderer used by both
// EntityPropertiesWindow (modal) and BrowseTileWindow (dockable inspector).
[[nodiscard]] ItemSectionResult renderItemPropertySections(
    const Domain::Item &item, Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx);

} // namespace UI::Properties
} // namespace MapEditor
