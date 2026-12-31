#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapCallbackWiring.h"
#include "Application/MapConversionHandler.h"
#include "Application/MapLoadingService.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapSaveCoordinator.h"
#include "Application/MapTabManager.h"
#include "Application/SessionLifecycleManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/GroundBrush.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/IPlatformPaths.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapInstance.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/CleanupController.h"
#include "Presentation/Dialogs/ExportMinimapController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Map/MinimapExportService.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/ExportMinimapDialog.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::AppLogic;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services;
using namespace MapEditor::Services::UserFeedback;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void drainCoordinator(AppLogic::OperationCoordinator &coord) {
  for (int i = 0; i < 3000 && coord.isRunning(); ++i) {
    coord.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  require(!coord.isRunning(), "OperationCoordinator failed to finish");
}

void writeTextFile(const fs::path &path, const std::string &content) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  require(out.is_open(), "Failed to create file: " + Utils::fromUtf8Path(path));
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  out.close();
  require(out.good(), "Failed writing file: " + Utils::fromUtf8Path(path));
}

struct TempPlatformPaths final : Core::IPlatformPaths {
  fs::path base_dir;
  fs::path pref_dir;
  TempPlatformPaths(fs::path base, fs::path pref)
      : base_dir(std::move(base)), pref_dir(std::move(pref)) {}
  fs::path getBaseDir() const override { return base_dir; }
  fs::path getPrefDir() const override { return pref_dir; }
};

std::unique_ptr<Domain::ChunkedMap> makeSimpleMap(const fs::path &path,
                                                  uint16_t ground_id = 100u) {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(64, 64, 1098,
                 Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57);
  map->setName("safety_map");
  map->setFilename(Utils::fromUtf8Path(path));
  if (auto *tile = map->getOrCreateTile(Domain::Position(10, 10, 7))) {
    auto item = std::make_unique<Domain::Item>(ground_id);
    tile->setGround(std::move(item));
  }
  return map;
}

void testDuplicateOpenPathDedup() {
  TestHarness::ScopedTempDir tmp("tme_safety_dedup");
  const fs::path dir = tmp.path / Utils::toUtf8Path("pasta;ação_çéóê");
  const fs::path map_a = dir / Utils::toUtf8Path("mapa;coração.otbm");
  const fs::path map_b = dir / Utils::toUtf8Path("outro.otbm");
  writeTextFile(map_a, "dummy_a");
  writeTextFile(map_b, "dummy_b");

  TempPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ConfigService config;
  config.setConfigPath(tmp.path / "config.toml");
  Services::ClientVersionRegistry registry(storage_paths);
  Services::RecentLocationsService recent;
  Services::ViewSettings view_settings;
  MapTabManager tabs;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  FeedbackService feedback;

  OperationCoordinator op_coord;
  MapOperationHandler ops(config, registry, recent, tabs,
                          brush_registry, tileset_service, op_coord);
  ops.setFeedbackSink(&feedback);

  tabs.openMap(makeSimpleMap(map_a), map_a);
  tabs.openMap(makeSimpleMap(map_b), map_b);
  require(tabs.getActiveTabIndex() == 1 && tabs.getTabCount() == 2,
          "Expected 2 tabs with tab 1 active");

  // Look up via non-normalized relative segment path
  const fs::path alias_a = dir / "." / ".." / Utils::toUtf8Path("pasta;ação_çéóê") /
                           Utils::toUtf8Path("mapa;coração.otbm");
  require(tabs.findSessionByPath(alias_a) == 0,
          "findSessionByPath must canonicalize and match tab 0");

  // Re-opening already-open path via handleSecondMapOpen or handleOpenRecentMap
  // must switch to existing tab 0 and post Info status without adding a tab!
  ops.handleSecondMapOpen(alias_a);
  require(tabs.getTabCount() == 2 && tabs.getActiveTabIndex() == 0,
          "handleSecondMapOpen on already-open map must focus existing tab");
  const auto status = feedback.activeStatus();
  require(status.has_value() && status->severity == Severity::Info &&
              status->summary.find("Switched to already-open map") !=
                  std::string::npos,
          "Duplicate open dedup must post Info status notice");

  tabs.setActiveTab(1);
  ops.handleOpenRecentMap(map_a, 0u);
  require(tabs.getTabCount() == 2 && tabs.getActiveTabIndex() == 0,
          "handleOpenRecentMap on already-open map must focus existing tab");

  std::cout << "[PASS] Duplicate open-path deduplication\n";
}

