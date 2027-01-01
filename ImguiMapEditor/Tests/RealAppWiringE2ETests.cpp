#include "Application/AppStateManager.h"
#include "Application/AppWiringContext.h"
#include "Application/CallbackMediator.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/Frame/RenderOrchestrator.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/PersistenceManager.h"
#include "Application/PlatformManager.h"
#include "Application/PropertiesWiring.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Application/SessionLifecycleManager.h"
#include "Application/SessionWiringService.h"
#include "Application/UIComponentContainer.h"
#include "Application/UIFactory.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/ReplaceController.h"
#include "Controllers/StartupController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/IPlatformPaths.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/MapInstance.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include "IO/Otbm/OtbmWriter.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/SecondaryClientData.h"
#include "Services/SettingsRegistry.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/AppWiringTestRig.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/SyntheticClientFixtures.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Map/MapPanel.h"
#include "UI/Panels/SearchResultsPanel.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include "Tests/TestEntry.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using Core::UserFeedback::AsyncOperationSpec;
using Core::UserFeedback::IProgressReporter;
using Core::UserFeedback::JobState;
using Core::UserFeedback::Severity;
using PropertiesUiTestSupport::activateItem;
using PropertiesUiTestSupport::activePopupWindow;
using PropertiesUiTestSupport::findTabItemId;
using PropertiesUiTestSupport::findWindowByLeaf;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::selectComboOption;
using PropertiesUiTestSupport::setInputTextValue;
using Services::UserFeedback::ModalKind;

void writeSyntheticDataPack(const fs::path &data_root,
                            std::string_view pack_name) {
  const fs::path pack_dir = data_root / Utils::toUtf8Path(pack_name);
  TestSupport::writeTestFile(
      pack_dir / "borders.xml",
      "<materials>\n"
      "  <border id=\"1\" type=\"optional\" group=\"1\">\n"
      "    <borderitem edge=\"n\" item=\"101\"/>\n"
      "  </border>\n"
      "</materials>\n");
  TestSupport::writeTestFile(
      pack_dir / "brushes.xml",
      "<materials>\n"
      "  <brush name=\"e2e_grass\" type=\"ground\" server_lookid=\"100\">\n"
      "    <item id=\"100\" chance=\"10\"/>\n"
      "    <border align=\"outer\" id=\"1\" ground_equivalent=\"100\"/>\n"
      "  </brush>\n"
      "</materials>\n");
  TestSupport::writeTestFile(
      pack_dir / "palettes.xml",
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<palettes>\n"
      "  <palette name=\"Terrain\"><tileset/></palette>\n"
      "  <palette name=\"Raw\"><tileset/></palette>\n"
      "</palettes>\n");
  TestSupport::writeTestFile(
      pack_dir / "creatures.xml",
      "<creatures>\n"
      "  <creature name=\"Orc\" type=\"monster\" looktype=\"1\"/>\n"
      "</creatures>\n");
  TestSupport::writeTestFile(
      pack_dir / "materials.xml",
      "<materials>\n"
      "  <metaitem id=\"80\"/>\n"
      "  <metaitem id=\"81\"/>\n"
      "  <metaitem id=\"82\"/>\n"
      "  <metaitem id=\"83\"/>\n"
      "  <metaitem id=\"84\"/>\n"
      "  <metaitem id=\"85\"/>\n"
      "  <metaitem id=\"86\"/>\n"
      "  <metaitem id=\"87\"/>\n"
      "  <metaitem id=\"88\"/>\n"
      "  <metaitem id=\"89\"/>\n"
      "  <borders><include file=\"borders.xml\"/></borders>\n"
      "  <brushes><include file=\"brushes.xml\"/></brushes>\n"
      "  <creatures><include file=\"creatures.xml\"/></creatures>\n"
      "</materials>\n");
}

struct RealAppWiringRig : TestSupport::AppWiringTestRig {
  explicit RealAppWiringRig(
      std::string_view temp_prefix,
      std::chrono::milliseconds modal_delay =
          AppLogic::OperationCoordinator::kDefaultDeferredOpenDelay,
      AppLogic::OperationCoordinator::ClockFn clock_fn = {})
      : AppWiringTestRig(temp_prefix,
                         Options{.modal_delay = modal_delay,
                                 .clock_fn = std::move(clock_fn)}) {}

  uint32_t registerSyntheticClient(const fs::path &client_dir,
                                   std::string_view pack_name = "e2e_pack") {
    TestSupport::writeMinimalDatSprAndOtb(client_dir);
    writeSyntheticDataPack(tmp.path / "data", pack_name);

    Domain::ClientVersion cv;
    cv.setIndex(1u);
    cv.setVersion(1098u);
    cv.setName("Synthetic E2E 1098");
    cv.setClientPath(client_dir);
    cv.setDataSource(Domain::ItemDataSource::DAT);
    cv.setDataDirectory(std::string(pack_name));
    cv.setDatFormat(Domain::DatFormat::Format1057);
    cv.setExtendedOverride(true);
    cv.setFrameDurationsOverride(false);
    cv.setFrameGroupsOverride(false);
    cv.setDatSignature(TestSupport::kSyntheticDatSig);
    cv.setSprSignature(TestSupport::kSyntheticSprSig);
    cv.setOtbMajor(3u);
    cv.setOtbVersion(57u);

    auto &reg = settings_registry.getVersionRegistry();
    require(reg.addClient(cv), "Failed to register synthetic client profile");
    return reg.getAllVersions().back()->getIndex();
  }
};

void writeSimpleTestMap(const fs::path &map_path) {
  std::error_code ec;
  fs::create_directories(map_path.parent_path(), ec);
  Domain::ChunkedMap map;
  map.createNew(64, 64, 1098, 2, 3, 57, "Real E2E map");
  auto *t1 = map.getOrCreateTile(10, 10, 7);
  t1->setGround(std::make_unique<Domain::Item>(100u));
  t1->addItem(std::make_unique<Domain::Item>(101u));
  t1->addItem(std::make_unique<Domain::Item>(102u));
  auto *t2 = map.getOrCreateTile(11, 10, 7);
  t2->setGround(std::make_unique<Domain::Item>(100u));
  const auto wr = IO::OtbmWriter::write(map_path, map);
  require(wr.success, "Failed writing test OTBM map: " + wr.error);
}

