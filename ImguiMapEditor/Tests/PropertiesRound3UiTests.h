#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MinimapColorTable.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Services/Properties/PropertyTypes.h"
#include "Tests/PropertiesRound3BUiTests.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Map/MapViewCamera.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include <algorithm>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <optional>
#include <string_view>

namespace PropertiesRound3UiTests {

inline void runAll(PropertiesUiTestSupport::PropertiesTestFixture &fx) {
  using namespace MapEditor;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Presentation;
  using namespace MapEditor::Services::Properties;
  using namespace MapEditor::UI;
  using namespace MapEditor::UI::Properties;
  using PropertiesUiTestSupport::MockDocumentSession;
  using PropertiesUiTestSupport::require;
  using TestHarness::runImGuiFrame;

  ChunkedMap r3_map;
  r3_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession r3_doc(r3_map, &fx.cd);
  if (auto *grass_t = const_cast<ItemType *>(fx.cd.getItemTypeByServerId(100))) {
    grass_t->minimap_color = 24;
  }

  const Position sp_pos{20, 20, 7};
  const Position c1_pos{21, 20, 7};
  const Position c2_pos{20, 22, 7};
  Tile *sp_tile = r3_map.getOrCreateTile(sp_pos);
  sp_tile->setGround(fx.makeItem(100));
  sp_tile->setSpawn(std::make_unique<Spawn>(sp_pos, 3));
  Tile *c1_tile = r3_map.getOrCreateTile(c1_pos);
  c1_tile->setGround(fx.makeItem(100));
  c1_tile->setCreature(std::make_unique<Creature>("Amazon", 60, 2, false));
  Tile *c2_tile = r3_map.getOrCreateTile(c2_pos);
  c2_tile->setGround(fx.makeItem(100));
  c2_tile->setCreature(std::make_unique<Creature>("Sam", 75, 1, true));

  EntityPropertiesWindow r3_win;
  ConfirmationDialog r3_confirm;
  EntityPropertiesController r3_ctrl;
  std::optional<Position> jumped_pos;
  auto r3Open = [&](PropertyTarget t) {
    return r3_ctrl.openForTarget(
        t, {.window = &r3_win, .confirm_dialog = &r3_confirm, .map = &r3_map,
            .client_data = &fx.cd, .brushes = &fx.brushes, .session_id = 91,
            .map_mutation_epoch = r3_doc.getMapMutationEpoch(),
            .show_notifications = false});
  };
  auto r3Proc = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &r3_win, .confirm_dialog = &r3_confirm, .document = &r3_doc,
        .history = &r3_doc, .client_data = &fx.cd, .brushes = &fx.brushes,
        .active_session_id = 91,
        .on_jump_to_pos = [&](const Position &p) { jumped_pos = p; },
        .show_notifications = false};
  };

  auto findWin = [](std::string_view needle) -> ImGuiWindow * {
    ImGuiContext *g = ImGui::GetCurrentContext();
    if (!g) return nullptr;
    for (ImGuiWindow *w : g->Windows) {
      if (w && w->Name &&
          std::string_view(w->Name).find(needle) != std::string_view::npos) {
        return w;
      }
    }
    return nullptr;
  };

  ImGuiIO &io = ImGui::GetIO();
  auto clickAt = [&](float x, float y) {
    io.AddMousePosEvent(x, y);
    runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
    io.AddMouseButtonEvent(0, true);
    runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
    io.AddMouseButtonEvent(0, false);
    runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  };

  // 1. Spawn 2-column creature click -> on_jump_to_pos, batch update, Cancel rollback
  require(r3Open({PropertyTargetKind::Spawn, sp_pos,
                  sp_tile->getSpawn()->getInstanceId()}),
          "Round3A: open Spawn Properties");
  require(r3_ctrl.getSpawnEdit().creature_edits.size() == 2u &&
              r3_ctrl.getSpawnEdit().creature_edits[0].name == "Amazon" &&
              r3_ctrl.getSpawnEdit().creature_edits[1].name == "Sam",
          "Round3A: Spawn controller must populate sorted creature_edits");

  ApplyDocumentDarkTheme();
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  ApplyDocumentLightTheme();
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });

  ImGuiWindow *scroll_win = findWin("##SpawnCreaturesScroll");
  require(scroll_win != nullptr,
          "Round3A: Spawn 2-col ##SpawnCreaturesScroll child must exist");
  jumped_pos.reset();
  clickAt(scroll_win->InnerRect.Min.x + 40.0f,
          scroll_win->DC.CursorStartPos.y + 16.0f);
  require(jumped_pos == c1_pos && r3_ctrl.isOpen(),
          "Round3A: clicking creature row must call on_jump_to_pos while keeping window open");

  ImGuiWindow *panel_win = findWin("##EntityPropsSpawnCreatures");
  require(panel_win != nullptr,
          "Round3A: Spawn 2-col ##EntityPropsSpawnCreatures child must exist");
  r3_win.setBatchSpawnTime(140);
  const float btn_x = panel_win->InnerRect.Max.x - 40.0f;
  const float btn_y =
      panel_win->DC.CursorStartPos.y + ImGui::GetTextLineHeight() + 18.0f;
  clickAt(btn_x, btn_y);
  require(r3_ctrl.getSpawnEdit().creature_edits[0].spawn_time == 140 &&
              r3_ctrl.getSpawnEdit().creature_edits[1].spawn_time == 140 &&
              c1_tile->getCreature()->spawn_time == 60 &&
              c2_tile->getCreature()->spawn_time == 75,
          "Round3A: 'Change all spawn time' must buffer updates on all entries without mutating map");

  r3_ctrl.handleWindowAction({.cancel_requested = true}, r3Proc());
  require(!r3_ctrl.isOpen() && !r3_doc.canUndo() &&
              c1_tile->getCreature()->spawn_time == 60 &&
              c2_tile->getCreature()->spawn_time == 75,
          "Round3A: Cancel must discard buffered batch spawn time edits with zero map changes");

  // Reopen, commit batch + radius atomically, verify 1-step Undo
  require(r3Open({PropertyTargetKind::Spawn, sp_pos,
                  sp_tile->getSpawn()->getInstanceId()}),
          "Round3A: reopen Spawn Properties for commit");
  r3_ctrl.getSpawnEditMutable().radius = 5;
  r3_ctrl.getSpawnEditMutable().creature_edits[0].spawn_time = 110;
  r3_ctrl.getSpawnEditMutable().creature_edits[1].spawn_time = 110;
  r3_ctrl.handleWindowAction({.commit_requested = true}, r3Proc());
  require(!r3_ctrl.isOpen() && sp_tile->getSpawn()->radius == 5 &&
              c1_tile->getCreature()->spawn_time == 110 &&
              c2_tile->getCreature()->spawn_time == 110,
          "Round3A: Spawn OK must commit radius + creature times atomically");
  require(!r3_doc.undo().empty() && sp_tile->getSpawn()->radius == 3 &&
              c1_tile->getCreature()->spawn_time == 60 &&
              c2_tile->getCreature()->spawn_time == 75,
          "Round3A: 1-step Undo must revert Spawn UI commit");

  // 2. Teleport 15x11 Game + Minimap tabs + Pick/Go-To actions + Pick Overlay
  const Position tp_pos{15, 15, 7};
  const Position tp_dest{20, 20, 7};
  Tile *tp_tile = r3_map.getOrCreateTile(tp_pos);
  tp_tile->setGround(fx.makeItem(100));
  auto tp_item = fx.makeItem(1387);
  tp_item->setTeleportDestination(tp_dest);
  tp_tile->addItem(std::move(tp_item));

  require(r3Open({PropertyTargetKind::Item, tp_pos,
                  tp_tile->getItem(0)->getInstanceId()}),
          "Round3A: open Teleport Properties");
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  require(r3_win.getTeleportPreviewTab() == TeleportPreviewTab::Game,
          "Round3A: Teleport must open on Game tab");

  r3_win.setTeleportPreviewTab(TeleportPreviewTab::Minimap);
  // Dear ImGui applies ImGuiTabItemFlags_SetSelected on the subsequent frame.
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  require(r3_win.getTeleportPreviewTab() == TeleportPreviewTab::Minimap,
          "Round3A: Teleport Minimap tab must render cleanly in headless ImGui");

  // Standalone TeleportPreviewWidget cache, pixel colors, click-to-recenter & buttons
  TeleportPreviewState tp_state;
  tp_state.selectTab(TeleportPreviewTab::Minimap);
  for (int f = 0; f < 2; ++f) {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowSize(ImVec2(530.0f, 500.0f));
      ImGui::Begin("##TpPreviewUnit");
      (void)renderTeleportPreview(
          tp_dest, {.map = &r3_map, .client_data = &fx.cd, .state = &tp_state});
      (void)renderTeleportActionButtons(true, true, nullptr);
      ImGui::End();
    });
  }
  uint8_t exp_r = 0, exp_g = 0, exp_b = 0;
  MinimapColorTable::getRGB(24, exp_r, exp_g, exp_b);
  const size_t center_off = (44u * 120u + 60u) * 4u;
  require(tp_state.active_tab == TeleportPreviewTab::Minimap &&
              tp_state.cache_valid &&
              tp_state.rgba_pixels.size() == 120u * 88u * 4u &&
              tp_state.rgba_pixels[center_off + 0u] == exp_r &&
              tp_state.rgba_pixels[center_off + 1u] == exp_g &&
              tp_state.rgba_pixels[center_off + 2u] == exp_b &&
              tp_state.rgba_pixels[center_off + 3u] == 255u,
          "Round3A: Minimap preview must sample ChunkedMap via MinimapColorTable into 120x88 RGBA");

  // Real click on rendered Pick from map & Go to destination buttons
  TeleportActionButtonsResult clicked_btns{};
  ImVec2 pick_center{};
  ImVec2 goto_center{};
  runImGuiFrame([&]() {
    ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f));
    ImGui::SetNextWindowSize(ImVec2(520.0f, 120.0f));
    ImGui::Begin("##TpBtnsUnit");
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float w = std::min(480.0f, ImGui::GetContentRegionAvail().x);
    const float h = ImGui::GetFrameHeight();
    pick_center = ImVec2(start.x + w * 0.25f, start.y + h * 0.5f);
    goto_center = ImVec2(start.x + w * 0.75f, start.y + h * 0.5f);
    (void)renderTeleportActionButtons(false, true, nullptr);
    ImGui::End();
  });
  auto clickBtn = [&](ImVec2 p) {
    TeleportActionButtonsResult out{};
    io.AddMousePosEvent(p.x, p.y);
    runImGuiFrame([&]() {
      ImGui::Begin("##TpBtnsUnit");
      (void)renderTeleportActionButtons(false, true, nullptr);
      ImGui::End();
    });
    io.AddMouseButtonEvent(0, true);
    runImGuiFrame([&]() {
      ImGui::Begin("##TpBtnsUnit");
      out = renderTeleportActionButtons(false, true, nullptr);
      ImGui::End();
    });
    io.AddMouseButtonEvent(0, false);
    runImGuiFrame([&]() {
      ImGui::Begin("##TpBtnsUnit");
      const auto r = renderTeleportActionButtons(false, true, nullptr);
      out.pick_on_map |= r.pick_on_map;
      out.go_to_destination |= r.go_to_destination;
      ImGui::End();
    });
    return out;
  };
  clicked_btns = clickBtn(pick_center);
  require(clicked_btns.pick_on_map && !clicked_btns.go_to_destination,
          "Round3A: clicking 'Pick from map' button must trigger pick_on_map");
  clicked_btns = clickBtn(goto_center);
  require(clicked_btns.go_to_destination && !clicked_btns.pick_on_map,
          "Round3A: clicking 'Go to destination' button must trigger go_to_destination");

  // Pick from map toggle & Go to destination action
  r3_ctrl.handleWindowAction({.pick_teleport_on_map = true}, r3Proc());
  require(r3_ctrl.isPickingTeleportDestination(),
          "Round3A: Pick from map must enable picking state");
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  r3_ctrl.handleWindowAction({.pick_teleport_on_map = true}, r3Proc());
  require(!r3_ctrl.isPickingTeleportDestination(),
          "Round3A: clicking Pick from map while active must toggle/cancel picking");
  jumped_pos.reset();
  r3_ctrl.handleWindowAction({.go_to_teleport = true}, r3Proc());
  require(jumped_pos == tp_dest && r3_ctrl.isOpen(),
          "Round3A: Go to destination must center camera while keeping window open");
  r3_ctrl.cancel(&r3_win, &r3_confirm);

  // TeleportPickOverlay via OverlayManager renders cleanly without GL/errors
  OverlayManager overlays;
  MapViewCamera cam;
  cam.setViewport(glm::vec2(0.0f, 0.0f), glm::vec2(800.0f, 600.0f));
  cam.centerOnTile(tp_dest);
  runImGuiFrame([&]() {
    ImGui::Begin("##OverlaySmoke");
    overlays.renderTeleportPickOverlay(
        {.drawList = ImGui::GetWindowDrawList(),
         .camera = &cam,
         .map = &r3_map,
         .mousePos = glm::vec2(400.0f, 300.0f)});
    overlays.renderTeleportPickOverlay(
        {.drawList = ImGui::GetWindowDrawList(),
         .camera = &cam,
         .map = &r3_map,
         .mousePos = glm::vec2(-5000.0f, -5000.0f)});
    ImGui::End();
  });

  PropertiesRound3BUiTests::runAll(fx);
}

} // namespace PropertiesRound3UiTests
