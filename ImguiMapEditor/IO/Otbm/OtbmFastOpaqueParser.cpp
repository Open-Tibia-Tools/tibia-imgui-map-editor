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

bool captureRawBytes(FastPayload &p, size_t byte_count,
                     std::vector<uint8_t> &out) {
  if (byte_count > p.remaining()) {
    p.pos = p.size;
    return false;
  }
  out.resize(byte_count);
  if (byte_count > 0) {
    std::memcpy(out.data(), p.data + p.pos, byte_count);
    p.pos += byte_count;
  }
  return true;
}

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

bool readKnownOpaqueItemAttr(FastPayload &p, uint8_t attr, Domain::Item &item) {
  Domain::OpaqueTileAttribute oa;
  oa.attributeId = attr;

  switch (static_cast<OtbmAttribute>(attr)) {
  case OtbmAttribute::Duration:
  case OtbmAttribute::WrittenDate:
  case OtbmAttribute::SleeperGuid:
  case OtbmAttribute::SleepStart:
    if (!captureRawBytes(p, sizeof(uint32_t), oa.rawBytes)) {
      return false;
    }
    item.addOpaqueAttribute(std::move(oa));
    return true;

  case OtbmAttribute::DecayingState:
    if (!captureRawBytes(p, sizeof(uint8_t), oa.rawBytes)) {
      return false;
    }
    item.addOpaqueAttribute(std::move(oa));
    return true;

  case OtbmAttribute::WrittenBy: {
    const size_t start = p.pos;
    uint16_t len = 0;
    if (!p.readU16(len) || len > p.remaining()) {
      p.pos = p.size;
      return false;
    }
    const size_t total = sizeof(uint16_t) + static_cast<size_t>(len);
    oa.rawBytes.resize(total);
    std::memcpy(oa.rawBytes.data(), p.data + start, total);
    p.pos = start + total;
    item.addOpaqueAttribute(std::move(oa));
    return true;
  }

  default:
    return false;
  }
}

std::string toLowerAscii(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (char c : input) {
    if (c >= 'A' && c <= 'Z') {
      out.push_back(static_cast<char>(c - 'A' + 'a'));
    } else {
      out.push_back(c);
    }
  }
  return out;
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
        batch.saw_canary_tile_zones = true;
        batch.canary_zone_tiles.push_back(
            RawTileZoneEntry{tile.getPosition(), std::move(zids)});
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

  Domain::OpaqueChildNode ocn;
  if (!captureOpaqueNodeFromStart(child_node_start, end, scratch, ocn, &cur)) {
    batch.error = "Truncated OTBM_TILE_ZONE node at " +
                  formatTilePos(tile.getPosition());
    return false;
  }
  ensureTileOpaqueData(tile).opaqueChildNodes.push_back(std::move(ocn));
  return true;
}

} // namespace MapEditor::IO::OtbmFastDetail
