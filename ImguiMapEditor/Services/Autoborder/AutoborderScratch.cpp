#include "Services/Autoborder/AutoborderScratch.h"

#include "Domain/Chunk.h"
#include "Domain/Tile.h"
#include <bit>
#include <cstddef>

namespace MapEditor::Services::Autoborder {

void AutoborderScratch::clearScratchMap() noexcept {
  if (!touchedMapMask.empty()) {
    touchedMapMask.forEachPosition([this](const Domain::Position &pos) {
      (void)scratchMap.removeTile(pos);
    });
    touchedMapMask.clear();
  }
}

void AutoborderScratch::clearForPlan() noexcept {
  clearScratchMap();
  footprintMask.clear();
  appliedMask.clear();
  affectedMask.clear();
  readMask.clear();
  interiorMask.clear();
  affectedPositions.clear();
  readPositions.clear();
  appliedPositions.clear();
}

void AutoborderScratch::markTouched(const Domain::Position &pos) {
  (void)touchedMapMask.set(pos);
}

void AutoborderScratch::markTouchedMask(const Domain::ChunkTileMask &mask) {
  (void)touchedMapMask.unionWith(mask);
}

void AutoborderScratch::markTouchedPositions(
    std::span<const Domain::Position> positions) {
  for (const auto &pos : positions) {
    (void)touchedMapMask.set(pos);
  }
}

void AutoborderScratch::cloneReadMask(const Domain::ChunkedMap &sourceMap) {
  readMask.forEachChunk([&](const Domain::ChunkCoord &coord,
                            const Domain::ChunkBitmask32 &bits) {
    if (bits.count == 0u) {
      return;
    }
    const Domain::Chunk *srcChunk =
        sourceMap.getChunk(coord.x, coord.y, coord.z);
    if (!srcChunk || srcChunk->isEmpty()) {
      return;
    }
    const int32_t baseX = coord.x * Domain::Chunk::SIZE;
    const int32_t baseY = coord.y * Domain::Chunk::SIZE;
    for (int ly = 0; ly < Domain::ChunkBitmask32::kDim; ++ly) {
      uint32_t word = bits.rows[static_cast<size_t>(ly)];
      while (word != 0u) {
        const int lx = std::countr_zero(word);
        word &= (word - 1u);
        if (const Domain::Tile *srcTile = srcChunk->getTileUnsafe(lx, ly)) {
          const Domain::Position pos{baseX + lx, baseY + ly, coord.z};
          scratchMap.setTile(pos, srcTile->clone());
          (void)touchedMapMask.set(pos);
        }
      }
    }
  });
}

void AutoborderScratch::cloneReadPositions(
    const Domain::ChunkedMap &sourceMap,
    std::span<const Domain::Position> positions) {
  for (const auto &pos : positions) {
    if (const Domain::Tile *srcTile = sourceMap.getTile(pos)) {
      scratchMap.setTile(pos, srcTile->clone());
      (void)touchedMapMask.set(pos);
    }
  }
}

} // namespace MapEditor::Services::Autoborder
