#include "SpawnPropertiesDialog.h"

#include "Core/Config.h"
#include <algorithm>
#include <imgui.h>
#include <optional>
#include <utility>

namespace MapEditor::UI {

void SpawnPropertiesDialog::open(OpenArgs args) {
  spawn_position_ = args.position;
  on_apply_ = std::move(args.on_apply);
  is_target_alive_ = std::move(args.is_target_alive);
  save_callback_ = std::move(args.on_saved);
  show_npc_radius_ = args.show_npc_radius;
  has_monsters_ = args.has_monsters;
  has_npcs_ = args.has_npcs;
  is_open_ = true;

  radius_ = std::clamp(static_cast<int>(args.initial_radius),
                       Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
  npc_radius_ = (show_npc_radius_ && args.initial_npc_radius > 0)
                    ? std::clamp(static_cast<int>(args.initial_npc_radius),
                                 Config::Spawn::MIN_RADIUS,
                                 Config::Spawn::MAX_RADIUS)
                    : 0;
}

void SpawnPropertiesDialog::setEditValues(
    const Services::Map::SpawnPropertyEdit &edit) noexcept {
  radius_ = std::clamp(static_cast<int>(edit.radius), Config::Spawn::MIN_RADIUS,
                       Config::Spawn::MAX_RADIUS);
  if (show_npc_radius_ && edit.npc_radius.has_value()) {
    npc_radius_ = std::clamp(static_cast<int>(*edit.npc_radius), 0,
                             Config::Spawn::MAX_RADIUS);
  }
}

Services::Map::SpawnPropertyEdit
SpawnPropertiesDialog::getEditValues() const noexcept {
  return Services::Map::SpawnPropertyEdit{
      .radius = std::clamp(radius_, Config::Spawn::MIN_RADIUS,
                           Config::Spawn::MAX_RADIUS),
      .npc_radius =
          show_npc_radius_
              ? std::optional<int32_t>(
                    std::clamp(npc_radius_, 0, Config::Spawn::MAX_RADIUS))
              : std::nullopt,
  };
}

void SpawnPropertiesDialog::renderContent() {
  if (is_target_alive_ && !is_target_alive_()) {
    is_open_ = false;
    return;
  }

  ImGui::Text("Spawn at: %d, %d, %d", spawn_position_.x, spawn_position_.y,
              spawn_position_.z);
  ImGui::Separator();

  if (ImGui::InputInt("Radius", &radius_, 1, 5)) {
    radius_ = std::clamp(radius_, Config::Spawn::MIN_RADIUS,
                         Config::Spawn::MAX_RADIUS);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Spawn radius (%d-%d tiles)", Config::Spawn::MIN_RADIUS,
                      Config::Spawn::MAX_RADIUS);
  }
  radius_ = std::clamp(radius_, Config::Spawn::MIN_RADIUS,
                       Config::Spawn::MAX_RADIUS);

  const int area_size = radius_ * 2 + 1;
  ImGui::Text("Area: %dx%d tiles", area_size, area_size);

  if (show_npc_radius_) {
    if (ImGui::InputInt("NPC Radius", &npc_radius_, 1, 5)) {
      npc_radius_ = std::clamp(npc_radius_, 0, Config::Spawn::MAX_RADIUS);
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip(
          "Split-spawn NPC radius (0 = inherit radius, %d-%d tiles)",
          Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
    }
    npc_radius_ = std::clamp(npc_radius_, 0, Config::Spawn::MAX_RADIUS);

    const char *kinds_label = (has_monsters_ && has_npcs_) ? "Monster + NPC"
                              : has_monsters_              ? "Monster"
                              : has_npcs_                  ? "NPC"
                                                           : "None";
    ImGui::Text("Kinds: %s", kinds_label);
  }

  ImGui::Text("(Creatures are displayed on tiles)");
}

bool SpawnPropertiesDialog::onSave() {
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

void SpawnPropertiesDialog::onClose() {
  BasePropertiesDialog::onClose();
  on_apply_ = nullptr;
  is_target_alive_ = nullptr;
}

} // namespace MapEditor::UI
