#include "Application/ClientDataWorkerLoader.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapClientDataSynchronizer.h"
#include "Application/MapConversionHandler.h"
#include "Application/MapLoadingService.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapSaveCoordinator.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Xml/TilesetXmlReader.h"
#include "Core/IPlatformPaths.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/SecReader.h"
#include "Services/Map/MapOtbmLoadService.h"
#include "Services/Map/MapSidecarLoader.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/SyntheticClientFixtures.h"
#include "Tests/TestTempDir.h"
#include "Utils/PathUtf8.h"
#include "Tests/TestEntry.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services::UserFeedback;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

using LocalPlatformPaths = MapEditor::TestSupport::TempPlatformPaths;
using MapEditor::TestSupport::drainCoordinator;

void writeFile(const fs::path &p, std::string_view content) {
  MapEditor::TestSupport::writeTestFile(p, content);
}

void writeMinimalDatAndSpr(const fs::path &client_dir) {
  MapEditor::TestSupport::writeMinimalDatAndSpr(client_dir, 102u, false);
}

struct ScopedClientUnbindGuard {
  Brushes::BrushRegistry &brushes;
  Services::TilesetService &tilesets;
  ~ScopedClientUnbindGuard() {
    brushes.setClientDataService(nullptr);
    tilesets.setClientDataService(nullptr);
  }
};

struct StageGateRunner final : IOperationRunner {
  std::atomic<int> start_count{0};
  std::atomic<bool> first_worker_returned{false};
  std::atomic<bool> hold_stage2{false};
  std::atomic<bool> stage2_worker_entered{false};
  std::atomic<bool> allow_stage2_proceed{true};
  // Declared LAST so ~OperationCoordinator() joins worker_thread_ BEFORE
  // any atomic fields captured by worker lambdas are destroyed.
  AppLogic::OperationCoordinator inner;

  bool isRunning() const noexcept override { return inner.isRunning(); }
  bool startAsync(AsyncOperationSpec spec) override {
    require(spec.cancel_overrides_completion,
            "MapLoadingService must set cancel_overrides_completion");
    const int idx_call = start_count.fetch_add(1, std::memory_order_acq_rel);
    auto orig_worker = std::move(spec.worker);
    spec.worker = [this, idx_call, w = std::move(orig_worker)](
                      IProgressReporter &r) -> JobState {
      if (idx_call == 1 && hold_stage2.load(std::memory_order_acquire)) {
        stage2_worker_entered.store(true, std::memory_order_release);
        while (!allow_stage2_proceed.load(std::memory_order_acquire) &&
               !r.isCancelled()) {
          std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
      }
      const JobState st = w(r);
      if (idx_call == 0) {
        first_worker_returned.store(true, std::memory_order_release);
      }
      return st;
    };
    return inner.startAsync(std::move(spec));
  }
  bool startTimeSlicedTask(TimeSlicedJobSpec spec) override {
    return inner.startTimeSlicedTask(std::move(spec));
  }
  void requestCancel() noexcept override { inner.requestCancel(); }
};

void writeMaterialsWithMetaItems(const fs::path &ver_dir) {
  writeFile(ver_dir / "materials.xml",
            "<materials>\n"
            "  <metaitem id=\"80\"/>\n"
            "  <metaitem id=\"81\"/>\n"
            "  <metaitem id=\"82\"/>\n"
            "</materials>\n");
}

void writeMinimalSrvClient(const fs::path &client_dir) {
  writeMinimalDatAndSpr(client_dir);
  writeFile(client_dir / "items.srv",
            "TypeID = 100\n"
            "Name = \"grass\"\n"
            "Flags = {Bank}\n"
            "TypeID = 102\n"
            "Name = \"stone\"\n"
            "Flags = {Unmove}\n");
}

void testAsyncSecTwoStageLoad() {
  TestHarness::ScopedTempDir tmp("tme_async_sec_two_stage");
  const fs::path ver_dir = tmp.path / "data" / "srv_pack";
  const fs::path client_dir = tmp.path / "srv_client";
  const fs::path sec_dir = tmp.path / "my_sec_world";

  writeMinimalSrvClient(client_dir);
  writeMaterialsWithMetaItems(ver_dir);
  writeFile(sec_dir / "0010-0010-07.sec", "1-2: Content={100, 102}\n");

  LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage(&paths);
  Services::ClientVersionRegistry registry(storage);
  Services::ViewSettings view_settings;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  FeedbackService feedback;

  Domain::ClientVersion cv;
  cv.setIndex(1u);
  cv.setVersion(1098u);
  cv.setName("Synthetic SRV");
  cv.setClientPath(client_dir);
  cv.setDataSource(Domain::ItemDataSource::SRV);
  cv.setDataDirectory("srv_pack");
  cv.setCustomItemsDbPath(client_dir / "items.srv");
  cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setExtendedOverride(true);
  cv.setFrameDurationsOverride(false);
  cv.setFrameGroupsOverride(false);
  require(registry.addClient(cv), "addClient failed for SRV");
  const uint32_t idx = registry.getAllVersions().back()->getIndex();

  AppLogic::MapLoadingService loading(registry, brush_registry,
                                      tileset_service);
  Core::ScopedOwner owner;
  AppLogic::MapLoadingResult result;
  bool finished = false;
  ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};
  AppLogic::OperationCoordinator op_coord;

  auto plan = loading.prepareSecPlan(sec_dir, idx, nullptr);
  require(plan.ok && plan.client_request.has_value(),
          "prepareSecPlan failed: " + plan.error);

  require(loading.startSecLoad(
              op_coord, owner.token(), &feedback, std::move(plan), nullptr,
              [&](AppLogic::MapLoadingResult r) {
                result = std::move(r);
                finished = true;
              }),
          "startSecLoad must succeed when idle");
  drainCoordinator(op_coord);

  require(finished && result.success && result.map != nullptr &&
              result.client_data != nullptr && result.sprite_manager != nullptr,
          "Async SEC load failed: " + result.error);
  require(result.map->getFormatProfile().container_format ==
              Domain::MapContainerFormat::Sec,
          "SEC metadata must be applied on commit");
  require(result.client_data->getItemTypeByServerId(80u) != nullptr &&
              result.client_data->getItemDefinitionStore().isCatalogSealed(),
          "SEC Stage 1 must commit <metaitem> and seal catalog before Stage 2");

  const Domain::Tile *tile = result.map->getTile(321, 322, 7);
  require(tile != nullptr && tile->hasGround(),
          "Expected SEC tile at (321, 322, 7)");
  require(tile->getGround()->getServerId() == 100u &&
              tile->getGround()->getType() ==
                  result.client_data->getItemTypeByServerId(100u),
          "SEC ground Item::getType() must point to live ItemDefinitionStore");
  require(tile->getItemCount() == 1u &&
              tile->getItems()[0]->getServerId() == 102u &&
              tile->getItems()[0]->getType() ==
                  result.client_data->getItemTypeByServerId(102u),
          "SEC stacked item must point to live ItemDefinitionStore");

  loading.unbindClientData();
  result.sprite_manager.reset();
  result.client_data.reset();
  std::cout << "[PASS] Async SEC two-stage load commits materials before parsing\n";
}

void testAsyncNewMapFromStartupUnifiedPipeline() {
  TestHarness::ScopedTempDir tmp("tme_async_new_map_startup");
  const fs::path ver_dir = tmp.path / "data" / "srv_pack";
  const fs::path client_dir = tmp.path / "srv_client";

  writeMinimalSrvClient(client_dir);
  writeMaterialsWithMetaItems(ver_dir);

  LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage(&paths);
  Services::ConfigService config;
  config.setConfigPath(tmp.path / "cfg" / "config.toml");
  Services::ClientVersionRegistry registry(storage);
  Services::RecentLocationsService recent;
  Services::ViewSettings view_settings;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  FeedbackService feedback;

  Domain::ClientVersion cv;
  cv.setIndex(1u);
  cv.setVersion(1098u);
  cv.setName("Synthetic SRV");
  cv.setClientPath(client_dir);
  cv.setDataSource(Domain::ItemDataSource::SRV);
  cv.setDataDirectory("srv_pack");
  cv.setCustomItemsDbPath(client_dir / "items.srv");
  cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setExtendedOverride(true);
  cv.setFrameDurationsOverride(false);
  cv.setFrameGroupsOverride(false);
  require(registry.addClient(cv), "addClient failed");
  const uint32_t idx = registry.getAllVersions().back()->getIndex();

  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler handler(config, registry, recent,
                                        tab_manager, brush_registry,
                                        tileset_service, op_coord);
  std::unique_ptr<Services::ClientDataService> loaded_cd;
  std::unique_ptr<Services::SpriteManager> loaded_sm;
  std::unique_ptr<Domain::ChunkedMap> loaded_map;
  bool callback_fired = false;
  ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};

  handler.setFeedbackSink(&feedback);
  handler.setMapLoadedCallback(
      [&](std::unique_ptr<Domain::ChunkedMap> map,
          std::unique_ptr<Services::ClientDataService> cd,
          std::unique_ptr<Services::SpriteManager> sm,
          const Domain::Position &) {
        loaded_map = std::move(map);
        loaded_cd = std::move(cd);
        loaded_sm = std::move(sm);
        callback_fired = true;
      });

  Domain::NewMapConfig cfg;
  cfg.map_name = "startup_new.otbm";
  cfg.map_width = 128;
  cfg.map_height = 128;
  cfg.client_index = idx;

  handler.handleNewMapDirect(cfg);
  require(op_coord.isRunning(),
          "handleNewMapDirect without loaded client must run asynchronously via MapLoadingService");
  drainCoordinator(op_coord);

  require(callback_fired && loaded_map != nullptr && loaded_cd != nullptr &&
              loaded_sm != nullptr,
          "Async New Map from Startup must deliver map, client_data, and sprite_manager");
  require(loaded_map->getWidth() == 128u && loaded_map->getHeight() == 128u,
          "Async New Map dimensions mismatch");
  require(loaded_cd->getItemDefinitionStore().isCatalogSealed() &&
              loaded_cd->getItemTypeByServerId(80u) != nullptr,
          "Async New Map must commit materials (<metaitem>) and seal catalog");

  brush_registry.setClientDataService(nullptr);
  tileset_service.setClientDataService(nullptr);
  loaded_sm.reset();
  loaded_cd.reset();
  std::cout << "[PASS] Async New Map from Startup uses unified MapLoadingService pipeline\n";
}

