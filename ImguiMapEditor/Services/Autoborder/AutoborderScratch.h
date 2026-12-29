#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include <span>
#include <vector>

namespace MapEditor::Services::Autoborder {

/**
 * Reusable planning workspace for AutoborderEngine::planInto().
 *
 * Holds a persistent Domain::ChunkedMap (retaining Superchunk/Chunk pages across
 * calls and clearing only touched tiles in O(touched)) plus reusable
 * Domain::ChunkTileMask scratch buffers for branchless 3x3 dilation/erosion
 * without per-call vector/hash-set thrashing.
 */
struct AutoborderScratch {
  Domain::ChunkedMap scratchMap;
  Domain::ChunkTileMask touchedMapMask;
  Domain::ChunkTileMask footprintMask;
  Domain::ChunkTileMask appliedMask;
  Domain::ChunkTileMask affectedMask;
  Domain::ChunkTileMask readMask;
  Domain::ChunkTileMask interiorMask;

  std::vector<Domain::Position> affectedPositions;
  std::vector<Domain::Position> readPositions;
  std::vector<Domain::Position> appliedPositions;

  AutoborderScratch() = default;
  AutoborderScratch(const AutoborderScratch &) = delete;
  AutoborderScratch &operator=(const AutoborderScratch &) = delete;
  AutoborderScratch(AutoborderScratch &&) noexcept = default;
  AutoborderScratch &operator=(AutoborderScratch &&) noexcept = default;

  /**
   * Clears any tiles previously placed in `scratchMap` (O(touched)) and resets
   * all scratch bitmasks and vectors while retaining allocated capacity.
   */
  void clearForPlan() noexcept;

  /**
   * Removes every tile tracked in `touchedMapMask` from `scratchMap` and clears
   * `touchedMapMask`, leaving ChunkedMap page tables warm for reuse.
   */
  void clearScratchMap() noexcept;

  void markTouched(const Domain::Position &pos);
  void markTouchedMask(const Domain::ChunkTileMask &mask);
  void markTouchedPositions(std::span<const Domain::Position> positions);

  /**
   * Chunk-grouped clone of every existing tile in `readMask` from `sourceMap`
   * into `scratchMap`, recording cloned slots in `touchedMapMask`.
   */
  void cloneReadMask(const Domain::ChunkedMap &sourceMap);

  /**
   * Clones every existing tile at `positions` from `sourceMap` into
   * `scratchMap`, recording cloned slots in `touchedMapMask`.
   */
  void cloneReadPositions(const Domain::ChunkedMap &sourceMap,
                          std::span<const Domain::Position> positions);
};

} // namespace MapEditor::Services::Autoborder
