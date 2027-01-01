#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Position.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::IO {

/**
 * Lightweight cursor over an unescaped OTBM node payload (zero-copy when no
 * 0xFD escape byte appears in the raw stream).
 */
struct FastPayload {
  const uint8_t *data = nullptr;
  size_t size = 0;
  size_t pos = 0;

  [[nodiscard]] size_t remaining() const noexcept {
    return pos < size ? (size - pos) : 0;
  }

  bool peekU8(uint8_t &out) const noexcept {
    if (pos >= size)
      return false;
    out = data[pos];
    return true;
  }

  template <typename T> bool read(T &out) noexcept {
    if (sizeof(T) > remaining()) {
      pos = size;
      return false;
    }
    std::memcpy(&out, data + pos, sizeof(T));
    pos += sizeof(T);
    return true;
  }

  bool readU8(uint8_t &v) noexcept { return read(v); }
  bool readU16(uint16_t &v) noexcept { return read(v); }
  bool readU32(uint32_t &v) noexcept { return read(v); }
  bool readU64(uint64_t &v) noexcept { return read(v); }

  bool readString(std::string &out) {
    uint16_t len = 0;
    if (!readU16(len))
      return false;
    if (len > remaining()) {
      pos = size;
      return false;
    }
    out.assign(reinterpret_cast<const char *>(data + pos), len);
    pos += len;
    return true;
  }
};

struct RawFlagZoneEntry {
  std::string system_id;
  std::vector<uint16_t> ids;
};

struct RawCustomZoneEntry {
  std::string system_id;
  uint8_t node_type = 0;
  std::vector<uint8_t> payload;
};

struct OtbmWorkerBatch {
  OtbmWorkerBatch() = default;
  OtbmWorkerBatch(const OtbmWorkerBatch &) = delete;
  OtbmWorkerBatch &operator=(const OtbmWorkerBatch &) = delete;
  OtbmWorkerBatch(OtbmWorkerBatch &&) = default;
  OtbmWorkerBatch &operator=(OtbmWorkerBatch &&) = default;

  std::array<Core::FlatHashMap<uint64_t, std::unique_ptr<Domain::Chunk>>,
             Domain::ChunkedMap::FLOOR_COUNT>
      floor_chunks;
  std::vector<std::pair<uint32_t, Domain::Position>> house_tiles;
  std::unordered_map<Domain::Position, size_t> house_tile_index;
  std::unordered_map<Domain::Position, std::vector<uint16_t>> canary_zone_tiles;
  std::unordered_map<Domain::Position, std::vector<RawFlagZoneEntry>>
      flag_zone_tiles;
  std::unordered_map<Domain::Position, std::vector<RawCustomZoneEntry>>
      custom_zone_nodes;
  std::unordered_set<Domain::Position> positions_with_zones;
  std::vector<std::string> warnings;
  bool failed = false;
  std::string error;
  size_t tile_count = 0;
  size_t item_count = 0;
  size_t optional_border_tiles = 0;

  std::atomic<uint32_t> *shared_epoch_counter = nullptr;
  uint32_t next_epoch = 0u;
  uint32_t end_epoch = 0u;

  [[nodiscard]] uint32_t allocateTileEpoch() noexcept {
    constexpr uint32_t kEpochBlockSize = 4096u;
    constexpr uint32_t kMaxEpoch = std::numeric_limits<uint32_t>::max();
    if (next_epoch >= end_epoch) {
      if (shared_epoch_counter) {
        uint32_t base = shared_epoch_counter->fetch_add(
            kEpochBlockSize, std::memory_order_relaxed);
        if (base == 0u) {
          base = 1u;
        }
        next_epoch = base;
        end_epoch = (kMaxEpoch - base >= kEpochBlockSize)
                        ? (base + kEpochBlockSize)
                        : kMaxEpoch;
      } else {
        if (next_epoch == 0u) {
          next_epoch = 1u;
        }
        end_epoch = kMaxEpoch;
      }
    }
    const uint32_t epoch = next_epoch++;
    if (next_epoch == 0u) {
      next_epoch = 1u;
    }
    return epoch;
  }

  // Single-entry chunk lookup cache (hits >95% within a TileArea)
  int32_t last_cx = INT32_MIN;
  int32_t last_cy = INT32_MIN;
  int16_t last_z = -1;
  Domain::Chunk *last_chunk = nullptr;

