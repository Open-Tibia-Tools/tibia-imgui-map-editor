#include "CreaturePropertiesDialog.h"

#include "Core/Config.h"
#include <algorithm>
#include <array>
#include <imgui.h>
#include <utility>

namespace MapEditor::UI {

namespace {
constexpr std::array<const char *, 4> kDirectionNames = {"North", "East",
                                                         "South", "West"};
} // namespace

void CreaturePropertiesDialog::open(OpenArgs args) {
  creature_name_ = std::move(args.creature_name);
  creature_pos_ = args.position;
  on_apply_ = std::move(args.on_apply);
  is_target_alive_ = std::move(args.is_target_alive);
  save_callback_ = std::move(args.on_saved);
  is_open_ = true;

  spawn_time_ = std::clamp(static_cast<int>(args.initial_spawn_time),
                           Config::Spawn::MIN_SPAWN_TIME,
                           Config::Spawn::MAX_SPAWN_TIME);
  direction_ =
      (args.initial_direction >= 0 && args.initial_direction <= 3)
          ? static_cast<int>(args.initial_direction)
          : 2; // Default south
}

void CreaturePropertiesDialog::setEditValues(
    const Services::Map::CreaturePropertyEdit &edit) noexcept {
  spawn_time_ = std::clamp(static_cast<int>(edit.spawn_time),
                           Config::Spawn::MIN_SPAWN_TIME,
                           Config::Spawn::MAX_SPAWN_TIME);
  direction_ = std::clamp(static_cast<int>(edit.direction), 0, 3);
}

Services::Map::CreaturePropertyEdit
CreaturePropertiesDialog::getEditValues() const noexcept {
  return Services::Map::CreaturePropertyEdit{
      .spawn_time = std::clamp(spawn_time_, Config::Spawn::MIN_SPAWN_TIME,
                               Config::Spawn::MAX_SPAWN_TIME),
      .direction = std::clamp(direction_, 0, 3),
  };
}

void CreaturePropertiesDialog::renderContent() {
  if (is_target_alive_ && !is_target_alive_()) {
    is_open_ = false;
    return;
  }

  ImGui::Text("Creature: %s", creature_name_.c_str());
  ImGui::Text("Position: %d, %d, %d", creature_pos_.x, creature_pos_.y,
              creature_pos_.z);
  ImGui::Separator();

  ImGui::InputInt("Spawn Time (s)", &spawn_time_);
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Respawn time in seconds (%d-%d)",
                      Config::Spawn::MIN_SPAWN_TIME,
                      Config::Spawn::MAX_SPAWN_TIME);
  }
  spawn_time_ = std::clamp(spawn_time_, Config::Spawn::MIN_SPAWN_TIME,
                           Config::Spawn::MAX_SPAWN_TIME);

  const int minutes = spawn_time_ / 60;
  const int seconds = spawn_time_ % 60;
  ImGui::Text("(%d min %d sec)", minutes, seconds);

  ImGui::Spacing();

  ImGui::Combo("Direction", &direction_, kDirectionNames.data(),
               static_cast<int>(kDirectionNames.size()));
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Creature's facing direction");
  }
}

bool CreaturePropertiesDialog::onSave() {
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

void CreaturePropertiesDialog::onClose() {
  BasePropertiesDialog::onClose();
  on_apply_ = nullptr;
  is_target_alive_ = nullptr;
}

} // namespace MapEditor::UI