void testExternalDiskMtimeGuard() {
  TestHarness::ScopedTempDir tmp("tme_safety_mtime");
  const fs::path map_path = tmp.path / "guarded.otbm";
  const fs::path save_as_path = tmp.path / "guarded_copy.otbm";

  TempPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ClientVersionRegistry registry(storage_paths);
  Services::ViewSettings view_settings;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  MapTabManager tabs;
  MapLoadingService loader(registry, brush_registry,
                           tileset_service);
  FeedbackService feedback;
  TestSupport::MockFileDialogService file_dialogs(
      TestSupport::MockFileDialogService::DispatchMode::Immediate);

  OperationCoordinator op_coord;
  MapSaveCoordinator saver(tabs, loader, op_coord);
  saver.setFeedbackSink(&feedback);
  saver.setFileDialogService(&file_dialogs);
  saver.setStoragePaths(storage_paths);

  tabs.openMap(makeSimpleMap(map_path, 100u), map_path);
  auto *session = tabs.getSession(0);

  bool cb_called = false;
  bool cb_saved = false;

  saver.saveSessionAsync(session->getID(), [&](bool ok) {
    cb_called = true;
    cb_saved = ok;
  });
  drainCoordinator(op_coord);
  require(cb_called && cb_saved, "Initial save failed");
  require(session->getDiskMtime().has_value(),
          "Initial save must capture disk_mtime_");
  const auto initial_mtime = *session->getDiskMtime();

  // Simulate another program modifying the file on disk (bump mtime +10s)
  writeTextFile(map_path, "EXTERNAL_PROGRAM_EDIT");
  std::error_code ec;
  fs::last_write_time(map_path, initial_mtime + std::chrono::seconds(10), ec);
  require(!ec, "Failed bumping external file mtime");
  require(MapSaveCoordinator::hasExternalDiskModification(*session, map_path),
          "hasExternalDiskModification must detect changed disk mtime");

  session->setModified(true);

  // 1) Ctrl+S (saveSessionAsync) -> prompts "File Changed on Disk"; Cancel preserves external file
  cb_called = false;
  cb_saved = true;
  saver.saveSessionAsync(session->getID(), [&](bool ok) {
    cb_called = true;
    cb_saved = ok;
  });
  const auto m1 = feedback.frontModal();
  require(m1 != nullptr && m1->kind == ModalKind::Choice &&
              m1->title == "File Changed on Disk" && m1->options.size() == 3u,
          "External mtime change must post 3-option 'File Changed on Disk' ChoiceRequest");
  require(feedback.resolveFrontChoice(2u, m1->id), "Cancel click failed");
  require(cb_called && !cb_saved && session->isModified(),
          "Cancelling mtime conflict must abort save and keep modified state");
  {
    std::ifstream in(map_path, std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
    require(content == "EXTERNAL_PROGRAM_EDIT",
            "Cancelling mtime conflict must not overwrite external disk file");
  }

  // 2) Choose [Save As...] (option 1) -> writes new copy and leaves original external edit intact
  file_dialogs.next_save_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {save_as_path},
  };
  cb_called = false;
  cb_saved = false;
  saver.saveSessionAsync(session->getID(), [&](bool ok) {
    cb_called = true;
    cb_saved = ok;
  });
  const auto m2 = feedback.frontModal();
  require(m2 != nullptr && feedback.resolveFrontChoice(1u, m2->id),
          "Save As click failed");
  drainCoordinator(op_coord);
  require(cb_called && cb_saved && fs::exists(save_as_path) &&
              !session->isModified(),
          "Save As on mtime conflict must save to new path and clear modified");

  // 3) Re-point to map_path with stale mtime, choose [Overwrite Disk File] (option 0)
  session->getMap()->setFilename(Utils::fromUtf8Path(map_path));
  session->setFilePath(map_path);
  session->setDiskMtime(initial_mtime);
  session->setModified(true);
  cb_called = false;
  cb_saved = false;
  saver.saveSessionAsync(session->getID(), [&](bool ok) {
    cb_called = true;
    cb_saved = ok;
  });
  const auto m3 = feedback.frontModal();
  require(m3 != nullptr && feedback.resolveFrontChoice(0u, m3->id),
          "Overwrite click failed");
  drainCoordinator(op_coord);
  require(cb_called && cb_saved && !session->isModified() &&
              !MapSaveCoordinator::hasExternalDiskModification(*session, map_path),
          "Overwrite must write map and refresh disk_mtime_");

  std::cout << "[PASS] External disk mtime conflict guard\n";
}

void testSessionIdBackgroundAttributionAndZeroInvalidateAllOnSetModified() {
  Rendering::RenderingManager rendering;
  MapTabManager tabs;
  tabs.setRenderingManager(&rendering);

  Brushes::BrushController brush_ctrl;
  MapCallbackWiring::wire(AppWiringContext{
      .tab_manager = &tabs,
      .rendering_manager = &rendering,
  });
  MapCallbackWiring::wireBrushController(&brush_ctrl, &tabs);

  tabs.openMap(makeSimpleMap(Utils::toUtf8Path("bg.otbm")),
               Utils::toUtf8Path("bg.otbm"));
  tabs.openMap(makeSimpleMap(Utils::toUtf8Path("fg.otbm")),
               Utils::toUtf8Path("fg.otbm"));
  auto *bg = tabs.getSession(0);
  auto *fg = tabs.getSession(1);
  tabs.setActiveTab(1); // fg is active; bg is background!

  auto *bg_state = rendering.getRenderState(bg->getID());
  auto *fg_state = rendering.getRenderState(fg->getID());
  require(bg_state != nullptr && fg_state != nullptr,
          "Render states must exist for both sessions");

  const Domain::Position bg_pos(12, 14, 7);
  const int32_t cx = Domain::floorDivChunk(bg_pos.x);
  const int32_t cy = Domain::floorDivChunk(bg_pos.y);
  auto *bg_chunk = bg_state->chunk_cache.getOrCreate(cx, cy, 7);
  auto *fg_chunk = fg_state->chunk_cache.getOrCreate(cx, cy, 7);
  bg_chunk->valid = true;
  fg_chunk->valid = true;
  const uint64_t bg_gen_0 = bg_state->chunk_cache.getGlobalGeneration();
  const uint64_t fg_gen_0 = fg_state->chunk_cache.getGlobalGeneration();

  // 1) MapInstance::setModified transitions ONLY (old != new) & NEVER calls invalidateAll!
  int mod_transitions = 0;
  std::vector<bool> observed_mods;
  Domain::MapInstance standalone(makeSimpleMap(Utils::toUtf8Path("m.otbm")));
  standalone.setOnModifiedCallback([&](bool m) {
    ++mod_transitions;
    observed_mods.push_back(m);
  });
  standalone.setModified(true);
  standalone.setModified(true); // duplicate true -> must NOT fire again!
  standalone.setModified(false);
  standalone.setModified(false); // duplicate false -> must NOT fire again!
  require(mod_transitions == 2 &&
              observed_mods == std::vector<bool>({true, false}),
          "MapInstance::setModified must fire callback ONLY on transitions (old != new)");

  bg->setModified(true);
  require(bg_state->chunk_cache.getGlobalGeneration() == bg_gen_0 &&
              fg_state->chunk_cache.getGlobalGeneration() == fg_gen_0 &&
              bg_chunk->valid && fg_chunk->valid,
          "setModified(true) must NEVER trigger RenderState::invalidateAll()");
  bg->setModified(false);
  require(bg_state->chunk_cache.getGlobalGeneration() == bg_gen_0 &&
              fg_state->chunk_cache.getGlobalGeneration() == fg_gen_0 &&
              bg_chunk->valid && fg_chunk->valid,
          "setModified(false) must NEVER trigger RenderState::invalidateAll()");

  // 2) Background tab tile mutation attributes strictly to bg's SessionID!
  bg->notifyTilesMutated(std::span<const Domain::Position>(&bg_pos, 1u));
  require(bg->isModified() && !fg->isModified(),
          "Background notifyTilesMutated must mark bg modified and keep active fg clean");
  require(!bg_chunk->valid &&
              bg_state->chunk_cache.getGlobalGeneration() == bg_gen_0 &&
              fg_chunk->valid,
          "Background notifyTilesMutated must invalidate only bg chunk, not active fg");

  // 3) Undo on background session invalidates bg only without touching active fg
  bg->setModified(false);
  bg_chunk->valid = true;
  fg_chunk->valid = true;

  bg->getHistoryManager().beginOperation("Test Edit");
  bg->getHistoryManager().recordTileBefore(bg_pos, bg->getMap()->getTile(bg_pos));
  if (auto *t = bg->getMap()->getOrCreateTile(bg_pos)) {
    t->setGround(std::make_unique<Domain::Item>(100));
  }
  bg->getHistoryManager().endOperation(bg->getMap());
  bg->setModified(false);
  bg_chunk->valid = true;
  fg_chunk->valid = true;

  const std::string undone = bg->undo();
  require(!undone.empty() && !bg_chunk->valid && fg_chunk->valid &&
              !fg->isModified() &&
              bg_state->chunk_cache.getGlobalGeneration() == bg_gen_0,
          "Undo on background session must invalidate bg only without touching active fg");

  // 4) BrushController bound to bg's SessionID while fg is active must route
  // through MapCallbackWiring::wireBrushController strictly to bg, NEVER to active fg!
  bg->setModified(false);
  fg->setModified(false);
  bg_chunk->valid = true;
  fg_chunk->valid = true;
  brush_ctrl.initialize(bg->getMap(), &bg->getHistoryManager(), nullptr,
                        bg->getID());
  require(brush_ctrl.boundSessionId() == bg->getID(),
          "BrushController must store bound SessionID");
  if (auto *t = bg->getMap()->getOrCreateTile(bg_pos)) {
    auto creature = std::make_unique<Domain::Creature>("Rat", 60, 2, false);
    t->setCreature(std::move(creature));
  }
  require(brush_ctrl.rotateCreatureAt(bg_pos),
          "BrushController::rotateCreatureAt must succeed on bound bg map");
  require(bg->isModified() && !fg->isModified(),
          "MapCallbackWiring BrushController route must mark bound bg modified and keep active fg clean");
  require(!bg_chunk->valid && fg_chunk->valid &&
              bg_state->chunk_cache.getGlobalGeneration() == bg_gen_0 &&
              fg_state->chunk_cache.getGlobalGeneration() == fg_gen_0,
          "MapCallbackWiring BrushController route must invalidate only bg chunk without invalidateAll()");

  std::cout << "[PASS] SessionID background attribution & zero invalidateAll on setModified\n";
}

