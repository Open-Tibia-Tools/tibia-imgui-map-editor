#pragma once

#include "Domain/Position.h"
#include "UI/Map/MapContextAction.h"
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <optional>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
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
  Close,
};

struct BrowseFieldAction {
  BrowseFieldActionKind kind = BrowseFieldActionKind::None;
  uint64_t item_instance_id = 0;
  size_t stack_index = 0; // Index inside tile->getItems() when !is_ground
  bool is_ground = false;
  uint16_t server_id = 0;
  size_t target_stack_index = 0; // Destination index for MoveItemToIndex
  MapContextAction context_action{};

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
    const Domain::ChunkedMap *map = nullptr;
    const Domain::Tile *tile = nullptr;
    Domain::Position tile_pos{};
    Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    bool selected_can_select_raw = false;
    bool selected_can_switch_door = false;
    bool selected_can_rotate = false;
  };

  void open(uint64_t initial_selected_instance_id = 0) noexcept {
    is_open_ = true;
    just_opened_ = true;
    selected_instance_id_ = initial_selected_instance_id;
    pressed_instance_id_ = 0u;
    press_start_time_ = 0.0;
    pressed_submenu_header_id_ = 0;
    had_popup_open_last_frame_ = false;
  }

  void close() noexcept {
    is_open_ = false;
    just_opened_ = false;
    selected_instance_id_ = 0u;
    pressed_instance_id_ = 0u;
    press_start_time_ = 0.0;
    pressed_submenu_header_id_ = 0;
    had_popup_open_last_frame_ = false;
    rows_.clear();
  }

  void setSelectedInstanceId(uint64_t instance_id) noexcept {
    selected_instance_id_ = instance_id;
  }

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] uint64_t getSelectedInstanceId() const noexcept {
    return selected_instance_id_;
  }
  [[nodiscard]] bool isSelectedRowBorder() const noexcept;
  [[nodiscard]] bool canMoveSelectedUp() const noexcept;
  [[nodiscard]] bool canMoveSelectedDown() const noexcept;

  [[nodiscard]] BrowseFieldAction render(const RenderContext &ctx);

private:
  struct RowEntry {
    const Domain::Item *item = nullptr;
    uint64_t instance_id = 0;
    size_t stack_index = 0;
    bool is_ground = false;
    bool is_border = false;
  };

  struct DropIndicator {
    float y = 0.0f;
    float min_x = 0.0f;
    float max_x = 0.0f;
  };

  void rebuildRows(const RenderContext &ctx);
  [[nodiscard]] const RowEntry *findSelectedRow() const noexcept;
  [[nodiscard]] const RowEntry *findRowByInstanceId(uint64_t id) const noexcept;
  [[nodiscard]] bool canReorderUp(const RowEntry &row) const noexcept;
  [[nodiscard]] bool canReorderDown(const RowEntry &row,
                                    size_t stacked_count) const noexcept;

  void renderToolbar(const RenderContext &ctx, const RowEntry *selected_row,
                     size_t stacked_count, BrowseFieldAction &action);
  void renderRow(const RowEntry &row, size_t stacked_count,
                 uint64_t active_drag_id, bool &any_row_pressed,
                 std::optional<DropIndicator> &drop_indicator,
                 const RenderContext &ctx, BrowseFieldAction &action);
  void renderFooter(BrowseFieldAction &action);

  bool is_open_ = false;
  bool just_opened_ = false;
  uint64_t selected_instance_id_ = 0u;
  uint64_t pressed_instance_id_ = 0u;
  double press_start_time_ = 0.0;
  size_t last_stacked_count_ = 0u;
  ImGuiID pressed_submenu_header_id_ = 0;
  bool had_popup_open_last_frame_ = false;
  std::vector<RowEntry> rows_;
};

} // namespace UI
} // namespace MapEditor
