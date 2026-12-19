#pragma once

#include "Domain/ChunkedMap.h"
#include "IO/Otbm/OtbmFastReader.h"
#include "IO/Otbm/OtbmReader.h"
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace MapEditor::IO::OtbmFastDetail {

bool parseTownsNode(const uint8_t *&cur, const uint8_t *end,
                    Domain::ChunkedMap &map, OtbmReadResult &result,
                    std::vector<uint8_t> &scratch, std::string &error);

bool parseWaypointsNode(const uint8_t *&cur, const uint8_t *end,
                        Domain::ChunkedMap &map, OtbmReadResult &result,
                        std::vector<uint8_t> &scratch,
                        std::unordered_set<std::string> &seen_lower,
                        std::string &error);

bool parseMapDataAttributes(FastPayload &map_data, uint32_t version,
                            Domain::ChunkedMap &map, OtbmReadResult &result);

void mergeBatchIntoMap(OtbmWorkerBatch &batch, Domain::ChunkedMap &map,
                       OtbmReadResult &result);

} // namespace MapEditor::IO::OtbmFastDetail