// ============================================================================
// Scenario 1: Full Production Lifecycle
// Startup -> Async OTBM Load (materials.xml/<metaitem>) -> Dirty Edit ->
// Real Async Save -> CloseFlow ReturnToStartup -> Reload -> Clean Shutdown
// ============================================================================
void testScenario1FullProductionLifecycle() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1440.0f, 900.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  RealAppWiringRig rig("tme_real_e2e_lifecycle");
  const fs::path client_dir = rig.tmp.path / "client";
  const uint32_t client_idx = rig.registerSyntheticClient(client_dir);
  const fs::path map_path = rig.tmp.path / "maps" / "e2e_world.otbm";
  writeSimpleTestMap(map_path);

  require(rig.state_manager.isInStartupState(), "Must begin in Startup state");

  // 1. Open through REAL MapOperationHandler -> MapLoadingService ->
  //    OperationCoordinator -> CallbackMediator -> SessionWiringService.
  rig.ui.map_operations->handleOpenRecentMap(map_path, client_idx, true, true);
  require(rig.op_coord.isRunning() && rig.op_coord.locksClientRegistries(),
          "Async OTBM Stage-1 client load must lock ClientRegistries on real OperationCoordinator");
  rig.drainOperations();

  require(rig.state_manager.isInState(AppStateManager::State::Editor),
          "Must transition to Editor state after real async load");
  require(rig.tab_manager.getTabCount() == 1, "Expected 1 active tab");

  auto *cd = rig.version_manager.getClientData();
  require(cd != nullptr, "ClientVersionManager must own ClientDataService");
  require(cd->getItemDefinitionStore().isCatalogSealed(),
          "ItemDefinitionStore must be sealed after Stage-1 materials commit");

  for (uint16_t meta_id = 80u; meta_id <= 89u; ++meta_id) {
    require(cd->getItemTypeByServerId(meta_id) != nullptr,
            "MetaItem must resolve by server_id");
    bool in_items = false;
    for (const auto &entry : cd->getItemDefinitionStore().getItemTypes()) {
      if (entry.server_id == meta_id) {
        in_items = true;
        break;
      }
    }
    require(in_items,
            "MetaItem must be present in ItemDefinitionStore::getItemTypes()");
  }

  auto *session = rig.tab_manager.getActiveSession();
  require(session != nullptr && session->getMap() != nullptr,
          "Active session and map must be valid");
  size_t checked_items = 0;
  session->getMap()->forEachTile([&](const Domain::Tile *t) {
    if (!t) return;
    if (const auto *g = t->getGround()) {
      require(g->getType() == cd->getItemTypeByServerId(g->getServerId()),
              "Ground Item::type_ pointer must match ItemDefinitionStore");
      ++checked_items;
    }
    for (const auto &it : t->getItems()) {
      if (!it) continue;
      require(it->getType() == cd->getItemTypeByServerId(it->getServerId()),
              "Stacked Item::type_ pointer must match ItemDefinitionStore");
      ++checked_items;
    }
  });
  require(checked_items >= 3u, "Expected verified live items on loaded map");

  // Open session-bound dialogs to verify deactivateWorkspace closes/detaches all
  rig.dialogs.set_outfit.open(Domain::PreviewPlayerProfile{}, nullptr);
  rig.dialogs.import_map.show();
  rig.dialogs.export_minimap.show(Utils::fromUtf8Path(rig.tmp.path), "mm", 7);
  rig.dialogs.spawn_validator_dialog.open(false);
  require(rig.dialogs.set_outfit.isOpen() && rig.dialogs.import_map.isOpen() &&
              rig.dialogs.export_minimap.isOpen() &&
              rig.dialogs.spawn_validator_dialog.isOpen(),
          "Session dialogs must open prior to workspace deactivation");

  // 2. Dirty edit + CloseFlowCoordinator ReturnToStartup + REAL async save
  auto *edit_tile = session->getMap()->getOrCreateTile(11, 10, 7);
  auto added = std::make_unique<Domain::Item>(103u);
  added->setType(cd->getItemTypeByServerId(103u));
  edit_tile->addItem(std::move(added));
  session->setModified(true);
  const auto sid = session->getID();

  rig.settings_registry.getAppSettings().editorCloseAction =
      Services::EditorCloseAction::ReturnToStartupMenu;
  rig.close_flow->requestWindowClose();
  require(rig.close_flow->state() ==
              AppLogic::CloseFlowCoordinator::State::PromptingMaps,
          "CloseFlow must prompt for dirty map");

  const auto save_prompt = rig.feedback_service.frontModal();
  require(save_prompt != nullptr && save_prompt->kind == ModalKind::Choice &&
              save_prompt->title == "Unsaved Changes",
          "Expected 'Unsaved Changes' choice modal");
  require(rig.feedback_service.resolveFrontChoice(0u, save_prompt->id),
          "Resolving [Save] on Unsaved Changes failed");

  // Worker completion drains strictly on main thread in tick(), so right after
  // starting async save the OperationCoordinator MUST hold the session lock
  // WITHOUT locking ClientRegistries (Issue #49).
  require(rig.op_coord.isRunning() && !rig.op_coord.locksClientRegistries(),
          "Real MapSaveCoordinator::performSaveAsync must run on OperationCoordinator without ClientRegistries lock");
  rig.drainOperations();
  require(rig.close_flow->state() ==
              AppLogic::CloseFlowCoordinator::State::ReadyToCommit,
          "CloseFlow must advance to ReadyToCommit after async save completes");

  rig.processDeferred();

  // 3. Verify clean return to Startup & P2-9 secondary-client provider intact
  require(rig.state_manager.isInStartupState() && !rig.quit_requested,
          "ReturnToStartupMenu must transition back to Startup without exit");
  require(rig.tab_manager.getTabCount() == 0, "All tabs must be closed");
  require(rig.version_manager.getClientData() == nullptr &&
              rig.version_manager.getSpriteManager() == nullptr,
          "ClientVersionManager must release primary client resources");
  require(!rig.dialogs.set_outfit.isOpen() &&
              !rig.dialogs.spawn_validator_dialog.isOpen() &&
              !rig.dialogs.spawn_validator_dialog.isScanning() &&
              !rig.dialogs.import_map.isOpen() &&
              !rig.dialogs.export_minimap.isOpen(),
          "deactivateWorkspace must close/detach session dialogs");

  // P2-9 regression: verify dialogs.preferences secondary-client provider is
  // STILL bound to version_manager after deactivateWorkspace()!
  {
    auto sec = std::make_unique<Services::SecondaryClientData>();
    const auto sres = sec->loadFromFolder(
        client_dir, rig.settings_registry.getVersionRegistry());
    require(sres.success, "Synthetic secondary client load failed: " + sres.error);
    rig.version_manager.setSecondaryClient(std::move(sec));

    rig.dialogs.preferences.show();
    rig.renderHeadlessFrame();
    rig.renderHeadlessFrame();
    ImGuiWindow *prefs_win = findWindowContaining("###PreferencesDialog");
    require(prefs_win != nullptr, "PreferencesDialog must open in Startup");
    const ImGuiID sec_tab = findTabItemId(prefs_win, 2);
    require(sec_tab != 0, "Secondary Client tab must exist");
    activateItem(prefs_win, sec_tab, [&]() { rig.renderHeadlessFrame(); });

    imgui.clipboard.clear();
    ImGui::NewFrame();
    ImGui::LogToClipboard(0);
    rig.render_orchestrator.render(rig.makeContext());
    require(imgui.clipboard.find("Secondary Client Active") !=
                std::string::npos,
            "P2-9 regression: PreferencesDialog secondary-client provider must "
            "remain bound after deactivateWorkspace()");
    activateItem(prefs_win, prefs_win->GetID(ICON_FA_XMARK " Close"),
                 [&]() { rig.renderHeadlessFrame(); });
    require(!rig.dialogs.preferences.isOpen(),
            "PreferencesDialog must close cleanly before reload");
    rig.version_manager.clearSecondaryClient();
  }

  // 4. Reload saved map a second time through the exact same REAL pipeline
  rig.ui.map_operations->handleOpenRecentMap(map_path, client_idx, true, true);
  require(rig.op_coord.isRunning(), "Second async OTBM load must run async");
  rig.drainOperations();

  require(rig.state_manager.isInState(AppStateManager::State::Editor) &&
              rig.tab_manager.getTabCount() == 1,
          "Reloaded map must re-enter Editor state with 1 tab");
  auto *cd2 = rig.version_manager.getClientData();
  auto *reloaded_map = rig.tab_manager.getActiveSession()->getMap();
  require(cd2 != nullptr && cd2->getItemDefinitionStore().isCatalogSealed() &&
              reloaded_map != nullptr,
          "Reloaded client catalog must be sealed and map valid");
  const auto *persisted_tile = reloaded_map->getTile(11, 10, 7);
  require(persisted_tile != nullptr && persisted_tile->getItemCount() == 1u &&
              persisted_tile->getItem(0)->getServerId() == 103u &&
              persisted_tile->getItem(0)->getType() ==
                  cd2->getItemTypeByServerId(103u),
          "Mutated tile item 103 must persist across async save and reload "
          "with valid ItemType*");

  // 4b. Exercise async MockFileDialogService -> MapSaveCoordinator Save As
  const fs::path save_as_path = rig.tmp.path / "maps" / "e2e_world_copy.otbm";
  rig.mock_file_dialogs.setNextSavePath(save_as_path);
  rig.ui.map_operations->handleSaveAsMap();
  rig.mock_file_dialogs.drainMainThreadCallbacks();
  require(rig.op_coord.isRunning(),
          "Save As via MockFileDialogService must run async save on OperationCoordinator");
  rig.drainOperations();
  std::error_code copy_ec;
  require(fs::is_regular_file(save_as_path, copy_ec) && !copy_ec,
          "Save As via MockFileDialogService must write target OTBM file");

  // 5. Explicit clean shutdown order (extractAllSessions before releaseAll)
  rig.cleanShutdown();
  require(rig.tab_manager.getTabCount() == 0 &&
              rig.rendering_manager.getRenderer() == nullptr &&
              rig.version_manager.getClientData() == nullptr &&
              !rig.op_coord.isRunning(),
          "Clean shutdown must release sessions, renderer, and client data");
  std::cout << "[PASS] Scenario 1: Full production lifecycle (load -> edit -> "
               "async save -> close -> reload -> shutdown)\n";
}

