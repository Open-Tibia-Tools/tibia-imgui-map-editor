#pragma once

#include <cstdint>

namespace MapEditor::Domain {

class Tile;

/**
 * Pure read-only virtual tile override provider for non-destructive
 * in-pipeline rendering previews (e.g. Advanced Replace Live Preview).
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
};

} // namespace MapEditor::Domain
