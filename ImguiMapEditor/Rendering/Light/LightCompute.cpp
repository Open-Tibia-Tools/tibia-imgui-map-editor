#include "Rendering/Light/LightCompute.h"
#include "Rendering/Light/LightColorPalette.h"
#include "Rendering/Light/LightManager.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>

namespace MapEditor {
namespace Rendering {
namespace {

struct PaletteRgbFloat {
  float r = 0.0f;
  float g = 0.0f;
  float b = 0.0f;
};

const std::array<PaletteRgbFloat, 256> &paletteTable() {
  static const std::array<PaletteRgbFloat, 256> table = []() {
    std::array<PaletteRgbFloat, 256> out{};
    for (int i = 0; i < 256; ++i) {
      LightColorPalette::from8bitFloat(static_cast<uint8_t>(i), out[i].r,
                                       out[i].g, out[i].b);
    }
    return out;
  }();
  return table;
}

const std::array<std::array<std::array<float, 32>, 32>, 32> &falloffTable() {
  static const auto table = []() {
    auto out =
        std::make_unique<std::array<std::array<std::array<float, 32>, 32>, 32>>();
    for (int r = 1; r < 32; ++r) {
      const float radius_sq = static_cast<float>(r * r);
      for (int dy = 0; dy <= r; ++dy) {
        for (int dx = 0; dx <= r; ++dx) {
          const float dist_sq = static_cast<float>(dx * dx + dy * dy);
          if (dist_sq > radius_sq) continue;
          const float distance = std::sqrt(dist_sq);
          float intensity = (-distance + static_cast<float>(r)) * 0.2f;
          if (intensity < 0.01f) continue;
          if (intensity > 1.0f) intensity = 1.0f;
          (*out)[r][dx][dy] = intensity;
        }
      }
    }
    return out;
  }();
  return *table;
}

uint32_t computeAmbientPacked(const Domain::LightConfig &config) {
  const auto &pal = paletteTable()[config.ambient_color];
  const float scale = config.ambient_level / 255.0f;
  const uint8_t base_r = static_cast<uint8_t>(pal.r * scale * 255.0f);
  const uint8_t base_g = static_cast<uint8_t>(pal.g * scale * 255.0f);
  const uint8_t base_b = static_cast<uint8_t>(pal.b * scale * 255.0f);
  return static_cast<uint32_t>(base_r) |
         (static_cast<uint32_t>(base_g) << 8) |
         (static_cast<uint32_t>(base_b) << 16) | (255u << 24);
}

void accumulateLights(CachedLightGrid &grid,
                      const std::vector<Domain::LightSource> &lights,
                      int32_t chunk_x, int32_t chunk_y) {
  if (lights.empty()) {
    return;
  }

  const auto &pal = paletteTable();
  const auto &falloff = falloffTable();
  const int chunk_start_x = chunk_x * 32;
  const int chunk_start_y = chunk_y * 32;

  for (const auto &light : lights) {
    const int radius = light.intensity;
    if (radius <= 0) continue;
    const int min_x = std::max(0, light.x - radius - chunk_start_x);
    const int max_x = std::min(31, light.x + radius - chunk_start_x);
    const int min_y = std::max(0, light.y - radius - chunk_start_y);
    const int max_y = std::min(31, light.y + radius - chunk_start_y);
    if (min_x > max_x || min_y > max_y) continue;

    const auto &lc = pal[light.color];
    const bool use_lut = (radius < 32);
    const float radius_sq = static_cast<float>(radius * radius);

    for (int y = min_y; y <= max_y; ++y) {
      const int dy = (chunk_start_y + y) - light.y;
      const int ady = std::abs(dy);
      for (int x = min_x; x <= max_x; ++x) {
        const int dx = (chunk_start_x + x) - light.x;
        float intensity = 0.0f;
        if (use_lut) {
          intensity = falloff[radius][std::abs(dx)][ady];
          if (intensity <= 0.0f) continue;
        } else {
          const float dist_sq = static_cast<float>(dx * dx + dy * dy);
          if (dist_sq > radius_sq) continue;
          intensity = (-std::sqrt(dist_sq) + static_cast<float>(radius)) * 0.2f;
          if (intensity < 0.01f) continue;
          if (intensity > 1.0f) intensity = 1.0f;
        }

        uint32_t &pixel = grid.pixels[y * 32 + x];
        const int r = std::max(static_cast<int>(pixel & 0xFFu),
                               static_cast<int>(lc.r * intensity * 255.0f));
        const int g = std::max(static_cast<int>((pixel >> 8) & 0xFFu),
                               static_cast<int>(lc.g * intensity * 255.0f));
        const int b = std::max(static_cast<int>((pixel >> 16) & 0xFFu),
                               static_cast<int>(lc.b * intensity * 255.0f));

        pixel = static_cast<uint32_t>(std::min(r, 255)) |
                (static_cast<uint32_t>(std::min(g, 255)) << 8) |
                (static_cast<uint32_t>(std::min(b, 255)) << 16) | (255u << 24);
      }
    }
  }
}

} // namespace

void computeChunkLightSingle(CachedLightGrid &grid,
                             const std::vector<Domain::LightSource> &lights,
                             const Domain::LightConfig &config,
                             int32_t chunk_x, int32_t chunk_y) {
  const uint32_t ambient_packed = computeAmbientPacked(config);
  grid.pixels.fill(ambient_packed);
  grid.uniform_ambient = lights.empty();
  if (lights.empty()) {
    return;
  }
  accumulateLights(grid, lights, chunk_x, chunk_y);
}

void computeChunkLightLayers(CachedLightGrid &grid,
                             const std::vector<FloorLightLayer> &layers,
                             const Domain::LightConfig &config,
                             int32_t chunk_x, int32_t chunk_y) {
  const uint32_t ambient_packed = computeAmbientPacked(config);
  grid.pixels.fill(ambient_packed);

  bool any_lights = false;
  for (const auto &layer : layers) {
    if (!layer.lights.empty()) {
      any_lights = true;
      break;
    }
  }
  grid.uniform_ambient = !any_lights;
  if (!any_lights) {
    return;
  }

  for (size_t li = 0; li < layers.size(); ++li) {
    const FloorLightLayer &layer = layers[li];
    // Reset texels occluded by opaque/full-ground tiles on upper floors back
    // to ambient before adding this floor's own lights (matches OTClient).
    if (li > 0 && layer.has_any_shade) {
      for (int y = 0; y < 32; ++y) {
        uint32_t bits = layer.shade_mask[y];
        while (bits != 0u) {
          const int x = std::countr_zero(bits);
          grid.pixels[y * 32 + x] = ambient_packed;
          bits &= (bits - 1u);
        }
      }
    }
    accumulateLights(grid, layer.lights, chunk_x, chunk_y);
  }
}

void LightManager::computeChunkLight(
    CachedLightGrid &grid, const std::vector<Domain::LightSource> &lights,
    const Domain::LightConfig &config, int32_t chunk_x, int32_t chunk_y) {
  computeChunkLightSingle(grid, lights, config, chunk_x, chunk_y);
}

} // namespace Rendering
} // namespace MapEditor
