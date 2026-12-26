#pragma once

#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor {

namespace Domain {
class Item;
class Tile;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI {

enum class BrowseFieldActionKind : uint8_t {
  None = 0,
  OpenProperties,
  MoveUp,
  MoveDown,
  SelectRaw,
  SwitchDoor,
  Rotate,
  Delete,
  Close,
};

struct BrowseFieldAction {
  BrowseFieldActionKind kind = BrowseFieldActionKind::None;
  uint64_t item_instance_id = 0;
  size_t stack_index = 0; // Index inside tile->getItems() when !is_ground
  bool is_ground = false;
  uint16_t server_id = 0;

  [[nodiscard]] bool hasAction() const noexcept {
    return kind != BrowseFieldActionKind::None;
  }
};

/**
 * Separate non-modal floating "Browse Field" popup mirroring RME Redux's
 * BrowseTileWindow popup (distinct from the dockable Tile Properties panel).
 * Pure UI view: emits typed BrowseFieldAction and never mutates ChunkedMap.
 */
class BrowseFieldDialog {
public:
  struct RenderContext {
    const Domain::Tile *tile = nullptr;
    Domain::Position tile_pos{};
    Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    bool selected_can_select_raw = false;
    bool selected_can_switch_door = false;
    bool selected_can_rotate = false;
  };

  void open(uint64_t initial_selected_instance_id = 0) noexcept {
    is_open_ = true;
    just_opened_ = true;
    selected_instance_id_ = initial_selected_instance_id;
  }

  void close() noexcept {
    is_open_ = false;
    just_opened_ = false;
    selected_instance_id_ = 0;
    rows_.clear();
  }

  void setSelectedInstanceId(uint64_t instance_id) noexcept {
    selected_instance_id_ = instance_id;
  }

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] uint64_t getSelectedInstanceId() const noexcept {
    return selected_instance_id_;
  }

  [[nodiscard]] BrowseFieldAction render(const RenderContext &ctx);

private:
  struct RowEntry {
    const Domain::Item *item = nullptr;
    uint64_t instance_id = 0;
    size_t stack_index = 0;
    bool is_ground = false;
  };

  void rebuildRows(const Domain::Tile *tile);
  [[nodiscard]] const RowEntry *findSelectedRow() const noexcept;
  void renderToolbar(const RenderContext &ctx, const RowEntry *selected_row,
                     size_t stacked_count, BrowseFieldAction &action);
  void renderRow(const RowEntry &row, size_t stacked_count,
                 const RenderContext &ctx, BrowseFieldAction &action);
  void renderFooter(BrowseFieldAction &action);

  bool is_open_ = false;
  bool just_opened_ = false;
  uint64_t selected_instance_id_ = 0;
  std::vector<RowEntry> rows_;
};

} // namespace UI
} // namespace MapEditor
