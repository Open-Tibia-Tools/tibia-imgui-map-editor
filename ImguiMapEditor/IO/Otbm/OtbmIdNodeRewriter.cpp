#include "IO/Otbm/OtbmIdNodeRewriter.h"

#include "Domain/FluidColorMap.h"
#include "Domain/ItemDefinitionStore.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmFastMetaParser.h"
#include "IO/Otbm/OtbmFastReader.h"
#include "IO/Otbm/OtbmItemAttrCodec.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SidecarPathUtils.h"
#include "IO/Zones/IZoneCodec.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::IO {
namespace {

constexpr int kMaxConvertDepth = 512;
constexpr uint8_t kNodeStart = 0xFE;
constexpr uint8_t kNodeEnd = 0xFF;

struct DeferredInlineItem {
  uint16_t item_id = 0;
  uint8_t v1_count = 0;
};

const Domain::ItemType *lookupInputItemType(uint32_t id,
                                            const OtbmIdConvertContext &ctx) {
  if (id == 0 || !ctx.client_data) {
    return nullptr;
  }
  return ctx.direction == ConversionDirection::ServerToClient
             ? ctx.client_data->getItemTypeByServerId(id)
             : ctx.client_data->getItemTypeByClientId(id);
}

uint32_t convertId(uint32_t id, OtbmIdConvertContext &ctx) {
  if (id == 0 || !ctx.client_data) {
    return id;
  }
  if (ctx.direction == ConversionDirection::ServerToClient) {
    if (const auto *t = ctx.client_data->getItemTypeByServerId(id);
        t && t->client_id > 0) {
      ctx.items_converted++;
      return t->client_id;
    }
  } else if (const auto *t = ctx.client_data->getItemTypeByClientId(id);
             t && t->server_id > 0) {
    ctx.items_converted++;
    if (ctx.ambiguous_client_ids.contains(id)) {
      ctx.ambiguous_client_to_server_count++;
    }
    return t->server_id;
  }
  ctx.items_skipped++;
  return id;
}

Domain::FluidMapping
resolveSourceFluidMapping(const OtbmIdConvertContext &ctx) noexcept {
  return (ctx.direction == ConversionDirection::ServerToClient)
             ? Domain::FluidMapping::Tfs
             : Domain::FluidMapping::Canary;
}

Domain::FluidMapping
resolveTargetFluidMapping(const OtbmIdConvertContext &ctx) noexcept {
  if (ctx.target_rules.has_value()) {
    return ctx.target_rules->fluid_mapping;
  }
  return (ctx.direction == ConversionDirection::ServerToClient)
             ? Domain::FluidMapping::Canary
             : Domain::FluidMapping::Tfs;
}

uint8_t translateFluidByte(uint8_t raw_val, const Domain::ItemType *type,
                           OtbmIdConvertContext &ctx) noexcept {
  const bool is_fluid = type && (type->isFluidContainer() || type->isSplash());
  const Domain::FluidMapping src = resolveSourceFluidMapping(ctx);
  const Domain::FluidMapping dst = resolveTargetFluidMapping(ctx);
  if (!is_fluid || src == dst || raw_val == Domain::LIQUID_NONE) {
    return raw_val;
  }
  const uint16_t translated = Domain::translateFluidId(raw_val, src, dst);
  if (translated != raw_val) {
    ++ctx.remapped_fluid_items;
    if (translated == Domain::LIQUID_NONE) {
      ++ctx.dropped_unmapped_fluids;
    }
  }
  return static_cast<uint8_t>(translated);
}

bool needsV1InlineCount(uint32_t id, const OtbmIdConvertContext &ctx) {
  if (ctx.otbm_version != static_cast<uint32_t>(OtbmVersion::V1)) {
    return false;
  }
  const auto *t = lookupInputItemType(id, ctx);
  return t && (t->isStackable() || t->isSplash() || t->isFluidContainer());
}

void copyRemaining(const FastPayload &payload, NodeFileWriteHandle &writer) {
  if (const size_t rem = payload.remaining(); rem > 0u) {
    writer.writeRAW(payload.data + payload.pos, rem);
  }
}

void reportByteProgress(const uint8_t *cur, OtbmIdConvertContext &ctx) {
  if (!ctx.progress || !ctx.stream_start || ctx.stream_size == 0u ||
      cur < ctx.stream_start) {
    return;
  }
  const size_t offset = static_cast<size_t>(cur - ctx.stream_start);
  const int pct =
      10 + static_cast<int>((85.0 * static_cast<double>(std::min(offset, ctx.stream_size))) /
                            static_cast<double>(ctx.stream_size));
  if (pct != ctx.last_reported_percent) {
    ctx.last_reported_percent = pct;
    ctx.progress(std::clamp(pct, 10, 95), "Converting item IDs...");
  }
}

void processItemNode(FastPayload &payload, NodeFileWriteHandle &writer,
                     OtbmIdConvertContext &ctx) {
  uint16_t item_id = 0;
  if (!payload.readU16(item_id)) {
    return;
  }

  uint8_t v1_count = 0;
  const bool has_v1_count = (item_id != 0) && needsV1InlineCount(item_id, ctx);
  if (has_v1_count && !payload.readU8(v1_count)) {
    ctx.error = "Truncated V1 inline item count in item node";
    return;
  }

  const std::span<const uint8_t> raw_span(payload.data + payload.pos,
                                          payload.remaining());

  if (item_id == 0) {
    ctx.items_skipped++;
    writer.writeU16(0);
    if (!raw_span.empty()) {
      writer.writeRAW(raw_span.data(), raw_span.size());
    }
    return;
  }

  const Domain::ItemType *input_type = lookupInputItemType(item_id, ctx);
  const uint32_t new_id = convertId(item_id, ctx);
  if (new_id > 0xFFFFu) {
    ctx.error = "Converted item ID " + std::to_string(new_id) +
                " exceeds 65535 (OTBM u16 item ID limit)";
    return;
  }
  writer.writeU16(static_cast<uint16_t>(new_id));
  if (has_v1_count) {
    const uint8_t out_v1_count = translateFluidByte(v1_count, input_type, ctx);
    if (ctx.output_otbm_version == static_cast<uint32_t>(OtbmVersion::V1)) {
      writer.writeU8(out_v1_count);
    } else {
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Count));
      writer.writeU8(out_v1_count);
    }
  }
  if (!raw_span.empty()) {
    const OtbmItemAttrCodec::RawItemAttrFilterOptions filter_opts{
        .target_rules = ctx.target_rules ? &*ctx.target_rules : nullptr,
        .is_fluid_or_splash =
            input_type &&
            (input_type->isFluidContainer() || input_type->isSplash()),
        .is_stackable = input_type && input_type->isStackable(),
        .source_fluid_mapping = resolveSourceFluidMapping(ctx),
        .target_fluid_mapping = resolveTargetFluidMapping(ctx),
    };
    const auto filtered =
        OtbmItemAttrCodec::filterRawItemAttributes(raw_span, filter_opts);
    if (!filtered.ok) {
      ctx.error = filtered.error;
      return;
    }
    ctx.stripped_item_attrs += filtered.stripped_attrs;
    ctx.remapped_fluid_items += filtered.remapped_fluids;
    ctx.dropped_unmapped_fluids += filtered.dropped_unmapped_fluids;
    if (!filtered.filtered_bytes.empty()) {
      writer.writeRAW(filtered.filtered_bytes.data(),
                      filtered.filtered_bytes.size());
    }
  }
}

