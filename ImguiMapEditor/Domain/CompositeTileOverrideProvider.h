#pragma once

#include "Domain/ITileOverrideProvider.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace MapEditor::Domain {

/**
 * Non-owning two-layer composition of ITileOverrideProvider instances
 * (primary takes precedence over secondary, e.g. live Brush/Paste preview
 * over Advanced Replace live preview).
 */
class CompositeTileOverrideProvider final : public ITileOverrideProvider {
public:
  CompositeTileOverrideProvider() = default;
  CompositeTileOverrideProvider(const ITileOverrideProvider *primary,
                                const ITileOverrideProvider *secondary) noexcept
      : primary_(primary), secondary_(secondary) {}

  void setProviders(const ITileOverrideProvider *primary,
                    const ITileOverrideProvider *secondary) noexcept {
    if (primary_ != primary || secondary_ != secondary) {
      primary_ = primary;
      secondary_ = secondary;
      if (++generation_ == 0u) {
        generation_ = 1u;
      }
    }
  }

  [[nodiscard]] bool hasOverridesInChunk(int32_t chunk_x, int32_t chunk_y,
                                         int16_t floor_z) const noexcept override {
    return (primary_ &&
            primary_->hasOverridesInChunk(chunk_x, chunk_y, floor_z)) ||
           (secondary_ &&
            secondary_->hasOverridesInChunk(chunk_x, chunk_y, floor_z));
  }

  [[nodiscard]] const Tile *
  findOverrideTile(int32_t x, int32_t y, int16_t z) const noexcept override {
    const TileOverrideView view = resolveOverride(x, y, z);
    return (view.kind == TileOverrideKind::Replace) ? view.tile : nullptr;
  }

  [[nodiscard]] TileOverrideView
  resolveOverride(int32_t x, int32_t y, int16_t z) const noexcept override {
    if (primary_) {
      const TileOverrideView pv = primary_->resolveOverride(x, y, z);
      if (pv.kind != TileOverrideKind::None) {
        return pv;
      }
    }
    return secondary_ ? secondary_->resolveOverride(x, y, z)
                      : TileOverrideView{};
  }

  void collectOverrideChunks(
      int32_t min_cx, int32_t min_cy, int32_t max_cx, int32_t max_cy,
      int16_t floor_z,
      std::vector<std::pair<int32_t, int32_t>> &out_chunks) const override {
    const size_t start = out_chunks.size();
    if (primary_) {
      primary_->collectOverrideChunks(min_cx, min_cy, max_cx, max_cy, floor_z,
                                      out_chunks);
    }
    if (secondary_) {
      secondary_->collectOverrideChunks(min_cx, min_cy, max_cx, max_cy, floor_z,
                                        out_chunks);
    }
    if (out_chunks.size() - start > 1u) {
      const auto begin_it = out_chunks.begin() + static_cast<ptrdiff_t>(start);
      std::sort(begin_it, out_chunks.end());
      out_chunks.erase(std::unique(begin_it, out_chunks.end()),
                       out_chunks.end());
    }
  }

  [[nodiscard]] bool
  hasCreatureOverridesInChunk(int32_t chunk_x, int32_t chunk_y,
                              int16_t floor_z) const noexcept override {
    return (primary_ &&
            primary_->hasCreatureOverridesInChunk(chunk_x, chunk_y, floor_z)) ||
           (secondary_ &&
            secondary_->hasCreatureOverridesInChunk(chunk_x, chunk_y, floor_z));
  }

  [[nodiscard]] uint64_t getOverrideRevision() const noexcept override {
    uint64_t h = mix64(generation_);
    h = mix64(h ^ (primary_ ? primary_->getOverrideRevision() : 0u));
    h = mix64(h ^ (secondary_ ? secondary_->getOverrideRevision() : 0u));
    return h == 0u ? 1u : h;
  }

  void collectOverridePositionsInChunk(
      int32_t chunk_x, int32_t chunk_y, int16_t floor_z,
      std::vector<Position> &out_positions) const override {
    const size_t start = out_positions.size();
    if (primary_) {
      primary_->collectOverridePositionsInChunk(chunk_x, chunk_y, floor_z,
                                                out_positions);
    }
    if (secondary_) {
      secondary_->collectOverridePositionsInChunk(chunk_x, chunk_y, floor_z,
                                                  out_positions);
    }
    if (out_positions.size() - start > 1u) {
      const auto begin_it =
          out_positions.begin() + static_cast<ptrdiff_t>(start);
      std::sort(begin_it, out_positions.end());
      out_positions.erase(std::unique(begin_it, out_positions.end()),
                          out_positions.end());
    }
  }

private:
  [[nodiscard]] static constexpr uint64_t mix64(uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
  }

  const ITileOverrideProvider *primary_ = nullptr;
  const ITileOverrideProvider *secondary_ = nullptr;
  uint64_t generation_ = 1u;
};

} // namespace MapEditor::Domain
