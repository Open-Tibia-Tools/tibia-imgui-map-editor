#include "OtbmWriterInternal.h"
#include "OtbmWriter.h"
#include "OtbmItemAttrCodec.h"
#include "../HouseXmlWriter.h"
#include "../NodeFileWriter.h"
#include "../SidecarPathUtils.h"
#include "../SpawnXmlWriter.h"
#include "../WaypointXmlWriter.h"
#include "../Zones/ZoneCodecRegistry.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <tuple>
#include <vector>

namespace MapEditor::IO {
using OtbmWriterDetail::ConversionContext;
using OtbmWriterDetail::emitSummaryWarnings;
using OtbmWriterDetail::isValidOtbmPosition;
using OtbmWriterDetail::writeTile;

namespace {

bool isCancelled(const OtbmWriteOptions& options) {
    return options.is_cancelled && options.is_cancelled();
}

void trackHeaderStringDiagnostics(
    const OtbmStringCheck& check,
    const char* label,
    size_t len,
    ConversionContext& ctx,
    std::vector<std::string>& warnings
) {
    if (check.exceeds_wire_u16) {
        ctx.diagnostics.oversized_strings++;
        const std::string msg = std::string("OTBM ") + label +
            " exceeds 65535 bytes (" + std::to_string(len) + "), omitting attribute";
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
    } else if (check.exceeds_server_limit) {
        ctx.diagnostics.oversized_strings++;
    }
    if (check.has_raw_0xfd_to_0xff) {
        ctx.diagnostics.non_utf8_0xfd_strings++;
    }
}

bool writeStringAttrIfValid(
    NodeFileWriteHandle& writer,
    OtbmAttribute attr,
    const std::string& value,
    const char* attr_name,
    ConversionContext& ctx,
    std::vector<std::string>& warnings
) {
    if (value.empty()) {
        return false;
    }
    const OtbmStringCheck check = OtbmItemAttrCodec::inspectOtbmString(value, ctx.rules);
    trackHeaderStringDiagnostics(check, attr_name, value.size(), ctx, warnings);
    if (check.exceeds_wire_u16) {
        return false;
    }
    writer.writeU8(static_cast<uint8_t>(attr));
    writer.writeString(value);
    return true;
}

bool writeSidecarAttr(
    NodeFileWriteHandle& writer,
    OtbmAttribute attr,
    const std::string& raw,
    const char* attr_name,
    ConversionContext& ctx,
    std::vector<std::string>& warnings
) {
    if (raw.empty()) {
        return false;
    }
    const std::string safe_rel = serializeSafeRelativeSidecar(raw);
    if (safe_rel.empty()) {
        const std::string msg = std::string("OTBM ") + attr_name +
            " path '" + raw + "' is not a safe relative path, omitting attribute";
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
        return false;
    }
    return writeStringAttrIfValid(writer, attr, safe_rel, attr_name, ctx, warnings);
}

std::string sanitizeMetadataName(
    const std::string& raw,
    const std::string& entity_label,
    ConversionContext& ctx,
    std::vector<std::string>& warnings
) {
    std::string sanitized = raw;
    const OtbmStringCheck check =
        OtbmItemAttrCodec::inspectOtbmString(sanitized, ctx.rules);
    if (check.exceeds_wire_u16) {
        ctx.diagnostics.oversized_strings++;
        const std::string msg = "OTBM " + entity_label +
            " name exceeds 65535 bytes (" + std::to_string(sanitized.size()) +
            "), truncating";
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
        sanitized.resize(0xFFFFu);
    } else if (check.exceeds_server_limit) {
        ctx.diagnostics.oversized_strings++;
    }
    if (check.has_raw_0xfd_to_0xff) {
        ctx.diagnostics.non_utf8_0xfd_strings++;
    }
    return sanitized;
}

void writeMapDataHeaderAttrs(
    NodeFileWriteHandle& writer,
    const std::filesystem::path& logical_path,
    const Domain::ChunkedMap& map,
    ConversionContext& ctx,
    OtbmWriteResult& result,
    const OtbmWriteOptions& options
) {
    bool wrote_any_map_attr = false;

    for (const auto& desc : map.getDescriptions()) {
        if (writeStringAttrIfValid(writer, OtbmAttribute::Description, desc,
                                   "description", ctx, result.warnings)) {
            wrote_any_map_attr = true;
        }
    }

    const bool split_spawns = options.split_spawns_override.value_or(
        map.getFormatProfile().usesSplitSpawns());
    std::string primary_spawn_file;
    if (split_spawns) {
        if (options.sidecars.spawn_monster_file.has_value()) {
            primary_spawn_file = *options.sidecars.spawn_monster_file;
        } else if (options.sidecars.spawn_file.has_value()) {
            primary_spawn_file = *options.sidecars.spawn_file;
        } else {
            primary_spawn_file = !map.getMonsterFile().empty()
                                     ? map.getMonsterFile()
                                     : map.getSpawnFile();
        }
    } else {
        primary_spawn_file = options.sidecars.spawn_file.has_value()
                                 ? *options.sidecars.spawn_file
                                 : map.getSpawnFile();
    }
    if (writeSidecarAttr(writer, OtbmAttribute::ExtSpawnFile, primary_spawn_file,
                         split_spawns ? "monster file" : "spawn file", ctx, result.warnings)) {
        wrote_any_map_attr = true;
    }

    const std::string npc_file = options.sidecars.spawn_npc_file.has_value()
                                     ? *options.sidecars.spawn_npc_file
                                     : map.getNpcFile();
    if (split_spawns) {
        if (ctx.rules.allow_ext_spawn_npc_23) {
            if (writeSidecarAttr(writer, OtbmAttribute::ExtSpawnNpcFile, npc_file,
                                 "npc file", ctx, result.warnings)) {
                wrote_any_map_attr = true;
            }
        } else if (!npc_file.empty()) {
            ctx.diagnostics.omitted_disallowed_sidecar_attrs++;
            result.warnings.push_back(
                "Omitted NPC spawn file reference '" + npc_file +
                "' (OTBM_ATTR_EXT_SPAWN_NPC_FILE = 23) because target " +
                std::string(Domain::serverFamilyDisplayName(ctx.rules.server_family)) +
                " server family rejects attribute 23.");
        }
    } else if (!npc_file.empty()) {
        result.warnings.push_back("Omitted NPC spawn file reference '" + npc_file +
                                  "' because spawn mode is Unified.");
    }

    const std::string house_file = options.sidecars.house_file.has_value()
                                       ? *options.sidecars.house_file
                                       : map.getHouseFile();
    if (writeSidecarAttr(writer, OtbmAttribute::ExtHouseFile, house_file,
                         "house file", ctx, result.warnings)) {
        wrote_any_map_attr = true;
    }

    // Never emit OTBM_ATTR_EXT_ZONE_FILE (24) without an active zone codec
    // or when disallowed by target server family rules.
    if (ctx.active_zone_codec) {
        if (!ctx.active_zone_codec->isHeaderExtAllowedBy(ctx.rules)) {
            ctx.diagnostics.omitted_disallowed_sidecar_attrs++;
            result.warnings.push_back(
                "Omitted OTBM_ATTR_EXT_ZONE_FILE (24) because target " +
                std::string(Domain::serverFamilyDisplayName(ctx.rules.server_family)) +
                " server family rejects attribute 24.");
        } else {
            std::optional<std::string_view> zone_override;
            if (options.sidecars.zone_file.has_value()) {
                zone_override = std::string_view(*options.sidecars.zone_file);
            }
            if (ctx.active_zone_codec->writeOtbmHeaderAttrs(
                    writer, map, logical_path, result.warnings, zone_override)) {
                wrote_any_map_attr = true;
            }
        }
    } else {
        const std::string stray_zone = options.sidecars.zone_file.has_value()
                                           ? *options.sidecars.zone_file
                                           : map.getZoneFile();
        if (!stray_zone.empty()) {
            ctx.diagnostics.omitted_disallowed_sidecar_attrs++;
            result.warnings.push_back(
                "Omitted stray zone file reference '" + stray_zone +
                "' because no zone codec is active.");
        }
    }

    // Zero-byte MapData breaks OTB::Loader::getProps() on TFS/SRV servers.
    if (!wrote_any_map_attr && ctx.rules.require_non_empty_map_data) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Description));
        writer.writeU16(0u);
        ctx.diagnostics.emitted_fallback_description++;
    }
}