void testMinimapOverwriteDetectionAndAtomicStaging() {
  TestHarness::ScopedTempDir tmp("tme_safety_minimap");
  const fs::path out_dir = tmp.path / "exports";
  fs::create_directories(out_dir);

  Domain::ItemType grass_type;
  grass_type.server_id = 100u;
  grass_type.minimap_color = 24u; // Visible green minimap color

  auto map = makeSimpleMap(tmp.path / "mini.otbm", 100u);
  if (auto *tile = map->getTile(Domain::Position(10, 10, 7))) {
    if (auto *ground = tile->getGround()) {
      ground->setType(&grass_type);
    }
  }
  MinimapExportOptions png_opts;
  png_opts.format = MinimapExportFormat::Png;
  png_opts.output_dir = out_dir;
  png_opts.base_name = "world";
  png_opts.floors[7] = true;
  png_opts.export_chunks = false;
  png_opts.export_full_image = true;

  // Before export: no existing outputs
  require(MinimapExportService::collectExistingOutputPaths(*map, png_opts).empty(),
          "No existing PNG outputs expected before first export");

  // Export PNG atomically
  const auto res_png = MinimapExportService::exportMap(*map, nullptr, png_opts);
  require(res_png.success && res_png.files_written == 1 &&
              fs::exists(out_dir / "world_z7.png"),
          "PNG export failed: " + res_png.error);
  // Verify zero leftover .tmp files
  for (const auto &entry : fs::directory_iterator(out_dir)) {
    const std::string name = Utils::fromUtf8Path(entry.path().filename());
    require(name.find(".tmp.") == std::string::npos,
            "Atomic PNG staging left temp file behind: " + name);
  }

  // Second check detects collision
  const auto collisions =
      MinimapExportService::collectExistingOutputPaths(*map, png_opts);
  require(collisions.size() == 1u &&
              collisions[0].filename() == Utils::toUtf8Path("world_z7.png"),
          "collectExistingOutputPaths must detect existing world_z7.png");

  // Export OTMM atomically and verify collision detection
  MinimapExportOptions otmm_opts = png_opts;
  otmm_opts.format = MinimapExportFormat::Otmm;
  require(MinimapExportService::collectExistingOutputPaths(*map, otmm_opts).empty(),
          "No existing OTMM output expected before first export");
  const auto res_otmm = MinimapExportService::exportMap(*map, nullptr, otmm_opts);
  require(res_otmm.success && fs::exists(out_dir / "world.otmm"),
          "OTMM export failed: " + res_otmm.error);
  require(MinimapExportService::collectExistingOutputPaths(*map, otmm_opts).size() == 1u,
          "collectExistingOutputPaths must detect existing world.otmm");

  // Failed OTMM export (target path is an existing directory) must leave zero temp files!
  const fs::path bad_otmm_dir = out_dir / "blocked.otmm";
  fs::create_directories(bad_otmm_dir);
  MinimapExportOptions bad_opts = otmm_opts;
  bad_opts.base_name = "blocked";
  const auto bad_res = MinimapExportService::exportMap(*map, nullptr, bad_opts);
  require(!bad_res.success, "OTMM export over directory must fail");
  for (const auto &entry : fs::directory_iterator(out_dir)) {
    const std::string name = Utils::fromUtf8Path(entry.path().filename());
    require(name.find(".tmp.") == std::string::npos,
            "Failed OTMM export must clean up staged temp file: " + name);
  }

  std::cout << "[PASS] MinimapExportService collectExistingOutputPaths & atomic staging\n";
}

