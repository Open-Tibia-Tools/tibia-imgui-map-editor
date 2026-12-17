#include "OtbmWriterInternal.h"
#include "OtbmWriter.h"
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
    
    // Initialize conversion context
    ConversionContext ctx;
    ctx.mode = conversion_mode;
    ctx.client_data = client_data;
    
    // Validate conversion requirements
    if (conversion_mode != OtbmConversionMode::None && !client_data) {
        result.error = "Client data required for ID conversion";
        return result;
    }
    
    if (progress) {
        progress(0, "Opening file...");
    }
    
    NodeFileWriteHandle writer(path, "OTBM");
    if (!writer.isOk()) {
        result.error = "Failed to open file for writing";
        return result;
    }
    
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
    std::string desc = map.getDescription();
    if (!desc.empty()) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Description));
        writer.writeString(desc);
    }
    
    // External files
    std::string spawn_file = map.getSpawnFile();
    if (!spawn_file.empty()) {
        auto fname = std::filesystem::path(spawn_file).filename().string();
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtSpawnFile));
        writer.writeString(fname.empty() ? spawn_file : fname);
    }
    
    std::string house_file = map.getHouseFile();
    if (!house_file.empty()) {
        auto fname = std::filesystem::path(house_file).filename().string();
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::ExtHouseFile));
        writer.writeString(fname.empty() ? house_file : fname);
    }
    
    if (progress) {
        progress(10, "Writing tile areas...");
    }
    
    // Group chunks by 256x256 areas (Area = 8x8 chunks)
    // This avoids creating a massive map of all tiles
    std::map<std::tuple<int, int, int>, std::vector<const Domain::Chunk*>> area_chunks;

    map.forEachChunk([&area_chunks](const Domain::Chunk* chunk, int16_t z) {
        if (!chunk || chunk->isEmpty()) return;

        // Use bitwise shift for spatial hashing (floor division by 256)
        // Handles negative coordinates correctly (e.g. -32 >> 8 = -1)
        int area_x = chunk->world_x >> 8;
        int area_y = chunk->world_y >> 8;

        auto key = std::make_tuple(area_x, area_y, static_cast<int>(z));
        area_chunks[key].push_back(chunk);
    });
    
    size_t total_areas = area_chunks.size();
    size_t current_area = 0;
    
    for (const auto& [key, chunks] : area_chunks) {
        auto [area_x, area_y, area_z] = key;
        
        // Tile area node
        writer.startNode(static_cast<uint8_t>(OtbmNode::TileArea));
        writer.writeU16(static_cast<uint16_t>(area_x * 256));
        writer.writeU16(static_cast<uint16_t>(area_y * 256));
        writer.writeU8(static_cast<uint8_t>(area_z));
        
        // Sort chunks to ensure deterministic output (Y then X)
        // Note: chunks is const vector of const Chunk*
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
        
        writer.endNode();  // End tile area
        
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
            writer.startNode(static_cast<uint8_t>(OtbmNode::Town));
            writer.writeU32(town.id);
            writer.writeString(town.name);
            writer.writeU16(static_cast<uint16_t>(town.temple_position.x));
            writer.writeU16(static_cast<uint16_t>(town.temple_position.y));
            writer.writeU8(static_cast<uint8_t>(town.temple_position.z));
            writer.endNode();
        }
        
        writer.endNode();  // End towns
    }
    
    // Waypoints — skip inline when writing to XML target
    if (waypoint_target == Domain::OtbmWriteTarget::Otbm) {
    const auto& waypoints = map.getWaypoints();
    if (!waypoints.empty()) {
        writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoints));
        
        for (const auto& wp : waypoints) {
            writer.startNode(static_cast<uint8_t>(OtbmNode::Waypoint));
            writer.writeString(wp.name);
            writer.writeU16(static_cast<uint16_t>(wp.position.x));
            writer.writeU16(static_cast<uint16_t>(wp.position.y));
            writer.writeU8(static_cast<uint8_t>(wp.position.z));
            writer.endNode();
        }
        
        writer.endNode();  // End waypoints
    }
    }
    
    writer.endNode();  // End map data
    writer.endNode();  // End root
    
    writer.close();
    
    if (progress) {
        progress(100, "Complete");
    }
    
    // Copy conversion statistics
    result.items_converted = ctx.items_converted;
    result.items_skipped = ctx.items_skipped;
    
    result.success = writer.isOk();
    if (!result.success) {
        result.error = "Write error occurred";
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
