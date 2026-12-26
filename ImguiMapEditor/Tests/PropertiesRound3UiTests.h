#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Core/TeleportPreviewTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Outfit.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include "Tests/PropertiesRound3BUiTests.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Map/MapViewCamera.h"
#include "UI/Widgets/Properties/CreatureSpawnSections.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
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
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Presentation;
  using namespace MapEditor::Services::Properties;
  using namespace MapEditor::UI;
  using namespace MapEditor::UI::Properties;
  using PropertiesUiTestSupport::MockDocumentSession;
  using PropertiesUiTestSupport::require;
  using PropertiesUiTestSupport::sendKey;
  using TestHarness::runImGuiFrame;

  ChunkedMap r3_map;
  r3_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession r3_doc(r3_map, &fx.cd);
  if (auto *grass_t = const_cast<ItemType *>(fx.cd.getItemTypeByServerId(100))) {
    grass_t->minimap_color = 24;
  }

  BrushRegistry r3_brushes;
  r3_brushes.setClientDataService(&fx.cd);
  IBrush *amazon_brush =
      r3_brushes.upsertCreatureBrush("Amazon", Outfit{}, false);
  require(amazon_brush != nullptr, "WaveA: Amazon creature brush registered");
  BrushController r3_brush_ctrl;
  r3_brush_ctrl.setBrushRegistry(&r3_brushes);
  r3_brush_ctrl.initialize(&r3_map, &r3_doc.getHistoryManager(), &fx.cd);
  AppLogic::CanvasModeCoordinator r3_mode_coord(r3_brush_ctrl, {});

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
  const MapContextActionDispatcher::Context r3_dispatch_ctx{
      .document = &r3_doc,
      .history = &r3_doc,
      .session_id = 91,
      .client_data = &fx.cd,
      .brush_controller = &r3_brush_ctrl,
      .brush_registry = &r3_brushes,
      .mode_coordinator = &r3_mode_coord,
      .on_jump_to_pos = [&](const Position &p) { jumped_pos = p; },
      .show_notifications = false,
  };
  auto r3Open = [&](PropertyTarget t) {
    return r3_ctrl.openForTarget(
        t, {.window = &r3_win, .confirm_dialog = &r3_confirm, .map = &r3_map,
            .client_data = &fx.cd, .brushes = &r3_brushes, .session_id = 91,
            .map_mutation_epoch = r3_doc.getMapMutationEpoch(),
            .show_notifications = false});
  };
  auto r3Proc = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &r3_win, .confirm_dialog = &r3_confirm, .document = &r3_doc,
        .history = &r3_doc, .client_data = &fx.cd, .brushes = &r3_brushes,
        .brush_controller = &r3_brush_ctrl, .active_session_id = 91,
        .on_jump_to_pos = [&](const Position &p) { jumped_pos = p; },
        .on_context_action =
            [&](const MapContextAction &act) {
              return MapContextActionDispatcher::dispatch(act, r3_dispatch_ctx);
            },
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
  auto openPopupAt = [&](float x, float y) -> ImGuiWindow * {
    io.AddMousePosEvent(x, y);
    runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
    io.AddMouseButtonEvent(1, true);
    runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
    io.AddMouseButtonEvent(1, false);
    runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
    ImGuiContext *g = ImGui::GetCurrentContext();
    return (g && !g->OpenPopupStack.empty()) ? g->OpenPopupStack.back().Window
                                             : nullptr;
  };
  auto clickPopupY = [&](ImGuiWindow *popup, float y) {
    const float px = (popup->InnerRect.Min.x + popup->InnerRect.Max.x) * 0.5f;
    io.AddMousePosEvent(px, y);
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

  // Wave A #5: Inline Trash button toggles mark/restore & skips batch update
  const float trash_x = scroll_win->InnerRect.Max.x - 12.0f;
  const float row0_y = scroll_win->DC.CursorStartPos.y + 18.0f;
  clickAt(trash_x, row0_y);
  require(r3_ctrl.getSpawnEdit().creature_edits[0].marked_for_delete &&
              !r3_ctrl.getSpawnEdit().creature_edits[1].marked_for_delete &&
              c1_tile->hasCreature(),
          "WaveA #5: inline Trash button must mark creature for deferred delete without mutating map");

  ImGuiWindow *panel_win = findWin("##EntityPropsSpawnCreatures");
  require(panel_win != nullptr,
          "Round3A: Spawn 2-col ##EntityPropsSpawnCreatures child must exist");
  r3_win.setBatchSpawnTime(140);
  const float btn_x = panel_win->InnerRect.Max.x - 40.0f;
  const float btn_y =
      panel_win->DC.CursorStartPos.y + ImGui::GetTextLineHeight() + 18.0f;
  clickAt(btn_x, btn_y);
  require(r3_ctrl.getSpawnEdit().creature_edits[0].spawn_time == 60 &&
              r3_ctrl.getSpawnEdit().creature_edits[1].spawn_time == 140 &&
              c2_tile->getCreature()->spawn_time == 75,
          "WaveA #5: 'Change all spawn time' must skip marked_for_delete entries");

  // Restore button toggles marked_for_delete back off, then Cancel rolls back everything
  clickAt(trash_x, row0_y);
  require(!r3_ctrl.getSpawnEdit().creature_edits[0].marked_for_delete,
          "WaveA #5: clicking Restore button must unmark creature");
  clickAt(btn_x, btn_y);
  require(r3_ctrl.getSpawnEdit().creature_edits[0].spawn_time == 140 &&
              r3_ctrl.getSpawnEdit().creature_edits[1].spawn_time == 140,
          "Round3A: 'Change all spawn time' updates all active entries");
  r3_ctrl.getSpawnEditMutable().creature_edits[0].marked_for_delete = true;
  r3_ctrl.handleWindowAction({.cancel_requested = true}, r3Proc());
  require(!r3_ctrl.isOpen() && !r3_doc.canUndo() && c1_tile->hasCreature() &&
              c1_tile->getCreature()->spawn_time == 60 &&
              c2_tile->getCreature()->spawn_time == 75,
          "WaveA #5: Cancel must discard deferred delete + batch edits with zero map changes");

  // Wave A #5: 6-item per-creature RMB context menu + unsaved-edits guard
  require(r3Open({PropertyTargetKind::Spawn, sp_pos,
                  sp_tile->getSpawn()->getInstanceId()}),
          "WaveA #5: reopen Spawn Properties for RMB tests");
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  scroll_win = findWin("##SpawnCreaturesScroll");
  require(scroll_win != nullptr, "WaveA #5: scroll window ready");
  const float row0_x = scroll_win->InnerRect.Min.x + 40.0f;
  const float menu_item_h =
      ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;

  // RMB -> Center on Map (2nd item)
  jumped_pos.reset();
  ImGuiWindow *cr_menu = openPopupAt(row0_x, scroll_win->DC.CursorStartPos.y + 18.0f);
  require(cr_menu != nullptr, "WaveA #5: RMB on creature row must open context popup");
  clickPopupY(cr_menu, cr_menu->DC.CursorStartPos.y + menu_item_h * 1.5f);
  require(jumped_pos == c1_pos, "WaveA #5: RMB Center on Map must jump to creature");

  // RMB -> Select Creature Brush (3rd item)
  cr_menu = openPopupAt(row0_x, scroll_win->DC.CursorStartPos.y + 18.0f);
  require(cr_menu != nullptr, "WaveA #5: reopen RMB for Select Creature Brush");
  clickPopupY(cr_menu, cr_menu->DC.CursorStartPos.y + menu_item_h * 2.5f);
  require(r3_brush_ctrl.getCurrentBrush() == amazon_brush,
          "WaveA #5: RMB Select Creature Brush must activate matching CreatureBrush");

  // RMB -> Copy Name (4th item after sep)
  cr_menu = openPopupAt(row0_x, scroll_win->DC.CursorStartPos.y + 18.0f);
  require(cr_menu != nullptr, "WaveA #5: reopen RMB for Copy Name");
  clickPopupY(cr_menu, cr_menu->DC.CursorStartPos.y + menu_item_h * 3.5f + 8.0f);
  require(std::string_view(ImGui::GetClipboardText()) == "Amazon",
          "WaveA #5: RMB Copy Name must copy creature name");

  // RMB -> Copy Position (5th item after sep)
  cr_menu = openPopupAt(row0_x, scroll_win->DC.CursorStartPos.y + 18.0f);
  require(cr_menu != nullptr, "WaveA #5: reopen RMB for Copy Position");
  clickPopupY(cr_menu, cr_menu->DC.CursorStartPos.y + menu_item_h * 4.5f + 8.0f);
  require(std::string_view(ImGui::GetClipboardText()) == "21, 20, 7",
          "WaveA #5: RMB Copy Position must copy formatted position");

  // RMB -> Properties... while clean switches directly to Creature Properties without confirmation
  cr_menu = openPopupAt(row0_x, scroll_win->DC.CursorStartPos.y + 18.0f);
  require(cr_menu != nullptr, "WaveA #5: reopen RMB for clean Properties...");
  clickPopupY(cr_menu, cr_menu->DC.CursorStartPos.y + menu_item_h * 0.5f);
  require(r3_ctrl.isOpen() && !r3_confirm.isOpen() &&
              r3_ctrl.getTarget().kind == PropertyTargetKind::Creature &&
              r3_ctrl.getTarget().pos == c1_pos,
          "WaveA #5: clean RMB Properties... must switch directly to Creature Properties");

  // Unsaved-edits guard: Cancel (Esc), Discard & Open, and Save & Open
  require(r3Open({PropertyTargetKind::Spawn, sp_pos,
                  sp_tile->getSpawn()->getInstanceId()}),
          "WaveA #5: reopen Spawn Properties for unsaved-edits guard");
  r3_ctrl.getSpawnEditMutable().radius = 6;
  r3_ctrl.handleWindowAction(
      {.open_entity_properties = PropertyTarget{
           PropertyTargetKind::Creature, c1_pos,
           c1_tile->getCreature()->getInstanceId()}},
      r3Proc());
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  require(r3_confirm.isOpen() && r3_confirm.getConfirmLabel() == "Save & Open" &&
              r3_confirm.getExtraActionLabel() == "Discard & Open" &&
              r3_confirm.getCancelLabel() == "Cancel",
          "WaveA #5: unsaved Spawn edits must open Pattern A [Save & Open] [Discard & Open] [Cancel]");

  // Cancel via Esc keeps Spawn Properties open with radius=6 intact
  sendKey(ImGuiKey_Escape, true);
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  sendKey(ImGuiKey_Escape, false);
  require(!r3_confirm.isOpen() && r3_ctrl.isOpen() &&
              r3_ctrl.getTarget().kind == PropertyTargetKind::Spawn &&
              r3_ctrl.getSpawnEdit().radius == 6 && sp_tile->getSpawn()->radius == 3,
          "WaveA #5: Cancelling unsaved guard must keep Spawn Properties open with edits intact");

  // Discard & Open (middle ExtraAction button) discards radius=6 and opens Creature Properties
  auto tapNav = [&](ImGuiKey key) {
    sendKey(key, true);
    runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
    sendKey(key, false);
    runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  };
  r3_ctrl.handleWindowAction(
      {.open_entity_properties = PropertyTarget{
           PropertyTargetKind::Creature, c1_pos,
           c1_tile->getCreature()->getInstanceId()}},
      r3Proc());
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  tapNav(ImGuiKey_Tab);
  tapNav(ImGuiKey_Tab);
  sendKey(ImGuiKey_Space, true);
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  sendKey(ImGuiKey_Space, false);
  require(!r3_confirm.isOpen() && r3_ctrl.isOpen() &&
              r3_ctrl.getTarget().kind == PropertyTargetKind::Creature &&
              r3_ctrl.getTarget().pos == c1_pos && sp_tile->getSpawn()->radius == 3,
          "WaveA #5: Discard & Open must discard Spawn edits and open Creature Properties");

  // Save & Open (first Confirmed button) commits Spawn edits + deferred delete on c2 and opens c1
  require(r3Open({PropertyTargetKind::Spawn, sp_pos,
                  sp_tile->getSpawn()->getInstanceId()}),
          "WaveA #5: reopen Spawn Properties for Save & Open");
  r3_ctrl.getSpawnEditMutable().radius = 5;
  r3_ctrl.getSpawnEditMutable().creature_edits[0].spawn_time = 110;
  r3_ctrl.getSpawnEditMutable().creature_edits[1].marked_for_delete = true;
  r3_ctrl.handleWindowAction(
      {.open_entity_properties = PropertyTarget{
           PropertyTargetKind::Creature, c1_pos,
           c1_tile->getCreature()->getInstanceId()}},
      r3Proc());
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  require(r3_confirm.isOpen(), "WaveA #5: Save & Open confirmation opened");
  tapNav(ImGuiKey_LeftArrow);
  sendKey(ImGuiKey_Space, true);
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  sendKey(ImGuiKey_Space, false);
  require(!r3_confirm.isOpen() && r3_ctrl.isOpen() &&
              r3_ctrl.getTarget().kind == PropertyTargetKind::Creature &&
              r3_ctrl.getTarget().pos == c1_pos &&
              sp_tile->getSpawn()->radius == 5 &&
              c1_tile->getCreature()->spawn_time == 110 && !c2_tile->hasCreature(),
          "WaveA #5: Save & Open must commit Spawn edits + delete and open Creature Properties");
  r3_ctrl.cancel(&r3_win, &r3_confirm);
  require(!r3_doc.undo().empty() && sp_tile->getSpawn()->radius == 3 &&
              c1_tile->getCreature()->spawn_time == 60 && c2_tile->hasCreature() &&
              c2_tile->getCreature()->spawn_time == 75,
          "Round3A/WaveA: 1-step Undo must revert Spawn radius + timer + creature delete");

  // 2. Wave A #4: Stackable Count 1..100 preset buttons must be absent
  {
    const Position coin_pos{14, 14, 7};
    Tile *coin_tile = r3_map.getOrCreateTile(coin_pos);
    coin_tile->setGround(fx.makeItem(100));
    coin_tile->addItem(fx.makeItem(2148, 5)); // stackable gold coin
    coin_tile->addItem(fx.makeItem(2376));    // plain non-stackable sword
    const Item &coin = *coin_tile->getItem(0);
    const Item &sword = *coin_tile->getItem(1);
    const auto coin_caps = PropertyCapabilityResolver::resolveItemCapabilities(
        coin, coin_tile, &fx.cd.getItemDefinitionStore(), r3_map.getVersion());
    const auto sword_caps = PropertyCapabilityResolver::resolveItemCapabilities(
        sword, coin_tile, &fx.cd.getItemDefinitionStore(), r3_map.getVersion());
    ItemPropertyEdit coin_edit = PropertyPlanner::readItemProperties(coin);
    ItemPropertyEdit sword_edit = PropertyPlanner::readItemProperties(sword);
    float coin_h = 0.0f;
    float sword_h = 0.0f;
    runImGuiFrame([&]() {
      ImGui::SetNextWindowSize(ImVec2(320.0f, 400.0f));
      ImGui::Begin("##CountNoPresetCheck");
      const float y0 = ImGui::GetCursorPosY();
      (void)renderItemPropertySections(
          coin, coin_edit, coin_caps, PropertyCommitMode::Buffered,
          {.map = &r3_map, .client_data = &fx.cd, .show_header = false, .id_scope = "C1"});
      coin_h = ImGui::GetCursorPosY() - y0;
      const float y1 = ImGui::GetCursorPosY();
      (void)renderItemPropertySections(
          sword, sword_edit, sword_caps, PropertyCommitMode::Buffered,
          {.map = &r3_map, .client_data = &fx.cd, .show_header = false, .id_scope = "S1"});
      sword_h = ImGui::GetCursorPosY() - y1;
      ImGui::End();
    });
    require(coin_h - sword_h < ImGui::GetFrameHeightWithSpacing() * 1.6f,
            "WaveA #4: stackable Count section must only render single InputInt row without 1..100 preset rows");
  }

  // 3. Wave A #6 & #1: Split-mode Spawn Radius UX + Separate NPC radius toggle + live Contains
  {
    ChunkedMap split_map;
    split_map.createNew(32, 32, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    split_map.setFormatProfile(MapFormatProfile{
        .otbm_version = toRawOtbmVersion(OtbmVersion::V5),
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
    Spawn sp_inherit(Position{10, 10, 7}, 4, SpawnKind::Monster | SpawnKind::Npc, 0);
    Spawn sp_distinct(Position{12, 10, 7}, 5, SpawnKind::Monster | SpawnKind::Npc, 2);
    Spawn sp_npc_only(Position{14, 10, 7}, 3, SpawnKind::Npc, 3);
    SpawnPropertyEdit e_inh = PropertyPlanner::readSpawnProperties(sp_inherit);
    SpawnPropertyEdit e_dist = PropertyPlanner::readSpawnProperties(sp_distinct);
    SpawnPropertyEdit e_npc = PropertyPlanner::readSpawnProperties(sp_npc_only);
    e_inh.creature_edits.push_back(
        {.pos = {10, 10, 7}, .instance_id = 1, .name = "Rat", .is_npc = false});
    e_inh.creature_edits.push_back(
        {.pos = {11, 10, 7}, .instance_id = 2, .name = "Sam", .is_npc = true});
    require(!e_inh.separate_npc_radius && e_dist.separate_npc_radius &&
                !e_npc.separate_npc_radius,
            "WaveA #6: separate_npc_radius must auto-enable only for distinct Monster+NPC radii");
    runImGuiFrame([&]() {
      ImGui::SetNextWindowSize(ImVec2(320.0f, 500.0f));
      ImGui::Begin("##SplitSpawnUxUnit");
      (void)renderSpawnPropertySection(
          sp_inherit, e_inh, PropertyCommitMode::Buffered,
          {.map = &split_map, .id_scope = "SpInh"});
      (void)renderSpawnPropertySection(
          sp_distinct, e_dist, PropertyCommitMode::Buffered,
          {.map = &split_map, .id_scope = "SpDist"});
      (void)renderSpawnPropertySection(
          sp_npc_only, e_npc, PropertyCommitMode::Buffered,
          {.map = &split_map, .id_scope = "SpNpc"});
      ImGui::End();
    });
  }

  // 4. Wave A #7: Real-engine FBO Provider Teleport Preview (read-only, no click-to-recenter)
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
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  require(r3_win.getTeleportPreviewTab() == TeleportPreviewTab::Minimap,
          "Round3A: Teleport Minimap tab must render cleanly in headless ImGui");

  // Standalone FBO provider callback verification, wheel zoom {10, 12, 14}, and non-interactive click check
  int game_calls = 0;
  int minimap_calls = 0;
  int last_mm_zoom = -1;
  Position last_game_dest{};
  Position last_mm_dest{};
  Core::TeleportPreviewProvider stub_provider{
      .acquire_game_preview =
          [&](const Position &d, int w, int h) -> Core::TeleportPreviewTexture {
        ++game_calls;
        last_game_dest = d;
        return {.texture_id = 101u, .width_px = w, .height_px = h,
                .uv0_x = 0.0f, .uv0_y = 1.0f, .uv1_x = 1.0f, .uv1_y = 0.0f};
      },
      .acquire_minimap_preview =
          [&](const Position &d, int zoom_step, int w,
              int h) -> Core::TeleportPreviewTexture {
        ++minimap_calls;
        last_mm_dest = d;
        last_mm_zoom = zoom_step;
        return {.texture_id = 202u, .width_px = w, .height_px = h,
                .uv0_x = 0.0f, .uv0_y = 0.0f, .uv1_x = 1.0f, .uv1_y = 1.0f};
      },
  };

  TeleportPreviewState tp_state;
  tp_state.selectTab(TeleportPreviewTab::Game);
  ImVec2 canvas_center{};
  for (int f = 0; f < 2; ++f) {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f));
      ImGui::SetNextWindowSize(ImVec2(530.0f, 500.0f));
      ImGui::Begin("##TpPreviewUnit");
      const ImVec2 p0 = ImGui::GetCursorScreenPos();
      canvas_center = ImVec2(p0.x + 180.0f, p0.y + 180.0f);
      renderTeleportPreview(
          tp_dest, {.map = &r3_map, .provider = &stub_provider, .state = &tp_state});
      ImGui::End();
    });
  }
  require(game_calls >= 1 && last_game_dest == tp_dest && minimap_calls == 0,
          "WaveA #7: Game tab must invoke acquire_game_preview(480, 352) lazily");

  // Clicking inside Game tab inside EntityPropertiesWindow must NOT mutate teleport_dest
  r3_win.setTeleportPreviewTab(TeleportPreviewTab::Game);
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  if (ImGuiWindow *body_w = findWin("##EntityPropsBody")) {
    clickAt(body_w->InnerRect.Min.x + 120.0f, body_w->InnerRect.Max.y - 120.0f);
  }
  require(r3_ctrl.getItemEdit().teleport_dest == tp_dest,
          "WaveA #7: clicking inside Game preview must NOT change teleport_dest");

  // Switch to Minimap tab -> calls acquire_minimap_preview with default zoom step 12, wheel zooms to 14
  tp_state.selectTab(TeleportPreviewTab::Minimap);
  for (int f = 0; f < 2; ++f) {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f));
      ImGui::SetNextWindowSize(ImVec2(530.0f, 500.0f));
      ImGui::SetNextWindowFocus();
      ImGui::Begin("##TpPreviewUnit");
      renderTeleportPreview(
          tp_dest, {.map = &r3_map, .provider = &stub_provider, .state = &tp_state});
      ImGui::End();
    });
  }
  require(minimap_calls >= 1 && last_mm_dest == tp_dest && last_mm_zoom == 12,
          "WaveA #7: Minimap tab must invoke acquire_minimap_preview with default zoom step 12");

  // Hover settle frame, then wheel up inside Minimap canvas advances zoom step 12 -> 14
  io.AddMousePosEvent(canvas_center.x, canvas_center.y);
  runImGuiFrame([&]() {
    ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f));
    ImGui::SetNextWindowSize(ImVec2(530.0f, 500.0f));
    ImGui::SetNextWindowFocus();
    ImGui::Begin("##TpPreviewUnit");
    renderTeleportPreview(
        tp_dest, {.map = &r3_map, .provider = &stub_provider, .state = &tp_state});
    ImGui::End();
  });
  io.AddMouseWheelEvent(0.0f, 1.0f);
  runImGuiFrame([&]() {
    ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f));
    ImGui::SetNextWindowSize(ImVec2(530.0f, 500.0f));
    ImGui::SetNextWindowFocus();
    ImGui::Begin("##TpPreviewUnit");
    renderTeleportPreview(
        tp_dest, {.map = &r3_map, .provider = &stub_provider, .state = &tp_state});
    ImGui::End();
  });
  require(tp_state.resolveMinimapZoomStep() == 14,
          "WaveA #7: mouse wheel on Minimap preview must step zoom 12 -> 14");

  // Clicking inside Minimap tab in EntityPropertiesWindow must NOT mutate teleport_dest
  r3_win.setTeleportPreviewTab(TeleportPreviewTab::Minimap);
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  runImGuiFrame([&]() { r3_ctrl.processFrame(r3Proc()); });
  if (ImGuiWindow *body_w = findWin("##EntityPropsBody")) {
    clickAt(body_w->InnerRect.Min.x + 120.0f, body_w->InnerRect.Max.y - 120.0f);
  }
  require(r3_ctrl.getItemEdit().teleport_dest == tp_dest,
          "WaveA #7: clicking inside Minimap preview must NOT change teleport_dest");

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
