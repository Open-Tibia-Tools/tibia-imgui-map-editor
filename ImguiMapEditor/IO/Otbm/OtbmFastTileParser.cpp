#include "OtbmFastReader.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Tile.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include "IO/Otbm/OtbmTileItemPlacement.h"
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::IO::OtbmFastDetail {
namespace {

constexpr uint8_t kNodeStart = 0xFE;
constexpr uint8_t kNodeEnd = 0xFF;
constexpr int32_t kMaxWorldCoord = 65535;

void applyOtbmTileItemPlacement(Domain::Tile &tile, OtbmItemSlot slot,
                                std::unique_ptr<Domain::Item> item) {
  if (!item) {
    return;
  }

  const bool has_ground = tile.hasGround();
  const Domain::Item *ground = tile.getGround();
  const bool ground_invalid = has_ground && ground->isInvalidOtbmItem();
  const Domain::ItemType *ground_type =
      has_ground ? ground->getType() : nullptr;
  const Domain::ItemType *item_type = item->getType();

  const OtbmTileItemAction action = DecideOtbmTileItemPlacement(
      slot, has_ground, tile.getItemCount() > 0,
      has_ground && ground->isComplex(), ground_invalid,
      has_ground ? ground->getServerId() : 0u,
      (has_ground && !ground_invalid && ground_type)
          ? ground_type->border_base_ground_id
          : 0u,
      item_type && item_type->isGround(), item_type && item_type->isBorder(),
      item_type ? item_type->border_base_ground_id : 0u);

  if (action == OtbmTileItemAction::PlaceAsGround) {
    tile.setGround(std::move(item));
  } else {
    tile.addItemDirect(std::move(item));
  }
}

void pushOpaqueRemainingAttr(FastPayload &tp, uint8_t attr, Domain::Tile &tile,
                             std::vector<std::string> &warnings,
                             const std::string &reason) {
  const size_t rem = tp.remaining();
  Domain::OpaqueTileAttribute oa;
  oa.attributeId = attr;
  oa.rawBytes.resize(rem);
  if (rem > 0) {
    std::memcpy(oa.rawBytes.data(), tp.data + tp.pos, rem);
    tp.pos = tp.size;
  }
  ensureTileOpaqueData(tile).opaqueAttributes.push_back(std::move(oa));
  appendOtbmWarning(warnings, reason + " at " + formatTilePos(tile.getPosition()));
}

bool parseInlineItemAttr(FastPayload &tp, size_t attr_start_pos, uint8_t attr,
                         OtbmVersion otbm_ver,
                         const Domain::ItemDefinitionStore *client_data,
                         Domain::Tile &tile,
                         std::vector<std::string> &warnings) {
  uint16_t server_id = 0;
  if (!tp.readU16(server_id)) {
    Domain::OpaqueTileAttribute oa;
    oa.attributeId = attr;
    ensureTileOpaqueData(tile).opaqueAttributes.push_back(std::move(oa));
    appendOtbmWarning(warnings, "Truncated OTBM_ATTR_ITEM at " +
                                    formatTilePos(tile.getPosition()));
    return false;
  }

  const Domain::ItemType *type =
      client_data ? client_data->getItemTypeByServerId(server_id) : nullptr;
  uint16_t subtype = 1;
  if (otbm_ver == OtbmVersion::V1 && type != nullptr &&
      (type->isStackable() || type->isSplash() || type->isFluidContainer())) {
    uint8_t c = 0;
    if (!tp.readU8(c)) {
      const size_t raw_len = tp.pos - (attr_start_pos + 1);
      Domain::OpaqueTileAttribute oa;
      oa.attributeId = attr;
      oa.rawBytes.resize(raw_len);
      if (raw_len > 0) {
        std::memcpy(oa.rawBytes.data(), tp.data + attr_start_pos + 1, raw_len);
      }
      ensureTileOpaqueData(tile).opaqueAttributes.push_back(std::move(oa));
      appendOtbmWarning(warnings, "Truncated V1 inline OTBM_ATTR_ITEM count at " +
                                      formatTilePos(tile.getPosition()));
      return false;
    }
    subtype = c;
  }

  auto item = std::make_unique<Domain::Item>(server_id, subtype);
  if (type) {
    item->setType(type);
    item->setClientId(type->client_id);
    applyOtbmTileItemPlacement(tile, OtbmItemSlot::TileAttribute,
                               std::move(item));
    return true;
  }

  const size_t raw_start = attr_start_pos + 1;
  const size_t raw_len = tp.pos - raw_start;
  std::vector<uint8_t> raw_inline(tp.data + raw_start,
                                  tp.data + raw_start + raw_len);
  const bool treat_as_ground = !tile.hasGround() && tile.getItemCount() == 0;
  item->setInvalidOtbmData(Domain::InvalidOtbmItemData{
      treat_as_ground ? Domain::InvalidOtbmItemKind::MissingGround
                      : Domain::InvalidOtbmItemKind::MissingItem,
      std::move(raw_inline), std::nullopt});
  if (treat_as_ground) {
    tile.setGround(std::move(item));
  } else {
    tile.addItemDirect(std::move(item));
  }
  return true;
}

bool wrapInvalidItemChild(const uint8_t *item_node_start, const uint8_t *&cur,
                          const uint8_t *end, uint32_t server_id,
                          Domain::Tile &tile, std::vector<uint8_t> &scratch,
                          std::string &error) {
  Domain::OpaqueChildNode raw_node;
  if (!captureOpaqueNodeFromStart(item_node_start, end, scratch, raw_node,
                                  &cur)) {
    error = "Truncated OTBM_ITEM node at " + formatTilePos(tile.getPosition());
    return false;
  }
  auto placeholder = std::make_unique<Domain::Item>(server_id);
  placeholder->setInvalidOtbmData(Domain::InvalidOtbmItemData{
      Domain::InvalidOtbmItemKind::MissingItem, {}, std::move(raw_node)});
  tile.addItemDirect(std::move(placeholder));
  return true;
}

bool parseTileItemChild(const uint8_t *item_node_start, const uint8_t *&cur,
                        const uint8_t *end, FastPayload &child,
                        OtbmVersion otbm_ver,
                        const Domain::ItemDefinitionStore *client_data,
                        Domain::Tile &tile, std::vector<uint8_t> &scratch,
                        std::vector<std::string> &warnings,
                        std::string &error) {
  auto item = parseItemHeader(child, otbm_ver, client_data);
  if (!item) {
    Domain::OpaqueChildNode raw_node;
    if (!captureOpaqueNodeFromStart(item_node_start, end, scratch, raw_node,
                                    &cur)) {
      error =
          "Truncated OTBM_ITEM header at " + formatTilePos(tile.getPosition());
      return false;
    }
    appendOtbmWarning(warnings, "Truncated OTBM_ITEM header at " +
                                    formatTilePos(tile.getPosition()));
    ensureTileOpaqueData(tile).opaqueChildNodes.push_back(std::move(raw_node));
    return true;
  }

  const uint32_t initial_id = item->getServerId();
  if (!parseItemAttributes(child, *item, client_data, warnings)) {
    return wrapInvalidItemChild(item_node_start, cur, end, initial_id, tile,
                                scratch, error);
  }

  const uint32_t resolved_id = item->getServerId();
  if (item->getType() == nullptr) {
    Domain::OpaqueChildNode raw_node;
    if (!captureOpaqueNodeFromStart(item_node_start, end, scratch, raw_node,
                                    &cur)) {
      error =
          "Truncated OTBM_ITEM node at " + formatTilePos(tile.getPosition());
      return false;
    }
    item->setInvalidOtbmData(Domain::InvalidOtbmItemData{
        Domain::InvalidOtbmItemKind::MissingItem, {}, std::move(raw_node)});
    tile.addItemDirect(std::move(item));
    return true;
  }

  if (cur < end && *cur == kNodeStart) {
    if (!parseContainerChildren(cur, end, *item, otbm_ver, client_data, scratch,
                                warnings, 0)) {
      return wrapInvalidItemChild(item_node_start, cur, end, resolved_id, tile,
                                  scratch, error);
    }
  }
  if (cur >= end || *cur != kNodeEnd) {
    error = "Missing closing byte or stray byte in OTBM_ITEM at " +
            formatTilePos(tile.getPosition());
    return false;
  }
  ++cur;

  applyOtbmTileItemPlacement(tile, OtbmItemSlot::ChildNode, std::move(item));
  return true;
}

bool parseTileZoneChild(const uint8_t *child_node_start, const uint8_t *&cur,
                        const uint8_t *end, FastPayload &child,
                        OtbmVersion otbm_ver, Domain::Tile &tile,
                        std::vector<uint8_t> &scratch,
                        std::vector<std::string> &warnings,
                        std::string &error) {
  const bool has_subchildren = (cur < end && *cur == kNodeStart);
  const size_t rem = child.remaining();
  if (otbm_ver == OtbmVersion::V5 && !has_subchildren &&
      rem >= sizeof(uint16_t)) {
    uint16_t zcount = 0;
    std::memcpy(&zcount, child.data + child.pos, sizeof(uint16_t));
    if (rem ==
        sizeof(uint16_t) + static_cast<size_t>(zcount) * sizeof(uint16_t)) {
      for (uint16_t i = 0; i < zcount; ++i) {
        uint16_t zid = 0;
        std::memcpy(&zid,
                    child.data + child.pos + sizeof(uint16_t) +
                        static_cast<size_t>(i) * sizeof(uint16_t),
                    sizeof(uint16_t));
        if (zid == 0) {
          appendOtbmWarning(warnings, "Rejected zone ID 0 at " +
                                          formatTilePos(tile.getPosition()));
        } else {
          tile.addZoneId(zid);
        }
      }
      if (cur >= end || *cur != kNodeEnd) {
        error = "Missing closing byte or stray byte in OTBM_TILE_ZONE at " +
                formatTilePos(tile.getPosition());
        return false;
      }
      ++cur;
      return true;
    }
  }

  Domain::OpaqueChildNode ocn;
  if (!captureOpaqueNodeFromStart(child_node_start, end, scratch, ocn, &cur)) {
    error = "Truncated OTBM_TILE_ZONE node at " +
            formatTilePos(tile.getPosition());
    return false;
  }
  ensureTileOpaqueData(tile).opaqueChildNodes.push_back(std::move(ocn));
  return true;
}

} // namespace

bool parseTileAreaSlice(const uint8_t *start, const uint8_t *end,
                        OtbmVersion otbm_ver,
                        const Domain::ItemDefinitionStore *client_data,
                        OtbmWorkerBatch &batch) {
  const uint8_t *cur = start;
  if (cur >= end || *cur != kNodeStart) {
    batch.error = "Invalid TileArea start byte";
    return false;
  }
  ++cur;

  FastPayload area = readNodePayload(cur, end, batch.scratch);
  uint8_t area_type = 0;
  uint16_t base_x = 0, base_y = 0;
  uint8_t base_z = 0;
  if (!area.readU8(area_type) ||
      area_type != static_cast<uint8_t>(OtbmNode::TileArea) ||
      !area.readU16(base_x) || !area.readU16(base_y) || !area.readU8(base_z)) {
    batch.error = "Truncated or invalid OTBM_TILE_AREA header";
    return false;
  }
  if (base_z > static_cast<uint8_t>(Domain::ChunkedMap::FLOOR_MAX)) {
    appendOtbmWarning(batch.warnings, "Rejected OTBM_TILE_AREA at z=" +
                                          std::to_string(base_z) + " (> 15)");
    return true;
  }

  while (cur < end && *cur == kNodeStart) {
    ++cur;
    FastPayload tp = readNodePayload(cur, end, batch.scratch);

    uint8_t tile_type = 0;
    uint8_t x_off = 0, y_off = 0;
    if (!tp.readU8(tile_type) ||
        (tile_type != static_cast<uint8_t>(OtbmNode::Tile) &&
         tile_type != static_cast<uint8_t>(OtbmNode::HouseTile)) ||
        !tp.readU8(x_off) || !tp.readU8(y_off)) {
      appendOtbmWarning(batch.warnings,
                        "Skipped malformed or unknown child node " +
                            std::to_string(tile_type) + " inside TileArea");
      if (!skipRestOfNode(cur, end)) {
        batch.error = "Truncated child node inside OTBM_TILE_AREA";
        return false;
      }
      continue;
    }

    const int32_t wx =
        static_cast<int32_t>(base_x) + static_cast<int32_t>(x_off);
    const int32_t wy =
        static_cast<int32_t>(base_y) + static_cast<int32_t>(y_off);
    if (wx > kMaxWorldCoord || wy > kMaxWorldCoord) {
      appendOtbmWarning(batch.warnings, "Rejected out-of-bounds tile at " +
                                            std::to_string(wx) + ":" +
                                            std::to_string(wy) + ":" +
                                            std::to_string(base_z));
      if (!skipRestOfNode(cur, end)) {
        batch.error = "Truncated out-of-bounds tile node";
        return false;
      }
      continue;
    }

    const Domain::Position pos(wx, wy, static_cast<int16_t>(base_z));
    uint32_t house_id = 0;
    if (tile_type == static_cast<uint8_t>(OtbmNode::HouseTile)) {
      if (!tp.readU32(house_id)) {
        appendOtbmWarning(batch.warnings, "Truncated house_id on HouseTile at " +
                                              formatTilePos(pos) +
                                              "; treating as non-house tile");
        house_id = 0;
      } else if (house_id == 0) {
        appendOtbmWarning(batch.warnings, "HouseTile with house_id 0 at " +
                                              formatTilePos(pos) +
                                              "; treating as non-house tile");
      }
    }

    Domain::Chunk *chunk =
        batch.getOrCreateChunk(wx >> 5, wy >> 5, static_cast<int16_t>(base_z));
    const int lx = wx & 31;
    const int ly = wy & 31;
    Domain::Tile *tile = chunk->getTileUnsafe(lx, ly);
    bool slot_was_created = false;
    if (tile) {
      if (tile->hasSerializableContent()) {
        appendOtbmWarning(batch.warnings,
                          "Duplicate tile at " + formatTilePos(pos) +
                              " ignored (first-non-empty-wins)");
        if (!skipRestOfNode(cur, end)) {
          batch.error = "Truncated duplicate tile node";
          return false;
        }
        continue;
      }
      *tile = Domain::Tile(pos);
      tile->setParentChunk(chunk);
    } else {
      tile = chunk->emplaceTile(lx, ly, pos, false);
      if (!tile) {
        batch.error = "Failed to allocate tile at " + formatTilePos(pos);
        return false;
      }
      slot_was_created = true;
    }

    if (house_id != 0) {
      tile->setHouseId(house_id);
      batch.house_tiles.emplace_back(house_id, pos);
    }

    bool done_attrs = false;
    uint8_t attr = 0;
    while (!done_attrs && tp.pos < tp.size) {
      const size_t attr_start_pos = tp.pos;
      if (!tp.readU8(attr)) {
        break;
      }
      switch (static_cast<OtbmAttribute>(attr)) {
      case OtbmAttribute::TileFlags: {
        uint32_t flags = 0;
        if (!tp.readU32(flags)) {
          appendOtbmWarning(batch.warnings,
                            "Truncated OTBM_ATTR_TILE_FLAGS at " +
                                formatTilePos(pos));
          done_attrs = true;
          break;
        }
        tile->orMapFlags(flags);
        break;
      }
      case OtbmAttribute::Item: {
        if (!parseInlineItemAttr(tp, attr_start_pos, attr, otbm_ver,
                                 client_data, *tile, batch.warnings)) {
          done_attrs = true;
        }
        break;
      }
      default: {
        pushOpaqueRemainingAttr(tp, attr, *tile, batch.warnings,
                                "Unknown tile attribute " +
                                    std::to_string(attr));
        done_attrs = true;
        break;
      }
      }
    }

    while (cur < end && *cur == kNodeStart) {
      const uint8_t *child_node_start = cur;
      ++cur;
      FastPayload child = readNodePayload(cur, end, batch.scratch);
      uint8_t child_type = 0;
      if (!child.readU8(child_type)) {
        batch.error = "Empty or truncated tile child node at " +
                      formatTilePos(pos);
        return false;
      }

      if (child_type == static_cast<uint8_t>(OtbmNode::Item)) {
        if (!parseTileItemChild(child_node_start, cur, end, child, otbm_ver,
                                client_data, *tile, batch.scratch,
                                batch.warnings, batch.error)) {
          return false;
        }
      } else if (child_type == static_cast<uint8_t>(OtbmNode::TileZone)) {
        if (!parseTileZoneChild(child_node_start, cur, end, child, otbm_ver,
                                *tile, batch.scratch, batch.warnings,
                                batch.error)) {
          return false;
        }
      } else {
        Domain::OpaqueChildNode ocn;
        if (!captureOpaqueNodeFromStart(child_node_start, end, batch.scratch,
                                        ocn, &cur)) {
          batch.error = "Truncated unknown tile child node at " +
                        formatTilePos(pos);
          return false;
        }
        ensureTileOpaqueData(*tile).opaqueChildNodes.push_back(std::move(ocn));
      }
    }

    if (cur >= end || *cur != kNodeEnd) {
      batch.error = "Missing closing byte or stray byte in tile node at " +
                    formatTilePos(pos);
      return false;
    }
    ++cur;

    if (slot_was_created) {
      batch.tile_count++;
    }
    batch.item_count += countItemsOnTile(*tile);
  }

  if (cur >= end || *cur != kNodeEnd) {
    batch.error = "Missing closing byte or stray byte in OTBM_TILE_AREA node";
    return false;
  }
  ++cur;
  return true;
}

} // namespace MapEditor::IO::OtbmFastDetail
