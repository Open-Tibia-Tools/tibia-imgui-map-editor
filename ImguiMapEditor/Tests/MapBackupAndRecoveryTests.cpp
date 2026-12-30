#include "Application/AppStateManager.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Controllers/StartupController.h"
#include "Core/IPlatformPaths.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MapInstance.h"
#include "Domain/OtbmVersion.h"
#include "IO/AtomicFile.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Map/MapBackupService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include "Utils/PathUtf8.h"

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/types.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services;
using namespace MapEditor::Services::UserFeedback;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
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

std::string readTextFile(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  require(in.is_open(), "Failed to open file: " + Utils::fromUtf8Path(path));
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

struct TempPlatformPaths final : Core::IPlatformPaths {
  fs::path base_dir;
  fs::path pref_dir;
  TempPlatformPaths(fs::path base, fs::path pref)
      : base_dir(std::move(base)), pref_dir(std::move(pref)) {}
  fs::path getBaseDir() const override { return base_dir; }
  fs::path getPrefDir() const override { return pref_dir; }
};

uint64_t findGuaranteedDeadPid() {
  // Keep candidate strictly within signed 32-bit pid_t range (<= INT_MAX) so
  // POSIX builds exercise ::kill(pid, 0) instead of hitting the overflow guard.
  for (uint64_t candidate = 2000000000ull; candidate > 1999996000ull;
       candidate -= 4ull) {
#ifndef _WIN32
    require(candidate <=
                static_cast<uint64_t>(std::numeric_limits<pid_t>::max()),
            "POSIX dead-PID candidate must fit within pid_t");
#endif
    if (!MapBackupService::isMarkerProcessAlive(candidate, 0u, 0u)) {
      return candidate;
    }
  }
  throw std::runtime_error("Could not find a dead PID for crash recovery test");
}

std::unique_ptr<Domain::ChunkedMap> makePopulatedMap(const fs::path &path) {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(64, 64, 1098,
                 Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57);
  map->setName("backup_test");
  map->setFilename(Utils::fromUtf8Path(path));
  if (auto *tile = map->getOrCreateTile(Domain::Position(10, 10, 7))) {
    auto ground = std::make_unique<Domain::Item>(100);
    tile->setGround(std::move(ground));
  }
  return map;
}

void testMarkerSequenceAndCleanSaveCleanup() {
  TestHarness::ScopedTempDir tmp("tme_backup_marker_seq");
  const fs::path cfg_dir = tmp.path / "config";

  const fs::path m1 = MapBackupService::allocateCrashMarkerPath(cfg_dir);
  const fs::path m2 = MapBackupService::allocateCrashMarkerPath(cfg_dir);
  require(m1 != m2,
          "Two marker allocations in same process must have distinct sequences");
  const std::string m1_name = Utils::fromUtf8Path(m1.filename());
  require(m1_name.starts_with("saving.") && m1_name.ends_with(".json"),
          "Crash marker filename must follow saving.<pid>.<instance_hex>.<seq>.json");
  const std::string inst_hex =
      std::format("{:016x}", MapBackupService::currentProcessInstanceId());
  require(m1_name.find(inst_hex) != std::string::npos,
          "Crash marker filename must include per-process instance_id hex");

  // Save twice to same existing path with always_make_backup = false ->
  // marker must be deleted and zero '~' files left on disk.
  const fs::path map_path = tmp.path / "world.otbm";
  auto map = makePopulatedMap(map_path);
  MapSavingService saver;

  const auto r1 = saver.save(
      map_path, *map,
      MapSaveOptions{
          .always_make_backup = false,
          .is_save_as = false,
          .crash_marker_path = MapBackupService::allocateCrashMarkerPath(cfg_dir),
      });
  require(r1.success, "Initial save failed: " + r1.error);

  const fs::path marker_for_r2 =
      MapBackupService::allocateCrashMarkerPath(cfg_dir);
  const auto r2 = saver.save(
      map_path, *map,
      MapSaveOptions{
          .always_make_backup = false,
          .is_save_as = false,
          .crash_marker_path = marker_for_r2,
      });
  require(r2.success, "Second save failed: " + r2.error);
  require(!fs::exists(marker_for_r2),
          "Crash marker must be deleted after clean save");
  require(!fs::exists(Utils::appendUtf8Suffix(map_path, "~")),
          "Temp '~' backup must be deleted when always_make_backup is false");

  // Verify JSON schema written by serializeCrashMarkerJson
  const std::vector<fs::path> backups{Utils::appendUtf8Suffix(map_path, "~")};
  const std::string json_str = MapBackupService::serializeCrashMarkerJson(
      12345u, "2026-12-29T18:00:00Z", map_path, backups, 0xCAFEBABE12345678ull,
      987654321ull);
  const auto parsed = nlohmann::json::parse(json_str);
  require(parsed["pid"].get<uint64_t>() == 12345u &&
              parsed["instance_id"].get<uint64_t>() == 0xCAFEBABE12345678ull &&
              parsed["process_start_time"].get<uint64_t>() == 987654321ull &&
              parsed["started_at"].get<std::string>() == "2026-12-29T18:00:00Z" &&
              parsed["target_otbm"].get<std::string>() ==
                  Utils::fromUtf8Path(map_path) &&
              parsed["backup_paths"].size() == 1u,
          "Crash marker JSON must store pid, instance_id, process_start_time, started_at, target_otbm, backup_paths");

  std::cout << "[PASS] Per-PID+seq JSON marker & clean save cleanup\n";
}

void testConcurrentLivePidIgnoredWhileDeadPidRecoveredAndRestartPreserves() {
  TestHarness::ScopedTempDir tmp("tme_backup_live_dead_pid");
  const fs::path cfg_dir = tmp.path / "config";
  const fs::path crash_dir = MapBackupService::crashRecoveryDir(cfg_dir);
  fs::create_directories(crash_dir);

  const uint64_t live_pid = IO::currentProcessId();
  const uint64_t dead_pid = findGuaranteedDeadPid();
  require(MapBackupService::isMarkerProcessAlive(
              live_pid, MapBackupService::currentProcessInstanceId(),
              MapBackupService::currentProcessStartTime()),
          "Current process PID must report alive");
  require(!MapBackupService::isMarkerProcessAlive(dead_pid, 0u, 0u),
          "Dead PID must report not alive");

  // Live-PID map + backup
  const fs::path live_target = tmp.path / "live_map.otbm";
  const fs::path live_backup = Utils::appendUtf8Suffix(live_target, "~");
  writeTextFile(live_target, "LIVE_NEW");
  writeTextFile(live_backup, "LIVE_OLD");
  const fs::path live_marker = crash_dir / "saving.live.1.json";
  const std::vector<fs::path> live_backups{live_backup};
  writeTextFile(live_marker, MapBackupService::serializeCrashMarkerJson(
                                 live_pid, "2026-12-29T18:00:00Z", live_target,
                                 live_backups));

  // Dead-PID map + backup with ';', Portuguese diacritics, and literal '~' in stem!
  const fs::path special_dir =
      tmp.path / Utils::toUtf8Path("pasta;teste_ação_çéóê");
  const fs::path dead_target =
      special_dir / Utils::toUtf8Path("mapa;coração~v1.otbm");
  const fs::path dead_backup = Utils::appendUtf8Suffix(dead_target, "~");
  writeTextFile(dead_target, "CORRUPTED_PARTIAL");
  writeTextFile(dead_backup, "GOOD_ORIGINAL_DATA");
  const fs::path dead_marker = crash_dir / "saving.dead.2.json";
  const std::vector<fs::path> dead_backups{dead_backup};
  writeTextFile(dead_marker, MapBackupService::serializeCrashMarkerJson(
                                 dead_pid, "2026-12-29T18:01:00Z", dead_target,
                                 dead_backups));

  // Empty-backup dead marker must be ignored AND NEVER deleted during scan!
  const fs::path empty_marker = crash_dir / "saving.empty.3.json";
  const std::vector<fs::path> no_backups;
  writeTextFile(empty_marker, MapBackupService::serializeCrashMarkerJson(
                                  dead_pid, "2026-12-29T18:02:00Z", dead_target,
                                  no_backups));

  const auto records = MapBackupService::scanCrashMarkers(cfg_dir);
  require(records.size() == 1u && records[0].pid == dead_pid &&
              records[0].marker_path == dead_marker &&
              records[0].backup_paths.size() == 1u &&
              records[0].backup_paths[0] == dead_backup,
          "scanCrashMarkers must ignore live PID & empty sets and find dead PID");
  require(fs::exists(live_marker) && fs::exists(dead_marker) &&
              fs::exists(empty_marker),
          "scanCrashMarkers must NEVER delete any marker files");

  // Wire real StartupController::checkCrashRecovery() to test simulated restart
  // while modal is unresolved (marker must remain!) -> then [Recover Map]!
  TempPlatformPaths platform_paths{tmp.path, cfg_dir};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ConfigService config;
  config.setConfigPath(cfg_dir / "config.toml");
  Services::ClientVersionRegistry registry(storage_paths);
  Services::RecentLocationsService recent;
  Services::ViewSettings view_settings;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  AppStateManager state_mgr;
  FeedbackService feedback;
  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler map_ops(config, registry, recent,
                                        tab_manager, brush_registry,
                                        tileset_service, op_coord);
  UI::StartupDialog dialog;
  dialog.initialize(&registry, &config);
  AppLogic::StartupController startup(dialog, map_ops, config, registry, recent,
                                      state_mgr);
  startup.setFeedbackSink(&feedback);

  // Boot 1: modal posted, user closes/crashes app (Esc or cancelAllPendingModals)
  // without choosing Recover or Ignore -> marker MUST stay on disk!
  startup.checkCrashRecovery(cfg_dir);
  const auto m1 = feedback.frontModal();
  require(m1 != nullptr && m1->kind == ModalKind::Choice &&
              m1->title == "Editor Crashed" && m1->options.size() == 2u,
          "checkCrashRecovery must post 'Editor Crashed' ChoiceRequest");
  require(feedback.escapeFrontModal(m1->id), "Esc dismiss failed");
  require(fs::exists(dead_marker) && fs::exists(dead_backup),
          "Unresolved/escaped crash modal must preserve marker & backup for next boot");

  // Boot 2: user clicks [Recover Map] (option 0) -> restores original UTF-8+';'+'~'
  // file and ONLY THEN deletes dead_marker (leaving live_marker untouched!).
  startup.checkCrashRecovery(cfg_dir);
  const auto m2 = feedback.frontModal();
  require(m2 != nullptr && feedback.resolveFrontChoice(0u, m2->id),
          "Recover Map click failed");
  require(readTextFile(dead_target) == "GOOD_ORIGINAL_DATA",
          "Recover Map must atomically restore '<stem>~' -> '<stem>' (preserving inner '~')");
  require(!fs::exists(dead_backup), "Restored '~' backup should be moved into target");
  require(!fs::exists(dead_marker), "Dead marker must be deleted AFTER successful recovery");
  require(fs::exists(live_marker) && readTextFile(live_target) == "LIVE_NEW",
          "Live-PID marker and target must remain completely untouched");

  std::cout << "[PASS] Concurrent live/dead PID, restart preservation, and UTF-8+';'+'~' recovery\n";
}

void testRecoveryFailurePreservesMarkerAndSurfacesAlert() {
  TestHarness::ScopedTempDir tmp("tme_backup_readonly_fail");
  const fs::path cfg_dir = tmp.path / "config";
  const fs::path crash_dir = MapBackupService::crashRecoveryDir(cfg_dir);
  fs::create_directories(crash_dir);

  const uint64_t dead_pid = findGuaranteedDeadPid();

  // Make the restore target a DIRECTORY (cross-platform guaranteed failure of
  // MoveFileExW / rename over directory, even under Administrator on Windows!).
  const fs::path blocked_target = tmp.path / "blocked_map.otbm";
  fs::create_directories(blocked_target);
  const fs::path backup_file = Utils::appendUtf8Suffix(blocked_target, "~");
  writeTextFile(backup_file, "PRECIOUS_BACKUP");
  const fs::path marker_path = crash_dir / "saving.blocked.1.json";
  const std::vector<fs::path> backups{backup_file};
  writeTextFile(marker_path, MapBackupService::serializeCrashMarkerJson(
                                 dead_pid, "2026-12-29T18:05:00Z",
                                 blocked_target, backups));

  TempPlatformPaths platform_paths{tmp.path, cfg_dir};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ConfigService config;
  config.setConfigPath(cfg_dir / "config.toml");
  Services::ClientVersionRegistry registry(storage_paths);
  Services::RecentLocationsService recent;
  Services::ViewSettings view_settings;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  AppStateManager state_mgr;
  FeedbackService feedback;
  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler map_ops(config, registry, recent,
                                        tab_manager, brush_registry,
                                        tileset_service, op_coord);
  UI::StartupDialog dialog;
  dialog.initialize(&registry, &config);
  AppLogic::StartupController startup(dialog, map_ops, config, registry, recent,
                                      state_mgr);
  startup.setFeedbackSink(&feedback);

  startup.checkCrashRecovery(cfg_dir);
  const auto choice = feedback.frontModal();
  require(choice != nullptr && feedback.resolveFrontChoice(0u, choice->id),
          "Recover click failed");

  const auto err_modal = feedback.frontModal();
  require(err_modal != nullptr && err_modal->kind == ModalKind::Alert &&
              err_modal->severity == Severity::Error &&
              err_modal->title == "Map Recovery Failed",
          "Failed recovery must surface 'Map Recovery Failed' Error AlertRequest");
  require(fs::exists(marker_path) && fs::exists(backup_file),
          "Failed recovery must preserve marker and backup file on disk");
  require(feedback.resolveFrontAlert(err_modal->id), "Dismiss error failed");

  // Explicit [Ignore] (option 1) deletes the marker cleanly.
  startup.checkCrashRecovery(cfg_dir);
  const auto choice2 = feedback.frontModal();
  require(choice2 != nullptr && feedback.resolveFrontChoice(1u, choice2->id),
          "Ignore click failed");
  require(!fs::exists(marker_path), "Explicit [Ignore] must delete crash marker");

  std::cout << "[PASS] Recovery failure surfaces alert & preserves marker; [Ignore] deletes marker\n";
}

void testAlwaysMakeBackupInPlaceVsSaveAsAndSnapshot() {
  TestHarness::ScopedTempDir tmp("tme_backup_archive_snap");
  const fs::path map_dir =
      tmp.path / Utils::toUtf8Path("pasta;backup_ação_çéóê");
  fs::create_directories(map_dir);
  const fs::path map_path =
      map_dir / Utils::toUtf8Path("mapa;coração~v1.otbm");

  auto map = makePopulatedMap(map_path);
  map->setHouseFile("mapa;coração~v1-house.xml");
  Domain::MapInstance instance(std::move(map));
  instance.setFilePath(map_path);

  MapSavingService saver;

  // Initial save (creates target + sidecar)
  const auto init_res = saver.save(
      map_path, *instance.getMap(),
      MapSaveOptions{
          .emit_empty_sidecars = true,
          .always_make_backup = true,
          .is_save_as = false,
      });
  require(init_res.success && init_res.archived_backups.empty(),
          "Initial save to new path must succeed with no prior backups to archive");

  // Second IN-PLACE save with always_make_backup = true -> archives OTBM + sidecar!
  const auto inplace_res = saver.save(
      map_path, *instance.getMap(),
      MapSaveOptions{
          .emit_empty_sidecars = true,
          .always_make_backup = true,
          .is_save_as = false,
      });
  require(inplace_res.success, "In-place save failed: " + inplace_res.error);
  require(!inplace_res.archived_backups.empty(),
          "always_make_backup=true on in-place save must archive timestamped backups");
  for (const auto &arch : inplace_res.archived_backups) {
    require(fs::exists(arch), "Archived backup must exist: " + Utils::fromUtf8Path(arch));
    const std::string arch_name = Utils::fromUtf8Path(arch.filename());
    require(!arch_name.ends_with("~"),
            "Archived backup must not retain trailing '~': " + arch_name);
  }
  require(!fs::exists(Utils::appendUtf8Suffix(map_path, "~")),
          "Temp '~' file must be renamed away after archiving");

  // Save As over existing target with always_make_backup = true -> MUST NOT archive!
  const fs::path save_as_path = map_dir / "copy_target.otbm";
  writeTextFile(save_as_path, "OLD_COPY");
  const auto save_as_res = saver.save(
      save_as_path, *instance.getMap(),
      MapSaveOptions{
          .derive_fresh_sidecar_names = true,
          .always_make_backup = true,
          .is_save_as = true,
      });
  require(save_as_res.success && save_as_res.archived_backups.empty(),
          "Save As must NOT archive timestamped backups even when always_make_backup is true");
  require(!fs::exists(Utils::appendUtf8Suffix(save_as_path, "~")),
          "Save As must remove temporary '~' backup");

  // createSnapshot("import_map") must preserve dirty flag & sidecar metadata!
  instance.getMap()->setFilename(Utils::fromUtf8Path(map_path));
  instance.getMap()->setHouseFile("original-house.xml");
  instance.setModified(true);
  const std::string house_before = instance.getMap()->getHouseFile();
  const std::string file_before = instance.getMap()->getFilename();

  const auto snap = MapBackupService::createSnapshot(
      *instance.getMap(),
      MapBackupSnapshotOptions{
          .tag = "import_map",
          .fallback_dir = tmp.path / "fallback",
      });
  require(snap.success && fs::exists(snap.snapshot_path),
          "createSnapshot failed: " + snap.error);
  const std::string snap_name = Utils::fromUtf8Path(snap.snapshot_path.filename());
  require(snap_name.find("_import_map_") != std::string::npos &&
              snap_name.ends_with(".otbm"),
          "Snapshot filename must contain '_import_map_' and end with '.otbm'");
  require(instance.isModified() &&
              instance.getMap()->getHouseFile() == house_before &&
              instance.getMap()->getFilename() == file_before,
          "createSnapshot must preserve dirty flag, filename, and sidecar names");

  // Failed createSnapshot (empty dir on unnamed map) returns explicit error
  Domain::ChunkedMap unnamed;
  unnamed.createNew(32, 32, 1098,
                    Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57);
  const auto bad_snap = MapBackupService::createSnapshot(
      unnamed, MapBackupSnapshotOptions{.tag = "import_map", .fallback_dir = {}});
  require(!bad_snap.success && !bad_snap.error.empty(),
          "createSnapshot with empty fallback_dir on unnamed map must fail cleanly");

  std::cout << "[PASS] always_make_backup in-place vs Save As & createSnapshot\n";
}

void testScanCrashMarkersIgnoresMalformedJsonTypesWithoutThrowing() {
  TestHarness::ScopedTempDir tmp("tme_backup_malformed_json");
  const fs::path cfg_dir = tmp.path / "config";
  const fs::path crash_dir = MapBackupService::crashRecoveryDir(cfg_dir);
  fs::create_directories(crash_dir);

  const fs::path valid_target = tmp.path / "valid_after_bad.otbm";
  const fs::path valid_backup = Utils::appendUtf8Suffix(valid_target, "~");
  writeTextFile(valid_target, "PARTIAL");
  writeTextFile(valid_backup, "GOOD");

  const std::string bp_json =
      nlohmann::json(Utils::fromUtf8Path(valid_backup)).dump();

  writeTextFile(crash_dir / "saving.bad1.json",
                R"({"pid": null, "backup_paths": [)" + bp_json + "]}");
  writeTextFile(crash_dir / "saving.bad2.json",
                R"({"pid": -5, "backup_paths": [)" + bp_json + "]}");
  writeTextFile(crash_dir / "saving.bad3.json",
                R"({"pid": "123", "backup_paths": [)" + bp_json + "]}");
  writeTextFile(crash_dir / "saving.bad4.json",
                R"({"pid": 0, "target_otbm": 123, "backup_paths": [)" +
                    bp_json + "]}");
  writeTextFile(crash_dir / "saving.bad5.json",
                R"({"pid": 0, "started_at": 42, "backup_paths": [)" + bp_json +
                    "]}");
  writeTextFile(crash_dir / "saving.bad6.json",
                R"({"pid": 0, "instance_id": "nope", "backup_paths": [)" +
                    bp_json + "]}");
  writeTextFile(crash_dir / "saving.bad7.json",
                R"({"pid": 0, "process_start_time": -1, "backup_paths": [)" +
                    bp_json + "]}");
  writeTextFile(crash_dir / "saving.bad8.json", "{not valid json");

  // One valid dead-PID marker alongside the corrupted ones.
  const uint64_t dead_pid = findGuaranteedDeadPid();
  const fs::path good_marker = crash_dir / "saving.good.9.json";
  const std::vector<fs::path> backups{valid_backup};
  writeTextFile(good_marker, MapBackupService::serializeCrashMarkerJson(
                                 dead_pid, "2026-12-29T18:10:00Z", valid_target,
                                 backups));

  const auto records = MapBackupService::scanCrashMarkers(cfg_dir);
  require(records.size() == 1u && records[0].marker_path == good_marker &&
              records[0].pid == dead_pid,
          "scanCrashMarkers must skip all malformed JSON type markers without throwing and still recover valid markers");

  std::cout << "[PASS] scanCrashMarkers handles malformed JSON field types cleanly\n";
}

void testSelfPidReuseAndStartTimeMismatchDetectedAsDead() {
  TestHarness::ScopedTempDir tmp("tme_backup_pid_reuse");
  const fs::path cfg_dir = tmp.path / "config";
  const fs::path crash_dir = MapBackupService::crashRecoveryDir(cfg_dir);
  fs::create_directories(crash_dir);

  const uint64_t self_pid = IO::currentProcessId();
  const uint64_t self_inst = MapBackupService::currentProcessInstanceId();
  const uint64_t self_start = MapBackupService::currentProcessStartTime();
  const uint64_t old_inst = self_inst ^ 0xA5A5A5A55A5A5A5Aull;
  require(old_inst != self_inst, "Distinct instance_id generation failed");

  // 1) Self-PID reuse with DIFFERENT instance_id: must be detected as DEAD and
  // newly allocated crash marker paths must NEVER overwrite the old marker!
  const fs::path target1 = tmp.path / "reused_self_inst.otbm";
  const fs::path backup1 = Utils::appendUtf8Suffix(target1, "~");
  writeTextFile(target1, "CORRUPTED");
  writeTextFile(backup1, "RECOVERABLE_INST");
  const fs::path old_marker = crash_dir / Utils::toUtf8Path(std::format(
                                              "saving.{}.{:016x}.0.json",
                                              self_pid, old_inst));
  const std::vector<fs::path> backups1{backup1};
  writeTextFile(old_marker, MapBackupService::serializeCrashMarkerJson(
                                self_pid, "2026-12-29T18:00:00Z", target1,
                                backups1, old_inst, self_start));

  // Verify new marker allocation cannot collide with prior instance's marker.
  const fs::path fresh_alloc = MapBackupService::allocateCrashMarkerPath(cfg_dir);
  require(fresh_alloc != old_marker,
          "allocateCrashMarkerPath must include instance_id so relaunched same-PID process never overwrites old marker");

  // 2) Same PID + same instance_id, but MISMATCHED process_start_time -> DEAD!
  const fs::path target2 = tmp.path / "reused_start_time.otbm";
  const fs::path backup2 = Utils::appendUtf8Suffix(target2, "~");
  writeTextFile(target2, "CORRUPTED_2");
  writeTextFile(backup2, "RECOVERABLE_START");
  const fs::path mismatched_start_marker =
      crash_dir / "saving.mismatched_start.1.json";
  const uint64_t bogus_start = (self_start > 1u) ? (self_start - 1u) : 123456ull;
  const std::vector<fs::path> backups2{backup2};
  writeTextFile(mismatched_start_marker,
                MapBackupService::serializeCrashMarkerJson(
                    self_pid, "2026-12-29T18:00:00Z", target2, backups2,
                    self_inst, bogus_start));

  const auto records = MapBackupService::scanCrashMarkers(cfg_dir);
  bool found_old_inst = false;
  bool found_mismatched_start = false;
  for (const auto &r : records) {
    if (r.marker_path == old_marker) found_old_inst = true;
    if (r.marker_path == mismatched_start_marker) found_mismatched_start = true;
  }
  require(found_old_inst,
          "Self-PID marker with different instance_id must be treated as dead and recovered");
  if (self_start != 0u) {
    require(found_mismatched_start,
            "Marker with mismatched process_start_time must be treated as dead and recovered");
  }

  // 3) Relative filename createSnapshot preserves original stem in fallback_dir.
  Domain::ChunkedMap rel_map;
  rel_map.createNew(32, 32, 1098,
                    Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57);
  rel_map.setFilename("relative_world.otbm");
  const auto rel_snap = MapBackupService::createSnapshot(
      rel_map, MapBackupSnapshotOptions{.tag = "import_map",
                                        .fallback_dir = tmp.path / "rel_fb"});
  require(rel_snap.success &&
              Utils::fromUtf8Path(rel_snap.snapshot_path.filename())
                  .starts_with("relative_world_import_map_"),
          "createSnapshot must preserve stem for relative filenames without parent_path");

  // 4) Recovery failure alert uses ModalPriority::Front ahead of remaining crash prompts.
  const fs::path multi_cfg = tmp.path / "multi_cfg";
  const fs::path multi_crash = MapBackupService::crashRecoveryDir(multi_cfg);
  fs::create_directories(multi_crash);
  const uint64_t dead_pid = findGuaranteedDeadPid();

  const fs::path blocked_t = tmp.path / "m_blocked.otbm";
  fs::create_directories(blocked_t);
  const fs::path blocked_b = Utils::appendUtf8Suffix(blocked_t, "~");
  writeTextFile(blocked_b, "B1");
  const std::vector<fs::path> bb1{blocked_b};
  writeTextFile(multi_crash / "saving.01.json",
                MapBackupService::serializeCrashMarkerJson(
                    dead_pid, "2026-12-29T18:00:00Z", blocked_t, bb1));

  const fs::path ok_t = tmp.path / "m_ok.otbm";
  const fs::path ok_b = Utils::appendUtf8Suffix(ok_t, "~");
  writeTextFile(ok_t, "OLD");
  writeTextFile(ok_b, "B2");
  const std::vector<fs::path> bb2{ok_b};
  writeTextFile(multi_crash / "saving.02.json",
                MapBackupService::serializeCrashMarkerJson(
                    dead_pid, "2026-12-29T18:01:00Z", ok_t, bb2));

  TempPlatformPaths platform_paths{tmp.path, multi_cfg};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ConfigService config;
  config.setConfigPath(multi_cfg / "config.toml");
  Services::ClientVersionRegistry registry(storage_paths);
  Services::RecentLocationsService recent;
  Services::ViewSettings view_settings;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  AppStateManager state_mgr;
  FeedbackService feedback;
  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler map_ops(config, registry, recent,
                                        tab_manager, brush_registry,
                                        tileset_service, op_coord);
  UI::StartupDialog dialog;
  dialog.initialize(&registry, &config);
  AppLogic::StartupController startup(dialog, map_ops, config, registry, recent,
                                      state_mgr);
  startup.setFeedbackSink(&feedback);

  startup.checkCrashRecovery(multi_cfg);
  const auto first_choice = feedback.frontModal();
  require(first_choice != nullptr &&
              feedback.resolveFrontChoice(0u, first_choice->id),
          "First crash marker Recover click failed");
  const auto front_after_fail = feedback.frontModal();
  require(front_after_fail != nullptr &&
              front_after_fail->kind == ModalKind::Alert &&
              front_after_fail->title == "Map Recovery Failed",
          "Map Recovery Failed alert must preempt remaining crash prompts via ModalPriority::Front");

  std::cout << "[PASS] Self-PID reuse, process_start_time mismatch, relative snapshot stem & Front error alert\n";
}

} // namespace

int main() {
  try {
    testMarkerSequenceAndCleanSaveCleanup();
    testConcurrentLivePidIgnoredWhileDeadPidRecoveredAndRestartPreserves();
    testRecoveryFailurePreservesMarkerAndSurfacesAlert();
    testAlwaysMakeBackupInPlaceVsSaveAsAndSnapshot();
    testScanCrashMarkersIgnoresMalformedJsonTypesWithoutThrowing();
    testSelfPidReuseAndStartTimeMismatchDetectedAsDead();
    std::cout << "ALL MapBackupAndRecoveryTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MapBackupAndRecoveryTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
