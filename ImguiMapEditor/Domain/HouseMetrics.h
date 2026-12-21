#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace MapEditor::Domain {

class Tile;

[[nodiscard]] bool isHouseTileBlocking(const Tile *tile) noexcept;

[[nodiscard]] size_t computeHouseWalkableSize(
    const ChunkedMap &map, const House &house,
    const std::unordered_map<uint32_t, size_t> *fallback_sizes = nullptr);

[[nodiscard]] std::unordered_map<uint32_t, size_t>
computeFallbackHouseWalkableSizes(const ChunkedMap &map);

} // namespace MapEditor::Domain