// ============================================================================
// Scenario 2: Real RenderOrchestrator Read-Freeze & Top-Most Modal Arbitration
// ============================================================================
void testScenario2RenderOrchestratorReadFreezeAndModalArbitration() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1440.0f, 900.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  using Clock = AppLogic::OperationCoordinator::Clock;
  auto fake_now = Clock::time_point{std::chrono::milliseconds{1000}};

  struct WorkerGate {
    std::promise<void> started;
    std::promise<void> release;
    std::shared_future<void> release_future = release.get_future().share();
    std::atomic<bool> released{false};
    void signalRelease() noexcept {
      if (!released.exchange(true)) {
        try {
          release.set_value();
        } catch (...) {
        }
      }
    }
  };
  auto gate = std::make_shared<WorkerGate>();
  struct ScopedGateRelease {
    std::shared_ptr<WorkerGate> g;
    ~ScopedGateRelease() {
      if (g) g->signalRelease();
    }
  } gate_guard{gate};

  RealAppWiringRig rig("tme_real_e2e_render_orch",
                       std::chrono::milliseconds{150},
                       [&fake_now]() { return fake_now; });
  const uint32_t client_idx =
      rig.registerSyntheticClient(rig.tmp.path / "client");
  const fs::path map_path = rig.tmp.path / "maps" / "orch_world.otbm";
  writeSimpleTestMap(map_path);

  rig.ui.map_operations->handleOpenRecentMap(map_path, client_idx, true, true);
  rig.drainOperations();
  require(rig.state_manager.isInState(AppStateManager::State::Editor) &&
              rig.tab_manager.getActiveSession() != nullptr,
          "Scenario 2 must load into Editor state");
  const auto active_sid = rig.tab_manager.getActiveSession()->getID();

  auto step = [&]() { rig.renderHeadlessFrame(); };
  step();

  // 2A: Blocking op past 150ms + queued FeedbackService modal ->
  //     ProgressModal renders, FeedbackModalHost defers without eviction!
  auto started_fut = gate->started.get_future();
  require(
      rig.op_coord.startAsync(AsyncOperationSpec{
          .title = "Exporting World",
          .initial_stage = "Writing chunks...",
          .cancellable = true,
          .determinate = true,
          .session_id = active_sid,
          .worker =
              [gate](IProgressReporter &reporter) -> JobState {
                reporter.report(0.45f, "Writing chunks...");
                try {
                  gate->started.set_value();
                } catch (...) {
                }
                while (!reporter.isCancelled() &&
                       gate->release_future.wait_for(
                           std::chrono::milliseconds{2}) !=
                           std::future_status::ready) {
                }
                return reporter.isCancelled() ? JobState::Cancelled
                                              : JobState::Completed;
              },
      }),
      "Blocking operation must start on OperationCoordinator");
  require(started_fut.wait_for(std::chrono::seconds{5}) ==
              std::future_status::ready,
          "Blocking worker must enter wait state");

  rig.feedback_service.postAlert({
      .severity = Severity::Warning,
      .title = "Deferred Feedback Alert",
      .summary = "Must wait until ProgressModal closes.",
      .source = "E2E",
  });

  // Advance fake clock past 150ms deferred-open threshold
  fake_now += std::chrono::milliseconds{200};
  require(rig.op_coord.shouldShowProgressModal() && rig.op_coord.isRunning(),
          "OperationCoordinator must show ProgressModal while operation is running");

  step();
  step();
  require(rig.dialogs.progress_modal.isOpen() &&
              findWindowContaining("###ProgressModal") != nullptr,
          "RenderOrchestrator must render ProgressModal past 150ms threshold");
  require(!rig.dialogs.feedback_modal_host.isModalOpen() &&
              rig.feedback_service.hasPendingModals(),
          "FeedbackModalHost must defer while ProgressModal is active without "
          "evicting pending modal");

  // Complete blocking op -> ProgressModal closes -> FeedbackModalHost renders!
  gate->signalRelease();
  rig.drainOperations();
  step();
  step();
  require(!rig.dialogs.progress_modal.isOpen(),
          "ProgressModal must close once operation finishes");
  require(rig.dialogs.feedback_modal_host.isModalOpen() &&
              findWindowContaining("###FeedbackAlertModal") != nullptr,
          "Deferred FeedbackModalHost alert must render cleanly once "
          "ProgressModal finishes");
  const auto alert_snap = rig.feedback_service.frontModal();
  require(alert_snap != nullptr &&
              rig.feedback_service.resolveFrontAlert(alert_snap->id),
          "Resolving deferred alert failed");
  step();
  require(!rig.dialogs.feedback_modal_host.isModalOpen(),
          "FeedbackModalHost must clear after resolution");

  // 2B: ExportMinimapDialog + PreferencesDialog + HotkeyEditorModal open
  //     simultaneously behind FeedbackModalHost -> ZERO eviction / ghost state!
  rig.dialogs.export_minimap.show(Utils::fromUtf8Path(rig.tmp.path), "mm_arb", 7);
  rig.dialogs.preferences.show();
  step();
  step();

  ImGuiWindow *prefs_win = findWindowContaining("###PreferencesDialog");
  require(prefs_win != nullptr && rig.dialogs.preferences.isOpen() &&
              rig.dialogs.export_minimap.isOpen(),
          "Both ExportMinimapDialog and PreferencesDialog must open");
  const ImGuiID hk_tab_id = findTabItemId(prefs_win, 1);
  require(hk_tab_id != 0, "Hotkeys tab item must exist");
  activateItem(prefs_win, hk_tab_id, step);

  ImGuiWindow *hk_body = findWindowByLeaf("##PrefsHotkeysBody");
  require(hk_body != nullptr, "##PrefsHotkeysBody must exist");
  activateItem(hk_body, hk_body->GetID(ICON_FA_KEYBOARD " Open Keyboard Editor"),
               step);
  step();
  ImGuiWindow *hk_win = findWindowContaining("###HotkeyEditorModal");
  require(hk_win != nullptr && hk_win->Active,
          "HotkeyEditorModal must open alongside PreferencesDialog");

  rig.feedback_service.postAlert({
      .severity = Severity::Info,
      .title = "Top Modal Arbitration",
      .summary = "Background dialogs must remain intact.",
      .source = "E2E",
  });
  for (int i = 0; i < 3; ++i) {
    step();
    ImGuiWindow *hk_check = findWindowContaining("###HotkeyEditorModal");
    require(rig.dialogs.feedback_modal_host.isModalOpen() &&
                activePopupWindow() != nullptr &&
                rig.dialogs.export_minimap.isOpen() &&
                rig.dialogs.preferences.isOpen() && hk_check != nullptr &&
                hk_check->Active,
            "ExportMinimapDialog, PreferencesDialog, and HotkeyEditorModal "
            "must all remain open behind FeedbackModalHost (zero eviction)");
  }

  const auto top_snap = rig.feedback_service.frontModal();
  require(top_snap != nullptr &&
              rig.feedback_service.resolveFrontAlert(top_snap->id),
          "Resolving top arbitration alert failed");
  step();
  step();
  ImGuiWindow *hk_after = findWindowContaining("###HotkeyEditorModal");
  require(!rig.dialogs.feedback_modal_host.isModalOpen() &&
              rig.dialogs.export_minimap.isOpen() &&
              rig.dialogs.preferences.isOpen() && hk_after != nullptr &&
              hk_after->Active,
          "All background work dialogs must remain intact after FeedbackModalHost "
          "closes");

  std::cout << "[PASS] Scenario 2: RenderOrchestrator Read-Freeze & top-most "
               "modal arbitration\n";
}

