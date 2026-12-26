#pragma once

#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class Tile;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI::BrowseTile {

enum class ItemListActionKind : uint8_t {
  None = 0,
  SelectItem,
  OpenProperties,
  MoveUp,
  MoveDown,
  SwapItems,
  RotateItem,
  SwitchDoor,
  SelectRaw,
  DeleteSelected,
  DeleteItem,
};

struct ItemListAction {
  ItemListActionKind kind = ItemListActionKind::None;
  uint64_t instance_id = 0;
  size_t stack_index = 0;
  size_t target_stack_index = 0;
  bool is_ground = false;
  uint16_t server_id = 0;

  [[nodiscard]] bool hasAction() const noexcept {
    return kind != ItemListActionKind::None;
  }
};

struct ToolbarFlags {
  bool can_open_properties = false;
  bool can_move_up = false;
  bool can_move_down = false;
  bool can_rotate = false;
  bool can_switch_door = false;
  bool door_is_open = false;
  bool can_select_raw = false;
  bool can_delete = false;
  bool spawn_selected = false;
  bool creature_selected = false;
};

struct ItemsListContext {
  const Domain::ChunkedMap *map = nullptr;
  const Domain::Tile *tile = nullptr;
  Domain::Position tile_pos{};
  uint64_t selected_item_instance_id = 0;
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  const Brushes::BrushRegistry *brushes = nullptr;
  bool has_session = false;
  bool can_open_properties = false;
  bool can_select_raw = false;
};

class ItemsListRenderer {
public:
  ItemsListRenderer() = default;

  [[nodiscard]] ItemListActionKind renderToolbar(const ToolbarFlags &flags) const;

  [[nodiscard]] ItemListAction renderList(const ItemsListContext &ctx);

  // Must be called in the parent BrowseTileWindow context (after EndChild) to
  // detect dragging an item outside the panel bounds.
  [[nodiscard]] ItemListAction
  checkDragOutDeletion(const Domain::Tile *current_tile) const;

private:
  struct RowEntry {
    const Domain::Item *item = nullptr;
    uint64_t instance_id = 0;
    size_t stack_index = 0;
    bool is_ground = false;
  };

  void rebuildRows(const Domain::Tile *tile);
  void renderItemRow(const RowEntry &row, size_t stacked_count,
                     const ItemsListContext &ctx, ItemListAction &out_action);

  std::vector<RowEntry> rows_;
};

} // namespace UI::BrowseTile
} // namespace MapEditor