void writeTileAreas(
    NodeFileWriteHandle& writer,
    const Domain::ChunkedMap& map,
    OtbmVersion version,
    ConversionContext& ctx,
    OtbmWriteResult& result,
    const OtbmWriteOptions& options,
    const OtbmWriteProgressCallback& progress
) {
    if (progress) {
        progress(10, "Writing tile areas...");
    }

    std::map<std::tuple<int, int, int>, std::vector<const Domain::Chunk*>> area_chunks;
    map.forEachChunk([&](const Domain::Chunk* chunk, int16_t z) {
        if (!chunk || chunk->isEmpty()) {
            return;
        }
        const int area_x = chunk->world_x >> 8;
        const int area_y = chunk->world_y >> 8;
        area_chunks[std::make_tuple(area_x, area_y, static_cast<int>(z))].push_back(chunk);
    });

    // Also include zone-only positions where no Domain::Tile exists yet.
    std::map<std::tuple<int, int, int>, std::vector<Domain::Position>> zone_only_areas;
    if (ctx.zone_store && !ctx.zone_store->empty()) {
        std::vector<Domain::Position> occupied;
        ctx.zone_store->collectOccupiedPositions(occupied);
        for (const Domain::Position& zpos : occupied) {
            if (map.getTile(zpos) != nullptr) {
                continue;
            }
            const auto key = std::make_tuple(zpos.x >> 8, zpos.y >> 8, static_cast<int>(zpos.z));
            zone_only_areas[key].push_back(zpos);
            (void)area_chunks[key];
        }
    }

    const size_t total_areas = area_chunks.size();
    size_t current_area = 0;

    for (const auto& [key, chunks] : area_chunks) {
        if (isCancelled(options)) {
            result.error = "Cancelled";
            return;
        }
        if (!writer.isOk()) {
            return;
        }

        const auto [area_x, area_y, area_z] = key;
        if (area_x < 0 || area_x > 255 || area_y < 0 || area_y > 255 ||
            area_z < 0 || area_z > 15) {
            for (const auto* chunk : chunks) {
                chunk->forEachTile([&ctx](const Domain::Tile* tile) {
                    if (!tile) {
                        return;
                    }
                    const bool has_zone =
                        ctx.zone_store && ctx.zone_store->hasDataAt(tile->getPosition());
                    if (tile->hasOtbmContent() || has_zone) {
                        ctx.skipped_out_of_range_tiles++;
                    } else if (tile->hasSerializableContent()) {
                        ctx.diagnostics.skipped_spawn_only_tiles++;
                    }
                });
            }
            if (const auto zit = zone_only_areas.find(key); zit != zone_only_areas.end()) {
                ctx.skipped_out_of_range_tiles += zit->second.size();
            }
            current_area++;
            continue;
        }

        std::vector<const Domain::Chunk*> sorted_chunks = chunks;
        std::sort(sorted_chunks.begin(), sorted_chunks.end(),
            [](const Domain::Chunk* a, const Domain::Chunk* b) {
                return std::tie(a->world_y, a->world_x) < std::tie(b->world_y, b->world_x);
            });

        bool area_opened = false;
        auto ensureAreaOpened = [&]() {
            if (!area_opened) {
                writer.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
                writer.writeU16(static_cast<uint16_t>(area_x * 256));
                writer.writeU16(static_cast<uint16_t>(area_y * 256));
                writer.writeU8(static_cast<uint8_t>(area_z));
                area_opened = true;
            }
        };

        for (const auto* chunk : sorted_chunks) {
            if (isCancelled(options)) {
                if (area_opened) {
                    writer.endNode();
                }
                result.error = "Cancelled";
                return;
            }
            chunk->forEachTile([&](const Domain::Tile* tile) {
                if (!tile) {
                    return;
                }
                const bool has_zone =
                    ctx.zone_store && ctx.zone_store->hasDataAt(tile->getPosition());
                if (!tile->hasOtbmContent() && !has_zone) {
                    if (tile->hasSerializableContent()) {
                        ctx.diagnostics.skipped_spawn_only_tiles++;
                    }
                    return;
                }
                if (!isValidOtbmPosition(tile->getPosition())) {
                    ctx.skipped_out_of_range_tiles++;
                    return;
                }
                ensureAreaOpened();
                if (writeTile(writer, tile->getPosition(), *tile, result.items_written,
                              version, ctx)) {
                    result.tiles_written++;
                }
            });
        }

        if (const auto zit = zone_only_areas.find(key); zit != zone_only_areas.end()) {
            auto sorted_zpos = zit->second;
            std::sort(sorted_zpos.begin(), sorted_zpos.end(),
                      [](const Domain::Position& a, const Domain::Position& b) {
                          return std::tie(a.y, a.x) < std::tie(b.y, b.x);
                      });
            for (const Domain::Position& zpos : sorted_zpos) {
                if (!isValidOtbmPosition(zpos)) {
                    ctx.skipped_out_of_range_tiles++;
                    continue;
                }
                ensureAreaOpened();
                const Domain::Tile empty_tile(zpos);
                if (writeTile(writer, zpos, empty_tile, result.items_written,
                              version, ctx)) {
                    result.tiles_written++;
                }
            }
        }

        if (area_opened) {
            writer.endNode();
        }

        current_area++;
        if (progress && total_areas > 0) {
            const int percent = 10 + static_cast<int>(80.0 * current_area / total_areas);
            progress(percent, "Writing tiles...");
        }
    }
}