bool forwardTileFlagCodecTrailingBytes(uint32_t &flags, FastPayload &payload,
                                       const Domain::Position &pos,
                                       std::vector<uint8_t> &out_trailing,
                                       OtbmIdConvertContext &ctx) {
  out_trailing.clear();
  uint32_t handled_mask = 0u;
  std::vector<OtbmFastDetail::DecodedTileFlagCodec> decoded;
  if (!OtbmFastDetail::decodeTileFlagCodecTrailings(
          flags, payload, pos, ctx.zone_codecs, ctx.input_rules, handled_mask,
          decoded, ctx.warnings)) {
    ctx.error = "Truncated zone trailing bytes in TileFlags attribute";
    return false;
  }

  for (const auto &entry : decoded) {
    const bool keep_for_target =
        !ctx.target_rules.has_value() ||
        entry.codec->allowsTileFlagBy(*ctx.target_rules);
    if (keep_for_target) {
      if (!entry.raw_trailing.empty()) {
        out_trailing.insert(out_trailing.end(), entry.raw_trailing.begin(),
                            entry.raw_trailing.end());
      }
    } else {
      flags &= ~entry.mask;
      ctx.stripped_tfs_zone_flags++;
    }
  }
  return true;
}

void processTileNode(FastPayload &payload, uint8_t node_type,
                     NodeFileWriteHandle &writer, OtbmIdConvertContext &ctx,
                     std::vector<DeferredInlineItem> &deferred_items) {
  uint8_t x_off = 0, y_off = 0;
  if (!payload.readU8(x_off) || !payload.readU8(y_off)) {
    return;
  }
  writer.writeU8(x_off);
  writer.writeU8(y_off);

  if (node_type == static_cast<uint8_t>(OtbmNode::HouseTile)) {
    uint32_t house_id = 0;
    if (!payload.readU32(house_id)) {
      return;
    }
    writer.writeU32(house_id);
  }

  const Domain::Position tile_pos(
      ctx.current_area_base.x + static_cast<int32_t>(x_off),
      ctx.current_area_base.y + static_cast<int32_t>(y_off),
      ctx.current_area_base.z);

  std::vector<uint8_t> flag_trailing;
  uint8_t raw_attr = 0;
  while (payload.readU8(raw_attr)) {
    const auto attr = static_cast<OtbmAttribute>(raw_attr);
    if (attr == OtbmAttribute::TileFlags) {
      uint32_t flags = 0;
      if (!payload.readU32(flags)) {
        ctx.error = "Truncated TileFlags attribute in tile node";
        return;
      }
      if (!forwardTileFlagCodecTrailingBytes(flags, payload, tile_pos,
                                             flag_trailing, ctx)) {
        return;
      }
      writer.writeU8(raw_attr);
      writer.writeU32(flags);
      if (!flag_trailing.empty()) {
        writer.writeRAW(flag_trailing.data(), flag_trailing.size());
      }
    } else if (attr == OtbmAttribute::Item) {
      uint16_t item_id = 0;
      if (!payload.readU16(item_id)) {
        ctx.error = "Truncated inline Item attribute in tile node";
        return;
      }
      uint8_t v1_count = 0;
      const bool has_v1_count = needsV1InlineCount(item_id, ctx);
      if (has_v1_count && !payload.readU8(v1_count)) {
        ctx.error = "Truncated V1 inline item count in tile node";
        return;
      }
      const uint32_t new_id = convertId(item_id, ctx);
      if (new_id > 0xFFFFu) {
        ctx.error = "Converted inline item ID " + std::to_string(new_id) +
                    " exceeds 65535 (OTBM u16 item ID limit)";
        return;
      }
      if (has_v1_count &&
          ctx.output_otbm_version != static_cast<uint32_t>(OtbmVersion::V1)) {
        const uint8_t out_v1_count =
            translateFluidByte(v1_count, lookupInputItemType(item_id, ctx), ctx);
        deferred_items.push_back(
            DeferredInlineItem{static_cast<uint16_t>(new_id), out_v1_count});
      } else {
        writer.writeU8(raw_attr);
        writer.writeU16(static_cast<uint16_t>(new_id));
        if (has_v1_count) {
          writer.writeU8(translateFluidByte(
              v1_count, lookupInputItemType(item_id, ctx), ctx));
        }
      }
    } else {
      if (ctx.target_rules.has_value() &&
          ctx.target_rules->tile_attr_mode ==
              Domain::TileAttrParserMode::SinglePassStrict) {
        ++ctx.stripped_tile_attrs;
      } else {
        writer.writeU8(raw_attr);
        copyRemaining(payload, writer);
      }
      break;
    }
  }
}

