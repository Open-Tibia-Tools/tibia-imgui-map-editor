#pragma once

#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MapEditor::Tests {

struct Rgb {
  uint8_t r;
  uint8_t g;
  uint8_t b;
};

class SyntheticSpriteSource final : public IO::ISpriteSource {
public:
  void addRgba(uint32_t id, uint16_t w, uint16_t h, std::vector<uint8_t> rgba) {
    IO::DecodedSprite sp;
    sp.width = w;
    sp.height = h;
    sp.rgba_data = std::move(rgba);
    sprites_[id] = std::move(sp);
  }
  uint32_t getSpriteCount() const override {
    return static_cast<uint32_t>(sprites_.size());
  }
  uint32_t getSignature() const override { return 1u; }
  bool isTransparent() const override { return true; }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = sprites_.find(id);
    return it == sprites_.end() ? std::nullopt
                                : std::optional<IO::DecodedSprite>(it->second);
  }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
    auto it = sprites_.find(id);
    return it == sprites_.end()
               ? std::pair<uint16_t, uint16_t>{32u, 32u}
               : std::pair<uint16_t, uint16_t>{it->second.width,
                                               it->second.height};
  }

private:
  std::unordered_map<uint32_t, IO::DecodedSprite> sprites_;
};

inline void setPx(std::vector<uint8_t> &rgba, int x, int y, Rgb c,
                  uint8_t a = 255) {
  const size_t i =
      (static_cast<size_t>(y) * 32u + static_cast<size_t>(x)) * 4u;
  rgba[i] = c.r;
  rgba[i + 1] = c.g;
  rgba[i + 2] = c.b;
  rgba[i + 3] = a;
}

inline std::vector<uint8_t> makeBrickRgba(bool vertical,
                                          float mud_fraction = 0.0f,
                                          bool with_window = false) {
  std::vector<uint8_t> rgba(32u * 32u * 4u, 0u);
  const Rgb b1{178, 108, 82}, b2{156, 88, 66}, b3{194, 126, 98},
      mortar{112, 82, 68};
  const Rgb mud1{92, 98, 46}, mud2{76, 82, 42}, frame{196, 178, 134},
      glass{52, 46, 40};
  const int mud_start_y = static_cast<int>(32.0f * (1.0f - mud_fraction));
  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      if (x == 0 || y == 0 || x == 31 || y == 31) {
        setPx(rgba, x, y, {10, 10, 10});
        continue;
      }
      const int u = vertical ? y : x;
      const int v = vertical ? x : y;
      const bool is_mortar =
          (v % 8 == 0) || (((u + ((v / 8) % 2) * 8) % 16) == 0);
      Rgb c = is_mortar
                  ? mortar
                  : ((u + v * 3) % 3 == 0 ? b1 : ((u + v) % 2 == 0 ? b2 : b3));
      if (mud_fraction > 0.0f && y >= mud_start_y &&
          ((x + y) % 5 != 0 || y > mud_start_y + 2)) {
        c = ((x * 7 + y * 3) % 2 == 0) ? mud1 : mud2;
      }
      if (with_window && x >= 6 && x < 26 && y >= 6 && y < 25) {
        const bool is_frame = (x <= 7 || x >= 24 || y <= 7 || y >= 23);
        c = is_frame ? frame : glass;
      }
      setPx(rgba, x, y, c);
    }
  }
  return rgba;
}

inline std::vector<uint8_t> makeGrayStoneRgba(int y_start) {
  std::vector<uint8_t> rgba(32u * 32u * 4u, 0u);
  const Rgb s1{132, 134, 136}, s2{110, 112, 114}, s3{154, 156, 158},
      joint{68, 70, 72};
  for (int y = y_start; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      const bool is_joint =
          (y % 8 == 0) || (((x + ((y / 8) % 2) * 6) % 12) == 0);
      const Rgb c =
          is_joint ? joint
                   : ((x + y * 3) % 3 == 0 ? s1 : ((x + y) % 2 == 0 ? s2 : s3));
      setPx(rgba, x, y, c);
    }
  }
  return rgba;
}

inline std::vector<uint8_t> makeSolidNoiseRgba(Rgb base, int variation = 4) {
  std::vector<uint8_t> rgba(32u * 32u * 4u, 0u);
  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      const int d = (((x * 13 + y * 7) % 3) - 1) * variation;
      auto ch = [](int v) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(v, 0, 255));
      };
      setPx(rgba, x, y, {ch(base.r + d), ch(base.g + d), ch(base.b + d)});
    }
  }
  return rgba;
}

inline std::vector<uint8_t> makeOutlinedSolid(Rgb fill) {
  std::vector<uint8_t> rgba(32u * 32u * 4u, 0u);
  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      const bool edge = (x == 0 || y == 0 || x == 31 || y == 31);
      setPx(rgba, x, y, edge ? Rgb{0, 0, 0} : fill);
    }
  }
  return rgba;
}

inline std::vector<uint8_t> makeWoodWallRgba() {
  std::vector<uint8_t> rgba(32u * 32u * 4u, 0u);
  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      const Rgb c =
          (x % 6 == 0) ? Rgb{56, 34, 18}
                       : ((y % 4 == 0) ? Rgb{86, 52, 28} : Rgb{108, 68, 38});
      setPx(rgba, x, y, c);
    }
  }
  return rgba;
}

inline std::unique_ptr<Domain::Item> makeTyped(uint16_t sid,
                                               const Domain::ItemType *def) {
  auto item = std::make_unique<Domain::Item>(sid);
  item->setType(def);
  return item;
}

} // namespace MapEditor::Tests
