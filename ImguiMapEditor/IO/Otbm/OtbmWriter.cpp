#include "OtbmWriterInternal.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "IO/Zones/IZoneCodec.h"
#include <cstdint>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

namespace MapEditor::IO::OtbmWriterDetail {
namespace {

void writeTileFlags(
    NodeFileWriteHandle& writer,
    const Domain::Position& pos,
    const Domain::Tile& tile,
    bool strict_tile_mode,
    ConversionContext& ctx,
    bool& out_omitted_disallowed_zone
) {
    constexpr uint32_t kMapFlagsMask =
        static_cast<uint32_t>(Domain::TileFlag::ProtectionZone) |
        static_cast<uint32_t>(Domain::TileFlag::Deprecated) |
        static_cast<uint32_t>(Domain::TileFlag::NoPvp) |
        static_cast<uint32_t>(Domain::TileFlag::NoLogout) |
        static_cast<uint32_t>(Domain::TileFlag::PvpZone) |
        static_cast<uint32_t>(Domain::TileFlag::Refresh);
    uint32_t flags = static_cast<uint32_t>(tile.getFlags()) & kMapFlagsMask;

    const auto* opaque = tile.getOpaqueData();
    if (opaque && opaque->unknownMapFlags != 0) {
        if (strict_tile_mode) {
            ctx.diagnostics.dropped_tile_unknown_flags++;
        } else {
            flags |= opaque->unknownMapFlags;
        }
    }

    bool write_zone_flag_bytes = false;
    if (ctx.active_zone_codec && ctx.zone_store) {
        const uint32_t zmask =
            ctx.active_zone_codec->tileFlagMaskFor(pos, *ctx.zone_store);
        if (zmask != 0u) {
            if (!ctx.active_zone_codec->allowsTileFlagBy(ctx.rules)) {
                ctx.diagnostics.omitted_disallowed_zone_tiles++;
                out_omitted_disallowed_zone = true;
            } else {
                flags |= zmask;
                write_zone_flag_bytes = true;
            }
        }
    }

    if (flags != 0u) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::TileFlags));
        writer.writeU32(flags);
        if (write_zone_flag_bytes) {
            ctx.active_zone_codec->writeOtbmTileFlagTrailingBytes(
                writer, pos, *ctx.zone_store);
        }
    }
}

void writeTileInlineItems(
    NodeFileWriteHandle& writer,
    const Domain::Tile& tile,
    OtbmVersion version,
    bool strict_tile_mode,
    size_t& items_written,
    ConversionContext& ctx,
    bool& out_defer_ground_node,
    size_t& out_inline_prefix_count
) {
    bool wrote_inline_item = false;
    out_defer_ground_node = false;
    out_inline_prefix_count = 0;

    const Domain::Item* ground = tile.hasGround() ? tile.getGround() : nullptr;
    if (ground) {
        const auto* invalid = ground->getInvalidOtbmData();
        if (invalid && invalid->hasRawInlineBytes()) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
            writer.writeRAW(invalid->rawInlineBytes.data(), invalid->rawInlineBytes.size());
            wrote_inline_item = true;
            items_written++;
        } else if (invalid && invalid->hasRawNode()) {
            out_defer_ground_node = true;
        } else {
            const uint32_t ground_id = convertItemId(ground->getServerId(), ctx);
            const auto* gtype = ground->getType();
            const bool v1_needs_inline_count =
                (version == OtbmVersion::V1) && gtype &&
                (gtype->isStackable() || gtype->isSplash() || gtype->isFluidContainer());
            if (ground->isComplex() || ground_id > 0xFFFFu || v1_needs_inline_count) {
                out_defer_ground_node = true;
            } else {
                writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
                writer.writeU16(static_cast<uint16_t>(ground_id));
                wrote_inline_item = true;
                items_written++;
            }
        }
    }

    // Leading unresolved rawInlineBytes items: never hoist past earlier child items;
    // in SinglePassStrict (Canary), allow at most one OTBM_ATTR_ITEM per tile.
    const auto& tile_items = tile.getItems();
    if (!out_defer_ground_node) {
        for (const auto& item : tile_items) {
            if (!item) {
                out_inline_prefix_count++;
                continue;
            }
            const auto* invalid = item->getInvalidOtbmData();
            if (!invalid || !invalid->hasRawInlineBytes()) {
                break;
            }
            if (strict_tile_mode && wrote_inline_item) {
                break;
            }
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
            writer.writeRAW(invalid->rawInlineBytes.data(), invalid->rawInlineBytes.size());
            wrote_inline_item = true;
            items_written++;
            out_inline_prefix_count++;
        }
    }
}