void processMapDataNode(FastPayload &payload, NodeFileWriteHandle &writer,
                        OtbmIdConvertContext &ctx) {
  uint8_t raw_attr = 0;
  bool wrote_any = false;
  while (payload.readU8(raw_attr)) {
    const auto attr = static_cast<OtbmAttribute>(raw_attr);
    if (attr == OtbmAttribute::Description || attr == OtbmAttribute::ExtFile ||
        attr == OtbmAttribute::ExtSpawnFile ||
        attr == OtbmAttribute::ExtHouseFile ||
        attr == OtbmAttribute::ExtSpawnNpcFile ||
        attr == OtbmAttribute::ExtZoneFile) {
      uint16_t len = 0;
      if (!payload.readU16(len) || len > payload.remaining()) {
        ctx.error = "Truncated MapData string attribute";
        return;
      }
      const uint8_t *str_ptr = payload.data + payload.pos;
      payload.pos += len;
      const std::string_view str_view(reinterpret_cast<const char *>(str_ptr),
                                      len);

      if (attr == OtbmAttribute::ExtSpawnNpcFile &&
          isSafeSidecarPath(str_view)) {
        ctx.input_facts.has_ext_spawn_npc_file = true;
        ctx.input_facts.has_explicit_split_spawn = true;
      } else if (attr == OtbmAttribute::ExtZoneFile &&
                 isSafeSidecarPath(str_view)) {
        ctx.input_facts.has_ext_zone_file = true;
      }

      if (ctx.target_rules.has_value()) {
        if (attr == OtbmAttribute::ExtSpawnNpcFile &&
            !ctx.target_rules->allow_ext_spawn_npc_23) {
          ctx.warnings.push_back(
              "Stripped OTBM_ATTR_EXT_SPAWN_NPC_FILE (23) for target server family.");
          continue;
        }
        if (attr == OtbmAttribute::ExtZoneFile &&
            !ctx.target_rules->allow_ext_zone_file_24) {
          ctx.warnings.push_back(
              "Stripped OTBM_ATTR_EXT_ZONE_FILE (24) for target server family.");
          continue;
        }
      }

      writer.writeU8(raw_attr);
      writer.writeU16(len);
      if (len > 0u) {
        writer.writeRAW(str_ptr, len);
      }
      wrote_any = true;
    } else {
      writer.writeU8(raw_attr);
      copyRemaining(payload, writer);
      wrote_any = true;
      break;
    }
  }

  ctx.input_rules = OtbmFastDetail::resolveInputFormatRules(ctx.input_facts);

  if (!wrote_any && ctx.target_rules.has_value() &&
      ctx.target_rules->require_non_empty_map_data) {
    writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Description));
    writer.writeU16(0u);
  }
}

