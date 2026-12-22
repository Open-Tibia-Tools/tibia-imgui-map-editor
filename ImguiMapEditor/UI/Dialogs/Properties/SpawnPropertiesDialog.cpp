#include "SpawnPropertiesDialog.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Tile.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <imgui.h>
#include <string>

namespace MapEditor::UI {

void SpawnPropertiesDialog::open(Domain::Spawn *spawn,
                                 const Domain::Position &pos,
                                 SaveCallback on_save, Domain::ChunkedMap *map,
                                 Domain::History::HistoryManager *history) {
  if (!spawn) {
    return;
  }

  current_spawn_ = spawn;
  map_ = map;
  history_ = history;
  spawn_position_ = pos;
  save_callback_ = std::move(on_save);
  saved_changes_ = false;
  is_open_ = true;

  // Load current values
  radius_ = std::clamp(static_cast<int>(spawn->radius),
                       Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
  npc_radius_ = spawn->npc_radius > 0
                    ? std::clamp(static_cast<int>(spawn->npc_radius),
                                 Config::Spawn::MIN_RADIUS,
                                 Config::Spawn::MAX_RADIUS)
                    : 0;
}

bool SpawnPropertiesDialog::showNpcRadiusField() const noexcept {
  if (!current_spawn_) {
    return false;
  }
  if (map_ && map_->getFormatProfile().usesSplitSpawns()) {
    return true;
  }
  return current_spawn_->npc_radius > 0 || npc_radius_ > 0;
}

void SpawnPropertiesDialog::renderContent() {
  if (!current_spawn_) {
    return;
  }

  ImGui::Text("Spawn at: %d, %d, %d", spawn_position_.x, spawn_position_.y,
              spawn_position_.z);
  ImGui::Separator();

  // Spawn Radius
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

  // Show area size
  const int area_size = radius_ * 2 + 1;
  ImGui::Text("Area: %dx%d tiles", area_size, area_size);

  if (showNpcRadiusField()) {
    if (ImGui::InputInt("NPC Radius", &npc_radius_, 1, 5)) {
      npc_radius_ = std::clamp(npc_radius_, 0, Config::Spawn::MAX_RADIUS);
    }
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Split-spawn NPC radius (0 = inherit radius, %d-%d tiles)",
                        Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
    }
    npc_radius_ = std::clamp(npc_radius_, 0, Config::Spawn::MAX_RADIUS);

    std::string kindsLabel;
    if (current_spawn_->hasMonsters()) {
      kindsLabel += "Monster";
    }
    if (current_spawn_->hasNpcs()) {
      if (!kindsLabel.empty()) {
        kindsLabel += " + ";
      }
      kindsLabel += "NPC";
    }
    if (kindsLabel.empty()) {
      kindsLabel = "None";
    }
    ImGui::Text("Kinds: %s", kindsLabel.c_str());
  }

  // Note: Creatures are stored per-tile now, not in spawn
  ImGui::Text("(Creatures are displayed on tiles)");
}

void SpawnPropertiesDialog::onSave() {
  saved_changes_ = false;
  if (!current_spawn_) {
    return;
  }

  Domain::Tile *tile = map_ ? map_->getTile(spawn_position_) : nullptr;
  if (map_ && (!tile || tile->getSpawn() != current_spawn_)) {
    return;
  }

  const bool show_npc = showNpcRadiusField();
  const int32_t next_radius = std::clamp(radius_, Config::Spawn::MIN_RADIUS,
                                         Config::Spawn::MAX_RADIUS);
  const int32_t next_npc_radius =
      show_npc ? std::clamp(npc_radius_, 0, Config::Spawn::MAX_RADIUS)
               : current_spawn_->npc_radius;

  if (current_spawn_->radius == next_radius &&
      current_spawn_->npc_radius == next_npc_radius) {
    return;
  }

  const bool record_history = (history_ != nullptr && map_ != nullptr && tile != nullptr);
  if (record_history) {
    history_->beginOperation("Edit spawn properties",
                             Domain::History::ActionType::Properties, nullptr);
    history_->recordTileBefore(spawn_position_, tile);
  }

  current_spawn_->radius = next_radius;
  if (show_npc) {
    current_spawn_->npc_radius = next_npc_radius;
  }
  if (tile) {
    tile->markDirty();
  }
  if (map_) {
    map_->markChanged();
  }

  if (record_history) {
    history_->endOperation(map_, nullptr);
  }
  saved_changes_ = true;
}

void SpawnPropertiesDialog::onClose() {
  BasePropertiesDialog::onClose();
  current_spawn_ = nullptr;
  map_ = nullptr;
  history_ = nullptr;
}

} // namespace MapEditor::UI
