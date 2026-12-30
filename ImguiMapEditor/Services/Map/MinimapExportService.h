#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace MapEditor::Core::UserFeedback {
class IProgressReporter;
}

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {

class ClientDataService;

enum class MinimapExportFormat { Png, Jpg, Otmm };

struct MinimapExportOptions {
  MinimapExportFormat format = MinimapExportFormat::Png;
  std::filesystem::path output_dir;
  std::string base_name = "minimap";
  std::array<bool, 16> floors{};
  bool show_all_floors = false;
  bool shade_adjacent_floors = true;
  int chunk_size = 1024; // clamped to [512, 16384]
  bool export_chunks = true;
  bool export_full_image = true;
  int jpg_quality = 90;
};

struct MinimapExportResult {
  bool success = false;
  bool cancelled = false;
  std::string error;
  int files_written = 0;
  std::vector<std::filesystem::path> written_paths;
};

struct MinimapExportBounds {
  bool valid = false;
  int32_t min_x = 0;
  int32_t min_y = 0;
  int32_t max_x = 0;
  int32_t max_y = 0;

  [[nodiscard]] int64_t width() const noexcept {
    return valid ? (static_cast<int64_t>(max_x) - min_x + 1) : 0;
  }
  [[nodiscard]] int64_t height() const noexcept {
    return valid ? (static_cast<int64_t>(max_y) - min_y + 1) : 0;
  }
};

class MinimapExportService {
public:
  static constexpr uint64_t MAX_FULL_IMAGE_BYTES = 1536ULL * 1024ULL * 1024ULL;
  static constexpr int MIN_CHUNK_SIZE = 512;
  static constexpr int MAX_CHUNK_SIZE = 16384;
  static constexpr float SHADE_FACTOR = 0.55f;

  static bool saveCleanPng(const std::filesystem::path &path,
                           const uint8_t *rgba, int width, int height,
                           std::string *error = nullptr);

  static MinimapExportBounds
  computeBounds(const Domain::ChunkedMap &map,
                const std::array<bool, 16> &floors, bool show_all_floors);

  /// Predicts which output paths that exportMap() would write already exist on
  /// disk, so UI controllers can confirm overwrites before mutating files.
  [[nodiscard]] static std::vector<std::filesystem::path>
  collectExistingOutputPaths(const Domain::ChunkedMap &map,
                             const MinimapExportOptions &opts);

  static MinimapExportResult
  exportMap(const Domain::ChunkedMap &map,
            const ClientDataService *client_data,
            const MinimapExportOptions &opts,
            Core::UserFeedback::IProgressReporter *progress = nullptr);
};

// Implemented in MinimapExportOtmm.cpp (OTClient OTMM v1 binary writer).
MinimapExportResult
exportMinimapOtmm(const Domain::ChunkedMap &map,
                  const ClientDataService *client_data,
                  const MinimapExportOptions &opts,
                  Core::UserFeedback::IProgressReporter *progress = nullptr);

} // namespace MapEditor::Services
