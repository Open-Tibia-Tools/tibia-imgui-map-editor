#include "OtbmWriterInternal.h"
#include "OtbmWriter.h"
#include "../HouseXmlWriter.h"
#include "../NodeFileWriter.h"
#include "../SidecarPathUtils.h"
#include "../SpawnXmlWriter.h"
#include "../WaypointXmlWriter.h"
#include "../Zones/ZoneCodecRegistry.h"
#include "Domain/Tile.h"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cstdint>
#include <map>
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

void writeStringAttrIfValid(
    NodeFileWriteHandle& writer,
    OtbmAttribute attr,
    const std::string& value,
    const char* attr_name,
    std::vector<std::string>& warnings
) {
    if (value.empty()) {
        return;
    }
    if (value.size() > 0xFFFF) {
        const std::string msg = std::string("OTBM ") + attr_name +
            " exceeds 65535 bytes (" + std::to_string(value.size()) + "), omitting attribute";
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
        return;
    }
    writer.writeU8(static_cast<uint8_t>(attr));
    writer.writeString(value);
}

void writeSidecarAttr(
    NodeFileWriteHandle& writer,
    OtbmAttribute attr,
    const std::string& raw,
    const char* attr_name,
    std::vector<std::string>& warnings
) {
    if (raw.empty()) {
        return;
    }
    const std::string safe_rel = serializeSafeRelativeSidecar(raw);
    if (safe_rel.empty()) {
        const std::string msg = std::string("OTBM ") + attr_name +
            " path '" + raw + "' is not a safe relative path, omitting attribute";
        spdlog::warn("{}", msg);
        warnings.push_back(msg);
        return;
    }
    writeStringAttrIfValid(writer, attr, safe_rel, attr_name, warnings);
}

