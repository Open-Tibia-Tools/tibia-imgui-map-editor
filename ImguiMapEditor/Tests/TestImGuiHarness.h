#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Controllers/HotkeyController.h"
#include "Controllers/MapInputController.h"
#include "Domain/ItemType.h"
#include "Domain/SelectionSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Windows/IngameBoxWindow.h"
#include <imgui.h>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace TestHarness {

struct ScopedHeadlessImGui {
  std::string clipboard;
  MapEditor::UI::ImGuiContextData imgui_context_data{};
  ImGuiContext *prev = nullptr;
  ImGuiContext *ctx = nullptr;

  explicit ScopedHeadlessImGui(ImVec2 displaySize = ImVec2(800.0f, 600.0f)) {
    prev = ImGui::GetCurrentContext();
    ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    (void)MapEditor::UI::attachImGuiContextData(&imgui_context_data);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = displaySize;
    io.DeltaTime = 1.0f / 60.0f;
    ImGuiPlatformIO &pio = ImGui::GetPlatformIO();
    pio.Platform_ClipboardUserData = &clipboard;
    pio.Platform_GetClipboardTextFn = [](ImGuiContext *) -> const char * {
      const auto *buf = static_cast<const std::string *>(
          ImGui::GetPlatformIO().Platform_ClipboardUserData);
      return buf ? buf->c_str() : "";
    };
    pio.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
      if (auto *buf = static_cast<std::string *>(
              ImGui::GetPlatformIO().Platform_ClipboardUserData)) {
        buf->assign(text ? text : "");
      }
    };
    unsigned char *pixels = nullptr;
    int w = 0;
    int h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(MapEditor::UI::toImTextureId(0xFFFF0001ULL));
  }

  ~ScopedHeadlessImGui() {
    if (ctx) {
      ImGui::SetCurrentContext(ctx);
      (void)MapEditor::UI::detachImGuiContextData(&imgui_context_data);
      ImGui::GetPlatformIO().Platform_ClipboardUserData = nullptr;
      ImGui::DestroyContext(ctx);
    }
    ImGui::SetCurrentContext(prev);
  }

  ScopedHeadlessImGui(const ScopedHeadlessImGui &) = delete;
  ScopedHeadlessImGui &operator=(const ScopedHeadlessImGui &) = delete;
};

template <typename Fn> inline void runImGuiFrame(Fn &&fn) {
  ImGui::NewFrame();
  fn();
  ImGui::Render();
}

[[nodiscard]] inline MapEditor::AppLogic::CanvasModeCoordinator::SessionModeCallbacks
makeSessionModeCallbacks(MapEditor::AppLogic::MapTabManager &tabs) {
  return {
      .isPasting = [&tabs]() {
        const auto *s = tabs.getActiveSession();
        return s != nullptr && s->isPasting();
      },
      .cancelPaste = [&tabs]() {
        if (auto *s = tabs.getActiveSession()) {
          s->cancelPaste();
        }
      },
      .hasSelection = [&tabs]() {
        const auto *s = tabs.getActiveSession();
        return s != nullptr && !s->getSelectionService().isEmpty();
      },
      .clearSelection = [&tabs]() {
        if (auto *s = tabs.getActiveSession()) {
          s->getSelectionService().clear();
        }
      },
  };
}

struct CanvasTestHarness {
  MapEditor::Services::ClientDataService cd;
  MapEditor::Brushes::BrushRegistry reg;
  MapEditor::Brushes::GroundBrush *grass = nullptr;
  MapEditor::Brushes::GroundBrush *sand = nullptr;
  MapEditor::Brushes::DoodadBrush *chair = nullptr;
  MapEditor::AppLogic::MapTabManager tabs;
  MapEditor::Services::BrushSettingsService brushSettings;
  MapEditor::Services::Preview::BrushPreviewFactory previewFactory;
  MapEditor::Brushes::BrushController ctrl;
  MapEditor::AppLogic::CanvasModeCoordinator coord;
  MapEditor::Domain::SelectionSettings selSettings;
  MapEditor::Controllers::MapInputController input;
  MapEditor::Services::HotkeyRegistry hkReg;
  MapEditor::Services::ViewSettings viewSettings;
  MapEditor::UI::IngameBoxWindow ingameBox;
  MapEditor::AppLogic::HotkeyController hotkeys;

