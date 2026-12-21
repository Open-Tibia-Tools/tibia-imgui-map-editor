#pragma once

#include "Domain/OpaqueTileData.h"
#include "Domain/Position.h"
#include "IO/Otbm/OtbmFastReader.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Domain {
class Item;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::IO::OtbmFastDetail {

inline constexpr size_t kMaxOtbmWarnings = 256;
inline constexpr int kMaxOpaqueNodeDepth = 1024;

void appendOtbmWarning(std::vector<std::string> &warnings,
                       const std::string &message);

void mergeOtbmWarnings(std::vector<std::string> &dst,
                       const std::vector<std::string> &src);

std::string formatTilePos(const Domain::Position &pos);

/**
 * Capture a complete OTBM node starting at its opening 0xFE byte, including
 * its unescaped payload bytes (excluding nodeType) and all recursive children.
 * Advances *out_after right past the matching closing 0xFF byte.
 */
bool captureOpaqueNodeFromStart(const uint8_t *node_start, const uint8_t *end,
                                std::vector<uint8_t> &scratch,
                                Domain::OpaqueChildNode &out,
                                const uint8_t **out_after = nullptr,
                                int depth = 0);

Domain::InvalidZoneState &ensureTileOpaqueData(Domain::Tile &tile);

size_t countItemsRecursive(const Domain::Item &item) noexcept;
size_t countItemsOnTile(const Domain::Tile &tile) noexcept;

/**
 * Read known fixed-size OTBM item attributes (16..21) into opaque_attributes
 * so subsequent valid attributes (e.g. ActionId after Duration) are not lost.
 * Returns false if truncated.
 */
bool readKnownOpaqueItemAttr(FastPayload &p, uint8_t attr, Domain::Item &item);

/**
 * Lowercase ASCII helper for case-insensitive waypoint deduplication.
 */
std::string toLowerAscii(std::string_view input);

/**
 * Parse a Canary OTBM_TILE_ZONE child node, preserving malformed or nested
 * variants recursively as opaque child nodes.
 */
bool parseTileZoneChild(const uint8_t *child_node_start, const uint8_t *&cur,
                        const uint8_t *end, FastPayload &child,
                        Domain::Tile &tile, std::vector<uint8_t> &scratch,
                        OtbmWorkerBatch &batch);

} // namespace MapEditor::IO::OtbmFastDetail
