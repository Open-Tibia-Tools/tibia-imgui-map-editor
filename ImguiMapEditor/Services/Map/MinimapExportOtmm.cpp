#include "MinimapExportService.h"
#include "Core/Feedback/ProgressTypes.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MinimapColorTable.h"
#include "IO/AtomicFile.h"
#include "Services/Map/MinimapTileColor.h"
#include "Utils/PathUtf8.h"
#include <array>
#include <cstdint>
#include <format>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include <zlib.h>

namespace MapEditor::Services {

namespace {

constexpr uint32_t kOtmmSignature = 0x4D4D544F; // "OTMM" LE
constexpr uint16_t kOtmmVersion = 1;
constexpr int kBlockSize = 64;
constexpr int kBlocksPerAxis = 65536 / kBlockSize;

struct OtmmTileRecord {
  uint8_t flags = 0;
  uint8_t color = Domain::MinimapColorTable::EMPTY_COLOR_OTMM;
  uint8_t speed = OTMM_DEFAULT_TILE_SPEED;
};
static_assert(sizeof(OtmmTileRecord) == 3);

struct OtmmBlock {
  std::array<OtmmTileRecord, kBlockSize * kBlockSize> tiles{};

  void setTile(int lx, int ly, OtmmTileRecord rec) {
    tiles[static_cast<size_t>(ly) * kBlockSize + lx] = rec;
  }
};

template <typename T> void writeVal(std::ofstream &out, T value) {
  out.write(reinterpret_cast<const char *>(&value), sizeof(T));
}

void writeOtmmString(std::ofstream &out, const std::string &s) {
  writeVal<uint16_t>(out, static_cast<uint16_t>(s.size()));
  out.write(s.data(), static_cast<std::streamsize>(s.size()));
}

} // namespace

MinimapExportResult
exportMinimapOtmm(const Domain::ChunkedMap &map,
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

  const std::string base = opts.base_name.empty() ? "minimap" : opts.base_name;
  const std::filesystem::path out_path =
      opts.output_dir / Utils::toUtf8Path(base + ".otmm");
  const std::filesystem::path temp_path = Utils::appendUtf8Suffix(
      out_path, std::format(".tmp.{}.{}", IO::currentProcessId(),
                            IO::nextTempSequence()));

  struct ScopedTempCleanup {
    std::filesystem::path path;
    bool committed = false;
    ~ScopedTempCleanup() {
      if (!committed && !path.empty()) {
        std::error_code ec;
        (void)std::filesystem::remove(path, ec);
      }
    }
  } temp_guard{temp_path, false};

  {
    std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
      result.error =
          "Unable to open OTMM output file: " + Utils::fromUtf8Path(out_path);
      return result;
    }

    if (progress) {
      progress->report(0.05f, "Scanning map tiles for OTMM...");
    }

    // Exact RME Redux / OTClient OTMM v1 header.
    writeVal<uint32_t>(out, kOtmmSignature);
    writeVal<uint16_t>(out, 0); // placeholder for dataStart
    writeVal<uint16_t>(out, kOtmmVersion);
    writeVal<uint32_t>(out, 0); // flags
    writeOtmmString(out, "OTMM 1.0");

    const uint16_t data_start = static_cast<uint16_t>(out.tellp());
    out.seekp(sizeof(uint32_t));
    writeVal<uint16_t>(out, data_start);
    out.seekp(data_start);

    std::array<std::map<uint32_t, OtmmBlock>, 16> floor_blocks;
    bool cancelled_during_scan = false;
    size_t chunks_visited = 0u;

    map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
      if (cancelled_during_scan) {
        return;
      }
      if ((chunks_visited++ & 0xFu) == 0u && isCancelled()) {
        cancelled_during_scan = true;
        return;
      }
      if (!chunk || chunk->getNonEmptyCount() == 0 || z < 0 || z >= 16 ||
          !opts.floors[z]) {
        return;
      }
      chunk->forEachTileWithCoords([&](const Domain::Tile *tile, int lx, int ly) {
        if (!tile) {
          return;
        }
        const int32_t wx = chunk->world_x + lx;
        const int32_t wy = chunk->world_y + ly;
        if (wx < 0 || wy < 0 || wx >= 65536 || wy >= 65536) {
          return;
        }
        const uint8_t color = resolveTileMinimapColor(*tile, client_data);
        const bool has_content =
            tile->getGround() != nullptr || !tile->getItems().empty();
        if (!has_content && color == 0) {
          return;
        }

        const uint32_t bx = static_cast<uint32_t>(wx / kBlockSize);
        const uint32_t by = static_cast<uint32_t>(wy / kBlockSize);
        const uint32_t key = by * static_cast<uint32_t>(kBlocksPerAxis) + bx;

        OtmmTileRecord rec;
        rec.flags = resolveTileOtmmFlags(*tile, client_data);
        rec.color = (color > 0) ? color
                                : Domain::MinimapColorTable::EMPTY_COLOR_OTMM;
        rec.speed = resolveTileOtmmSpeed(*tile, client_data);

        floor_blocks[z][key].setTile(wx % kBlockSize, wy % kBlockSize, rec);
      });
    });

    if (cancelled_during_scan || isCancelled()) {
      out.close();
      result.cancelled = true;
      result.error = "Minimap export cancelled";
      return result;
    }

    size_t total_blocks = 0u;
    for (int z = 0; z < 16; ++z) {
      total_blocks += floor_blocks[z].size();
    }

    constexpr size_t raw_size =
        kBlockSize * kBlockSize * sizeof(OtmmTileRecord); // 12288 bytes
    std::vector<uint8_t> compressed(compressBound(static_cast<uLong>(raw_size)));

    size_t written_blocks = 0u;
    for (int z = 0; z < 16; ++z) {
      for (const auto &[key, block] : floor_blocks[z]) {
        if (isCancelled()) {
          out.close();
          result.cancelled = true;
          result.error = "Minimap export cancelled";
          return result;
        }
        const uint16_t bx =
            static_cast<uint16_t>((key % kBlocksPerAxis) * kBlockSize);
        const uint16_t by =
            static_cast<uint16_t>((key / kBlocksPerAxis) * kBlockSize);
        uLongf comp_size = static_cast<uLongf>(compressed.size());
        const int zres =
            compress2(compressed.data(), &comp_size,
                      reinterpret_cast<const Bytef *>(block.tiles.data()),
                      static_cast<uLong>(raw_size), 3);
        if (zres != Z_OK || comp_size > 0xFFFFu) {
          out.close();
          result.error = "Failed to compress OTMM minimap block.";
          return result;
        }

        writeVal<uint16_t>(out, bx);
        writeVal<uint16_t>(out, by);
        writeVal<uint8_t>(out, static_cast<uint8_t>(z));
        writeVal<uint16_t>(out, static_cast<uint16_t>(comp_size));
        out.write(reinterpret_cast<const char *>(compressed.data()),
                  static_cast<std::streamsize>(comp_size));
        ++written_blocks;
        if (progress && total_blocks > 0u) {
          const float frac =
              0.45f + 0.50f * (static_cast<float>(written_blocks) /
                               static_cast<float>(total_blocks));
          progress->report(
              frac, std::format("Compressing OTMM floor {}...", z),
              std::format("{} / {} blocks", written_blocks, total_blocks));
        }
      }
    }

    // EOF sentinel matching OTClient & RME Redux.
    writeVal<uint16_t>(out, 65535);
    writeVal<uint16_t>(out, 65535);
    writeVal<uint8_t>(out, 255);
    out.flush();

    const bool stream_ok = out.good();
    out.close();
    if (!stream_ok || out.fail()) {
      result.error = "Failed while writing OTMM output file.";
      return result;
    }
  }

  if (isCancelled()) {
    result.cancelled = true;
    result.error = "Minimap export cancelled";
    return result;
  }

  std::string move_err;
  if (!IO::moveFileReplace(temp_path, out_path, &move_err)) {
    result.error = move_err.empty()
                       ? ("Failed committing OTMM output file: " +
                          Utils::fromUtf8Path(out_path))
                       : move_err;
    return result;
  }
  temp_guard.committed = true;

  if (progress) {
    progress->report(1.0f, "OTMM minimap export complete");
  }
  result.success = true;
  result.files_written = 1;
  result.written_paths.push_back(out_path);
  return result;
}

} // namespace MapEditor::Services
