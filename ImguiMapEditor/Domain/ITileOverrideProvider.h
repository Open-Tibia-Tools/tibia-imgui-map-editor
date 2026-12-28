#pragma once

#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace MapEditor::Domain {

class Item;
class Tile;

enum class TileOverrideKind : uint8_t {
  None = 0,    // No override; render underlying ChunkedMap tile
  Replace = 1, // Render `tile` instead of underlying ChunkedMap tile
  Delete = 2,  // Underlying tile is deleted; render nothing at (x, y, z)
};

/**
 * Pure read-only single-lookup visual override description for one tile.
 * Keeps Domain/ and Rendering/ free of Preview-layer concepts while avoiding
 * inner-loop virtual/hash lookups during dynamic chunk rendering.
 */
struct TileOverrideView {
  TileOverrideKind kind = TileOverrideKind::None;
  const Tile *tile = nullptr;
  const Item *underlay_ground = nullptr;
  float translucent_alpha = 1.0f;
  bool hide_doomed = false;
  bool ground_translucent = false;
  bool ground_doomed = false;
  bool creature_translucent = false;
  bool creature_doomed = false;
  bool tint_invalid = false;
  uint64_t translucent_item_mask = 0u;
  uint64_t doomed_item_mask = 0u;
  bool tail_items_translucent = false;
  bool tail_items_doomed = false;

  [[nodiscard]] constexpr bool isItemTranslucent(size_t idx) const noexcept {
    return idx < 64u ? ((translucent_item_mask & (uint64_t{1} << idx)) != 0u)
                     : tail_items_translucent;
  }

  [[nodiscard]] constexpr bool isItemDoomed(size_t idx) const noexcept {
    return idx < 64u ? ((doomed_item_mask & (uint64_t{1} << idx)) != 0u)
                     : tail_items_doomed;
  }

  [[nodiscard]] constexpr bool hasAnyDoomedItem() const noexcept {
    return doomed_item_mask != 0u || tail_items_doomed;
  }
};

/**
 * Pure read-only virtual tile override provider for non-destructive
 * in-pipeline rendering previews (e.g. Advanced Replace Live Preview,
 * WYSIWYG Brush / Paste / Drag Preview).
 *
 * Allows TerrainPass / TileRenderer to substitute virtual per-tile state
 * during dynamic rendering without mutating ChunkedMap or baking overrides
 * into static GPU chunk VBO caches.
 */
class ITileOverrideProvider {
public:
  virtual ~ITileOverrideProvider() = default;

  [[nodiscard]] virtual bool
  hasOverridesInChunk(int32_t chunk_x, int32_t chunk_y,
                      int16_t floor_z) const noexcept = 0;

  [[nodiscard]] virtual const Tile *
  findOverrideTile(int32_t x, int32_t y, int16_t z) const noexcept = 0;

  [[nodiscard]] virtual TileOverrideView
  resolveOverride(int32_t x, int32_t y, int16_t z) const noexcept {
    const Tile *t = findOverrideTile(x, y, z);
    if (!t) {
      return {};
    }
    return TileOverrideView{
        .kind = TileOverrideKind::Replace,
        .tile = t,
    };
  }

  /**
   * Appends chunk coordinates (cx, cy) that contain overrides on `floor_z`
   * within [min_cx..max_cx] x [min_cy..max_cy], enabling virtual tile rendering
   * in empty void where ChunkedMap has no allocated Chunk.
   */
  virtual void collectOverrideChunks(
      int32_t /*min_cx*/, int32_t /*min_cy*/, int32_t /*max_cx*/,
      int32_t /*max_cy*/, int16_t /*floor_z*/,
      std::vector<std::pair<int32_t, int32_t>> & /*out_chunks*/) const {}

  /**
   * Returns true when any overridden tile in (chunk_x, chunk_y, floor_z)
   * contains a creature so TileRenderer activates the 4-stage diagonal railing
   * pass even on creatureless base chunks.
   */
  [[nodiscard]] virtual bool
  hasCreatureOverridesInChunk(int32_t /*chunk_x*/, int32_t /*chunk_y*/,
                              int16_t /*floor_z*/) const noexcept {
    return false;
  }

  /**
   * Monotonic revision token that changes whenever the effective overrides
   * represented by this provider change (e.g. rebuild or composite provider
   * swap), enabling O(1) cache validation for downstream overlays.
   */
  [[nodiscard]] virtual uint64_t getOverrideRevision() const noexcept {
    return 0u;
  }

  /**
   * Appends world positions of overridden tiles inside (chunk_x, chunk_y,
   * floor_z), allowing chunk-scoped overlays to visit only overridden cells
   * in O(overridden tiles) instead of scanning all 32x32 chunk coordinates.
   */
  virtual void collectOverridePositionsInChunk(
      int32_t chunk_x, int32_t chunk_y, int16_t floor_z,
      std::vector<Position> &out_positions) const {
    (void)chunk_x;
    (void)chunk_y;
    (void)floor_z;
    (void)out_positions;
  }
};

} // namespace MapEditor::Domain
