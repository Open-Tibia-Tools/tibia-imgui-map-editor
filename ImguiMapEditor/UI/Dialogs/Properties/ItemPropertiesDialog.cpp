#include "ItemPropertiesDialog.h"

#include "Core/Config.h"
#include "Domain/Position.h"
#include "Rendering/Core/Texture.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Properties/PropertyWidgets.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <limits>
#include <misc/cpp/imgui_stdlib.h>
#include <optional>
#include <string>
#include <utility>

namespace MapEditor::UI {

namespace {

constexpr int kMaxUint16Attr = std::numeric_limits<uint16_t>::max();
constexpr int kMaxUint8Attr = std::numeric_limits<uint8_t>::max();
constexpr int kMinStackCount = 1;
constexpr int kMaxStackCount = 100;

} // namespace

ItemPropertiesDialog::ItemPropertiesDialog() = default;

void ItemPropertiesDialog::open(OpenArgs args) {
  server_id_ = args.server_id;
  container_volume_ = args.container_volume;
  is_stackable_ = args.is_stackable;
  is_fluid_ = args.is_fluid;
  is_depot_ = args.is_depot;
  is_door_ = args.is_door;
  is_teleport_ = args.is_teleport;
  is_writable_ = args.is_writable;
  has_charges_ = args.has_charges;
  supports_tier_ = args.supports_tier;
  on_apply_ = std::move(args.on_apply);
  on_remove_container_item_ = std::move(args.on_remove_container_item);
  read_container_slots_ = std::move(args.read_container_slots);
  is_target_alive_ = std::move(args.is_target_alive);
  save_callback_ = std::move(args.on_saved);
  selected_slot_.reset();
  container_slots_.clear();
  setEditValues(args.initial_values);
  is_open_ = true;
}

void ItemPropertiesDialog::setEditValues(
    const Services::Map::ItemPropertyEdit &edit) {
  action_id_ = std::clamp(static_cast<int>(edit.action_id), 0, kMaxUint16Attr);
  unique_id_ = std::clamp(static_cast<int>(edit.unique_id), 0, kMaxUint16Attr);
  count_ =
      std::clamp(static_cast<int>(edit.count), kMinStackCount, kMaxStackCount);
  charges_ = std::clamp(static_cast<int>(edit.charges), 0, kMaxUint16Attr);
  tier_ = std::clamp(static_cast<int>(edit.tier), 0, kMaxUint8Attr);
  depot_id_ = std::clamp(static_cast<int>(edit.depot_id), 0, kMaxUint16Attr);
  fluid_type_ = static_cast<int>(edit.fluid_type);
  text_ = edit.text;
  has_teleport_ = edit.teleport_dest.has_value();
  if (edit.teleport_dest.has_value()) {
    tele_x_ = std::max(0, edit.teleport_dest->x);
    tele_y_ = std::max(0, edit.teleport_dest->y);
    tele_z_ = std::clamp(static_cast<int>(edit.teleport_dest->z),
                         static_cast<int>(Config::Map::MIN_FLOOR),
                         static_cast<int>(Config::Map::MAX_FLOOR));
  } else {
    tele_x_ = 0;
    tele_y_ = 0;
    tele_z_ = static_cast<int>(Config::Map::GROUND_LAYER);
  }
  door_id_ = std::clamp(static_cast<int>(edit.door_id), 0, kMaxUint8Attr);
}

Services::Map::ItemPropertyEdit ItemPropertiesDialog::getEditValues() const {
  std::optional<Domain::Position> teleport_dest;
  if (has_teleport_) {
    teleport_dest = Domain::Position{
        std::max(0, tele_x_),
        std::max(0, tele_y_),
        static_cast<int16_t>(
            std::clamp(tele_z_, static_cast<int>(Config::Map::MIN_FLOOR),
                       static_cast<int>(Config::Map::MAX_FLOOR))),
    };
  }
  return Services::Map::ItemPropertyEdit{
      .action_id =
          static_cast<uint16_t>(std::clamp(action_id_, 0, kMaxUint16Attr)),
      .unique_id =
          static_cast<uint16_t>(std::clamp(unique_id_, 0, kMaxUint16Attr)),
      .count = static_cast<uint16_t>(
          std::clamp(count_, kMinStackCount, kMaxStackCount)),
      .charges = static_cast<uint16_t>(std::clamp(charges_, 0, kMaxUint16Attr)),
      .tier = static_cast<uint8_t>(std::clamp(tier_, 0, kMaxUint8Attr)),
      .depot_id =
          static_cast<uint32_t>(std::clamp(depot_id_, 0, kMaxUint16Attr)),
      .fluid_type =
          static_cast<uint16_t>(std::clamp(fluid_type_, 0, kMaxUint16Attr)),
      .text = text_,
      .teleport_dest = teleport_dest,
      .door_id = static_cast<uint32_t>(std::clamp(door_id_, 0, kMaxUint8Attr)),
  };
}

bool ItemPropertiesDialog::removeContainerItemAt(size_t index) {
  if (!is_open_ || (is_target_alive_ && !is_target_alive_())) {
    is_open_ = false;
    return false;
  }
  if (!on_remove_container_item_) {
    return false;
  }
  const auto result = on_remove_container_item_(index);
  if (result.target_missing) {
    is_open_ = false;
    return false;
  }
  if (result.applied && selected_slot_.has_value()) {
    if (*selected_slot_ == index) {
      selected_slot_.reset();
    } else if (*selected_slot_ > index) {
      --(*selected_slot_);
    }
  }
  return result.applied;
}

void ItemPropertiesDialog::renderPropertiesTab() {
  ImGui::InputInt("Action ID", &action_id_);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Script identifier (AID) - Used for scripts and events");
  }
  action_id_ = std::clamp(action_id_, 0, kMaxUint16Attr);