// ============================================================================
// Scenario 3: Replace Clean Tab Close + PreferencesEditorTab +
//             PreferencesSecondaryClientTab Async Load on OperationCoordinator
// ============================================================================
void testScenario3ReplaceCloseAndPreferencesWiring() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1440.0f, 900.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  RealAppWiringRig rig("tme_real_e2e_replace_prefs");
  const fs::path client_dir = rig.tmp.path / "client";
  const uint32_t client_idx = rig.registerSyntheticClient(client_dir);
  const fs::path map_path = rig.tmp.path / "maps" / "replace_world.otbm";
  writeSimpleTestMap(map_path);

  rig.ui.map_operations->handleOpenRecentMap(map_path, client_idx, true, true);
  rig.drainOperations();
  auto *session = rig.tab_manager.getActiveSession();
  require(session != nullptr, "Scenario 3 map must load");
  const auto sid = session->getID();

  auto step = [&]() { rig.renderHeadlessFrame(); };
  step();

  // 3A: Closing clean map with unnamed Replace rules closes directly without nagging
  rig.ui.replace_controller->open(sid);
  const std::array<uint16_t, 1> src_items{100u};
  require(rig.ui.replace_controller->addRulesWithSources(sid, src_items) == 1u,
          "Adding unnamed Replace rule failed");
  rig.close_flow->requestCloseTab(sid);
  require(!rig.feedback_service.hasPendingModals() &&
              rig.close_flow->state() ==
                  AppLogic::CloseFlowCoordinator::State::ReadyToCommit,
          "Closing clean tab with unnamed Replace rules must proceed directly without draft guard");
  rig.processDeferred();
  require(rig.tab_manager.getTabCount() == 0 &&
              rig.state_manager.isInStartupState(),
          "CloseFlow commit must close tab and return to Startup");

  // 3B: PreferencesEditorTab toggles sync to AppSettings + FeedbackService
  rig.dialogs.preferences.show();
  step();
  step();
  ImGuiWindow *prefs_win = findWindowContaining("###PreferencesDialog");
  ImGuiWindow *editor_body = findWindowByLeaf("##PrefsEditorBody");
  require(prefs_win != nullptr && editor_body != nullptr,
          "PreferencesDialog Editor tab must open");

  selectComboOption(
      editor_body, editor_body->GetID("When closing editor:##EditorCloseAction"),
      "Exit application", 1, step);
  require(rig.settings_registry.getAppSettings().editorCloseAction ==
              Services::EditorCloseAction::ExitApplication,
          "editorCloseAction combo must update AppSettings");

  activateItem(
      editor_body,
      editor_body->GetID("Always create timestamped map backups on save"),
      step);
  require(rig.settings_registry.getAppSettings().alwaysMakeBackup,
          "alwaysMakeBackup checkbox must update AppSettings");

  // 3C: PreferencesSecondaryClientTab async load via DialogCallbackWiring +
  //     OperationCoordinator (error, cancel, and success paths!)
  const ImGuiID sec_tab_id = findTabItemId(prefs_win, 2);
  require(sec_tab_id != 0, "Secondary Client tab must exist");
  activateItem(prefs_win, sec_tab_id, step);
  ImGuiWindow *sec_body = findWindowByLeaf("##PrefsSecondaryBody");
  require(sec_body != nullptr, "##PrefsSecondaryBody must exist");

  // Error path: empty/invalid folder -> runs on OperationCoordinator, sets banner
  const fs::path bad_dir = rig.tmp.path / "empty_secondary";
  std::error_code ec;
  fs::create_directories(bad_dir, ec);
  setInputTextValue(sec_body, sec_body->GetID("##FolderPath"),
                    Utils::toGenericUtf8Path(bad_dir).c_str(), step);
  activateItem(sec_body,
               sec_body->GetID(ICON_FA_DOWNLOAD " Load Secondary Client"),
               step);
  require(rig.op_coord.isRunning(),
          "Secondary client load must execute on OperationCoordinator");
  rig.drainOperations();
  step();
  require(!rig.version_manager.hasSecondaryClient(),
          "Invalid folder must not install SecondaryClientData");
  {
    imgui.clipboard.clear();
    ImGui::NewFrame();
    ImGui::LogToClipboard(0);
    rig.render_orchestrator.render(rig.makeContext());
    require(imgui.clipboard.find("Secondary Client Load Failed") !=
                std::string::npos,
            "Failed secondary load must render inline error banner");
  }

  // Cancel path: valid client folder -> requestCancel before tick drains!
  sec_body = findWindowByLeaf("##PrefsSecondaryBody");
  setInputTextValue(sec_body, sec_body->GetID("##FolderPath"),
                    Utils::toGenericUtf8Path(client_dir).c_str(), step);
  activateItem(sec_body,
               sec_body->GetID(ICON_FA_DOWNLOAD " Load Secondary Client"),
               step);
  require(rig.op_coord.isRunning(),
          "Valid secondary load must start on OperationCoordinator");
  rig.op_coord.requestCancel();
  rig.drainOperations();
  step();
  require(!rig.version_manager.hasSecondaryClient(),
          "Cancelled secondary client load must not install client");

  // Success path: load valid synthetic client through OperationCoordinator
  sec_body = findWindowByLeaf("##PrefsSecondaryBody");
  activateItem(sec_body,
               sec_body->GetID(ICON_FA_DOWNLOAD " Load Secondary Client"),
               step);
  require(rig.op_coord.isRunning(),
          "Success secondary load must start on OperationCoordinator");
  rig.drainOperations();
  step();
  require(rig.version_manager.hasSecondaryClient() &&
              rig.version_manager.getSecondaryClient()->isLoaded() &&
              rig.version_manager.getSecondaryClient()->getItemCount() >= 4u,
          "Secondary client must load asynchronously and attach to "
          "ClientVersionManager");

  std::cout << "[PASS] Scenario 3: Replace clean close, "
               "PreferencesEditorTab sync & SecondaryClient async load\n";
}

