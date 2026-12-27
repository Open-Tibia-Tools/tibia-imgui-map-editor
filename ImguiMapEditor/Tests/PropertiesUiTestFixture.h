#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Selection/SelectionService.h"
#include <cstdint>
#include <imgui.h>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace PropertiesUiTestSupport {

inline void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

class MockDocumentSession final : public MapEditor::Core::IMapDocumentView,
                                  public MapEditor::Core::ISessionHistoryView {
public:
  explicit MockDocumentSession(MapEditor::Domain::ChunkedMap &map,
                               MapEditor::Services::ClientDataService *client = nullptr)
      : map_(map), client_(client) {}

  MapEditor::Domain::ChunkedMap *getMap() override { return &map_; }
  const MapEditor::Domain::ChunkedMap *getMap() const override { return &map_; }
  MapEditor::Services::ClientDataService *getClientData() const override {
    return client_;
  }
  const MapEditor::Services::ViewSettings *getViewSettings() const noexcept override {
    return nullptr;
  }
  MapEditor::Brushes::BrushSystem *getBrushSystem() const noexcept override {
    return nullptr;
  }
  void setModified(bool m) override {
    if (m) ++epoch_;
    modified_ = m;
  }
  uint64_t getMapMutationEpoch() const noexcept override { return epoch_; }
  void notifyTilesMutated(std::span<const MapEditor::Domain::Position> positions) override {
    ++notify_calls_;
    ++epoch_;
    last_mutated_.assign(positions.begin(), positions.end());
    if (uniqueness_index_ && uniqueness_index_->isBuilt() && !positions.empty()) {
      uniqueness_index_->onTilesMutated(map_, positions);
    }
  }

  MapEditor::Services::Selection::SelectionService &getSelectionService() override {
    return selection_;
  }
  const MapEditor::Services::Selection::SelectionService &
  getSelectionService() const override {
    return selection_;
  }
  void clearSelection() override { selection_.clear(); }
  void deleteSelection() override {}
  bool canUndo() const override { return history_.canUndo(); }
  bool canRedo() const override { return history_.canRedo(); }
  std::string undo() override {
    std::vector<MapEditor::Domain::Position> affected;
    std::string desc = history_.undo(
        &map_, client_ ? &client_->getItemDefinitionStore() : nullptr,
        &selection_, &affected);
    if (!desc.empty()) {
      ++epoch_;
      if (uniqueness_index_ && uniqueness_index_->isBuilt() &&
          !affected.empty()) {
        uniqueness_index_->onTilesMutated(map_, affected);
      }
    }
    return desc;
  }
  std::string redo() override {
    std::vector<MapEditor::Domain::Position> affected;
    std::string desc = history_.redo(
        &map_, client_ ? &client_->getItemDefinitionStore() : nullptr,
        &selection_, &affected);
    if (!desc.empty()) {
      ++epoch_;
      if (uniqueness_index_ && uniqueness_index_->isBuilt() &&
          !affected.empty()) {
        uniqueness_index_->onTilesMutated(map_, affected);
      }
    }
    return desc;
  }
  MapEditor::Domain::History::HistoryManager &getHistoryManager() override {
    return history_;
  }

  void setUniquenessIndex(
      MapEditor::Services::Properties::PropertyUniquenessIndex *index) noexcept {
    uniqueness_index_ = index;
  }
  bool isModified() const noexcept { return modified_; }
  void bumpEpoch() noexcept { ++epoch_; }

private:
  MapEditor::Domain::ChunkedMap &map_;
  MapEditor::Services::ClientDataService *client_ = nullptr;
  MapEditor::Services::Properties::PropertyUniquenessIndex *uniqueness_index_ =
      nullptr;
  MapEditor::Services::Selection::SelectionService selection_;
  MapEditor::Domain::History::HistoryManager history_;
  bool modified_ = false;
  uint64_t epoch_ = 1;
  size_t notify_calls_ = 0;
  std::vector<MapEditor::Domain::Position> last_mutated_;
};

struct PropertiesTestFixture {
  MapEditor::Services::ClientDataService cd;
  MapEditor::Brushes::BrushRegistry brushes;

  PropertiesTestFixture() {
    using namespace MapEditor::Domain;
    using namespace MapEditor::Brushes;
    auto add = [&](uint16_t sid, const char *name, auto &&cfg) {
      ItemType t;
      t.server_id = sid;
      t.client_id = sid;
      t.name = name;
      cfg(t);
      cd.getItemTypes().push_back(std::move(t));
    };

    add(100, "grass", [](ItemType &t) { t.group = ItemGroup::Ground; });
    add(1209, "wooden door", [](ItemType &t) {
      t.item_type = ItemTypeEnum::Door;
      t.flags = ItemFlag::Unpassable;
    });
    add(1210, "open wooden door", [](ItemType &t) {
      t.item_type = ItemTypeEnum::Door;
    });
    add(1387, "magic forcefield", [](ItemType &t) {
      t.item_type = ItemTypeEnum::Teleport;
    });
    add(1650, "wooden chair", [](ItemType &t) {
      t.flags = ItemFlag::Rotatable;
      t.rotateTo = 1651;
    });
    add(1651, "wooden chair east", [](ItemType &t) {
      t.flags = ItemFlag::Rotatable;
      t.rotateTo = 1650;
    });
    add(1987, "Bag", [](ItemType &t) {
      t.group = ItemGroup::Container;
      t.item_type = ItemTypeEnum::Container;
      t.flags = ItemFlag::Pickupable;
      t.volume = 8;
    });
    add(1988, "Backpack", [](ItemType &t) {
      t.group = ItemGroup::Container;
      t.item_type = ItemTypeEnum::Container;
      t.flags = ItemFlag::Pickupable;
      t.volume = 20;
    });
    add(2148, "Gold Coin",
        [](ItemType &t) { t.flags = ItemFlag::Stackable | ItemFlag::Pickupable; });
    add(2376, "Sword", [](ItemType &t) { t.flags = ItemFlag::Pickupable; });
    add(2597, "Letter", [](ItemType &t) {
      t.flags = ItemFlag::CanReadText | ItemFlag::CanWriteText | ItemFlag::Pickupable;
      t.maxTextLen = 16;
    });
    cd.rebuildItemIndexes();

    brushes.setClientDataService(&cd);
    auto wall = std::make_unique<WallBrush>("wood_wall", 1209, brushes);
    wall->addDoorItem(WallAlign::Horizontal,
                      DoorNode{.type = DoorType::Normal,
                               .alignment = WallAlign::Horizontal,
                               .items = {1209},
                               .isOpen = false,
                               .isLocked = false});
    wall->addDoorItem(WallAlign::Horizontal,
                      DoorNode{.type = DoorType::Normal,
                               .alignment = WallAlign::Horizontal,
                               .items = {1210},
                               .isOpen = true,
                               .isLocked = false});
    brushes.addBrush(std::move(wall));
  }

  std::unique_ptr<MapEditor::Domain::Item> makeItem(uint16_t sid,
                                                    uint16_t count = 1) const {
    auto it = std::make_unique<MapEditor::Domain::Item>(sid, count);
    it->setType(cd.getItemTypeByServerId(sid));
    return it;
  }
};

inline void sendKey(ImGuiKey key, bool down) {
  ImGui::GetIO().AddKeyEvent(key, down);
}

} // namespace PropertiesUiTestSupport