  ImGui::InputInt("Unique ID", &unique_id_);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(
        "Global identifier (UID) - Must be unique across the entire map");
  }
  unique_id_ = std::clamp(unique_id_, 0, kMaxUint16Attr);

  if (is_stackable_ && !is_fluid_) {
    ImGui::InputInt("Count", &count_);
    count_ = std::clamp(count_, kMinStackCount, kMaxStackCount);
  }
  if (is_fluid_) {
    Properties::PropertyWidgets::inputFluidType(fluid_type_);
  }

  if (has_charges_) {
    ImGui::InputInt("Charges", &charges_);
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Item charges (0-65535)");
    }
    charges_ = std::clamp(charges_, 0, kMaxUint16Attr);
  }

  if (supports_tier_) {
    ImGui::InputInt("Tier", &tier_);
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Item tier (0-255, OTBM v4)");
    }
    tier_ = std::clamp(tier_, 0, kMaxUint8Attr);
  }

  if (is_depot_) {
    ImGui::InputInt("Depot ID", &depot_id_);
    depot_id_ = std::clamp(depot_id_, 0, kMaxUint16Attr);
  }

  if (is_writable_) {
    ImGui::InputTextMultiline("Text", &text_);
  }

  if (is_teleport_) {
    ImGui::Checkbox("Teleport Destination", &has_teleport_);
    if (has_teleport_) {
      ImGui::PushItemWidth(80);
      ImGui::InputInt("##tele_x", &tele_x_);
      ImGui::SameLine();
      ImGui::InputInt("##tele_y", &tele_y_);
      ImGui::SameLine();
      ImGui::InputInt("##tele_z", &tele_z_);
      ImGui::PopItemWidth();
      tele_x_ = std::max(0, tele_x_);
      tele_y_ = std::max(0, tele_y_);
      tele_z_ = std::clamp(tele_z_, static_cast<int>(Config::Map::MIN_FLOOR),
                           static_cast<int>(Config::Map::MAX_FLOOR));
    }
  }

  if (is_door_) {
    ImGui::InputInt("Door ID", &door_id_);
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Links key items to this door (0-255)");
    }
    door_id_ = std::clamp(door_id_, 0, kMaxUint8Attr);
  }
}

