#include "Application/DialogContainer.h"
#include "Application/MapTabManager.h"
#include "Core/INotificationSink.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/MapParityValidatorController.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MenuBar.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Services/Map/MapParityTypes.h"
#include "Services/Map/MapParityValidator.h"
#include "Services/ViewSettings.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/MapParityValidatorDialog.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/IngameBoxWindow.h"

#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::UI;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

ItemDefinitionStore buildCatalog() {
  ItemDefinitionStore store;
  std::vector<ItemType> items;
  auto add = [&](uint32_t sid, uint32_t cid, ItemGroup grp,
                 ItemFlag flags = ItemFlag::None) {
    ItemType t;
    t.server_id = sid;
    t.client_id = cid;
    t.group = grp;
    t.flags = flags;
    items.push_back(std::move(t));
  };
  add(100, 100, ItemGroup::Ground);
  add(201, 201, ItemGroup::None, ItemFlag::Unpassable);
  add(204, 204, ItemGroup::Deprecated);
  store.setItems(std::move(items));
  return store;
}

ClientVersion makeClient(uint32_t id, uint32_t ver, const char *name,
                         uint32_t otb_minor, uint32_t otb_major,
                         ItemDataSource src) {
  ClientVersion cv(id, ver, name, otb_minor);
  cv.setDataSource(src);
  cv.setOtbMajor(otb_major);
  return cv;
}

ChunkedMap makeCleanTfsMap(const ClientVersion &tfs_cv) {
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  map.setName("TestWorld");
  map.setFormatProfile(resolveDefaultMapFormatProfile(tfs_cv));
  auto ver = map.getVersion();
  ver.items_major_version = 3;
  ver.items_minor_version = 57;
  map.setVersion(ver);
  return map;
}

Tile *placeGround(ChunkedMap &map, const ItemDefinitionStore &cat,
                  Position pos) {
  Tile *t = map.getOrCreateTile(pos);
  t->emplaceGround(100, cat.getItemTypeByServerId(100));
  return t;
}

void sendKey(ImGuiKey key, bool down) {
  ImGui::GetIO().AddKeyEvent(key, down);
}

void clickAt(auto &&step_frame, float x, float y) {
  ImGuiIO &io = ImGui::GetIO();
  io.AddMousePosEvent(x, y);
  step_frame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  step_frame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
  step_frame();
}