void testCleanupControllerHistoryClearAndCopy() {
  Rendering::RenderingManager rendering;
  MapTabManager tabs;
  tabs.setRenderingManager(&rendering);
  Services::ClientDataService client_data;
  FeedbackService feedback;
  Presentation::CleanupController cleanup;
  OperationCoordinator op_coord;
  cleanup.setOperationRunner(&op_coord);

  auto map = makeSimpleMap(Utils::toUtf8Path("clean.otbm"), 9999u); // 9999 = invalid server ID
  tabs.openMap(std::move(map), Utils::toUtf8Path("clean.otbm"));
  auto *session = tabs.getSession(0);

  // Push a real history entry so canUndo() == true BEFORE cleanup!
  const Domain::Position p(5, 5, 7);
  session->getHistoryManager().beginOperation("Prior Edit");
  session->getHistoryManager().recordTileBefore(p, session->getMap()->getTile(p));
  if (auto *t = session->getMap()->getOrCreateTile(p)) {
    t->setGround(std::make_unique<Domain::Item>(9999u));
  }
  session->getHistoryManager().endOperation(session->getMap());
  require(session->canUndo(), "Session must have undo entry prior to cleanup");

  const Presentation::CleanupController::Context cleanup_ctx{
      .tab_manager = &tabs,
      .client_data = &client_data,
      .rendering_manager = &rendering,
      .feedback = &feedback,
  };

  // Verify confirmation copy for all 4 non-undoable cleanups explicitly states
  // "Undo history will be cleared." and uses DestructiveAccent emphasis.
  for (const auto type : {
           Presentation::CleanupController::CleanupType::InvalidItems,
           Presentation::CleanupController::CleanupType::HouseItems,
           Presentation::CleanupController::CleanupType::InvalidZones,
           Presentation::CleanupController::CleanupType::InvalidHouses,
       }) {
    feedback.cancelAllPendingModals();
    cleanup.requestCleanup(type, cleanup_ctx);
    const auto front = feedback.frontModal();
    require(front != nullptr && front->kind == ModalKind::Choice &&
                front->message.find("Undo history will be cleared.") !=
                    std::string::npos &&
                !front->options.empty() &&
                front->options[0].emphasis == ButtonEmphasis::DestructiveAccent,
            "All 4 non-undoable cleanup confirmations must mention 'Undo history will be cleared.' with DestructiveAccent");
  }

  auto *rstate = rendering.getRenderState(session->getID());
  require(rstate != nullptr, "RenderState must exist for cleanup test session");
  const uint64_t gen_before_cleanup = rstate->chunk_cache.getGlobalGeneration();

  // Trigger InvalidItems confirmation in headless ImGui and click "Remove Items"
  feedback.cancelAllPendingModals();
  cleanup.requestCleanup(
      Presentation::CleanupController::CleanupType::InvalidItems, cleanup_ctx);
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    UI::FeedbackModalHost modal_host;
    auto step = [&]() {
      TestHarness::runImGuiFrame([&]() { modal_host.render(feedback); });
    };
    step();
    step();
    ImGuiWindow *popup = ImGui::GetTopMostAndVisiblePopupModal();
    require(popup != nullptr && modal_host.isModalOpen(),
            "Cleanup confirmation popup must be open");
    const ImGuiID btn_id = popup->GetID("###FeedbackOpt_0");
    PropertiesUiTestSupport::activateItem(popup, btn_id, step);
    step();
    require(!modal_host.isModalOpen() && !feedback.hasPendingModals(),
            "Cleanup confirmation must close after click");
  }
  drainCoordinator(op_coord);

  require(!session->canUndo(),
          "Non-undoable cleanup must clear HistoryManager");
  require(session->isModified(), "Non-undoable cleanup must mark map modified");
  require(rstate->chunk_cache.getGlobalGeneration() > gen_before_cleanup,
          "Non-undoable cleanup must invalidate full render state");

  std::cout << "[PASS] CleanupController history clear & render invalidation\n";
}

void testMapConversionHandlerDirtyGuard() {
  TestHarness::ScopedTempDir tmp("tme_safety_convert");
  const fs::path map_path = tmp.path / "conv.otbm";
  writeTextFile(map_path, "stub");

  TempPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  MapTabManager tabs;
  Services::ClientDataService client_data; // Default dataSource is OTB (non-Protobuf)
  FeedbackService feedback;
  TestSupport::MockFileDialogService file_dialogs(
      TestSupport::MockFileDialogService::DispatchMode::Immediate);

  tabs.openMap(makeSimpleMap(map_path), map_path);
  auto *session = tabs.getSession(0);
  session->setModified(true);

  OperationCoordinator op_coord;
  MapConversionHandler converter(tabs, &client_data, op_coord);
  converter.setFeedbackSink(&feedback);
  converter.setFileDialogService(&file_dialogs);
  converter.setStoragePaths(storage_paths);

  int save_calls = 0;
  converter.setSaveSessionAsyncCallback(
      [&](EditorSession::SessionID sid, std::function<void(bool)> cb) {
        ++save_calls;
        if (auto *s = tabs.findSessionById(sid)) {
          s->setModified(false);
        }
        cb(true);
      });

  // 1) Dirty map -> prompts "Unsaved Map Changes" with 3 options
  converter.convertToClientId();
  require(file_dialogs.save_dialog_calls == 0,
          "Dirty map must prompt before opening conversion save dialog");
  const auto m1 = feedback.frontModal();
  require(m1 != nullptr && m1->kind == ModalKind::Choice &&
              m1->title == "Unsaved Map Changes" && m1->options.size() == 3u &&
              m1->options[0].label == "Save & Convert" &&
              m1->options[1].label == "Convert Disk File" &&
              m1->options[2].label == "Cancel",
          "Dirty map conversion must offer [Save & Convert] [Convert Disk File] [Cancel]");

  // Cancel -> neither saves nor opens save dialog
  require(feedback.resolveFrontChoice(2u, m1->id), "Cancel failed");
  require(save_calls == 0 && file_dialogs.save_dialog_calls == 0,
          "Cancelling dirty convert must not save or open file dialog");

  // 2) Convert Disk File (option 1) -> skips save and opens file dialog directly
  converter.convertToClientId();
  const auto m2 = feedback.frontModal();
  require(m2 != nullptr && feedback.resolveFrontChoice(1u, m2->id),
          "Convert Disk File click failed");
  require(save_calls == 0 && file_dialogs.save_dialog_calls == 1,
          "Convert Disk File must bypass save and open file dialog");

  // 3) Save & Convert (option 0) -> saves map first, then opens file dialog
  converter.convertToClientId();
  const auto m3 = feedback.frontModal();
  require(m3 != nullptr && feedback.resolveFrontChoice(0u, m3->id),
          "Save & Convert click failed");
  require(save_calls == 1 && file_dialogs.save_dialog_calls == 2 &&
              !session->isModified(),
          "Save & Convert must save session then open file dialog");

  std::cout << "[PASS] MapConversionHandler dirty map guard\n";
}

