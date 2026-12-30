#pragma once

#include "Domain/FormatRules.h"
#include "Domain/Position.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace MapEditor {
namespace Domain {
class ItemDefinitionStore;
}
namespace IO {

class NodeFileWriteHandle;
class ZoneCodecRegistry;

struct OtbmIdConvertContext {
  ConversionDirection direction = ConversionDirection::ServerToClient;
  const Domain::ItemDefinitionStore *client_data = nullptr;
  const ZoneCodecRegistry *zone_codecs = nullptr;
  std::optional<Domain::EffectiveFormatRules> target_rules;
  std::optional<OtbmConvertTarget> target;
  Domain::OtbmHeaderFacts input_facts{};
  Domain::EffectiveFormatRules input_rules{};
  bool input_is_gzip = false;
  uint32_t otbm_version = 0;
  uint32_t output_otbm_version = 0;
  bool root_version_parsed = false;
  bool saw_waypoints_node = false;
  Domain::Position current_area_base{};

  size_t items_converted = 0;
  size_t items_skipped = 0;
  size_t ambiguous_client_to_server_count = 0;
  size_t stripped_zone_nodes = 0;
  size_t stripped_tfs_zone_flags = 0;
  size_t stripped_item_attrs = 0;
  size_t stripped_tile_attrs = 0;
  size_t remapped_fluid_items = 0;
  size_t dropped_unmapped_fluids = 0;

  std::unordered_set<uint32_t> ambiguous_client_ids;
  std::vector<uint8_t> scratch;
  std::string error;
  std::vector<std::string> warnings;

  const uint8_t *stream_start = nullptr;
  size_t stream_size = 0;
  OtbmConvertProgressCallback progress;
  std::function<bool()> is_cancelled;
  bool cancelled = false;
  int last_reported_percent = -1;
  size_t nodes_visited = 0;
};

/**
 * Recursively rewrites an OTBM binary node tree from `[cur, end)` into `writer`,
 * translating item IDs, filtering attributes/zones for target rules, and
 * cooperatively checking cancellation & reporting progress.
 */
void rewriteOtbmNodeTree(const uint8_t *&cur, const uint8_t *end,
                         NodeFileWriteHandle &writer,
                         OtbmIdConvertContext &ctx, int depth = 0);

} // namespace IO
} // namespace MapEditor