void writeTownsNode(
    NodeFileWriteHandle& writer,
    const Domain::ChunkedMap& map,
    ConversionContext& ctx,
    OtbmWriteResult& result
) {
    // Always emit OTBM_TOWNS node even if empty (RME Redux / server parity)
    writer.startNode(static_cast<uint8_t>(OtbmNode::Towns));
    for (const auto& town : map.getTowns()) {
        if (!isValidOtbmPosition(town.temple_position)) {
            result.warnings.push_back("Skipped town " + std::to_string(town.id) +
                                      " ('" + town.name + "') with out-of-range temple position.");
            continue;
        }
        const std::string town_name = sanitizeMetadataName(
            town.name, "town " + std::to_string(town.id), ctx, result.warnings);
        writer.startNode(static_cast<uint8_t>(OtbmNode::Town));
        writer.writeU32(town.id);
        writer.writeString(town_name);
        writer.writeU16(static_cast<uint16_t>(town.temple_position.x));
        writer.writeU16(static_cast<uint16_t>(town.temple_position.y));
        writer.writeU8(static_cast<uint8_t>(town.temple_position.z));
        writer.endNode();
    }
    writer.endNode();
}

void writeWaypointsNode(
    NodeFileWriteHandle& writer,
    const Domain::ChunkedMap& map,
    OtbmVersion version,
    Domain::OtbmWriteTarget waypoint_target,
    ConversionContext& ctx,
    OtbmWriteResult& result
) {
    const bool wants_inline_waypoints =
        (waypoint_target == Domain::OtbmWriteTarget::Otbm ||
         waypoint_target == Domain::OtbmWriteTarget::Both);
    const auto& waypoints = map.getWaypoints();

    const bool require_waypoints_for_family =
        Domain::isProtobufServerFamily(ctx.rules.server_family);

    if (version >= OtbmVersion::V3 || require_waypoints_for_family) {
        const bool emit_waypoints_node =
            ctx.rules.require_waypoints_node_on_v3_plus ||
            require_waypoints_for_family ||
            (wants_inline_waypoints && !waypoints.empty());
        if (!emit_waypoints_node) {
            return;
        }
        writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoints));
        size_t written_count = 0;
        if (wants_inline_waypoints) {
            for (const auto& wp : waypoints) {
                if (wp.position.x <= 0 || wp.position.y <= 0) {
                    continue;
                }
                if (!isValidOtbmPosition(wp.position)) {
                    result.warnings.push_back("Skipped waypoint '" + wp.name +
                                              "' with out-of-range position.");
                    continue;
                }
                const std::string wp_name = sanitizeMetadataName(
                    wp.name, "waypoint", ctx, result.warnings);
                writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoint));
                writer.writeString(wp_name);
                writer.writeU16(static_cast<uint16_t>(wp.position.x));
                writer.writeU16(static_cast<uint16_t>(wp.position.y));
                writer.writeU8(static_cast<uint8_t>(wp.position.z));
                writer.endNode();
                ++written_count;
            }
        }
        if (written_count == 0u) {
            ctx.diagnostics.emitted_empty_waypoints++;
        }
        writer.endNode();
    } else if (wants_inline_waypoints && !waypoints.empty()) {
        result.unsupported_version_warning = true;
        result.warnings.push_back(
            "OTBM V1/V2 does not support inline waypoints; omitted " +
            std::to_string(waypoints.size()) + " waypoint(s) from the OTBM file.");
    }
}