void testFindSessionByPathOsCaseSensitivityAndSaveAsOpenTabDedup() {
  TestHarness::ScopedTempDir tmp("tme_safety_case_saveas");
  const fs::path upper_path = tmp.path / "World.otbm";
  const fs::path lower_path = tmp.path / "world.otbm";
  const fs::path other_path = tmp.path / "other.otbm";
  writeTextFile(upper_path, "UPPER_SENTINEL");
  writeTextFile(other_path, "OTHER_SENTINEL");
#ifndef _WIN32
  writeTextFile(lower_path, "LOWER_SENTINEL");
#endif

  TempPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ClientVersionRegistry registry(storage_paths);
  Services::ViewSettings view_settings;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  MapTabManager tabs;
  MapLoadingService loader(registry, brush_registry,
                           tileset_service);
  FeedbackService feedback;
  TestSupport::MockFileDialogService file_dialogs(
      TestSupport::MockFileDialogService::DispatchMode::Immediate);

  tabs.openMap(makeSimpleMap(upper_path), upper_path);
  tabs.openMap(makeSimpleMap(other_path), other_path);
  tabs.setActiveTab(1);

  // 1) OS case sensitivity in findSessionByPath (F-02)
#ifdef _WIN32
  require(tabs.findSessionByPath(lower_path) == 0,
          "Windows findSessionByPath must match differing case");
#else
  require(tabs.findSessionByPath(lower_path) == -1,
          "POSIX findSessionByPath must distinguish distinct case-differing files");
#endif

  // 2) Save As on Tab 1 onto Tab 0's open path must be refused (P1-6)
  OperationCoordinator op_coord;
  MapSaveCoordinator saver(tabs, loader, op_coord);
  saver.setFeedbackSink(&feedback);
  saver.setFileDialogService(&file_dialogs);
  saver.setStoragePaths(storage_paths);

  file_dialogs.next_save_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {upper_path},
  };
  tabs.getSession(1)->setModified(true);
  saver.saveActiveMapAs();
  drainCoordinator(op_coord);

  const auto alert = feedback.frontModal();
  require(alert != nullptr && alert->kind == ModalKind::Alert &&
              alert->severity == Severity::Error &&
              alert->message.find("already open in another tab") !=
                  std::string::npos,
          "Save As onto another open tab's path must post an Error alert");
  require(tabs.getSession(1)->isModified() &&
              tabs.getSession(1)->getFilePath() == other_path,
          "Rejected Save As must not rebind Tab 1 or clear modified");
  {
    std::ifstream in(upper_path, std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
    require(content == "UPPER_SENTINEL",
            "Rejected Save As must not overwrite Tab 0's file on disk");
  }

  // Positive control: Save As onto Tab 1's OWN path succeeds
  feedback.cancelAllPendingModals();
  file_dialogs.next_save_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {other_path},
  };
  saver.saveActiveMapAs();
  drainCoordinator(op_coord);
  require(!tabs.getSession(1)->isModified(),
          "Save As onto active session's own path must succeed");

  std::cout << "[PASS] findSessionByPath OS case sensitivity & Save As open-tab dedup\n";
}

void testMapSaveWarningsSurviveSaveAndClose() {
  TestHarness::ScopedTempDir tmp("tme_safety_warn_close");
  const fs::path map_path = tmp.path / "warn_close.otbm";

  TempPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ClientVersionRegistry registry(storage_paths);
  Services::ViewSettings view_settings;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  MapTabManager tabs;
  MapLoadingService loader(registry, brush_registry,
                           tileset_service);
  FeedbackService feedback;

  OperationCoordinator op_coord;
  MapSaveCoordinator saver(tabs, loader, op_coord);
  saver.setFeedbackSink(&feedback);
  saver.setStoragePaths(storage_paths);

  auto map = makeSimpleMap(map_path);
  // Trigger a guaranteed MapSavingService warning (unrecognized OTBM version > max)
  auto ver = map->getVersion();
  ver.otbm_version = Domain::kOtbmVersionMax + 1u;
  map->setVersion(ver);
  tabs.openMap(std::move(map), map_path);
  auto *session = tabs.getSession(0);
  const auto sid = session->getID();
  session->setModified(true);

  SessionLifecycleManager lifecycle;
  CloseFlowCoordinator close_flow({
      .tab_manager = &tabs,
      .session_lifecycle = &lifecycle,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .save_session_async =
                  [&](EditorSession::SessionID target_sid,
                      std::function<void(bool)> cb) {
                    saver.saveSessionAsync(target_sid, std::move(cb));
                  },
          },
  });

  close_flow.requestCloseTabByIndex(0);
  const auto prompt = feedback.frontModal();
  require(prompt != nullptr && prompt->kind == ModalKind::Choice &&
              feedback.resolveFrontChoice(0u, prompt->id),
          "Resolving Save on Unsaved Changes prompt failed");
  drainCoordinator(op_coord);
  close_flow.processDeferredCommit();
  require(lifecycle.extractDeferredSessions(tabs),
          "Tab 0 must be extracted after Save & Close");
  // Simulate CallbackMediator::sessionDestroyCallback calling cancelForSession(sid)
  feedback.cancelForSession(sid);

  const auto warn_modal = feedback.frontModal();
  require(warn_modal != nullptr && warn_modal->kind == ModalKind::Warnings &&
              warn_modal->title == "Map Save Warnings",
          "P1-4: 'Map Save Warnings' must survive Save & Close + cancelForSession(sid)");

  std::cout << "[PASS] Map Save Warnings survive Save & Close\n";
}

