#include "PropertyPanelRenderer.h"
#include "Core/Config.h"
#include "PodiumPropertySection.h"
#include "../../../Utils/StringCopy.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Creature.h"
#include "Domain/Position.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Core/Texture.h"
#include "UI/Utils/PreviewUtils.h"
#include "../../ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::Properties {

void PropertyPanelRenderer::setContext(
    Domain::Item* item, Domain::Spawn* spawn, Domain::Creature* creature,
    uint32_t otbm_version, Services::SpriteManager* sprite_manager,
    uint16_t map_width, uint16_t map_height, Domain::ChunkedMap* map) {
    bool context_changed = (item_ != item || spawn_ != spawn || creature_ != creature);
    item_ = item;
    spawn_ = spawn;
    creature_ = creature;
    otbm_version_ = otbm_version;
    sprite_manager_ = sprite_manager;
    map_width_ = map_width;
    map_height_ = map_height;
    map_ = map;
    item_type_ = item_ ? item_->getType() : nullptr;
    panel_type_ = detectPanelType();
    if (context_changed) {
        dirty_ = false;
        loadValuesFromContext();
        last_item_ = item_;
        last_spawn_ = spawn_;
        last_creature_ = creature_;
    }
}

PanelType PropertyPanelRenderer::detectPanelType() const {
    if (spawn_ && !item_ && !creature_) return PanelType::Spawn;
    if (creature_ && !item_) return PanelType::Creature;
    if (!item_ || !item_type_) return PanelType::None;
    if (item_->getDepotId() > 0) return PanelType::Depot;
    if (item_type_->isContainer() || item_->isContainer()) return PanelType::Container;
    if (item_type_->isWriteable() || item_type_->maxTextLen > 0 ||
        item_type_->hasFlag(Domain::ItemFlag::CanReadText) || !item_->getText().empty()) {
        return PanelType::Writeable;
    }
    if (item_type_->isSplash() || item_type_->isFluidContainer()) return PanelType::Splash;
    if (item_type_->isDoor()) return PanelType::Door;
    if (item_type_->isTeleport()) return PanelType::Teleport;
    if (item_type_->isPodium()) return PanelType::Podium;
    return PanelType::NormalItem;
}

const char* PropertyPanelRenderer::getPanelName() const {
    switch (panel_type_) {
        case PanelType::Container: return "Container";
        case PanelType::Writeable: return "Text";
        case PanelType::Splash: return "Fluid";
        case PanelType::Depot: return "Depot";
        case PanelType::Door: return "Door";
        case PanelType::Teleport: return "Teleport";
        case PanelType::Podium: return "Podium";
        case PanelType::NormalItem: return "Item";
        case PanelType::Spawn: return "Spawn";
        case PanelType::Creature: return "Creature";
        default: return "Properties";
    }
}

void PropertyPanelRenderer::loadValuesFromContext() {
    std::memset(&edit_, 0, sizeof(edit_));
    edit_.count = 1;
    edit_.spawn_radius = 1;
    edit_.spawn_time = 60;
    edit_.show_outfit = true;
    edit_.show_mount = true;
    edit_.show_platform = true;
    
    if (item_) {
        edit_.action_id = item_->getActionId();
        edit_.unique_id = item_->getUniqueId();
        edit_.count = item_->getCount();
        edit_.tier = item_->getTier();
        edit_.charges = item_->getCharges();
        edit_.door_id = static_cast<int>(item_->getDoorId());
        edit_.depot_id = static_cast<int>(item_->getDepotId());
        
        // Fluid subtype
        if (item_type_ && (item_type_->isSplash() || item_type_->isFluidContainer())) {
            edit_.fluid_type = item_->getSubtype();
        }
        
        // Teleport destination
        const Domain::Position* dest = item_->getTeleportDestination();
        if (dest) {
            edit_.tele_x = dest->x;
            edit_.tele_y = dest->y;
            edit_.tele_z = dest->z;
        }
        
        // Text
        std::string text = item_->getText();
        if (!text.empty()) {
            ::MapEditor::Utils::copyTruncate(edit_.text, text);
        }

        // Podium outfit generic attributes
        if (panel_type_ == PanelType::Podium) {
            loadPodiumState(*item_, edit_.direction, edit_.show_outfit,
                            edit_.show_mount, edit_.show_platform, edit_.outfit);
        }
    }
    
    if (spawn_) {
        edit_.spawn_radius = spawn_->radius;
        edit_.spawn_npc_radius = spawn_->npc_radius;
    }
    
    if (creature_) {
        edit_.spawn_time = creature_->spawn_time;
        edit_.direction = creature_->direction;
    }
}

