#pragma once

#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Map/MapContextAction.h"
#include <cstddef>
#include <cstdint>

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
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI::Properties {

inline constexpr const char *kTileStackDragPayloadType = "TME_TILE_STACK_ITEM";

enum class TileStackActionKind : uint8_t {
  None = 0,
  SelectItem,
  SelectCreature,
  SelectSpawn,
  OpenProperties,
  MoveUp,
  MoveDown,
  MoveItemToIndex,
  SelectRaw,
  SwitchDoor,
  Rotate,
  Delete,
  OpenCreatureProperties,
  OpenSpawnProperties,
  DeleteCreature,
  DeleteSpawn,
  MapContext,
};

struct TileStackAction {
  TileStackActionKind kind = TileStackActionKind::None;
  uint64_t item_instance_id = 0;
  size_t stack_index = 0; // Index inside tile->getItems() when !is_ground
  bool is_ground = false;
  uint16_t server_id = 0;
  size_t target_stack_index = 0; // Destination index for MoveItemToIndex
  MapContextAction context_action{};

  [[nodiscard]] bool hasAction() const noexcept {
    return kind != TileStackActionKind::None;
  }
};

struct TileStackRenderContext {
  const Domain::ChunkedMap *map = nullptr;
  const Domain::Tile *tile = nullptr;
  Domain::Position tile_pos{};
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Brushes::BrushRegistry *brushes = nullptr;
  const Brushes::BrushController *brush_controller = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  Services::Properties::PropertyTarget selected_target{};
};

struct TileStackViewOptions {
  bool show_toolbar = true;
  bool selectable_entities = false;
  bool always_show_entities_section = true;
  bool enable_drag_reorder = true;
  bool external_selection = false;
  bool show_list_border = true;
  const char *list_child_id = "##BrowseFieldList";
  const char *entities_child_id = "##BrowseFieldEntities";
};

} // namespace UI::Properties
} // namespace MapEditor
