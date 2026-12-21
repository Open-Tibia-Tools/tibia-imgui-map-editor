#pragma once
#include "Domain/OpaqueTileData.h"
#include "IO/NodeFileWriter.h"
#include "IO/Otbm/OtbmWriter.h"
#include <cstdint>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class Item;
class IZoneStore;
class Tile;
}
namespace MapEditor::IO {
class IZoneCodec;
}

namespace MapEditor::IO::OtbmWriterDetail {

constexpr int kMaxContainerDepth = 256;
constexpr uint32_t kOtbMinorWithCharges = 10;     // CLIENT_VERSION_820 in OTB minor numbering
constexpr uint32_t kClientVersionWithCharges = 820;

struct ConversionContext {
    OtbmConversionMode mode = OtbmConversionMode::None;
    const Domain::ItemDefinitionStore* client_data = nullptr;
    const IZoneCodec* active_zone_codec = nullptr;
    const Domain::IZoneStore* zone_store = nullptr;
    size_t items_converted = 0;
    size_t items_skipped = 0;

    // Aggregated warning counters (emitted as single summary warnings per category)
    size_t non_v4_ext_ids = 0;
    size_t non_v5_zone_tiles = 0;
    size_t truncated_zone_tiles = 0;
    size_t truncated_attr_maps = 0;
    size_t container_depth_exceeded = 0;
    size_t skipped_out_of_range_tiles = 0;
    size_t skipped_out_of_range_teleports = 0;
    size_t depot_id_overflows = 0;
    size_t depot_id_gt_255 = 0;
    size_t door_id_overflows = 0;
    size_t oversized_item_strings = 0;
    size_t invalid_generic_attrs = 0;
    size_t omitted_legacy_charges = 0;
};

[[nodiscard]] inline bool isValidOtbmPosition(const Domain::Position& pos) noexcept {
    return pos.x >= 0 && pos.x <= 0xFFFF &&
           pos.y >= 0 && pos.y <= 0xFFFF &&
           pos.z >= 0 && pos.z <= 15;
}

uint32_t convertItemId(uint32_t original_id, ConversionContext& ctx);

void writePreservedNode(
    NodeFileWriteHandle& writer,
    const Domain::OpaqueChildNode& node,
    int depth,
    ConversionContext& ctx
);

bool writeItem(
    NodeFileWriteHandle& writer,
    const Domain::Item* item,
    OtbmVersion version,
    uint32_t items_minor_version,
    uint32_t client_version,
    ConversionContext& ctx,
    int depth = 0
);

bool writeTile(
    NodeFileWriteHandle& writer,
    const Domain::Position& pos,
    const Domain::Tile& tile,
    size_t& items_written,
    OtbmVersion version,
    uint32_t items_minor_version,
    uint32_t client_version,
    ConversionContext& ctx
);

void emitSummaryWarnings(const ConversionContext& ctx, std::vector<std::string>& warnings);

} // namespace MapEditor::IO::OtbmWriterDetail
