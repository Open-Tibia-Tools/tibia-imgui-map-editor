#pragma once

#include "Application/CallbackMediator.h"
#include "Application/DialogContainer.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/MapParityValidatorController.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/OtbmSettings.h"
#include "Services/RecentLocationsService.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/PreSaveParityGateModal.h"
#include "UI/Dialogs/UnsavedChangesModal.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MapParityValidatorUiExtra {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::UI;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

inline void requireExtra(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

struct TempDirGuard {
  fs::path path;
  explicit TempDirGuard(const char *name)
      : path(fs::temp_directory_path() / name) {
    std::error_code ec;
    fs::remove_all(path, ec);
    fs::create_directories(path);
  }
  ~TempDirGuard() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

inline void sendKey(ImGuiKey key, bool down) {
  ImGui::GetIO().AddKeyEvent(key, down);
}

inline void clickAt(auto &&step_frame, float x, float y) {
  ImGuiIO &io = ImGui::GetIO();
  io.AddMousePosEvent(x, y);
  step_frame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  step_frame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
  step_frame();
}

inline ImGuiWindow *findPopupContaining(std::string_view substr) {
  for (ImGuiWindow *w : ImGui::GetCurrentContext()->Windows) {
    if (w && w->Active &&
        std::string_view(w->Name).find(substr) != std::string_view::npos) {
      return w;
    }
  }
  return nullptr;
}

inline void testPreSaveParityGateModalStandalone() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PreSaveParityGateModal modal;

  auto makeSummary = []() {
    PreSaveGateSummary s;
    s.map_name = "GateModalTest.otbm";
    s.format_summary = "TFS (10.98) | OTBM v3 | Items 3.57";
    s.error_count = 2u;
    s.warning_count = 1u;
    s.fixable_count = 1u;
    s.top_errors.push_back(ParityIssue{
        .id = 1u,
        .rule = ParityRuleId::DeprecatedItem,
        .severity = ParitySeverity::Error,
        .position = Position{4, 4, 7},
        .message = "Deprecated item 204",
        .can_auto_fix = true,
    });
    return s;
  };

  auto clickClusterButton = [&](int btn_index_0_to_2) -> PreSaveGateResult {
    PreSaveGateResult got = PreSaveGateResult::None;
    modal.open(makeSummary());
    auto step = [&]() {
      runImGuiFrame([&]() {
        const PreSaveGateResult r = modal.render();
        if (r != PreSaveGateResult::None) got = r;
      });
    };
    step();
    step();
    ImGuiWindow *win = findPopupContaining("MapParityPreSaveGateModal");
    requireExtra(win != nullptr && modal.isOpen(),
                 "PreSaveParityGateModal popup must render");
    const ImGuiStyle &st = ImGui::GetStyle();
    const float btn_w = std::max(
        124.0f,
        std::max({ImGui::CalcTextSize(ICON_FA_LIST_CHECK " Review Issues").x,
                  ImGui::CalcTextSize(ICON_FA_FLOPPY_DISK " Save Anyway").x,
                  ImGui::CalcTextSize(ICON_FA_XMARK " Cancel").x}) +
            st.FramePadding.x * 2.0f + 16.0f);
    const float total_w = btn_w * 3.0f + st.ItemSpacing.x * 2.0f;
    const float right = win->InnerRect.Max.x - st.WindowPadding.x;
    const float start_x = right - total_w;
    const float click_x =
        start_x + (static_cast<float>(btn_index_0_to_2) + 0.5f) * btn_w +
        static_cast<float>(btn_index_0_to_2) * st.ItemSpacing.x;
    const float click_y = win->InnerRect.Max.y - st.WindowPadding.y -
                          ImGui::GetFrameHeight() * 0.5f;
    clickAt(step, click_x, click_y);
    return got;
  };

  requireExtra(
      clickClusterButton(0) == PreSaveGateResult::ReviewIssues && !modal.isOpen(),
      "Pattern A left button must return ReviewIssues");
  requireExtra(
      clickClusterButton(1) == PreSaveGateResult::SaveAnyway && !modal.isOpen(),
      "Pattern A middle button must return SaveAnyway");
  requireExtra(
      clickClusterButton(2) == PreSaveGateResult::Cancel && !modal.isOpen(),
      "Pattern A right button must return Cancel");

  modal.open(makeSummary());
  runImGuiFrame([&]() { (void)modal.render(); });
  PreSaveGateResult esc_res = PreSaveGateResult::None;
  sendKey(ImGuiKey_Escape, true);
  runImGuiFrame([&]() { esc_res = modal.render(); });
  sendKey(ImGuiKey_Escape, false);
  requireExtra(esc_res == PreSaveGateResult::Cancel && !modal.isOpen(),
               "Escape on PreSaveParityGateModal must return Cancel");
}

inline void testControllerClientReloadSafety() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));

  auto buildCat = [](bool item204_deprecated) {
    ItemDefinitionStore store;
    std::vector<ItemType> items;
    ItemType g{};
    g.server_id = 100;
    g.client_id = 100;
    g.group = ItemGroup::Ground;
    items.push_back(std::move(g));
    ItemType dep{};
    dep.server_id = 204;
    dep.client_id = 204;
    dep.group = item204_deprecated ? ItemGroup::Deprecated : ItemGroup::None;
    items.push_back(std::move(dep));
    store.setItems(std::move(items));
    return store;
  };

  auto live_catalog = std::make_unique<ItemDefinitionStore>(buildCat(true));
  uint64_t live_epoch = 1u;
  auto live_client = std::make_unique<ClientVersion>(1, 1098, "10.98", 57);
  live_client->setDataSource(ItemDataSource::OTB);
  live_client->setOtbMajor(3);

  auto live_map = std::make_unique<ChunkedMap>();
  live_map->createNew(64, 64, 1098);
  live_map->setName("ReloadSafety");
  live_map->setFormatProfile(resolveDefaultMapFormatProfile(*live_client));
  auto ver = live_map->getVersion();
  ver.items_major_version = 3;
  ver.items_minor_version = 57;
  live_map->setVersion(ver);
  Tile *t = live_map->getOrCreateTile({4, 4, 7});
  t->emplaceGround(100, live_catalog->getItemTypeByServerId(100));
  t->addItemDirect(std::make_unique<Item>(204));
  HistoryManager hist;
  ViewSettings vs;

  MapParityValidatorController ctrl;
  ctrl.setLiveContextProvider([&]() {
    return MapParityValidatorController::LiveContext{
        .session_id = live_map ? 1u : 0u,
        .map = live_map.get(),
        .map_name = live_map ? live_map->getName() : std::string{},
        .catalog = live_catalog.get(),
        .catalog_epoch = live_epoch,
        .client_version = live_client.get(),
        .history = &hist,
        .view_settings = &vs,
    };
  });

  ctrl.open();
  requireExtra(ctrl.getLastReport().error_count == 1u,
               "Initial catalog must detect deprecated item 204 as 1 error");
  runImGuiFrame([&]() { ctrl.render(); });

  // Simulate client reload/switch: free old catalog & ClientVersion and
  // allocate fresh instances where item 204 is no longer deprecated.
  live_catalog.reset();
  live_client.reset();
  live_catalog = std::make_unique<ItemDefinitionStore>(buildCat(false));
  live_epoch = 2u;
  live_client = std::make_unique<ClientVersion>(2, 1098, "10.98-Reloaded", 57);
  live_client->setDataSource(ItemDataSource::OTB);
  live_client->setOtbMajor(3);

  requireExtra(ctrl.rescan().error_count == 0u,
               "LiveContextProvider must resolve reloaded catalog without UAF");
  runImGuiFrame([&]() { ctrl.render(); });

  int save_calls = 0;
  requireExtra(ctrl.requestSaveWithParityGate([&]() { ++save_calls; }) ==
                       SaveGateOutcome::ProceededImmediately &&
                   save_calls == 1,
               "Save gate after client reload must use fresh catalog and proceed");

  // Unload map & client completely while dialog stays open -> safe null handling
  live_map.reset();
  live_catalog.reset();
  live_client.reset();
  runImGuiFrame([&]() { ctrl.render(); });
  requireExtra(ctrl.rescan().empty() &&
                   ctrl.requestSaveWithParityGate([&]() { ++save_calls; }) ==
                       SaveGateOutcome::NoActiveMap &&
                   save_calls == 1,
               "Unloading map/client while open must safely clear cache without UAF");
  ctrl.close();
}

