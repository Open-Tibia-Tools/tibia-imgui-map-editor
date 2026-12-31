#include "Domain/ChunkedMap.h"
#include "Domain/MapInstance.h"
#include "Domain/OtbmVersion.h"
#include "Services/Map/MapBackupService.h"
#include "Services/Map/MapSavingService.h"
#include "Tests/TestTempDir.h"
#include "Utils/PathUtf8.h"

#include <array>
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
using namespace MapEditor::Services;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void writeTextFile(const fs::path &path, const std::string &content) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  require(out.is_open(), "Failed to open file: " + Utils::fromUtf8Path(path));
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  require(out.good(), "Failed writing file: " + Utils::fromUtf8Path(path));
}

std::string readTextFile(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  require(in.is_open(), "Failed to read file: " + Utils::fromUtf8Path(path));
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

std::unique_ptr<Domain::ChunkedMap> makePopulatedMap(const fs::path &path) {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(64, 64, 1098,
                 Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57,
                 "Backup test map");
  map->setFilename(Utils::fromUtf8Path(path));
  auto *tile = map->getOrCreateTile(Domain::Position(10, 10, 7));
  tile->setGround(std::make_unique<Domain::Item>(100));
  return map;
}

void testAlwaysMakeBackupInPlaceVsSaveAsAndCollisionDeduplication() {
  TestHarness::ScopedTempDir tmp("tme_backup_archive");
  const fs::path map_dir =
      tmp.path / Utils::toUtf8Path("pasta;backup_a\xC3\xA7\xC3\xA3o_\xC3\xA7\xC3\xA9\xC3\xB3\xC3\xAA");
  fs::create_directories(map_dir);
  const fs::path map_path =
      map_dir / Utils::toUtf8Path("mapa;cora\xC3\xA7\xC3\xA3o~v1.otbm");

  auto map = makePopulatedMap(map_path);
  map->setHouseFile("mapa;cora\xC3\xA7\xC3\xA3o~v1-house.xml");
  Domain::MapInstance instance(std::move(map));
  instance.setFilePath(map_path);

  MapSavingService saver;

  // 1. Initial save (creates target + sidecar; no prior files to archive)
  const auto init_res = saver.save(
      map_path, *instance.getMap(),
      MapSaveOptions{
          .emit_empty_sidecars = true,
          .always_make_backup = true,
          .is_save_as = false,
      });
  require(init_res.success && init_res.archived_backups.empty(),
          "Initial save to new path must succeed with no prior backups to archive");

  // 2. Second IN-PLACE save with always_make_backup = true -> archives OTBM + sidecar
  const auto inplace_res = saver.save(
      map_path, *instance.getMap(),
      MapSaveOptions{
          .emit_empty_sidecars = true,
          .always_make_backup = true,
          .is_save_as = false,
      });
  require(inplace_res.success, "In-place save failed: " + inplace_res.error);
  require(inplace_res.archived_backups.size() >= 2u,
          "always_make_backup=true on in-place save must archive timestamped OTBM + sidecar backups");
  for (const auto &arch : inplace_res.archived_backups) {
    require(fs::exists(arch), "Archived backup must exist: " + Utils::fromUtf8Path(arch));
    const std::string arch_name = Utils::fromUtf8Path(arch.filename());
    require(!arch_name.ends_with("~"),
            "Archived backup must not retain trailing '~': " + arch_name);
  }
  require(!fs::exists(Utils::appendUtf8Suffix(map_path, "~")),
          "Temp '~' file must be renamed away after archiving");

  // 3. Same-second collision deduplication preserves both generations without overwriting
  const fs::path bak1 = map_dir / "same_sec.otbm~";
  const fs::path bak2 = map_dir / "same_sec.otbm~";
  writeTextFile(bak1, "GEN_1");
  const auto arch1 = MapBackupService::archiveTempBackups(
      std::array<fs::path, 1>{bak1}, "2026-12-31-12-00-00");
  require(arch1.success && arch1.archived_paths.size() == 1u &&
              readTextFile(arch1.archived_paths[0]) == "GEN_1",
          "First same-second archive failed");

  writeTextFile(bak2, "GEN_2");
  const auto arch2 = MapBackupService::archiveTempBackups(
      std::array<fs::path, 1>{bak2}, "2026-12-31-12-00-00");
  require(arch2.success && arch2.archived_paths.size() == 1u &&
              arch2.archived_paths[0] != arch1.archived_paths[0] &&
              readTextFile(arch1.archived_paths[0]) == "GEN_1" &&
              readTextFile(arch2.archived_paths[0]) == "GEN_2",
          "Second same-second archive must deduplicate filename without overwriting first");

  // 4. Save As over existing target with always_make_backup = true -> MUST NOT archive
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

  std::cout << "[PASS] always_make_backup in-place archival, collision dedup & Save As exclusion\n";
}

} // namespace

int main() {
  try {
    testAlwaysMakeBackupInPlaceVsSaveAsAndCollisionDeduplication();
    std::cout << "ALL MapBackupAndRecoveryTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MapBackupAndRecoveryTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
