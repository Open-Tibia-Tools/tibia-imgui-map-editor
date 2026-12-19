#include "ItemPropertiesDialog.h"
#include "../../../Utils/StringCopy.h"
#include "Core/Config.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Presentation/NotificationHelper.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Properties/PropertyWidgets.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <imgui.h>
#include <optional>

namespace MapEditor::UI {

ItemPropertiesDialog::ItemPropertiesDialog() = default;

void ItemPropertiesDialog::open(Domain::Item *item, SaveCallback on_save) {
  if (!item) {
    return;
  }

  current_item_ = item;
  save_callback_ = on_save;
  is_open_ = true;
  selected_slot_ = -1;

  action_id_ = item->getActionId();
  unique_id_ = item->getUniqueId();
  count_ = item->getCount();
  charges_ = item->getCharges();
  tier_ = item->getTier();
  depot_id_ = static_cast<int>(item->getDepotId());
  fluid_type_ = item->getSubtype();

  ::MapEditor::Utils::copyTruncate(text_buffer_, item->getText());

  if (const Domain::Position *dest = item->getTeleportDestination()) {
    tele_x_ = dest->x;
    tele_y_ = dest->y;
    tele_z_ = dest->z;
  } else {
    tele_x_ = tele_y_ = tele_z_ = 0;
  }

  door_id_ = static_cast<int>(item->getDoorId());
}

void ItemPropertiesDialog::renderContent() {
  if (!current_item_) {
    return;
  }

  const Domain::ItemType *item_type = current_item_->getType();
  const bool is_container = item_type && item_type->volume > 0;
  const bool is_fluid =
      item_type && (item_type->isFluidContainer() || item_type->isSplash());
  const bool is_stackable = item_type && item_type->isStackable();
  const bool is_depot = item_type && item_type->isDepot();

  ImGui::Text("Item ID: %u", current_item_->getServerId());
  ImGui::Separator();

  if (ImGui::BeginTabBar("##ItemPropsTabs")) {
    if (ImGui::BeginTabItem("Properties")) {
      ImGui::InputInt("Action ID", &action_id_);
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Script identifier (AID) - Used for scripts and events");
      }
      action_id_ = std::clamp(action_id_, 0, 65535);

      ImGui::InputInt("Unique ID", &unique_id_);
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Global identifier (UID) - Must be unique across the entire map");
      }
      unique_id_ = std::clamp(unique_id_, 0, 65535);

      if (is_stackable) {
        ImGui::InputInt("Count", &count_);
        count_ = std::clamp(count_, 1, 100);
      }
      if (is_fluid) {
        Properties::PropertyWidgets::inputFluidType(fluid_type_);
      }

      ImGui::InputInt("Charges", &charges_);
      charges_ = std::clamp(charges_, 0, 65535);

      ImGui::InputInt("Tier", &tier_);
      tier_ = std::clamp(tier_, 0, 255);

      if (is_depot) {
        ImGui::InputInt("Depot ID", &depot_id_);
        depot_id_ = std::clamp(depot_id_, 0, 65535);
      }

      ImGui::InputTextMultiline("Text", text_buffer_, sizeof(text_buffer_));

      ImGui::TextUnformatted("Teleport Destination:");
      ImGui::PushItemWidth(80);
      ImGui::InputInt("##tele_x", &tele_x_);
      ImGui::SameLine();
      ImGui::InputInt("##tele_y", &tele_y_);
      ImGui::SameLine();
      ImGui::InputInt("##tele_z", &tele_z_);
      ImGui::PopItemWidth();

      ImGui::InputInt("Door ID", &door_id_);
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Links key items to this door (0-255)");
      }
      door_id_ = std::clamp(door_id_, 0, 255);

      ImGui::EndTabItem();
    }

    if (is_container && ImGui::BeginTabItem("Contents")) {
      renderContentsTab();
      ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
  }
}

void ItemPropertiesDialog::onSave() {
  if (!current_item_) {
    return;
  }
  const Domain::ItemType *item_type = current_item_->getType();
  current_item_->setActionId(static_cast<uint16_t>(action_id_));
  current_item_->setUniqueId(static_cast<uint16_t>(unique_id_));
  current_item_->setCharges(static_cast<uint16_t>(charges_));
  current_item_->setTier(static_cast<uint8_t>(tier_));
  current_item_->setText(text_buffer_);

  if (item_type && (item_type->isFluidContainer() || item_type->isSplash())) {
    current_item_->setSubtype(static_cast<uint16_t>(fluid_type_));
  } else if (item_type && item_type->isStackable()) {
    current_item_->setCount(static_cast<uint16_t>(count_));
  }

  if (item_type && item_type->isDepot()) {
    current_item_->setDepotId(static_cast<uint32_t>(depot_id_));
  }

  if (tele_x_ > 0 || tele_y_ > 0 || tele_z_ > 0) {
    current_item_->setTeleportDestination(
        Domain::Position{tele_x_, tele_y_, static_cast<int16_t>(tele_z_)});
  }

  current_item_->setDoorId(static_cast<uint32_t>(door_id_));
  Presentation::showSuccess("Item properties saved!");
}