void testLateCancelAfterWorkerDoneOverridesCompletion() {
  // 1) Direct OperationCoordinator contract
  {
    std::atomic<bool> worker_done{false};
    JobState observed = JobState::Idle;
    AppLogic::OperationCoordinator coord;

    require(coord.startAsync(AsyncOperationSpec{
                .title = "Stage 1",
                .initial_stage = "Loading...",
                .cancel_overrides_completion = true,
                .worker =
                    [&worker_done](IProgressReporter &) {
                      worker_done.store(true, std::memory_order_release);
                      return JobState::Completed;
                    },
                .on_complete = [&](JobState st) { observed = st; },
            }),
            "startAsync failed");

    for (int i = 0;
         i < 1000 && !worker_done.load(std::memory_order_acquire); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    coord.requestCancel();
    drainCoordinator(coord);
    require(observed == JobState::Cancelled,
            "cancel_overrides_completion must deliver JobState::Cancelled");
  }

  // 2) End-to-end through MapLoadingService: Stage 1 worker finishes before
  //    tick() drains, user requests cancel in that window -> must NOT commit
  //    client data or spawn Stage 2.
  {
    TestHarness::ScopedTempDir tmp("tme_async_late_cancel_stage1");
    const fs::path ver_dir = tmp.path / "data" / "srv_pack";
    const fs::path client_dir = tmp.path / "srv_client";
    const fs::path sec_dir = tmp.path / "sec_world";
    writeMinimalSrvClient(client_dir);
    writeMaterialsWithMetaItems(ver_dir);
    writeFile(sec_dir / "0010-0010-07.sec", "1-2: Content={100}\n");

    LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
    Services::StoragePaths storage(&paths);
    Services::ClientVersionRegistry registry(storage);
    Services::ViewSettings view_settings;
    Brushes::BrushRegistry brush_registry;
    Services::TilesetService tileset_service(brush_registry);
    FeedbackService feedback;

    Domain::ClientVersion cv;
    cv.setIndex(1u);
    cv.setVersion(1098u);
    cv.setName("Synthetic SRV");
    cv.setClientPath(client_dir);
    cv.setDataSource(Domain::ItemDataSource::SRV);
    cv.setDataDirectory("srv_pack");
    cv.setCustomItemsDbPath(client_dir / "items.srv");
    cv.setDatFormat(Domain::DatFormat::Format1057);
    cv.setExtendedOverride(true);
    cv.setFrameDurationsOverride(false);
    cv.setFrameGroupsOverride(false);
    require(registry.addClient(cv), "addClient failed");
    const uint32_t idx = registry.getAllVersions().back()->getIndex();

    AppLogic::MapLoadingService loading(registry, brush_registry,
                                        tileset_service);
    Core::ScopedOwner owner;
    bool finished = false;
    ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};
    StageGateRunner runner;

    auto plan = loading.prepareSecPlan(sec_dir, idx, nullptr);
    require(plan.ok, "prepareSecPlan failed");
    require(loading.startSecLoad(
                runner, owner.token(), &feedback, std::move(plan), nullptr,
                [&](AppLogic::MapLoadingResult) { finished = true; }),
            "startSecLoad failed");

    for (int i = 0;
         i < 2000 && !runner.first_worker_returned.load(std::memory_order_acquire);
         ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(runner.first_worker_returned.load(std::memory_order_acquire),
            "Stage 1 worker must complete before late cancel");
    runner.requestCancel();
    drainCoordinator(runner.inner);

    require(runner.start_count.load(std::memory_order_acquire) == 1,
            "Late cancel on Stage 1 must prevent Stage 2 from starting");
    require(!finished, "Late cancel on Stage 1 must not invoke on_finished");
    require(brush_registry.getClientDataService() == nullptr,
            "Late cancel on Stage 1 must not bind BrushRegistry");
  }

  std::cout << "[PASS] Late cancel after worker return overrides completion\n";
}

void testStage2FailureCancelAndOwnerExpiryUnbindRegistries() {
  TestHarness::ScopedTempDir tmp("tme_async_stage2_cleanup");
  const fs::path ver_dir = tmp.path / "data" / "srv_pack";
  const fs::path client_dir = tmp.path / "srv_client";
  const fs::path bad_sec_dir = tmp.path / "empty_sec_dir";
  std::error_code ec;
  fs::create_directories(bad_sec_dir, ec);

  writeMinimalSrvClient(client_dir);
  writeMaterialsWithMetaItems(ver_dir);

  LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage(&paths);
  Services::ClientVersionRegistry registry(storage);
  Services::ViewSettings view_settings;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  FeedbackService feedback;

  Domain::ClientVersion cv;
  cv.setIndex(1u);
  cv.setVersion(1098u);
  cv.setName("Synthetic SRV");
  cv.setClientPath(client_dir);
  cv.setDataSource(Domain::ItemDataSource::SRV);
  cv.setDataDirectory("srv_pack");
  cv.setCustomItemsDbPath(client_dir / "items.srv");
  cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setExtendedOverride(true);
  cv.setFrameDurationsOverride(false);
  cv.setFrameGroupsOverride(false);
  require(registry.addClient(cv), "addClient failed");
  const uint32_t idx = registry.getAllVersions().back()->getIndex();

  AppLogic::MapLoadingService loading(registry, brush_registry,
                                      tileset_service);

  // 1) Stage 2 failure (no .sec files) must unbind BrushRegistry & report error.
  {
    Core::ScopedOwner owner;
    AppLogic::MapLoadingResult result;
    bool finished = false;
    AppLogic::OperationCoordinator op_coord;

    auto plan = loading.prepareSecPlan(bad_sec_dir, idx, nullptr);
    require(plan.ok, "prepareSecPlan must succeed for empty folder");
    require(loading.startSecLoad(
                op_coord, owner.token(), &feedback, std::move(plan), nullptr,
                [&](AppLogic::MapLoadingResult r) {
                  result = std::move(r);
                  finished = true;
                }),
            "startSecLoad failed");
    drainCoordinator(op_coord);
    require(finished && !result.success && !result.error.empty(),
            "Stage 2 failure must deliver error result");
    require(brush_registry.getClientDataService() == nullptr,
            "Stage 2 failure must unbind BrushRegistry::clientData_");
  }

  // 2) Owner token expiry while Stage 2 is running must still unbind via RAII!
  {
    const fs::path ok_sec_dir = tmp.path / "valid_sec_dir";
    for (int i = 0; i < 64; ++i) {
      writeFile(ok_sec_dir /
                    ("00" + std::to_string(10 + i) + "-0010-07.sec"),
                "1-2: Content={100, 102}\n");
    }
    Core::ScopedOwner owner;
    bool finished = false;
    ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};
    StageGateRunner runner;
    runner.hold_stage2.store(true, std::memory_order_release);
    runner.allow_stage2_proceed.store(false, std::memory_order_release);

    auto plan = loading.prepareSecPlan(ok_sec_dir, idx, nullptr);
    require(plan.ok, "prepareSecPlan must succeed for valid SEC folder");
    require(loading.startSecLoad(
                runner, owner.token(), &feedback, std::move(plan), nullptr,
                [&](AppLogic::MapLoadingResult) { finished = true; }),
            "startSecLoad failed");

    for (int i = 0;
         i < 3000 &&
         !runner.stage2_worker_entered.load(std::memory_order_acquire);
         ++i) {
      runner.inner.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(runner.stage2_worker_entered.load(std::memory_order_acquire),
            "Expected Stage 2 SEC worker to enter after Stage 1 commits");
    require(brush_registry.getClientDataService() != nullptr,
            "Expected Stage 1 commit to bind BrushRegistry");
    owner.cancelPending();
    runner.allow_stage2_proceed.store(true, std::memory_order_release);
    drainCoordinator(runner.inner);
    require(!finished, "Expired owner_token must skip on_finished callback");
    require(brush_registry.getClientDataService() == nullptr,
            "Expired owner_token during Stage 2 must unbind BrushRegistry via RAII");
  }

  // 3) Stage 2 cancel must unbind BrushRegistry & post cancel status.
  {
    const fs::path ok_sec_dir = tmp.path / "cancel_sec_dir";
    for (int i = 0; i < 64; ++i) {
      writeFile(ok_sec_dir /
                    ("00" + std::to_string(10 + i) + "-0010-07.sec"),
                "1-2: Content={100, 102}\n");
    }
    Core::ScopedOwner owner;
    bool finished = false;
    ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};
    StageGateRunner runner;
    runner.hold_stage2.store(true, std::memory_order_release);
    runner.allow_stage2_proceed.store(false, std::memory_order_release);

    auto plan = loading.prepareSecPlan(ok_sec_dir, idx, nullptr);
    require(plan.ok, "prepareSecPlan failed for cancel case");
    require(loading.startSecLoad(
                runner, owner.token(), &feedback, std::move(plan), nullptr,
                [&](AppLogic::MapLoadingResult) { finished = true; }),
            "startSecLoad failed");

    for (int i = 0;
         i < 3000 &&
         !runner.stage2_worker_entered.load(std::memory_order_acquire);
         ++i) {
      runner.inner.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(runner.stage2_worker_entered.load(std::memory_order_acquire),
            "Expected Stage 2 SEC worker to enter before cancel");
    require(brush_registry.getClientDataService() != nullptr,
            "Expected Stage 1 commit to bind BrushRegistry before Stage 2 cancel");
    runner.requestCancel();
    runner.allow_stage2_proceed.store(true, std::memory_order_release);
    drainCoordinator(runner.inner);
    require(!finished, "Cancelled Stage 2 must not invoke on_finished");
    require(brush_registry.getClientDataService() == nullptr,
            "Cancelled Stage 2 must unbind BrushRegistry");
  }

  std::cout << "[PASS] Stage 2 failure, cancel, and owner_token expiry unbind registries\n";
}

void testSecOpenRejectedWhileNonSrvWorkspaceActive() {
  TestHarness::ScopedTempDir tmp("tme_sec_non_srv_guard");
  const fs::path dat_client_dir = tmp.path / "dat_client";
  const fs::path srv_client_dir = tmp.path / "srv_client";
  const fs::path sec_dir = tmp.path / "some_sec";
  writeMinimalDatAndSpr(dat_client_dir);
  writeMinimalSrvClient(srv_client_dir);
  writeFile(sec_dir / "0010-0010-07.sec", "1-2: Content={100}\n");

  LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage(&paths);
  Services::ConfigService config;
  config.setConfigPath(tmp.path / "cfg" / "config.toml");
  Services::ClientVersionRegistry registry(storage);
  Services::RecentLocationsService recent;
  Services::ViewSettings view_settings;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  FeedbackService feedback;

  Domain::ClientVersion dat_cv;
  dat_cv.setIndex(1u);
  dat_cv.setVersion(1098u);
  dat_cv.setName("DAT Workspace");
  dat_cv.setClientPath(dat_client_dir);
  dat_cv.setDataSource(Domain::ItemDataSource::DAT);
  dat_cv.setDatFormat(Domain::DatFormat::Format1057);
  dat_cv.setExtendedOverride(true);
  dat_cv.setFrameDurationsOverride(false);
  dat_cv.setFrameGroupsOverride(false);
  Services::ClientDataService live_cd;
  require(live_cd.load(dat_client_dir, {}, dat_cv, Domain::ItemDataSource::DAT,
                       nullptr, true)
              .success,
          "Live DAT client load failed");
  require(live_cd.getDataSource() == Domain::ItemDataSource::DAT,
          "Live client must report DAT data source");
  Services::SpriteManager live_sm(live_cd.getSpriteSource(), false);
  brush_registry.setClientDataService(&live_cd);
  tileset_service.setClientDataService(&live_cd);
  ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};

  Domain::ClientVersion srv_cv = dat_cv;
  srv_cv.setIndex(2u);
  srv_cv.setName("SRV Profile");
  srv_cv.setClientPath(srv_client_dir);
  srv_cv.setDataSource(Domain::ItemDataSource::SRV);
  srv_cv.setCustomItemsDbPath(srv_client_dir / "items.srv");
  require(registry.addClient(srv_cv), "addClient failed for SRV");
  const uint32_t srv_idx = registry.getAllVersions().back()->getIndex();

  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler handler(config, registry, recent,
                                        tab_manager, brush_registry,
                                        tileset_service, op_coord);
  handler.setFeedbackSink(&feedback);
  handler.setExistingResources(&live_cd, &live_sm);

  handler.handleOpenSecMapDirect(sec_dir, srv_idx);
  require(!op_coord.isRunning(),
          "Opening SEC while non-SRV workspace is open must be rejected immediately");
  require(brush_registry.getClientDataService() == &live_cd,
          "Live workspace BrushRegistry binding must remain untouched");
  const auto modal = feedback.frontModal();
  require(modal != nullptr && modal->kind == ModalKind::Alert &&
              modal->severity == Severity::Error &&
              modal->title == "SRV Client Required",
          "Rejecting SEC load on non-SRV workspace must surface Error alert");

  brush_registry.setClientDataService(nullptr);
  tileset_service.setClientDataService(nullptr);
  std::cout << "[PASS] SEC open rejected cleanly while non-SRV workspace is active\n";
}