void writeMapTree(
    NodeFileWriteHandle& writer,
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map,
    OtbmVersion version,
    ConversionContext& ctx,
    Domain::OtbmWriteTarget waypoint_target,
    OtbmWriteResult& result,
    const OtbmWriteOptions& options,
    OtbmWriteProgressCallback progress
) {
    // Root node
    writer.startNode(static_cast<uint8_t>(OtbmNode::RootHeader));
    writer.writeU32(static_cast<uint32_t>(version));

    writer.writeU16(static_cast<uint16_t>(map.getWidth()));
    writer.writeU16(static_cast<uint16_t>(map.getHeight()));

    const auto& map_version = map.getVersion();
    writer.writeU32(map_version.items_major_version);
    writer.writeU32(map_version.items_minor_version);

    // Map data node
    writer.startNode(static_cast<uint8_t>(OtbmNode::MapData));

    // Preserve ALL description attributes (no synthetic editor banner)
    for (const auto& desc : map.getDescriptions()) {
        writeStringAttrIfValid(writer, OtbmAttribute::Description, desc, "description", result.warnings);
    }

    // External sidecar files (preserve safe relative subdirectories)
    const bool split_spawns = map.getFormatProfile().usesSplitSpawns();
    const std::string& primary_spawn_file =
        (split_spawns && !map.getMonsterFile().empty())
            ? map.getMonsterFile()
            : map.getSpawnFile();
    writeSidecarAttr(writer, OtbmAttribute::ExtSpawnFile, primary_spawn_file,
                     split_spawns ? "monster file" : "spawn file", result.warnings);

    if (split_spawns) {
        writeSidecarAttr(writer, OtbmAttribute::ExtSpawnNpcFile, map.getNpcFile(),
                         "npc file", result.warnings);
    } else if (!map.getNpcFile().empty()) {
        result.warnings.push_back("Omitted NPC spawn file reference '" + map.getNpcFile() +
                                  "' because spawn mode is Unified.");
    }

    writeSidecarAttr(writer, OtbmAttribute::ExtHouseFile, map.getHouseFile(),
                     "house file", result.warnings);

    if (ctx.active_zone_codec) {
        ctx.active_zone_codec->writeOtbmHeaderAttrs(writer, map, path, result.warnings);
    } else if (!map.getZoneFile().empty()) {
        writeSidecarAttr(writer, OtbmAttribute::ExtZoneFile, map.getZoneFile(),
                         "zone file", result.warnings);
    }

    if (progress) {
        progress(10, "Writing tile areas...");
    }

    // Group chunks by 256x256 areas (Area = 8x8 chunks)
    std::map<std::tuple<int, int, int>, std::vector<const Domain::Chunk*>> area_chunks;
    map.forEachChunk([&](const Domain::Chunk* chunk, int16_t z) {
        if (!chunk || chunk->isEmpty()) {
            return;
        }
        const int area_x = chunk->world_x >> 8;
        const int area_y = chunk->world_y >> 8;
        area_chunks[std::make_tuple(area_x, area_y, static_cast<int>(z))].push_back(chunk);
    });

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
                    if (tile && (tile->hasSerializableContent() ||
                                 (ctx.zone_store && ctx.zone_store->hasDataAt(tile->getPosition())))) {
                        ctx.skipped_out_of_range_tiles++;
                    }
                });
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
        for (const auto* chunk : sorted_chunks) {
            if (isCancelled(options)) {
                if (area_opened) {
                    writer.endNode();
                }
                result.error = "Cancelled";
                return;
            }
            chunk->forEachTile([&](const Domain::Tile* tile) {
                if (!tile || (!tile->hasSerializableContent() &&
                              !(ctx.zone_store && ctx.zone_store->hasDataAt(tile->getPosition())))) {
                    return;
                }
                if (!isValidOtbmPosition(tile->getPosition())) {
                    ctx.skipped_out_of_range_tiles++;
                    return;
                }
                if (!area_opened) {
                    writer.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
                    writer.writeU16(static_cast<uint16_t>(area_x * 256));
                    writer.writeU16(static_cast<uint16_t>(area_y * 256));
                    writer.writeU8(static_cast<uint8_t>(area_z));
                    area_opened = true;
                }
                if (writeTile(writer, tile->getPosition(), *tile, result.items_written,
                              version, map_version.items_minor_version,
                              map_version.client_version, ctx)) {
                    result.tiles_written++;
                }
            });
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

    if (isCancelled(options)) {
        result.error = "Cancelled";
        return;
    }

    // Towns — ALWAYS emit OTBM_TOWNS node even if empty (RME Redux parity)
    writer.startNode(static_cast<uint8_t>(OtbmNode::Towns));
    for (const auto& town : map.getTowns()) {
        if (!isValidOtbmPosition(town.temple_position)) {
            result.warnings.push_back("Skipped town " + std::to_string(town.id) +
                                      " ('" + town.name + "') with out-of-range temple position.");
            continue;
        }
        std::string town_name = town.name;
        if (town_name.size() > 0xFFFF) {
            const std::string msg = "OTBM town " + std::to_string(town.id) +
                " name exceeds 65535 bytes (" + std::to_string(town_name.size()) + "), truncating";
            spdlog::warn("{}", msg);
            result.warnings.push_back(msg);
            town_name.resize(0xFFFF);
        }
        writer.startNode(static_cast<uint8_t>(OtbmNode::Town));
        writer.writeU32(town.id);
        writer.writeString(town_name);
        writer.writeU16(static_cast<uint16_t>(town.temple_position.x));
        writer.writeU16(static_cast<uint16_t>(town.temple_position.y));
        writer.writeU8(static_cast<uint8_t>(town.temple_position.z));
        writer.endNode();
    }
    writer.endNode();

    // Waypoints — inline only on V3+; V5 ALWAYS emits OTBM_WAYPOINTS even if empty.
    const bool wants_inline_waypoints =
        (waypoint_target == Domain::OtbmWriteTarget::Otbm ||
         waypoint_target == Domain::OtbmWriteTarget::Both);
    const auto& waypoints = map.getWaypoints();

    auto writeWaypointChildren = [&]() {
        for (const auto& wp : waypoints) {
            if (wp.position.x <= 0 || wp.position.y <= 0) {
                continue;
            }
            if (!isValidOtbmPosition(wp.position)) {
                result.warnings.push_back("Skipped waypoint '" + wp.name +
                                          "' with out-of-range position.");
                continue;
            }
            std::string wp_name = wp.name;
            if (wp_name.size() > 0xFFFF) {
                const std::string msg = "OTBM waypoint name exceeds 65535 bytes (" +
                    std::to_string(wp_name.size()) + "), truncating";
                spdlog::warn("{}", msg);
                result.warnings.push_back(msg);
                wp_name.resize(0xFFFF);
            }
            writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoint));
            writer.writeString(wp_name);
            writer.writeU16(static_cast<uint16_t>(wp.position.x));
            writer.writeU16(static_cast<uint16_t>(wp.position.y));
            writer.writeU8(static_cast<uint8_t>(wp.position.z));
            writer.endNode();
        }
    };

    if (version == OtbmVersion::V5) {
        writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoints));
        if (wants_inline_waypoints) {
            writeWaypointChildren();
        }
        writer.endNode();
    } else if (version >= OtbmVersion::V3) {
        if (wants_inline_waypoints && !waypoints.empty()) {
            writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoints));
            writeWaypointChildren();
            writer.endNode();
        }
    } else if (wants_inline_waypoints && !waypoints.empty()) {
        result.unsupported_version_warning = true;
        result.warnings.push_back(
            "OTBM V1/V2 does not support inline waypoints; omitted " +
            std::to_string(waypoints.size()) + " waypoint(s) from the OTBM file.");
    }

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

    const std::unique_ptr<ZoneCodecRegistry> owned_default_codecs =
        options.zone_codecs
            ? nullptr
            : std::make_unique<ZoneCodecRegistry>(
                  ZoneCodecRegistry::createDefault());
    const ZoneCodecRegistry* effective_codecs =
        options.zone_codecs ? options.zone_codecs : owned_default_codecs.get();

    ConversionContext ctx;
    ctx.mode = conversion_mode;
    ctx.client_data = client_data;
    ctx.zone_store = map.getZoneStore();
    if (ctx.zone_store && effective_codecs) {
        ctx.active_zone_codec = effective_codecs->find(ctx.zone_store->systemId());
    } else if (map.getFormatProfile().hasZones() && effective_codecs) {
        ctx.active_zone_codec =
            effective_codecs->find(map.getFormatProfile().zone_system_id);
    }

    if (conversion_mode != OtbmConversionMode::None && !client_data) {
        result.error = "Client data required for ID conversion";
        return result;
    }

    if (progress) {
        progress(0, "Opening file...");
    }

    const std::string magic = options.use_otb_magic ? std::string(4, '\0') : std::string("OTBM");
    NodeFileWriteHandle writer(path, magic, options.compress_gzip);
    if (!writer.isOk()) {
        result.error = writer.getError().empty()
            ? (options.compress_gzip ? "Failed to open compressed OTBM file for writing"
                                     : "Failed to open file for writing")
            : writer.getError();
        return result;
    }

    writeMapTree(writer, path, map, version, ctx, waypoint_target, result, options, progress);
    writer.close();

    result.items_converted = ctx.items_converted;
    result.items_skipped = ctx.items_skipped;
    result.invalid_generic_attrs = ctx.invalid_generic_attrs;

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