void ItemPropertiesDialog::renderContent() {
  if (is_target_alive_ && !is_target_alive_()) {
    is_open_ = false;
    return;
  }

  ImGui::Text("Item ID: %u", static_cast<unsigned>(server_id_));
  ImGui::Separator();

  if (ImGui::BeginTabBar("##ItemPropsTabs")) {
    if (ImGui::BeginTabItem("Properties")) {
      renderPropertiesTab();
      ImGui::EndTabItem();
    }

    if (container_volume_ > 0 && ImGui::BeginTabItem("Contents")) {
      renderContentsTab();
      ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
  }
}

bool ItemPropertiesDialog::onSave() {
  if (!is_open_ || (is_target_alive_ && !is_target_alive_())) {
    is_open_ = false;
    return false;
  }
  if (!on_apply_) {
    return false;
  }

  const auto result = on_apply_(getEditValues());
  if (result.target_missing) {
    is_open_ = false;
    return false;
  }
  return result.applied;
}

void ItemPropertiesDialog::onClose() {
  BasePropertiesDialog::onClose();
  on_apply_ = nullptr;
  on_remove_container_item_ = nullptr;
  read_container_slots_ = nullptr;
  is_target_alive_ = nullptr;
  container_slots_.clear();
}

void ItemPropertiesDialog::renderContentsTab() {
  constexpr float kSlotSize = 36.0f;
  constexpr float kPadding = 2.0f;

  if (container_volume_ == 0) {
    return;
  }

  container_slots_.clear();
  if (read_container_slots_) {
    read_container_slots_(container_slots_);
  }

  const int cols = std::max(
      1, static_cast<int>(std::ceil(std::sqrt(static_cast<float>(container_volume_)))));

  ImGui::Text("Container: %u / %u slots",
              static_cast<unsigned>(container_slots_.size()),
              static_cast<unsigned>(container_volume_));
  ImGui::Separator();

  std::optional<size_t> remove_index;
  for (size_t i = 0; i < container_volume_; ++i) {
    if (i % static_cast<size_t>(cols) != 0) {
      ImGui::SameLine(0, kPadding);
    }

    const ContainerSlotView *slot =
        (i < container_slots_.size()) ? &container_slots_[i] : nullptr;
    const bool selected = selected_slot_.has_value() && *selected_slot_ == i;

    ImGui::PushID(static_cast<int>(i));
    if (renderSlotButton(slot, kSlotSize, selected)) {
      if (selected) {
        selected_slot_.reset();
      } else {
        selected_slot_ = i;
      }
    }

    if (slot && ImGui::BeginPopupContextItem()) {
      ImGui::Text("Item #%u", static_cast<unsigned>(slot->server_id));
      ImGui::Separator();
      if (ImGui::MenuItem(ICON_FA_TRASH " Remove")) {
        remove_index = i;
      }
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }

  if (remove_index) {
    (void)removeContainerItemAt(*remove_index);
  }
}

bool ItemPropertiesDialog::renderSlotButton(const ContainerSlotView *slot,
                                            float size, bool selected) {
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImDrawList *dl = ImGui::GetWindowDrawList();

  const ImU32 bg_color =
      selected ? IM_COL32(80, 80, 120, 255) : IM_COL32(40, 40, 40, 255);
  const ImU32 border_color =
      selected ? IM_COL32(120, 120, 180, 255) : IM_COL32(80, 80, 80, 255);

  dl->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), bg_color);
  dl->AddRect(pos, ImVec2(pos.x + size, pos.y + size), border_color);

  if (slot) {
    bool drew_sprite = false;
    if (sprite_manager_ && slot->type) {
      if (auto *tex = Utils::GetItemPreview(*sprite_manager_, slot->type,
                                            slot->subtype, 0)) {
        const auto fit = Utils::FitSpriteInSlot(
            ImVec2(pos.x + 2.0f, pos.y + 2.0f),
            ImVec2(pos.x + size - 2.0f, pos.y + size - 2.0f),
            static_cast<float>(tex->getWidth()),
            static_cast<float>(tex->getHeight()));
        dl->AddImage(
            static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
            ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y));
        drew_sprite = true;
      }
    }
    if (!drew_sprite) {
      constexpr float kInnerMargin = 4.0f;
      dl->AddRectFilled(
          ImVec2(pos.x + kInnerMargin, pos.y + kInnerMargin),
          ImVec2(pos.x + size - kInnerMargin, pos.y + size - kInnerMargin),
          IM_COL32(100, 150, 200, 255));
    }
  }

  return ImGui::InvisibleButton("##slot", ImVec2(size, size));
}

} // namespace MapEditor::UI
