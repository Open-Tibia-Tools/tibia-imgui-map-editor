#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/MapInstance.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "IO/ZonesXmlWriter.h"
#include "Services/Map/MapBackupService.h"
#include "Services/Map/MapSavingService.h"
#include "Tests/TestTempDir.h"
#include "Utils/PathUtf8.h"
#include "Tests/TestEntry.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::string readBytes(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  require(in.good(), "Failed to open file for read: " + Utils::fromUtf8Path(p));
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

void writeBytes(const fs::path &p, const std::string &data) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  require(out.good(),
          "Failed to open file for write: " + Utils::fromUtf8Path(p));
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.close();
}

void assertNoTempFilesInDir(const fs::path &dir, const std::string &context) {
  std::error_code ec;
  for (const auto &entry : fs::directory_iterator(dir, ec)) {
    const std::string name = Utils::fromUtf8Path(entry.path().filename());
    require(name.find(".tmp.") == std::string::npos,
            context + ": leftover staged temp file found: " + name);
  }
}

std::unique_ptr<Domain::ChunkedMap> makePopulatedMap() {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(256, 256, 1098,
                 Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57);
  map->setName("cancel_test");

  // Populate multiple chunks across a wide coordinate span so OtbmWriter
  // performs many tile/chunk iterations where cooperative cancel is checked.
  for (int x = 100; x < 240; x += 2) {
    for (int y = 100; y < 220; y += 2) {
      auto *tile = map->getOrCreateTile(
          Domain::Position(static_cast<uint16_t>(x), static_cast<uint16_t>(y),
                           7));
      tile->setGround(std::make_unique<Domain::Item>(100));
    }
  }

  // Add houses, spawns, and waypoints so sidecar XML writers run too.
  for (uint32_t hid = 1; hid <= 12; ++hid) {
    const Domain::Position entry_pos(static_cast<uint16_t>(100 + hid * 2), 100,
                                     7);
    auto house = std::make_unique<Domain::House>(hid);
    house->name = "House " + std::to_string(hid);
    house->entry_position = entry_pos;
    house->town_id = 1;
    house->rent = 1000;
    house->addTile(entry_pos);
    map->addHouse(std::move(house));
    if (auto *tile = map->getTile(entry_pos)) {
      tile->setHouseId(hid);
    }
  }

  for (int s = 0; s < 12; ++s) {
    const Domain::Position pos(static_cast<uint16_t>(110 + s * 4), 120, 7);
    auto *tile = map->getOrCreateTile(pos);
    tile->setSpawn(std::make_unique<Domain::Spawn>(pos, 2));
    tile->setCreature(std::make_unique<Domain::Creature>("Rat", 60));
  }

  for (int w = 0; w < 12; ++w) {
    map->addWaypoint(
        "WP_" + std::to_string(w),
        Domain::Position(static_cast<uint16_t>(100 + w * 4), 140, 7));
  }

  return map;
}

void testCancelDuringOtbmWritePreservesDisk() {
  TestHarness::ScopedTempDir tmp("tme_cancel_otbm");
  const fs::path map_path = tmp.path / "world.otbm";

  auto map = makePopulatedMap();
  Services::MapSavingService saver;

  // Baseline clean save
  const auto initial_res = saver.save(map_path, *map, Services::MapSaveOptions{});
  require(initial_res.success,
          "Initial baseline save failed: " + initial_res.error);
  const fs::path house_path = tmp.path / "world-house.xml";
  const fs::path spawn_path = tmp.path / "world-spawn.xml";
  require(fs::exists(map_path) && fs::exists(house_path) &&
              fs::exists(spawn_path),
          "Baseline save must produce .otbm and sidecar XML files");

  const std::string orig_otbm = readBytes(map_path);
  const std::string orig_house = readBytes(house_path);
  const std::string orig_spawn = readBytes(spawn_path);
  const std::string orig_house_name = map->getHouseFile();
  const std::string orig_spawn_name = map->getSpawnFile();

  // Mutate map and attempt save that cancels mid-OTBM write
  auto *extra_tile = map->getOrCreateTile(Domain::Position(180, 180, 7));
  extra_tile->setGround(std::make_unique<Domain::Item>(101));

  std::atomic<int> checks{0};
  Services::MapSaveOptions opts;
  opts.derive_fresh_sidecar_names = true;
  opts.is_cancelled = [&checks]() {
    return checks.fetch_add(1, std::memory_order_relaxed) >= 4;
  };

  const auto cancel_res = saver.save(map_path, *map, opts);
  require(!cancel_res.success && cancel_res.cancelled,
          "Mid-OTBM cancel must report success=false, cancelled=true");
  assertNoTempFilesInDir(tmp.path, "mid-OTBM cancel");
  require(readBytes(map_path) == orig_otbm,
          "Prior .otbm file must remain byte-for-byte intact after cancel");
  require(readBytes(house_path) == orig_house,
          "Prior house XML must remain byte-for-byte intact after cancel");
  require(readBytes(spawn_path) == orig_spawn,
          "Prior spawn XML must remain byte-for-byte intact after cancel");
  require(map->getHouseFile() == orig_house_name &&
              map->getSpawnFile() == orig_spawn_name,
          "ChunkedMap sidecar metadata must stay untouched on cancelled save");

  std::cout << "[PASS] Mid-OTBM write cancel rollback\n";
}

