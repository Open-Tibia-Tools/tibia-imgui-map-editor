#pragma once

#include "BasePropertiesDialog.h"
#include "Services/Map/EntityPropertyService.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class SpriteManager;
} // namespace MapEditor::Services

namespace MapEditor::UI {

/**
 * Pure ImGui non-modal properties window for editing item properties.
 * Holds only snapshot values and callbacks; domain/history mutations live in
 * Services::Map::EntityPropertyService.
 */
class ItemPropertiesDialog : public BasePropertiesDialog {
public:
  struct ContainerSlotView {
    uint16_t server_id = 0;
    const Domain::ItemType *type = nullptr;
    std::optional<uint16_t> subtype;
  };

  using ApplyCallback = std::function<Services::Map::EntityPropertyUpdateResult(
      const Services::Map::ItemPropertyEdit &)>;
  using RemoveContainerItemCallback =
      std::function<Services::Map::EntityPropertyUpdateResult(size_t)>;
  using ReadContainerSlotsCallback =
      std::function<void(std::vector<ContainerSlotView> &)>;
  using LivenessCheck = std::function<bool()>;

  struct OpenArgs {
    uint16_t server_id = 0;
    uint16_t container_volume = 0;
    bool is_stackable = false;
    bool is_fluid = false;
    bool is_depot = false;
    bool is_door = false;
    bool is_teleport = false;
    bool is_writable = false;
    bool has_charges = false;
    bool supports_tier = false;
    Services::Map::ItemPropertyEdit initial_values{};
    ApplyCallback on_apply;
    RemoveContainerItemCallback on_remove_container_item;
    ReadContainerSlotsCallback read_container_slots;
    LivenessCheck is_target_alive;
    SaveCallback on_saved;
  };

  ItemPropertiesDialog();

  void setSpriteManager(Services::SpriteManager *sm) { sprite_manager_ = sm; }

  void open(OpenArgs args);

  void setEditValues(const Services::Map::ItemPropertyEdit &edit);
  [[nodiscard]] Services::Map::ItemPropertyEdit getEditValues() const;
  [[nodiscard]] bool removeContainerItemAt(size_t index);
  [[nodiscard]] bool isWritableField() const noexcept { return is_writable_; }
  [[nodiscard]] bool hasChargesField() const noexcept { return has_charges_; }
  [[nodiscard]] bool supportsTierField() const noexcept {
    return supports_tier_;
  }

  // BasePropertiesDialog implementation
  void renderContent() override;
  [[nodiscard]] bool onSave() override;
  void onClose() override;

  void render() {
    BasePropertiesDialog::render(
        "Item Properties",
        ImVec2(Config::UI::ITEM_PROPS_WINDOW_W,
               Config::UI::ITEM_PROPS_WINDOW_H));
  }

private:
  void renderPropertiesTab();
  void renderContentsTab();
  bool renderSlotButton(const ContainerSlotView *slot, float size,
                        bool selected);

  Services::SpriteManager *sprite_manager_ = nullptr;
  ApplyCallback on_apply_;
  RemoveContainerItemCallback on_remove_container_item_;
  ReadContainerSlotsCallback read_container_slots_;
  LivenessCheck is_target_alive_;

  // Item metadata snapshot
  uint16_t server_id_ = 0;
  uint16_t container_volume_ = 0;
  bool is_stackable_ = false;
  bool is_fluid_ = false;
  bool is_depot_ = false;
  bool is_door_ = false;
  bool is_teleport_ = false;
  bool is_writable_ = false;
  bool has_charges_ = false;
  bool supports_tier_ = false;

  // Editable values
  int action_id_ = 0;
  int unique_id_ = 0;
  int count_ = 1;
  int charges_ = 0;
  int tier_ = 0;
  int depot_id_ = 0;
  int fluid_type_ = 0;
  std::string text_;
  bool has_teleport_ = false;
  int tele_x_ = 0;
  int tele_y_ = 0;
  int tele_z_ = Config::Map::GROUND_LAYER;
  int door_id_ = 0;

  // Container tab state
  std::optional<size_t> selected_slot_;
  std::vector<ContainerSlotView> container_slots_;
};

} // namespace MapEditor::UI