void testWorkspaceMappingIntentUpdatesOnAlreadyDirtyMapPropertiesEdit() {
  PropertiesUiTestSupport::PropertiesTestFixture fx;
  ClientVersionManager vm;
  MapTabManager tabs;

  MapCallbackWiring::wire(AppWiringContext{
      .version_manager = &vm,
      .tab_manager = &tabs,
  });

  auto map = makeSimpleMap(Utils::toUtf8Path("intent_dirty.otbm"), 100u);
  Domain::MapFormatProfile initial_profile =
      Domain::resolveDefaultProfileForFamily(Domain::ServerFamily::Tfs);
  initial_profile.spawn_mode = Domain::SpawnStorageMode::Unified;
  map->setFormatProfile(initial_profile);
  tabs.openMap(std::move(map), Utils::toUtf8Path("intent_dirty.otbm"));
  auto *session = tabs.getSession(0);
  vm.setWorkspaceMappingIntent(initial_profile);

  // Dirty the map BEFORE editing Map Properties so modified_ is ALREADY true!
  const Domain::Position p0(5, 5, 7);
  session->getHistoryManager().beginOperation("Prior Paint");
  session->getHistoryManager().recordTileBefore(p0, session->getMap()->getTile(p0));
  session->getMap()->getOrCreateTile(p0)->setGround(fx.makeItem(100));
  session->getHistoryManager().endOperation(session->getMap());
  session->setModified(true);
  require(session->isModified() &&
              vm.getWorkspaceMappingIntent()->spawn_mode ==
                  Domain::SpawnStorageMode::Unified,
          "Precondition: map already dirty with Unified workspace intent");

  UI::MapPropertiesDialog dlg;
  Presentation::MapPropertiesController ctrl;
  ctrl.setWorkspaceIntentLockedProvider([&]() { return tabs.getTabCount() > 1; });
  ctrl.setFormatProfileChangedCallback(
      [&](Presentation::MapPropertiesController::SessionID sid) {
        if (auto *s = tabs.findSessionById(sid)) {
          s->notifyFormatProfileChanged();
        }
      });

  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    auto step = [&]() {
      TestHarness::runImGuiFrame([&]() {
        ctrl.processFrame({&dlg, session, session, session->getID(), false});
      });
    };
    require(ctrl.open({&dlg, session->getMap(), nullptr, session->getID(),
                       &fx.cd, nullptr, session, session}),
            "Failed to open MapPropertiesController");
    step();
    ImGuiWindow *left_w = PropertiesUiTestSupport::findWindowByLeaf("##MapPropsLeft");
    require(left_w != nullptr, "MapPropsLeft child window must exist");
    const ImGuiID adv_hdr = left_w->GetID("###MapPropsFormatOpts");
    PropertiesUiTestSupport::ensureCollapsingHeaderOpen(left_w, adv_hdr, step);
    const ImGuiID fmt_seed = left_w->GetID("MapPropsFormatOptions");
    PropertiesUiTestSupport::selectComboOption(
        left_w, ImHashStr("##SpawnFormat", 0, fmt_seed),
        "Split (-monster.xml / -npc.xml)", std::nullopt, step);
    PropertiesUiTestSupport::pressKey(step, ImGuiKey_Enter);
  }

  require(session->isModified() &&
              session->getMap()->getFormatProfile().spawn_mode ==
                  Domain::SpawnStorageMode::SplitMonsterNpc &&
              vm.getWorkspaceMappingIntent().has_value() &&
              vm.getWorkspaceMappingIntent()->spawn_mode ==
                  Domain::SpawnStorageMode::SplitMonsterNpc,
          "P1-5: workspace_mapping_intent_ must update on already-dirty Map Properties edit");

  // Undo Map Properties edit (map stays dirty due to prior paint!) -> intent reverts!
  require(!session->undo().empty() && session->isModified(),
          "Undo of Map Properties must keep map dirty due to prior paint");
  require(vm.getWorkspaceMappingIntent()->spawn_mode ==
              Domain::SpawnStorageMode::Unified,
          "P1-5: Undo of format change while still dirty must revert workspace_mapping_intent_");

  // Redo Map Properties edit -> intent updates again!
  require(!session->redo().empty() && session->isModified(),
          "Redo of Map Properties must succeed");
  require(vm.getWorkspaceMappingIntent()->spawn_mode ==
              Domain::SpawnStorageMode::SplitMonsterNpc,
          "P1-5: Redo of format change while still dirty must update workspace_mapping_intent_");

  std::cout << "[PASS] workspace_mapping_intent_ sync on already-dirty Map Properties edit & Undo/Redo\n";
}

void testExportMinimapOverwriteScopeAndTabSwitchGuard() {
  TestHarness::ScopedTempDir tmp("tme_safety_export_scope");
  const fs::path out_dir = tmp.path / "exports";
  fs::create_directories(out_dir);
  writeTextFile(out_dir / "world_z7.png", "EXISTING_PNG");

  auto map1 = makeSimpleMap(tmp.path / "map1.otbm", 100u);
  auto map2 = makeSimpleMap(tmp.path / "map2.otbm", 100u);

  struct TrackingRunner final : IOperationRunner {
    int async_starts = 0;
    bool isRunning() const noexcept override { return false; }
    bool isBlockingUi() const noexcept override { return false; }
    std::optional<uint64_t> getLockedSessionId() const noexcept override {
      return std::nullopt;
    }
    bool startAsync(AsyncOperationSpec) override {
      ++async_starts;
      return true;
    }
    bool startTimeSlicedTask(TimeSlicedJobSpec) override { return false; }
    void requestCancel() noexcept override {}
  } runner;

  FeedbackService feedback;
  UI::ExportMinimapDialog dlg;
  Presentation::ExportMinimapController ctrl;
  dlg.show(Utils::fromUtf8Path(out_dir), "world", 7);

  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    auto stepWith = [&](uint64_t sid, const Domain::ChunkedMap *m) {
      TestHarness::runImGuiFrame([&]() {
        ctrl.processResult({
            .session_id = sid,
            .map = m,
            .dialog = &dlg,
            .feedback = &feedback,
            .operation_runner = &runner,
        });
      });
    };
    stepWith(10u, map1.get());
    ImGuiWindow *win = PropertiesUiTestSupport::findWindowContaining("Export Minimap");
    require(win != nullptr, "Export Minimap window must be open");
    const ImGuiID export_btn = win->GetID(ICON_FA_CHECK " Export");
    PropertiesUiTestSupport::activateItem(
        win, export_btn, [&]() { stepWith(10u, map1.get()); });

    const auto front = feedback.frontModal();
    require(front != nullptr && front->kind == ModalKind::Choice &&
                front->title == "Overwrite Existing Files",
            "P1-4: ExportMinimap overwrite prompt must appear");
    feedback.cancelForSession(999u);
    require(feedback.frontModal() != nullptr &&
                feedback.frontModal()->id == front->id,
            "P1-4: Cancelling an unrelated session must not dismiss session 10's overwrite prompt");

    // Resolve Overwrite (option 0), then switch active tab to session 20 before next processResult!
    require(feedback.resolveFrontChoice(0u, front->id),
            "Failed resolving Overwrite choice");
    stepWith(20u, map2.get());
    require(runner.async_starts == 0,
            "P1-4: Tab switch after Overwrite confirmation must NOT export the wrong tab");

    // Verify closing/cancelling originating session 10 cancels the scoped prompt cleanly.
    PropertiesUiTestSupport::activateItem(
        win, export_btn, [&]() { stepWith(10u, map1.get()); });
    require(feedback.frontModal() != nullptr &&
                feedback.frontModal()->title == "Overwrite Existing Files",
            "Re-triggered overwrite prompt must open");
    feedback.cancelForSession(10u);
    require(feedback.frontModal() == nullptr,
            "P1-4: ExportMinimap overwrite prompt must be scoped to session 10");
  }

  std::cout << "[PASS] ExportMinimapController overwrite scope_session_id & tab-switch guard\n";
}

