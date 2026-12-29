#include "OtbmFastOpaqueParser.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include <cstring>
#include <memory>
#include <spdlog/spdlog.h>

namespace MapEditor::IO::OtbmFastDetail {
namespace {

constexpr uint8_t kNodeStart = 0xFE;
constexpr uint8_t kNodeEnd = 0xFF;
constexpr uint8_t kNodeEscape = 0xFD;

} // namespace

FastPayload readNodePayload(const uint8_t *&cur, const uint8_t *end,
                            std::vector<uint8_t> &scratch) {
  const uint8_t *start = cur;
  const uint8_t *p = cur;
  bool has_escape = false;

  while (p < end) {
    const uint8_t b = *p;
    if (b >= kNodeEscape) {
      if (b == kNodeEscape) {
        has_escape = true;
        p += (p + 1 < end) ? 2 : 1;
        continue;
      }
      break;
    }
    ++p;
  }

  cur = p;
  if (!has_escape) {
    return FastPayload{start, static_cast<size_t>(p - start), 0};
  }

  scratch.clear();
  scratch.reserve(static_cast<size_t>(p - start));
  const uint8_t *q = start;
  while (q < p) {
    uint8_t b = *q++;
    if (b == kNodeEscape && q < p) {
      b = *q++;
    }
    scratch.push_back(b);
  }
  return FastPayload{scratch.data(), scratch.size(), 0};
}

bool skipRestOfNode(const uint8_t *&cur, const uint8_t *end) {
  int depth = 1;
  while (cur < end) {
    const uint8_t b = *cur++;
    if (b >= kNodeEscape) {
      if (b == kNodeEscape) {
        if (cur < end) {
          ++cur;
        }
      } else if (b == kNodeStart) {
        ++depth;
      } else {
        if (--depth == 0) {
          return true;
        }
      }
    }
  }
  return false;
}

void appendOtbmWarning(std::vector<std::string> &warnings,
                       const std::string &message) {
  if (warnings.size() < kMaxOtbmWarnings) {
    warnings.push_back(message);
    spdlog::warn("OtbmReader: {}", message);
  } else if (warnings.size() == kMaxOtbmWarnings) {
    warnings.emplace_back("Additional OTBM warnings suppressed");
    spdlog::warn("OtbmReader: Additional OTBM warnings suppressed");
  }
}

void mergeOtbmWarnings(std::vector<std::string> &dst,
                       const std::vector<std::string> &src) {
  for (const auto &msg : src) {
    if (dst.size() < kMaxOtbmWarnings) {
      dst.push_back(msg);
    } else if (dst.size() == kMaxOtbmWarnings) {
      dst.emplace_back("Additional OTBM warnings suppressed");
      return;
    } else {
      return;
    }
  }
}

std::string formatTilePos(const Domain::Position &pos) {
  return std::to_string(pos.x) + ":" + std::to_string(pos.y) + ":" +
         std::to_string(pos.z);
}

bool captureOpaqueNodeFromStart(const uint8_t *node_start, const uint8_t *end,
                                std::vector<uint8_t> &scratch,
                                Domain::OpaqueChildNode &out,
                                const uint8_t **out_after, int depth) {
  if (depth >= kMaxOpaqueNodeDepth || !node_start || node_start >= end ||
      *node_start != kNodeStart) {
    return false;
  }

  const uint8_t *cur = node_start + 1;
  FastPayload payload = readNodePayload(cur, end, scratch);
  uint8_t node_type = 0;
  if (!payload.readU8(node_type)) {
    return false;
  }

  out = Domain::OpaqueChildNode{};
  out.nodeType = node_type;
  const size_t rem = payload.remaining();
  if (rem > 0) {
    out.rawBytes.resize(rem);
    std::memcpy(out.rawBytes.data(), payload.data + payload.pos, rem);
  }

  // Copy payload bytes BEFORE recursing because recursive calls reuse scratch.
  while (cur < end && *cur == kNodeStart) {
    Domain::OpaqueChildNode child;
    if (!captureOpaqueNodeFromStart(cur, end, scratch, child, &cur,
                                    depth + 1)) {
      return false;
    }
    out.children.push_back(std::move(child));
  }

  if (cur >= end || *cur != kNodeEnd) {
    return false;
  }
  ++cur;
  if (out_after) {
    *out_after = cur;
  }
  return true;
}

Domain::InvalidZoneState &ensureTileOpaqueData(Domain::Tile &tile) {
  Domain::InvalidZoneState *opaque = tile.getOpaqueData();
  if (!opaque) {
    auto owned = std::make_unique<Domain::InvalidZoneState>();
    opaque = owned.get();
    tile.setOpaqueData(std::move(owned));
  }
  return *opaque;
}

size_t countItemsRecursive(const Domain::Item &item) noexcept {
  size_t count = 1;
  if (item.isContainer()) {
    for (const auto &child : item.getContainerItems()) {
      if (child) {
        count += countItemsRecursive(*child);
      }
    }
  }
  return count;
}

size_t countItemsOnTile(const Domain::Tile &tile) noexcept {
  size_t count = tile.hasGround() ? 1u : 0u;
  for (const auto &item : tile.getItems()) {
    if (item) {
      count += countItemsRecursive(*item);
    }
  }
  return count;
}

bool parseTileZoneChild(const uint8_t *child_node_start, const uint8_t *&cur,
                        const uint8_t *end, FastPayload &child,
                        Domain::Tile &tile, std::vector<uint8_t> &scratch,
                        OtbmWorkerBatch &batch) {
  constexpr uint8_t kNodeStartLocal = 0xFE;
  constexpr uint8_t kNodeEndLocal = 0xFF;
  const bool has_subchildren = (cur < end && *cur == kNodeStartLocal);
  const size_t rem = child.remaining();
  if (!has_subchildren && rem >= sizeof(uint16_t)) {
    uint16_t zcount = 0;
    std::memcpy(&zcount, child.data + child.pos, sizeof(uint16_t));
    if (rem ==
        sizeof(uint16_t) + static_cast<size_t>(zcount) * sizeof(uint16_t)) {
      std::vector<uint16_t> zids;
      zids.reserve(zcount);
      for (uint16_t i = 0; i < zcount; ++i) {
        uint16_t zid = 0;
        std::memcpy(&zid,
                    child.data + child.pos + sizeof(uint16_t) +
                        static_cast<size_t>(i) * sizeof(uint16_t),
                    sizeof(uint16_t));
        if (zid == 0) {
          appendOtbmWarning(batch.warnings, "Rejected zone ID 0 at " +
                                                formatTilePos(tile.getPosition()));
        } else {
          zids.push_back(zid);
        }
      }
      if (!zids.empty()) {
        const Domain::Position &pos = tile.getPosition();
        batch.positions_with_zones.insert(pos);
        auto &dst = batch.canary_zone_tiles[pos];
        dst.insert(dst.end(), zids.begin(), zids.end());
      }
      if (cur >= end || *cur != kNodeEndLocal) {
        batch.error = "Missing closing byte or stray byte in OTBM_TILE_ZONE at " +
                      formatTilePos(tile.getPosition());
        return false;
      }
      ++cur;
      return true;
    }
  }

  // Skip malformed OTBM_TILE_ZONE nodes rather than re-emitting invalid bytes
  // (Canary/Crystal throw IOMapException and TFS/SRV fail to load node 19).
  appendOtbmWarning(batch.warnings, "Skipped malformed OTBM_TILE_ZONE node at " +
                                        formatTilePos(tile.getPosition()));
  if (!skipRestOfNode(cur, end)) {
    batch.error = "Truncated OTBM_TILE_ZONE node at " +
                  formatTilePos(tile.getPosition());
    return false;
  }
  return true;
}

} // namespace MapEditor::IO::OtbmFastDetail
