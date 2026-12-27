#include "Application/EditorSession.h"
#include "Controllers/MapInputController.h"
#include "Core/TeleportPreviewTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/MapInstance.h"
#include "Domain/OtbmVersion.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseFieldController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Services/AppSettings.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Map/MapViewCamera.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using namespace MapEditor::UI::Properties;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::sendKey;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void testTeleportPreviewWidgetAndOverlay() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  MockDocumentSession doc(map, &fx.cd);

  const Position tp_pos{15, 15, 7}, tp_dest{20, 20, 7};
  map.getOrCreateTile(tp_dest)->setGround(fx.makeItem(100));
  Tile *tp_tile = map.getOrCreateTile(tp_pos);
  tp_tile->setGround(fx.makeItem(100));
  auto tp = fx.makeItem(1387);
  tp->setTeleportDestination(tp_dest);
  tp_tile->addItem(std::move(tp));

  // Lazy FBO provider callbacks, wheel zoom 12 -> 14
  int game_calls = 0, minimap_calls = 0, last_mm_zoom = -1;
  Position last_game_dest{}, last_mm_dest{};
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
  auto renderPreviewUnit = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f));
      ImGui::SetNextWindowSize(ImVec2(530.0f, 500.0f));
      ImGui::SetNextWindowFocus();
      ImGui::Begin("##TpPreviewUnit");
      const ImVec2 p0 = ImGui::GetCursorScreenPos();
      canvas_center = ImVec2(p0.x + 180.0f, p0.y + 180.0f);
      renderTeleportPreview(
          tp_dest, {.map = &map, .provider = &stub_provider, .state = &tp_state});
      ImGui::End();
    });
  };
  renderPreviewUnit();
  renderPreviewUnit();
  require(game_calls >= 1 && last_game_dest == tp_dest && minimap_calls == 0,
          "Game tab invokes acquire_game_preview lazily");

  tp_state.selectTab(TeleportPreviewTab::Minimap);
  renderPreviewUnit();
  renderPreviewUnit();
  require(minimap_calls >= 1 && last_mm_dest == tp_dest && last_mm_zoom == 12,
          "Minimap tab invokes acquire_minimap_preview with default zoom step 12");

  ImGuiIO &io = ImGui::GetIO();
  io.AddMousePosEvent(canvas_center.x, canvas_center.y);
  renderPreviewUnit();
  io.AddMouseWheelEvent(0.0f, 1.0f);
  renderPreviewUnit();
  require(tp_state.resolveMinimapZoomStep() == 14,
          "mouse wheel on Minimap preview steps zoom 12 -> 14");

  // Real clicks on Pick from map & Go to destination buttons
  ImVec2 pick_center{}, goto_center{};
  TeleportActionButtonsResult btns_res{};
  auto stepBtns = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f));
      ImGui::SetNextWindowSize(ImVec2(520.0f, 120.0f));
      ImGui::Begin("##TpBtnsUnit");
      const ImVec2 start = ImGui::GetCursorScreenPos();
      const float w = std::min(480.0f, ImGui::GetContentRegionAvail().x);
      const float h = ImGui::GetFrameHeight();
      pick_center = ImVec2(start.x + w * 0.25f, start.y + h * 0.5f);
      goto_center = ImVec2(start.x + w * 0.75f, start.y + h * 0.5f);
      const auto r = renderTeleportActionButtons(false, true, nullptr);
      btns_res.pick_on_map |= r.pick_on_map;
      btns_res.go_to_destination |= r.go_to_destination;
      ImGui::End();
    });
  };
  stepBtns();
  btns_res = {};
  clickScreenPos(stepBtns, pick_center.x, pick_center.y);
  require(btns_res.pick_on_map && !btns_res.go_to_destination,
          "clicking Pick from map triggers pick_on_map");
  btns_res = {};
  clickScreenPos(stepBtns, goto_center.x, goto_center.y);
  require(btns_res.go_to_destination && !btns_res.pick_on_map,
          "clicking Go to destination triggers go_to_destination");

  // EntityPropertiesWindow Game/Minimap preview click must NOT mutate teleport_dest
  EntityPropertiesWindow win;
  ConfirmationDialog confirm;
  EntityPropertiesController ctrl;
  std::optional<Position> jumped;
  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .confirm_dialog = &confirm, .document = &doc,
        .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
        .active_session_id = 60,
        .on_jump_to_pos = [&](const Position &p) { jumped = p; },
        .show_notifications = false};
  };
  auto stepEp = [&]() { runImGuiFrame([&]() { ctrl.processFrame(procCtx()); }); };
  require(ctrl.openForTarget(
              {PropertyTargetKind::Item, tp_pos,
               tp_tile->getItem(0)->getInstanceId()},
              {.window = &win, .confirm_dialog = &confirm, .map = &map,
               .client_data = &fx.cd, .brushes = &fx.brushes, .session_id = 60,
               .map_mutation_epoch = doc.getMapMutationEpoch(),
               .show_notifications = false}),
          "open Teleport Properties");
  stepEp();
  require(win.getTeleportPreviewTab() == TeleportPreviewTab::Game,
          "Teleport opens on Game tab");
  for (const auto tab :
       {TeleportPreviewTab::Game, TeleportPreviewTab::Minimap}) {
    win.setTeleportPreviewTab(tab);
    stepEp();
    stepEp();
    if (ImGuiWindow *body_w = findWindowContaining("##EntityPropsBody")) {
      clickScreenPos(stepEp, body_w->InnerRect.Min.x + 120.0f,
                     body_w->InnerRect.Max.y - 120.0f);
    }
    require(ctrl.getItemEdit().teleport_dest == tp_dest,
            "clicking inside Game/Minimap preview must NOT change teleport_dest");
  }
  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(ctrl.isPickingTeleportDestination(), "toggle pick on");
  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(!ctrl.isPickingTeleportDestination(), "toggle pick off");
  ctrl.handleWindowAction({.go_to_teleport = true}, procCtx());
  require(jumped == tp_dest && ctrl.isOpen(),
          "Go to destination centers camera keeping window open");
  ctrl.cancel(&win, &confirm);

  // TeleportPickOverlay smoke in-bounds and off-screen
  OverlayManager overlays;
  MapViewCamera cam;
  cam.setViewport(glm::vec2(0.0f, 0.0f), glm::vec2(800.0f, 600.0f));
  cam.centerOnTile(tp_dest);
  runImGuiFrame([&]() {
    ImGui::Begin("##OverlaySmoke");
    overlays.renderTeleportPickOverlay(
        {.drawList = ImGui::GetWindowDrawList(), .camera = &cam, .map = &map,
         .mousePos = glm::vec2(400.0f, 300.0f)});
    overlays.renderTeleportPickOverlay(
        {.drawList = ImGui::GetWindowDrawList(), .camera = &cam, .map = &map,
         .mousePos = glm::vec2(-5000.0f, -5000.0f)});
    ImGui::End();
  });
}

