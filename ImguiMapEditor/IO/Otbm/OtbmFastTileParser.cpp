#include "OtbmFastReader.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Tile.h"
#include "IO/Otbm/OtbmFastOpaqueParser.h"
#include "IO/Otbm/OtbmTileItemPlacement.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace MapEditor::IO::OtbmFastDetail {
namespace {

constexpr uint8_t kNodeStart = 0xFE;
constexpr uint8_t kNodeEnd = 0xFF;
constexpr int32_t kMaxWorldCoord = 65535;

void syncOptionalBorderAfterGroundReplace(
    Domain::Tile &tile, const Domain::ItemType *new_ground_type,
    bool had_opt) noexcept {
  if (new_ground_type && new_ground_type->isOptionalBorder()) {
    tile.setOptionalBorder(true);
    return;
  }
  if (!had_opt) {
    return;
  }
  bool still_opt = false;
  for (const auto &stacked : tile.getItems()) {
    if (stacked && stacked->getType() &&
        stacked->getType()->isOptionalBorder()) {
      still_opt = true;
      break;
    }
  }
  tile.setOptionalBorder(still_opt);
}

void applyOtbmTileItemPlacement(Domain::Tile &tile, OtbmItemSlot slot,
                                std::unique_ptr<Domain::Item> item,
                                bool last_ground_wins_always,
                                std::vector<std::string> &warnings) {
  if (!item) {
    return;
  }

  const bool has_ground = tile.hasGround();
  const Domain::Item *ground = tile.getGround();
  const bool ground_invalid = has_ground && ground->isInvalidOtbmItem();
  const Domain::ItemType *ground_type =
      has_ground ? ground->getType() : nullptr;
  const Domain::ItemType *item_type = item->getType();

  // Check both client OTB/DAT isBorder() and XML-bound isRegisteredBorder():
  // on real 7.40-13.30 Tibia.dat/items.otb assets, ITEM_GROUP_GROUND borders
  // (e.g. earth 364, sand, banuta) never carry client AlwaysOnBottom+topOrder=1.
  // Without isRegisteredBorder(), legacy base+border (101+364) healing is dead
  // on real clients, spamming ReplaceGround warnings on plain tiles and
  // silently dropping border 364 on HOUSETILE or propped tiles under TFS.
  const bool is_border_item =
      item_type && (item_type->isBorder() || item_type->isRegisteredBorder());

  const OtbmTileItemAction action = DecideOtbmTileItemPlacement({
      .slot = slot,
      .tile_has_ground = has_ground,
      .tile_has_items = tile.getItemCount() > 0,
      .tile_ground_is_complex = has_ground && ground->isComplex(),
      .tile_ground_is_invalid = ground_invalid,
      .tile_ground_id = has_ground ? ground->getServerId() : 0u,
      .tile_ground_base_id =
          (has_ground && !ground_invalid && ground_type)
              ? ground_type->border_base_ground_id
              : uint16_t{0u},
      .is_ground_tile = item_type && item_type->isGround(),
      .is_border = is_border_item,
      .border_base_ground_id =
          item_type ? item_type->border_base_ground_id : uint16_t{0u},
      .last_ground_wins_always = last_ground_wins_always,
      .is_house_tile = tile.getHouseId() > 0u,
  });

  switch (action) {
  case OtbmTileItemAction::PlaceAsGround: {
    const bool had_opt = tile.hasOptionalBorder();
    tile.setGround(std::move(item));
    syncOptionalBorderAfterGroundReplace(tile, item_type, had_opt);
    break;
  }
  case OtbmTileItemAction::ReplaceGround: {
    appendOtbmWarning(
        warnings, "Replaced duplicate ground item " +
                      std::to_string(ground ? ground->getServerId() : 0u) +
                      " with " + std::to_string(item->getServerId()) + " at " +
                      formatTilePos(tile.getPosition()));
    const bool had_opt = tile.hasOptionalBorder();
    tile.setGround(std::move(item));
    syncOptionalBorderAfterGroundReplace(tile, item_type, had_opt);
    break;
  }
  case OtbmTileItemAction::DropDuplicateGround:
    appendOtbmWarning(warnings, "Dropped duplicate ground item " +
                                    std::to_string(item->getServerId()) +
                                    " at " + formatTilePos(tile.getPosition()));
    break;
  case OtbmTileItemAction::InsertIntoTileItems: {
    const bool is_opt = item_type && item_type->isOptionalBorder();
    tile.addStackedItem(std::move(item));
    if (is_opt) {
      tile.setOptionalBorder(true);
    }
    break;
  }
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
                         bool last_ground_wins_always, Domain::Tile &tile,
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
  // Empty fluid containers / splashes default to LIQUID_NONE (0).
  uint16_t subtype = (type && (type->isFluidContainer() || type->isSplash()))
                         ? Domain::LIQUID_NONE
                         : uint16_t{1};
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

  if (type && type->isGround() && !tile.hasGround()) {
    tile.emplaceGround(server_id, type, subtype, /*mark_dirty=*/false);
    if (type->isOptionalBorder()) {
      tile.setOptionalBorder(true);
    }
    return true;
  }

  auto item = std::make_unique<Domain::Item>(server_id, subtype);
  if (type) {
    item->setType(type);
    item->setClientId(type->client_id);
    applyOtbmTileItemPlacement(tile, OtbmItemSlot::TileAttribute,
                               std::move(item), last_ground_wins_always,
                               warnings);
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
                        const Domain::EffectiveFormatRules &rules,
                        bool last_ground_wins_always, Domain::Tile &tile,
                        std::vector<uint8_t> &scratch,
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
  if (!parseItemAttributes(child, *item, client_data, rules, warnings)) {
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
    if (!parseContainerChildren(cur, end, *item, otbm_ver, client_data, rules,
                                scratch, warnings, 0)) {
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

  applyOtbmTileItemPlacement(tile, OtbmItemSlot::ChildNode, std::move(item),
                             last_ground_wins_always, warnings);
  return true;
}

bool decodeTileFlagCodecs(uint32_t flags, FastPayload &tp,
                          const Domain::Position &pos, Domain::Tile &tile,
                          const ZoneCodecRegistry *zone_codecs,
                          const Domain::EffectiveFormatRules &rules,
                          OtbmWorkerBatch &batch) {
  uint32_t handled_mask = 0u;
  std::vector<DecodedTileFlagCodec> decoded;
  if (!decodeTileFlagCodecTrailings(flags, tp, pos, zone_codecs, rules,
                                    handled_mask, decoded, batch.warnings)) {
    tile.orMapFlags(flags & ~handled_mask);
    return false;
  }

  tile.orMapFlags(flags & ~handled_mask);
  for (auto &entry : decoded) {
    if (!entry.zone_ids.empty()) {
      batch.positions_with_zones.insert(pos);
      batch.flag_zone_tiles[pos].push_back(RawFlagZoneEntry{
          std::string(entry.codec->systemId()), std::move(entry.zone_ids)});
    }
  }
  return true;
}

void clearPriorTileBatchData(OtbmWorkerBatch &batch, const Domain::Tile &prev,
                             const Domain::Position &pos) {
  const size_t prev_items = countItemsOnTile(prev);
  batch.item_count =
      (batch.item_count >= prev_items) ? (batch.item_count - prev_items) : 0u;
  if (prev.hasOptionalBorder() && batch.optional_border_tiles > 0u) {
    --batch.optional_border_tiles;
  }
  if (const auto it = batch.house_tile_index.find(pos);
      it != batch.house_tile_index.end()) {
    batch.house_tiles[it->second].first = 0u;
    batch.house_tile_index.erase(it);
  }
  if (batch.positions_with_zones.erase(pos) > 0u) {
    batch.canary_zone_tiles.erase(pos);
    batch.flag_zone_tiles.erase(pos);
    batch.custom_zone_nodes.erase(pos);
  }
}

void parseTileAttributes(FastPayload &tp, OtbmVersion otbm_ver,
                         const Domain::Position &pos,
                         const Domain::ItemDefinitionStore *client_data,
                         const ZoneCodecRegistry *zone_codecs,
                         const Domain::EffectiveFormatRules &rules,
                         bool last_ground_wins_always, Domain::Tile &tile,
                         OtbmWorkerBatch &batch) {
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
      if (!decodeTileFlagCodecs(flags, tp, pos, tile, zone_codecs, rules,
                                batch)) {
        done_attrs = true;
      }
      break;
    }
    case OtbmAttribute::Item: {
      if (!parseInlineItemAttr(tp, attr_start_pos, attr, otbm_ver, client_data,
                               last_ground_wins_always, tile, batch.warnings)) {
        done_attrs = true;
      }
      break;
    }
    default: {
      pushOpaqueRemainingAttr(tp, attr, tile, batch.warnings,
                              "Unknown tile attribute " + std::to_string(attr));
      done_attrs = true;
      break;
    }
    }
  }
}

bool parseTileChildren(const uint8_t *&cur, const uint8_t *end,
                       OtbmVersion otbm_ver, const Domain::Position &pos,
                       const Domain::ItemDefinitionStore *client_data,
                       const ZoneCodecRegistry *zone_codecs,
                       const Domain::EffectiveFormatRules &rules,
                       bool last_ground_wins_always, Domain::Tile &tile,
                       OtbmWorkerBatch &batch) {
  while (cur < end && *cur == kNodeStart) {
    const uint8_t *child_node_start = cur;
    ++cur;
    FastPayload child = readNodePayload(cur, end, batch.scratch);
    uint8_t child_type = 0;
    if (!child.readU8(child_type)) {
      batch.error =
          "Empty or truncated tile child node at " + formatTilePos(pos);
      return false;
    }

    if (child_type == static_cast<uint8_t>(OtbmNode::Item)) {
      if (!parseTileItemChild(child_node_start, cur, end, child, otbm_ver,
                              client_data, rules, last_ground_wins_always, tile,
                              batch.scratch, batch.warnings, batch.error)) {
        return false;
      }
    } else if (child_type == static_cast<uint8_t>(OtbmNode::TileZone)) {
      if (!parseTileZoneChild(child_node_start, cur, end, child, tile,
                              batch.scratch, batch)) {
        return false;
      }
    } else if (const IZoneCodec *custom_codec =
                   zone_codecs ? zone_codecs->findByOtbmTileNode(child_type)
                               : nullptr;
               custom_codec && cur < end && *cur == kNodeEnd) {
      std::vector<uint8_t> payload(child.data + child.pos,
                                   child.data + child.size);
      batch.positions_with_zones.insert(pos);
      batch.custom_zone_nodes[pos].push_back(RawCustomZoneEntry{
          std::string(custom_codec->systemId()), child_type,
          std::move(payload)});
      ++cur;
    } else {
      Domain::OpaqueChildNode ocn;
      if (!captureOpaqueNodeFromStart(child_node_start, end, batch.scratch, ocn,
                                      &cur)) {
        batch.error =
            "Truncated unknown tile child node at " + formatTilePos(pos);
        return false;
      }
      ensureTileOpaqueData(tile).opaqueChildNodes.push_back(std::move(ocn));
    }
  }
  return true;
}

} // namespace

bool decodeTileFlagCodecTrailings(
    uint32_t flags, FastPayload &tp, const Domain::Position &pos,
    const ZoneCodecRegistry *zone_codecs,
    const Domain::EffectiveFormatRules &rules, uint32_t &out_handled_mask,
    std::vector<DecodedTileFlagCodec> &out_decoded,
    std::vector<std::string> &warnings) {
  out_handled_mask = 0u;
  out_decoded.clear();
  if (!zone_codecs) {
    return true;
  }

  struct FlagCodecEntry {
    uint32_t mask = 0;
    const IZoneCodec *codec = nullptr;
  };
  std::vector<FlagCodecEntry> matched;
  for (const auto &codec_ptr : zone_codecs->all()) {
    if (!codec_ptr || !codec_ptr->allowsTileFlagBy(rules)) {
      continue;
    }
    const uint32_t mask = codec_ptr->handledTileFlagMask();
    if (mask != 0u && (flags & mask) != 0u) {
      out_handled_mask |= mask;
      matched.push_back(FlagCodecEntry{mask, codec_ptr.get()});
    }
  }
  if (matched.empty()) {
    return true;
  }

  std::sort(matched.begin(), matched.end(),
            [](const FlagCodecEntry &a, const FlagCodecEntry &b) {
              return std::countr_zero(a.mask) < std::countr_zero(b.mask);
            });

  const std::span<const uint8_t> payload_span(tp.data, tp.size);
  out_decoded.reserve(matched.size());
  for (const auto &entry : matched) {
    const size_t trail_start = tp.pos;
    DecodedTileFlagCodec decoded;
    decoded.codec = entry.codec;
    decoded.mask = entry.mask;
    if (!entry.codec->readOtbmTileFlagTrailingBytes(
            flags, payload_span, tp.pos, pos, decoded.zone_ids, warnings)) {
      return false;
    }
    if (tp.pos > trail_start) {
      decoded.raw_trailing = std::span<const uint8_t>(
          tp.data + trail_start, tp.pos - trail_start);
    }
    out_decoded.push_back(std::move(decoded));
  }
  return true;
}

bool parseTileAreaSlice(const uint8_t *start, const uint8_t *end,
                        OtbmVersion otbm_ver,
                        const Domain::ItemDefinitionStore *client_data,
                        const ZoneCodecRegistry *zone_codecs,
                        const Domain::EffectiveFormatRules &rules,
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

  const bool last_ground_wins_always = Domain::hasFlag(
      rules.stack_quirks, Domain::StackOrderQuirks::LastGroundWinsAlways);
  const bool last_duplicate_tile_wins = Domain::hasFlag(
      rules.stack_quirks, Domain::StackOrderQuirks::LastDuplicateTileWins);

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
        appendOtbmWarning(
            batch.warnings,
            "HouseTile with house_id 0 at " + formatTilePos(pos) +
                "; treating as non-house tile (servers may create phantom house 0)");
      }
    }

    Domain::Chunk *chunk =
        batch.getOrCreateChunk(wx >> 5, wy >> 5, static_cast<int16_t>(base_z));
    const int lx = wx & 31;
    const int ly = wy & 31;
    Domain::Tile *tile = chunk->getTileUnsafe(lx, ly);
    bool slot_was_created = false;
    if (tile) {
      const bool existing_has_content =
          tile->hasOtbmContent() || batch.positions_with_zones.contains(pos);
      if (existing_has_content && !last_duplicate_tile_wins) {
        appendOtbmWarning(batch.warnings,
                          "Duplicate tile at " + formatTilePos(pos) +
                              " ignored (first-non-empty-wins)");
        if (!skipRestOfNode(cur, end)) {
          batch.error = "Truncated duplicate tile node";
          return false;
        }
        continue;
      }
      if (existing_has_content) {
        appendOtbmWarning(batch.warnings,
                          "Duplicate tile at " + formatTilePos(pos) +
                              " overwritten (last-tile-wins)");
      }
      clearPriorTileBatchData(batch, *tile, pos);
      *tile = Domain::Tile(pos);
      tile->setParentChunk(chunk);
      tile->assignEntityEpoch(batch.allocateTileEpoch());
    } else {
      tile = chunk->emplaceTile(lx, ly, pos, false);
      if (!tile) {
        batch.error = "Failed to allocate tile at " + formatTilePos(pos);
        return false;
      }
      tile->assignEntityEpoch(batch.allocateTileEpoch());
      slot_was_created = true;
    }

    if (house_id != 0) {
      tile->setHouseId(house_id);
      batch.house_tile_index[pos] = batch.house_tiles.size();
      batch.house_tiles.emplace_back(house_id, pos);
    }

    parseTileAttributes(tp, otbm_ver, pos, client_data, zone_codecs, rules,
                        last_ground_wins_always, *tile, batch);

    if (!parseTileChildren(cur, end, otbm_ver, pos, client_data, zone_codecs,
                           rules, last_ground_wins_always, *tile, batch)) {
      return false;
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
    if (tile->hasOptionalBorder()) {
      batch.optional_border_tiles++;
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
