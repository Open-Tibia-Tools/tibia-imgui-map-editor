#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Position.h"
#include "IO/Otbm/OtbmFastReader.h"
#include "IO/Otbm/OtbmReader.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::IO::OtbmFastDetail {

struct OtbmHeaderParseOut {
  OtbmVersionInfo &version;
  std::string &spawn_file;
  std::string &monster_file;
  std::string &npc_file;
  std::string &house_file;
  std::string &zone_file;
  std::vector<std::string> &warnings;
  std::string &error;
};

[[nodiscard]] bool isValidOtbmMagicBytes(const uint8_t *data,
                                         size_t size) noexcept;

[[nodiscard]] std::string formatInvalidOtbmMagicError(const uint8_t *data,
                                                      size_t size);

/**
 * Load a complete OTBM file (plain or GZIP-compressed) into `raw_bytes` and
 * validate the 4-byte OTBM magic header.
 */
bool loadRawOtbmBytes(const std::filesystem::path &path,
                      std::vector<uint8_t> &raw_bytes, bool &out_is_compressed,
                      std::string &error,
                      const OtbmProgressCallback &progress = nullptr,
                      const std::function<bool()> &is_cancelled = {});

/**
 * Resolve input EffectiveFormatRules from OTBM header facts (or return
 * caller-provided explicit rules verbatim). Preserves lossless 0x0040 TFS
 * zone reads when no explicit rules and no hard Canary wire markers exist.
 */
[[nodiscard]] Domain::EffectiveFormatRules resolveInputFormatRules(
    const Domain::OtbmHeaderFacts &facts,
    const std::optional<Domain::EffectiveFormatRules> &explicit_rules =
        std::nullopt) noexcept;

/**
 * Parse OTBM root header node + MapData node + MapData attributes from a raw
 * byte stream positioned right after the 4-byte magic identifier.
 * On return, `cur` points at the first MapData child (0xFE) or MapData end
 * (0xFF). When `out_truncated` is provided, sets `*out_truncated = true` only
 * when the input buffer ended before the node's closing delimiter.
 */
bool parseOtbmHeaderAndMapData(
    const uint8_t *&cur, const uint8_t *end, std::vector<uint8_t> &scratch,
    OtbmHeaderParseOut &out, Domain::ChunkedMap *map = nullptr,
    bool *out_truncated = nullptr,
    const OtbmProgressCallback &progress = nullptr);

bool parseTownsNode(const uint8_t *&cur, const uint8_t *end,
                    Domain::ChunkedMap &map, OtbmReadResult &result,
                    std::vector<uint8_t> &scratch, std::string &error);

bool parseWaypointsNode(const uint8_t *&cur, const uint8_t *end,
                        Domain::ChunkedMap &map, OtbmReadResult &result,
                        std::vector<uint8_t> &scratch,
                        std::unordered_set<std::string> &seen_names,
                        std::string &error);

bool parseMapDataAttributes(FastPayload &map_data, uint32_t version,
                            OtbmHeaderParseOut &out,
                            Domain::ChunkedMap *map = nullptr);

struct MergedZoneEntries {
  std::unordered_map<Domain::Position, std::vector<uint16_t>> canary_tiles;
  std::unordered_map<Domain::Position, std::vector<RawFlagZoneEntry>>
      flag_tiles;
  std::unordered_map<Domain::Position, std::vector<RawCustomZoneEntry>>
      custom_nodes;
  std::unordered_set<Domain::Position> positions_with_zones;
};

void mergeBatchIntoMap(OtbmWorkerBatch &batch, Domain::ChunkedMap &map,
                       OtbmReadResult &result, MergedZoneEntries &merged_zones,
                       bool last_duplicate_tile_wins);

} // namespace MapEditor::IO::OtbmFastDetail
