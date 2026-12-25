#include "MinimapExportService.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MinimapColorTable.h"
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

bool writeRgbImage(const std::filesystem::path &path,
                   MinimapExportFormat format, const uint8_t *rgb, int width,
                   int height, int jpg_quality, std::string *error) {
  std::ofstream out(path, std::ios::binary);
  if (!out.is_open()) {
    if (error) {
      *error = "Unable to open output file: " + Utils::fromUtf8Path(path);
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
  if (!ok || !out.good()) {
    if (error) {
      *error = "Failed writing image file: " + Utils::fromUtf8Path(path);
    }
    return false;
  }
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

void renderRegionRgb(const Domain::ChunkedMap &map,
                     const ClientDataService *client_data, int target_z,
                     bool show_all_floors, bool shade_adjacent, int32_t min_x,
                     int32_t min_y, int width, int height,
                     std::vector<uint8_t> &rgb_out, bool &any_pixel_written) {
  const size_t px_count = static_cast<size_t>(width) * height;
  rgb_out.assign(px_count * 3u, 0);

  any_pixel_written = false;
  const int start_z = floorRangeStart(target_z, show_all_floors);
  std::vector<Domain::Chunk *> chunks;

  const int32_t max_x = min_x + width - 1;
  const int32_t max_y = min_y + height - 1;

  for (int z = start_z; z >= target_z; --z) {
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
    for (const Domain::Chunk *chunk : chunks) {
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
  std::ofstream out(path, std::ios::binary);
  if (!out.is_open()) {
    if (error) {
      *error = "Unable to open output file: " + Utils::fromUtf8Path(path);
    }
    return false;
  }
  const int ok = stbi_write_png_to_func(writeToStream, &out, width, height, 4,
                                        rgba, width * 4);
  out.flush();
  if (!ok || !out.good()) {
    if (error) {
      *error = "Failed writing PNG snapshot: " + Utils::fromUtf8Path(path);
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

MinimapExportResult
MinimapExportService::exportMap(const Domain::ChunkedMap &map,
                                const ClientDataService *client_data,
                                const MinimapExportOptions &opts) {
  MinimapExportResult result;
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
    result.error = "Failed to create output directory: " + ec.message();
    return result;
  }

  if (opts.format == MinimapExportFormat::Otmm) {
    return exportMinimapOtmm(map, client_data, opts);
  }

  if (!opts.export_chunks && !opts.export_full_image) {
    result.error = "Enable chunk files and/or full stitched image.";
    return result;
  }

  const int chunk_sz =
      std::clamp(opts.chunk_size, MIN_CHUNK_SIZE, MAX_CHUNK_SIZE);
  const char *ext = (opts.format == MinimapExportFormat::Png) ? ".png" : ".jpg";
  std::vector<uint8_t> rgb;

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
        const int cw_h = static_cast<int>(
            std::min<int64_t>(chunk_sz, static_cast<int64_t>(b.max_y) - cy + 1));
        for (int32_t cx = b.min_x; cx <= b.max_x; cx += chunk_sz) {
          const int cw_w = static_cast<int>(std::min<int64_t>(
              chunk_sz, static_cast<int64_t>(b.max_x) - cx + 1));
          bool has_px = false;
          renderRegionRgb(map, client_data, z, opts.show_all_floors,
                          opts.shade_adjacent_floors, cx, cy, cw_w, cw_h, rgb,
                          has_px);
          if (!has_px) {
            continue;
          }
          const std::filesystem::path out_path =
              opts.output_dir /
              Utils::toUtf8Path(
                  std::format("{}_z{}_x{}_y{}{}", base, z, cx, cy, ext));
          if (!writeRgbImage(out_path, opts.format, rgb.data(), cw_w, cw_h,
                             opts.jpg_quality, &result.error)) {
            return result;
          }
          result.written_paths.push_back(out_path);
          ++result.files_written;
        }
      }
    }

    if (opts.export_full_image) {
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
      renderRegionRgb(map, client_data, z, opts.show_all_floors,
                      opts.shade_adjacent_floors, b.min_x, b.min_y,
                      static_cast<int>(full_w), static_cast<int>(full_h), rgb,
                      has_px);
      if (has_px) {
        const std::filesystem::path out_path =
            opts.output_dir /
            Utils::toUtf8Path(std::format("{}_z{}{}", base, z, ext));
        if (!writeRgbImage(out_path, opts.format, rgb.data(),
                           static_cast<int>(full_w), static_cast<int>(full_h),
                           opts.jpg_quality, &result.error)) {
          return result;
        }
        result.written_paths.push_back(out_path);
        ++result.files_written;
      }
    }
  }

  result.success = true;
  return result;
}

} // namespace MapEditor::Services
