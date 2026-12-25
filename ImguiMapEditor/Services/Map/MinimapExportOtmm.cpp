#include "MinimapExportService.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MinimapColorTable.h"
#include "Services/Map/MinimapTileColor.h"
#include "Utils/PathUtf8.h"
#include <array>
#include <cstdint>
#include <fstream>
#include <map>
#include <string>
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

MinimapExportResult exportMinimapOtmm(const Domain::ChunkedMap &map,
                                      const ClientDataService *client_data,
                                      const MinimapExportOptions &opts) {
  MinimapExportResult result;
  const std::string base = opts.base_name.empty() ? "minimap" : opts.base_name;
  const std::filesystem::path out_path =
      opts.output_dir / Utils::toUtf8Path(base + ".otmm");

  std::ofstream out(out_path, std::ios::binary);
  if (!out.is_open()) {
    result.error =
        "Unable to open OTMM output file: " + Utils::fromUtf8Path(out_path);
    return result;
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

  map.forEachChunk([&](const Domain::Chunk *chunk, int16_t z) {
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

  constexpr size_t raw_size =
      kBlockSize * kBlockSize * sizeof(OtmmTileRecord); // 12288 bytes
  std::vector<uint8_t> compressed(compressBound(static_cast<uLong>(raw_size)));

  for (int z = 0; z < 16; ++z) {
    for (const auto &[key, block] : floor_blocks[z]) {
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
        result.error = "Failed to compress OTMM minimap block.";
        return result;
      }

      writeVal<uint16_t>(out, bx);
      writeVal<uint16_t>(out, by);
      writeVal<uint8_t>(out, static_cast<uint8_t>(z));
      writeVal<uint16_t>(out, static_cast<uint16_t>(comp_size));
      out.write(reinterpret_cast<const char *>(compressed.data()),
                static_cast<std::streamsize>(comp_size));
    }
  }

  // EOF sentinel matching OTClient & RME Redux.
  writeVal<uint16_t>(out, 65535);
  writeVal<uint16_t>(out, 65535);
  writeVal<uint8_t>(out, 255);
  out.flush();

  if (!out.good()) {
    result.error = "Failed while writing OTMM output file.";
    return result;
  }

  result.success = true;
  result.files_written = 1;
  result.written_paths.push_back(out_path);
  return result;
}

} // namespace MapEditor::Services