void testMapContextActionDispatcher() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ItemType border{};
  border.server_id = 101;
  border.client_id = 101;
  border.name = "grass border";
  border.flags = ItemFlag::AlwaysOnBottom;
  border.always_on_top_order = 1;
  fx.addItemTypeIfMissing(std::move(border));
  fx.cd.rebuildItemIndexes();

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos_border{3, 3, 7}, pos_chair{5, 5, 7};
  Tile *t_border = map.getOrCreateTile(pos_border);
  t_border->setGround(fx.makeItem(100));
  t_border->addItem(fx.makeItem(101));
  const uint64_t ground_id = t_border->getGround()->getInstanceId();

  Tile *t_chair = map.getOrCreateTile(pos_chair);
  t_chair->setGround(fx.makeItem(100));
  t_chair->addItem(fx.makeItem(1650));
  const uint64_t chair_id = t_chair->getItem(0)->getInstanceId();

  doc.getSelectionService().selectGroundAndBorders(&map, pos_border, true,
                                                   &fx.cd);
  const auto cap = PropertyTargetResolver::resolveContextMenuCapability(
      map, &doc.getSelectionService(), pos_border,
      {.item_store = &fx.cd.getItemDefinitionStore()});
  require(cap.selection_class ==
                  TileSelectionClassification::GroundWithBorders &&
              cap.can_open_properties &&
              cap.properties_target.instance_id == ground_id,
          "BORDER_IS_GROUND enables Properties targeting ground");

  EntityPropertiesWindow props_win;
  ConfirmationDialog props_confirm;
  EntityPropertiesController props_ctrl;
  BrowseFieldDialog bf_dlg;
  BrowseFieldController bf_ctrl;
  BrowseTileWindow bt_win;
  Services::ViewSettings view_settings;
  view_settings.show_browse_tile = false;

  int replace_calls = 0;
  const MapContextActionDispatcher::Context disp_ctx{
      .document = &doc, .history = &doc, .session_id = 77,
      .client_data = &fx.cd, .view_settings = &view_settings,
      .brush_registry = &fx.brushes, .browse_tile = &bt_win,
      .entity_properties_controller = &props_ctrl,
      .entity_properties_window = &props_win,
      .properties_confirm = &props_confirm,
      .browse_field_controller = &bf_ctrl, .browse_field_dialog = &bf_dlg,
      .on_replace_selected_tiles = [&]() { ++replace_calls; },
      .show_notifications = false};

  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::OpenPropertiesAction{
                  .target = cap.properties_target},
              disp_ctx) &&
              props_ctrl.isOpen() &&
              props_ctrl.getTarget().instance_id == ground_id,
          "OpenPropertiesAction opens EntityPropertiesController on ground");
  props_ctrl.cancel(&props_win, &props_confirm);

  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::BrowseFieldAction{
                  .pos = pos_chair, .initial_item_instance_id = chair_id},
              disp_ctx) &&
              bf_ctrl.isOpen() && !view_settings.show_browse_tile,
          "BrowseFieldAction opens BrowseFieldDialog without BrowseTileWindow");
  bf_ctrl.cancel(&bf_dlg);

  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::TilePropertiesAction{
                  .pos = pos_chair, .initial_entity_instance_id = chair_id},
              disp_ctx) &&
              view_settings.show_browse_tile && bt_win.hasPendingSelection() &&
              !bf_ctrl.isOpen(),
          "TilePropertiesAction opens BrowseTileWindow with deferred selection");

  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::RotateItemAction{.pos = pos_chair,
                                                   .instance_id = chair_id},
              disp_ctx) &&
              t_chair->getItem(0)->getServerId() == 1651u &&
              !doc.undo().empty() &&
              t_chair->getItem(0)->getServerId() == 1650u &&
              !doc.redo().empty() &&
              t_chair->getItem(0)->getServerId() == 1651u,
          "RotateItemAction rotates and round-trips Undo/Redo");

  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::ReplaceSelectedTilesAction{}, disp_ctx) &&
              replace_calls == 1,
          "ReplaceSelectedTilesAction dispatches on_replace_selected_tiles");
  require(!MapContextActionDispatcher::dispatch(
              UI::ContextActions::ReplaceSelectedTilesAction{},
              MapContextActionDispatcher::Context{}),
          "ReplaceSelectedTilesAction returns false when unbound");
}

