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
#include <imgui_internal.h>
#include <memory>
#include <optional>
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
  const MapEditor::Services::ClientDataService *getClientData() const override {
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
  void notifyTilesMutatedRange(const MapEditor::Domain::Position *data,
                               size_t count) override {
    const std::span<const MapEditor::Domain::Position> positions(data, count);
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
      modified_ = !history_.isAtSavePoint();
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
      modified_ = !history_.isAtSavePoint();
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
    std::vector<ItemType> items;
    auto add = [&](uint16_t sid, const char *name, auto &&cfg) {
      ItemType t;
      t.server_id = sid;
      t.client_id = sid;
      t.name = name;
      cfg(t);
      items.push_back(std::move(t));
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
    cd.setItems(std::move(items));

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

  void addItemTypeIfMissing(MapEditor::Domain::ItemType type) {
    if (!cd.getItemTypeByServerId(type.server_id)) {
      cd.getMutableItemDefinitionStore().upsertItem(std::move(type));
    }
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

[[nodiscard]] inline ImGuiWindow *
findWindowContaining(std::string_view needle) noexcept {
  ImGuiContext *g = ImGui::GetCurrentContext();
  if (!g) {
    return nullptr;
  }
  for (ImGuiWindow *w : g->Windows) {
    if (w && w->Name &&
        std::string_view(w->Name).find(needle) != std::string_view::npos) {
      return w;
    }
  }
  return nullptr;
}

[[nodiscard]] inline ImGuiWindow *
findWindowByLeaf(std::string_view needle) noexcept {
  ImGuiContext *g = ImGui::GetCurrentContext();
  if (!g) {
    return nullptr;
  }
  for (ImGuiWindow *w : g->Windows) {
    if (!w || !w->Name) {
      continue;
    }
    const std::string_view name(w->Name);
    const size_t slash = name.rfind('/');
    const std::string_view leaf =
        (slash != std::string_view::npos) ? name.substr(slash + 1u) : name;
    if (leaf.find(needle) != std::string_view::npos) {
      return w;
    }
  }
  return nullptr;
}

[[nodiscard]] inline bool isTooltipActiveThisFrame() noexcept {
  ImGuiContext *g = ImGui::GetCurrentContext();
  if (!g) {
    return false;
  }
  for (ImGuiWindow *w : g->Windows) {
    if (w && (w->Flags & ImGuiWindowFlags_Tooltip) != 0 &&
        w->LastFrameActive == g->FrameCount) {
      return true;
    }
  }
  return false;
}

template <typename StepFn>
inline void pressKey(StepFn &&step, ImGuiKey key) {
  sendKey(key, true);
  step();
  sendKey(key, false);
  step();
}

template <typename StepFn>
inline void tapPopupButton(StepFn &&step, int right_steps) {
  pressKey(step, ImGuiKey_LeftArrow);
  pressKey(step, ImGuiKey_LeftArrow);
  for (int i = 0; i < right_steps; ++i) {
    pressKey(step, ImGuiKey_RightArrow);
  }
  pressKey(step, ImGuiKey_Space);
}

template <typename StepFn>
inline void clickScreenPos(StepFn &&step, float x, float y) {
  ImGuiIO &io = ImGui::GetIO();
  io.AddMousePosEvent(x, y);
  step();
  io.AddMouseButtonEvent(0, true);
  step();
  io.AddMouseButtonEvent(0, false);
  step();
}

template <typename StepFn>
inline void doubleClickScreenPos(StepFn &&step, float x, float y) {
  ImGuiIO &io = ImGui::GetIO();
  io.AddMousePosEvent(x, y);
  step();
  io.AddMouseButtonEvent(0, true);
  step();
  io.AddMouseButtonEvent(0, false);
  step();
  io.AddMouseButtonEvent(0, true);
  step();
  io.AddMouseButtonEvent(0, false);
  step();
}

template <typename StepFn>
[[nodiscard]] inline ImGuiWindow *openContextPopupAt(StepFn &&step, float x,
                                                     float y) {
  ImGuiIO &io = ImGui::GetIO();
  io.AddMousePosEvent(x, y);
  step();
  io.AddMouseButtonEvent(1, true);
  step();
  io.AddMouseButtonEvent(1, false);
  step();
  ImGuiContext *g = ImGui::GetCurrentContext();
  return (g && !g->OpenPopupStack.empty()) ? g->OpenPopupStack.back().Window
                                           : nullptr;
}

template <typename StepFn>
inline void clickPopupAtY(StepFn &&step, ImGuiWindow *popup, float y) {
  const float px = (popup->InnerRect.Min.x + popup->InnerRect.Max.x) * 0.5f;
  clickScreenPos(step, px, y);
}

[[nodiscard]] inline ImGuiWindow *activePopupWindow() noexcept {
  ImGuiContext *g = ImGui::GetCurrentContext();
  return (g && !g->OpenPopupStack.empty()) ? g->OpenPopupStack.back().Window
                                           : nullptr;
}

[[nodiscard]] inline std::string_view activePopupTitle() noexcept {
  ImGuiWindow *popup = activePopupWindow();
  return (popup && popup->Name) ? std::string_view(popup->Name)
                                : std::string_view{};
}

[[nodiscard]] inline ImGuiID findTabItemId(ImGuiWindow *win,
                                           int tab_index) noexcept {
  ImGuiContext *g = ImGui::GetCurrentContext();
  if (!g || !win || tab_index < 0) return 0;
  for (int n = 0; n < g->TabBars.GetMapSize(); ++n) {
    if (ImGuiTabBar *bar = g->TabBars.TryGetMapData(n);
        bar && bar->Window == win && tab_index < bar->Tabs.Size) {
      return bar->Tabs[tab_index].ID;
    }
  }
  return 0;
}

template <typename StepFn>
inline void activateItem(ImGuiWindow *win, ImGuiID id, StepFn &&step) {
  require(win != nullptr, "activateItem: target window must exist");
  ImGui::FocusWindow(win);
  ImGui::ActivateItemByID(id);
  step();
  ImGui::ClearActiveID();
  step();
}

template <typename StepFn>
inline void ensureCollapsingHeaderOpen(ImGuiWindow *win, ImGuiID id,
                                       StepFn &&step) {
  require(win != nullptr, "ensureCollapsingHeaderOpen: target window must exist");
  if (win->StateStorage.GetInt(id, 0) == 0) {
    activateItem(win, id, step);
  }
}

template <typename StepFn>
inline void setInputTextValue(ImGuiWindow *win, ImGuiID id, const char *text,
                              StepFn &&step) {
  require(win != nullptr, "setInputTextValue: target window must exist");
  ImGui::FocusWindow(win);
  ImGui::ActivateItemByID(id);
  step(); // Activates InputText (ActiveIdIsJustActivated = true)
  step(); // Warm-up frame so InputText registers Ctrl+A shortcut routing
  ImGuiIO &io = ImGui::GetIO();
  io.AddKeyEvent(ImGuiMod_Ctrl, true);
  io.AddKeyEvent(ImGuiKey_A, true);
  step();
  io.AddKeyEvent(ImGuiKey_A, false);
  io.AddKeyEvent(ImGuiMod_Ctrl, false);
  step();
  io.AddInputCharactersUTF8(text);
  step();
  ImGui::ClearActiveID();
  step();
}

template <typename StepFn>
inline void selectComboOption(ImGuiWindow *win, ImGuiID combo_id,
                              const char *option_label,
                              std::optional<int> push_idx, StepFn &&step) {
  require(win != nullptr, "selectComboOption: target window must exist");
  ImGui::FocusWindow(win);
  ImGui::ActivateItemByID(combo_id);
  step();
  ImGui::ClearActiveID();
  ImGuiWindow *popup = activePopupWindow();
  require(popup != nullptr, "selectComboOption: combo popup must open");
  const ImGuiID item_id =
      push_idx.has_value()
          ? ImHashStr(option_label, 0, popup->GetID(*push_idx))
          : popup->GetID(option_label);
  activateItem(popup, item_id, step);
}

} // namespace PropertiesUiTestSupport