void processRootHeader(FastPayload &payload, NodeFileWriteHandle &writer,
                       OtbmIdConvertContext &ctx) {
  uint32_t raw_version = 0;
  uint16_t width = 0, height = 0;
  uint32_t items_major = 0, items_minor = 0;
  if (!payload.readU32(raw_version) || !payload.readU16(width) ||
      !payload.readU16(height) || !payload.readU32(items_major) ||
      !payload.readU32(items_minor)) {
    ctx.error = "Truncated OTBM root header";
    return;
  }

  ctx.otbm_version = raw_version;
  ctx.output_otbm_version = raw_version;
  ctx.root_version_parsed = true;

  ctx.input_facts = Domain::OtbmHeaderFacts{
      .otbm_version = Domain::otbmVersionFromRaw(raw_version),
      .items_major = items_major,
      .items_minor = items_minor,
      .has_parsed_header = true,
      .is_compressed = ctx.input_is_gzip,
      .is_sec = false,
  };
  ctx.input_rules = OtbmFastDetail::resolveInputFormatRules(ctx.input_facts);

  uint32_t out_major = items_major;
  uint32_t out_minor = items_minor;
  if (ctx.target.has_value()) {
    ctx.output_otbm_version =
        Domain::toRawOtbmVersion(ctx.target->profile.otbm_version);
    if (ctx.target->items_major > 0u || ctx.target->items_minor > 0u) {
      out_major = ctx.target->items_major;
      out_minor = ctx.target->items_minor;
    }
  }
  if (ctx.target_rules.has_value()) {
    const auto out_v = Domain::otbmVersionFromRaw(ctx.output_otbm_version);
    if (!ctx.target_rules->supportsOtbmVersion(out_v)) {
      ctx.output_otbm_version =
          Domain::toRawOtbmVersion(ctx.target_rules->default_otbm_version);
    }
    if (!ctx.target_rules->validateHeaderItems(
            out_major, out_minor,
            Domain::otbmVersionFromRaw(ctx.output_otbm_version))) {
      out_major = ctx.target_rules->default_items_major;
      out_minor = ctx.target_rules->default_items_minor;
    }
  }

  writer.writeU32(ctx.output_otbm_version);
  writer.writeU16(width);
  writer.writeU16(height);
  writer.writeU32(out_major);
  writer.writeU32(out_minor);
  copyRemaining(payload, writer);
}

} // namespace

