#include "SpawnPropertiesDialog.h"
#include "Core/Config.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <imgui.h>
#include <string>

namespace MapEditor::UI {

void SpawnPropertiesDialog::open(Domain::Spawn* spawn, const Domain::Position& pos, SaveCallback on_save) {
    if (!spawn) return;
    
    current_spawn_ = spawn;
    spawn_position_ = pos;
    save_callback_ = on_save;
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

void SpawnPropertiesDialog::renderContent() {
    if (!current_spawn_) return;
    
    ImGui::Text("Spawn at: %d, %d, %d", spawn_position_.x, spawn_position_.y, spawn_position_.z);
    ImGui::Separator();
    
    // Spawn Radius
    if (ImGui::InputInt("Radius", &radius_, 1, 5)) {
        radius_ = std::clamp(radius_, Config::Spawn::MIN_RADIUS,
                             Config::Spawn::MAX_RADIUS);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Spawn radius (1-30 tiles)");
    radius_ = std::clamp(radius_, Config::Spawn::MIN_RADIUS,
                         Config::Spawn::MAX_RADIUS);

    // Show area size
    int area_size = radius_ * 2 + 1;
    ImGui::Text("Area: %dx%d tiles", area_size, area_size);

    if (current_spawn_->npc_radius > 0 || npc_radius_ > 0) {
        if (ImGui::InputInt("NPC Radius", &npc_radius_, 1, 5)) {
            npc_radius_ = std::clamp(npc_radius_, Config::Spawn::MIN_RADIUS,
                                     Config::Spawn::MAX_RADIUS);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Split-spawn NPC radius (1-30 tiles)");
        }
        std::string kindsLabel;
        if (current_spawn_->hasMonsters()) kindsLabel += "Monster";
        if (current_spawn_->hasNpcs()) {
            if (!kindsLabel.empty()) kindsLabel += " + ";
            kindsLabel += "NPC";
        }
        if (kindsLabel.empty()) kindsLabel = "None";
        ImGui::Text("Kinds: %s", kindsLabel.c_str());
    }
    
    // Note: Creatures are stored per-tile now, not in spawn
    ImGui::Text("(Creatures are displayed on tiles)");
}

void SpawnPropertiesDialog::onSave() {
    if (current_spawn_) {
        current_spawn_->radius = radius_;
        if (current_spawn_->npc_radius > 0 || npc_radius_ > 0) {
            current_spawn_->npc_radius = npc_radius_;
        }
    }
}

void SpawnPropertiesDialog::onClose() {
    BasePropertiesDialog::onClose();
    current_spawn_ = nullptr;
}

} // namespace MapEditor::UI