void testPreSaveGateFlows() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  const ItemDefinitionStore catalog = buildCatalog();
  const ClientVersion tfs_cv =
      makeClient(1, 1098, "10.98", 57, 3, ItemDataSource::OTB);

  std::vector<std::pair<Core::NotificationLevel, std::string>> notifications;
  ViewSettings view_settings;

  auto bindController = [&](MapParityValidatorController &ctrl, ChunkedMap &map,
                            HistoryManager &hist, uint64_t sid) {
    ctrl.bindContext({
        .session_id = sid,
        .map = &map,
        .map_name = map.getName(),
        .catalog = &catalog,
        .catalog_epoch = 1u,
        .client_version = &tfs_cv,
        .history = &hist,
        .view_settings = &view_settings,
        .on_notify =
            [&](Core::NotificationLevel lvl, std::string_view msg) {
              notifications.emplace_back(lvl, std::string(msg));
            },
        .use_toast_fallback = false,
    });
  };

  // 1) 0 errors, 0 warnings -> immediate save, no modal, no warning toast
  {
    ChunkedMap map = makeCleanTfsMap(tfs_cv);
    placeGround(map, catalog, {2, 2, 7});
    HistoryManager hist;
    MapParityValidatorController ctrl;
    bindController(ctrl, map, hist, 10u);

    int save_calls = 0;
    const SaveGateOutcome outcome =
        ctrl.requestSaveWithParityGate([&]() { ++save_calls; });
    require(outcome == SaveGateOutcome::ProceededImmediately &&
                save_calls == 1 && !ctrl.isPreSaveGateOpen() &&
                notifications.empty(),
            "0-error clean map must proceed immediately without notifications");
  }

  // 2) Warnings only -> immediate save + warning summary notification
  {
    notifications.clear();
    ChunkedMap map = makeCleanTfsMap(tfs_cv);
    Tile *warn_t = placeGround(map, catalog, {3, 3, 7});
    for (int i = 0; i < 10; ++i) {
      warn_t->addItemDirect(std::make_unique<Item>(201));
    }
    HistoryManager hist;
    MapParityValidatorController ctrl;
    bindController(ctrl, map, hist, 11u);

    int save_calls = 0;
    const SaveGateOutcome outcome =
        ctrl.requestSaveWithParityGate([&]() { ++save_calls; });
    require(outcome == SaveGateOutcome::ProceededWithWarnings &&
                save_calls == 1 && !ctrl.isPreSaveGateOpen() &&
                notifications.size() == 1u &&
                notifications[0].first == Core::NotificationLevel::Warning,
            "Warnings-only map must save immediately and emit Warning notification");
  }

  // 3) Critical errors -> Pre-Save Gate modal -> Review Issues / Save Anyway / Cancel / Esc
  {
    notifications.clear();
    ChunkedMap map = makeCleanTfsMap(tfs_cv);
    placeGround(map, catalog, {4, 4, 7})
        ->addItemDirect(std::make_unique<Item>(204)); // Deprecated error
    HistoryManager hist;
    MapParityValidatorController ctrl;
    bindController(ctrl, map, hist, 12u);

    // 3a) Review Issues opens validator dialog without saving
    int save_calls = 0;
    require(ctrl.requestSaveWithParityGate([&]() { ++save_calls; }) ==
                    SaveGateOutcome::BlockedForReview &&
                save_calls == 0 && ctrl.isPreSaveGateOpen() && !ctrl.isOpen(),
            "Error map must open Pre-Save Gate modal and defer save");
    require(ctrl.getDialog().getPreSaveGateSummary().error_count == 1u &&
                ctrl.getDialog().getPreSaveGateSummary().top_errors.size() == 1u,
            "Pre-Save Gate summary must include critical errors");

    runImGuiFrame([&]() { ctrl.render(); });
    ctrl.getDialog().closePreSaveGate();
    ctrl.handlePreSaveGateResult(PreSaveGateResult::ReviewIssues);
    require(save_calls == 0 && ctrl.isOpen(),
            "Review Issues must open full validator dialog without saving");
    runImGuiFrame([&]() { ctrl.render(); });
    ctrl.close();

    // 3b) Save Anyway invokes pending callback exactly once
    require(ctrl.requestSaveWithParityGate([&]() { ++save_calls; }) ==
                SaveGateOutcome::BlockedForReview,
            "Re-triggering save gate must block again");
    runImGuiFrame([&]() { ctrl.render(); });
    ctrl.getDialog().closePreSaveGate();
    ctrl.handlePreSaveGateResult(PreSaveGateResult::SaveAnyway);
    require(save_calls == 1, "Save Anyway must invoke deferred save callback");
    // Re-invoking must be a no-op (callback cleared)
    ctrl.handlePreSaveGateResult(PreSaveGateResult::SaveAnyway);
    require(save_calls == 1, "Save Anyway callback must only fire once");

    // 3c) Cancel via Escape key inside headless ImGui aborts cleanly
    require(ctrl.requestSaveWithParityGate([&]() { ++save_calls; }) ==
                SaveGateOutcome::BlockedForReview,
            "Third save gate trigger must block");
    runImGuiFrame([&]() { ctrl.render(); });
    require(ctrl.isPreSaveGateOpen(), "Pre-Save Gate must stay open across frame");
    sendKey(ImGuiKey_Escape, true);
    runImGuiFrame([&]() { ctrl.render(); });
    sendKey(ImGuiKey_Escape, false);
    require(!ctrl.isPreSaveGateOpen() && save_calls == 1,
            "Escape must cancel Pre-Save Gate without calling save");

    // 3d) Detaching session while Pre-Save Gate is open cancels cleanly
    require(ctrl.requestSaveWithParityGate([&]() { ++save_calls; }) ==
                SaveGateOutcome::BlockedForReview,
            "Fourth save gate trigger must block");
    runImGuiFrame([&]() { ctrl.render(); });
    ctrl.detachSession(12u);
    runImGuiFrame([&]() { ctrl.render(); });
    require(!ctrl.isPreSaveGateOpen() && !ctrl.isOpen() && save_calls == 1,
            "detachSession must cancel pending Pre-Save Gate and close dialog");
  }
}

