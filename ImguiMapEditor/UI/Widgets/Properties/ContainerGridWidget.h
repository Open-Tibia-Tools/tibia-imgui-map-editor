#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace MapEditor {

namespace Domain {
class Item;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI::Properties {

inline constexpr const char *kContainerSlotDragPayloadStack =
    "TME_CONTAINER_SLOT_STACK";
inline constexpr const char *kContainerSlotDragPayloadInline =
    "TME_CONTAINER_SLOT_INLINE";

// FE-5: Drag-and-drop payload supporting intra-container slot reorder and
// cross-container transfer across stacked open container panels.
struct ContainerDragPayload {
  uint32_t open_panel_index = 0;
  uint32_t slot_index = 0;
};

enum class ContainerGridActionKind : uint8_t {
  None = 0,
  FocusContainer,        // Clicked container header -> focus container in left column
  CloseContainerPanel,   // Clicked X on nested container header (panel_index > 0)
  CopyContents,          // Clicked Copy Contents icon button
  PasteContents,         // Clicked Paste Contents icon button
  SelectSlot,            // Single left-click occupied non-container (modal)
  EditSlot,              // Single left-click occupied non-container (dockable) or RMB "Edit Item"
  OpenContainerSlot,     // Single left-click occupied container or RMB "Open Container"
  AddAtSlot,             // Single left-click empty slot or RMB "Add Item"
  RemoveSlot,            // RMB "Remove Item"
  MoveSlot,              // Drag-and-drop reorder or cross-container transfer
  DropIntoContainerSlot, // Drag-and-drop directly onto an occupied container slot
};

struct ContainerGridAction {
  ContainerGridActionKind kind = ContainerGridActionKind::None;
  uint32_t panel_index = 0;     // Destination / owning panel index
  uint32_t slot_index = 0;      // Destination / clicked slot index
  uint32_t src_panel_index = 0; // Source panel index (MoveSlot / DropIntoContainerSlot)
  uint32_t src_slot_index = 0;  // Source slot index (MoveSlot / DropIntoContainerSlot)

  [[nodiscard]] bool hasAction() const noexcept {
    return kind != ContainerGridActionKind::None;
  }
};

struct ContainerGridContext {
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
};

struct ContainerGridOptions {
  uint32_t panel_index = 0;
  // 0-based slot index inside parent container; displayed as 1-based "[Slot N]".
  std::optional<size_t> parent_slot_index;
  bool show_header = true;
  bool is_container_active = false;
  std::optional<size_t> active_slot_index;
  bool use_large_icons = true; // true: 32px / 6 cols; false: 16px / 12 cols
  bool dockable_mode = false;  // true: LMB non-container -> EditSlot; false -> SelectSlot
  bool has_clipboard_contents = false;
  bool allow_copy_paste = true;
  bool allow_drag_drop = true;
  bool allow_add_remove = true;
  uint16_t capacity_override = 0; // 0 = auto via ContainerEditSession
  const char *id_scope = "ContainerGrid";
};

// FE-5: Renders one Tibia-style container panel (compact clickable header with
// icon, name, [Slot N] tag, used/cap, Copy/Paste/Close square buttons + themed
// slot grid with badges, context menus, and drag-and-drop).
[[nodiscard]] ContainerGridAction
renderContainerGrid(const Domain::Item &container,
                    const ContainerGridContext &ctx,
                    const ContainerGridOptions &opts = {});

} // namespace UI::Properties
} // namespace MapEditor