void PropertyPanelRenderer::applyChangesToContext() {
    bool changed = false;
    if (item_) {
        const auto next_aid = static_cast<uint16_t>(edit_.action_id);
        const auto next_uid = static_cast<uint16_t>(edit_.unique_id);
        const auto next_count = static_cast<uint16_t>(edit_.count);
        const auto next_charges =
            static_cast<uint16_t>(std::clamp(edit_.charges, 0, 65535));
        const auto next_door_id = static_cast<uint32_t>(edit_.door_id);
        const auto next_depot_id = static_cast<uint32_t>(edit_.depot_id);

        if (item_->getActionId() != next_aid) {
            item_->setActionId(next_aid);
            changed = true;
        }
        if (item_->getUniqueId() != next_uid) {
            item_->setUniqueId(next_uid);
            changed = true;
        }
        if (item_->getCount() != next_count) {
            item_->setCount(next_count);
            changed = true;
        }
        
        // Tier and AttributeMap are OTBM v4 (enum value 3) only, not v5 (4).
        constexpr uint32_t kOtbmVersionV4 = 3u;
        if (otbm_version_ == kOtbmVersionV4) {
            const auto next_tier = static_cast<uint8_t>(edit_.tier);
            if (item_->getTier() != next_tier) {
                item_->setTier(next_tier);
                changed = true;
            }
        }
        
        if (item_->getCharges() != next_charges) {
            item_->setCharges(next_charges);
            changed = true;
        }
        if (item_->getDoorId() != next_door_id) {
            item_->setDoorId(next_door_id);
            changed = true;
        }
        if (item_->getDepotId() != next_depot_id) {
            item_->setDepotId(next_depot_id);
            changed = true;
        }
        
        // Fluid type
        if (item_type_ && (item_type_->isSplash() || item_type_->isFluidContainer())) {
            const auto next_fluid = static_cast<uint16_t>(edit_.fluid_type);
            if (item_->getSubtype() != next_fluid) {
                item_->setSubtype(next_fluid);
                changed = true;
            }
        }
        
        // Teleport
        if (item_type_ && item_type_->isTeleport()) {
            const Domain::Position dest{edit_.tele_x, edit_.tele_y, static_cast<int16_t>(edit_.tele_z)};
            const Domain::Position* cur_dest = item_->getTeleportDestination();
            if (!cur_dest || *cur_dest != dest) {
                item_->setTeleportDestination(dest);
                changed = true;
            }
        }
        
        // Text - save only for writeable items
        if (panel_type_ == PanelType::Writeable && item_->getText() != edit_.text) {
            item_->setText(edit_.text);
            changed = true;
        }

        // Podium outfit - save only for podium items
        if (panel_type_ == PanelType::Podium) {
            applyPodiumState(*item_, edit_.direction, edit_.show_outfit,
                             edit_.show_mount, edit_.show_platform, edit_.outfit);
            changed = true;
        }
    }
    
    if (spawn_) {
        const int next_radius = std::clamp(edit_.spawn_radius, Config::Spawn::MIN_RADIUS,
                                           Config::Spawn::MAX_RADIUS);
        if (spawn_->radius != next_radius) {
            spawn_->radius = next_radius;
            changed = true;
        }
        const bool show_npc = (map_ && map_->getFormatProfile().usesSplitSpawns()) ||
                              spawn_->npc_radius > 0 || edit_.spawn_npc_radius > 0;
        if (show_npc) {
            const int next_npc_radius = std::clamp(edit_.spawn_npc_radius, 0,
                                                   Config::Spawn::MAX_RADIUS);
            if (spawn_->npc_radius != next_npc_radius) {
                spawn_->npc_radius = next_npc_radius;
                changed = true;
            }
        }
    }
    
    if (creature_) {
        if (creature_->spawn_time != edit_.spawn_time) {
            creature_->spawn_time = edit_.spawn_time;
            changed = true;
        }
        if (creature_->direction != edit_.direction) {
            creature_->direction = edit_.direction;
            changed = true;
        }
    }
    
    if (changed) {
        just_applied_ = true;
        apply_flash_frames_ = 15;  // Flash for ~0.25s at 60fps
    }
}