void testEditorSessionUidIndexAndMapInputHooks() {
  PropertiesTestFixture fx;
  auto map = std::make_unique<ChunkedMap>();
  map->createNew(32, 32, 1098);
  const Position p1{2, 2, 7}, p2{8, 8, 7};
  Tile *t1 = map->getOrCreateTile(p1);
  t1->setGround(fx.makeItem(100));
  auto sw1 = fx.makeItem(2376);
  sw1->setUniqueId(5000);
  t1->addItem(std::move(sw1));
  Tile *t2 = map->getOrCreateTile(p2);
  t2->setGround(fx.makeItem(100));
  t2->addItem(fx.makeItem(2376));

  auto inst = std::make_unique<MapInstance>(std::move(map));
  AppLogic::EditorSession session(std::move(inst), 1, &fx.cd);
  session.getUniquenessIndex().ensureBuilt(*session.getMap());
  require(session.getUniquenessIndex().countOccurrences(5000) == 1u,
          "EditorSession UID index indexes initial UID");

  auto &hist = session.getHistoryManager();
  hist.beginOperation("Set UID", Domain::History::ActionType::Properties);
  hist.recordTileBefore(p2, session.getMap()->getTile(p2));
  session.getMap()->getTile(p2)->getItem(0)->setUniqueId(5000);
  hist.endOperation(session.getMap());
  const std::array<Position, 1> mut_p2{p2};
  session.notifyTilesMutated(mut_p2);
  require(session.getUniquenessIndex().countOccurrences(5000) == 2u &&
              !session.undo().empty() &&
              session.getUniquenessIndex().countOccurrences(5000) == 1u &&
              !session.redo().empty() &&
              session.getUniquenessIndex().countOccurrences(5000) == 2u,
          "EditorSession UID index tracks notifyTilesMutated/undo/redo");
  session.invalidateUniquenessIndex();
  require(!session.getUniquenessIndex().isBuilt(),
          "invalidateUniquenessIndex marks index unbuilt");

  Domain::SelectionSettings sel_settings;
  Services::AppSettings app_settings;
  Controllers::MapInputController input(sel_settings, &fx.cd);
  input.setAppSettings(&app_settings);
  std::optional<PropertyTarget> opened;
  input.setOpenPropertyTargetCallback(
      [&](const PropertyTarget &t) { opened = t; });

  app_settings.doubleClickOpensProperties = false;
  input.onDoubleClick(p1, {16.0f, 16.0f}, &session, 1.0f, 0);
  require(!opened.has_value(),
          "double-click suppressed when doubleClickOpensProperties=false");

  app_settings.doubleClickOpensProperties = true;
  session.getSelectionService().selectTile(session.getMap(), p1);
  session.getSelectionService().selectTile(session.getMap(), p2);
  input.onDoubleClick(p2, {16.0f, 16.0f}, &session, 1.0f, 0);
  require(opened.has_value() && opened->pos == p2 &&
              session.getSelectionService().getUniqueTileCount() == 2u,
          "double-click preserves multi-tile selection");

  bool picking = true;
  std::optional<Position> picked;
  input.setTeleportPickHooks({
      .is_picking = [&]() { return picking; },
      .on_pick = [&](const Position &p) {
        picked = p;
        picking = false;
        return true;
      },
      .on_cancel = [&]() { picking = false; },
  });
  input.onLeftClick(p1, 0, {16.0f, 16.0f}, &session, 1.0f, 0);
  require(picked == p1 && !picking &&
              session.getSelectionService().getUniqueTileCount() == 2u,
          "FE-3 LMB pick captures tile preserving selection");
  picking = true;
  input.onRightClick(p1, 0, {16.0f, 16.0f}, &session, 1.0f, 0);
  require(!picking && !input.shouldShowContextMenu(),
          "FE-3 RMB cancels picking without opening context menu");
}

