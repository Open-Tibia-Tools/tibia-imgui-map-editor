#include "EditTownsDialog.h"
#include "../../Utils/StringCopy.h"
#include "Application/MapTabManager.h"
#include "Application/EditorSession.h"
#include "Domain/MapInstance.h"
#include "UI/Core/Theme.h"
#include <imgui.h>
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <ranges>

namespace MapEditor {
namespace UI {

void EditTownsDialog::setPickedPosition(const Domain::Position& pos) {
    if (!is_picking_position_ || selected_index_ < 0 ||
        selected_index_ >= static_cast<int>(towns_.size())) {
        return;
    }

    towns_[selected_index_].temple_position = pos;
    temple_x_ = pos.x;
    temple_y_ = pos.y;
    temple_z_ = pos.z;
    markModified(towns_[selected_index_].id);
    is_picking_position_ = false;
}

void EditTownsDialog::refreshFromActiveMap() {
    auto* session = tab_manager_ ? tab_manager_->getActiveSession() : nullptr;
    map_ = session ? session->getMap() : nullptr;
    last_map_ = map_;

    auto* client_data = session ? session->getClientData() : nullptr;

    if (map_) {
        if (client_data) {
            minimap_source_ = std::make_unique<Rendering::ChunkedMapMinimapSource>(map_, client_data);
            minimap_renderer_.setDataSource(minimap_source_.get());
            minimap_renderer_.setZoomLevel(-1);
            last_minimap_pos_ = Domain::Position{-1, -1, -1};
        } else {
            minimap_source_.reset();
            minimap_renderer_.setDataSource(nullptr);
        }
        loadTownsFromMap();
    } else {
        minimap_source_.reset();
        minimap_renderer_.setDataSource(nullptr);
        towns_.clear();
        selected_index_ = -1;
    }
}

void EditTownsDialog::loadTownsFromMap() {
    towns_.clear();
    modified_town_ids_.clear();
    selected_index_ = -1;

    if (!map_) return;

    const auto& map_towns = map_->getTowns();
    towns_.reserve(map_towns.size());

    std::ranges::transform(map_towns, std::back_inserter(towns_), [](const auto& town) {
        return TownEntry{town.id, town.name, town.temple_position, false};
    });

    std::ranges::sort(towns_, {}, &TownEntry::id);

    if (!towns_.empty()) {
        selected_index_ = 0;
        syncEditBuffers();
    }
}

void EditTownsDialog::applyChangesToMap() {
    if (!map_) return;

    auto current_ids_view = map_->getTowns() | std::views::transform([](const auto& t) { return t.id; });

    std::vector<uint32_t> ids_to_remove;
    std::ranges::copy_if(current_ids_view, std::back_inserter(ids_to_remove), [this](uint32_t old_id) {
        return std::ranges::find(towns_, old_id, &TownEntry::id) == towns_.end();
    });

    for (uint32_t id : ids_to_remove) {
        map_->removeTown(id);
    }

    for (const auto& entry : towns_) {
        auto* existing = map_->getTown(entry.id);
        if (existing) {
            map_->updateTown(entry.id, entry.name, entry.temple_position);
        } else {
            map_->addTown(entry.id, entry.name, entry.temple_position);
        }
    }

    modified_town_ids_.clear();
}

void EditTownsDialog::syncEditBuffers() {
    if (selected_index_ >= 0 && selected_index_ < static_cast<int>(towns_.size())) {
        const auto& town = towns_[selected_index_];
        ::MapEditor::Utils::copyTruncate(name_buffer_, town.name);
        temple_x_ = town.temple_position.x;
        temple_y_ = town.temple_position.y;
        temple_z_ = town.temple_position.z;
    } else {
        name_buffer_[0] = '\0';
        temple_x_ = 0;
        temple_y_ = 0;
        temple_z_ = 7;
    }
}

void EditTownsDialog::markModified(uint32_t town_id) {
    modified_town_ids_.insert(town_id);
}

bool EditTownsDialog::canRemoveSelectedTown() const {
    if (selected_index_ < 0 || selected_index_ >= static_cast<int>(towns_.size())) {
        return false;
    }

    if (!map_) return true;

    uint32_t town_id = towns_[selected_index_].id;
    return !map_->hasTownWithHouses(town_id);
}

uint32_t EditTownsDialog::getNextTownId() const {
    if (towns_.empty()) return 1;
    auto max_it = std::ranges::max_element(towns_, {}, &TownEntry::id);
    return max_it->id + 1;
}

void EditTownsDialog::updateMinimapView(const Domain::Position& pos) {
    if (pos == last_minimap_pos_) return;
    last_minimap_pos_ = pos;

    minimap_renderer_.setViewCenter(pos.x, pos.y);
    minimap_renderer_.setFloor(pos.z);
}

} // namespace UI
} // namespace MapEditor