void PropertyPanelRenderer::render() {
    if (panel_type_ == PanelType::None) {
        ImGui::TextDisabled("Select an item to view properties");
        return;
    }
    
    bool was_dirty = dirty_;
    
    switch (panel_type_) {
        case PanelType::Container: renderContainerSection(); break;
        case PanelType::Writeable: renderWriteableSection(); break;
        case PanelType::Splash: renderSplashSection(); break;
        case PanelType::Depot: renderDepotSection(); break;
        case PanelType::Door: renderDoorSection(); break;
        case PanelType::Teleport: renderTeleportSection(); break;
        case PanelType::Podium: renderPodiumSection(); break;
        case PanelType::NormalItem: renderNormalSection(); break;
        case PanelType::Spawn: renderSpawnSection(); break;
        case PanelType::Creature: renderCreatureSection(); break;
        default: break;
    }
    
    // Auto-apply on change
    if (dirty_ && !was_dirty) {
        if (before_apply_cb_) before_apply_cb_();
        applyChangesToContext();
        dirty_ = false;
    }
    
    renderApplyIndicator();
}

void PropertyPanelRenderer::renderApplyIndicator() {
    if (apply_flash_frames_ > 0) {
        // Green border flash effect
        float alpha = static_cast<float>(apply_flash_frames_) / 15.0f;
        ImU32 color = IM_COL32(100, 255, 100, static_cast<int>(200 * alpha));
        
        ImVec2 min = ImGui::GetWindowPos();
        ImVec2 max = ImVec2(min.x + ImGui::GetWindowWidth(), min.y + ImGui::GetWindowHeight());
        ImGui::GetWindowDrawList()->AddRect(min, max, color, 0, 0, 2.0f);
        
        apply_flash_frames_--;
    }
}

void PropertyPanelRenderer::renderCommonItemFields() {
    if (!item_ || !item_type_) return;
    
    // Item ID display
    ImGui::Text("ID: %u", item_->getServerId());
    if (!item_type_->name.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", item_type_->name.c_str());
    }
    
    ImGui::Separator();
    
    dirty_ |= PropertyWidgets::inputActionId(edit_.action_id);
    dirty_ |= PropertyWidgets::inputUniqueId(edit_.unique_id);
    
    // Count for stackables
    if (item_type_->isStackable()) {
        dirty_ |= PropertyWidgets::inputCount(edit_.count, 100);
    }
    
    // Charges for runes/wands
    if (item_type_->hasFlag(Domain::ItemFlag::ClientCharges)) {
        dirty_ |= PropertyWidgets::inputCharges(edit_.charges);
    }
    
    // Tier is OTBM v4 (enum value 3) only, not v5 (4).
    constexpr uint32_t kOtbmVersionV4 = 3u;
    if (otbm_version_ == kOtbmVersionV4) {
        dirty_ |= PropertyWidgets::inputTier(edit_.tier);
    }
}

void PropertyPanelRenderer::renderNormalSection() {
    renderCommonItemFields();
}