void testMapPropertiesDialogAndController() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ChunkedMap otbm_map;
  otbm_map.createNew(64, 64, 1098);
  otbm_map.setDescriptions({"Primary desc", "Extra OTBM metadata"});
  otbm_map.setHouseFile("old-house.xml");
  MockDocumentSession doc(otbm_map);

  MapPropertiesDialog dlg;
  MapPropertiesController ctrl;
  require(ctrl.open({&dlg, &otbm_map, nullptr, 7}) && ctrl.isOpen() &&
              dlg.isSupported(),
          "unsaved OTBM opens MapPropertiesDialog in supported mode");
  auto procCtx = [&](uint64_t sid = 7) {
    return MapPropertiesController::ProcessContext{&dlg, &doc, &doc, sid, false};
  };
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  dlg.getEditMutable().description = "Updated description";
  dlg.getEditMutable().house_file = "new-house.xml";
  dlg.getEditMutable().waypoint_file = "new-wp.xml";
  sendKey(ImGuiKey_Enter, true);
  runImGuiFrame([&]() { ctrl.processFrame(procCtx()); });
  sendKey(ImGuiKey_Enter, false);

  require(!ctrl.isOpen() && doc.isModified() && doc.canUndo() &&
              otbm_map.getDescriptions() ==
                  std::vector<std::string>(
                      {"Updated description", "Extra OTBM metadata"}) &&
              otbm_map.getHouseFile() == "new-house.xml" &&
              otbm_map.getWaypointFile() == "new-wp.xml" &&
              !doc.undo().empty() &&
              otbm_map.getDescriptions()[0] == "Primary desc" &&
              otbm_map.getHouseFile() == "old-house.xml",
          "MapPropertiesController commits preserving descriptions_[1..N] and undoes cleanly");

  ChunkedMap sec_map;
  sec_map.createNew(64, 64, 770);
  sec_map.setFormatProfile(
      MapFormatProfile{.container_format = MapContainerFormat::Sec});
  MockDocumentSession sec_doc(sec_map);
  require(ctrl.open({&dlg, &sec_map, nullptr, 8}) && !dlg.isSupported(),
          "SEC map opens in unsupported mode");
  runImGuiFrame([&]() { ctrl.processFrame({&dlg, &sec_doc, &sec_doc, 8, false}); });
  ctrl.cancelIfSession(99, &dlg);
  require(ctrl.isOpen(), "cancelIfSession ignores mismatched session");
  ctrl.cancelIfSession(8, &dlg);
  require(!ctrl.isOpen() && !dlg.isOpen(),
          "cancelIfSession closes matching session");
}

} // namespace

int main() {
  try {
    testTeleportPreviewWidgetAndOverlay();
    testMapContextActionDispatcher();
    testEditorSessionUidIndexAndMapInputHooks();
    testMapPropertiesDialogAndController();
    std::cout << "MapPropertiesAndContextUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "MapPropertiesAndContextUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