void writeTileChildItemsAndOpaque(
    NodeFileWriteHandle& writer,
    const Domain::Tile& tile,
    OtbmVersion version,
    bool strict_tile_mode,
    bool defer_ground_node,
    size_t inline_prefix_count,
    size_t& items_written,
    ConversionContext& ctx
) {
    const auto* opaque = tile.getOpaqueData();

    // Preserved opaque tile attributes strictly after OTBM_ATTR_ITEM
    if (opaque && !opaque->opaqueAttributes.empty()) {
        if (strict_tile_mode) {
            ctx.diagnostics.dropped_tile_opaque_attrs += opaque->opaqueAttributes.size();
        } else {
            for (const auto& oa : opaque->opaqueAttributes) {
                writer.writeU8(oa.attributeId);
                if (!oa.rawBytes.empty()) {
                    writer.writeRAW(oa.rawBytes.data(), oa.rawBytes.size());
                }
            }
        }
    }

    // Child OTBM_ITEM (6) nodes
    if (defer_ground_node && tile.hasGround()) {
        writeItem(writer, tile.getGround(), version, ctx, 0);
        items_written++;
    }

    const auto& tile_items = tile.getItems();
    for (size_t i = inline_prefix_count; i < tile_items.size(); ++i) {
        const auto& item = tile_items[i];
        if (!item) {
            continue;
        }
        const auto* invalid = item->getInvalidOtbmData();
        if (invalid && invalid->hasRawInlineBytes()) {
            writer.startNode(static_cast<uint8_t>(OtbmNode::Item));
            writer.writeRAW(invalid->rawInlineBytes.data(), invalid->rawInlineBytes.size());
            writer.endNode();
            ctx.diagnostics.converted_extra_inline_items++;
            items_written++;
            continue;
        }
        writeItem(writer, item.get(), version, ctx, 0);
        items_written++;
    }

    // Preserved unknown child node trees (never re-emit malformed OTBM_TILE_ZONE;
    // SinglePassStrict Canary rejects unknown tile child nodes outright)
    if (opaque && !opaque->opaqueChildNodes.empty()) {
        for (const auto& ocn : opaque->opaqueChildNodes) {
            if (ocn.nodeType == static_cast<uint8_t>(OtbmNode::TileZone)) {
                ctx.diagnostics.dropped_malformed_tile_zones++;
                continue;
            }
            if (strict_tile_mode) {
                ctx.diagnostics.dropped_tile_opaque_attrs++;
                continue;
            }
            writePreservedNode(writer, ocn, 0, ctx);
        }
    }
}

} // namespace

uint32_t convertItemId(uint32_t original_id, ConversionContext& ctx) {
    if (ctx.mode == OtbmConversionMode::None || !ctx.client_data) {
        return original_id;
    }

    if (original_id == 0) {
        return 0;
    }

    if (ctx.mode == OtbmConversionMode::ToClient) {
        const auto* item_type = ctx.client_data->getItemTypeByServerId(original_id);
        if (item_type && item_type->client_id > 0) {
            ctx.items_converted++;
            return item_type->client_id;
        }
    } else if (ctx.mode == OtbmConversionMode::ToServer) {
        const auto* item_type = ctx.client_data->getItemTypeByClientId(original_id);
        if (item_type && item_type->server_id > 0) {
            ctx.items_converted++;
            return item_type->server_id;
        }
    }

    ctx.items_skipped++;
    return original_id;
}

void writePreservedNode(
    NodeFileWriteHandle& writer,
    const Domain::OpaqueChildNode& node,
    int depth,
    ConversionContext& ctx
) {
    if (depth >= kMaxContainerDepth) {
        ctx.container_depth_exceeded++;
        if (ctx.container_depth_exceeded == 1) {
            spdlog::warn("OTBM preserved node depth exceeded max ({}), stopping recursion",
                         kMaxContainerDepth);
        }
        return;
    }

    writer.startNode(node.nodeType);
    if (!node.rawBytes.empty()) {
        writer.writeRAW(node.rawBytes.data(), node.rawBytes.size());
    }
    for (const auto& child : node.children) {
        writePreservedNode(writer, child, depth + 1, ctx);
    }
    writer.endNode();
}

