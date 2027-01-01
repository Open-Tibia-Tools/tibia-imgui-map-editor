#pragma once
#include "Domain/FormatRules.h"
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
} // namespace MapEditor::Domain
namespace MapEditor::IO {
class IZoneCodec;
}

namespace MapEditor::IO::OtbmWriterDetail {

constexpr int kMaxContainerDepth = 256;

struct ConversionContext {
  OtbmConversionMode mode = OtbmConversionMode::None;
  const Domain::ItemDefinitionStore *client_data = nullptr;
  const IZoneCodec *active_zone_codec = nullptr;
  const Domain::IZoneStore *zone_store = nullptr;
  bool has_any_zones = false;
  Domain::EffectiveFormatRules rules;
  std::optional<OtbmFluidRemapOptions> fluid_remap;
  OtbmWriteDiagnostics diagnostics;
  size_t items_converted = 0;
  size_t items_skipped = 0;

  // Aggregated warning counters (emitted as single summary warnings per
  // category)
  size_t overflow_item_ids = 0;
  size_t v1_zone_tiles = 0;
  size_t truncated_zone_tiles = 0;
  size_t container_depth_exceeded = 0;
  size_t skipped_out_of_range_tiles = 0;
  size_t skipped_out_of_range_teleports = 0;
  size_t depot_id_overflows = 0;
  size_t depot_id_gt_255 = 0;
  size_t door_id_overflows = 0;
  size_t oversized_item_strings = 0;
  size_t server_limit_item_strings = 0;
  size_t clamped_u8_subtypes = 0;
  size_t omitted_legacy_charges = 0;

  // Reusable scratch buffer to avoid per-item heap allocations
  std::vector<uint8_t> emitted_custom_opaque_ids_scratch;

  void resetCountersFrom(const ConversionContext &base) noexcept {
    mode = base.mode;
    client_data = base.client_data;
    active_zone_codec = base.active_zone_codec;
    zone_store = base.zone_store;
    has_any_zones = base.has_any_zones;
    rules = base.rules;
    fluid_remap = base.fluid_remap;
    diagnostics = OtbmWriteDiagnostics{};
    items_converted = 0;
    items_skipped = 0;
    overflow_item_ids = 0;
    v1_zone_tiles = 0;
    truncated_zone_tiles = 0;
    container_depth_exceeded = 0;
    skipped_out_of_range_tiles = 0;
    skipped_out_of_range_teleports = 0;
    depot_id_overflows = 0;
    depot_id_gt_255 = 0;
    door_id_overflows = 0;
    oversized_item_strings = 0;
    server_limit_item_strings = 0;
    clamped_u8_subtypes = 0;
    omitted_legacy_charges = 0;
    emitted_custom_opaque_ids_scratch.clear();
  }

  void mergeCountersFrom(const ConversionContext &other) noexcept {
    items_converted += other.items_converted;
    items_skipped += other.items_skipped;
    diagnostics.omitted_incompatible_item_attrs +=
        other.diagnostics.omitted_incompatible_item_attrs;
    diagnostics.dropped_tile_opaque_attrs +=
        other.diagnostics.dropped_tile_opaque_attrs;
    diagnostics.dropped_tile_unknown_flags +=
        other.diagnostics.dropped_tile_unknown_flags;
    diagnostics.dropped_malformed_tile_zones +=
        other.diagnostics.dropped_malformed_tile_zones;
    diagnostics.converted_extra_inline_items +=
        other.diagnostics.converted_extra_inline_items;
    diagnostics.oversized_strings += other.diagnostics.oversized_strings;
    diagnostics.non_utf8_0xfd_strings +=
        other.diagnostics.non_utf8_0xfd_strings;
    diagnostics.emitted_fallback_description +=
        other.diagnostics.emitted_fallback_description;
    diagnostics.emitted_empty_waypoints +=
        other.diagnostics.emitted_empty_waypoints;
    diagnostics.skipped_spawn_only_tiles +=
        other.diagnostics.skipped_spawn_only_tiles;
    diagnostics.warnings_v1_inline_count +=
        other.diagnostics.warnings_v1_inline_count;
    diagnostics.omitted_disallowed_sidecar_attrs +=
        other.diagnostics.omitted_disallowed_sidecar_attrs;
    diagnostics.omitted_disallowed_zone_tiles +=
        other.diagnostics.omitted_disallowed_zone_tiles;
    overflow_item_ids += other.overflow_item_ids;
    v1_zone_tiles += other.v1_zone_tiles;
    truncated_zone_tiles += other.truncated_zone_tiles;
    container_depth_exceeded += other.container_depth_exceeded;
    skipped_out_of_range_tiles += other.skipped_out_of_range_tiles;
    skipped_out_of_range_teleports += other.skipped_out_of_range_teleports;
    depot_id_overflows += other.depot_id_overflows;
    depot_id_gt_255 += other.depot_id_gt_255;
    door_id_overflows += other.door_id_overflows;
    oversized_item_strings += other.oversized_item_strings;
    server_limit_item_strings += other.server_limit_item_strings;
    clamped_u8_subtypes += other.clamped_u8_subtypes;
    omitted_legacy_charges += other.omitted_legacy_charges;
  }
};

[[nodiscard]] inline bool
isValidOtbmPosition(const Domain::Position &pos) noexcept {
  return pos.x >= 0 && pos.x <= 0xFFFF && pos.y >= 0 && pos.y <= 0xFFFF &&
         pos.z >= 0 && pos.z <= 15;
}

uint32_t convertItemId(uint32_t original_id, ConversionContext &ctx);

void writePreservedNode(NodeFileWriteHandle &writer,
                        const Domain::OpaqueChildNode &node, int depth,
                        ConversionContext &ctx);

bool writeItem(NodeFileWriteHandle &writer, const Domain::Item *item,
               OtbmVersion version, ConversionContext &ctx, int depth = 0);

bool writeTile(NodeFileWriteHandle &writer, const Domain::Position &pos,
               const Domain::Tile &tile, size_t &items_written,
               OtbmVersion version, ConversionContext &ctx,
               bool has_zone_data);

void emitSummaryWarnings(const ConversionContext &ctx,
                         std::vector<std::string> &warnings);

} // namespace MapEditor::IO::OtbmWriterDetail