void testCommitThenCancelRacePreservesCommittedSave() {
  TestHarness::ScopedTempDir tmp("tme_commit_then_cancel_race");
  const fs::path map_path = tmp.path / "committed.otbm";
  const fs::path copy_path = tmp.path / "converted_copy.otbm";

  LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage(&paths);
  Services::ClientVersionRegistry registry(storage);
  Services::ViewSettings view_settings;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  AppLogic::MapTabManager tabs;
  AppLogic::MapLoadingService loader(registry, brush_registry,
                                     tileset_service);
  FeedbackService feedback;

  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(64, 64, 1098,
                 Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57);
  map->setName("commit_race");
  map->setFilename(Utils::fromUtf8Path(map_path));
  map->getOrCreateTile(Domain::Position(10, 10, 7))
      ->setGround(std::make_unique<Domain::Item>(100u));
  tabs.openMap(std::move(map), map_path);
  auto *session = tabs.getSession(0);
  session->setModified(true);

  struct CancelAt100Reporter final : IProgressReporter {
    IProgressReporter &inner;
    AppLogic::OperationCoordinator &coord;
    bool fired = false;

    CancelAt100Reporter(IProgressReporter &r, AppLogic::OperationCoordinator &c)
        : inner(r), coord(c) {}
    void report(float fraction, std::string_view stage,
                std::string_view detail = {}) override {
      inner.report(fraction, stage, detail);
      if (!fired && fraction >= 0.999f) {
        fired = true;
        coord.requestCancel();
      }
    }
    void setIndeterminate(std::string_view stage) override {
      inner.setIndeterminate(stage);
    }
    bool isCancelled() const noexcept override { return inner.isCancelled(); }
  };

  struct CancelAt100Runner final : IOperationRunner {
    std::atomic<bool> injected_cancel{false};
    AppLogic::OperationCoordinator inner;

    bool isRunning() const noexcept override { return inner.isRunning(); }
    bool startAsync(AsyncOperationSpec spec) override {
      auto orig_worker = std::move(spec.worker);
      spec.worker = [this, w = std::move(orig_worker)](
                        IProgressReporter &r) -> JobState {
        CancelAt100Reporter proxy(r, inner);
        const JobState st = w(proxy);
        injected_cancel.store(proxy.fired, std::memory_order_release);
        return st;
      };
      return inner.startAsync(std::move(spec));
    }
    bool startTimeSlicedTask(TimeSlicedJobSpec spec) override {
      return inner.startTimeSlicedTask(std::move(spec));
    }
    void requestCancel() noexcept override { inner.requestCancel(); }
  };

  // 1) MapSaveCoordinator: cancel arriving right after tx.commit() (at 100%)
  //    MUST still commit clean state, disk_mtime_, and cb(true).
  {
    CancelAt100Runner runner;
    AppLogic::MapSaveCoordinator saver(tabs, loader, runner);
    saver.setFeedbackSink(&feedback);
    bool cb_called = false;
    bool cb_ok = false;

    saver.saveSessionAsync(session->getID(), [&](bool ok) {
      cb_called = true;
      cb_ok = ok;
    });
    drainCoordinator(runner.inner);

    require(runner.injected_cancel.load(std::memory_order_acquire),
            "Test harness must trigger cancel right after commit");
    require(cb_called && cb_ok && fs::exists(map_path) &&
                !session->isModified(),
            "P0-13: Committed map save must stay Completed even if cancel raced after commit");
    const auto status = feedback.activeStatus();
    require(status.has_value() && status->severity == Severity::Success,
            "P0-13: Committed map save must post Success status, not cancelled");
  }

  // 2) MapConversionHandler::saveConvertedCopy: cancel after commit MUST stay Completed.
  {
    TestSupport::MockFileDialogService dialogs(
        TestSupport::MockFileDialogService::DispatchMode::Immediate);
    dialogs.setNextSavePath(copy_path);
    CancelAt100Runner runner;
    AppLogic::MapConversionHandler converter(tabs, nullptr, runner);
    converter.setFeedbackSink(&feedback);
    converter.setFileDialogService(&dialogs);

    Domain::MapFormatProfile target_prof =
        Domain::resolveDefaultProfileForFamily(Domain::ServerFamily::Tfs);
    converter.saveConvertedCopy(session->getID(), target_prof, 3u, 57u, false,
                                &loader.zoneCodecs(), nullptr);
    drainCoordinator(runner.inner);

    require(runner.injected_cancel.load(std::memory_order_acquire),
            "Test harness must trigger cancel right after saveConvertedCopy commit");
    require(fs::exists(copy_path), "Converted copy file must exist on disk");
    const auto status = feedback.activeStatus();
    require(status.has_value() && status->severity == Severity::Success,
            "P0-13: Committed converted copy must post Success status, not cancelled");
  }

  std::cout << "[PASS] P0-13 commit-then-cancel race preserves Completed state\n";
}

void testBusyRunnerRejectionReportsWarningAndFailsCallback() {
  TestHarness::ScopedTempDir tmp("tme_busy_runner_reject");
  LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage(&paths);
  Services::ClientVersionRegistry registry(storage);
  Services::ViewSettings view_settings;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  AppLogic::MapTabManager tabs;
  AppLogic::MapLoadingService loader(registry, brush_registry,
                                     tileset_service);
  FeedbackService feedback;

  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(32, 32, 1098,
                 Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57);
  const fs::path map_path = tmp.path / "busy_test.otbm";
  map->setFilename(Utils::fromUtf8Path(map_path));
  tabs.openMap(std::move(map), map_path);
  auto *session = tabs.getSession(0);

  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapSaveCoordinator saver(tabs, loader, op_coord);
  saver.setFeedbackSink(&feedback);

  std::atomic<bool> release_blocker{false};
  bool save_cb_called = false;
  bool save_cb_ok = true;

  require(op_coord.startAsync(AsyncOperationSpec{
              .title = "Blocking Job",
              .initial_stage = "Busy...",
              .worker =
                  [&release_blocker](IProgressReporter &r) {
                    while (!release_blocker.load(std::memory_order_acquire) &&
                           !r.isCancelled()) {
                      std::this_thread::sleep_for(std::chrono::milliseconds{1});
                    }
                    return JobState::Completed;
                  },
          }),
          "Failed to start blocking job");

  saver.saveSessionAsync(session->getID(), [&](bool ok) {
    save_cb_called = true;
    save_cb_ok = ok;
  });
  require(save_cb_called && !save_cb_ok,
          "Busy startAsync rejection must invoke completion callback with false");
  const auto status = feedback.activeStatus();
  require(status.has_value() && status->severity == Severity::Warning,
          "Busy startAsync rejection must post Warning status");

  release_blocker.store(true, std::memory_order_release);
  drainCoordinator(op_coord);
  std::cout << "[PASS] Busy IOperationRunner rejection reports warning & fails callback\n";
}