void PropertyPanelRenderer::renderContainerSection() {
    renderCommonItemFields();
    
    if (!item_) return;
    
    ImGui::Separator();
    
    // Get container info from ItemType.volume
    const auto& items = item_->getContainerItems();
    size_t used = items.size();
    uint16_t volume = item_type_ ? item_type_->volume : 20;
    if (volume == 0) volume = 20;  // Fallback
    
    // Header with icon
    ImGui::Text(ICON_FA_BOX_OPEN " Container Contents: %zu / %u", used, volume);
    
    // Fixed grid: 5 columns, 4 visible rows (20 slots), scroll for more
    const int COLS = 5;
    const int VISIBLE_ROWS = 4;
    const float SLOT_SIZE = 36.0f;
    const float PADDING = 2.0f;
    
    // Fixed height for 4 rows, scroll if more
    float child_height = VISIBLE_ROWS * (SLOT_SIZE + PADDING) + PADDING + 8.0f;
    
    ImGui::BeginChild("ContainerItems", ImVec2(0, child_height), true);
    
    // Render ALL slots (volume count), filled or empty
    for (size_t i = 0; i < volume; ++i) {
        if (i % COLS != 0) ImGui::SameLine(0, PADDING);
        
        Domain::Item* slot_item = (i < items.size()) ? items[i].get() : nullptr;
        
        ImGui::PushID(static_cast<int>(i));
        
        ImVec2 pos = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        
        // Slot background (dark)
        dl->AddRectFilled(pos, ImVec2(pos.x + SLOT_SIZE, pos.y + SLOT_SIZE), 
                          IM_COL32(40, 40, 40, 255));
        dl->AddRect(pos, ImVec2(pos.x + SLOT_SIZE, pos.y + SLOT_SIZE), 
                    IM_COL32(80, 80, 80, 255));
        
        // Draw item sprite if slot has item
        if (slot_item && sprite_manager_) {
            const Domain::ItemType* slot_type = slot_item->getType();
            if (slot_type) {
                if (auto* tex = Utils::GetItemPreview(*sprite_manager_, slot_type)) {
                    ImGui::SetCursorScreenPos(pos);
                    Utils::RenderPreviewCard(tex, SLOT_SIZE, false);
                    
                    // Tooltip on hover
                    if (ImGui::IsItemHovered()) {
                        std::string name = slot_type->name.empty() 
                            ? "Item " + std::to_string(slot_item->getServerId())
                            : slot_type->name + " (" + std::to_string(slot_item->getServerId()) + ")";
                        ImGui::SetTooltip("%s", name.c_str());
                    }
                } else {
                    // Fallback: colored square for item without texture
                    const float margin = 4.0f;
                    dl->AddRectFilled(
                        ImVec2(pos.x + margin, pos.y + margin),
                        ImVec2(pos.x + SLOT_SIZE - margin, pos.y + SLOT_SIZE - margin),
                        IM_COL32(100, 150, 200, 255)
                    );
                    ImGui::Dummy(ImVec2(SLOT_SIZE, SLOT_SIZE));
                }
            } else {
                ImGui::Dummy(ImVec2(SLOT_SIZE, SLOT_SIZE));
            }
        } else {
            // Empty slot - just advance cursor
            ImGui::Dummy(ImVec2(SLOT_SIZE, SLOT_SIZE));
        }
        
        ImGui::PopID();
    }
    
    ImGui::EndChild();
}

void PropertyPanelRenderer::renderWriteableSection() {
    renderCommonItemFields();
    
    ImGui::Separator();
    ImGui::Text("Text:");
    dirty_ |= PropertyWidgets::inputText(edit_.text, sizeof(edit_.text));
}

void PropertyPanelRenderer::renderSplashSection() {
    if (item_) {
        ImGui::Text("ID: %u", item_->getServerId());
    }
    ImGui::Separator();
    
    dirty_ |= PropertyWidgets::inputFluidType(edit_.fluid_type);
    
    ImGui::Separator();
    dirty_ |= PropertyWidgets::inputActionId(edit_.action_id);
    dirty_ |= PropertyWidgets::inputUniqueId(edit_.unique_id);
}

