#include "MinimapExportService.h"
#include "Core/Config.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MinimapColorTable.h"
#include "IO/AtomicFile.h"
#include "Services/Map/MinimapTileColor.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <system_error>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace MapEditor::Services {

namespace {

constexpr int32_t kChunkSpan = Config::Performance::CHUNK_SIZE - 1;

void writeToStream(void *context, void *data, int size) {
  auto *stream = static_cast<std::ofstream *>(context);
  if (stream && stream->good() && size > 0) {
    stream->write(static_cast<const char *>(data), size);
  }
}

[[nodiscard]] std::filesystem::path
makeStagedTempPath(const std::filesystem::path &target) {
  return Utils::appendUtf8Suffix(
      target, std::format(".tmp.{}.{}", IO::currentProcessId(),
                          IO::nextTempSequence()));
}

void removeTempQuietly(const std::filesystem::path &path) noexcept {
  if (path.empty()) {
    return;
  }
  std::error_code ec;
  (void)std::filesystem::remove(path, ec);
}

struct StagedOutputFile {
  std::filesystem::path temp_path;
  std::filesystem::path final_path;
};

void cleanupStagedOutputs(std::vector<StagedOutputFile> &staged) noexcept {
  for (const auto &entry : staged) {
    removeTempQuietly(entry.temp_path);
  }
  staged.clear();
}

bool writeStagedRgbImage(const std::filesystem::path &target_path,
                         MinimapExportFormat format, const uint8_t *rgb,
                         int width, int height, int jpg_quality,
                         std::filesystem::path &out_temp_path,
                         std::string *error) {
  const std::filesystem::path temp_path = makeStagedTempPath(target_path);
  std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
  if (!out.is_open()) {
    if (error) {
      *error = "Unable to open output file: " + Utils::fromUtf8Path(target_path);
    }
    return false;
  }

  int ok = 0;
  if (format == MinimapExportFormat::Png) {
    ok = stbi_write_png_to_func(writeToStream, &out, width, height, 3, rgb,
                                width * 3);
  } else {
    ok = stbi_write_jpg_to_func(writeToStream, &out, width, height, 3, rgb,
                                std::clamp(jpg_quality, 1, 100));
  }
  out.flush();
  const bool good = ok != 0 && out.good();
  out.close();
  if (!good || out.fail()) {
    removeTempQuietly(temp_path);
    if (error) {
      *error = "Failed writing image file: " + Utils::fromUtf8Path(target_path);
    }
    return false;
  }
  out_temp_path = temp_path;
  return true;
}

int floorRangeStart(int target_z, bool show_all_floors) {
  if (!show_all_floors) {
    return target_z;
  }
  if (target_z <= Config::Map::GROUND_LAYER) {
    return Config::Map::GROUND_LAYER;
  }
  return std::min(static_cast<int>(Config::Map::MAX_FLOOR), target_z + 2);
}

bool renderRegionRgb(const Domain::ChunkedMap &map,
                     const ClientDataService *client_data, int target_z,
                     bool show_all_floors, bool shade_adjacent, int32_t min_x,
                     int32_t min_y, int width, int height,
                     std::vector<uint8_t> &rgb_out, bool &any_pixel_written,
                     Core::UserFeedback::IProgressReporter *progress) {
  const size_t px_count = static_cast<size_t>(width) * height;
  rgb_out.assign(px_count * 3u, 0);

  any_pixel_written = false;
  const int start_z = floorRangeStart(target_z, show_all_floors);
  std::vector<Domain::Chunk *> chunks;

  const int32_t max_x = min_x + width - 1;
  const int32_t max_y = min_y + height - 1;

  for (int z = start_z; z >= target_z; --z) {
    if (progress && progress->isCancelled()) {
      return false;
    }
    if (z == target_z && show_all_floors && shade_adjacent &&
        target_z < start_z && any_pixel_written) {
      for (uint8_t &channel : rgb_out) {
        channel = static_cast<uint8_t>(
            std::lround(static_cast<float>(channel) *
                        MinimapExportService::SHADE_FACTOR));
      }
    }

    chunks.clear();
    map.getVisibleChunks(min_x, min_y, max_x, max_y, static_cast<int16_t>(z),
                         chunks);
    size_t chunk_iter = 0u;
    for (const Domain::Chunk *chunk : chunks) {
      if ((chunk_iter++ & 0xFu) == 0u && progress && progress->isCancelled()) {
        return false;
      }
      if (!chunk || chunk->getNonEmptyCount() == 0) {
        continue;
      }
      chunk->forEachTileWithCoords([&](const Domain::Tile *tile, int lx, int ly) {
        if (!tile) {
          return;
        }
        const int32_t wx = chunk->world_x + lx;
        const int32_t wy = chunk->world_y + ly;
        if (wx < min_x || wx > max_x || wy < min_y || wy > max_y) {
          return;
        }
        const uint8_t color_idx = resolveTileMinimapColor(*tile, client_data);
        if (!Domain::MinimapColorTable::isVisible(color_idx)) {
          return;
        }
        uint8_t r = 0, g = 0, b = 0;
        Domain::MinimapColorTable::getRGB(color_idx, r, g, b);
        const size_t idx =
            (static_cast<size_t>(wy - min_y) * width + (wx - min_x)) * 3u;
        rgb_out[idx + 0] = r;
        rgb_out[idx + 1] = g;
        rgb_out[idx + 2] = b;
        any_pixel_written = true;
      });
    }
  }
  return true;
}

} // namespace

