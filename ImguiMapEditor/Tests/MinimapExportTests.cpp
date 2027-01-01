#include "Core/Feedback/ProgressTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Services/Map/MinimapExportService.h"
#include "Tests/TestTempDir.h"
#include "Utils/PathUtf8.h"
#include "Tests/TestEntry.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class CancellingTestReporter final : public IProgressReporter {
public:
  explicit CancellingTestReporter(int cancel_after_reports)
      : cancel_after_reports_(cancel_after_reports) {}

  void report(float fraction, std::string_view, std::string_view) override {
    fractions_.push_back(fraction);
    const int n = report_count_.fetch_add(1, std::memory_order_relaxed) + 1;
    if (cancel_after_reports_ >= 0 && n >= cancel_after_reports_) {
      cancelled_.store(true, std::memory_order_release);
    }
  }

  void setIndeterminate(std::string_view) override {}

  [[nodiscard]] bool isCancelled() const noexcept override {
    return cancelled_.load(std::memory_order_acquire);
  }

  [[nodiscard]] const std::vector<float> &fractions() const noexcept {
    return fractions_;
  }

private:
  int cancel_after_reports_ = -1;
  std::atomic<int> report_count_{0};
  std::atomic<bool> cancelled_{false};
  std::vector<float> fractions_;
};

std::unique_ptr<Domain::ChunkedMap> makeMultiFloorMap(
    const Domain::ItemType &ground_type) {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(1024, 1024, 1098,
                 Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57);
  // Populate 3 floors spanning > 512x512 so chunked export produces multiple
  // floor images and multiple chunks.
  for (uint8_t z : {uint8_t{6}, uint8_t{7}, uint8_t{8}}) {
    for (uint16_t x = 100; x <= 700; x = static_cast<uint16_t>(x + 50)) {
      for (uint16_t y = 100; y <= 700; y = static_cast<uint16_t>(y + 50)) {
        auto *tile = map->getOrCreateTile(Domain::Position(x, y, z));
        tile->emplaceGround(100, &ground_type);
      }
    }
  }
  return map;
}

Domain::ItemType makeGroundType() {
  Domain::ItemType t;
  t.server_id = 100;
  t.group = Domain::ItemGroup::Ground;
  t.speed = 120;
  t.minimap_color = 24;
  return t;
}

size_t countFilesRecursive(const fs::path &dir) {
  size_t count = 0u;
  std::error_code ec;
  if (!fs::exists(dir, ec)) {
    return 0u;
  }
  for (const auto &entry : fs::recursive_directory_iterator(dir, ec)) {
    if (entry.is_regular_file(ec)) {
      ++count;
    }
  }
  return count;
}

MinimapExportOptions makeBaseOptions(const fs::path &out_dir,
                                     MinimapExportFormat format) {
  MinimapExportOptions opts;
  opts.format = format;
  opts.output_dir = out_dir;
  opts.base_name = "test_mm";
  opts.floors[6] = true;
  opts.floors[7] = true;
  opts.floors[8] = true;
  opts.chunk_size = 512;
  opts.export_chunks = true;
  opts.export_full_image = true;
  return opts;
}

void testNormalExportReportsMonotonicProgress() {
  TestHarness::ScopedTempDir tmp("tme_mm_ok");
  const auto ground_t = makeGroundType();
  auto map = makeMultiFloorMap(ground_t);
  auto opts = makeBaseOptions(tmp.path, MinimapExportFormat::Png);
  CancellingTestReporter reporter(-1);

  const auto res = MinimapExportService::exportMap(*map, nullptr, opts, &reporter);
  require(res.success && !res.cancelled,
          "Normal PNG minimap export failed: " + res.error);
  require(res.files_written > 0 && !res.written_paths.empty(),
          "Expected exported minimap files");
  require(!reporter.fractions().empty(),
          "Expected progress reports during minimap export");
  for (size_t i = 1; i < reporter.fractions().size(); ++i) {
    require(reporter.fractions()[i] + 1e-5f >= reporter.fractions()[i - 1],
            "Progress fractions must be monotonically non-decreasing");
  }
  require(reporter.fractions().back() >= 0.99f,
          "Completed export must reach 1.0 progress");

  std::cout << "[PASS] Normal minimap export reports monotonic progress\n";
}

void testCancelLeavesZeroPartialFilesForFormat(MinimapExportFormat format,
                                               const char *label) {
  TestHarness::ScopedTempDir tmp(std::string("tme_mm_cancel_") + label);
  const auto ground_t = makeGroundType();
  auto map = makeMultiFloorMap(ground_t);
  auto opts = makeBaseOptions(tmp.path, format);
  CancellingTestReporter reporter(2); // cancel after 2nd progress report

  const auto res = MinimapExportService::exportMap(*map, nullptr, opts, &reporter);
  require(!res.success && res.cancelled,
          std::string(label) + " cancel must report success=false, cancelled=true");
  require(res.files_written == 0 && res.written_paths.empty(),
          std::string(label) + " cancel must report zero written files");
  require(countFilesRecursive(tmp.path) == 0u,
          std::string(label) +
              " mid-export cancel must leave ZERO partial or temp files on disk");

  std::cout << "[PASS] Mid-export cancel (" << label
            << ") leaves zero partial/temp files\n";
}

void testCancelPreservesPreExistingFile() {
  TestHarness::ScopedTempDir tmp("tme_mm_preserve");
  const auto ground_t = makeGroundType();
  auto map = makeMultiFloorMap(ground_t);
  auto opts = makeBaseOptions(tmp.path, MinimapExportFormat::Png);

  // Pre-create one of the target files with sentinel contents
  const fs::path existing_target = tmp.path / "test_mm_z6.png";
  const std::string sentinel = "PRE_EXISTING_MINIMAP_SENTINEL";
  {
    std::ofstream out(existing_target, std::ios::binary | std::ios::trunc);
    out.write(sentinel.data(), static_cast<std::streamsize>(sentinel.size()));
  }

  CancellingTestReporter reporter(2);
  const auto res = MinimapExportService::exportMap(*map, nullptr, opts, &reporter);
  require(!res.success && res.cancelled,
          "Cancelled overwrite export must report cancelled=true");
  require(countFilesRecursive(tmp.path) == 1u,
          "Only the pre-existing sentinel file may exist after cancel");
  {
    std::ifstream in(existing_target, std::ios::binary);
    std::string actual((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
    require(actual == sentinel,
            "Pre-existing file must remain byte-for-byte intact after cancel");
  }

  std::cout << "[PASS] Mid-export cancel preserves pre-existing target file\n";
}

} // namespace

TME_TEST_MAIN(MinimapExportTests) {
  try {
    testNormalExportReportsMonotonicProgress();
    testCancelLeavesZeroPartialFilesForFormat(MinimapExportFormat::Png, "PNG");
    testCancelLeavesZeroPartialFilesForFormat(MinimapExportFormat::Jpg, "JPG");
    testCancelLeavesZeroPartialFilesForFormat(MinimapExportFormat::Otmm, "OTMM");
    testCancelPreservesPreExistingFile();
    std::cout << "ALL MinimapExportTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MinimapExportTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