  std::vector<uint8_t> scratch;

  static uint64_t chunkKey(int32_t cx, int32_t cy) noexcept {
    return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
           static_cast<uint64_t>(static_cast<uint32_t>(cy));
  }

  Domain::Chunk *getOrCreateChunk(int32_t cx, int32_t cy, int16_t z) {
    if (cx == last_cx && cy == last_cy && z == last_z && last_chunk) {
      return last_chunk;
    }
    const uint64_t key = chunkKey(cx, cy);
    auto [slot, inserted] = floor_chunks[z].tryEmplace(key, nullptr);
    if (inserted) {
      auto c = std::make_unique<Domain::Chunk>();
      c->world_x = cx * Domain::Chunk::SIZE;
      c->world_y = cy * Domain::Chunk::SIZE;
      *slot = std::move(c);
    }
    last_cx = cx;
    last_cy = cy;
    last_z = z;
    last_chunk = slot->get();
    return last_chunk;
  }
};

namespace OtbmFastDetail {

/**
 * Scan payload bytes starting right after 0xFE up to the next unescaped 0xFE
 * or 0xFF. Updates cur to point to that delimiter. Uses scratch only if 0xFD
 * escapes are present; otherwise returns a zero-copy view.
 */
FastPayload readNodePayload(const uint8_t *&cur, const uint8_t *end,
                            std::vector<uint8_t> &scratch);

/**
 * Skip the remainder of the current node (all remaining children and its
 * closing 0xFF). Assumes cur points to either 0xFE (child) or 0xFF (end).
 */
bool skipRestOfNode(const uint8_t *&cur, const uint8_t *end);

struct DecodedTileFlagCodec {
  const IZoneCodec *codec = nullptr;
  uint32_t mask = 0;
  std::vector<uint16_t> zone_ids;
  std::span<const uint8_t> raw_trailing;
};

/**
 * Decode trailing bytes for every registered tile-flag zone codec allowed by
 * `rules` whose handledTileFlagMask() intersects `flags`, in ascending LSB
 * mask order. Advances `tp.pos` over all consumed trailing bytes.
 */
bool decodeTileFlagCodecTrailings(
    uint32_t flags, FastPayload &tp, const Domain::Position &pos,
    const ZoneCodecRegistry *zone_codecs,
    const Domain::EffectiveFormatRules &rules, uint32_t &out_handled_mask,
    std::vector<DecodedTileFlagCodec> &out_decoded,
    std::vector<std::string> &warnings);

/**
 * Parse a complete OTBM_TILE_AREA node slice [start, end) starting at its
 * opening 0xFE byte. Sets batch.error on failure.
 */
bool parseTileAreaSlice(const uint8_t *start, const uint8_t *end,
                        OtbmVersion otbm_ver,
                        const Domain::ItemDefinitionStore *client_data,
                        const ZoneCodecRegistry *zone_codecs,
                        const Domain::EffectiveFormatRules &rules,
                        OtbmWorkerBatch &batch);

std::unique_ptr<Domain::Item>
parseItemHeader(FastPayload &p, OtbmVersion version,
                const Domain::ItemDefinitionStore *client_data);

bool parseItemAttributes(FastPayload &p, Domain::Item &item,
                         const Domain::ItemDefinitionStore *client_data,
                         const Domain::EffectiveFormatRules &rules,
                         std::vector<std::string> &warnings);

bool parseContainerChildren(const uint8_t *&cur, const uint8_t *end,
                            Domain::Item &parent_item, OtbmVersion otbm_ver,
                            const Domain::ItemDefinitionStore *client_data,
                            const Domain::EffectiveFormatRules &rules,
                            std::vector<uint8_t> &scratch,
                            std::vector<std::string> &warnings, int depth);

} // namespace OtbmFastDetail

class OtbmFastReader {
public:
  static OtbmReadResult read(const std::filesystem::path &path,
                             const Domain::ItemDefinitionStore *client_data,
                             OtbmProgressCallback progress,
                             const ZoneCodecRegistry *zone_codecs = nullptr);

  static OtbmReadResult read(const std::filesystem::path &path,
                             const OtbmReadOptions &options);
};

} // namespace MapEditor::IO
