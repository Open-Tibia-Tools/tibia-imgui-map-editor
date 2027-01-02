#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/MapParityValidatorController.h"
#include "Services/Map/MapParityTypes.h"
#include "Tests/MapParityValidatorUiExtraCases.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/MapParityValidatorDialog.h"
#include "UI/Dialogs/SpawnValidatorDialog.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include "Tests/TestEntry.h"

#include <cstdint>
#include <imgui.h>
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

void sendKey(ImGuiKey key, bool down) { ImGui::GetIO().AddKeyEvent(key, down); }

void testDialogFilteringSortingAndCallbacks() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ParityScanReport report;
  report.issues = {
      {.id = 1u, .rule = ParityRuleId::EmptySpawnRegion, .severity = ParitySeverity::Info,
       .position = Position{6, 6, 7}, .message = "Spawn region at (6,6,7) empty."},
      {.id = 2u, .rule = ParityRuleId::TileStackOverflow, .severity = ParitySeverity::Warning,
       .position = Position{5, 5, 7}, .message = "Tile has 11 visible things."},
      {.id = 3u, .rule = ParityRuleId::DeprecatedItem, .severity = ParitySeverity::Error,
       .position = Position{4, 4, 7}, .message = "Item 204 deprecated.", .can_auto_fix = true},
      {.id = 4u, .rule = ParityRuleId::ZeroTileHouse, .severity = ParitySeverity::Error,
       .position = std::nullopt, .entity_id = 10u, .message = "House 10 has 0 tiles.",
       .can_auto_fix = true},
  };
  report.error_count = 2u;
  report.warning_count = 1u;
  report.info_count = 1u;
  report.fixable_count = 2u;

  ParityValidatorViewModel vm{.has_map = true,
                              .map_name = "FilterTestMap",
                              .format_summary = "TFS (10.98) | OTBM v3 | Items 3.57",
                              .report = &report};
  int close_calls = 0;
  int rescan_calls = 0;
  int fix_all_calls = 0;
  ParityValidatorCallbacks cbs{
      .on_rescan = [&]() { ++rescan_calls; },
      .on_fix_all_safe = [&]() { ++fix_all_calls; },
      .on_close = [&]() { ++close_calls; },
  };

  MapParityValidatorDialog dlg;
  // Rendering while closed must be a no-op
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(!dlg.isOpen() && close_calls == 0 && rescan_calls == 0 &&
              fix_all_calls == 0,
          "Closed Map Diagnostics dialog must not emit callbacks");

  dlg.open();
  require(dlg.isOpen() && dlg.getSeverityFilter() == ParitySeverityFilter::All &&
              dlg.getSearchFilter().empty() && dlg.getSelectedIssueId() == 0u,
          "Opened dialog must start with default All filter and empty search");
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.isOpen(), "Populated report render must keep dialog open");

  ParityScanReport empty_rep;
  vm.report = &empty_rep;
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.isOpen(), "Empty report render must keep dialog open");

  dlg.reset();
  require(dlg.isOpen() && dlg.getSelectedIssueId() == 0u,
          "Reset must clear selection while preserving open state");

  vm.has_map = false;
  vm.report = nullptr;
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  sendKey(ImGuiKey_Escape, true);
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  sendKey(ImGuiKey_Escape, false);
  require(!dlg.isOpen() && close_calls == 1,
          "Escape key must close Map Diagnostics dialog and invoke on_close");
}

