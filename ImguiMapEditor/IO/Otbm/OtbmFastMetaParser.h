#pragma once

#include "Domain/ChunkedMap.h"
#include "IO/Otbm/OtbmFastReader.h"
#include "IO/Otbm/OtbmReader.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::IO::OtbmFastDetail {

bool parseTownsNode(const uint8_t *&cur, const uint8_t *end,
                    Domain::ChunkedMap &map, OtbmReadResult &result,
                    std::vector<uint8_t> &scratch, std::string &error);

bool parseWaypointsNode(const uint8_t *&cur, const uint8_t *end,
                        Domain::ChunkedMap &map, OtbmReadResult &result,
                        std::vector<uint8_t> &scratch,
                        std::unordered_set<std::string> &seen_names,
                        std::string &error);

bool parseMapDataAttributes(FastPayload &map_data, uint32_t version,
                            Domain::ChunkedMap &map, OtbmReadResult &result);

struct MergedZoneEntries {
  std::unordered_map<Domain::Position, std::vector<uint16_t>, OtbmPositionHash>
      canary_tiles;
  std::unordered_map<Domain::Position, std::vector<RawFlagZoneEntry>,
                     OtbmPositionHash>
      flag_tiles;
  std::unordered_map<Domain::Position, std::vector<RawCustomZoneEntry>,
                     OtbmPositionHash>
      custom_nodes;
  std::unordered_set<Domain::Position, OtbmPositionHash> positions_with_zones;
};

void mergeBatchIntoMap(OtbmWorkerBatch &batch, Domain::ChunkedMap &map,
                       OtbmReadResult &result, MergedZoneEntries &merged_zones,
                       bool last_duplicate_tile_wins);

} // namespace MapEditor::IO::OtbmFastDetail
