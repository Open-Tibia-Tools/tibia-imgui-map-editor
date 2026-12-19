#include "OtbmWriterInternal.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cstdint>
#include <string>

namespace MapEditor::IO::OtbmWriterDetail {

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
            spdlog::warn("OTBM preserved node depth exceeded max ({}), stopping recursion", kMaxContainerDepth);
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
    uint32_t items_minor_version,
    uint32_t client_version,
    ConversionContext& ctx
) {
    if (!tile.hasSerializableContent()) {
        return false;
    }

    if (!isValidOtbmPosition(pos)) {
        ctx.skipped_out_of_range_tiles++;
        if (ctx.skipped_out_of_range_tiles == 1) {
            spdlog::warn("OTBM tile at ({},{},{}) is out of valid range, skipping", pos.x, pos.y, pos.z);
        }
        return false;
    }

    const uint8_t local_x = static_cast<uint8_t>(pos.x & 0xFF);
    const uint8_t local_y = static_cast<uint8_t>(pos.y & 0xFF);
    const bool is_house_tile = tile.getHouseId() > 0;

    if (is_house_tile) {
        writer.startNode(static_cast<uint8_t>(OtbmNode::HouseTile));
        writer.writeU8(local_x);
        writer.writeU8(local_y);
        writer.writeU32(tile.getHouseId());
    } else {
        writer.startNode(static_cast<uint8_t>(OtbmNode::Tile));
        writer.writeU8(local_x);
        writer.writeU8(local_y);
    }

    // Tile flags — map bits 0..5 only (never editor bits 8+) plus preserved unknown flags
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
        flags |= opaque->unknownMapFlags;
    }

    if (flags != 0) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::TileFlags));
        writer.writeU32(flags);
    }

    // Unknown tile attributes preserved verbatim (before ground/children)
    if (opaque) {
        for (const auto& oa : opaque->opaqueAttributes) {
            writer.writeU8(oa.attributeId);
            if (!oa.rawBytes.empty()) {
                writer.writeRAW(oa.rawBytes.data(), oa.rawBytes.size());
            }
        }
    }

    // Ground item: inline attributes must precede child nodes in OTBM wire format
    bool defer_ground_node = false;
    const Domain::Item* ground = tile.hasGround() ? tile.getGround() : nullptr;
    if (ground) {
        const auto* invalid = ground->getInvalidOtbmData();
        if (invalid && invalid->hasRawInlineBytes()) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
            writer.writeRAW(invalid->rawInlineBytes.data(), invalid->rawInlineBytes.size());
            items_written++;
        } else if (invalid && invalid->hasRawNode()) {
            defer_ground_node = true;
        } else {
            const uint32_t ground_id = convertItemId(ground->getServerId(), ctx);
            const auto* gtype = ground->getType();
            const bool v1_needs_inline_count =
                (version == OtbmVersion::V1) && gtype &&
                (gtype->isStackable() || gtype->isSplash() || gtype->isFluidContainer());
            if (ground->isComplex() || ground_id > 0xFFFF || v1_needs_inline_count) {
                defer_ground_node = true;
            } else {
                writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
                writer.writeU16(static_cast<uint16_t>(ground_id));
                items_written++;
            }
        }
    }

    // Any unresolved inline item bytes stored in items_ also belong before child nodes
    for (const auto& item : tile.getItems()) {
        if (!item) continue;
        const auto* invalid = item->getInvalidOtbmData();
        if (invalid && invalid->hasRawInlineBytes()) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
            writer.writeRAW(invalid->rawInlineBytes.data(), invalid->rawInlineBytes.size());
            items_written++;
        }
    }

    // Child item nodes
    if (defer_ground_node && ground) {
        writeItem(writer, ground, version, items_minor_version, client_version, ctx, 0);
        items_written++;
    }

    for (const auto& item : tile.getItems()) {
        if (!item) continue;
        const auto* invalid = item->getInvalidOtbmData();
        if (invalid && invalid->hasRawInlineBytes()) {
            continue;
        }
        writeItem(writer, item.get(), version, items_minor_version, client_version, ctx, 0);
        items_written++;
    }

    // Unknown child node trees preserved recursively
    if (opaque) {
        for (const auto& ocn : opaque->opaqueChildNodes) {
            writePreservedNode(writer, ocn, 0, ctx);
        }
    }

    // OTBM 5 TileZone child node (node 19)
    const auto& zone_ids = tile.getZoneIds();
    if (!zone_ids.empty()) {
        if (version == OtbmVersion::V5) {
            std::vector<uint16_t> valid_zones;
            valid_zones.reserve(zone_ids.size());
            for (uint16_t zid : zone_ids) {
                if (zid != 0) {
                    valid_zones.push_back(zid);
                }
            }
            if (!valid_zones.empty()) {
                if (valid_zones.size() > 0xFFFF) {
                    ctx.truncated_zone_tiles++;
                    if (ctx.truncated_zone_tiles == 1) {
                        spdlog::warn("OTBM tile ({},{},{}) has {} zones; truncating to 65535",
                                     pos.x, pos.y, pos.z, valid_zones.size());
                    }
                    valid_zones.resize(0xFFFF);
                }
                writer.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
                writer.writeU16(static_cast<uint16_t>(valid_zones.size()));
                for (uint16_t zid : valid_zones) {
                    writer.writeU16(zid);
                }
                writer.endNode();
            }
        } else {
            ctx.non_v5_zone_tiles++;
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
    if (ctx.non_v4_ext_ids > 0) {
        warnings.push_back(std::to_string(ctx.non_v4_ext_ids) +
                           " item(s) had ID > 65535 on a non-V4 OTBM target and were written as ID 0.");
    }
    if (ctx.non_v5_zone_tiles > 0) {
        warnings.push_back("Omitted OTBM 5 zone assignments from " +
                           std::to_string(ctx.non_v5_zone_tiles) +
                           " tile(s) because the target OTBM version is < V5.");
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
    if (ctx.oversized_item_strings > 0) {
        warnings.push_back("Omitted " + std::to_string(ctx.oversized_item_strings) +
                           " native item text/description attribute(s) exceeding 65535 bytes.");
    }
    if (ctx.invalid_generic_attrs > 0) {
        warnings.push_back("Skipped " + std::to_string(ctx.invalid_generic_attrs) +
                           " generic attribute(s) exceeding OTBM wire limits.");
    }
    if (ctx.omitted_legacy_charges > 0) {
        warnings.push_back("Omitted " + std::to_string(ctx.omitted_legacy_charges) +
                           " charge value(s) exceeding 255 for a pre-8.20 OTBM target.");
    }
}

} // namespace MapEditor::IO::OtbmWriterDetail
