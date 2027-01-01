#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "Domain/ItemFactory.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Selection/SelectionService.h"
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace PropertiesServiceTestSupport {

inline void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

class MockDocumentSession final : public MapEditor::Core::IMapDocumentView,
                                  public MapEditor::Core::ISessionHistoryView {
public:
  explicit MockDocumentSession(
      MapEditor::Domain::ChunkedMap &map,
      MapEditor::Services::ClientDataService *client = nullptr)
      : map_(map), client_(client) {}

  MapEditor::Domain::ChunkedMap *getMap() override { return &map_; }
  const MapEditor::Domain::ChunkedMap *getMap() const override { return &map_; }
  const MapEditor::Services::ClientDataService *getClientData() const override {
    return client_;
  }
  const MapEditor::Services::ViewSettings *
  getViewSettings() const noexcept override {
    return nullptr;
  }
  MapEditor::Brushes::BrushSystem *
  getBrushSystem() const noexcept override {
    return nullptr;
  }
  void setModified(bool m) override {
    if (m) ++epoch_;
    modified_ = m;
  }
  uint64_t getMapMutationEpoch() const noexcept override { return epoch_; }
  void notifyTilesMutatedRange(const MapEditor::Domain::Position *data,
                               size_t count) override {
    const std::span<const MapEditor::Domain::Position> positions(data, count);
    ++notify_calls_;
    ++epoch_;
    last_mutated_.assign(positions.begin(), positions.end());
    if (uniqueness_index_ && uniqueness_index_->isBuilt() &&
        !positions.empty()) {
      uniqueness_index_->onTilesMutated(map_, positions);
    }
  }

  MapEditor::Services::Selection::SelectionService &
  getSelectionService() override {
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
  size_t notifyCalls() const noexcept { return notify_calls_; }
  const std::vector<MapEditor::Domain::Position> &
  lastMutated() const noexcept {
    return last_mutated_;
  }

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

struct PropertyServiceCatalog {
  MapEditor::Domain::ItemDefinitionStore store;

  PropertyServiceCatalog() {
    using namespace MapEditor::Domain;
    std::vector<ItemType> items;
    auto reg = [&](uint16_t sid, const char *name, auto &&cfg) {
      ItemType t{};
      t.server_id = sid;
      t.client_id = sid;
      t.name = name;
      cfg(t);
      items.push_back(std::move(t));
    };

    reg(100, "grass", [](ItemType &t) { t.group = ItemGroup::Ground; });
    reg(101, "grass border", [](ItemType &t) {
      t.flags = ItemFlag::AlwaysOnBottom;
      t.always_on_top_order = 1;
    });
    reg(102, "blocking rock",
        [](ItemType &t) { t.flags = ItemFlag::Unpassable; });
    reg(103, "arch top", [](ItemType &t) { t.flags = ItemFlag::OnTop; });
    reg(200, "gold coin", [](ItemType &t) {
      t.flags = ItemFlag::Stackable | ItemFlag::Pickupable;
    });
    reg(201, "sd rune", [](ItemType &t) {
      t.flags = ItemFlag::ClientCharges | ItemFlag::Pickupable;
      t.charges = 3;
    });
    reg(202, "exercise wand", [](ItemType &t) {
      t.flags = ItemFlag::ClientCharges | ItemFlag::Pickupable;
      t.extra_chargeable = true;
    });
    reg(203, "splash", [](ItemType &t) {
      t.group = ItemGroup::Splash;
      t.flags = ItemFlag::Stackable;
    });
    reg(204, "vial", [](ItemType &t) {
      t.group = ItemGroup::Fluid;
      t.flags = ItemFlag::Pickupable;
    });
    reg(300, "depot chest", [](ItemType &t) {
      t.item_type = ItemTypeEnum::Depot;
      t.volume = 30;
    });
    reg(301, "backpack", [](ItemType &t) {
      t.item_type = ItemTypeEnum::Container;
      t.flags = ItemFlag::Pickupable;
      t.volume = 4;
    });
    reg(302, "small bag", [](ItemType &t) {
      t.item_type = ItemTypeEnum::Container;
      t.flags = ItemFlag::Pickupable;
      t.volume = 2;
    });
    reg(400, "book", [](ItemType &t) {
      t.flags = ItemFlag::CanReadText | ItemFlag::CanWriteText |
                ItemFlag::Pickupable;
      t.maxTextLen = 10;
    });
    reg(401, "scroll", [](ItemType &t) {
      t.flags = ItemFlag::CanReadText | ItemFlag::WriteOnce;
      t.maxTextLen = 64;
    });
    reg(402, "sign", [](ItemType &t) { t.flags = ItemFlag::CanReadText; });
    reg(500, "magic forcefield",
        [](ItemType &t) { t.item_type = ItemTypeEnum::Teleport; });
    reg(600, "podium", [](ItemType &t) { t.item_type = ItemTypeEnum::Podium; });
    reg(700, "soulcutter", [](ItemType &t) {
      t.weapon_type = WeaponType::Sword;
      t.flags = ItemFlag::Pickupable;
      t.classification = 4;
    });
    reg(800, "wooden door",
        [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    reg(801, "open wooden door",
        [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    reg(802, "archway", [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    reg(803, "window", [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    reg(804, "hatch window",
        [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    reg(900, "chair n", [](ItemType &t) {
      t.flags = ItemFlag::Rotatable;
      t.rotateTo = 901;
    });
    reg(901, "chair e", [](ItemType &t) {
      t.flags = ItemFlag::Rotatable;
      t.rotateTo = 902;
    });
    reg(902, "chair s", [](ItemType &t) {
      t.flags = ItemFlag::Rotatable;
      t.rotateTo = 900;
    });
    reg(910, "self rot", [](ItemType &t) {
      t.flags = ItemFlag::Rotatable;
      t.rotateTo = 910;
    });
    reg(34082, "soulcutter proto", [](ItemType &t) {
      t.weapon_type = WeaponType::Sword;
      t.flags = ItemFlag::Pickupable;
      t.classification = 4;
    });
    store.setItems(std::move(items));
  }

  std::unique_ptr<MapEditor::Domain::Item> makeItem(uint16_t sid) const {
    return MapEditor::Domain::ItemFactory::create(
        sid, store.getItemTypeByServerId(sid));
  }
};

} // namespace PropertiesServiceTestSupport