// ============================================================================
// Scenario 4: PlatformManager::formatWindowTitle & syncWindowTitle
// ============================================================================
void testScenario4PlatformManagerWindowTitleSync() {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(32, 32, 1098);
  auto doc = std::make_unique<Domain::MapInstance>(std::move(map));
  AppLogic::EditorSession session(std::move(doc), 42u, nullptr);

  // Startup ignores active session; Editor with nullptr falls back to base title
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Startup,
                                             nullptr) == "Tibia Map Editor",
          "Startup title with null session mismatch");
  const fs::path ptbr_path = Utils::toUtf8Path(
      "C:/mapas/pasta;teste/mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito.otbm");
  session.setFilePath(ptbr_path);
  session.setModified(true);

  PlatformManager pm;
  require(pm.lastSyncedWindowTitle().empty(),
          "Fresh PlatformManager must start with empty synced title");
  pm.syncWindowTitle(AppStateManager::State::Startup, nullptr);
  require(pm.lastSyncedWindowTitle() == "Tibia Map Editor",
          "First Startup title sync must record base title");
  pm.syncWindowTitle(AppStateManager::State::Startup, nullptr);
  require(pm.lastSyncedWindowTitle() == "Tibia Map Editor",
          "Repeat Startup syncWindowTitle must preserve base title");
  pm.syncWindowTitle(AppStateManager::State::Editor, &session);
  require(pm.lastSyncedWindowTitle() ==
              "mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito* - Tibia Map Editor",
          "Dirty Editor syncWindowTitle must update cached title");
  session.setModified(false);
  pm.syncWindowTitle(AppStateManager::State::Editor, &session);
  require(pm.lastSyncedWindowTitle() ==
              "mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito - Tibia Map Editor",
          "Clean Editor transition must strip '*'");
  pm.syncWindowTitle(AppStateManager::State::Startup, nullptr);
  require(pm.lastSyncedWindowTitle() == "Tibia Map Editor",
          "Return to Startup must restore base title");

  std::cout << "[PASS] Scenario 4: PlatformManager::syncWindowTitle\n";
}