void ItemPropertiesDialog::onClose() {
  BasePropertiesDialog::onClose();
  current_item_ = nullptr;
}

void ItemPropertiesDialog::renderContentsTab() {
  const float SLOT_SIZE = 36.0f;
  const float PADDING = 2.0f;

  const Domain::ItemType *item_type = current_item_->getType();
  if (!item_type || item_type->volume == 0) {
    return;
  }

  const uint16_t volume = item_type->volume;
  const int cols =
      std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<float>(volume)))));
  const auto &items = current_item_->getContainerItems();

  ImGui::Text("Container: %u / %u slots", static_cast<unsigned>(items.size()),
              volume);
  ImGui::Separator();

  std::optional<size_t> remove_index;
  for (size_t i = 0; i < volume; ++i) {
    if (i % cols != 0) {
      ImGui::SameLine(0, PADDING);
    }

    Domain::Item *slot_item = (i < items.size()) ? items[i].get() : nullptr;
    const bool selected = (selected_slot_ == static_cast<int>(i));

    ImGui::PushID(static_cast<int>(i));
    if (renderSlotButton(slot_item, SLOT_SIZE, selected)) {
      selected_slot_ = selected ? -1 : static_cast<int>(i);
    }

    if (slot_item && ImGui::BeginPopupContextItem()) {
      ImGui::Text("Item #%u", slot_item->getServerId());
      ImGui::Separator();
      if (ImGui::MenuItem(ICON_FA_TRASH " Remove")) {
        remove_index = i;
      }
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }

  if (remove_index && *remove_index < current_item_->getContainerItems().size()) {
    auto &mutable_items = current_item_->getContainerItems();
    mutable_items.erase(mutable_items.begin() +
                        static_cast<std::ptrdiff_t>(*remove_index));
    if (selected_slot_ == static_cast<int>(*remove_index)) {
      selected_slot_ = -1;
    } else if (selected_slot_ > static_cast<int>(*remove_index)) {
      --selected_slot_;
    }
  }
}

bool ItemPropertiesDialog::renderSlotButton(Domain::Item *item, float size,
                                            bool selected) {
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImDrawList *dl = ImGui::GetWindowDrawList();

  const ImU32 bg_color =
      selected ? IM_COL32(80, 80, 120, 255) : IM_COL32(40, 40, 40, 255);
  const ImU32 border_color =
      selected ? IM_COL32(120, 120, 180, 255) : IM_COL32(80, 80, 80, 255);

  dl->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), bg_color);
  dl->AddRect(pos, ImVec2(pos.x + size, pos.y + size), border_color);

  if (item) {
    bool drew_sprite = false;
    if (sprite_manager_) {
      const Domain::ItemType *slot_type = item->getType();
      const std::optional<uint16_t> sub =
          (slot_type && (slot_type->isStackable() ||
                         slot_type->isFluidContainer() ||
                         slot_type->isSplash()))
              ? std::optional<uint16_t>{item->getSubtype()}
              : std::nullopt;
      if (auto *tex = Utils::GetItemPreview(*sprite_manager_, slot_type, sub, 0)) {
        const auto fit = Utils::FitSpriteInSlot(
            ImVec2(pos.x + 2.0f, pos.y + 2.0f),
            ImVec2(pos.x + size - 2.0f, pos.y + size - 2.0f),
            static_cast<float>(tex->getWidth()),
            static_cast<float>(tex->getHeight()));
        dl->AddImage((void *)(intptr_t)tex->id(), ImVec2(fit.min_x, fit.min_y),
                     ImVec2(fit.max_x, fit.max_y));
        drew_sprite = true;
      }
    }
    if (!drew_sprite) {
      const float inner_margin = 4.0f;
      dl->AddRectFilled(
          ImVec2(pos.x + inner_margin, pos.y + inner_margin),
          ImVec2(pos.x + size - inner_margin, pos.y + size - inner_margin),
          IM_COL32(100, 150, 200, 255));
    }
  }

  return ImGui::InvisibleButton("##slot", ImVec2(size, size));
}

} // namespace MapEditor::UI