bool MinimapExportService::saveCleanPng(const std::filesystem::path &path,
                                        const uint8_t *rgba, int width,
                                        int height, std::string *error) {
  if (!rgba || width <= 0 || height <= 0) {
    if (error) {
      *error = "Invalid snapshot dimensions or pixel buffer.";
    }
    return false;
  }
  const std::filesystem::path temp_path = makeStagedTempPath(path);
  {
    std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
      if (error) {
        *error = "Unable to open output file: " + Utils::fromUtf8Path(path);
      }
      return false;
    }
    const int ok = stbi_write_png_to_func(writeToStream, &out, width, height, 4,
                                          rgba, width * 4);
    out.flush();
    const bool good = ok != 0 && out.good();
    out.close();
    if (!good || out.fail()) {
      removeTempQuietly(temp_path);
      if (error) {
        *error = "Failed writing PNG snapshot: " + Utils::fromUtf8Path(path);
      }
      return false;
    }
  }

  std::string move_err;
  if (!IO::moveFileReplace(temp_path, path, &move_err)) {
    removeTempQuietly(temp_path);
    if (error) {
      *error = move_err.empty()
                   ? ("Failed committing PNG snapshot: " + Utils::fromUtf8Path(path))
                   : move_err;
    }
    return false;
  }
  return true;
}

MinimapExportBounds
MinimapExportService::computeBounds(const Domain::ChunkedMap &map,
                                    const std::array<bool, 16> &floors,
                                    bool show_all_floors) {
  std::array<bool, 16> active_floors{};
  for (int z = 0; z < 16; ++z) {
    if (!floors[z]) {
      continue;
    }
    const int start_z = floorRangeStart(z, show_all_floors);
    for (int f = z; f <= start_z; ++f) {
      active_floors[f] = true;
    }
  }

  MinimapExportBounds bounds;
  int32_t min_x = std::numeric_limits<int32_t>::max();
  int32_t min_y = std::numeric_limits<int32_t>::max();
  int32_t max_x = std::numeric_limits<int32_t>::min();
  int32_t max_y = std::numeric_limits<int32_t>::min();

  map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
    if (!chunk || chunk->getNonEmptyCount() == 0 || z < 0 || z >= 16 ||
        !active_floors[z]) {
      return;
    }
    min_x = std::min(min_x, chunk->world_x);
    min_y = std::min(min_y, chunk->world_y);
    max_x = std::max(max_x, chunk->world_x + kChunkSpan);
    max_y = std::max(max_y, chunk->world_y + kChunkSpan);
    bounds.valid = true;
  });

  if (bounds.valid) {
    bounds.min_x = min_x;
    bounds.min_y = min_y;
    bounds.max_x = max_x;
    bounds.max_y = max_y;
  }
  return bounds;
}

