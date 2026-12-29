#pragma once

#include "Domain/LightTypes.h"
#include "Rendering/Light/LightCache.h"
#include "Rendering/Light/LightGatherer.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace MapEditor::Rendering {

/**
 * Tibia/OTClient Euclidean light distance attenuation in tile units.
 * Returns normalized intensity in [0.01, 1.0], or 0.0 when outside radius /
 * below cutoff.
 */
[[nodiscard]] inline float computeLightAttenuation(float distance_tiles,
                                                   float radius_tiles) noexcept {
  if (radius_tiles <= 0.0f || distance_tiles > radius_tiles) {
    return 0.0f;
  }
  const float intensity = (-distance_tiles + radius_tiles) * 0.2f;
  if (intensity < 0.01f) {
    return 0.0f;
  }
  return std::min(intensity, 1.0f);
}

[[nodiscard]] inline float
computeLightAttenuationSq(float dist_sq_tiles, float radius_tiles) noexcept {
  if (radius_tiles <= 0.0f || dist_sq_tiles > radius_tiles * radius_tiles) {
    return 0.0f;
  }
  return computeLightAttenuation(std::sqrt(dist_sq_tiles), radius_tiles);
}

void computeChunkLightLayers(CachedLightGrid &grid,
                             const std::vector<FloorLightLayer> &layers,
                             const Domain::LightConfig &config,
                             int32_t chunk_x, int32_t chunk_y);

} // namespace MapEditor::Rendering
