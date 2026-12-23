/**
 * @file BorderLookupService.cpp
 * @brief Implementation of border lookup table initialization and utilities.
 */

#include "BorderLookupService.h"

namespace MapEditor {
namespace Services {
namespace Brushes {

#include "BorderLookupTable.inc"

BorderLookupService::BorderLookupService() = default;

uint32_t BorderLookupService::getBorderTypes(TileNeighbor neighbors) const noexcept {
  return kBorderLookupTable[static_cast<uint8_t>(neighbors)];
}

BorderLookupService::UnpackedEdges
BorderLookupService::unpackFast(uint32_t packed) noexcept {
  UnpackedEdges out{};
  for (int i = 0; i < 4; ++i) {
    const auto edge = static_cast<EdgeType>((packed >> (i * 8)) & 0xFFu);
    if (edge != EdgeType::None) {
      out.edges[out.count++] = edge;
    }
  }
  return out;
}

std::vector<EdgeType> BorderLookupService::unpack(uint32_t packed) {
  return ::MapEditor::Brushes::unpackEdgeTypes(packed);
}

} // namespace Brushes
} // namespace Services
} // namespace MapEditor