void testControllerOnDemandOnlyAndFixHistoryUndoRedo() {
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
      ->addItemDirect(std::make_unique<Item>(204));

  HistoryManager hist;
  MapParityValidatorController ctrl;

  ChunkedMap *active_map = &map;
  HistoryManager *active_hist = &hist;
  int provider_calls = 0;
  int mutated_calls = 0;
  uint64_t last_mutated_sid = 0u;
  bool last_props_changed = false;

  ctrl.setLiveContextProvider([&]() {
    ++provider_calls;
    return MapParityValidatorController::LiveContext{
        .session_id = 42u,
        .map = active_map,
        .map_name = "FixTest",
        .catalog = &catalog,
        .catalog_epoch = 1u,
        .client_version = &tfs_cv,
        .history = active_hist,
    };
  });
  ctrl.setCallbacks({
      .on_map_mutated = [&](uint64_t sid, std::span<const Position>,
                            bool props_changed) {
        ++mutated_calls;
        last_mutated_sid = sid;
        last_props_changed = props_changed;
      },
  });

  // Rendering while closed MUST perform ZERO automatic/background scans
  runImGuiFrame([&]() { ctrl.render(); });
  require(!ctrl.isOpen() && provider_calls == 0 &&
              ctrl.getLastReport().empty() &&
              ctrl.getLastReport().stats.chunks_total == 0u,
          "Map Diagnostics controller must NOT scan until explicitly opened");

  ctrl.open();
  require(ctrl.isOpen() && provider_calls == 1 &&
              ctrl.getLastReport().fixable_count == 2u &&
              ctrl.getLastReport().stats.chunks_total == 1u &&
              ctrl.getLastReport().stats.chunks_rescanned == 1u,
          "Controller must scan on explicit open");

  uint32_t deprecated_issue_id = 0u;
  for (const auto &iss : ctrl.getLastReport().issues) {
    if (iss.rule == ParityRuleId::DeprecatedItem) {
      deprecated_issue_id = iss.id;
      break;
    }
  }
  require(deprecated_issue_id != 0u, "Must find DeprecatedItem issue ID");
  const ParityFixResult single_res = ctrl.fixIssue(deprecated_issue_id);
  require(single_res.anyChanged() && mutated_calls == 1 &&
              last_mutated_sid == 42u && !last_props_changed &&
              ctrl.getLastReport().fixable_count == 1u && hist.canUndo(),
          "fixIssue must apply single fix, notify mutation, and rescan");

  const ParityFixResult all_res = ctrl.fixAllSafe();
  require(all_res.anyChanged() && all_res.houses_removed == 1u &&
              mutated_calls == 2 && ctrl.getLastReport().error_count == 0u &&
              ctrl.getLastReport().fixable_count == 0u,
          "fixAllSafe must resolve remaining safe issues and rescan to 0 errors");

  // Undo BOTH fixes
  require(!hist.undo(&map, &catalog).empty() && map.getHouse(10) != nullptr,
          "First undo must restore 0-tile house");
  require(!hist.undo(&map, &catalog).empty() &&
              map.getTile({4, 4, 7})->getItemCount() == 1u,
          "Second undo must restore deprecated item");
  require(ctrl.rescan().fixable_count == 2u,
          "Rescan after undo must restore both fixable issues");

  // Redo BOTH fixes
  require(!hist.redo(&map, &catalog).empty() &&
              map.getTile({4, 4, 7})->getItemCount() == 0u,
          "First redo must remove deprecated item again");
  require(!hist.redo(&map, &catalog).empty() && map.getHouse(10) == nullptr,
          "Second redo must remove 0-tile house again");
  require(ctrl.rescan().error_count == 0u &&
              ctrl.getLastReport().fixable_count == 0u,
          "Rescan after redo must return 0 errors / 0 fixable");

  runImGuiFrame([&]() { ctrl.render(); });

  // Switching live map without explicit rescan must auto-rescan in fixAllSafe()
  ChunkedMap dirty_map = makeCleanTfsMap(tfs_cv);
  auto dirty_prof = dirty_map.getFormatProfile();
  dirty_prof.compress_gzip = true;
  dirty_map.setFormatProfile(dirty_prof);
  {
    auto h = std::make_unique<House>(77);
    h->name = "EmptyDirty";
    h->town_id = 1;
    h->entry_position = Position{1, 1, 7};
    dirty_map.addHouse(std::move(h));
  }
  HistoryManager dirty_hist;
  active_map = &dirty_map;
  active_hist = &dirty_hist;
  const ParityFixResult auto_res = ctrl.fixAllSafe();
  require(auto_res.anyChanged() && auto_res.houses_removed == 1u &&
              auto_res.map_properties_changed && !dirty_map.isCompressed() &&
              dirty_map.getHouse(77) == nullptr && dirty_hist.canUndo() &&
              ctrl.getLastReport().error_count == 0u,
          "Controller fixAllSafe must auto-rescan when live map changes");

  ChunkedMap clean_map = makeCleanTfsMap(tfs_cv);
  {
    auto h = std::make_unique<House>(10);
    h->name = "LiveClean";
    h->town_id = 1;
    h->entry_position = Position{1, 1, 7};
    clean_map.addHouse(std::move(h));
  }
  placeGround(clean_map, catalog, {2, 2, 7})->setHouseId(10);
  HistoryManager clean_hist;
  active_map = &clean_map;
  active_hist = &clean_hist;
  const ParityFixResult clean_res = ctrl.fixAllSafe();
  require(!clean_res.anyChanged() && !clean_hist.canUndo() &&
              clean_map.getHouse(10) != nullptr && ctrl.getLastReport().empty(),
          "Controller fixAllSafe on switched clean map must leave it untouched");

  ctrl.close();
}

