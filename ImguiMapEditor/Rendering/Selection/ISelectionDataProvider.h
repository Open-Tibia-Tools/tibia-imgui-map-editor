#pragma once
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include <cstddef>
#include <cstdint>
#include <functional>

namespace MapEditor {
namespace Rendering {

/**
 * Zero-allocation interface providing selection state to renderers and
 * overlays. Decouples Rendering from concrete SelectionService implementation.
 *
 * Every query is O(1) and performs zero heap allocations, making it safe to
 * invoke inside hot tile/chunk render loops.
 */
class ISelectionDataProvider {
public:
  virtual ~ISelectionDataProvider() = default;

  // === O(1) Zero-Alloc Render-Loop Queries ===

  [[nodiscard]] virtual bool hasSelection() const = 0;

  [[nodiscard]] virtual bool hasSelectedSpawns() const noexcept {
    return hasSelection();
  }

  [[nodiscard]] virtual uint64_t getSelectionRevision() const noexcept {
    return 0u;
  }

  [[nodiscard]] virtual size_t getSelectionCount() const = 0;

  [[nodiscard]] virtual size_t getUniqueTileCount() const {
    return getSelectionCount();
  }

  [[nodiscard]] virtual bool
  hasSelectionAt(const Domain::Position &pos) const = 0;

  [[nodiscard]] virtual bool
  isGroundSelected(const Domain::Position &pos) const = 0;

  [[nodiscard]] virtual bool isItemSelected(const Domain::Position &pos,
                                            uint32_t stackIndex) const = 0;

  [[nodiscard]] virtual bool
  isCreatureSelected(const Domain::Position &pos) const = 0;

  [[nodiscard]] virtual bool
  isSpawnSelected(const Domain::Position &pos) const = 0;

  [[nodiscard]] virtual bool
  isAreaTileSelected(const Domain::Position &pos) const noexcept {
    return isGroundSelected(pos) || isSpawnSelected(pos);
  }

  /**
   * Chunk-granular selection check (cx = world_x >> 5, cy = world_y >> 5).
   * Used by TerrainPass to route only chunks containing selections to
   * renderDynamic() instead of invalidating the full AABB.
   */
  [[nodiscard]] virtual bool hasSelectionInChunk(int32_t cx, int32_t cy,
                                                 int32_t z) const = 0;

  /**
   * O(1) amortized cached AABB bounds. Meaningful when hasSelection() is true.
   */
  [[nodiscard]] virtual Domain::Position getMinBound() const = 0;
  [[nodiscard]] virtual Domain::Position getMaxBound() const = 0;

  // === Zero-Alloc Floor-Filtered Iteration (for overlay rendering) ===

  using EntryCallback = std::function<void(const Domain::Position &pos,
                                           Domain::Selection::EntityType type)>;
  using PositionCallback = std::function<void(const Domain::Position &pos)>;

  virtual void forEachEntryOnFloor(int16_t floor,
                                   const EntryCallback &callback) const = 0;

  virtual void forEachPositionOnFloor(int16_t floor,
                                      const PositionCallback &callback) const {
    if (!callback) {
      return;
    }
    forEachEntryOnFloor(floor, [&callback](const Domain::Position &pos,
                                           Domain::Selection::EntityType) {
      callback(pos);
    });
  }

  // === Non-Virtual Zero-Alloc Convenience Helpers ===

  [[nodiscard]] bool isEmpty() const { return !hasSelection(); }

  [[nodiscard]] bool hasSpawnSelectionAt(const Domain::Position &pos) const {
    return isSpawnSelected(pos);
  }

  [[nodiscard]] bool hasCreatureSelectionAt(const Domain::Position &pos) const {
    return isCreatureSelected(pos);
  }

  [[nodiscard]] bool getSelectionBounds(int32_t &min_x, int32_t &min_y,
                                        int16_t &min_z, int32_t &max_x,
                                        int32_t &max_y, int16_t &max_z) const {
    if (!hasSelection()) {
      return false;
    }
    const Domain::Position lo = getMinBound();
    const Domain::Position hi = getMaxBound();
    min_x = lo.x;
    min_y = lo.y;
    min_z = lo.z;
    max_x = hi.x;
    max_y = hi.y;
    max_z = hi.z;
    return true;
  }
};

} // namespace Rendering
} // namespace MapEditor