bool writeTile(
    NodeFileWriteHandle& writer,
    const Domain::Position& pos,
    const Domain::Tile& tile,
    size_t& items_written,
    OtbmVersion version,
    ConversionContext& ctx
) {
    const bool has_zone_data = ctx.zone_store && ctx.zone_store->hasDataAt(pos);
    if (!tile.hasOtbmContent() && !has_zone_data) {
        if (tile.hasSerializableContent()) {
            ctx.diagnostics.skipped_spawn_only_tiles++;
        }
        return false;
    }

    if (!isValidOtbmPosition(pos)) {
        ctx.skipped_out_of_range_tiles++;
        if (ctx.skipped_out_of_range_tiles == 1) {
            spdlog::warn("OTBM tile at ({},{},{}) is out of valid range, skipping",
                         pos.x, pos.y, pos.z);
        }
        return false;
    }

    const bool strict_tile_mode =
        (ctx.rules.tile_attr_mode == Domain::TileAttrParserMode::SinglePassStrict);
    const uint8_t local_x = static_cast<uint8_t>(pos.x & 0xFF);
    const uint8_t local_y = static_cast<uint8_t>(pos.y & 0xFF);

    if (tile.getHouseId() > 0) {
        writer.startNode(static_cast<uint8_t>(OtbmNode::HouseTile));
        writer.writeU8(local_x);
        writer.writeU8(local_y);
        writer.writeU32(tile.getHouseId());
    } else {
        writer.startNode(static_cast<uint8_t>(OtbmNode::Tile));
        writer.writeU8(local_x);
        writer.writeU8(local_y);
    }

    bool omitted_disallowed_zone = false;
    writeTileFlags(writer, pos, tile, strict_tile_mode, ctx, omitted_disallowed_zone);

    bool defer_ground_node = false;
    size_t inline_prefix_count = 0;
    writeTileInlineItems(writer, tile, version, strict_tile_mode, items_written,
                         ctx, defer_ground_node, inline_prefix_count);

    writeTileChildItemsAndOpaque(writer, tile, version, strict_tile_mode,
                                 defer_ground_node, inline_prefix_count,
                                 items_written, ctx);

    // Pluggable zone tile child node (e.g. Canary TileZone node 19)
    if (ctx.active_zone_codec && ctx.zone_store) {
        if (!ctx.active_zone_codec->isAllowedBy(ctx.rules)) {
            if (!omitted_disallowed_zone && ctx.zone_store->hasDataAt(pos)) {
                ctx.diagnostics.omitted_disallowed_zone_tiles++;
            }
        } else {
            ctx.active_zone_codec->writeOtbmTileExtension(
                writer, pos, tile, *ctx.zone_store, static_cast<uint32_t>(version),
                ctx.v1_zone_tiles, ctx.truncated_zone_tiles);
        }
    }

    writer.endNode();
    return true;
}