void testDialogCachesFilteredAndSortedIndicesAcrossSteadyFrames() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  ParityScanReport report;
  report.revision = 1u;
  constexpr size_t kIssueCount = 20000u;
  report.issues.reserve(kIssueCount);
  for (size_t i = 0; i < kIssueCount; ++i) {
    const bool is_warn = (i % 1000u == 0u);
    report.issues.push_back(ParityIssue{
        .id = static_cast<uint32_t>(i + 1u),
        .rule = is_warn ? ParityRuleId::TileStackOverflow
                        : ParityRuleId::InvalidItemId,
        .severity = is_warn ? ParitySeverity::Warning : ParitySeverity::Error,
        .position = Domain::Position{static_cast<uint16_t>(100 + (i % 500)),
                                     static_cast<uint16_t>(200 + (i / 500)), 7},
        .message = is_warn ? "Tile has 12 visible things"
                           : "Item ID 54052 is not registered in loaded catalog.",
        .can_auto_fix = false,
    });
    if (is_warn) {
      report.warning_count++;
    } else {
      report.error_count++;
    }
  }

  MapParityValidatorDialog dlg;
  dlg.open();

  ParityValidatorViewModel vm;
  vm.has_map = true;
  vm.map_name = "huge.otbm";
  vm.format_summary = "TFS | OTBM v3";
  vm.report = &report;
  ParityValidatorCallbacks cbs{};

  // Render 10 consecutive steady-state frames on a 20k-issue report.
  for (int frame = 0; frame < 10; ++frame) {
    runImGuiFrame([&]() { dlg.render(vm, cbs); });
  }
  require(dlg.isOpen(),
          "Steady-state frames on large report must keep dialog open");

  // Bumping report revision (new scan) re-syncs cleanly across frames.
  report.revision = 2u;
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  dlg.reset();
  runImGuiFrame([&]() { dlg.render(vm, cbs); });
  require(dlg.isOpen(),
          "Revision bump and reset on large report must render cleanly");
  dlg.close();
  require(!dlg.isOpen(), "Closing dialog must clear open flag");
}

