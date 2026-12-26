#pragma once

#include "Domain/Position.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Widgets/Properties/TileStackView.h"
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
 * Thin floating window shell wrapping the shared Properties::TileStackView.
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
  };

  void open(uint64_t initial_selected_instance_id = 0) noexcept {
    is_open_ = true;
    just_opened_ = true;
    had_popup_open_last_frame_ = false;
    stack_view_.reset(initial_selected_instance_id);
  }

  void close() noexcept {
    is_open_ = false;
    just_opened_ = false;
    had_popup_open_last_frame_ = false;
    stack_view_.reset(0u);
  }

  void setSelectedInstanceId(uint64_t instance_id) noexcept {
    stack_view_.setSelectedInstanceId(instance_id);
  }

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] uint64_t getSelectedInstanceId() const noexcept {
    return stack_view_.getSelectedInstanceId();
  }
  [[nodiscard]] bool isSelectedRowBorder() const noexcept {
    return stack_view_.isSelectedRowBorder();
  }
  [[nodiscard]] bool canMoveSelectedUp() const noexcept {
    return stack_view_.canMoveSelectedUp();
  }
  [[nodiscard]] bool canMoveSelectedDown() const noexcept {
    return stack_view_.canMoveSelectedDown();
  }

  [[nodiscard]] BrowseFieldAction render(const RenderContext &ctx);

private:
  void renderFooter(BrowseFieldAction &action);

  bool is_open_ = false;
  bool just_opened_ = false;
  bool had_popup_open_last_frame_ = false;
  Properties::TileStackView stack_view_;
};

} // namespace UI
} // namespace MapEditor