void writeMapTree(
    NodeFileWriteHandle& writer,
    const std::filesystem::path& logical_path,
    const Domain::ChunkedMap& map,
    OtbmVersion version,
    ConversionContext& ctx,
    Domain::OtbmWriteTarget waypoint_target,
    OtbmWriteResult& result,
    const OtbmWriteOptions& options,
    const OtbmWriteProgressCallback& progress
) {
    writer.startNode(static_cast<uint8_t>(OtbmNode::RootHeader));
    writer.writeU32(static_cast<uint32_t>(version));
    writer.writeU16(static_cast<uint16_t>(map.getWidth()));
    writer.writeU16(static_cast<uint16_t>(map.getHeight()));

    const auto& map_version = map.getVersion();
    writer.writeU32(options.items_major_override.value_or(
        map_version.items_major_version));
    writer.writeU32(options.items_minor_override.value_or(
        map_version.items_minor_version));

    writer.startNode(static_cast<uint8_t>(OtbmNode::MapData));
    writeMapDataHeaderAttrs(writer, logical_path, map, ctx, result, options);
    writeTileAreas(writer, map, version, ctx, result, options, progress);
    if (isCancelled(options) || !writer.isOk()) {
        return;
    }
    writeTownsNode(writer, map, ctx, result);
    writeWaypointsNode(writer, map, version, waypoint_target, ctx, result);
    writer.endNode();  // End MapData
    writer.endNode();  // End RootHeader

    emitSummaryWarnings(ctx, result.warnings);
}

} // namespace