void testSpawnValidatorDialogDeferredActionsAndUndoRedo() {
  using PropertiesUiTestSupport::activateItem;
  using PropertiesUiTestSupport::clickScreenPos;
  using PropertiesUiTestSupport::findWindowContaining;
  using PropertiesUiTestSupport::openContextPopupAt;
  using PropertiesUiTestSupport::pressKey;

  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  const ItemDefinitionStore catalog = buildCatalog();
  const ClientVersion tfs_cv =
      makeClient(1, 1098, "10.98", 57, 3, ItemDataSource::OTB);
  ChunkedMap map = makeCleanTfsMap(tfs_cv);
  HistoryManager hist;

  const Position p1{10, 10, 7};
  const Position p2{11, 10, 7};
  const Position p3{12, 10, 7};
  const Position p4{13, 10, 7};

  auto spawn = std::make_unique<Spawn>(p1, 3);
  placeGround(map, catalog, p1)->setSpawn(std::move(spawn));
  placeGround(map, catalog, p2);
  placeGround(map, catalog, p4);

  auto addMonster = [&](Position pos, const char *name, int32_t spawntime) {
    Tile *t = map.getOrCreateTile(pos);
    auto m = std::make_unique<Creature>(name, false);
    m->spawn_time = spawntime;
    t->setMonster(std::move(m));
  };
  // Names exceed 24 bytes to defeat std::string SSO so issues_ reallocation
  // frees heap buffers (catching any mid-frame UAF under ASan/UBSan/Linux).
  addMonster(p1, "Ancient Scarab Overlord Alpha", 1);
  addMonster(p2, "Behemoth Destroyer Beta Prime", 2);
  addMonster(p3, "Warlock Archmage Gamma Prime", 60);
  addMonster(p4, "Dragon Lord Emperor Delta One", 3);

  size_t mutation_notifications = 0;
  std::optional<Position> last_jump;
  SpawnValidatorDialog dlg;
  SpawnValidatorDialog::Context ctx{
      .map = &map,
      .history = &hist,
      .client_data = nullptr,
      .session_id = 77u,
      .read_only = false,
      .on_jump_to_pos = [&](const Position &pos) { last_jump = pos; },
      .on_tiles_mutated =
          [&](std::span<const Position>) { ++mutation_notifications; },
  };
  auto step = [&]() { runImGuiFrame([&]() { dlg.render(ctx); }); };

  dlg.open(true);
  step();
  step();

  ImGuiWindow *sv_win = findWindowContaining("###SpawnValidatorDialog");
  ImGuiWindow *sv_left = findWindowContaining("##SpawnValLeft");
  ImGuiWindow *sv_tbl = findWindowContaining("##SpawnIssuesTable");
  require(sv_win != nullptr && sv_left != nullptr && sv_tbl != nullptr,
          "SpawnValidator window, left column, and issues table must exist");

  double last_row_click_time = -1.0;
  auto selectRow1 = [&]() {
    while (last_row_click_time >= 0.0 &&
           ImGui::GetTime() - last_row_click_time <=
               ImGui::GetIO().MouseDoubleClickTime + 0.05) {
      step();
    }
    ImGui::FocusWindow(sv_win);
    step();
    const float row1_x = sv_tbl->Pos.x + 24.0f;
    const float row1_y = sv_tbl->Pos.y + ImGui::GetFrameHeight() + 10.0f;
    clickScreenPos(step, row1_x, row1_y);
    last_row_click_time = ImGui::GetTime();
  };

  // Read-only mode must suppress Delete key and [Remove] button mutations.
  selectRow1();
  ctx.read_only = true;
  step();
  ImGui::FocusWindow(sv_win);
  pressKey(step, ImGuiKey_Delete);
  activateItem(sv_left, sv_left->GetID(ICON_FA_TRASH " Remove"), step);
  require(map.getTile(p1) && map.getTile(p1)->hasMonster() &&
              mutation_notifications == 0u && !hist.canUndo(),
          "read_only mode must suppress Delete and Remove mutations");

  ctx.read_only = false;
  step();

  // 1. [Fix Time] button on row 1 (p1): clamps spawntime to 10 on same frame.
  activateItem(sv_left, sv_left->GetID(ICON_FA_CLOCK " Fix Time"), step);
  require(map.getTile(p1) && map.getTile(p1)->getMonster() &&
              map.getTile(p1)->getMonster()->spawn_time == 10 &&
              mutation_notifications == 1u,
          "Fix Time must clamp p1 spawntime to 10 and rescan synchronously");

  // 2. Keyboard Delete on row 1 (now p2): removes monster at p2 cleanly.
  selectRow1();
  ImGui::FocusWindow(sv_win);
  pressKey(step, ImGuiKey_Delete);
  require(!map.getTile(p2) || !map.getTile(p2)->hasMonster(),
          "Delete key must remove p2 monster cleanly without UAF");
  require(mutation_notifications == 2u,
          "Delete key must emit tile mutation notification");

  // 3. Context-menu Remove on row 1 (now p3): removes mid-table without UAF.
  ImGui::FocusWindow(sv_win);
  step();
  const float row1_x = sv_tbl->Pos.x + 24.0f;
  const float row1_y = sv_tbl->Pos.y + ImGui::GetFrameHeight() + 10.0f;
  ImGuiWindow *popup = openContextPopupAt(step, row1_x, row1_y);
  require(popup != nullptr, "Row context menu popup must open on right-click");
  activateItem(popup, popup->GetID(ICON_FA_TRASH " Remove"), step);
  require(!map.getTile(p3) || !map.getTile(p3)->hasMonster(),
          "Context-menu Remove must delete p3 monster without UAF");
  require(mutation_notifications == 3u,
          "Context-menu Remove must emit tile mutation notification");

  // 4. Footer [Fix All Times] fixes p4, then [Rescan] runs cleanly.
  activateItem(sv_win, sv_win->GetID(ICON_FA_CLOCK " Fix All Times"), step);
  require(map.getTile(p4) && map.getTile(p4)->getMonster() &&
              map.getTile(p4)->getMonster()->spawn_time == 10 &&
              mutation_notifications == 4u,
          "Fix All Times must clamp p4 spawntime to 10 and rescan");
  activateItem(sv_win, sv_win->GetID(ICON_FA_ARROWS_ROTATE " Rescan"), step);
  require(!last_jump.has_value(), "No jump callback should have fired");

  // 5. Undo + redo round-trip across all 4 history operations.
  require(!hist.undo(&map, &catalog).empty() &&
              map.getTile(p4)->getMonster()->spawn_time == 3,
          "Undo 1 must restore p4 spawntime");
  require(!hist.undo(&map, &catalog).empty() && map.getTile(p3) &&
              map.getTile(p3)->hasMonster(),
          "Undo 2 must restore p3 monster");
  require(!hist.undo(&map, &catalog).empty() && map.getTile(p2) &&
              map.getTile(p2)->hasMonster(),
          "Undo 3 must restore p2 monster");
  require(!hist.undo(&map, &catalog).empty() &&
              map.getTile(p1)->getMonster()->spawn_time == 1,
          "Undo 4 must restore p1 spawntime");
  require(!hist.canUndo(), "History stack must be empty after 4 undos");

  require(!hist.redo(&map, &catalog).empty() &&
              map.getTile(p1)->getMonster()->spawn_time == 10,
          "Redo 1 must re-apply p1 spawntime fix");
  require(!hist.redo(&map, &catalog).empty() &&
              (!map.getTile(p2) || !map.getTile(p2)->hasMonster()),
          "Redo 2 must re-remove p2 monster");
  require(!hist.redo(&map, &catalog).empty() &&
              (!map.getTile(p3) || !map.getTile(p3)->hasMonster()),
          "Redo 3 must re-remove p3 monster");
  require(!hist.redo(&map, &catalog).empty() &&
              map.getTile(p4)->getMonster()->spawn_time == 10,
          "Redo 4 must re-apply p4 spawntime fix");

  // 6. [Rescan] re-discovers a newly introduced invalid spawntime without
  //    polluting the earlier 4-step history assertions.
  map.getTile(p1)->getMonster()->spawn_time = 4;
  activateItem(sv_win, sv_win->GetID(ICON_FA_ARROWS_ROTATE " Rescan"), step);
  activateItem(sv_win, sv_win->GetID(ICON_FA_CLOCK " Fix All Times"), step);
  require(map.getTile(p1)->getMonster()->spawn_time == 10 &&
              mutation_notifications == 5u,
          "Rescan must re-discover newly invalid spawntime for Fix All Times");

  // 7. Footer [Close] closes dialog cleanly.
  activateItem(sv_win, sv_win->GetID(ICON_FA_XMARK " Close"), step);
  require(!dlg.isOpen(), "Footer Close button must close SpawnValidatorDialog");
}

} // namespace

TME_TEST_MAIN(MapParityValidatorUiTests) {
  try {
    testDialogFilteringSortingAndCallbacks();
    testControllerOnDemandOnlyAndFixHistoryUndoRedo();
    testDialogCachesFilteredAndSortedIndicesAcrossSteadyFrames();
    testSpawnValidatorDialogDeferredActionsAndUndoRedo();
    MapParityValidatorUiExtra::testControllerClientReloadSafety();
    MapParityValidatorUiExtra::testDirectSaveBeforeCloseAndSaveAllWithoutModal();
    std::cout << "MapParityValidatorUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MapParityValidatorUiTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
