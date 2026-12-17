#include "OtbmWriterInternal.h"
#include "OtbmWriter.h"
#include "../Compression/GzipCodec.h"
#include "../NodeFileWriter.h"
#include "../HouseXmlWriter.h"
#include "../SpawnXmlWriter.h"
#include "../WaypointXmlWriter.h"
#include "OtbmOpaqueData.h"
#include "Domain/Tile.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/ItemDefinitionStore.h"
#include <spdlog/spdlog.h>
#include <sstream>
#include <map>
#include <tuple>
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace MapEditor::IO {
using OtbmWriterDetail::ConversionContext;
using OtbmWriterDetail::writeTile;

namespace {

std::string serializeExtFilename(const std::string& raw) {
    auto fname = std::filesystem::path(raw).filename().string();
    return fname.empty() ? raw : fname;
}

void writeStringAttrIfValid(
    NodeFileWriteHandle& writer,
    OtbmAttribute attr,
    const std::string& value,
    const char* attr_name
) {
    if (value.empty()) {
        return;
    }
    if (value.size() > 0xFFFF) {
        spdlog::warn("OTBM {} exceeds 65535 bytes ({}), omitting attribute", attr_name, value.size());
        return;
    }
    writer.writeU8(static_cast<uint8_t>(attr));
    writer.writeString(value);
}

void writeMapTree(
    NodeFileWriteHandle& writer,
    const std::filesystem::path& path,
    const Domain::ChunkedMap& map,
    OtbmVersion version,
    ConversionContext& ctx,
    Domain::OtbmWriteTarget waypoint_target,
    OtbmWriteResult& result,
    OtbmWriteProgressCallback progress
) {
    // Root node
    writer.startNode(0);  // Root node type is 0
    
    // Header
    writer.writeU32(static_cast<uint32_t>(version));
    
    uint16_t map_width = static_cast<uint16_t>(map.getWidth());
    uint16_t map_height = static_cast<uint16_t>(map.getHeight());
    writer.writeU16(map_width);
    writer.writeU16(map_height);
    
    // OTB version info - use values from map (preserved from load)
    const auto& map_version = map.getVersion();
    writer.writeU32(map_version.items_major_version);
    writer.writeU32(map_version.items_minor_version);
    
    // Map data node
    writer.startNode(static_cast<uint8_t>(OtbmNode::MapData));
    
    // Map description
    writeStringAttrIfValid(writer, OtbmAttribute::Description, map.getDescription(), "description");
    
    // External files
    std::string spawn_file = map.getSpawnFile();
    if (!spawn_file.empty()) {
        writeStringAttrIfValid(writer, OtbmAttribute::ExtSpawnFile, serializeExtFilename(spawn_file), "spawn file");
    }

    if (version == OtbmVersion::V5) {
        std::string npc_file = map.getNpcFile();
        if (!npc_file.empty()) {
            writeStringAttrIfValid(writer, OtbmAttribute::ExtSpawnNpcFile, serializeExtFilename(npc_file), "npc file");
        }
    }
    
    std::string house_file = map.getHouseFile();
    if (!house_file.empty()) {
        writeStringAttrIfValid(writer, OtbmAttribute::ExtHouseFile, serializeExtFilename(house_file), "house file");
    }

    if (version == OtbmVersion::V5) {
        std::string zone_file = map.getZoneFile();
        if (zone_file.empty() && !map.getZones().empty()) {
            zone_file = path.stem().string() + "-zones.xml";
        }
        if (!zone_file.empty()) {
            writeStringAttrIfValid(writer, OtbmAttribute::ExtZoneFile, serializeExtFilename(zone_file), "zone file");
        }
    }
    
    if (progress) {
        progress(10, "Writing tile areas...");
    }
    
    // Group chunks by 256x256 areas (Area = 8x8 chunks)
    std::map<std::tuple<int, int, int>, std::vector<const Domain::Chunk*>> area_chunks;

    map.forEachChunk([&area_chunks](const Domain::Chunk* chunk, int16_t z) {
        if (!chunk || chunk->isEmpty()) return;

        int area_x = chunk->world_x >> 8;
        int area_y = chunk->world_y >> 8;

        auto key = std::make_tuple(area_x, area_y, static_cast<int>(z));
        area_chunks[key].push_back(chunk);
    });
    
    size_t total_areas = area_chunks.size();
    size_t current_area = 0;
    
    for (const auto& [key, chunks] : area_chunks) {
        auto [area_x, area_y, area_z] = key;
        
        writer.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
        writer.writeU16(static_cast<uint16_t>(area_x * 256));
        writer.writeU16(static_cast<uint16_t>(area_y * 256));
        writer.writeU8(static_cast<uint8_t>(area_z));
        
        std::vector<const Domain::Chunk*> sorted_chunks = chunks;
        std::sort(sorted_chunks.begin(), sorted_chunks.end(),
            [](const Domain::Chunk* a, const Domain::Chunk* b) {
                return std::tie(a->world_y, a->world_x) < std::tie(b->world_y, b->world_x);
            });

        for (const auto* chunk : sorted_chunks) {
            chunk->forEachTile([&](const Domain::Tile* tile) {
                writeTile(writer, tile->getPosition(), *tile, result.items_written, version, ctx);
                result.tiles_written++;
            });
        }
        
        writer.endNode();
        
        current_area++;
        if (progress && total_areas > 0) {
            int percent = 10 + static_cast<int>(80.0 * current_area / total_areas);
            progress(percent, "Writing tiles...");
        }
    }
    
    // Towns
    const auto& towns = map.getTowns();
    if (!towns.empty()) {
        writer.startNode(static_cast<uint8_t>(OtbmNode::Towns));
        
        for (const auto& town : towns) {
            std::string town_name = town.name;
            if (town_name.size() > 0xFFFF) {
                spdlog::warn("OTBM town {} name exceeds 65535 bytes ({}), truncating", town.id, town_name.size());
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
    }
    
    // Waypoints — skip inline when writing to XML target
    if (waypoint_target == Domain::OtbmWriteTarget::Otbm) {
        const auto& waypoints = map.getWaypoints();
        if (!waypoints.empty()) {
            writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoints));
            
            for (const auto& wp : waypoints) {
                std::string wp_name = wp.name;
                if (wp_name.size() > 0xFFFF) {
                    spdlog::warn("OTBM waypoint name exceeds 65535 bytes ({}), truncating", wp_name.size());
                    wp_name.resize(0xFFFF);
                }
                writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoint));
                writer.writeString(wp_name);
                writer.writeU16(static_cast<uint16_t>(wp.position.x));
                writer.writeU16(static_cast<uint16_t>(wp.position.y));
                writer.writeU8(static_cast<uint8_t>(wp.position.z));
                writer.endNode();
            }
            
            writer.endNode();
        }
    } else if (version == OtbmVersion::V5) {
        // OTBM 5 loaders expect OTBM_WAYPOINTS node even if empty
        writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoints));
        writer.endNode();
    }
    
    writer.endNode();  // End map data
    writer.endNode();  // End root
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
    OtbmWriteResult result;
    
    ConversionContext ctx;
    ctx.mode = conversion_mode;
    ctx.client_data = client_data;
    
    if (conversion_mode != OtbmConversionMode::None && !client_data) {
        result.error = "Client data required for ID conversion";
        return result;
    }
    
    if (progress) {
        progress(0, "Opening file...");
    }

    if (map.isCompressed()) {
        NodeFileWriteHandle writer("OTBM");
        if (!writer.isOk()) {
            result.error = "Failed to initialize buffered OTBM writer";
            return result;
        }
        writeMapTree(writer, path, map, version, ctx, waypoint_target, result, progress);
        writer.close();
        if (!writer.isOk()) {
            result.error = "Write error occurred";
            return result;
        }

        const auto buffer = writer.takeBuffer();
        std::string gz_err;
        if (!GzipCodec::compressBufferToFile(path, buffer, gz_err)) {
            result.error = gz_err;
            return result;
        }
        result.success = true;
    } else {
        NodeFileWriteHandle writer(path, "OTBM");
        if (!writer.isOk()) {
            result.error = "Failed to open file for writing";
            return result;
        }
        writeMapTree(writer, path, map, version, ctx, waypoint_target, result, progress);
        writer.close();
        result.success = writer.isOk();
        if (!result.success) {
            result.error = "Write error occurred";
        }
    }
    
    if (progress) {
        progress(100, "Complete");
    }
    
    result.items_converted = ctx.items_converted;
    result.items_skipped = ctx.items_skipped;
    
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