void testCleanupBorderizeCancelLeavesCleanMapClean() {
  Brushes::BrushSystem brush_system;
  auto &reg = brush_system.getRegistry();
  Services::ClientDataService cd;
  {
    Domain::ItemType grass;
    grass.server_id = 100u;
    grass.client_id = 100u;
    grass.group = Domain::ItemGroup::Ground;
    cd.getItemTypes().push_back(grass);

    Domain::ItemType dirt;
    dirt.server_id = 101u;
    dirt.client_id = 101u;
    dirt.group = Domain::ItemGroup::Ground;
    cd.getItemTypes().push_back(dirt);

    for (uint16_t bid = 500u; bid <= 513u; ++bid) {
      Domain::ItemType b;
      b.server_id = bid;
      b.client_id = bid;
      b.flags = Domain::ItemFlag::AlwaysOnBottom;
      b.always_on_top_order = 1;
      cd.getItemTypes().push_back(b);
    }
    cd.rebuildItemIndexes();
  }
  reg.setClientDataService(&cd);

  auto grass_br = std::make_unique<Brushes::GroundBrush>("grass", 100, reg);
  grass_br->setZOrder(10);
  grass_br->addGroundItem(100, 100);
  auto *grass_ptr = grass_br.get();
  reg.addBrush(std::move(grass_br));

  auto dirt_br = std::make_unique<Brushes::GroundBrush>("dirt", 101, reg);
  dirt_br->setZOrder(20);
  dirt_br->addGroundItem(101, 100);
  Brushes::BorderBlock block;
  block.setTemplateId(1);
  constexpr std::array<Brushes::EdgeType, 12> kEdges = {
      Brushes::EdgeType::N, Brushes::EdgeType::E, Brushes::EdgeType::S,
      Brushes::EdgeType::W, Brushes::EdgeType::CNW, Brushes::EdgeType::CNE,
      Brushes::EdgeType::CSW, Brushes::EdgeType::CSE, Brushes::EdgeType::DNW,
      Brushes::EdgeType::DNE, Brushes::EdgeType::DSW, Brushes::EdgeType::DSE};
  for (size_t i = 0; i < kEdges.size(); ++i) {
    block.addItem(kEdges[i], static_cast<uint32_t>(500u + i), 100);
  }
  reg.registerBorderTemplate(1, block);
  dirt_br->addBorderRule({.block = block, .outer = true});
  auto *dirt_ptr = dirt_br.get();
  reg.addBrush(std::move(dirt_br));

  auto map = makeSimpleMap(Utils::toUtf8Path("borderize_cancel.otbm"), 100u);
  const auto grass_id = reg.getBrushId(grass_ptr);
  const auto dirt_id = reg.getBrushId(dirt_ptr);
  auto stampPatch = [&](int32_t cx, int32_t cy) {
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        const bool center = (dx == 0 && dy == 0);
        auto item = std::make_unique<Domain::Item>(center ? 101u : 100u);
        item->setType(cd.getItemTypeByServerId(center ? 101u : 100u));
        item->setOwnerBrushId(center ? dirt_id : grass_id);
        map->getOrCreateTile(Domain::Position{cx + dx, cy + dy, 7})
            ->setGround(std::move(item));
      }
    }
  };
  stampPatch(10, 10);
  stampPatch(50, 50);

  Rendering::RenderingManager rendering;
  MapTabManager tabs;
  tabs.setClientData(&cd);
  tabs.setRenderingManager(&rendering);
  tabs.openMap(std::move(map), Utils::toUtf8Path("borderize_cancel.otbm"));
  auto *session = tabs.getSession(0);
  require(!session->isModified(), "Precondition: map starts clean");

  struct NullReporter final : IProgressReporter {
    void report(float, std::string_view, std::string_view) override {}
    void setIndeterminate(std::string_view) override {}
    bool isCancelled() const noexcept override { return cancelled; }
    bool cancelled = false;
  };
  struct StepOnceCancelRunner final : IOperationRunner {
    bool isRunning() const noexcept override { return false; }
    bool isBlockingUi() const noexcept override { return false; }
    std::optional<uint64_t> getLockedSessionId() const noexcept override {
      return std::nullopt;
    }
    bool startAsync(AsyncOperationSpec) override { return false; }
    bool startTimeSlicedTask(TimeSlicedJobSpec spec) override {
      NullReporter rep;
      if (!spec.task || !spec.task->begin(rep)) return false;
      (void)spec.task->step(std::chrono::nanoseconds(0), rep);
      rep.cancelled = true;
      spec.task->cancel();
      if (spec.on_complete) {
        spec.on_complete(JobState::Cancelled, {}, {});
      }
      return true;
    }
    void requestCancel() noexcept override {}
  } cancel_runner;

  FeedbackService feedback;
  Presentation::CleanupController cleanup;
  cleanup.setOperationRunner(&cancel_runner);

  const Presentation::CleanupController::Context cleanup_ctx{
      .tab_manager = &tabs,
      .client_data = &cd,
      .rendering_manager = &rendering,
      .brush_system = &brush_system,
      .feedback = &feedback,
  };

  cleanup.requestCleanup(
      Presentation::CleanupController::CleanupType::BorderizeMap, cleanup_ctx);
  require(!feedback.hasPendingModals(),
          "BorderizeMap must execute immediately without confirmation modal");

  require(!session->isModified() && session->getHistoryManager().isAtSavePoint() &&
              !session->canUndo(),
          "P1-2: Cancelling BorderizeMap on clean map must leave clean map clean");
  const auto st1 = feedback.activeStatus();
  require(st1.has_value() &&
              st1->summary == "Borderize map cancelled; all changes rolled back.",
          "Borderize cancel status message mismatch");

  // Also verify InvalidItems cancel message (not mislabeled as Randomize!)
  feedback.clearStatus();
  cleanup.requestCleanup(
      Presentation::CleanupController::CleanupType::InvalidItems, cleanup_ctx);
  const auto m2 = feedback.frontModal();
  require(m2 != nullptr && feedback.resolveFrontChoice(0u, m2->id),
          "Resolving InvalidItems confirmation failed");
  const auto st2 = feedback.activeStatus();
  require(st2.has_value() && st2->summary == "Remove invalid items cancelled.",
          "P2-2: InvalidItems cancel message must not say Randomize map");

  std::cout << "[PASS] CleanupController Borderize cancel keeps clean map clean & cancel copy\n";
}