void rewriteOtbmNodeTree(const uint8_t *&cur, const uint8_t *end,
                         NodeFileWriteHandle &writer,
                         OtbmIdConvertContext &ctx, int depth) {
  if (!ctx.error.empty()) {
    return;
  }
  ++ctx.nodes_visited;
  if ((depth <= 2 || (ctx.nodes_visited & 0xFFu) == 0u)) {
    if (ctx.is_cancelled && ctx.is_cancelled()) {
      ctx.cancelled = true;
      ctx.error = "Conversion cancelled";
      return;
    }
    reportByteProgress(cur, ctx);
  }
  if (depth >= kMaxConvertDepth) {
    ctx.error = "OTBM node nesting depth exceeded maximum (512)";
    return;
  }
  if (cur >= end || *cur != kNodeStart) {
    ctx.error = "Truncated or malformed OTBM input stream";
    return;
  }
  ++cur;

  FastPayload payload = OtbmFastDetail::readNodePayload(cur, end, ctx.scratch);
  if (cur >= end) {
    ctx.error = "Truncated or malformed OTBM input stream";
    return;
  }

  uint8_t node_type = 0;
  if (!payload.readU8(node_type)) {
    ctx.error = "Empty or truncated OTBM node";
    return;
  }

  if (node_type == static_cast<uint8_t>(OtbmNode::TileZone) &&
      ctx.target_rules.has_value() &&
      !ctx.target_rules->allow_canary_tile_zone_19) {
    ctx.stripped_zone_nodes++;
    if (!OtbmFastDetail::skipRestOfNode(cur, end)) {
      ctx.error = "Truncated OTBM_TILE_ZONE node";
    }
    return;
  }

  if (node_type == static_cast<uint8_t>(OtbmNode::Waypoints)) {
    ctx.saw_waypoints_node = true;
  }

  std::vector<DeferredInlineItem> deferred_items;
  writer.startNode(node_type);
  if (depth == 0 && isOtbmRootNodeType(node_type) && !ctx.root_version_parsed) {
    processRootHeader(payload, writer, ctx);
  } else if (node_type == static_cast<uint8_t>(OtbmNode::MapData)) {
    processMapDataNode(payload, writer, ctx);
  } else if (node_type == static_cast<uint8_t>(OtbmNode::TileArea)) {
    uint16_t bx = 0, by = 0;
    uint8_t bz = 0;
    if (payload.readU16(bx) && payload.readU16(by) && payload.readU8(bz)) {
      ctx.current_area_base =
          Domain::Position(bx, by, static_cast<int16_t>(bz));
      writer.writeU16(bx);
      writer.writeU16(by);
      writer.writeU8(bz);
    }
    copyRemaining(payload, writer);
  } else if (node_type == static_cast<uint8_t>(OtbmNode::Item)) {
    processItemNode(payload, writer, ctx);
  } else if (node_type == static_cast<uint8_t>(OtbmNode::Tile) ||
             node_type == static_cast<uint8_t>(OtbmNode::HouseTile)) {
    processTileNode(payload, node_type, writer, ctx, deferred_items);
  } else {
    copyRemaining(payload, writer);
  }

  if (ctx.error.empty()) {
    for (const auto &di : deferred_items) {
      writer.startNode(static_cast<uint8_t>(OtbmNode::Item));
      writer.writeU16(di.item_id);
      writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Count));
      writer.writeU8(di.v1_count);
      writer.endNode();
    }
    while (cur < end && *cur == kNodeStart) {
      rewriteOtbmNodeTree(cur, end, writer, ctx, depth + 1);
      if (!ctx.error.empty()) {
        break;
      }
    }
    if (ctx.error.empty()) {
      if (cur >= end || *cur != kNodeEnd) {
        ctx.error = "Truncated or malformed OTBM input stream";
      } else {
        ++cur;
      }
    }
    if (ctx.error.empty() &&
        node_type == static_cast<uint8_t>(OtbmNode::MapData) &&
        !ctx.saw_waypoints_node && ctx.target_rules.has_value() &&
        (ctx.output_otbm_version >= static_cast<uint32_t>(OtbmVersion::V3) ||
         Domain::isProtobufServerFamily(ctx.target_rules->server_family)) &&
        ctx.target_rules->require_waypoints_node_on_v3_plus) {
      writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoints));
      writer.endNode();
      ctx.saw_waypoints_node = true;
    }
  }
  writer.endNode();
}

} // namespace MapEditor::IO