  CanvasTestHarness()
      : coord(ctrl, makeSessionModeCallbacks(tabs)), input(selSettings, &cd),
        hkReg(MapEditor::Services::HotkeyRegistry::createDefaults()),
        hotkeys(hkReg, viewSettings, nullptr, ingameBox, tabs) {
    using namespace MapEditor::Brushes;
    using namespace MapEditor::Domain;

    std::vector<ItemType> items;
    auto addType = [&](uint16_t sid, ItemGroup grp,
                       ItemFlag flags = ItemFlag::None, uint16_t rotTo = 0) {
      ItemType t;
      t.server_id = sid;
      t.client_id = sid;
      t.group = grp;
      t.flags = flags;
      t.rotateTo = rotTo;
      items.push_back(std::move(t));
    };
    addType(100, ItemGroup::Ground);
    addType(101, ItemGroup::Ground);
    addType(1650, ItemGroup::None, ItemFlag::Rotatable, 1651);
    addType(1651, ItemGroup::None, ItemFlag::Rotatable, 1650);
    cd.setItems(std::move(items));

    reg.setClientDataService(&cd);
    auto g1 = std::make_unique<GroundBrush>("cm_grass", 100, reg);
    g1->addGroundItem(100, 10);
    grass = g1.get();
    reg.addBrush(std::move(g1));

    auto g2 = std::make_unique<GroundBrush>("cm_sand", 101, reg);
    g2->addGroundItem(101, 10);
    sand = g2.get();
    reg.addBrush(std::move(g2));

    auto ch = std::make_unique<DoodadBrush>("cm_chair", 1650, reg, false);
    for (uint16_t id : {1650u, 1651u}) {
      DoodadAlternative alt;
      alt.addSingleItem({.itemId = id, .chance = 10});
      ch->addAlternative(std::move(alt));
    }
    chair = ch.get();
    reg.addBrush(std::move(ch));

    tabs.setClientData(&cd);
    {
      auto initMap = std::make_unique<MapEditor::Domain::ChunkedMap>();
      initMap->createNew(16, 16, 1098);
      tabs.openMap(std::move(initMap));
    }
    auto *s = tabs.getActiveSession();
    auto *m = s->getMap();
    auto *t1 = m->getOrCreateTile({3, 3, 7});
    t1->emplaceGround(100, cd.getItemTypeByServerId(100));
    t1->setGroundBrushId(reg.getBrushId(grass));
    auto item = std::make_unique<Item>(1650);
    item->setType(cd.getItemTypeByServerId(1650));
    item->setOwnerBrushId(reg.getBrushId(chair));
    t1->addItemDirect(std::move(item));

    auto *t2 = m->getOrCreateTile({6, 6, 7});
    t2->emplaceGround(101, cd.getItemTypeByServerId(101));
    t2->setGroundBrushId(reg.getBrushId(sand));

    brushSettings.setStandardSize(0);
    ctrl.initialize(m, &s->getHistoryManager(), &cd);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&brushSettings);
    ctrl.setPreviewFactory(&previewFactory);
    ctrl.setPreviewService(&s->getPreviewService());
    ctrl.setSelectionService(&s->getSelectionService());

    selSettings.use_pixel_perfect = false;
    input.setBrushController(&ctrl);
    input.setModeCoordinator(&coord);
    hotkeys.setBrushController(&ctrl);
    hotkeys.setModeCoordinator(&coord);
    hotkeys.setSelectionSettings(&selSettings);
  }

  MapEditor::AppLogic::EditorSession *session() {
    return tabs.getActiveSession();
  }
  MapEditor::Domain::ChunkedMap *map() { return session()->getMap(); }
  MapEditor::Services::Selection::SelectionService &sel() {
    return session()->getSelectionService();
  }
};

} // namespace TestHarness