void testCancelDuringSidecarWriteRollsBackAtomicTransaction() {
  TestHarness::ScopedTempDir tmp("tme_cancel_sidecar");
  const fs::path map_path = tmp.path / "world.otbm";

  auto map = makePopulatedMap();
  Services::MapSavingService saver;

  const auto initial_res = saver.save(map_path, *map, Services::MapSaveOptions{});
  require(initial_res.success, "Baseline save failed: " + initial_res.error);
  const fs::path house_path = tmp.path / "world-house.xml";
  const fs::path spawn_path = tmp.path / "world-spawn.xml";

  const std::string orig_otbm = readBytes(map_path);
  const std::string orig_house = readBytes(house_path);
  const std::string orig_spawn = readBytes(spawn_path);

  // Add another tile so new OTBM bytes differ from orig_otbm
  auto *extra_tile = map->getOrCreateTile(Domain::Position(201, 201, 7));
  extra_tile->setGround(std::make_unique<Domain::Item>(102));

  // Trigger cancel only AFTER OTBM writing finishes (progress >= 65%, inside
  // house/spawn sidecar stage!)
  std::atomic<bool> trigger_cancel{false};
  Services::MapSaveOptions opts;
  opts.progress = [&trigger_cancel](int pct, const std::string &) {
    if (pct >= 65) {
      trigger_cancel.store(true, std::memory_order_release);
    }
  };
  opts.is_cancelled = [&trigger_cancel]() {
    return trigger_cancel.load(std::memory_order_acquire);
  };

  const auto cancel_res = saver.save(map_path, *map, opts);
  require(!cancel_res.success && cancel_res.cancelled,
          "Mid-sidecar cancel must report success=false, cancelled=true");
  assertNoTempFilesInDir(tmp.path, "mid-sidecar cancel");
  require(readBytes(map_path) == orig_otbm,
          "Staged .otbm must NOT overwrite prior .otbm when sidecar cancels");
  require(readBytes(house_path) == orig_house,
          "Prior house XML must remain intact when sidecar cancels");
  require(readBytes(spawn_path) == orig_spawn,
          "Prior spawn XML must remain intact when sidecar cancels");

  std::cout << "[PASS] Mid-sidecar write cancel rolls back full transaction\n";
}

void testOtbmIdConverterCancelPreservesOutput() {
  TestHarness::ScopedTempDir tmp("tme_cancel_convert");
  const fs::path input_path = tmp.path / "source.otbm";
  const fs::path output_path = tmp.path / "converted.otbm";

  auto map = makePopulatedMap();
  Services::MapSavingService saver;
  const auto save_res = saver.save(input_path, *map, Services::MapSaveOptions{});
  require(save_res.success, "Failed creating source.otbm for converter test");

  // Pre-seed sentinel output file that must stay untouched on cancel
  const std::string sentinel = "EXISTING_CONVERTED_SENTINEL_BYTES";
  writeBytes(output_path, sentinel);

  Domain::ItemDefinitionStore store;
  Domain::ItemType t100;
  t100.server_id = 100;
  t100.client_id = 200;
  store.setItems(std::vector<Domain::ItemType>{t100});

  std::atomic<int> checks{0};
  IO::OtbmConvertOptions conv_opts;
  conv_opts.is_cancelled = [&checks]() {
    return checks.fetch_add(1, std::memory_order_relaxed) >= 3;
  };

  const auto res = IO::OtbmIdConverter::convert(
      input_path, output_path, IO::ConversionDirection::ServerToClient, &store,
      conv_opts);
  require(!res.success && res.cancelled,
          "Cancelled OtbmIdConverter must report success=false, cancelled=true");
  require(readBytes(output_path) == sentinel,
          "Cancelled OtbmIdConverter must preserve prior output file");
  assertNoTempFilesInDir(tmp.path, "OtbmIdConverter cancel");

  std::cout << "[PASS] OtbmIdConverter mid-stream cancel preserves output\n";
}