std::vector<std::filesystem::path>
MinimapExportService::collectExistingOutputPaths(
    const Domain::ChunkedMap &map, const MinimapExportOptions &opts) {
  std::vector<std::filesystem::path> existing;
  if (opts.output_dir.empty()) {
    return existing;
  }
  const std::string base = opts.base_name.empty() ? "minimap" : opts.base_name;

  auto checkAndPush = [&existing](const std::filesystem::path &candidate) {
    std::error_code ec;
    if (std::filesystem::exists(candidate, ec) && !ec) {
      existing.push_back(candidate);
    }
  };

  if (opts.format == MinimapExportFormat::Otmm) {
    checkAndPush(opts.output_dir / Utils::toUtf8Path(base + ".otmm"));
    return existing;
  }

  const int chunk_sz =
      std::clamp(opts.chunk_size, MIN_CHUNK_SIZE, MAX_CHUNK_SIZE);
  const char *ext = (opts.format == MinimapExportFormat::Png) ? ".png" : ".jpg";
  std::vector<Domain::Chunk *> chunks;

  auto regionHasAnyNonEmptyChunk = [&](int target_z, int32_t cx, int32_t cy,
                                       int32_t max_x, int32_t max_y) -> bool {
    const int start_z = floorRangeStart(target_z, opts.show_all_floors);
    for (int z = start_z; z >= target_z; --z) {
      chunks.clear();
      map.getVisibleChunks(cx, cy, max_x, max_y, static_cast<int16_t>(z),
                           chunks);
      for (const Domain::Chunk *c : chunks) {
        if (c && c->getNonEmptyCount() > 0) {
          return true;
        }
      }
    }
    return false;
  };

  for (int z = 0; z < 16; ++z) {
    if (!opts.floors[z]) {
      continue;
    }
    std::array<bool, 16> single{};
    single[z] = true;
    const MinimapExportBounds b =
        computeBounds(map, single, opts.show_all_floors);
    if (!b.valid) {
      continue;
    }

    if (opts.export_chunks) {
      for (int32_t cy = b.min_y; cy <= b.max_y; cy += chunk_sz) {
        const int32_t max_y = static_cast<int32_t>(
            std::min<int64_t>(b.max_y, static_cast<int64_t>(cy) + chunk_sz - 1));
        for (int32_t cx = b.min_x; cx <= b.max_x; cx += chunk_sz) {
          const int32_t max_x = static_cast<int32_t>(
              std::min<int64_t>(b.max_x, static_cast<int64_t>(cx) + chunk_sz - 1));
          if (!regionHasAnyNonEmptyChunk(z, cx, cy, max_x, max_y)) {
            continue;
          }
          checkAndPush(opts.output_dir /
                       Utils::toUtf8Path(
                           std::format("{}_z{}_x{}_y{}{}", base, z, cx, cy, ext)));
        }
      }
    }

    if (opts.export_full_image) {
      checkAndPush(opts.output_dir /
                   Utils::toUtf8Path(std::format("{}_z{}{}", base, z, ext)));
    }
  }

  return existing;
}