void testOtbmTwoStageCancelFailureAndOwnerExpiry() {
  TestHarness::ScopedTempDir tmp("tme_async_otbm_pipeline");
  const fs::path ver_dir = tmp.path / "data" / "dat_pack";
  const fs::path client_dir = tmp.path / "dat_client";
  const fs::path valid_otbm = tmp.path / "valid_world.otbm";

  writeMinimalDatAndSpr(client_dir);
  writeMaterialsWithMetaItems(ver_dir);

  {
    Domain::ChunkedMap src_map;
    src_map.createNew(64, 64, 1098,
                      Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57,
                      "OTBM pipeline test");
    for (int y = 0; y < 16; ++y) {
      for (int x = 0; x < 16; ++x) {
        auto *tile = src_map.getOrCreateTile(x, y, 7);
        tile->setGround(std::make_unique<Domain::Item>(100u));
        tile->addItem(std::make_unique<Domain::Item>(102u));
      }
    }
    const auto wr = IO::OtbmWriter::write(valid_otbm, src_map);
    require(wr.success, "Failed to write valid test OTBM: " + wr.error);
  }

  LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage(&paths);
  Services::ClientVersionRegistry registry(storage);
  Services::ViewSettings view_settings;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  FeedbackService feedback;

  Domain::ClientVersion cv;
  cv.setIndex(1u);
  cv.setVersion(1098u);
  cv.setName("Synthetic DAT OTBM");
  cv.setClientPath(client_dir);
  cv.setDataSource(Domain::ItemDataSource::DAT);
  cv.setDataDirectory("dat_pack");
  cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setExtendedOverride(true);
  cv.setFrameDurationsOverride(false);
  cv.setFrameGroupsOverride(false);
  require(registry.addClient(cv), "addClient failed for DAT OTBM test");
  const uint32_t idx = registry.getAllVersions().back()->getIndex();

  AppLogic::MapLoadingService loading(registry, brush_registry,
                                      tileset_service);

  // 1) OTBM Stage-1 late cancel: Stage 1 worker finishes before tick(), user
  //    cancels in that window -> must NOT bind BrushRegistry or spawn Stage 2.
  {
    feedback.clearStatus();
    Core::ScopedOwner owner;
    bool finished = false;
    ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};
    StageGateRunner runner;

    auto plan = loading.prepareOtbmPlan(valid_otbm, idx, nullptr,
                                        /*ignore_signatures=*/true);
    require(plan.ok && plan.client_request.has_value(),
            "prepareOtbmPlan failed for Stage-1 late cancel: " + plan.error);
    require(loading.startOtbmLoad(
                runner, owner.token(), &feedback, std::move(plan), nullptr,
                [&](AppLogic::MapLoadingResult) { finished = true; }),
            "startOtbmLoad failed for Stage-1 late cancel");

    for (int i = 0;
         i < 2000 &&
         !runner.first_worker_returned.load(std::memory_order_acquire);
         ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(runner.first_worker_returned.load(std::memory_order_acquire),
            "OTBM Stage 1 worker must complete before late cancel");
    runner.requestCancel();
    drainCoordinator(runner.inner);

    require(runner.start_count.load(std::memory_order_acquire) == 1,
            "OTBM Stage-1 late cancel must prevent Stage 2 from starting");
    require(!finished, "OTBM Stage-1 late cancel must not invoke on_finished");
    require(brush_registry.getClientDataService() == nullptr,
            "OTBM Stage-1 late cancel must leave BrushRegistry unbound");
    const auto status = feedback.activeStatus();
    require(status.has_value() && status->severity == Severity::Info,
            "OTBM Stage-1 late cancel must post cancel Info status");
  }

  // 2) OTBM Stage-2 cancel: Stage 1 commits & binds BrushRegistry, Stage 2
  //    worker starts and observes cancel -> must cleanly unbind BrushRegistry.
  {
    feedback.clearStatus();
    Core::ScopedOwner owner;
    bool finished = false;
    ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};
    StageGateRunner runner;
    runner.hold_stage2.store(true, std::memory_order_release);
    runner.allow_stage2_proceed.store(false, std::memory_order_release);

    auto plan = loading.prepareOtbmPlan(valid_otbm, idx, nullptr,
                                        /*ignore_signatures=*/true);
    require(plan.ok && plan.client_request.has_value(),
            "prepareOtbmPlan failed for Stage-2 cancel: " + plan.error);
    require(loading.startOtbmLoad(
                runner, owner.token(), &feedback, std::move(plan), nullptr,
                [&](AppLogic::MapLoadingResult) { finished = true; }),
            "startOtbmLoad failed for Stage-2 cancel");

    for (int i = 0;
         i < 3000 &&
         !runner.stage2_worker_entered.load(std::memory_order_acquire);
         ++i) {
      runner.inner.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(runner.stage2_worker_entered.load(std::memory_order_acquire),
            "OTBM Stage 2 worker must start after Stage 1 commits");
    require(brush_registry.getClientDataService() != nullptr,
            "OTBM Stage 1 commit must bind BrushRegistry prior to Stage 2");

    runner.requestCancel();
    runner.allow_stage2_proceed.store(true, std::memory_order_release);
    drainCoordinator(runner.inner);

    require(runner.start_count.load(std::memory_order_acquire) == 2,
            "Expected both OTBM Stage 1 and Stage 2 to launch");
    require(!finished, "OTBM Stage-2 cancel must not invoke on_finished");
    require(brush_registry.getClientDataService() == nullptr,
            "OTBM Stage-2 cancel must unbind BrushRegistry");
    const auto status = feedback.activeStatus();
    require(status.has_value() && status->severity == Severity::Info,
            "OTBM Stage-2 cancel must post cancel Info status");
  }

  // 3) OTBM Stage-2 failure: header valid during prepareOtbmPlan, file
  //    corrupted before Stage 2 read -> error delivered & registries unbound.
  {
    const fs::path corrupt_otbm = tmp.path / "corrupt_stage2.otbm";
    std::error_code ec;
    fs::copy_file(valid_otbm, corrupt_otbm, fs::copy_options::overwrite_existing,
                  ec);
    require(!ec, "Failed to copy valid_otbm for Stage-2 failure test");

    auto plan = loading.prepareOtbmPlan(corrupt_otbm, idx, nullptr,
                                        /*ignore_signatures=*/true);
    require(plan.ok && plan.client_request.has_value(),
            "prepareOtbmPlan failed before corrupting body: " + plan.error);

    // Corrupt file on disk so Stage 2 OtbmReader::read fails cleanly.
    writeFile(corrupt_otbm, "CORRUPTED_OTBM_PAYLOAD");

    Core::ScopedOwner owner;
    AppLogic::MapLoadingResult result;
    bool finished = false;
    ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};
    AppLogic::OperationCoordinator op_coord;

    require(loading.startOtbmLoad(
                op_coord, owner.token(), &feedback, std::move(plan), nullptr,
                [&](AppLogic::MapLoadingResult r) {
                  result = std::move(r);
                  finished = true;
                }),
            "startOtbmLoad failed for Stage-2 failure case");
    drainCoordinator(op_coord);

    require(finished && !result.success && !result.error.empty(),
            "OTBM Stage-2 failure must deliver non-empty error result");
    require(brush_registry.getClientDataService() == nullptr,
            "OTBM Stage-2 failure must unbind BrushRegistry");
  }

  // 4) OTBM Stage-2 owner_token expiry: token expires while Stage 2 worker is
  //    in-flight -> on_finished skipped AND RAII guard unbinds registries!
  {
    Core::ScopedOwner owner;
    bool finished = false;
    ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};
    StageGateRunner runner;
    runner.hold_stage2.store(true, std::memory_order_release);
    runner.allow_stage2_proceed.store(false, std::memory_order_release);

    auto plan = loading.prepareOtbmPlan(valid_otbm, idx, nullptr,
                                        /*ignore_signatures=*/true);
    require(plan.ok && plan.client_request.has_value(),
            "prepareOtbmPlan failed for Stage-2 expiry test: " + plan.error);
    require(loading.startOtbmLoad(
                runner, owner.token(), &feedback, std::move(plan), nullptr,
                [&](AppLogic::MapLoadingResult) { finished = true; }),
            "startOtbmLoad failed for Stage-2 expiry test");

    for (int i = 0;
         i < 3000 &&
         !runner.stage2_worker_entered.load(std::memory_order_acquire);
         ++i) {
      runner.inner.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(runner.stage2_worker_entered.load(std::memory_order_acquire),
            "OTBM Stage 2 worker must enter before owner_token expiry");
    require(brush_registry.getClientDataService() != nullptr,
            "OTBM Stage 1 commit must bind BrushRegistry prior to expiry");

    owner.cancelPending();
    runner.allow_stage2_proceed.store(true, std::memory_order_release);
    drainCoordinator(runner.inner);

    require(runner.start_count.load(std::memory_order_acquire) == 2,
            "Expected both OTBM stages to launch in expiry test");
    require(!finished,
            "Expired owner_token during OTBM Stage 2 must skip on_finished");
    require(brush_registry.getClientDataService() == nullptr,
            "Expired owner_token during OTBM Stage 2 must unbind BrushRegistry via RAII");
  }

  std::cout << "[PASS] OTBM prepareOtbmPlan/startOtbmLoad cancel, failure unbind & owner_token expiry\n";
}