void PropertyPanelRenderer::renderDepotSection() {
    renderCommonItemFields();
    
    ImGui::Separator();
    
    // If we have a map with towns, show dropdown; otherwise fallback to number input
    if (map_) {
        const auto& towns = map_->getTowns();
        
        // Find current town name for preview
        std::string preview = "No Town";
        for (const auto& town : towns) {
            if (static_cast<int>(town.id) == edit_.depot_id) {
                preview = town.name;
                break;
            }
        }
        
        ImGui::Text("Depot Town:");
        if (ImGui::BeginCombo("##DepotTown", preview.c_str())) {
            // "No Town" option
            bool is_none = (edit_.depot_id == 0);
            if (ImGui::Selectable("No Town", is_none)) {
                edit_.depot_id = 0;
                dirty_ = true;
            }
            if (is_none) {
                ImGui::SetItemDefaultFocus();
            }
            
            // Town options
            for (const auto& town : towns) {
                ImGui::PushID(static_cast<int>(town.id));
                bool is_selected = (static_cast<int>(town.id) == edit_.depot_id);
                if (ImGui::Selectable(town.name.c_str(), is_selected)) {
                    edit_.depot_id = static_cast<int>(town.id);
                    dirty_ = true;
                }
                if (is_selected) {
                    ImGui::SetItemDefaultFocus();
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        
        // Show depot ID for reference
        ImGui::TextDisabled("(Depot ID: %d)", edit_.depot_id);
    } else {
        // Fallback to raw ID input if no map available
        dirty_ |= PropertyWidgets::inputDepotId(edit_.depot_id);
    }
}

void PropertyPanelRenderer::renderDoorSection() {
    renderCommonItemFields();
    
    ImGui::Separator();
    dirty_ |= PropertyWidgets::inputDoorId(edit_.door_id);
}

void PropertyPanelRenderer::renderTeleportSection() {
    renderCommonItemFields();
    
    ImGui::Separator();
    dirty_ |= PropertyWidgets::inputPosition(
        edit_.tele_x, edit_.tele_y, edit_.tele_z,
        map_width_, map_height_
    );
}

void PropertyPanelRenderer::renderPodiumSection() {
    renderCommonItemFields();

    ImGui::Separator();
    constexpr uint32_t kOtbmVersionV5 = 4u;
    dirty_ |= renderPodiumControls(edit_.direction, edit_.show_outfit,
                                   edit_.show_mount, edit_.show_platform,
                                   edit_.outfit,
                                   otbm_version_ == kOtbmVersionV5);
}

void PropertyPanelRenderer::renderSpawnSection() {
    ImGui::Text("Spawn Point");
    ImGui::Separator();
    if (spawn_ && !ImGui::IsAnyItemActive()) {
        edit_.spawn_radius = spawn_->radius;
        edit_.spawn_npc_radius = spawn_->npc_radius;
    }
    dirty_ |= PropertyWidgets::inputSpawnRadius(edit_.spawn_radius, Config::Spawn::MAX_RADIUS);
    if (spawn_) {
        const bool show_npc = (map_ && map_->getFormatProfile().usesSplitSpawns()) ||
                              spawn_->npc_radius > 0;
        if (show_npc) {
            dirty_ |= ImGui::SliderInt("NPC Radius", &edit_.spawn_npc_radius, 0,
                                       Config::Spawn::MAX_RADIUS);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Split-spawn NPC radius (0 = inherit radius, %d-%d tiles)",
                                  Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
            }
            const char* kinds = (spawn_->hasMonsters() && spawn_->hasNpcs()) ? "Monster + NPC"
                              : (spawn_->hasMonsters() ? "Monster"
                              : (spawn_->hasNpcs() ? "NPC" : "None"));
            ImGui::TextDisabled("Kinds: %s", kinds);
        }
        ImGui::TextDisabled("Center: %d, %d, %d",
            spawn_->position.x, spawn_->position.y, spawn_->position.z);
    }
}

void PropertyPanelRenderer::renderCreatureSection() {
    if (creature_) {
        ImGui::Text("Creature: %s", creature_->name.c_str());
    }
    ImGui::Separator();
    
    dirty_ |= PropertyWidgets::inputSpawnTime(edit_.spawn_time);
    dirty_ |= PropertyWidgets::inputDirection(edit_.direction);
}

} // namespace MapEditor::UI::Properties