MinimapExportResult
MinimapExportService::exportMap(const Domain::ChunkedMap &map,
                                const ClientDataService *client_data,
                                const MinimapExportOptions &opts,
                                Core::UserFeedback::IProgressReporter *progress) {
  MinimapExportResult result;
  auto isCancelled = [progress]() noexcept {
    return progress && progress->isCancelled();
  };
  if (isCancelled()) {
    result.cancelled = true;
    result.error = "Minimap export cancelled";
    return result;
  }

  if (opts.output_dir.empty()) {
    result.error = "Output directory is empty.";
    return result;
  }
  const std::string base = opts.base_name.empty() ? "minimap" : opts.base_name;

  bool any_floor = false;
  for (bool sel : opts.floors) {
    any_floor = any_floor || sel;
  }
  if (!any_floor) {
    result.error = "Select at least one floor to export.";
    return result;
  }

  std::error_code ec;
  std::filesystem::create_directories(opts.output_dir, ec);
  if (ec) {
    result.error =
        "Failed to create output directory: " + Utils::formatErrorCode(ec);
    return result;
  }

  if (opts.format == MinimapExportFormat::Otmm) {
    return exportMinimapOtmm(map, client_data, opts, progress);
  }

  if (!opts.export_chunks && !opts.export_full_image) {
    result.error = "Enable chunk files and/or full stitched image.";
    return result;
  }

  const int chunk_sz =
      std::clamp(opts.chunk_size, MIN_CHUNK_SIZE, MAX_CHUNK_SIZE);
  const char *ext = (opts.format == MinimapExportFormat::Png) ? ".png" : ".jpg";

  struct FloorPlan {
    int z = 0;
    MinimapExportBounds bounds;
    size_t work_units = 0;
  };
  std::vector<FloorPlan> floor_plans;
  size_t total_work_units = 0u;
  for (int z = 0; z < 16; ++z) {
    if (!opts.floors[z]) {
      continue;
    }
    std::array<bool, 16> single{};
    single[z] = true;
    const MinimapExportBounds b =
        computeBounds(map, single, opts.show_all_floors);
    if (!b.valid) {
      continue;
    }
    size_t units = 0u;
    if (opts.export_chunks) {
      const size_t nx = static_cast<size_t>((b.width() + chunk_sz - 1) / chunk_sz);
      const size_t ny = static_cast<size_t>((b.height() + chunk_sz - 1) / chunk_sz);
      units += nx * ny;
    }
    if (opts.export_full_image) {
      ++units;
    }
    total_work_units += std::max<size_t>(1u, units);
    floor_plans.push_back(FloorPlan{z, b, units});
  }

  std::vector<StagedOutputFile> staged_files;
  struct StagedCleanupGuard {
    std::vector<StagedOutputFile> &files;
    bool committed = false;
    ~StagedCleanupGuard() {
      if (!committed) {
        cleanupStagedOutputs(files);
      }
    }
  } staged_guard{staged_files, false};

  std::vector<uint8_t> rgb;
  size_t completed_units = 0u;

  auto reportStep = [&](int floor_z) {
    if (!progress) {
      return;
    }
    const float frac =
        total_work_units > 0u
            ? (0.95f * static_cast<float>(completed_units) /
               static_cast<float>(total_work_units))
            : 0.95f;
    progress->report(frac, std::format("Exporting floor {}...", floor_z),
                     std::format("{} / {} step(s)", completed_units,
                                 total_work_units));
  };

  for (const auto &fp : floor_plans) {
    if (isCancelled()) {
      result.cancelled = true;
      result.error = "Minimap export cancelled";
      return result;
    }
    const int z = fp.z;
    const MinimapExportBounds &b = fp.bounds;
    reportStep(z);

    if (opts.export_chunks) {
      for (int32_t cy = b.min_y; cy <= b.max_y; cy += chunk_sz) {
        const int cw_h = static_cast<int>(
            std::min<int64_t>(chunk_sz, static_cast<int64_t>(b.max_y) - cy + 1));
        for (int32_t cx = b.min_x; cx <= b.max_x; cx += chunk_sz) {
          if (isCancelled()) {
            result.cancelled = true;
            result.error = "Minimap export cancelled";
            return result;
          }
          const int cw_w = static_cast<int>(std::min<int64_t>(
              chunk_sz, static_cast<int64_t>(b.max_x) - cx + 1));
          bool has_px = false;
          if (!renderRegionRgb(map, client_data, z, opts.show_all_floors,
                               opts.shade_adjacent_floors, cx, cy, cw_w, cw_h,
                               rgb, has_px, progress)) {
            result.cancelled = true;
            result.error = "Minimap export cancelled";
            return result;
          }
          ++completed_units;
          reportStep(z);
          if (!has_px) {
            continue;
          }
          const std::filesystem::path out_path =
              opts.output_dir /
              Utils::toUtf8Path(
                  std::format("{}_z{}_x{}_y{}{}", base, z, cx, cy, ext));
          std::filesystem::path temp_path;
          if (!writeStagedRgbImage(out_path, opts.format, rgb.data(), cw_w, cw_h,
                                   opts.jpg_quality, temp_path, &result.error)) {
            return result;
          }
          staged_files.push_back(StagedOutputFile{temp_path, out_path});
        }
      }
    }

    if (opts.export_full_image) {
      if (isCancelled()) {
        result.cancelled = true;
        result.error = "Minimap export cancelled";
        return result;
      }
      const uint64_t full_w = static_cast<uint64_t>(b.width());
      const uint64_t full_h = static_cast<uint64_t>(b.height());
      const uint64_t est_bytes = full_w * full_h * 3ULL;
      if (est_bytes > MAX_FULL_IMAGE_BYTES ||
          full_w > static_cast<uint64_t>(std::numeric_limits<int>::max()) ||
          full_h > static_cast<uint64_t>(std::numeric_limits<int>::max())) {
        result.error = std::format(
            "Floor {} full image ({}x{}, {:.1f} MiB) exceeds 1536 MiB safety "
            "cap. Use chunked export instead.",
            z, full_w, full_h, static_cast<double>(est_bytes) / (1024.0 * 1024.0));
        return result;
      }
      bool has_px = false;
      if (!renderRegionRgb(map, client_data, z, opts.show_all_floors,
                           opts.shade_adjacent_floors, b.min_x, b.min_y,
                           static_cast<int>(full_w), static_cast<int>(full_h),
                           rgb, has_px, progress)) {
        result.cancelled = true;
        result.error = "Minimap export cancelled";
        return result;
      }
      ++completed_units;
      reportStep(z);
      if (has_px) {
        const std::filesystem::path out_path =
            opts.output_dir /
            Utils::toUtf8Path(std::format("{}_z{}{}", base, z, ext));
        std::filesystem::path temp_path;
        if (!writeStagedRgbImage(out_path, opts.format, rgb.data(),
                                 static_cast<int>(full_w),
                                 static_cast<int>(full_h), opts.jpg_quality,
                                 temp_path, &result.error)) {
          return result;
        }
        staged_files.push_back(StagedOutputFile{temp_path, out_path});
      }
    }
  }

  if (isCancelled()) {
    result.cancelled = true;
    result.error = "Minimap export cancelled";
    return result;
  }

  if (progress) {
    progress->report(0.96f, "Finalizing exported files...");
  }

  IO::AtomicFileTransaction tx;
  for (const auto &entry : staged_files) {
    tx.registerTarget(entry.final_path, entry.temp_path);
  }
  const auto commit_res = tx.commit(/*keep_backups=*/false);
  if (!commit_res.ok) {
    result.error = commit_res.error.empty()
                       ? "Failed committing exported minimap files."
                       : commit_res.error;
    return result;
  }
  staged_guard.committed = true;

  for (const auto &entry : staged_files) {
    result.written_paths.push_back(entry.final_path);
    ++result.files_written;
  }

  if (progress) {
    progress->report(1.0f, "Minimap export complete");
  }
  result.success = true;
  return result;
}

} // namespace MapEditor::Services