void testClientDataWorkerLoaderNoCwdDataShadowing() {
  TestHarness::ScopedTempDir tmp("tme_worker_loader_no_cwd");
  const fs::path client_dir = tmp.path / "dat_client";
  const fs::path ver_dir = tmp.path / "ver_pack";
  const fs::path bundled_dir = tmp.path / "bundled_root";
  writeMinimalDatAndSpr(client_dir);
  fs::create_directories(ver_dir / "items");
  fs::create_directories(bundled_dir);

  Domain::ClientVersion cv;
  cv.setIndex(1u);
  cv.setVersion(1098u);
  cv.setName("Synthetic DAT Shadow Check");
  cv.setClientPath(client_dir);
  cv.setDataSource(Domain::ItemDataSource::DAT);
  cv.setDatFormat(Domain::DatFormat::Format1057);

  {
    std::ofstream out(ver_dir / "items" / "items.xml",
                      std::ios::binary | std::ios::trunc);
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<items><item id=\"100\" name=\"VersionPackTile\"/></items>\n";
  }
  {
    std::ofstream out(bundled_dir / "items.xml",
                      std::ios::binary | std::ios::trunc);
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<items><item id=\"100\" name=\"BundledRootTile\"/></items>\n";
  }

  auto loadBaseDat = [&](Services::ClientDataService &cd) {
    const auto res =
        cd.load(client_dir, {}, cv, Domain::ItemDataSource::DAT, {},
                /*ignore_signatures=*/true);
    require(res.success, "Synthetic DAT load failed: " + res.error);
  };

  // 1) Empty bundled_root with populated version_data_path loads version pack cleanly.
  {
    Services::ClientDataService cd;
    loadBaseDat(cd);
    require(AppLogic::ClientDataWorkerLoader::tryLoadItems(cd, {}, {}, ver_dir,
                                                           {}),
            "tryLoadItems must load from version_data_path when bundled_root is empty");
    const auto *it = cd.getItemTypeByServerId(100u);
    require(it != nullptr && it->name == "VersionPackTile",
            "tryLoadItems must load VersionPackTile from version_data_path");
  }

  // 2) version_data_path takes precedence over bundled_root.
  {
    Services::ClientDataService cd;
    loadBaseDat(cd);
    require(AppLogic::ClientDataWorkerLoader::tryLoadItems(cd, {}, {}, ver_dir,
                                                           bundled_dir),
            "tryLoadItems must succeed with both version_data_path and bundled_root");
    const auto *it = cd.getItemTypeByServerId(100u);
    require(it != nullptr && it->name == "VersionPackTile",
            "version_data_path must not be shadowed by bundled_root");
  }

  // 3) Empty paths never probe CWD-relative ./data/items.xml even when decoy
  //    files exist in the active working directory.
  {
    const fs::path cwd_decoy_dir = tmp.path / "data";
    fs::create_directories(cwd_decoy_dir / "items");
    for (const fs::path &decoy :
         {cwd_decoy_dir / "items.xml", cwd_decoy_dir / "items" / "items.xml"}) {
      std::ofstream out(decoy, std::ios::binary | std::ios::trunc);
      out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
             "<items><item id=\"100\" name=\"CwdDecoyTile\"/></items>\n";
    }

    struct ScopedCwd {
      fs::path previous;
      explicit ScopedCwd(const fs::path &target)
          : previous(fs::current_path()) {
        fs::current_path(target);
      }
      ~ScopedCwd() {
        std::error_code ec;
        fs::current_path(previous, ec);
      }
    };
    ScopedCwd cwd_guard(tmp.path);

    Services::ClientDataService cd;
    loadBaseDat(cd);
    require(!AppLogic::ClientDataWorkerLoader::tryLoadItems(cd, {}, {}, {}, {}),
            "tryLoadItems with empty roots must not probe CWD ./data/ decoy");
    const auto *it = cd.getItemTypeByServerId(100u);
    require(it != nullptr && it->name != "CwdDecoyTile",
            "Item 100 must remain unaffected by CWD ./data/ decoy");

    Services::ClientDataService cd2;
    loadBaseDat(cd2);
    require(AppLogic::ClientDataWorkerLoader::tryLoadItems(cd2, {}, {}, ver_dir,
                                                           {}),
            "tryLoadItems with empty bundled_root must load version_data_path despite CWD decoy");
    const auto *it2 = cd2.getItemTypeByServerId(100u);
    require(it2 != nullptr && it2->name == "VersionPackTile",
            "CWD ./data/ decoy must not shadow version_data_path");
  }

  std::cout << "[PASS] ClientDataWorkerLoader avoids CWD data/ shadowing and respects version_data_path precedence\n";
}

void testImmediateProgressModalAndChainingDelay() {
  using Clock = AppLogic::OperationCoordinator::Clock;
  auto fake_now = Clock::time_point{std::chrono::seconds{10}};
  AppLogic::OperationCoordinator coord(
      AppLogic::OperationCoordinator::kDefaultDeferredOpenDelay,
      [&fake_now]() { return fake_now; });

  // 1) Default job without modal_open_delay keeps 150ms deferred open.
  std::atomic<bool> release_default{false};
  require(coord.startAsync(AsyncOperationSpec{
              .title = "Default Delay",
              .worker =
                  [&release_default](IProgressReporter &r) {
                    while (!release_default.load(std::memory_order_acquire) &&
                           !r.isCancelled()) {
                      std::this_thread::sleep_for(std::chrono::milliseconds{1});
                    }
                    return JobState::Completed;
                  },
          }),
          "startAsync default delay job failed");
  require(!coord.shouldShowProgressModal(),
          "Default job must stay hidden at 0ms");
  fake_now += std::chrono::milliseconds{149};
  require(!coord.shouldShowProgressModal(),
          "Default job must stay hidden at 149ms");
  fake_now += std::chrono::milliseconds{1};
  require(coord.shouldShowProgressModal(),
          "Default job must show modal at 150ms");
  release_default.store(true, std::memory_order_release);
  drainCoordinator(coord);

  // 2) Map/client loading shows ProgressModal at 0ms and stays visible across
  //    Stage 1 -> Stage 2 chaining.
  TestHarness::ScopedTempDir tmp("tme_immediate_progress_modal");
  const fs::path ver_dir = tmp.path / "data" / "srv_pack";
  const fs::path client_dir = tmp.path / "srv_client";
  const fs::path sec_dir = tmp.path / "sec_world";
  writeMinimalSrvClient(client_dir);
  writeMaterialsWithMetaItems(ver_dir);
  writeFile(sec_dir / "0010-0010-07.sec", "1-2: Content={100, 102}\n");

  LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage(&paths);
  Services::ClientVersionRegistry registry(storage);
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  FeedbackService feedback;

  Domain::ClientVersion cv;
  cv.setIndex(1u);
  cv.setVersion(1098u);
  cv.setName("Synthetic SRV Instant");
  cv.setClientPath(client_dir);
  cv.setDataSource(Domain::ItemDataSource::SRV);
  cv.setDataDirectory("srv_pack");
  cv.setCustomItemsDbPath(client_dir / "items.srv");
  cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setExtendedOverride(true);
  cv.setFrameDurationsOverride(false);
  cv.setFrameGroupsOverride(false);
  require(registry.addClient(cv), "addClient failed");
  const uint32_t idx = registry.getAllVersions().back()->getIndex();

  AppLogic::MapLoadingService loading(registry, brush_registry,
                                      tileset_service);
  Core::ScopedOwner owner;
  ScopedClientUnbindGuard unbind_guard{brush_registry, tileset_service};
  AppLogic::OperationCoordinator instant_coord(
      AppLogic::OperationCoordinator::kDefaultDeferredOpenDelay,
      [&fake_now]() { return fake_now; });

  auto sec_plan = loading.prepareSecPlan(sec_dir, idx, nullptr);
  require(sec_plan.ok, "prepareSecPlan failed");
  require(loading.startSecLoad(instant_coord, owner.token(), &feedback,
                               std::move(sec_plan), nullptr,
                               [](AppLogic::MapLoadingResult) {}),
          "startSecLoad failed");
  require(instant_coord.shouldShowProgressModal(),
          "SEC Stage 1 must show ProgressModal immediately at 0ms");
  drainCoordinator(instant_coord);

  // Also verify New Map startup load shows ProgressModal at 0ms.
  Domain::NewMapConfig cfg;
  cfg.map_name = "instant_new.otbm";
  cfg.map_width = 32;
  cfg.map_height = 32;
  cfg.client_index = idx;
  auto new_plan = loading.prepareNewMapPlan(cfg, idx);
  require(new_plan.ok, "prepareNewMapPlan failed");
  require(loading.startNewMapLoad(instant_coord, owner.token(), &feedback,
                                  std::move(new_plan),
                                  [](AppLogic::MapLoadingResult) {}),
          "startNewMapLoad failed");
  require(instant_coord.shouldShowProgressModal(),
          "New Map load must show ProgressModal immediately at 0ms");
  drainCoordinator(instant_coord);

  // Verify OTBM Stage 1 -> Stage 2 chaining stays visible at 0ms.
  const fs::path otbm_path = tmp.path / "instant_world.otbm";
  {
    Domain::ChunkedMap src_map;
    src_map.createNew(32, 32, 1098,
                      Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57,
                      "Instant OTBM");
    src_map.getOrCreateTile(1, 1, 7)->setGround(
        std::make_unique<Domain::Item>(100u));
    const auto wr = IO::OtbmWriter::write(otbm_path, src_map);
    require(wr.success, "OtbmWriter failed: " + wr.error);
  }
  auto otbm_plan = loading.prepareOtbmPlan(otbm_path, idx, nullptr, true);
  require(otbm_plan.ok, "prepareOtbmPlan failed");
  require(loading.startOtbmLoad(instant_coord, owner.token(), &feedback,
                                std::move(otbm_plan), nullptr,
                                [](AppLogic::MapLoadingResult) {}),
          "startOtbmLoad failed");
  require(instant_coord.shouldShowProgressModal(),
          "OTBM Stage 1 must show ProgressModal immediately at 0ms");
  bool saw_stage2_instant = false;
  uint64_t prev_job = 0u;
  while (instant_coord.isRunning()) {
    const uint64_t cur_job = instant_coord.currentJobId();
    if (prev_job != 0u && cur_job != prev_job) {
      saw_stage2_instant = instant_coord.shouldShowProgressModal();
    }
    prev_job = cur_job;
    instant_coord.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  require(saw_stage2_instant,
          "OTBM Stage 2 chained immediately after Stage 1 must keep ProgressModal visible at 0ms");

  std::cout << "[PASS] Immediate ProgressModal (0ms) and Stage 1->2 chaining delay\n";
}

void testSidecarCreaturePositionIndexingAndCommit() {
  TestHarness::ScopedTempDir tmp("tme_sidecar_creature_index");
  const fs::path otbm_path = tmp.path / "creatures_test.otbm";
  const fs::path spawn_path = tmp.path / "creatures_test-spawn.xml";
  writeFile(spawn_path,
            "<spawns>\n"
            "  <spawn centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"2\">\n"
            "    <monster name=\"TestWolf\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>\n"
            "  </spawn>\n"
            "</spawns>\n");

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098,
                Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57,
                "Sidecar Index Test");
  map.setSpawnFile("creatures_test-spawn.xml");
  map.getOrCreateTile(10, 10, 7)->setGround(std::make_unique<Domain::Item>(100u));
  map.getOrCreateTile(15, 15, 7)->setGround(std::make_unique<Domain::Item>(100u));

  Services::ClientDataService client_data;
  std::vector<std::string> warnings;
  const auto summary = Services::MapSidecarLoader::loadAll(
      otbm_path, map,
      Services::SidecarLoadOptions{
          .client_data = &client_data,
          .scan_map_local_creatures = false,
      },
      warnings);
  require(summary.loaded_creatures == 1, "Expected 1 creature loaded from spawn XML");
  require(summary.creature_positions_indexed,
          "MapSidecarLoader::loadAll must set creature_positions_indexed=true");
  require(summary.creature_tile_positions.size() == 1u &&
              summary.creature_tile_positions[0] == Domain::Position(10, 10, 7),
          "Indexed creature_tile_positions must contain (10, 10, 7)");

  const auto commit = Services::MapSidecarLoader::applySidecarCreatureCommit(
      map, client_data, summary);
  require(commit.missing_synthesized == 1u && commit.catalog_mutated,
          "Indexed sidecar commit must synthesize missing TestWolf placeholder");
  const auto *tile = map.getTile(10, 10, 7);
  require(tile && tile->hasCreature(), "Expected TestWolf on tile (10, 10, 7)");

  // Also verify creature_positions_indexed=false fallback scans via forEachTileMutable.
  Services::ClientDataService fallback_cd;
  Services::SidecarLoadSummary unindexed_summary;
  unindexed_summary.loaded_creatures = 1;
  unindexed_summary.creature_positions_indexed = false;
  const auto fb_commit = Services::MapSidecarLoader::applySidecarCreatureCommit(
      map, fallback_cd, unindexed_summary);
  require(fb_commit.missing_synthesized == 1u && fb_commit.catalog_mutated &&
              fallback_cd.getCreatureType("TestWolf", false) != nullptr,
          "Fallback commit with creature_positions_indexed=false must still register TestWolf");
  std::cout << "[PASS] MapSidecarLoader indexes creature_tile_positions for targeted main-thread commit\n";
}

