#pragma once

#include "IO/ISpriteSource.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MapEditor::TestSupport {

/**
 * Shared in-memory ISpriteSource stub for headless silhouette and preview
 * CTest binaries.
 */
class MockSpriteSource final : public IO::ISpriteSource {
public:
  IO::DecodedSprite &ensureSprite(uint32_t id, uint16_t w = 32u,
                                  uint16_t h = 32u) {
    auto &spr = sprites_[id];
    if (spr.rgba_data.empty()) {
      spr.width = w;
      spr.height = h;
      spr.rgba_data.assign(static_cast<size_t>(w) * h * 4u, 0u);
    }
    return spr;
  }

  void fillRect(uint32_t id, int x0, int y0, int x1, int y1, uint16_t w = 32u,
                uint16_t h = 32u) {
    auto &spr = ensureSprite(id, w, h);
    const int cx0 = std::max(0, x0);
    const int cy0 = std::max(0, y0);
    const int cx1 = std::min(static_cast<int>(spr.width), x1);
    const int cy1 = std::min(static_cast<int>(spr.height), y1);
    for (int y = cy0; y < cy1; ++y) {
      for (int x = cx0; x < cx1; ++x) {
        const size_t idx =
            (static_cast<size_t>(y) * static_cast<size_t>(spr.width) +
             static_cast<size_t>(x)) *
            4u;
        spr.rgba_data[idx + 0] = 255u;
        spr.rgba_data[idx + 1] = 255u;
        spr.rgba_data[idx + 2] = 255u;
        spr.rgba_data[idx + 3] = 255u;
      }
    }
  }

  void addRect(uint32_t id, int w, int h, int x0, int y0, int x1, int y1) {
    fillRect(id, x0, y0, x1, y1, static_cast<uint16_t>(w),
             static_cast<uint16_t>(h));
  }

  void addRect(uint32_t id, int x0, int y0, int x1, int y1) {
    fillRect(id, x0, y0, x1, y1, 32u, 32u);
  }

  void addSolid(uint32_t id, int w = 32, int h = 32) {
    fillRect(id, 0, 0, w, h, static_cast<uint16_t>(w),
             static_cast<uint16_t>(h));
  }

  void addSolidRange(uint32_t base_id, uint32_t count, int w = 32, int h = 32) {
    for (uint32_t i = 0; i < count; ++i) {
      addSolid(base_id + i, w, h);
    }
  }

  uint32_t getSpriteCount() const override { return 100000u; }
  uint32_t getSignature() const override { return 0x1098u; }
  bool isTransparent() const override { return false; }

  std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t id) const override {
    const auto it = sprites_.find(id);
    return (it == sprites_.end())
               ? std::pair<uint16_t, uint16_t>{32u, 32u}
               : std::pair<uint16_t, uint16_t>{it->second.width,
                                               it->second.height};
  }

  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    const auto it = sprites_.find(id);
    return (it == sprites_.end())
               ? std::nullopt
               : std::optional<IO::DecodedSprite>(it->second);
  }

private:
  std::unordered_map<uint32_t, IO::DecodedSprite> sprites_;
};

} // namespace MapEditor::TestSupport
