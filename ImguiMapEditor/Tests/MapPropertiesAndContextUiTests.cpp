#include "Application/Coordination/MapBrushFeedbackCoordinator.h"
#include "Application/EditorSession.h"
#include "Controllers/MapInputController.h"
#include "Core/TeleportPreviewTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/MapInstance.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Presentation/Dialogs/BrowseFieldController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Properties/MapPropertyService.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/ViewSettings.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Map/MapViewCamera.h"
#include "UI/Panels/MapPropertiesPanel.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using namespace MapEditor::UI::Properties;
using namespace PropertiesUiTestSupport;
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
        return {.texture = Core::TextureHandle::fromUint(101u),
                .width_px = w, .height_px = h,
                .uv0_x = 0.0f, .uv0_y = 1.0f, .uv1_x = 1.0f, .uv1_y = 0.0f};
      },
      .acquire_minimap_preview =
          [&](const Position &d, int zoom_step, int w,
              int h) -> Core::TeleportPreviewTexture {
        ++minimap_calls;
        last_mm_dest = d;
        last_mm_zoom = zoom_step;
        return {.texture = Core::TextureHandle::fromUint(202u),
                .width_px = w, .height_px = h,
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
  EntityPropertiesController ctrl;
  std::optional<Position> jumped;
  auto procCtx = [&]() {
    return EntityPropertiesController::ProcessContext{
        .window = &win, .document = &doc,
        .history = &doc, .client_data = &fx.cd, .brushes = &fx.brushes,
        .active_session_id = 60,
        .on_jump_to_pos = [&](const Position &p) { jumped = p; },
        .teleport_preview_provider = stub_provider,
        .show_notifications = false};
  };
  auto stepEp = [&]() { runImGuiFrame([&]() { ctrl.processFrame(procCtx()); }); };
  game_calls = 0; minimap_calls = 0;
  require(ctrl.openForTarget(
              {PropertyTargetKind::Item, tp_pos,
               tp_tile->getItem(0)->getInstanceId()},
              {.window = &win, .map = &map,
               .client_data = &fx.cd, .brushes = &fx.brushes, .session_id = 60,
               .map_mutation_epoch = doc.getMapMutationEpoch(),
               .show_notifications = false}),
          "open Teleport Properties");
  stepEp(); stepEp();
  require(game_calls > 0 && minimap_calls == 0, "Teleport opens on Game tab");
  ImGuiWindow *body_w = findWindowContaining("##EntityPropsBody");
  require(body_w != nullptr, "EntityPropsBody rendered");
  clickScreenPos(stepEp, body_w->InnerRect.Min.x + 120.0f, body_w->InnerRect.Max.y - 120.0f);
  require(ctrl.getItemEdit().teleport_dest == tp_dest,
          "clicking inside Game preview must NOT change teleport_dest");
  const ImGuiID minimap_tab_id = findTabItemId(body_w, 1);
  require(minimap_tab_id != 0, "Minimap preview tab exists");
  activateItem(body_w, minimap_tab_id, stepEp);
  require(minimap_calls > 0, "activating Minimap tab renders minimap preview");
  clickScreenPos(stepEp, body_w->InnerRect.Min.x + 120.0f, body_w->InnerRect.Max.y - 120.0f);
  require(ctrl.getItemEdit().teleport_dest == tp_dest,
          "clicking inside Minimap preview must NOT change teleport_dest");
  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(ctrl.isPickingTeleportDestination(), "toggle pick on");
  ctrl.handleWindowAction({.pick_teleport_on_map = true}, procCtx());
  require(!ctrl.isPickingTeleportDestination(), "toggle pick off");
  ctrl.handleWindowAction({.go_to_teleport = true}, procCtx());
  require(jumped == tp_dest && ctrl.isOpen(),
          "Go to destination centers camera keeping window open");
  ctrl.cancel(&win);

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
  props_ctrl.cancel(&props_win);

  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::BrowseFieldAction{
                  .pos = pos_chair, .initial_item_instance_id = chair_id},
              disp_ctx) &&
              bf_ctrl.isOpen() && !view_settings.show_browse_tile,
          "BrowseFieldAction opens BrowseFieldDialog without BrowseTileWindow");
  bf_ctrl.cancel(&bf_dlg);

  doc.getSelectionService().clear();
  doc.getSelectionService().addEntity(
      Domain::Selection::SelectionEntry::forGround(pos_chair, 100u));
  require(MapContextActionDispatcher::dispatch(
              UI::ContextActions::TilePropertiesAction{
                  .pos = pos_chair, .initial_entity_instance_id = chair_id},
              disp_ctx) &&
              view_settings.show_browse_tile && !bf_ctrl.isOpen(),
          "TilePropertiesAction opens BrowseTileWindow without BrowseFieldDialog");
  runImGuiFrame([&]() {
    (void)bt_win.render(
        {.session_id = 77, .map = &map, .selection = &doc.getSelectionService(),
         .client_data = &fx.cd, .brushes = &fx.brushes,
         .view_settings = &view_settings, .has_session = true},
        &view_settings.show_browse_tile);
  });
  require(bt_win.getCurrentPosition() == pos_chair &&
              bt_win.getSelectedTarget().instance_id == chair_id,
          "TilePropertiesAction deferred selection overrides default ground target");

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
  auto &uid_idx = session.getUniquenessIndex();
  uid_idx.ensureBuilt(*session.getMap());
  auto idAt = [&](Position p) { return session.getMap()->getTile(p)->getItem(0)->getInstanceId(); };
  require(uid_idx.findConflict(5000, p2, idAt(p2)) == p1 &&
              !uid_idx.findConflict(5000, p1, idAt(p1)).has_value(),
          "EditorSession UID index indexes initial UID");

  auto &hist = session.getHistoryManager();
  hist.beginOperation("Set UID", Domain::History::ActionType::Properties);
  hist.recordTileBefore(p2, session.getMap()->getTile(p2));
  session.getMap()->getTile(p2)->getItem(0)->setUniqueId(5000);
  hist.endOperation(session.getMap());
  const std::array<Position, 1> mut_p2{p2};
  session.notifyTilesMutated(mut_p2);
  require(uid_idx.findConflict(5000, p1, idAt(p1)) == p2 && !session.undo().empty() &&
              !uid_idx.findConflict(5000, p1, idAt(p1)).has_value() &&
              uid_idx.findConflict(5000, p2, idAt(p2)) == p1 && !session.redo().empty() &&
              uid_idx.findConflict(5000, p1, idAt(p1)) == p2,
          "EditorSession UID index tracks notifyTilesMutated/undo/redo");
  session.invalidateUniquenessIndex();
  require(!session.getUniquenessIndex().isBuilt(),
          "invalidateUniquenessIndex marks index unbuilt");

  Domain::SelectionSettings sel_settings;
  Services::AppSettings app_settings;
  Controllers::MapInputController input(
      sel_settings, &fx.cd,
      std::make_unique<AppLogic::MapBrushFeedbackCoordinator>());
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
  auto stepDlg = [&]() { runImGuiFrame([&]() { ctrl.processFrame(procCtx()); }); };
  stepDlg();
  ImGuiWindow *left_w = findWindowByLeaf("##MapPropsLeft");
  ImGuiWindow *right_w = findWindowByLeaf("##MapPropsRight");
  setInputTextValue(left_w, left_w->GetID("##housefile"), "new-house.xml", stepDlg);
  setInputTextValue(left_w, left_w->GetID("##spawnfile"), "new-spawn.xml", stepDlg);
  setInputTextValue(left_w, left_w->GetID("##waypointfile"), "new-wp.xml", stepDlg);
  setInputTextValue(right_w, right_w->GetID("##desc"), "Updated description", stepDlg);
  pressKey(stepDlg, ImGuiKey_Enter);

  require(!ctrl.isOpen(), "ctrl closes on Enter");
  require(doc.isModified(), "doc marked modified on Enter");
  require(doc.canUndo(), "doc canUndo after commit");
  require(otbm_map.getDescriptions() ==
              std::vector<std::string>(
                  {"Updated description", "Extra OTBM metadata"}),
          "descriptions_[1..N] preserved on commit");
  require(otbm_map.getHouseFile() == "new-house.xml",
          "house_file committed: " + otbm_map.getHouseFile());
  require(otbm_map.getSpawnFile() == "new-spawn.xml",
          "spawn_file committed: " + otbm_map.getSpawnFile());
  require(otbm_map.getWaypointFile().empty(),
          "disabled V3 waypoint_file must stay empty, got: " +
              otbm_map.getWaypointFile());
  require(!doc.undo().empty(), "undo succeeds");
  require(otbm_map.getDescriptions()[0] == "Primary desc" &&
              otbm_map.getHouseFile() == "old-house.xml" &&
              otbm_map.getSpawnFile().empty() &&
              otbm_map.getWaypointFile().empty(),
          "undo restores descriptions and sidecars");
  require(!doc.redo().empty(), "redo succeeds");
  require(otbm_map.getHouseFile() == "new-house.xml" &&
              otbm_map.getSpawnFile() == "new-spawn.xml" &&
              otbm_map.getWaypointFile().empty(),
          "redo reapplies sidecars leaving V3 waypoint empty");

  ChunkedMap sec_map; sec_map.createNew(64, 64, 770);
  sec_map.setFormatProfile(MapFormatProfile{.container_format = MapContainerFormat::Sec});
  MockDocumentSession sec_doc(sec_map);
  require(ctrl.open({&dlg, &sec_map, nullptr, 8}) && !dlg.isSupported(), "SEC map opens unsupported");
  runImGuiFrame([&]() { ctrl.processFrame({&dlg, &sec_doc, &sec_doc, 8, false}); });
  ctrl.cancelIfSession(99, &dlg); require(ctrl.isOpen(), "cancelIfSession ignores mismatch");
  ctrl.cancelIfSession(8, &dlg); require(!ctrl.isOpen() && !dlg.isOpen(), "cancelIfSession closes match");
}