void emitSummaryWarnings(const ConversionContext& ctx, std::vector<std::string>& warnings) {
    if (ctx.skipped_out_of_range_tiles > 0) {
        warnings.push_back("Skipped " + std::to_string(ctx.skipped_out_of_range_tiles) +
                           " tile(s) outside valid OTBM coordinates [0..65535, 0..65535, 0..15].");
    }
    if (ctx.non_attrmap_ext_ids > 0) {
        warnings.push_back(std::to_string(ctx.non_attrmap_ext_ids) +
                           " item(s) had ID > 65535 on a target without AttributeMap (128) support and were written as ID 0.");
    }
    if (ctx.diagnostics.omitted_incompatible_item_attrs > 0) {
        warnings.push_back("Omitted " +
                           std::to_string(ctx.diagnostics.omitted_incompatible_item_attrs) +
                           " item attribute(s) unsupported by the target " +
                           std::string(Domain::serverFamilyDisplayName(ctx.rules.server_family)) +
                           " format profile.");
    }
    if (ctx.diagnostics.dropped_tile_opaque_attrs > 0) {
        warnings.push_back("Dropped " +
                           std::to_string(ctx.diagnostics.dropped_tile_opaque_attrs) +
                           " opaque tile attribute(s)/child node(s) incompatible with strict Canary/Crystal tile parsing.");
    }
    if (ctx.diagnostics.dropped_tile_unknown_flags > 0) {
        warnings.push_back("Dropped unknown map flags on " +
                           std::to_string(ctx.diagnostics.dropped_tile_unknown_flags) +
                           " tile(s) for strict Canary/Crystal compatibility.");
    }
    if (ctx.diagnostics.dropped_malformed_tile_zones > 0) {
        warnings.push_back("Dropped " +
                           std::to_string(ctx.diagnostics.dropped_malformed_tile_zones) +
                           " malformed OTBM_TILE_ZONE node(s) instead of re-emitting invalid zone bytes.");
    }
    if (ctx.diagnostics.converted_extra_inline_items > 0) {
        warnings.push_back("Converted " +
                           std::to_string(ctx.diagnostics.converted_extra_inline_items) +
                           " additional unresolved inline item(s) into child OTBM_ITEM node(s).");
    }
    if (ctx.diagnostics.omitted_disallowed_zone_tiles > 0) {
        warnings.push_back("Omitted zone assignments on " +
                           std::to_string(ctx.diagnostics.omitted_disallowed_zone_tiles) +
                           " tile(s) because the target " +
                           std::string(Domain::serverFamilyDisplayName(ctx.rules.server_family)) +
                           " server family fails to load those zone encodings.");
    }
    if (ctx.v1_zone_tiles > 0) {
        warnings.push_back("Wrote Canary TileZone assignments on " +
                           std::to_string(ctx.v1_zone_tiles) +
                           " tile(s) with OTBM V1; Canary/Crystal servers do not support OTBM V1.");
    }
    if (ctx.truncated_zone_tiles > 0) {
        warnings.push_back("Truncated zone lists to 65535 entries on " +
                           std::to_string(ctx.truncated_zone_tiles) + " tile(s).");
    }
    if (ctx.truncated_attr_maps > 0) {
        warnings.push_back("Truncated AttributeMap to 65535 entries on " +
                           std::to_string(ctx.truncated_attr_maps) + " item(s).");
    }
    if (ctx.container_depth_exceeded > 0) {
        warnings.push_back("Container/preserved-node nesting exceeded max depth 256 (" +
                           std::to_string(ctx.container_depth_exceeded) + " truncation(s)).");
    }
    if (ctx.skipped_out_of_range_teleports > 0) {
        warnings.push_back("Omitted " + std::to_string(ctx.skipped_out_of_range_teleports) +
                           " teleport destination(s) outside valid OTBM coordinates.");
    }
    if (ctx.depot_id_overflows > 0) {
        warnings.push_back("Omitted " + std::to_string(ctx.depot_id_overflows) +
                           " depot ID(s) exceeding 65535.");
    }
    if (ctx.depot_id_gt_255 > 0) {
        warnings.push_back(std::to_string(ctx.depot_id_gt_255) +
                           " depot ID(s) exceed 255 and may be rejected by older servers or RME.");
    }
    if (ctx.door_id_overflows > 0) {
        warnings.push_back("Omitted " + std::to_string(ctx.door_id_overflows) +
                           " house door ID(s) exceeding 255.");
    }
    if (ctx.clamped_u8_subtypes > 0) {
        warnings.push_back("Clamped " + std::to_string(ctx.clamped_u8_subtypes) +
                           " stackable/fluid subtype value(s) > 255 to 255 for OTBM u8 wire encoding.");
    }
    if (ctx.oversized_item_strings > 0) {
        warnings.push_back("Omitted " + std::to_string(ctx.oversized_item_strings) +
                           " native item text/description attribute(s) exceeding 65535 bytes.");
    }
    if (ctx.diagnostics.oversized_strings > ctx.oversized_item_strings &&
        ctx.rules.max_string_bytes < 0xFFFFu) {
        warnings.push_back(std::to_string(ctx.diagnostics.oversized_strings) +
                           " OTBM string(s) reached or exceeded the target server limit of " +
                           std::to_string(ctx.rules.max_string_bytes) +
                           " bytes and may fail to load on Canary/Crystal.");
    }
    if (ctx.diagnostics.non_utf8_0xfd_strings > 0) {
        warnings.push_back(std::to_string(ctx.diagnostics.non_utf8_0xfd_strings) +
                           " OTBM string(s) contained raw 0xFD..0xFF byte(s) which Canary/Crystal FileStream::getString() does not unescape.");
    }
    if (ctx.diagnostics.warnings_v1_inline_count > 0) {
        warnings.push_back("Wrote OTBM V1 inline count byte on " +
                           std::to_string(ctx.diagnostics.warnings_v1_inline_count) +
                           " item(s); TFS 8.0+ and Canary/Crystal live loaders do not read V1 inline counts.");
    }
    if (ctx.invalid_generic_attrs > 0) {
        warnings.push_back("Skipped " + std::to_string(ctx.invalid_generic_attrs) +
                           " generic attribute(s) exceeding OTBM wire limits.");
    }
    if (ctx.omitted_legacy_charges > 0) {
        warnings.push_back("Omitted " + std::to_string(ctx.omitted_legacy_charges) +
                           " charge value(s) unsupported by the target OTBM profile.");
    }
}

} // namespace MapEditor::IO::OtbmWriterDetail
