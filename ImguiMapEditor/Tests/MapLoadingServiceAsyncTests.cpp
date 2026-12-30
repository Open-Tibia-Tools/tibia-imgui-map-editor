#include "Application/ClientDataWorkerLoader.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapConversionHandler.h"
#include "Application/MapLoadingService.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapSaveCoordinator.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Core/IPlatformPaths.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "IO/Otbm/OtbmWriter.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/TestTempDir.h"
#include "Utils/PathUtf8.h"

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

void writeFile(const fs::path &p, std::string_view content) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  require(out.is_open(), "Failed to create file: " + Utils::fromUtf8Path(p));
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  require(out.good(), "Failed to write file: " + Utils::fromUtf8Path(p));
}

void writeMinimalDatAndSpr(const fs::path &client_dir) {
  auto appendU16 = [](std::vector<uint8_t> &b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
  };
  auto appendU32 = [](std::vector<uint8_t> &b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
  };

  std::vector<uint8_t> dat;
  appendU32(dat, 0x12345678u);
  appendU16(dat, 102u);
  appendU16(dat, 0u);
  appendU16(dat, 0u);
  appendU16(dat, 0u);
  for (uint16_t id = 100u; id <= 102u; ++id) {
    if (id == 100u) {
      dat.push_back(0x00u); // GROUND
      appendU16(dat, 100u);
    }
    dat.push_back(0xFFu);
    dat.push_back(1u);
    dat.push_back(1u);
    dat.push_back(1u);
    dat.push_back(1u);
    dat.push_back(1u);
    dat.push_back(1u);
    dat.push_back(1u);
    appendU32(dat, static_cast<uint32_t>(id - 99u));
  }
  writeFile(client_dir / "Tibia.dat",
            std::string_view(reinterpret_cast<const char *>(dat.data()),
                             dat.size()));

  std::vector<uint8_t> spr;
  appendU32(spr, 0x87654321u);
  appendU32(spr, 3u);
  appendU32(spr, 0u);
  appendU32(spr, 0u);
  appendU32(spr, 0u);
  writeFile(client_dir / "Tibia.spr",
            std::string_view(reinterpret_cast<const char *>(spr.data()),
                             spr.size()));
}

struct LocalPlatformPaths final : Core::IPlatformPaths {
  fs::path base_dir;
  fs::path pref_dir;
  LocalPlatformPaths(fs::path base, fs::path pref)
      : base_dir(std::move(base)), pref_dir(std::move(pref)) {}
  fs::path getBaseDir() const override { return base_dir; }
  fs::path getPrefDir() const override { return pref_dir; }
};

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
  bool isBlockingUi() const noexcept override {
    return inner.isBlockingUi();
  }
  std::optional<uint64_t> getLockedSessionId() const noexcept override {
    return inner.getLockedSessionId();
  }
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

void drainCoordinator(AppLogic::OperationCoordinator &coord) {
  for (int i = 0; i < 3000 && coord.isRunning(); ++i) {
    coord.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  require(!coord.isRunning(), "OperationCoordinator failed to finish");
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
    bool isBlockingUi() const noexcept override {
      return inner.isBlockingUi();
    }
    std::optional<uint64_t> getLockedSessionId() const noexcept override {
      return inner.getLockedSessionId();
    }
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
    saver.setStoragePaths(storage);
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
                !session->isModified() && session->getDiskMtime().has_value(),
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
    converter.setStoragePaths(storage);

    Domain::MapFormatProfile target_prof =
        Domain::resolveDefaultProfileForFamily(Domain::ServerFamily::Tfs);
    converter.saveConvertedCopy(target_prof, 3u, 57u, false,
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
  saver.setStoragePaths(storage);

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

} // namespace

int main() {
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
    std::cout << "ALL MapLoadingServiceAsyncTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MapLoadingServiceAsyncTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