void testMapPropertiesTabAConvertedCopyTargetsTabAAndPreservesDraftOnCancel() {
  TestHarness::ScopedTempDir tmp("tme_safety_props_conv_tab_a");
  const fs::path path_a = tmp.path / "tab_a.otbm";
  const fs::path path_b = tmp.path / "tab_b.otbm";
  const fs::path out_copy = tmp.path / "tab_a_tfs.otbm";

  TempPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  PropertiesUiTestSupport::PropertiesTestFixture fx;
  Services::ConfigService config;
  config.setConfigPath(tmp.path / "config.toml");
  Services::ClientVersionRegistry versions(storage_paths);
  Services::RecentLocationsService recent;
  Services::ViewSettings view_settings;
  MapTabManager tabs;
  Brushes::BrushRegistry brushes;
  Services::TilesetService tilesets(brushes);
  FeedbackService feedback;
  TestSupport::MockFileDialogService file_dialogs(
      TestSupport::MockFileDialogService::DispatchMode::Immediate);

  OperationCoordinator op_coord;
  MapOperationHandler ops(config, versions, recent, tabs,
                          brushes, tilesets, op_coord);
  ops.setExistingResources(&fx.cd, nullptr);
  ops.setFeedbackSink(&feedback);
  ops.setFileDialogService(&file_dialogs);
  ops.setStoragePaths(storage_paths);

  auto map_a = makeSimpleMap(path_a, 100u);
  map_a->setName("TabA_Canary");
  map_a->setFormatProfile(
      Domain::resolveDefaultProfileForFamily(Domain::ServerFamily::Canary));
  auto map_b = makeSimpleMap(path_b, 100u);
  map_b->setName("TabB_Tfs");
  map_b->setFormatProfile(
      Domain::resolveDefaultProfileForFamily(Domain::ServerFamily::Tfs));

  tabs.openMap(std::move(map_a), path_a);
  tabs.openMap(std::move(map_b), path_b);
  tabs.setActiveTab(0);
  auto *session_a = tabs.getSession(0);
  auto *session_b = tabs.getSession(1);

  UI::MapPropertiesDialog dlg;
  Presentation::MapPropertiesController ctrl;
  ctrl.setFeedbackSink(&feedback);
  ctrl.setSaveConvertedCopyCallback(
      [&](Presentation::MapPropertiesController::SessionID sid,
          const Domain::MapFormatProfile &prof, uint32_t maj, uint32_t min,
          bool remap_fluid, std::function<void(bool)> on_resolved) {
        ops.handleSaveConvertedCopy(sid, prof, maj, min, remap_fluid,
                                    std::move(on_resolved));
      });

  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    auto stepFor = [&](EditorSession *active) {
      TestHarness::runImGuiFrame([&]() {
        ctrl.processFrame({&dlg, active, active, active->getID(), false,
                           &feedback});
      });
    };
    require(ctrl.open({&dlg, session_a->getMap(), nullptr, session_a->getID(),
                       &fx.cd, nullptr, session_a, session_a, &feedback}),
            "Failed opening MapProperties on Tab A");
    stepFor(session_a);

    // Switch Tab A's ServerFamily Canary -> TFS (triggers requiresConvertedCopy)
    ImGuiWindow *left_w = PropertiesUiTestSupport::findWindowByLeaf("##MapPropsLeft");
    require(left_w != nullptr, "MapPropsLeft must exist");
    PropertiesUiTestSupport::selectComboOption(
        left_w, left_w->GetID("##ServerFamily"), "TFS", 0,
        [&]() { stepFor(session_a); });
    require(dlg.requiresConvertedCopy(),
            "Switching Tab A Canary -> TFS must require converted copy");

    // 1) User triggers [Save Converted Copy...] on Tab A then CANCELS OS Save dialog:
    //    - Must target Tab A (default filename derived from tab_a, NOT tab_b!)
    //    - Must KEEP MapPropertiesController & draft alive!
    file_dialogs.next_save_result = {.outcome = Core::FileDialogOutcome::Cancelled};
    ImGuiWindow *mp_win = PropertiesUiTestSupport::findWindowContaining("###MapPropertiesDialog");
    require(mp_win != nullptr, "MapPropertiesDialog window must exist");
    ImGui::FocusWindow(mp_win);
    PropertiesUiTestSupport::pressKey([&]() { stepFor(session_a); }, ImGuiKey_Enter);
    require(file_dialogs.save_dialog_calls == 1 &&
                file_dialogs.last_save_options.default_filename ==
                    "tab_a_tfs.otbm",
            "P1-3: Converted copy from Tab A must target Tab A");
    require(ctrl.isOpen() && dlg.isOpen() && dlg.hasPendingChanges(),
            "P1-5: Cancelling OS Save dialog must keep MapProperties draft alive");

    // 2) Trigger again on Tab A and SELECT out_copy -> writes converted copy and closes dialog
    file_dialogs.next_save_result = {
        .outcome = Core::FileDialogOutcome::Selected,
        .paths = {out_copy},
    };
    mp_win = PropertiesUiTestSupport::findWindowContaining("###MapPropertiesDialog");
    require(mp_win != nullptr, "MapPropertiesDialog must remain open");
    ImGui::FocusWindow(mp_win);
    PropertiesUiTestSupport::pressKey([&]() { stepFor(session_a); }, ImGuiKey_Enter);
    drainCoordinator(op_coord);
    require(!ctrl.isOpen() && !dlg.isOpen() && fs::exists(out_copy),
            "Accepting OS Save dialog must write Tab A converted copy and close dialog");

    // 3) Re-open dirty MapProperties on Tab A and switch to Tab B -> closes cleanly without nagging
    require(ctrl.open({&dlg, session_a->getMap(), nullptr, session_a->getID(),
                       &fx.cd, nullptr, session_a, session_a, &feedback}),
            "Failed reopening MapProperties on Tab A");
    stepFor(session_a);
    left_w = PropertiesUiTestSupport::findWindowByLeaf("##MapPropsLeft");
    require(left_w != nullptr, "MapPropsLeft must exist on reopen");
    PropertiesUiTestSupport::selectComboOption(
        left_w, left_w->GetID("##ServerFamily"), "TFS", 0,
        [&]() { stepFor(session_a); });
    require(dlg.hasPendingChanges(), "Reopened MapProperties must be dirty");
    tabs.setActiveTab(1);
    stepFor(session_b);
    require(!ctrl.isOpen() && !dlg.isOpen() && !feedback.hasPendingModals(),
            "Switching tabs while MapProperties is dirty must close cleanly without nagging");
  }

  std::cout << "[PASS] MapPropertiesController Tab-A converted copy & draft preservation\n";
}

} // namespace

int main() {
  try {
    testDuplicateOpenPathDedup();
    testExternalDiskMtimeGuard();
    testSessionIdBackgroundAttributionAndZeroInvalidateAllOnSetModified();
    testMinimapOverwriteDetectionAndAtomicStaging();
    testCleanupControllerHistoryClearAndCopy();
    testMapConversionHandlerDirtyGuard();
    testFindSessionByPathOsCaseSensitivityAndSaveAsOpenTabDedup();
    testMapSaveWarningsSurviveSaveAndClose();
    testWorkspaceMappingIntentUpdatesOnAlreadyDirtyMapPropertiesEdit();
    testExportMinimapOverwriteScopeAndTabSwitchGuard();
    testCleanupBorderizeCancelLeavesCleanMapClean();
    testMapPropertiesTabAConvertedCopyTargetsTabAAndPreservesDraftOnCancel();
    std::cout << "ALL SafetyGuardsTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "SafetyGuardsTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