void testStage1CancelAndWorkerMaterialsCleanup() {
  TestHarness::ScopedTempDir tmp("tme_stage1_materials_cleanup");
  const fs::path ver_dir = tmp.path / "data" / "srv_pack";
  const fs::path client_dir = tmp.path / "srv_client";
  const fs::path sec_dir = tmp.path / "sec_world";
  writeMinimalSrvClient(client_dir);
  writeFile(ver_dir / "borders" / "borders.xml",
            "<materials>\n"
            "  <border id=\"1\" group=\"1\">\n"
            "    <borderitem edge=\"n\" item=\"100\"/>\n"
            "  </border>\n"
            "</materials>\n");
  writeFile(ver_dir / "materials.xml",
            "<materials>\n"
            "  <metaitem id=\"80\"/>\n"
            "  <borders><include file=\"borders/borders.xml\"/></borders>\n"
            "</materials>\n");
  writeFile(sec_dir / "0010-0010-07.sec", "1-2: Content={100}\n");

  LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage(&paths);
  Services::ClientVersionRegistry registry(storage);
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  FeedbackService feedback;

  Domain::ClientVersion cv;
  cv.setIndex(1u);
  cv.setVersion(1098u);
  cv.setName("Synthetic SRV Cleanup");
  cv.setClientPath(client_dir);
  cv.setDataSource(Domain::ItemDataSource::SRV);
  cv.setDataDirectory("srv_pack");
  cv.setCustomItemsDbPath(client_dir / "items.srv");
  cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setExtendedOverride(true);
  cv.setFrameDurationsOverride(false);
  cv.setFrameGroupsOverride(false);
  require(registry.addClient(cv), "addClient failed");
  const uint32_t idx = registry.getAllVersions().back()->getIndex();

  AppLogic::MapLoadingService loading(registry, brush_registry,
                                      tileset_service);
  Core::ScopedOwner owner;
  StageGateRunner runner;

  auto plan = loading.prepareSecPlan(sec_dir, idx, nullptr);
  require(plan.ok, "prepareSecPlan failed");
  require(loading.startSecLoad(runner, owner.token(), &feedback,
                               std::move(plan), nullptr,
                               [](AppLogic::MapLoadingResult) {}),
          "startSecLoad failed");
  for (int i = 0;
       i < 2000 && !runner.first_worker_returned.load(std::memory_order_acquire);
       ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  require(runner.first_worker_returned.load(std::memory_order_acquire),
          "Stage 1 worker must finish before late cancel");
  require(brush_registry.getBorderTemplate(1u) != nullptr &&
              !brush_registry.getNamedBrushes().empty(),
          "Stage 1 worker must populate borders/brushes before commit");
  runner.requestCancel();
  drainCoordinator(runner.inner);

  require(brush_registry.getClientDataService() == nullptr,
          "Late-cancelled Stage 1 must leave BrushRegistry unbound");
  require(brush_registry.getBorderTemplate(1u) == nullptr &&
              brush_registry.getNamedBrushes().empty(),
          "Late-cancelled Stage 1 must clear populated BrushRegistry materials");
  require(!tileset_service.isLoaded(),
          "Late-cancelled Stage 1 must clear TilesetService via Stage1MaterialsGuard");

  // Also test GZIP OTBM + >=16 TileAreas multi-worker monotonic progress.
  auto checkMonotonicProgress = [](const fs::path &path, const char *label) {
    std::vector<int> reported_pcts;
    IO::OtbmReadOptions read_opts;
    read_opts.progress = [&reported_pcts](int pct, const std::string &) {
      if (reported_pcts.empty() || pct != reported_pcts.back()) {
        reported_pcts.push_back(pct);
      }
    };
    const auto read_res = IO::OtbmReader::read(path, read_opts);
    require(read_res.success,
            std::string(label) + " OtbmReader::read failed: " + read_res.error);
    require(reported_pcts.size() >= 4u && reported_pcts.back() == 100,
            std::string(label) + " must emit incremental progress up to 100%");
    for (size_t i = 1; i < reported_pcts.size(); ++i) {
      require(reported_pcts[i] >= reported_pcts[i - 1],
              std::string(label) + " progress must be non-decreasing");
    }
    return reported_pcts;
  };

  const fs::path multi_area_gz = tmp.path / "multi_area_gz.otbm";
  {
    Domain::ChunkedMap src_map;
    src_map.createNew(2048, 2048, 1098,
                      Domain::toRawOtbmVersion(Domain::OtbmVersion::V4), 4, 4,
                      "Multi-Area GZIP World");
    // Spread tiles across 20 distinct 256x256 TileAreas (>= 16 triggers workers).
    for (int j = 0; j < 4; ++j) {
      for (int i = 0; i < 5; ++i) {
        src_map.getOrCreateTile(i * 256 + 1, j * 256 + 1, 7)
            ->setGround(std::make_unique<Domain::Item>(100u));
      }
    }
    IO::OtbmWriteOptions write_opts;
    write_opts.compress_gzip = true;
    const auto wr = IO::OtbmWriter::write(
        multi_area_gz, src_map, Domain::OtbmVersion::V4, nullptr,
        IO::OtbmConversionMode::None, Domain::OtbmWriteTarget::Otbm, nullptr,
        write_opts);
    require(wr.success, "GZIP OtbmWriter failed: " + wr.error);
  }
  const auto gz_pcts = checkMonotonicProgress(multi_area_gz, "GZIP multi-area");
  require(std::any_of(gz_pcts.begin(), gz_pcts.end(),
                      [](int p) { return p >= 2 && p <= 10; }),
          "GZIP OTBM read must report decompression progress in [2, 10]");
  require(std::any_of(gz_pcts.begin(), gz_pcts.end(),
                      [](int p) { return p > 20 && p <= 85; }),
          "Multi-area OTBM must report parallel tile loading progress in (20, 85]");
  std::cout << "[PASS] Stage 1 worker materials cleanup & GZIP/multi-area OtbmReader monotonic progress\n";
}

void testLexicalPathKeyAndTilesetLookup() {
  const fs::path base = fs::current_path() / "lexical_test_dir";
  const fs::path a = base / "tilesets" / "items" / "Nature.xml";
  const fs::path b = base / "tilesets" / "items" / "." / "Nature.xml";
  const fs::path c = base / "tilesets" / "raw" / ".." / "items" / "Nature.xml";
  require(Utils::lexicalPathKey(a) == Utils::lexicalPathKey(b) &&
              Utils::lexicalPathKey(a) == Utils::lexicalPathKey(c),
          "lexicalPathKey must normalize '.' and '..' segments identically");

  const fs::path dir_slash = base / "tilesets/";
  const fs::path dir_clean = base / "tilesets";
  require(Utils::lexicalPathKey(dir_slash) == Utils::lexicalPathKey(dir_clean),
          "lexicalPathKey must strip trailing separators");

#ifdef _WIN32
  const fs::path upper = base / "TILESETS" / "ITEMS" / "NATURE.XML";
  require(Utils::lexicalPathKey(a) == Utils::lexicalPathKey(upper),
          "lexicalPathKey must case-fold ASCII paths on Windows");
#endif

  // Non-ASCII UTF-8 path normalization (Polish diacritics).
  const fs::path utf_a =
      base / Utils::toUtf8Path("G\xC5\x82\xC3\xB3wna mapa") / "test.xml";
  const fs::path utf_b =
      base / Utils::toUtf8Path("G\xC5\x82\xC3\xB3wna mapa") / "." / "test.xml";
  require(!Utils::lexicalPathKey(utf_a).empty() &&
              Utils::lexicalPathKey(utf_a) == Utils::lexicalPathKey(utf_b),
          "lexicalPathKey must handle UTF-8 non-ASCII segments");

  Domain::Tileset::TilesetRegistry ts_reg;
  auto ts = std::make_unique<Domain::Tileset::Tileset>("Nature");
  auto *ts_ptr = ts.get();
  ts_reg.registerTileset(std::move(ts));
  require(ts_reg.getTileset("Nature") == ts_ptr,
          "TilesetRegistry::getTileset must find registered tileset in O(1)");
  ts_reg.updateTilesetSourceFile(*ts_ptr, a);
  require(ts_reg.getTilesetBySourceFile(b) == ts_ptr &&
              ts_reg.getTilesetBySourceFile(c) == ts_ptr,
          "TilesetRegistry::getTilesetBySourceFile must match normalized lexicalPathKey");
  // Duplicate sourceKey preserves first-wins; renaming the first owner restores
  // the second duplicate as the active entry in tilesetsBySourceKey_.
  auto ts_dup = std::make_unique<Domain::Tileset::Tileset>("NatureDup");
  auto *ts_dup_ptr = ts_dup.get();
  ts_dup->setSourceFile(a);
  ts_reg.registerTileset(std::move(ts_dup));
  require(ts_reg.getTilesetBySourceFile(a) == ts_ptr,
          "registerTileset must preserve first-wins on duplicate sourceKey");
  ts_reg.updateTilesetSourceFile(*ts_ptr, dir_clean / "Renamed.xml");
  require(ts_reg.getTilesetBySourceFile(a) == ts_dup_ptr &&
              ts_reg.getTilesetBySourceFile(dir_clean / "Renamed.xml") == ts_ptr,
          "Renaming first duplicate owner must restore remaining duplicate sourceKey");
  ts_reg.updateTilesetSourceFile(*ts_dup_ptr, dir_clean / "Dup.xml");
  require(ts_reg.getTilesetBySourceFile(a) == nullptr &&
              ts_reg.getTilesetBySourceFile(dir_clean / "Dup.xml") == ts_dup_ptr,
          "updateTilesetSourceFile must remove stale source-key entry once last owner leaves");
  std::cout << "[PASS] lexicalPathKey & O(1) TilesetRegistry lookups\n";
}

void testInlineOptionalBordersAndWorkerEntityTokens() {
  TestHarness::ScopedTempDir tmp("tme_inline_opt_borders");
  Brushes::BrushRegistry brush_reg;
  Services::ClientDataService client_data;
  auto &store = client_data.getMutableItemDefinitionStore();
  Domain::ItemDefinition ground_normal;
  ground_normal.server_id = 100;
  ground_normal.client_id = 100;
  ground_normal.group = Domain::ItemGroup::Ground;
  Domain::ItemDefinition ground_opt;
  ground_opt.server_id = 101;
  ground_opt.client_id = 101;
  ground_opt.group = Domain::ItemGroup::Ground;
  Domain::ItemDefinition item_opt;
  item_opt.server_id = 102;
  item_opt.client_id = 102;
  item_opt.group = Domain::ItemGroup::None;
  Domain::ItemDefinition ground_border_non_opt;
  ground_border_non_opt.server_id = 103;
  ground_border_non_opt.client_id = 103;
  ground_border_non_opt.group = Domain::ItemGroup::Ground;
  store.setItems({ground_normal, ground_opt, item_opt, ground_border_non_opt});

  Brushes::BorderBlock opt_block;
  opt_block.setOptional(true);
  opt_block.setGroundEquivalent(100);
  opt_block.addItem(Brushes::EdgeType::N, 101, 1);
  opt_block.addItem(Brushes::EdgeType::S, 102, 1);
  brush_reg.registerBorderTemplate(77, std::move(opt_block));
  Brushes::BorderBlock non_opt_block;
  non_opt_block.setOptional(false);
  non_opt_block.setGroundEquivalent(100);
  non_opt_block.addItem(Brushes::EdgeType::N, 103, 1);
  brush_reg.registerBorderTemplate(78, std::move(non_opt_block));
  brush_reg.bindBorderMetadataToStore(store);

  require(store.hasBorderBindings() &&
              !store.getItemTypeByServerId(100)->isOptionalBorder() &&
              store.getItemTypeByServerId(101)->isOptionalBorder() &&
              store.getItemTypeByServerId(102)->isOptionalBorder() &&
              !store.getItemTypeByServerId(103)->isOptionalBorder(),
          "bindBorderMetadataToStore must populate isOptionalBorder flags");
  require(brush_reg.isOptionalBorderItem(101) &&
              brush_reg.isOptionalBorderItem(102) &&
              !brush_reg.isOptionalBorderItem(100) &&
              !brush_reg.isOptionalBorderItem(103),
          "BrushRegistry bitset fast-path must match optional border membership");

  std::vector<uint8_t> bytes = {'O', 'T', 'B', 'M'};
  auto pushU8 = [&](uint8_t v) { bytes.push_back(v); };
  auto pushU16 = [&](uint16_t v) {
    bytes.push_back(static_cast<uint8_t>(v & 0xFFu));
    bytes.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
  };
  auto pushU32 = [&](uint32_t v) {
    pushU16(static_cast<uint16_t>(v & 0xFFFFu));
    pushU16(static_cast<uint16_t>((v >> 16) & 0xFFFFu));
  };
  // Root + MapData
  pushU8(0xFE); pushU8(0x00); pushU32(2); pushU16(2048); pushU16(2048); pushU32(3); pushU32(57);
  pushU8(0xFE); pushU8(0x02);
  // TileArea 0: (0,0,7)
  pushU8(0xFE); pushU8(0x04); pushU16(0); pushU16(0); pushU8(7);
  // Tile (1,1): inline optional ground 101
  pushU8(0xFE); pushU8(0x05); pushU8(1); pushU8(1); pushU8(9); pushU16(101); pushU8(0xFF);
  // Tile (2,1): inline normal ground 100 + stacked optional item 102
  pushU8(0xFE); pushU8(0x05); pushU8(2); pushU8(1); pushU8(9); pushU16(100);
  pushU8(0xFE); pushU8(0x06); pushU16(102); pushU8(0xFF);
  pushU8(0xFF);
  // Tile (3,1): inline optional ground 101 + child non-optional ground 100 (ReplaceGround clears flag)
  pushU8(0xFE); pushU8(0x05); pushU8(3); pushU8(1); pushU8(9); pushU16(101);
  pushU8(0xFE); pushU8(0x06); pushU16(100); pushU8(0xFF);
  pushU8(0xFF);
  // Tile (4,1): inline optional ground 101 + stacked optional item 102 + child non-optional ground 100 (flag stays set)
  pushU8(0xFE); pushU8(0x05); pushU8(4); pushU8(1); pushU8(9); pushU16(101);
  pushU8(0xFE); pushU8(0x06); pushU16(102); pushU8(0xFF);
  pushU8(0xFE); pushU8(0x06); pushU16(100); pushU8(0xFF);
  pushU8(0xFF);
  // Tile (5,1): PlaceAsGround base+border healing (101 opt ground base=100 -> 103 non-opt border ground base=100)
  pushU8(0xFE); pushU8(0x05); pushU8(5); pushU8(1); pushU8(9); pushU16(101);
  pushU8(0xFE); pushU8(0x06); pushU16(103); pushU8(0xFF);
  pushU8(0xFF);
  // Tile (6,1): intra-area duplicate tile, first optional 101, second non-optional 100 (LastDuplicateTileWins)
  pushU8(0xFE); pushU8(0x05); pushU8(6); pushU8(1); pushU8(9); pushU16(101); pushU8(0xFF);
  pushU8(0xFE); pushU8(0x05); pushU8(6); pushU8(1); pushU8(9); pushU16(100); pushU8(0xFF);
  pushU8(0xFF);
  // TileAreas 1..18 (spread across distinct 256x256 regions to trigger multi-worker >= 16)
  for (int idx = 1; idx <= 18; ++idx) {
    const uint16_t bx = static_cast<uint16_t>((idx % 5) * 256);
    const uint16_t by = static_cast<uint16_t>(((idx / 5) + 1) * 256);
    pushU8(0xFE); pushU8(0x04); pushU16(bx); pushU16(by); pushU8(7);
    pushU8(0xFE); pushU8(0x05); pushU8(1); pushU8(1); pushU8(9);
    pushU16((idx % 3 == 0) ? 101u : 100u); // 6 optional border tiles (idx = 3,6,9,12,15,18)
    pushU8(0xFF);
    pushU8(0xFF);
  }
  // TileArea 19: cross-area duplicate of (1,1,7) overwritten with non-optional 100
  pushU8(0xFE); pushU8(0x04); pushU16(0); pushU16(0); pushU8(7);
  pushU8(0xFE); pushU8(0x05); pushU8(1); pushU8(1); pushU8(9); pushU16(100); pushU8(0xFF);
  pushU8(0xFF);
  // Close MapData, Root
  pushU8(0xFF); pushU8(0xFF);

  const fs::path otbm_path = tmp.path / "opt_inline.otbm";
  {
    std::ofstream out(otbm_path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
  }

  // Expected optional border tiles:
  // (2,1,7) + (4,1,7) + 6 from TileAreas 3,6,9,12,15,18 = 8 total.
  // ((1,1,7) overwritten cross-area; (3,1,7) ReplaceGround; (5,1,7) PlaceAsGround healing; (6,1,7) intra-area dup.)
  IO::OtbmReadOptions opts;
  opts.client_data = &store;
  Domain::EffectiveFormatRules rules;
  rules.stack_quirks = Domain::StackOrderQuirks::LastGroundWinsAlways |
                       Domain::StackOrderQuirks::LastDuplicateTileWins;
  opts.rules = rules;
  const auto res = IO::OtbmReader::read(otbm_path, opts);
  require(res.success && res.map != nullptr, "Inline opt OTBM read failed: " + res.error);
  require(res.optional_border_tiles == 8u,
          "Expected exactly 8 optional border tiles across multi-worker & duplicates");
  require(!res.map->getTile(1, 1, 7)->hasOptionalBorder(),
          "Tile (1,1,7) cross-area overwrite with non-optional ground must clear flag");
  require(res.map->getTile(2, 1, 7)->hasOptionalBorder(),
          "Tile (2,1,7) stacked optional border item must be flagged");
  require(!res.map->getTile(3, 1, 7)->hasOptionalBorder(),
          "Tile (3,1,7) ReplaceGround with non-optional ground must clear optional border flag");
  require(res.map->getTile(4, 1, 7)->hasOptionalBorder(),
          "Tile (4,1,7) ReplaceGround must keep optional border flag when stacked optional item remains");
  require(!res.map->getTile(5, 1, 7)->hasOptionalBorder(),
          "Tile (5,1,7) PlaceAsGround legacy border healing must clear optional border flag");
  require(!res.map->getTile(6, 1, 7)->hasOptionalBorder(),
          "Tile (6,1,7) intra-area duplicate overwrite must clear optional border flag");

  std::unordered_set<uint64_t> seen_ids;
  res.map->forEachTile([&](const Domain::Tile *t) {
    if (const auto *g = t->getGround()) {
      const uint64_t id = g->getInstanceId();
      require((id >> 32) != 0u && seen_ids.insert(id).second,
              "Every loaded ground item must have a unique non-zero epoch EntityInstanceToken");
    }
    for (const auto &it : t->getItems()) {
      const uint64_t id = it->getInstanceId();
      require((id >> 32) != 0u && seen_ids.insert(id).second,
              "Every loaded stacked item must have a unique non-zero epoch EntityInstanceToken");
    }
  });

  // Post-load tile/item creation must not collide with worker-allocated epochs.
  auto *post_tile = res.map->getOrCreateTile(10, 10, 7);
  require(post_tile != nullptr, "Failed to create post-load tile");
  post_tile->setGround(std::make_unique<Domain::Item>(100u));
  const uint64_t post_id = post_tile->getGround()->getInstanceId();
  require((post_id >> 32) != 0u && !seen_ids.contains(post_id),
          "advanceTileEpochFloor must keep post-load item epochs disjoint from worker epochs");

  // insertPreStampedChunk must preserve PR #43 floor/superchunk version bumps.
  const uint64_t floor_ver_before = res.map->getFloorContentVersion(7);
  const uint64_t super_ver_before = res.map->getSuperchunkContentVersion(0, 0, 7);
  auto stamped = std::make_unique<Domain::Chunk>();
  stamped->world_x = 0;
  stamped->world_y = 0;
  stamped->emplaceTile(20, 20, Domain::Position(20, 20, 7), false)
      ->setGround(std::make_unique<Domain::Item>(100u));
  res.map->insertPreStampedChunk(0, 0, 7, std::move(stamped));
  require(res.map->getFloorContentVersion(7) > floor_ver_before &&
              res.map->getSuperchunkContentVersion(0, 0, 7) > super_ver_before,
          "insertPreStampedChunk must bump floor and superchunk content versions");

  // Verify MapOtbmLoadService::load uses inline counts when hasBorderBindings() is true.
  // Note: client_data defaults to ItemDataSource::OTB, which takes precedence over
  // client_version in buildFormatDetectionInput().
  Domain::ClientVersion cv;
  cv.setVersion(1525);
  cv.setDataSource(Domain::ItemDataSource::Protobuf);
  Services::OtbmMapLoadRequest svc_req;
  svc_req.path = otbm_path;
  svc_req.client_data = &client_data;
  svc_req.client_version = &cv;
  svc_req.brush_registry = &brush_reg;
  svc_req.map_client_version = 1525;
  const auto svc_res = Services::MapOtbmLoadService::load(svc_req);
  require(svc_res.success && svc_res.map != nullptr,
          "MapOtbmLoadService::load failed: " + svc_res.error);
  size_t actual_opt_tiles = 0u;
  svc_res.map->forEachTile([&](const Domain::Tile *t) {
    if (t && t->hasOptionalBorder()) {
      ++actual_opt_tiles;
    }
  });
  require(actual_opt_tiles >= 8u &&
              svc_res.optional_borders_reconstructed == actual_opt_tiles,
          "MapOtbmLoadService inline optional border count must match flagged tiles on map");
  require(Services::MapOtbmLoadService::reconstructOptionalBorderFlags(
              *svc_res.map, brush_reg) == 0u,
          "MapOtbmLoadService::load inline optional border stamping must leave 0 missed tiles");

  // Also verify SecTileParser post-loop optional border recompute.
  const fs::path sec_dir = tmp.path / "sec_opt_inline";
  writeFile(sec_dir / "0010-0010-07.sec",
            "1-1: Content={101}\n"
            "2-1: Content={100, 102}\n"
            "3-1: Content={101, 100}\n");
  Domain::ChunkedMap sec_map;
  const auto sec_res = IO::SecReader::read(sec_dir, sec_map, &store);
  require(sec_res.success, "SecReader::read failed: " + sec_res.error);
  require(sec_map.getTile(321, 321, 7) &&
              sec_map.getTile(321, 321, 7)->hasOptionalBorder(),
          "SEC optional ground tile must set optional_border");
  require(sec_map.getTile(322, 321, 7) &&
              sec_map.getTile(322, 321, 7)->hasOptionalBorder(),
          "SEC stacked optional border item must set optional_border");
  require(sec_map.getTile(323, 321, 7) &&
              !sec_map.getTile(323, 321, 7)->hasOptionalBorder(),
          "SEC later non-optional ground in same Content={} must clear optional_border");
  std::cout << "[PASS] Inline optional border stamping, PlaceAsGround/ReplaceGround, SEC recompute, multi-worker epochs & duplicates\n";
}

void testPreSeededCreatureBrushesAndDeferredPlaceholderResolution() {
  TestHarness::ScopedTempDir tmp("tme_preseeded_creatures");
  const fs::path data_dir = tmp.path / "data" / "pack";
  writeFile(data_dir / "materials.xml",
            "<materials>\n"
            "  <tilesets><include file=\"tilesets/creatures.xml\"/></tilesets>\n"
            "  <palettes><include file=\"palettes.xml\"/></palettes>\n"
            "</materials>\n");
  writeFile(data_dir / "tilesets" / "creatures.xml",
            "<tileset name=\"Monsters\">\n"
            "  <creature name=\"PreSeededGoblin\"/>\n"
            "  <brush name=\"deferred_ground\"/>\n"
            "</tileset>\n");
  writeFile(data_dir / "palettes.xml",
            "<palettes><palette name=\"Creature\">"
            "  <tileset><include file=\"tilesets/creatures.xml\"/></tileset>"
            "</palette></palettes>\n");

  LocalPlatformPaths paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage(&paths);
  Services::ClientVersionRegistry ver_reg(storage);
  Brushes::BrushRegistry brush_reg;
  Services::TilesetService tileset_svc(brush_reg);
  AppLogic::MapClientDataSynchronizer sync(ver_reg, brush_reg, tileset_svc);

  AppLogic::ClientDataWorkerOutput worker_out;
  worker_out.success = true;
  worker_out.version_data_path = data_dir;
  worker_out.has_override_creatures_xml = true;
  worker_out.client_data = std::make_unique<Services::ClientDataService>();
  Domain::CreatureType goblin;
  goblin.name = "PreSeededGoblin";
  goblin.is_npc = false;
  goblin.outfit.lookType = 61;
  require(worker_out.client_data->upsertCreatureType(goblin, false) != nullptr,
          "Failed to seed PreSeededGoblin");

  Domain::ClientVersion cv;
  cv.setDataDirectory("pack");
  sync.prepareForAsyncClientLoad();
  sync.populateMaterialsOnWorker(worker_out, cv, {}, {});
  require(worker_out.success && worker_out.materials_populated,
          "populateMaterialsOnWorker failed");

  auto *goblin_brush = brush_reg.getBrushForCreature("PreSeededGoblin", false);
  require(goblin_brush != nullptr &&
              goblin_brush->getType() == Brushes::BrushType::Creature,
          "Pre-seeded creature brush must resolve immediately without placeholder");

  // Also verify precleared=false fallback via commitWorkerOutput preserves pre-seeded brushes.
  AppLogic::ClientDataWorkerOutput fallback_out;
  fallback_out.success = true;
  fallback_out.materials_populated = false;
  fallback_out.version_data_path = data_dir;
  fallback_out.has_override_creatures_xml = true;
  fallback_out.client_data = std::make_unique<Services::ClientDataService>();
  require(fallback_out.client_data->upsertCreatureType(goblin, false) != nullptr,
          "Failed to seed fallback PreSeededGoblin");
  const auto committed = sync.commitWorkerOutput(std::move(fallback_out), cv);
  require(committed.success, "commitWorkerOutput fallback failed");
  const auto *fb_monsters =
      tileset_svc.getTilesetRegistry().getTileset("Monsters");
  auto *fb_goblin = brush_reg.getBrushForCreature("PreSeededGoblin", false);
  require(fb_monsters && fb_goblin &&
              fb_monsters->containsBrushId(brush_reg.getBrushId(fb_goblin)),
          "precleared=false fallback must pre-seed creature brush before parsing tilesets");

  // Also verify direct PendingPlaceholder::tileset resolution when brush is added late.
  Domain::Tileset::TilesetRegistry ts_reg;
  Brushes::BrushRegistry ph_reg;
  Brushes::Xml::TilesetXmlReader reader(ph_reg, ts_reg);
  reader.setDeferPlaceholderResolution(true);
  require(reader.loadTilesetFile(data_dir / "tilesets" / "creatures.xml"),
          "loadTilesetFile failed");
  auto pending = reader.takePendingPlaceholders();
  require(!pending.empty() && pending[0].tileset != nullptr,
          "PendingPlaceholder must store direct Tileset pointer");
  ph_reg.addBrush(std::make_unique<Brushes::GroundBrush>("deferred_ground", 0, ph_reg));
  const size_t resolved =
      Brushes::Xml::TilesetXmlReader::resolvePendingPlaceholders(
          pending, ts_reg, ph_reg);
  require(resolved >= 1u,
          "resolvePendingPlaceholders must resolve deferred_ground via direct Tileset*");

  // Verify ScopedListenerSuppression blocks lifecycle callbacks while active.
  int cleared_events = 0;
  const auto lid = ph_reg.addLifecycleListener({
      .onRegistryCleared = [&]() { ++cleared_events; },
  });
  {
    Brushes::BrushRegistry::ScopedListenerSuppression suppress(ph_reg);
    ph_reg.clearMaterials();
  }
  require(cleared_events == 0,
          "ScopedListenerSuppression must suppress onRegistryCleared while in scope");
  ph_reg.clearMaterials();
  require(cleared_events == 1,
          "Lifecycle callbacks must resume after ScopedListenerSuppression exits");
  ph_reg.removeLifecycleListener(lid);
  std::cout << "[PASS] Pre-seeded creature brushes (precleared=true/false) & direct PendingPlaceholder::tileset resolution\n";
}

} // namespace

TME_TEST_MAIN(MapLoadingServiceAsyncTests) {
  try {
    testAsyncSecTwoStageLoad();
    testAsyncNewMapFromStartupUnifiedPipeline();
    testLateCancelAfterWorkerDoneOverridesCompletion();
    testStage2FailureCancelAndOwnerExpiryUnbindRegistries();
    testSecOpenRejectedWhileNonSrvWorkspaceActive();
    testCommitThenCancelRacePreservesCommittedSave();
    testBusyRunnerRejectionReportsWarningAndFailsCallback();
    testOtbmTwoStageCancelFailureAndOwnerExpiry();
    testClientDataWorkerLoaderNoCwdDataShadowing();
    testImmediateProgressModalAndChainingDelay();
    testSidecarCreaturePositionIndexingAndCommit();
    testStage1CancelAndWorkerMaterialsCleanup();
    testLexicalPathKeyAndTilesetLookup();
    testInlineOptionalBordersAndWorkerEntityTokens();
    testPreSeededCreatureBrushesAndDeferredPlaceholderResolution();
    std::cout << "ALL MapLoadingServiceAsyncTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MapLoadingServiceAsyncTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
