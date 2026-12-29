#pragma once

#include "Core/Config.h"
#include <cstddef>
#include <cstdint>

namespace MapEditor::Core {

enum class PreviewDetailTier : uint8_t {
  FootprintMaskLod = 0,
  ViewportSpriteLod = 1,
  FullWysiwyg = 2,
};

/**
 * Single source of truth for zoom and tile-budget LOD thresholds shared across
 * MapRenderer, PreviewService, PreviewOverlay, and ActiveStrokeSilhouetteBuilder.
 */
struct RenderLodPolicy {
  static constexpr float kSpriteLodMinTilePx =
      Config::Rendering::TILE_SIZE * Config::Rendering::LOD::THRESHOLD; // 6.4f
  static constexpr float kWysiwygMinTilePx = 8.0f;                      // 0.25f zoom
  static constexpr size_t kMaxWysiwygTiles = 512u;
  static constexpr size_t kMaxWysiwygChunks = 16u;

  [[nodiscard]] static constexpr float tileSizePx(float zoom) noexcept {
    return (zoom > 0.0f) ? (Config::Rendering::TILE_SIZE * zoom) : 0.0f;
  }

  [[nodiscard]] static constexpr bool isFootprintMaskLod(float zoom) noexcept {
    return tileSizePx(zoom) < kSpriteLodMinTilePx;
  }

  [[nodiscard]] static constexpr bool
  isSpriteSilhouetteAllowed(float zoom) noexcept {
    return tileSizePx(zoom) >= kWysiwygMinTilePx;
  }

  [[nodiscard]] static constexpr PreviewDetailTier
  resolvePreviewTier(float zoom, size_t estimatedTiles,
                     size_t estimatedChunks) noexcept {
    const float tile_px = tileSizePx(zoom);
    if (tile_px < kSpriteLodMinTilePx) {
      return PreviewDetailTier::FootprintMaskLod;
    }
    if (tile_px >= kWysiwygMinTilePx &&
        estimatedTiles <= kMaxWysiwygTiles &&
        estimatedChunks <= kMaxWysiwygChunks) {
      return PreviewDetailTier::FullWysiwyg;
    }
    return PreviewDetailTier::ViewportSpriteLod;
  }
};

} // namespace MapEditor::Core