void testDialogFilteringSortingAndCallbacks() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));

  ParityScanReport report;
  report.issues.push_back(ParityIssue{
      .id = 1u,
      .rule = ParityRuleId::EmptySpawnRegion,
      .severity = ParitySeverity::Info,
      .position = Position{6, 6, 7},
      .message = "Spawn region at (6,6,7) contains 0 creatures.",
      .can_auto_fix = false,
  });
  report.issues.push_back(ParityIssue{
      .id = 2u,
      .rule = ParityRuleId::TileStackOverflow,
      .severity = ParitySeverity::Warning,
      .position = Position{5, 5, 7},
      .message = "Tile has 11 visible things.",
      .can_auto_fix = false,
  });
  report.issues.push_back(ParityIssue{
      .id = 3u,
      .rule = ParityRuleId::DeprecatedItem,
      .severity = ParitySeverity::Error,
      .position = Position{4, 4, 7},
      .message = "Item 204 belongs to ItemGroup::Deprecated.",
      .can_auto_fix = true,
  });
  report.issues.push_back(ParityIssue{
      .id = 4u,
      .rule = ParityRuleId::ZeroTileHouse,
      .severity = ParitySeverity::Error,
      .position = std::nullopt,
      .entity_id = 10u,
      .message = "House 10 has 0 tiles.",
      .can_auto_fix = true,
  });
  report.error_count = 2u;
  report.warning_count = 1u;
  report.info_count = 1u;
  report.fixable_count = 2u;

  ParityValidatorViewModel vm;
  vm.has_map = true;
  vm.map_name = "FilterTestMap";
  vm.format_summary = "TFS (10.98) | OTBM v3 | Items 3.57";
  vm.report = &report;
  vm.show_parity_overlay = true;

  int rescan_calls = 0;
  int fix_all_calls = 0;
  int close_calls = 0;
  std::optional<uint32_t> fixed_id;
  std::optional<Position> jumped_pos;
  std::optional<bool> overlay_toggled;

  ParityValidatorCallbacks cbs{
      .on_rescan = [&]() { ++rescan_calls; },
      .on_fix_issue = [&](uint32_t id) { fixed_id = id; },
      .on_fix_all_safe = [&]() { ++fix_all_calls; },
      .on_jump_to_pos = [&](const Position &p) { jumped_pos = p; },
      .on_toggle_parity_overlay = [&](bool e) { overlay_toggled = e; },
      .on_close = [&]() { ++close_calls; },
  };

  MapParityValidatorDialog dlg;
  dlg.open();
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.getLastFilteredCount() == 4u, "All filter must show 4 issues");

  dlg.setSeverityFilter(ParitySeverityFilter::Errors);
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.getLastFilteredCount() == 2u, "Errors filter must show 2 issues");

  dlg.setSeverityFilter(ParitySeverityFilter::Warnings);
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.getLastFilteredCount() == 1u, "Warnings filter must show 1 issue");

  dlg.setSeverityFilter(ParitySeverityFilter::Info);
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.getLastFilteredCount() == 1u, "Info filter must show 1 issue");

  dlg.setSeverityFilter(ParitySeverityFilter::All);
  dlg.setSearchFilter("P0-15");
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.getLastFilteredCount() == 1u, "Rule code search must match P0-15");

  dlg.setSearchFilter("4,4,7");
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.getLastFilteredCount() == 1u, "Coordinate search must match 4,4,7");

  dlg.setSearchFilter("Map");
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.getLastFilteredCount() == 1u,
          "Map search must match map-level issue with no position");

  dlg.setSearchFilter("");
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.getLastFilteredCount() == 4u, "Cleared search must restore 4 issues");

  // Render empty-report state and no-map state safely
  ParityScanReport empty_rep;
  vm.report = &empty_rep;
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.getLastFilteredCount() == 0u, "Empty report must show 0 issues");

  vm.has_map = false;
  vm.report = nullptr;
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.isOpen(), "Dialog remains open until closed");

  // Escape closes dialog and fires on_close
  sendKey(ImGuiKey_Escape, true);
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  sendKey(ImGuiKey_Escape, false);
  require(!dlg.isOpen() && close_calls == 1,
          "Escape key must close MapParityValidatorDialog and invoke on_close");
}