// ============================================================================
// Scenario 5: MapCallbackWiring tab switch preserves distinct ViewState
// ============================================================================
void testScenario5TabSwitchPreservesViewState() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1440.0f, 900.0f));
  RealAppWiringRig rig("tme_real_e2e_tab_view_state");
  auto makeMap = []() {
    auto m = std::make_unique<Domain::ChunkedMap>();
    m->createNew(512, 512, 1098);
    return m;
  };
  const int tab_a = rig.tab_manager.openMap(makeMap());
  auto *mp = rig.ui.map_panel.get();
  mp->setCurrentFloor(4);
  mp->setZoom(2.0f);
  mp->setCameraPosition(120.0f, 130.0f);

  const int tab_b = rig.tab_manager.openMap(makeMap());
  require(rig.tab_manager.getSession(tab_b) != nullptr, "Tab B must exist");
  mp->setCurrentFloor(11);
  mp->setZoom(0.5f);
  mp->setCameraPosition(310.0f, 320.0f);

  rig.tab_manager.setActiveTab(tab_a);
  require(mp->getCurrentFloor() == 4 &&
              std::abs(mp->getZoom() - 2.0f) < 0.001f &&
              std::abs(mp->getCameraPosition().x - 120.0f) < 0.01f &&
              std::abs(mp->getCameraPosition().y - 130.0f) < 0.01f,
          "Switching to tab A must restore A's floor/zoom/camera without aliasing tab B");

  rig.tab_manager.setActiveTab(tab_b);
  require(mp->getCurrentFloor() == 11 &&
              std::abs(mp->getZoom() - 0.5f) < 0.001f &&
              std::abs(mp->getCameraPosition().x - 310.0f) < 0.01f &&
              std::abs(mp->getCameraPosition().y - 320.0f) < 0.01f,
          "Switching back to tab B must restore B's floor/zoom/camera");
  std::cout << "[PASS] Scenario 5: Tab switch preserves distinct ViewState\n";
}