void testMapPropertiesFormatWorkflowAndO1Checks() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ItemType vial{}; vial.server_id = vial.client_id = 2006; vial.name = "vial"; vial.group = ItemGroup::Fluid;
  fx.addItemTypeIfMissing(std::move(vial));
  ItemType podium_type{}; podium_type.server_id = podium_type.client_id = 35100;
  podium_type.name = "podium of renown"; podium_type.item_type = ItemTypeEnum::Podium;
  fx.addItemTypeIfMissing(std::move(podium_type));

  // 1. Sidecar dimming: TFS Unified/TFS Zones vs Canary Split + Canary Zones & OTBM waypoint rules
  MapPropertyEdit tfs_edit{.server_family = ServerFamily::Tfs,
                           .otbm_version = OtbmVersion::V3,
                           .spawn_mode = SpawnStorageMode::Unified};
  const auto tfs_avail = MapPropertiesPanel::computeSidecarAvailability(tfs_edit);
  require(tfs_avail.house_enabled && tfs_avail.spawn_enabled &&
              !tfs_avail.monster_enabled && !tfs_avail.npc_enabled &&
              !tfs_avail.zone_enabled && !tfs_avail.waypoint_enabled,
          "TFS V3 Unified disables -monster.xml, -npc.xml, -zones.xml, and embedded waypoint sidecar");

  MapPropertyEdit v2_edit{.server_family = ServerFamily::Tfs,
                          .otbm_version = OtbmVersion::V2,
                          .spawn_mode = SpawnStorageMode::Unified};
  require(MapPropertiesPanel::computeSidecarAvailability(v2_edit).waypoint_enabled,
          "OTBM V2 enables external waypoint sidecar");

  MapPropertyEdit v3_wp_edit{.server_family = ServerFamily::Tfs,
                             .otbm_version = OtbmVersion::V3,
                             .spawn_mode = SpawnStorageMode::Unified};
  v3_wp_edit.waypoint_file = "legacy-wp.xml";
  require(MapPropertiesPanel::computeSidecarAvailability(v3_wp_edit, nullptr, false).waypoint_enabled,
          "OTBM V3 enables waypoint sidecar when waypoint_file is non-empty");
  v3_wp_edit.waypoint_file.clear();
  require(MapPropertiesPanel::computeSidecarAvailability(v3_wp_edit, nullptr, true).waypoint_enabled,
          "OTBM V3 keeps waypoint sidecar enabled when existing baseline sidecar was present even after clearing");

  tfs_edit.zone_system_id = std::string(ZoneSystems::kTfs);
  tfs_edit.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  const auto tfs_zones_avail = MapPropertiesPanel::computeSidecarAvailability(tfs_edit);
  require(!tfs_zones_avail.npc_enabled && !tfs_zones_avail.zone_enabled,
          "TFS rejects -npc.xml (attr 23) and uses inline 0x0040 instead of -zones.xml");

  {
    MapPropertyEdit proto_edit{.server_family = ServerFamily::Canary,
                               .otbm_version = OtbmVersion::V5,
                               .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
                               .zone_system_id = std::string(ZoneSystems::kCanary)};
    const auto proto_avail = MapPropertiesPanel::computeSidecarAvailability(proto_edit);
    require(proto_avail.house_enabled && !proto_avail.spawn_enabled &&
                proto_avail.monster_enabled && proto_avail.npc_enabled &&
                proto_avail.zone_enabled && !proto_avail.waypoint_enabled,
            "Canary V5 Split + Canary Zones enables -monster.xml, -npc.xml, -zones.xml and disables embedded waypoint sidecar");
    proto_edit.zone_system_id.clear();
    require(!MapPropertiesPanel::computeSidecarAvailability(proto_edit).zone_enabled,
            "Canary with No Zones disables -zones.xml");
  }

  // 2. Server Family selection: workspace lock preserved within same ID space, unlocked across ID space
  MapPropertyEdit locked_edit{.server_family = ServerFamily::Canary,
                              .spawn_mode = SpawnStorageMode::Unified,
                              .spawn_codec_id = std::string(SpawnCodecs::kTfsUnified),
                              .zone_system_id = std::string(ZoneSystems::kCanary)};
  MapPropertiesPanel::applyServerFamilySelection(
      locked_edit, ServerFamily::Canary, {.lock_workspace_intent = true});
  require(locked_edit.server_family == ServerFamily::Canary &&
              !locked_edit.compress_gzip &&
              locked_edit.spawn_mode == SpawnStorageMode::Unified &&
              locked_edit.zone_system_id == ZoneSystems::kCanary,
          "Same-ID-space Canary selection preserves workspace-locked spawn_mode & zone_system_id");

  MapPropertiesPanel::applyServerFamilySelection(
      locked_edit, ServerFamily::Tfs, {.lock_workspace_intent = true});
  require(locked_edit.server_family == ServerFamily::Tfs &&
              !locked_edit.compress_gzip &&
              locked_edit.spawn_mode == SpawnStorageMode::Unified &&
              locked_edit.zone_system_id.empty(),
          "Cross-ID-space Canary -> TFS applies TFS defaults for Save Converted Copy");

  // 3. Populated Canary map: instant O(1) open + in-place GZIP toggle
  ChunkedMap canary_map;
  canary_map.createNew(512, 512, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  canary_map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary, .otbm_version = OtbmVersion::V5,
      .compress_gzip = false,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .spawn_codec_id = std::string(SpawnCodecs::kCanarySplit),
      .zone_system_id = std::string(ZoneSystems::kCanary),
      .fluid_mapping = FluidMapping::Canary});
  auto zstore = std::make_unique<CanaryZoneStore>();
  zstore->addZone(1, "Boss Room");
  zstore->addZoneId(Position{10, 10, 7}, 1);
  canary_map.setZoneStore(std::move(zstore));

  // Populate 4096 tiles across 16 chunks to verify MapPropertiesController::open() is O(1)
  for (int cy = 0; cy < 4; ++cy)
    for (int cx = 0; cx < 4; ++cx)
      for (int ly = 0; ly < 16; ++ly)
        for (int lx = 0; lx < 16; ++lx)
          canary_map.getOrCreateTile({cx * 32 + lx, cy * 32 + ly, 7})->setGround(fx.makeItem(100));

  Tile *t_canary = canary_map.getOrCreateTile({10, 10, 7});
  auto desc_sword = fx.makeItem(2376);
  desc_sword->setDescription("Legendary blade");
  desc_sword->addOpaqueAttribute(OpaqueTileAttribute{0x66u, {1u, 2u}});
  t_canary->addItem(std::move(desc_sword));
  auto pod = fx.makeItem(35100);
  pod->setPodiumData(PodiumData{.direction = 2u, .look_type = 128u});
  t_canary->addItem(std::move(pod));
  t_canary->addItem(fx.makeItem(2006, 5));

  ClientVersion canary_cv(1u, 1525u, "Canary 15.25", 4u);
  canary_cv.setDataSource(ItemDataSource::Protobuf);
  canary_cv.setOtbMajor(4u);

  MockDocumentSession canary_doc(canary_map, &fx.cd);
  MapPropertiesDialog dlg;
  MapPropertiesController ctrl;
  bool workspace_locked = false, converted_remap_fluid = false;
  int convert_calls = 0;
  MapFormatProfile converted_profile{};
  uint32_t converted_major = 0u, converted_minor = 0u;
  ctrl.setClientVersionProvider([&]() { return &canary_cv; });
  ctrl.setDetectedFluidMappingProvider([]() { return std::optional<FluidMapping>(FluidMapping::Canary); });
  ctrl.setWorkspaceIntentLockedProvider([&]() { return workspace_locked; });
  ctrl.setSaveConvertedCopyCallback(
      [&](MapPropertiesController::SessionID, const MapFormatProfile &p,
          uint32_t maj, uint32_t min, bool remap_fluid,
          std::function<void(bool)> on_resolved) {
        ++convert_calls; converted_profile = p; converted_major = maj;
        converted_minor = min; converted_remap_fluid = remap_fluid;
        if (on_resolved) on_resolved(true);
      });

  auto stepCanary = [&]() {
    runImGuiFrame([&]() {
      ctrl.processFrame({&dlg, &canary_doc, &canary_doc, 11, false});
    });
  };
  const auto t_open0 = std::chrono::steady_clock::now();
  require(ctrl.open({&dlg, &canary_map, nullptr, 11, &fx.cd, &canary_cv}) &&
              !dlg.requiresConvertedCopy(),
          "Canary map opens cleanly in-place");
  const double open_ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_open0).count();
  require(open_ms < 50.0, "MapPropertiesController::open must be O(1) with zero tile scanning");
  stepCanary();

  // Toggle GZIP ON on Canary: stays IN-PLACE (!requiresConvertedCopy)
  ImGuiWindow *left_w = findWindowByLeaf("##MapPropsLeft");
  activateItem(left_w, left_w->GetID("GZIP compressed OTBM##MapPropsGzip"), stepCanary);
  require(dlg.getEdit().server_family == ServerFamily::Canary &&
              dlg.getEdit().compress_gzip &&
              !dlg.isIdSpaceChanged() && !dlg.requiresConvertedCopy(),
          "Canary GZIP toggle must stay in-place without triggering Save Converted Copy");

  // Click [Apply] (left button in Pattern A [Apply] [Save] [Cancel] cluster) -> updates in-place keeping dialog open
  ImGuiWindow *dlg_win = findWindowContaining("Map Properties");
  require(dlg_win != nullptr, "Map Properties window must be rendered");
  const float footer_y = dlg_win->InnerRect.Max.y - ImGui::GetFrameHeight() * 0.5f - 2.0f;
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const float pad_x = ImGui::GetStyle().FramePadding.x * 2.0f + 16.0f;
  const float btn_w = std::max(
      Config::UI::MODAL_BUTTON_W,
      std::max({ImGui::CalcTextSize(ICON_FA_FLOPPY_DISK " Apply").x,
                ImGui::CalcTextSize(ICON_FA_CHECK " Save").x,
                ImGui::CalcTextSize("Cancel").x}) + pad_x);
  const float apply_x = dlg_win->InnerRect.Max.x - (btn_w * 2.5f + sp * 2.0f);
  clickScreenPos(stepCanary, apply_x, footer_y);
  require(ctrl.isOpen() && dlg.isOpen() &&
              canary_map.getFormatProfile().server_family == ServerFamily::Canary &&
              canary_map.isCompressed() &&
              !dlg.hasPendingChanges() &&
              t_canary->getItem(0)->hasOpaqueAttributes(),
          "[Apply] commits GZIP toggle in-place without closing or destroying opaque attrs");

  // ADR-05 workspace intent lock: GZIP toggle allowed in-place, spawn_mode change requires converted copy
  workspace_locked = true; stepCanary();
  left_w = findWindowByLeaf("##MapPropsLeft");
  activateItem(left_w, left_w->GetID("GZIP compressed OTBM##MapPropsGzip"), stepCanary);
  require(!dlg.getEdit().compress_gzip && !dlg.requiresConvertedCopy(),
          "ADR-05: GZIP toggle never triggers workspace tab conflict");

  workspace_locked = false; stepCanary();
  left_w = findWindowByLeaf("##MapPropsLeft");
  const ImGuiID adv_hdr_id = left_w->GetID("###MapPropsFormatOpts");
  ensureCollapsingHeaderOpen(left_w, adv_hdr_id, stepCanary);
  const ImGuiID fmt_seed = left_w->GetID("MapPropsFormatOptions");
  selectComboOption(left_w, ImHashStr("##SpawnFormat", 0, fmt_seed),
                    "Unified (-spawn.xml)", std::nullopt, stepCanary);
  workspace_locked = true; stepCanary();
  require(dlg.requiresConvertedCopy() && dlg.hasWorkspaceIntentConflict(),
          "ADR-05: changing spawn_mode while workspace locked triggers requiresConvertedCopy in O(1)");

  // Switch ServerFamily Canary -> TFS (8.60 items 3.20) -> ID-space change triggers [Save Converted Copy...]
  workspace_locked = false; stepCanary();
  left_w = findWindowByLeaf("##MapPropsLeft");
  selectComboOption(left_w, left_w->GetID("##ServerFamily"), "TFS", 0, stepCanary);
  setInputTextValue(left_w, ImHashStr("##ItemsMajor", 0, fmt_seed), "3", stepCanary);
  setInputTextValue(left_w, ImHashStr("##ItemsMinor", 0, fmt_seed), "20", stepCanary);
  require(dlg.requiresConvertedCopy() && dlg.isIdSpaceChanged() && dlg.isFluidMappingChanged(),
          "Switching Canary -> TFS triggers requiresConvertedCopy & fluid mapping delta in O(1)");
  ImGuiWindow *right_w = findWindowByLeaf("##MapPropsRight");
  activateItem(right_w, right_w->GetID("Remap fluid subtypes##RemapFluidSubtypes"), stepCanary);

  // Click [Save Converted Copy...] (left button in Pattern A [Save Converted Copy...] [Cancel])
  dlg_win = findWindowContaining("Map Properties");
  require(dlg_win != nullptr, "Map Properties window must be rendered for converted copy CTA");
  const float conv_btn_w = std::max(Config::UI::MODAL_BUTTON_W,
      std::max(ImGui::CalcTextSize(ICON_FA_ARROW_RIGHT_ARROW_LEFT " Save Converted Copy...").x,
               ImGui::CalcTextSize("Cancel").x) + pad_x);
  clickScreenPos(stepCanary, dlg_win->InnerRect.Max.x - (conv_btn_w * 1.5f + sp),
                 dlg_win->InnerRect.Max.y - ImGui::GetFrameHeight() * 0.5f - 2.0f);
  require(!ctrl.isOpen() && convert_calls == 1 && converted_profile.server_family == ServerFamily::Tfs &&
              converted_major == 3u && converted_minor == 20u && converted_remap_fluid &&
              canary_map.getFormatProfile().server_family == ServerFamily::Canary,
          "Save Converted Copy CTA propagates proposed profile, items version & remap_fluid_subtypes without mutating live map");

  // 4. Optional fluid subtype remap + Undo/Redo (lightweight checkbox, zero pre-scan)
  ChunkedMap fluid_map;
  fluid_map.createNew(32, 32, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  fluid_map.setFormatProfile(MapFormatProfile{.server_family = ServerFamily::Tfs,
                                              .otbm_version = OtbmVersion::V3,
                                              .fluid_mapping = FluidMapping::Tfs});
  Tile *ftile = fluid_map.getOrCreateTile({5, 5, 7});
  ftile->setGround(fx.makeItem(100)); ftile->addItem(fx.makeItem(2006, 2));
  MockDocumentSession fluid_doc(fluid_map, &fx.cd);

  MapPropertiesController fluid_ctrl;
  require(fluid_ctrl.open({&dlg, &fluid_map, nullptr, 22, &fx.cd}), "open TFS map with fluid item");
  auto stepFluid = [&]() { runImGuiFrame([&]() { fluid_ctrl.processFrame({&dlg, &fluid_doc, &fluid_doc, 22, false}); }); };
  stepFluid();
  left_w = findWindowByLeaf("##MapPropsLeft");
  ensureCollapsingHeaderOpen(left_w, adv_hdr_id, stepFluid);
  selectComboOption(left_w, ImHashStr("##FluidMapping", 0, fmt_seed), "Canary", 1, stepFluid);
  require(dlg.isFluidMappingChanged(), "Changing fluid_mapping exposes lightweight remap checkbox");
  right_w = findWindowByLeaf("##MapPropsRight");
  activateItem(right_w, right_w->GetID("Remap fluid subtypes##RemapFluidSubtypes"), stepFluid);
  pressKey(stepFluid, ImGuiKey_Enter);
  const uint16_t expected_canary_blood = translateFluidId(2u, FluidMapping::Tfs, FluidMapping::Canary);
  require(!fluid_ctrl.isOpen() && fluid_map.getFormatProfile().fluid_mapping == FluidMapping::Canary &&
              fluid_map.getTile({5, 5, 7})->getItem(0)->getSubtype() == expected_canary_blood,
          "Save with Remap fluid subtypes updates profile and translates vial subtype");
  require(!fluid_doc.undo().empty() && !fluid_doc.getHistoryManager().canUndo() &&
              fluid_map.getFormatProfile().fluid_mapping == FluidMapping::Tfs &&
              fluid_map.getTile({5, 5, 7})->getItem(0)->getSubtype() == 2u &&
              !fluid_doc.redo().empty() && !fluid_doc.getHistoryManager().canRedo() &&
              fluid_map.getFormatProfile().fluid_mapping == FluidMapping::Canary &&
              fluid_map.getTile({5, 5, 7})->getItem(0)->getSubtype() == expected_canary_blood,
          "Single atomic Undo reverts both properties & fluid subtypes and single Redo reapplies both");

  // 5. Live client_version_provider_() updates while MapPropertiesDialog stays open (no UAF)
  ChunkedMap live_tfs_map;
  live_tfs_map.createNew(32, 32, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  live_tfs_map.setFormatProfile({.server_family = ServerFamily::Tfs, .otbm_version = OtbmVersion::V3,
                                 .fluid_mapping = FluidMapping::Tfs});
  MockDocumentSession live_doc(live_tfs_map, &fx.cd);
  auto makeOtbClient = [](uint32_t idx, uint32_t ver, const char *name, uint32_t minor) {
    auto cv = std::make_unique<ClientVersion>(idx, ver, name, minor);
    cv->setDataSource(ItemDataSource::OTB);
    cv->setOtbMajor(3u);
    return cv;
  };
  auto live_cv = makeOtbClient(1u, 1098u, "TFS 10.98", 57u);
  MapPropertiesController live_ctrl;
  live_ctrl.setClientVersionProvider([&]() -> const ClientVersion * { return live_cv.get(); });
  require(live_ctrl.open({&dlg, &live_tfs_map, nullptr, 33, &fx.cd, live_cv.get()}), "open live TFS map");
  auto stepLive = [&]() { runImGuiFrame([&]() { live_ctrl.processFrame({&dlg, &live_doc, &live_doc, 33, false}); }); };
  stepLive();
  live_cv = makeOtbClient(2u, 860u, "TFS 8.60", 20u); // Free old ClientVersion while dialog open
  stepLive();
  live_cv.reset();
  stepLive();
  live_ctrl.cancel(&dlg);
}

struct ScopedTempDir {
  std::filesystem::path path;
  explicit ScopedTempDir(const std::filesystem::path &p) : path(p) {
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
  }
  ~ScopedTempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};

struct RecordingFeedbackSink final : public Core::UserFeedback::IFeedbackSink {
  std::vector<Core::UserFeedback::AlertRequest> alerts;
  std::vector<Core::UserFeedback::StatusNotice> statuses;
  void postStatus(Core::UserFeedback::StatusNotice n) override {
    statuses.push_back(std::move(n));
  }
  void postAlert(Core::UserFeedback::AlertRequest r) override {
    alerts.push_back(std::move(r));
  }
  void requestChoice(Core::UserFeedback::ChoiceRequest) override {}
  void postWarnings(Core::UserFeedback::WarningsReportRequest) override {}
  void cancelForSession(uint64_t) override {}
};

void testMapPropertiesSidecarBrowseAndMetadataFallback() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ScopedTempDir tmp(std::filesystem::temp_directory_path() /
                    "tme_map_props_sidecar_browse_test");
  std::error_code ec;
  const std::filesystem::path map_dir = tmp.path / "world";
  const std::filesystem::path sub_dir = map_dir / "sub";
  std::filesystem::create_directories(sub_dir, ec);
  require(!ec, "create temp map and sub directories");
  const std::filesystem::path map_file = map_dir / "world.otbm";

  auto browseBtnId = [](ImGuiWindow *win, const char *id) {
    return ImHashStr(ICON_FA_FOLDER_OPEN, 0, win->GetID(id));
  };

  // Unsaved map helper check
  std::string unsaved_err;
  const auto unsaved_rel =
      MapPropertiesController::resolvePickedSidecarRelativePath(
          {}, tmp.path / "any" / "leaf-house.xml", &unsaved_err);
  require(unsaved_rel == std::optional<std::string>("leaf-house.xml"),
          "unsaved map resolves picked sidecar to leaf filename");

  // 1. Saved TFS V3 map: browse house & spawn (including subfolder), reject out-of-dir, commit + undo/redo
  ChunkedMap tfs_map;
  tfs_map.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  tfs_map.setFilename(MapEditor::Utils::fromUtf8Path(map_file));
  MockDocumentSession tfs_doc(tfs_map);
  TestSupport::MockFileDialogService fd;
  RecordingFeedbackSink feedback;

  MapPropertiesDialog dlg;
  MapPropertiesController ctrl;
  ctrl.setFileDialogService(&fd);
  ctrl.setFeedbackSink(&feedback);
  require(ctrl.open({.dialog = &dlg,
                     .map = &tfs_map,
                     .session_id = 44,
                     .document = &tfs_doc,
                     .history = &tfs_doc,
                     .feedback = &feedback}),
          "open saved TFS map for sidecar browse");
  auto stepTfs = [&]() {
    runImGuiFrame([&]() {
      ctrl.processFrame({.dialog = &dlg,
                         .document = &tfs_doc,
                         .history = &tfs_doc,
                         .active_session_id = 44,
                         .show_notifications = false,
                         .feedback = &feedback});
    });
  };
  stepTfs();

  ImGuiWindow *left_w = findWindowByLeaf("##MapPropsLeft");
  require(left_w != nullptr, "MapPropsLeft exists for TFS browse test");

  fd.setNextOpenPath(map_dir / "custom-house.xml");
  activateItem(left_w, browseBtnId(left_w, "##browse_house"), stepTfs);
  fd.drainMainThreadCallbacks();
  stepTfs();
  require(fd.open_dialog_calls == 1 &&
              dlg.getEdit().house_file == "custom-house.xml",
          "browse_house sets safe relative filename");

  fd.setNextOpenPath(sub_dir / "custom-spawn.xml");
  activateItem(left_w, browseBtnId(left_w, "##browse_spawn"), stepTfs);
  fd.drainMainThreadCallbacks();
  stepTfs();
  require(fd.open_dialog_calls == 2 &&
              dlg.getEdit().spawn_file == "sub/custom-spawn.xml",
          "browse_spawn sets safe relative subfolder path with forward slashes");

  // Reject out-of-directory XML file and preserve existing house_file
  fd.setNextOpenPath(tmp.path / "outside.xml");
  activateItem(left_w, browseBtnId(left_w, "##browse_house"), stepTfs);
  fd.drainMainThreadCallbacks();
  stepTfs();
  require(fd.open_dialog_calls == 3 &&
              dlg.getEdit().house_file == "custom-house.xml" &&
              feedback.alerts.size() == 1u &&
              feedback.alerts.front().severity ==
                  Core::UserFeedback::Severity::Warning &&
              feedback.alerts.front().title == "Invalid Sidecar Location",
          "out-of-directory XML sidecar is rejected with warning alert and preserves house_file");

  pressKey(stepTfs, ImGuiKey_Enter);
  require(!ctrl.isOpen() &&
              tfs_map.getHouseFile() == "custom-house.xml" &&
              tfs_map.getSpawnFile() == "sub/custom-spawn.xml" &&
              !tfs_doc.undo().empty() &&
              tfs_map.getHouseFile().empty() &&
              tfs_map.getSpawnFile().empty() &&
              !tfs_doc.redo().empty() &&
              tfs_map.getHouseFile() == "custom-house.xml" &&
              tfs_map.getSpawnFile() == "sub/custom-spawn.xml",
          "browsed TFS sidecar paths commit and undo/redo cleanly");

  // 2. Saved Canary V5 Split + Canary Zones map: browse monster, npc, zone
  ChunkedMap canary_map;
  canary_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  canary_map.setFilename(MapEditor::Utils::fromUtf8Path(map_file));
  canary_map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .spawn_codec_id = std::string(SpawnCodecs::kCanarySplit),
      .zone_system_id = std::string(ZoneSystems::kCanary),
      .fluid_mapping = FluidMapping::Canary});
  MockDocumentSession canary_doc(canary_map);
  TestSupport::MockFileDialogService cfd;
  MapPropertiesController cctrl;
  cctrl.setFileDialogService(&cfd);
  require(cctrl.open({.dialog = &dlg,
                      .map = &canary_map,
                      .session_id = 55,
                      .document = &canary_doc,
                      .history = &canary_doc}),
          "open saved Canary map for sidecar browse");
  auto stepCanary = [&]() {
    runImGuiFrame([&]() {
      cctrl.processFrame({.dialog = &dlg,
                          .document = &canary_doc,
                          .history = &canary_doc,
                          .active_session_id = 55,
                          .show_notifications = false});
    });
  };
  stepCanary();
  left_w = findWindowByLeaf("##MapPropsLeft");
  require(left_w != nullptr, "MapPropsLeft exists for Canary browse test");

  cfd.setNextOpenPath(map_dir / "custom-monster.xml");
  activateItem(left_w, browseBtnId(left_w, "##browse_monster"), stepCanary);
  cfd.drainMainThreadCallbacks();
  stepCanary();
  cfd.setNextOpenPath(sub_dir / "custom-npc.xml");
  activateItem(left_w, browseBtnId(left_w, "##browse_npc"), stepCanary);
  cfd.drainMainThreadCallbacks();
  stepCanary();
  cfd.setNextOpenPath(sub_dir / "custom-zones.xml");
  activateItem(left_w, browseBtnId(left_w, "##browse_zone"), stepCanary);
  cfd.drainMainThreadCallbacks();
  stepCanary();

  require(dlg.getEdit().monster_file == "custom-monster.xml" &&
              dlg.getEdit().npc_file == "sub/custom-npc.xml" &&
              dlg.getEdit().zone_file == "sub/custom-zones.xml",
          "Canary Split + Zones browse buttons populate monster, npc, and zone sidecars");
  pressKey(stepCanary, ImGuiKey_Enter);
  require(!cctrl.isOpen() &&
              canary_map.getMonsterFile() == "custom-monster.xml" &&
              canary_map.getNpcFile() == "sub/custom-npc.xml" &&
              canary_map.getZoneFile() == "sub/custom-zones.xml" &&
              !canary_doc.undo().empty() &&
              canary_map.getMonsterFile().empty() &&
              canary_map.getNpcFile().empty() &&
              canary_map.getZoneFile().empty() &&
              !canary_doc.redo().empty() &&
              canary_map.getMonsterFile() == "custom-monster.xml" &&
              canary_map.getNpcFile() == "sub/custom-npc.xml" &&
              canary_map.getZoneFile() == "sub/custom-zones.xml",
          "browsed Canary sidecars commit and undo/redo cleanly");

  // 3. readMapMetadata Client Version fallback on OTBM V5 items 0.0
  Services::ClientVersionRegistry reg;
  ClientVersion reg_cv(1u, 1525u, "Canary 15.25", 4u);
  reg_cv.setDataSource(ItemDataSource::Protobuf);
  reg_cv.setOtbMajor(4u);
  reg.addClient(reg_cv);

  ClientVersion active_cv(2u, 1525u, "Active Proto 15.25", 4u);
  active_cv.setDataSource(ItemDataSource::Protobuf);
  active_cv.setOtbMajor(4u);

  const auto unknown_meta = MapPropertyService::readMapMetadata(canary_map);
  require(unknown_meta.client_version_name == "Unknown (v1525)",
          "readMapMetadata formats Unknown (v1525) when no registry or active client exists");

  const auto reg_fallback_meta =
      MapPropertyService::readMapMetadata(canary_map, &reg);
  require(reg_fallback_meta.client_version_name == "Canary 15.25 (1525)",
          "readMapMetadata falls back to findBestByVersion when items are 0.0");

  const auto active_fallback_meta =
      MapPropertyService::readMapMetadata(canary_map, &reg, &active_cv);
  require(active_fallback_meta.client_version_name ==
              "Active Proto 15.25 (1525)",
          "readMapMetadata falls back to active_client when findBestMatch returns null");
}

} // namespace

TME_TEST_MAIN(MapPropertiesAndContextUiTests) {
  try {
    testTeleportPreviewWidgetAndOverlay();
    testMapContextActionDispatcher();
    testEditorSessionUidIndexAndMapInputHooks();
    testMapPropertiesDialogAndController();
    testMapPropertiesFormatWorkflowAndO1Checks();
    testMapPropertiesSidecarBrowseAndMetadataFallback();
    std::cout << "MapPropertiesAndContextUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "MapPropertiesAndContextUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