void testControllerFixAndHistoryUndoRedo() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  const ItemDefinitionStore catalog = buildCatalog();
  const ClientVersion tfs_cv =
      makeClient(1, 1098, "10.98", 57, 3, ItemDataSource::OTB);

  ChunkedMap map = makeCleanTfsMap(tfs_cv);
  {
    auto h = std::make_unique<House>(10);
    h->name = "EmptyHouse";
    h->town_id = 1;
    h->entry_position = Position{1, 1, 7};
    map.addHouse(std::move(h));
  }
  placeGround(map, catalog, {4, 4, 7})
      ->addItemDirect(std::make_unique<Item>(204)); // Deprecated item

  HistoryManager hist;
  ViewSettings vs;
  MapParityValidatorDialog external_dialog;
  MapParityValidator external_validator;
  MapParityValidatorController ctrl;

  int mutated_calls = 0;
  bool last_props_changed = false;
  std::vector<Core::NotificationLevel> notify_levels;

  ctrl.bindContext({
      .session_id = 42u,
      .map = &map,
      .map_name = "FixTest",
      .catalog = &catalog,
      .catalog_epoch = 1u,
      .client_version = &tfs_cv,
      .history = &hist,
      .view_settings = &vs,
      .dialog = &external_dialog,
      .validator = &external_validator,
      .on_notify =
          [&](Core::NotificationLevel lvl, std::string_view) {
            notify_levels.push_back(lvl);
          },
      .on_map_mutated =
          [&](std::span<const Position>, bool props_changed) {
            ++mutated_calls;
            last_props_changed = props_changed;
          },
      .use_toast_fallback = false,
  });

  ctrl.open();
  require(external_dialog.isOpen() && ctrl.isOpen() &&
              &ctrl.getValidator() == &external_validator &&
              ctrl.getLastReport().fixable_count == 2u,
          "Controller must bind external dialog/validator and scan on open");

  // Fix single issue (DeprecatedItem)
  uint32_t deprecated_issue_id = 0u;
  for (const auto &iss : ctrl.getLastReport().issues) {
    if (iss.rule == ParityRuleId::DeprecatedItem) {
      deprecated_issue_id = iss.id;
      break;
    }
  }
  require(deprecated_issue_id != 0u, "Must find DeprecatedItem issue ID");
  const ParityFixResult single_res = ctrl.fixIssue(deprecated_issue_id);
  require(single_res.anyChanged() && mutated_calls == 1 && !last_props_changed &&
              ctrl.getLastReport().fixable_count == 1u && hist.canUndo() &&
              !notify_levels.empty() &&
              notify_levels.back() == Core::NotificationLevel::Success,
          "fixIssue must apply single fix, notify mutation, rescan, and emit Success");

  // Fix all remaining safe issues (ZeroTileHouse)
  const ParityFixResult all_res = ctrl.fixAllSafe();
  require(all_res.anyChanged() && all_res.houses_removed == 1u &&
              mutated_calls == 2 && ctrl.getLastReport().error_count == 0u &&
              ctrl.getLastReport().fixable_count == 0u,
          "fixAllSafe must resolve remaining safe issues and rescan to 0 errors");

  // Undo both fixes cleanly
  require(!hist.undo(&map, &catalog).empty() && map.getHouse(10) != nullptr,
          "First undo must restore 0-tile house");
  require(!hist.undo(&map, &catalog).empty() &&
              map.getTile({4, 4, 7})->getItemCount() == 1u,
          "Second undo must restore deprecated item");
  require(ctrl.rescan().fixable_count == 2u,
          "Rescan after undo must restore both fixable issues");

  // Render full frame with bound controller
  runImGuiFrame([&]() { ctrl.render(); });
  ctrl.close();
}