void testCancelDuringZonesXmlWriteRollsBackAtomicTransaction() {
  TestHarness::ScopedTempDir tmp("tme_cancel_zones");
  const fs::path map_path = tmp.path / "canary_world.otbm";

  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(256, 256, 1525,
                 Domain::toRawOtbmVersion(Domain::OtbmVersion::V5), 0, 0,
                 "Canary zones cancel test");
  map->setZoneFile("canary_world-zones.xml");
  auto *tile = map->getOrCreateTile(Domain::Position(100, 100, 7));
  tile->setGround(std::make_unique<Domain::Item>(100));
  for (uint16_t zid = 1; zid <= 150; ++zid) {
    map->addZone(zid, "Zone_" + std::to_string(zid));
  }

  // 1. Direct ZonesXmlWriter::write mid-loop cancel (64-zone check stride).
  const fs::path direct_zones = tmp.path / "direct-zones.xml";
  std::atomic<int> direct_checks{0};
  std::string direct_err;
  const bool direct_ok = IO::ZonesXmlWriter::write(
      direct_zones, *map, &direct_err, [&direct_checks]() {
        // Call 0: pre-loop, Call 1: iter 0, Call 2: iter 64 -> cancel!
        return direct_checks.fetch_add(1, std::memory_order_relaxed) >= 2;
      });
  require(!direct_ok && direct_err == "Cancelled",
          "ZonesXmlWriter mid-loop cancel must fail cleanly with Cancelled");
  require(!fs::exists(direct_zones),
          "Cancelled ZonesXmlWriter must not write output file");

  // 2. Full MapSavingService::save rollback when cancelling inside zones sidecar.
  Services::MapSavingService saver;
  const auto init_res = saver.save(map_path, *map, Services::MapSaveOptions{});
  require(init_res.success, "Canary baseline save failed: " + init_res.error);
  const fs::path zones_path = tmp.path / "canary_world-zones.xml";
  require(fs::exists(map_path) && fs::exists(zones_path),
          "Canary baseline save must produce .otbm and -zones.xml");

  const std::string orig_otbm = readBytes(map_path);
  const std::string orig_zones = readBytes(zones_path);

  map->addZone(151, "Zone_151_Pending");
  std::atomic<bool> in_zones_stage{false};
  std::atomic<int> zone_stage_checks{0};
  Services::MapSaveOptions opts;
  opts.progress = [&in_zones_stage](int pct, const std::string &status) {
    if (pct >= 95 || status.find("zones") != std::string::npos) {
      in_zones_stage.store(true, std::memory_order_release);
    }
  };
  opts.is_cancelled = [&in_zones_stage, &zone_stage_checks]() {
    if (!in_zones_stage.load(std::memory_order_acquire)) {
      return false;
    }
    // Let stageAndWriteFile enter ZonesXmlWriter::write and cancel mid-loop.
    return zone_stage_checks.fetch_add(1, std::memory_order_relaxed) >= 3;
  };

  const auto cancel_res = saver.save(map_path, *map, opts);
  require(!cancel_res.success && cancel_res.cancelled,
          "Mid-zones cancel must report success=false, cancelled=true");
  assertNoTempFilesInDir(tmp.path, "mid-zones cancel");
  require(readBytes(map_path) == orig_otbm,
          "Prior .otbm must remain intact when zones sidecar cancels");
  require(readBytes(zones_path) == orig_zones,
          "Prior -zones.xml must remain intact when zones sidecar cancels");

  std::cout << "[PASS] Mid-zones XML write cancel rolls back full transaction\n";
}