OtbmWriteResult OtbmWriter::write(
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map,
    OtbmVersion version,
    const Domain::ItemDefinitionStore* client_data,
    OtbmConversionMode conversion_mode,
    Domain::OtbmWriteTarget waypoint_target,
    OtbmWriteProgressCallback progress
) {
    OtbmWriteOptions options;
    options.use_otb_magic = false;
    options.compress_gzip = map.isCompressed();
    return write(path, map, version, client_data, conversion_mode,
                 waypoint_target, std::move(progress), options);
}

OtbmWriteResult OtbmWriter::write(
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map,
    OtbmVersion version,
    const Domain::ItemDefinitionStore* client_data,
    OtbmConversionMode conversion_mode,
    Domain::OtbmWriteTarget waypoint_target,
    OtbmWriteProgressCallback progress,
    const OtbmWriteOptions& options
) {
    OtbmWriteResult result;

    std::optional<ZoneCodecRegistry> default_codecs;
    const ZoneCodecRegistry& effective_codecs =
        resolveZoneCodecRegistry(options.zone_codecs, default_codecs);

    ConversionContext ctx;
    ctx.mode = conversion_mode;
    ctx.client_data = client_data;
    ctx.fluid_remap = options.fluid_remap;
    ctx.rules = options.rules.has_value()
                    ? *options.rules
                    : Domain::resolveFormatRules(
                          map.getFormatProfile(), nullptr,
                          options.items_major_override.value_or(
                              map.getVersion().items_major_version),
                          options.items_minor_override.value_or(
                              map.getVersion().items_minor_version));
    const Domain::ZoneSystemId& target_zone_id =
        options.zone_system_id_override.has_value()
            ? *options.zone_system_id_override
            : map.getFormatProfile().zone_system_id;
    if (!target_zone_id.empty()) {
        ctx.active_zone_codec = effective_codecs.find(target_zone_id);
        if (map.getZoneStore() &&
            map.getZoneStore()->systemId() == target_zone_id) {
            ctx.zone_store = map.getZoneStore();
        }
    }

    if (conversion_mode != OtbmConversionMode::None && !client_data) {
        result.error = "Client data required for ID conversion";
        return result;
    }

    if (progress) {
        progress(0, "Opening file...");
    }

    const std::filesystem::path& logical_path =
        options.logical_output_path.empty() ? path : options.logical_output_path;

    const std::string magic = options.use_otb_magic ? std::string(4, '\0') : std::string("OTBM");
    NodeFileWriteHandle writer(path, magic, options.compress_gzip);
    if (!writer.isOk()) {
        result.error = writer.getError().empty()
            ? (options.compress_gzip ? "Failed to open compressed OTBM file for writing"
                                     : "Failed to open file for writing")
            : writer.getError();
        return result;
    }

    writeMapTree(writer, logical_path, map, version, ctx, waypoint_target, result, options, progress);
    writer.close();

    result.items_converted = ctx.items_converted;
    result.items_skipped = ctx.items_skipped;
    result.diagnostics = ctx.diagnostics;

    if (result.error == "Cancelled") {
        result.success = false;
        return result;
    }
    if (!writer.isOk()) {
        result.success = false;
        result.error = writer.getError().empty() ? "Write error occurred" : writer.getError();
        return result;
    }

    result.success = true;
    if (progress) {
        progress(100, "Complete");
    }
    return result;
}

bool OtbmWriter::writeHouses(
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map
) {
    return HouseXmlWriter::write(path, map);
}

bool OtbmWriter::writeSpawns(
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map
) {
    return SpawnXmlWriter::write(path, map);
}

bool OtbmWriter::writeWaypoints(
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map
) {
    return WaypointXmlWriter::write(path, map);
}

} // namespace MapEditor::IO