inline void testInactiveTabSaveBeforeCloseAndSaveAllQueue() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  TempDirGuard tmp("tme-parity-save-continuations");

  ConfigService config;
  ClientVersionRegistry versions;
  RecentLocationsService recent;
  ViewSettings view_settings;
  AppLogic::MapTabManager tabs;
  Brushes::BrushRegistry brushes;
  TilesetService tilesets(brushes);
  OtbmSettings otbm_settings;
  AppLogic::MapOperationHandler ops(config, versions, recent, view_settings,
                                    tabs, brushes, tilesets, otbm_settings);
  DialogContainer dialogs;

  auto makeCanaryErrorMap = [&](const std::string &name, const fs::path &path) {
    auto m = std::make_unique<ChunkedMap>();
    m->createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
    m->setName(name);
    m->setFilename(MapEditor::Utils::fromUtf8Path(path));
    m->setFormatProfile(MapFormatProfile{
        .server_family = ServerFamily::Canary,
        .otbm_version = OtbmVersion::V5,
        .use_attribute_map = true,
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
        .zone_system_id = std::string(ZoneSystems::kCanary),
        .fluid_mapping = FluidMapping::Canary,
    });
    return m;
  };
  auto makeCleanMap = [&](const std::string &name, const fs::path &path) {
    auto m = std::make_unique<ChunkedMap>();
    m->createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
    m->setName(name);
    m->setFilename(MapEditor::Utils::fromUtf8Path(path));
    return m;
  };

  const fs::path p0 = tmp.path / "tab0_inactive_err.otbm";
  const fs::path p1 = tmp.path / "tab1_active_clean.otbm";
  const fs::path p2 = tmp.path / "tab2_err.otbm";
  tabs.openMap(makeCanaryErrorMap("tab0_err", p0), p0);
  tabs.openMap(makeCleanMap("tab1_clean", p1), p1);
  tabs.getSession(0)->setModified(true);
  tabs.getSession(1)->setModified(true);
  tabs.setActiveTab(1); // Tab 0 is INACTIVE, Tab 1 is ACTIVE!

  auto &parity_ctrl = dialogs.map_parity_validator_controller;
  parity_ctrl.setLiveContextProvider([&]() {
    auto *s = tabs.getActiveSession();
    return MapParityValidatorController::LiveContext{
        .session_id = s ? s->getID() : 0u,
        .map = s ? s->getMap() : nullptr,
        .map_name = s ? s->getDisplayName() : std::string{},
        .history = s ? &s->getHistoryManager() : nullptr,
        .view_settings = &view_settings,
    };
  });
  ops.setPreSaveGateCallback(
      [&](AppLogic::EditorSession &sess, std::function<void()> on_proceed,
          std::function<void()> on_cancel) {
        MapParityValidatorController::LiveContext live{
            .session_id = sess.getID(),
            .map = sess.getMap(),
            .map_name = sess.getDisplayName(),
            .history = &sess.getHistoryManager(),
            .view_settings = &view_settings,
        };
        (void)parity_ctrl.requestSaveWithParityGateFor(
            live, std::move(on_proceed), std::move(on_cancel));
      });

  std::vector<int> closed_indices;
  CallbackMediator::Context med_ctx{
      .tab_manager = &tabs,
      .map_operations = &ops,
      .dialogs = &dialogs,
      .unsaved_modal = &dialogs.unsaved_changes,
      .request_close_tab = [&](int idx) { closed_indices.push_back(idx); },
  };

  auto triggerUnsavedSaveClick = [&]() {
    auto step = [&]() {
      runImGuiFrame([&]() { (void)dialogs.unsaved_changes.render(); });
    };
    step();
    step();
    ImGuiWindow *win = findPopupContaining("UnsavedChangesModal");
    requireExtra(win != nullptr && dialogs.unsaved_changes.isOpen(),
                 "UnsavedChangesModal must open for dirty inactive tab");
    const ImGuiStyle &st = ImGui::GetStyle();
    const float btn_w = std::max(
        100.0f,
        std::max({ImGui::CalcTextSize(ICON_FA_FLOPPY_DISK " Save").x,
                  ImGui::CalcTextSize(ICON_FA_TRASH " Discard").x,
                  ImGui::CalcTextSize(ICON_FA_XMARK " Cancel").x}) +
            st.FramePadding.x * 2.0f + 16.0f);
    const float total_w = btn_w * 3.0f + st.ItemSpacing.x * 2.0f;
    const float save_x =
        (win->InnerRect.Max.x - st.WindowPadding.x - total_w) + btn_w * 0.5f;
    const float save_y = win->InnerRect.Max.y - st.WindowPadding.y -
                         ImGui::GetFrameHeight() * 0.5f;
    clickAt(step, save_x, save_y);
  };

  // 1) Inactive-tab Save-Before-Close: Cancel aborts; SaveAnyway saves & closes Tab 0 only
  CallbackMediator::requestCloseTabWithUnsavedCheck(med_ctx, 0);
  triggerUnsavedSaveClick();
  requireExtra(parity_ctrl.isPreSaveGateOpen() &&
                   parity_ctrl.getPreSaveGateModal().getSummary().map_name ==
                       "tab0_inactive_err*" &&
                   !fs::exists(p0) && !fs::exists(p1) && closed_indices.empty(),
               "Closing dirty inactive Tab 0 must gate Tab 0 (not active Tab 1) without closing yet");
  parity_ctrl.handlePreSaveGateResult(PreSaveGateResult::Cancel);
  requireExtra(!parity_ctrl.isPreSaveGateOpen() && !fs::exists(p0) &&
                   tabs.getSession(0)->isModified() && closed_indices.empty(),
               "Cancel in Pre-Save Gate must abort inactive tab save & close");

  CallbackMediator::requestCloseTabWithUnsavedCheck(med_ctx, 0);
  triggerUnsavedSaveClick();
  requireExtra(parity_ctrl.isPreSaveGateOpen(),
               "Second Save-Before-Close attempt must re-open Pre-Save Gate");
  parity_ctrl.handlePreSaveGateResult(PreSaveGateResult::SaveAnyway);
  requireExtra(!parity_ctrl.isPreSaveGateOpen() && fs::exists(p0) &&
                   !tabs.getSession(0)->isModified() &&
                   closed_indices.size() == 1u && closed_indices[0] == 0 &&
                   !fs::exists(p1) && tabs.getSession(1)->isModified(),
               "SaveAnyway must save Tab 0, close Tab 0 via on_saved, and leave active Tab 1 untouched");

  // 2) Save All queue across 3 tabs: Tab 0 (error), Tab 1 (clean), Tab 2 (error)
  std::error_code ec;
  fs::remove(p0, ec);
  tabs.openMap(makeCanaryErrorMap("tab2_err", p2), p2);
  tabs.getSession(0)->setModified(true);
  tabs.getSession(1)->setModified(true);
  tabs.getSession(2)->setModified(true);

  int all_done = 0;
  int all_cancelled = 0;
  ops.handleSaveAllMaps([&]() { ++all_done; }, [&]() { ++all_cancelled; });
  requireExtra(ops.isSaveAllInProgress() && parity_ctrl.isPreSaveGateOpen() &&
                   !fs::exists(p0) && !fs::exists(p1) && !fs::exists(p2),
               "Save All must pause on Tab 0 Pre-Save Gate");

  parity_ctrl.handlePreSaveGateResult(PreSaveGateResult::SaveAnyway);
  requireExtra(ops.isSaveAllInProgress() && parity_ctrl.isPreSaveGateOpen() &&
                   fs::exists(p0) && !tabs.getSession(0)->isModified() &&
                   fs::exists(p1) && !tabs.getSession(1)->isModified() &&
                   !fs::exists(p2) && tabs.getSession(2)->isModified() &&
                   all_done == 0 && all_cancelled == 0,
               "After Tab 0 SaveAnyway, Save All queue must advance past Tab 1 and pause on Tab 2");

  parity_ctrl.handlePreSaveGateResult(PreSaveGateResult::SaveAnyway);
  requireExtra(!ops.isSaveAllInProgress() && !parity_ctrl.isPreSaveGateOpen() &&
                   fs::exists(p2) && !tabs.getSession(2)->isModified() &&
                   all_done == 1 && all_cancelled == 0,
               "After Tab 2 SaveAnyway, Save All queue must complete cleanly");

  // 3) Save All halting cleanly on Cancel
  fs::remove(p0, ec);
  fs::remove(p1, ec);
  fs::remove(p2, ec);
  tabs.getSession(0)->setModified(true);
  tabs.getSession(1)->setModified(true);
  ops.handleSaveAllMaps([&]() { ++all_done; }, [&]() { ++all_cancelled; });
  requireExtra(ops.isSaveAllInProgress() && parity_ctrl.isPreSaveGateOpen(),
               "Second Save All must pause on Tab 0");
  parity_ctrl.handlePreSaveGateResult(PreSaveGateResult::Cancel);
  requireExtra(!ops.isSaveAllInProgress() && !parity_ctrl.isPreSaveGateOpen() &&
                   !fs::exists(p0) && !fs::exists(p1) && all_done == 1 &&
                   all_cancelled == 1,
               "Cancel in Pre-Save Gate must halt Save All queue cleanly");
}

} // namespace MapParityValidatorUiExtra