void testAlwaysMakeBackupInPlaceVsSaveAsAndCollisionDeduplication() {
  TestHarness::ScopedTempDir tmp("tme_backup_archive");
  const fs::path map_dir =
      tmp.path / Utils::toUtf8Path(
                     "pasta;backup_a\xC3\xA7\xC3\xA3o_\xC3\xA7\xC3\xA9\xC3\xB3\xC3\xAA");
  fs::create_directories(map_dir);
  const fs::path map_path =
      map_dir / Utils::toUtf8Path("mapa;cora\xC3\xA7\xC3\xA3o~v1.otbm");

  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(64, 64, 1098,
                 Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57,
                 "Backup test map");
  map->setFilename(Utils::fromUtf8Path(map_path));
  map->getOrCreateTile(Domain::Position(10, 10, 7))
      ->setGround(std::make_unique<Domain::Item>(100));
  map->setHouseFile("mapa;cora\xC3\xA7\xC3\xA3o~v1-house.xml");
  Domain::MapInstance instance(std::move(map));
  instance.setFilePath(map_path);

  Services::MapSavingService saver;

  const auto init_res = saver.save(
      map_path, *instance.getMap(),
      Services::MapSaveOptions{
          .emit_empty_sidecars = true,
          .always_make_backup = true,
          .is_save_as = false,
      });
  require(init_res.success && init_res.archived_backups.empty(),
          "Initial save to new path must succeed with no prior backups to archive");

  const auto inplace_res = saver.save(
      map_path, *instance.getMap(),
      Services::MapSaveOptions{
          .emit_empty_sidecars = true,
          .always_make_backup = true,
          .is_save_as = false,
      });
  require(inplace_res.success, "In-place save failed: " + inplace_res.error);
  require(inplace_res.archived_backups.size() >= 2u,
          "always_make_backup=true on in-place save must archive timestamped OTBM + sidecar backups");
  for (const auto &arch : inplace_res.archived_backups) {
    require(fs::exists(arch),
            "Archived backup must exist: " + Utils::fromUtf8Path(arch));
    const std::string arch_name = Utils::fromUtf8Path(arch.filename());
    require(!arch_name.ends_with("~"),
            "Archived backup must not retain trailing '~': " + arch_name);
  }
  require(!fs::exists(Utils::appendUtf8Suffix(map_path, "~")),
          "Temp '~' file must be renamed away after archiving");

  const fs::path bak1 = map_dir / "same_sec.otbm~";
  writeBytes(bak1, "GEN_1");
  const auto arch1 = Services::MapBackupService::archiveTempBackups(
      std::array<fs::path, 1>{bak1}, "2026-12-31-12-00-00");
  require(arch1.success && arch1.archived_paths.size() == 1u &&
              readBytes(arch1.archived_paths[0]) == "GEN_1",
          "First same-second archive failed");

  writeBytes(bak1, "GEN_2");
  const auto arch2 = Services::MapBackupService::archiveTempBackups(
      std::array<fs::path, 1>{bak1}, "2026-12-31-12-00-00");
  require(arch2.success && arch2.archived_paths.size() == 1u &&
              arch2.archived_paths[0] != arch1.archived_paths[0] &&
              readBytes(arch1.archived_paths[0]) == "GEN_1" &&
              readBytes(arch2.archived_paths[0]) == "GEN_2",
          "Second same-second archive must deduplicate filename without overwriting first");

  const fs::path save_as_path = map_dir / "copy_target.otbm";
  writeBytes(save_as_path, "OLD_COPY");
  const auto save_as_res = saver.save(
      save_as_path, *instance.getMap(),
      Services::MapSaveOptions{
          .derive_fresh_sidecar_names = true,
          .always_make_backup = true,
          .is_save_as = true,
      });
  require(save_as_res.success && save_as_res.archived_backups.empty(),
          "Save As must NOT archive timestamped backups even when always_make_backup is true");
  require(!fs::exists(Utils::appendUtf8Suffix(save_as_path, "~")),
          "Save As must remove temporary '~' backup");

  std::cout << "[PASS] always_make_backup in-place archival, collision dedup & Save As exclusion\n";
}

} // namespace

TME_TEST_MAIN(OtbmWriterCancelTests) {
  try {
    testCancelDuringOtbmWritePreservesDisk();
    testCancelDuringSidecarWriteRollsBackAtomicTransaction();
    testOtbmIdConverterCancelPreservesOutput();
    testCancelDuringZonesXmlWriteRollsBackAtomicTransaction();
    testAlwaysMakeBackupInPlaceVsSaveAsAndCollisionDeduplication();
    std::cout << "ALL OtbmWriterCancelTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "OtbmWriterCancelTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