void testMainWindowActiveMapStatusPill() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  const ClientVersion canary_cv =
      makeClient(3, 1525, "15.25", 4, 4, ItemDataSource::Protobuf);
  const ClientVersion tfs_cv =
      makeClient(1, 1098, "10.98", 57, 3, ItemDataSource::OTB);

  // 1) Static builder tests
  require(!MainWindow::buildActiveMapStatusPill(nullptr).visible,
          "Null map must produce hidden status pill");

  {
    ChunkedMap canary_map;
    canary_map.createNew(64, 64, 1525);
    MapFormatProfile p = resolveDefaultMapFormatProfile(canary_cv);
    p.otbm_version = OtbmVersion::V5;
    p.use_attribute_map = true;
    p.compress_gzip = false;
    canary_map.setFormatProfile(p);
    auto v = canary_map.getVersion();
    v.items_major_version = 4;
    v.items_minor_version = 4;
    canary_map.setVersion(v);

    ParityScanReport rep;
    rep.error_count = 2u;
    rep.warning_count = 3u;
    const ActiveMapStatusPill pill =
        MainWindow::buildActiveMapStatusPill(&canary_map, &rep, &canary_cv);
    require(pill.visible && pill.format_label == "Canary | OTBM v5" &&
                pill.has_attr_map && !pill.is_gzip && pill.error_count == 2u &&
                pill.warning_count == 3u &&
                pill.format_tooltip.find("AttrMap 128") != std::string::npos,
            "Canary OTBM v5 AttrMap pill builder mismatch");

    // Crystal: GZIP ON, AttrMap OFF
    p.use_attribute_map = false;
    p.compress_gzip = true;
    canary_map.setFormatProfile(p);
    const ActiveMapStatusPill crystal_pill =
        MainWindow::buildActiveMapStatusPill(&canary_map, nullptr, &canary_cv);
    require(crystal_pill.is_gzip && !crystal_pill.has_attr_map &&
                crystal_pill.error_count == 0u &&
                crystal_pill.warning_count == 0u,
            "Crystal GZIP pill builder mismatch");
  }

  {
    ChunkedMap tfs_map = makeCleanTfsMap(tfs_cv);
    const ActiveMapStatusPill pill =
        MainWindow::buildActiveMapStatusPill(&tfs_map, nullptr, &tfs_cv);
    require(pill.visible && pill.format_label == "TFS | OTBM v3" &&
                !pill.is_gzip && !pill.has_attr_map,
            "TFS OTBM v3 pill builder mismatch");

    MapFormatProfile srv_p;
    srv_p.server_family = ServerFamily::Srv;
    srv_p.otbm_version = OtbmVersion::V1;
    tfs_map.setFormatProfile(srv_p);
    const ActiveMapStatusPill srv_pill =
        MainWindow::buildActiveMapStatusPill(&tfs_map);
    require(srv_pill.format_label == "SRV | OTBM v1",
            "SRV OTBM v1 pill builder mismatch");

    srv_p.container_format = MapContainerFormat::Sec;
    tfs_map.setFormatProfile(srv_p);
    const ActiveMapStatusPill sec_pill =
        MainWindow::buildActiveMapStatusPill(&tfs_map);
    require(sec_pill.format_label == "SRV | SEC",
            "SRV SEC pill builder mismatch");
  }

  // 2) Live headless ImGui rendering + click callbacks in MainWindow::renderEditor()
  ViewSettings vs;
  SelectionSettings sel_settings;
  auto overlay_mgr = std::make_unique<Presentation::OverlayManager>();
  auto *overlay_raw = overlay_mgr.get();
  DialogContainer dialogs;
  UI::MapPanel map_panel(std::move(overlay_mgr));
  map_panel.setParityValidator(
      &dialogs.map_parity_validator_controller.getValidator());
  require(overlay_raw->getParityValidator() ==
              &dialogs.map_parity_validator_controller.getValidator(),
          "MapPanel::setParityValidator must forward to OverlayManager");
  UI::IngameBoxWindow ingame_box;
  AppLogic::MapTabManager tabs;
  tabs.createNewMap(32, 32, 1525);
  MenuBar menu_bar(vs, sel_settings, &map_panel, &tabs);
  MainWindow main_window(vs, map_panel, ingame_box, menu_bar, &tabs);

  int open_props_calls = 0;
  int open_parity_calls = 0;
  main_window.setOpenMapPropertiesCallback([&]() { ++open_props_calls; });
  main_window.setOpenParityValidatorCallback([&]() { ++open_parity_calls; });

  ActiveMapStatusPill pill;
  pill.format_label = "Canary | OTBM v5";
  pill.format_tooltip = "Canary (15.25) | OTBM v5 | AttrMap 128";
  pill.is_gzip = true;
  pill.has_attr_map = true;
  pill.error_count = 2u;
  pill.warning_count = 1u;
  pill.visible = true;
  main_window.setActiveMapStatusPill(pill);

  auto stepMainWindow = [&]() {
    runImGuiFrame([&]() {
      (void)main_window.renderEditor(tabs.getActiveSession()->getMap(), nullptr,
                                     nullptr);
    });
  };
  stepMainWindow();

  // Locate rendered status pill buttons in active map tab window and click them
  ImGuiWindow *tab_win = nullptr;
  for (ImGuiWindow *w : ImGui::GetCurrentContext()->Windows) {
    if (w && w->Active && std::string(w->Name).find("###MapSession") != std::string::npos) {
      tab_win = w;
      break;
    }
  }
  require(tab_win != nullptr, "Active map tab window must exist in MainWindow");

  // Size the active map tab window to realistic editor viewport width so
  // right-aligned status pills sit on the toolbar row without wrapping.
  ImGui::SetWindowPos(tab_win, ImVec2(20.0f, 40.0f));
  ImGui::SetWindowSize(tab_win, ImVec2(1100.0f, 520.0f));
  ImGui::FocusWindow(tab_win);
  stepMainWindow();

  // Also test Amber warning-only and Green 0-issue pill render paths cleanly
  pill.error_count = 0u;
  pill.warning_count = 2u;
  main_window.setActiveMapStatusPill(pill);
  stepMainWindow();

  pill.warning_count = 0u;
  main_window.setActiveMapStatusPill(pill);
  stepMainWindow();

  // Clicking right-aligned parity pill near right edge of toolbar row
  const ImGuiStyle &style = ImGui::GetStyle();
  const float toolbar_y =
      tab_win->InnerRect.Min.y + style.WindowPadding.y + 8.0f;
  const float content_right = tab_win->InnerRect.Max.x - style.WindowPadding.x;
  clickAt(stepMainWindow, content_right - 14.0f, toolbar_y);
  require(open_parity_calls == 1,
          "Clicking MainWindow parity status pill must invoke on_open_parity_validator");

  // Also test clicking format pill with compact TFS pill (no GZIP/AttrMap)
  ActiveMapStatusPill compact_pill;
  compact_pill.format_label = "TFS | OTBM v3";
  compact_pill.visible = true;
  main_window.setActiveMapStatusPill(compact_pill);
  stepMainWindow();
  clickAt(stepMainWindow, content_right - 90.0f, toolbar_y);
  require(open_props_calls == 1,
          "Clicking MainWindow format status pill must invoke on_open_map_properties");

  // Narrow-pane wrap smoke (verifies no crash/assert when pane < pills width)
  ImGui::SetWindowSize(tab_win, ImVec2(360.0f, 320.0f));
  main_window.setActiveMapStatusPill(pill);
  stepMainWindow();
}

} // namespace

int main() {
  try {
    testPreSaveGateFlows();
    testDialogFilteringSortingAndCallbacks();
    testControllerFixAndHistoryUndoRedo();
    testMainWindowActiveMapStatusPill();
    std::cout << "MapParityValidatorUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MapParityValidatorUiTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