// ============================================================================
// Scenario 6: Issue #49 - Async Save & Stage-1 Client Load Preserve Docked
//             Panels, Ribbon Contents, Open Dialogs & Multi-Tab State
// ============================================================================
void testScenario6AsyncSaveAndClientLoadPreserveDockedPanelsAndRibbon() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1440.0f, 900.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  using Clock = AppLogic::OperationCoordinator::Clock;
  using Core::UserFeedback::OperationResourceLock;
  auto fake_now = Clock::time_point{std::chrono::milliseconds{2000}};

  struct WorkerGate {
    std::promise<void> started;
    std::promise<void> release;
    std::shared_future<void> release_future = release.get_future().share();
    std::atomic<bool> released{false};
    void signalRelease() noexcept {
      if (!released.exchange(true)) {
        try {
          release.set_value();
        } catch (...) {
        }
      }
    }
  };

  auto launchGatedOp = [&](RealAppWiringRig &rig, std::string title,
                           OperationResourceLock locks) {
    auto gate = std::make_shared<WorkerGate>();
    auto started_fut = gate->started.get_future();
    const bool ok = rig.op_coord.startAsync(AsyncOperationSpec{
        .title = std::move(title),
        .initial_stage = "Working...",
        .cancellable = true,
        .determinate = true,
        .resource_locks = locks,
        .worker =
            [gate](IProgressReporter &reporter) -> JobState {
              reporter.report(0.5f, "Working...");
              try {
                gate->started.set_value();
              } catch (...) {
              }
              while (!reporter.isCancelled() &&
                     gate->release_future.wait_for(
                         std::chrono::milliseconds{2}) !=
                         std::future_status::ready) {
              }
              return reporter.isCancelled() ? JobState::Cancelled
                                            : JobState::Completed;
            },
    });
    require(ok, "Gated async operation failed to start");
    require(started_fut.wait_for(std::chrono::seconds{5}) ==
                std::future_status::ready,
            "Gated worker failed to enter wait state");
    return gate;
  };

  RealAppWiringRig rig("tme_real_e2e_issue49",
                       std::chrono::milliseconds{150},
                       [&fake_now]() { return fake_now; });
  const uint32_t client_idx =
      rig.registerSyntheticClient(rig.tmp.path / "client");
  const fs::path map_path = rig.tmp.path / "maps" / "issue49_world.otbm";
  writeSimpleTestMap(map_path);

  rig.ui.map_operations->handleOpenRecentMap(map_path, client_idx, true, true);
  rig.drainOperations();
  require(rig.state_manager.isInState(AppStateManager::State::Editor) &&
              rig.tab_manager.getActiveSession() != nullptr,
          "Scenario 6 must load into Editor state");

  // Multi-tab safety: open a second tab so save runs with 2 open maps.
  auto second_map = std::make_unique<Domain::ChunkedMap>();
  second_map->createNew(64, 64, 1098, 2, 3, 57, "Second tab map");
  (void)rig.tab_manager.openMap(std::move(second_map),
                                rig.tmp.path / "maps" / "second_tab.otbm");
  require(rig.tab_manager.getTabCount() == 2,
          "Scenario 6 must keep 2 open tabs");

  auto &vs = rig.settings_registry.getViewSettings();
  vs.show_minimap_window = true;
  vs.show_brush_settings = true;
  vs.show_browse_tile = true;
  if (rig.ui.palette_window_manager &&
      !rig.ui.palette_window_manager->arePalettesVisible()) {
    rig.ui.palette_window_manager->toggleShowPalettes();
  }
  if (rig.ui.search_results_panel) {
    rig.ui.search_results_panel->open();
  }

  // Open floating work dialogs + SpawnValidator (with a real groundless
  // monster issue) + ReplaceDialog (with 1 rule) to verify zero blinking out
  // and strict read-only suppression during the <150ms pre-popup save window.
  auto *active_session = rig.tab_manager.getActiveSession();
  require(active_session != nullptr && active_session->getMap() != nullptr,
          "Active session must exist before Scenario 6 setup");
  const auto active_sid = active_session->getID();
  const Domain::Position bad_monster_pos{15, 15, 7};
  {
    auto *neighbor_tile = active_session->getMap()->getOrCreateTile(16, 15, 7);
    neighbor_tile->setGround(std::make_unique<Domain::Item>(100u));
    auto *bad_tile = active_session->getMap()->getOrCreateTile(bad_monster_pos);
    bad_tile->setSpawn(std::make_unique<Domain::Spawn>(bad_monster_pos, 1));
    auto orc = std::make_unique<Domain::Creature>();
    orc->name = "Orc";
    orc->is_npc = false;
    orc->spawn_time = 60;
    bad_tile->setMonster(std::move(orc));
  }
  rig.dialogs.spawn_validator_dialog.open(true);
  rig.ui.replace_controller->open(active_sid);
  const std::array<uint16_t, 1> replace_src{100u};
  require(rig.ui.replace_controller->addRulesWithSources(active_sid,
                                                         replace_src) == 1u,
          "Adding Replace rule in Scenario 6 failed");
  rig.dialogs.export_minimap.show(Utils::fromUtf8Path(rig.tmp.path), "mm49", 7);
  rig.dialogs.bulk_spawn_value.open(UI::BulkSpawnValueDialog::Options{
      .title = "Change Spawn Size###Issue49BulkSpawn",
      .summary = "Selected spawns: 1",
      .field_label = "Spawn size (radius):",
      .min_value = 1,
      .max_value = 15,
      .initial_value = 2,
  });

  auto step = [&]() { rig.renderHeadlessFrame(); };
  step();
  step();

  // Select issue #1 in SpawnValidatorDialog so Delete exercises removeIssue().
  {
    ImGuiWindow *sv_win = findWindowContaining("###SpawnValidatorDialog");
    ImGuiWindow *sv_tbl = findWindowContaining("##SpawnIssuesTable");
    require(sv_win != nullptr && sv_tbl != nullptr,
            "SpawnValidator window and issues table must exist");
    ImGui::FocusWindow(sv_win);
    step();
    const float row1_x = sv_tbl->Pos.x + 24.0f;
    const float row1_y = sv_tbl->Pos.y + ImGui::GetFrameHeight() + 10.0f;
    PropertiesUiTestSupport::clickScreenPos(step, row1_x, row1_y);
  }
  step();

  // Locate main dockspace and explicitly dock all 5 workspace panels into
  // distinct splits so each stays un-tabbed, visible, and has non-zero DockId.
  ImGuiContext &g = *GImGui;
  ImGuiID main_dockspace_id = 0;
  for (int n = 0; n < g.DockContext.Nodes.Data.Size; ++n) {
    auto *node = static_cast<ImGuiDockNode *>(g.DockContext.Nodes.Data[n].val_p);
    if (node && node->IsDockSpace() && node->HostWindow) {
      main_dockspace_id = node->ID;
      break;
    }
  }
  require(main_dockspace_id != 0, "Main dockspace must exist in Editor state");

  ImGuiWindow *palette_win_init = findWindowContaining("###PaletteWindow_1");
  require(palette_win_init != nullptr, "PaletteWindow_1 must exist");
  const std::string palette_win_name = palette_win_init->Name;

  ImGuiID left_id = 0, center_id = 0, right_id = 0;
  ImGuiID left_top = 0, left_bot = 0;
  ImGuiID right_top = 0, right_mid = 0, right_bot = 0;
  ImGui::DockBuilderSplitNode(main_dockspace_id, ImGuiDir_Left, 0.22f, &left_id,
                              &center_id);
  ImGui::DockBuilderSplitNode(center_id, ImGuiDir_Right, 0.28f, &right_id,
                              &center_id);
  ImGui::DockBuilderSplitNode(left_id, ImGuiDir_Up, 0.55f, &left_top,
                              &left_bot);
  ImGui::DockBuilderSplitNode(right_id, ImGuiDir_Up, 0.34f, &right_top,
                              &right_mid);
  ImGui::DockBuilderSplitNode(right_mid, ImGuiDir_Up, 0.50f, &right_mid,
                              &right_bot);

  ImGui::DockBuilderDockWindow(palette_win_name.c_str(), left_top);
  ImGui::DockBuilderDockWindow("Brush settings###BrushSettings", left_bot);
  ImGui::DockBuilderDockWindow(ICON_FA_MAP " Minimap###MinimapWindow",
                               right_top);
  ImGui::DockBuilderDockWindow("Tile Properties###BrowseTile", right_mid);
  ImGui::DockBuilderDockWindow("Search Results###SearchResults", right_bot);
  ImGui::DockBuilderFinish(main_dockspace_id);

  step();
  step();
  step();

  const std::array<std::string_view, 6> kTrackedSuffixes = {
      "###RibbonFile",
      "###PaletteWindow_1",
      "###BrushSettings",
      "###MinimapWindow",
      "###BrowseTile",
      "###SearchResults",
  };
  std::array<ImGuiID, 6> baseline_dock_ids{};
  for (size_t i = 0; i < kTrackedSuffixes.size(); ++i) {
    ImGuiWindow *win = findWindowContaining(kTrackedSuffixes[i]);
    require(win != nullptr && win->DockId != 0 && !win->Hidden,
            std::format("Baseline docked panel '{}' must be mounted & docked",
                        kTrackedSuffixes[i]));
    baseline_dock_ids[i] = win->DockId;
  }

  auto verifyPanelsMounted = [&](const char *phase) {
    const int frame = ImGui::GetFrameCount();
    for (size_t i = 0; i < kTrackedSuffixes.size(); ++i) {
      ImGuiWindow *win = findWindowContaining(kTrackedSuffixes[i]);
      require(win != nullptr,
              std::format("{}: panel '{}' disappeared", phase,
                          kTrackedSuffixes[i]));
      require(win->LastFrameActive == frame,
              std::format("{}: panel '{}' skipped ImGui::Begin (frame {} vs {})",
                          phase, kTrackedSuffixes[i], win->LastFrameActive,
                          frame));
      require(win->DockId == baseline_dock_ids[i] && win->DockId != 0,
              std::format("{}: panel '{}' DockId changed ({} vs {})", phase,
                          kTrackedSuffixes[i], win->DockId,
                          baseline_dock_ids[i]));
      require(!win->Hidden,
              std::format("{}: panel '{}' became hidden/collapsed", phase,
                          kTrackedSuffixes[i]));
    }
  };

  auto captureFrameText = [&]() {
    imgui.clipboard.clear();
    ImGui::NewFrame();
    ImGui::LogToClipboard(0);
    rig.render_orchestrator.render(rig.makeContext());
    return imgui.clipboard;
  };

  // Phase A: Active async save (op_running = true, registries_busy = false).
  //          First test the <150ms pre-popup window where ProgressModal is not
  //          open yet: SpawnValidator Delete and Replace shortcuts/settings
  //          saves MUST be suppressed.
  auto save_gate = launchGatedOp(rig, "Saving Map", OperationResourceLock::None);
  struct ScopedGate {
    std::shared_ptr<WorkerGate> g;
    ~ScopedGate() {
      if (g) g->signalRelease();
    }
  };
  ScopedGate save_guard{save_gate};

  require(rig.op_coord.isRunning() && !rig.op_coord.locksClientRegistries(),
          "Async save phase must not lock ClientRegistries");
  {
    require(!rig.op_coord.shouldShowProgressModal(),
            "Must still be inside <150ms pre-popup delay");
    auto &io = ImGui::GetIO();
    const float prev_replace_w =
        rig.settings_registry.getAppSettings().replaceTool.window_width;

    // 1. SpawnValidatorDialog focused + Delete key -> must NOT mutate map.
    if (ImGuiWindow *sv_win = findWindowContaining("###SpawnValidatorDialog")) {
      ImGui::FocusWindow(sv_win);
    }
    io.AddKeyEvent(ImGuiKey_Delete, true);
    step();
    io.AddKeyEvent(ImGuiKey_Delete, false);
    step();
    const auto *still_there =
        active_session->getMap()->getTile(bad_monster_pos);
    require(still_there != nullptr && still_there->hasMonster(),
            "SpawnValidator Delete during <150ms AsyncSave must not mutate ChunkedMap");

    // 2. ReplaceDialog focused + Ctrl+Z / Ctrl+D / Escape + resize -> must NOT
    //    undo, duplicate, close, or mark/flush settings dirty.
    if (ImGuiWindow *rep_win = findWindowContaining("###ReplaceDialog")) {
      ImGui::FocusWindow(rep_win);
      ImGui::SetWindowSize(rep_win, ImVec2(1111.0f, 666.0f));
    }
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(ImGuiKey_Z, true);
    step();
    io.AddKeyEvent(ImGuiKey_Z, false);
    io.AddKeyEvent(ImGuiKey_D, true);
    step();
    io.AddKeyEvent(ImGuiKey_D, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    io.AddKeyEvent(ImGuiKey_Escape, true);
    step();
    io.AddKeyEvent(ImGuiKey_Escape, false);
    step();

    const auto *rep_state = rig.ui.replace_controller->findSessionState(active_sid);
    require(rep_state != nullptr && rep_state->rule_model.getRuleCount() == 1u,
            "ReplaceMediator must suppress Ctrl+Z/Ctrl+D mutations while op_running");
    require(rig.dialogs.replace_dialog.isOpen() &&
                rig.ui.replace_controller->isWindowOpen(active_sid),
            "ReplaceDialog must ignore Escape close while op_running");
    require(rig.settings_registry.getAppSettings().replaceTool.window_width ==
                prev_replace_w,
            "ReplaceDialog must not write resized window_width settings while op_running");
  }

  fake_now += std::chrono::milliseconds{200};
  for (int i = 0; i < 3; ++i) {
    step();
    verifyPanelsMounted("AsyncSave");
    ImGuiWindow *ribbon_file = findWindowContaining("###RibbonFile");
    require(ribbon_file != nullptr && ribbon_file->ContentSize.x > 50.0f,
            "Ribbon File panel content must remain rendered during async save");
    require(rig.dialogs.progress_modal.isOpen(),
            "ProgressModal must open past 150ms during async save");
    require(rig.dialogs.export_minimap.isOpen() &&
                findWindowContaining("###ExportMinimapDialog") != nullptr &&
                findWindowContaining("###ExportMinimapDialog")->LastFrameActive ==
                    ImGui::GetFrameCount(),
            "ExportMinimapDialog must remain mounted during async save");
    require(rig.dialogs.bulk_spawn_value.isOpen() &&
                findWindowContaining("###Issue49BulkSpawn") != nullptr &&
                findWindowContaining("###Issue49BulkSpawn")->LastFrameActive ==
                    ImGui::GetFrameCount(),
            "BulkSpawnValueDialog must remain mounted during async save");
    require(rig.tab_manager.getTabCount() == 2,
            "Multi-tab count must remain intact during async save");
  }
  {
    const std::string text = captureFrameText();
    require(text.find("Save As") != std::string::npos &&
                text.find("Open") != std::string::npos &&
                text.find("New") != std::string::npos,
            "Ribbon File buttons must be submitted during async save");
  }

  save_gate->signalRelease();
  rig.drainOperations();
  step();
  step();
  verifyPanelsMounted("AfterAsyncSave");

  // Non-tautology check: once save completes, pressing Delete in the focused
  // SpawnValidatorDialog with issue #1 selected actually removes the creature.
  {
    auto &io = ImGui::GetIO();
    if (ImGuiWindow *sv_win = findWindowContaining("###SpawnValidatorDialog")) {
      ImGui::FocusWindow(sv_win);
    }
    io.AddKeyEvent(ImGuiKey_Delete, true);
    step();
    io.AddKeyEvent(ImGuiKey_Delete, false);
    step();
    const auto *after_del = active_session->getMap()->getTile(bad_monster_pos);
    require(!after_del || !after_del->hasMonster(),
            "Non-tautology check: SpawnValidator Delete must remove issue once save finishes");
  }

  // Phase B: Stage-1 client load (op_running = true, registries_busy = true).
  //          All dock shells stay mounted with canonical titles without
  //          rendering Ribbon bodies.
  const std::string palette_title_before =
      findWindowContaining("###PaletteWindow_1")->Name;
  auto stage1_gate = launchGatedOp(
      rig, "Loading Client", OperationResourceLock::ClientRegistries);
  ScopedGate stage1_guard{stage1_gate};

  require(rig.op_coord.isRunning() && rig.op_coord.locksClientRegistries(),
          "Stage-1 phase must lock ClientRegistries");
  for (int i = 0; i < 2; ++i) {
    step();
    verifyPanelsMounted("RegistriesBusy");
    ImGuiWindow *pal = findWindowContaining("###PaletteWindow_1");
    require(pal != nullptr && palette_title_before == pal->Name,
            "PaletteWindow must keep its canonical title while ClientRegistries are locked");
  }
  {
    const std::string text = captureFrameText();
    require(text.find("Save As") == std::string::npos &&
                text.find("Open") == std::string::npos,
            "Ribbon panel body must be skipped while ClientRegistries are locked");
  }

  stage1_gate->signalRelease();
  rig.drainOperations();
  step();
  step();
  verifyPanelsMounted("AfterRegistriesBusy");
  {
    const std::string text = captureFrameText();
    require(text.find("Save As") != std::string::npos &&
                text.find("Open") != std::string::npos &&
                text.find("New") != std::string::npos,
            "Ribbon panel body must resume once ClientRegistries unlock");
  }

  std::cout << "[PASS] Scenario 6: Issue #49 async save & Stage-1 client load "
               "preserve docked panels, Ribbon, dialogs & multi-tab state\n";
}

} // namespace

TME_TEST_MAIN(RealAppWiringE2ETests) {
  try {
    testScenario1FullProductionLifecycle();
    testScenario2RenderOrchestratorReadFreezeAndModalArbitration();
    testScenario3ReplaceCloseAndPreferencesWiring();
    testScenario4PlatformManagerWindowTitleSync();
    testScenario5TabSwitchPreservesViewState();
    testScenario6AsyncSaveAndClientLoadPreserveDockedPanelsAndRibbon();
    std::cout << "ALL RealAppWiringE2ETests PASSED (6 scenarios)\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "RealAppWiringE2ETests FAILED: " << e.what() << "\n";
    return 1;
  }
}
