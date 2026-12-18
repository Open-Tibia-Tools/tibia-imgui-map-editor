#include "OtbmFastReader.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Tile.h"
#include "IO/Otbm/OtbmOpaqueData.h"
#include <cstring>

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
        if (cur < end)
          ++cur;
      } else if (b == kNodeStart) {
        ++depth;
      } else {
        if (--depth == 0)
          return true;
      }
    }
  }
  return false;
}

bool parseTileAreaSlice(const uint8_t *start, const uint8_t *end,
                        OtbmVersion otbm_ver,
                        const Domain::ItemDefinitionStore *client_data,
                        OtbmWorkerBatch &batch) {
  const uint8_t *cur = start;
  if (cur >= end || *cur != kNodeStart)
    return false;
  ++cur;

  FastPayload area = readNodePayload(cur, end, batch.scratch);
  uint8_t area_type = 0;
  uint16_t base_x = 0, base_y = 0;
  uint8_t base_z = 0;
  if (!area.readU8(area_type) ||
      area_type != static_cast<uint8_t>(OtbmNode::TileArea) ||
      !area.readU16(base_x) || !area.readU16(base_y) || !area.readU8(base_z)) {
    return false;
  }
  if (base_z > static_cast<uint8_t>(Domain::ChunkedMap::FLOOR_MAX)) {
    return true;
  }

  constexpr uint32_t KNOWN_FLAGS_MASK =
      static_cast<uint32_t>(Domain::TileFlag::ProtectionZone) |
      static_cast<uint32_t>(Domain::TileFlag::Deprecated) |
      static_cast<uint32_t>(Domain::TileFlag::NoPvp) |
      static_cast<uint32_t>(Domain::TileFlag::NoLogout) |
      static_cast<uint32_t>(Domain::TileFlag::PvpZone) |
      static_cast<uint32_t>(Domain::TileFlag::Refresh);

  while (cur < end && *cur == kNodeStart) {
    ++cur;
    FastPayload tp = readNodePayload(cur, end, batch.scratch);

    uint8_t tile_type = 0;
    uint8_t x_off = 0, y_off = 0;
    if (!tp.readU8(tile_type) ||
        (tile_type != static_cast<uint8_t>(OtbmNode::Tile) &&
         tile_type != static_cast<uint8_t>(OtbmNode::HouseTile)) ||
        !tp.readU8(x_off) || !tp.readU8(y_off)) {
      if (!skipRestOfNode(cur, end))
        return false;
      continue;
    }

    const int32_t wx = static_cast<int32_t>(base_x) + static_cast<int32_t>(x_off);
    const int32_t wy = static_cast<int32_t>(base_y) + static_cast<int32_t>(y_off);
    const Domain::Position pos(wx, wy, static_cast<int16_t>(base_z));

    uint32_t house_id = 0;
    const bool is_house_tile =
        (tile_type == static_cast<uint8_t>(OtbmNode::HouseTile));
    if (is_house_tile) {
      if (!tp.readU32(house_id)) {
        if (!skipRestOfNode(cur, end))
          return false;
        continue;
      }
    }

    Domain::Chunk *chunk =
        batch.getOrCreateChunk(wx >> 5, wy >> 5, static_cast<int16_t>(base_z));
    Domain::Tile *tile = chunk->emplaceTile(wx & 31, wy & 31, pos, false);
    if (!tile) {
      if (!skipRestOfNode(cur, end))
        return false;
      continue;
    }

    if (is_house_tile) {
      tile->setHouseId(house_id);
      batch.house_tiles.emplace_back(house_id, pos);
    }

    bool ground_set = false;
    bool done_attrs = false;
    uint8_t attr = 0;
    while (!done_attrs && tp.readU8(attr)) {
      switch (attr) {
      case static_cast<uint8_t>(OtbmAttribute::TileFlags): {
        uint32_t flags = 0;
        if (tp.readU32(flags)) {
          tile->setFlags(flags);
          const uint32_t unknown = flags & ~KNOWN_FLAGS_MASK;
          if (unknown != 0) {
            auto *opaque = tile->getOpaqueData();
            if (!opaque) {
              auto o = std::make_unique<InvalidZoneState>();
              opaque = o.get();
              tile->setOpaqueData(std::move(o));
            }
            opaque->unknownMapFlags = unknown;
          }
        }
        break;
      }
      case static_cast<uint8_t>(OtbmAttribute::Item): {
        if (!ground_set) {
          uint16_t server_id = 0;
          if (tp.readU16(server_id)) {
            const Domain::ItemType *type =
                client_data ? client_data->getItemTypeByServerId(server_id)
                            : nullptr;
            uint16_t subtype = 1;
            bool ok = true;
            if (otbm_ver == OtbmVersion::V1 &&
                (!type || type->isStackable() || type->isSplash() ||
                 type->isFluidContainer())) {
              uint8_t c = 0;
              ok = tp.readU8(c);
              subtype = c;
            }
            if (ok) {
              tile->emplaceGround(server_id, type, subtype, false);
              ground_set = true;
              batch.item_count++;
            }
          }
        } else {
          auto item = parseItemHeader(tp, otbm_ver, client_data);
          if (item) {
            batch.item_count++;
            tile->addItem(std::move(item));
          }
        }
        break;
      }
      default: {
        const size_t rem = tp.remaining();
        auto *opaque = tile->getOpaqueData();
        if (!opaque) {
          auto o = std::make_unique<InvalidZoneState>();
          opaque = o.get();
          tile->setOpaqueData(std::move(o));
        }
        OpaqueTileAttribute oa;
        oa.attributeId = attr;
        oa.rawBytes.resize(rem);
        if (rem > 0)
          tp.readRaw(oa.rawBytes.data(), rem);
        opaque->opaqueAttributes.push_back(std::move(oa));
        done_attrs = true;
        break;
      }
      }
    }

    while (cur < end && *cur == kNodeStart) {
      ++cur;
      FastPayload child = readNodePayload(cur, end, batch.scratch);
      uint8_t child_type = 0;
      if (!child.readU8(child_type)) {
        if (!skipRestOfNode(cur, end))
          return false;
        continue;
      }

      if (child_type == static_cast<uint8_t>(OtbmNode::Item)) {
        if (!ground_set && !tile->hasGround()) {
          uint16_t server_id = 0;
          if (child.readU16(server_id)) {
            const Domain::ItemType *type =
                client_data ? client_data->getItemTypeByServerId(server_id)
                            : nullptr;
            uint16_t subtype = 1;
            bool ok = true;
            if (otbm_ver == OtbmVersion::V1 &&
                (!type || type->isStackable() || type->isSplash() ||
                 type->isFluidContainer())) {
              uint8_t c = 0;
              ok = child.readU8(c);
              subtype = c;
            }
            if (ok) {
              tile->emplaceGround(server_id, type, subtype, false);
              Domain::Item *g = tile->getGround();
              parseItemAttributes(child, *g, client_data);
              if (cur < end && *cur == kNodeStart) {
                parseContainerChildren(cur, end, *g, otbm_ver, client_data,
                                       batch.scratch, 0);
              }
              ground_set = true;
              batch.item_count++;
            }
          }
        } else {
          auto item = parseItemHeader(child, otbm_ver, client_data);
          if (item) {
            parseItemAttributes(child, *item, client_data);
            if (cur < end && *cur == kNodeStart) {
              parseContainerChildren(cur, end, *item, otbm_ver, client_data,
                                     batch.scratch, 0);
            }
            batch.item_count++;
            tile->addItemDirect(std::move(item));
          }
        }
      } else if (child_type == static_cast<uint8_t>(OtbmNode::TileZone)) {
        const size_t rem = child.remaining();
        bool valid_zone = false;
        if (rem >= sizeof(uint16_t)) {
          uint16_t zcount = 0;
          std::memcpy(&zcount, child.data + child.pos, sizeof(uint16_t));
          if (rem ==
              sizeof(uint16_t) + static_cast<size_t>(zcount) * sizeof(uint16_t)) {
            for (uint16_t i = 0; i < zcount; ++i) {
              uint16_t zid = 0;
              std::memcpy(&zid,
                          child.data + child.pos + sizeof(uint16_t) +
                              i * sizeof(uint16_t),
                          sizeof(uint16_t));
              tile->addZoneId(zid);
            }
            valid_zone = true;
          }
        }
        if (!valid_zone) {
          auto *opaque = tile->getOpaqueData();
          if (!opaque) {
            auto o = std::make_unique<InvalidZoneState>();
            opaque = o.get();
            tile->setOpaqueData(std::move(o));
          }
          OpaqueChildNode ocn;
          ocn.nodeType = child_type;
          ocn.rawBytes.resize(rem);
          if (rem > 0)
            child.readRaw(ocn.rawBytes.data(), rem);
          opaque->opaqueChildNodes.push_back(std::move(ocn));
        }
      } else {
        const size_t rem = child.remaining();
        auto *opaque = tile->getOpaqueData();
        if (!opaque) {
          auto o = std::make_unique<InvalidZoneState>();
          opaque = o.get();
          tile->setOpaqueData(std::move(o));
        }
        OpaqueChildNode ocn;
        ocn.nodeType = child_type;
        ocn.rawBytes.resize(rem);
        if (rem > 0)
          child.readRaw(ocn.rawBytes.data(), rem);
        opaque->opaqueChildNodes.push_back(std::move(ocn));
      }

      if (!skipRestOfNode(cur, end))
        return false;
    }

    if (!skipRestOfNode(cur, end))
      return false;

    batch.tile_count++;
  }

  return true;
}

} // namespace MapEditor::IO::OtbmFastDetail
