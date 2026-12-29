#pragma once

#include "Domain/Position.h"
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace MapEditor::Domain {

struct TileCellOverlayPrimitive {
  Position pos;
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  uint8_t a = 96;
  bool has_secondary = false;
  uint8_t r2 = 0;
  uint8_t g2 = 0;
  uint8_t b2 = 0;
  uint8_t border_mask = 0; // bit0=N, bit1=S, bit2=W, bit3=E
  bool is_active = false;
};

struct RectRegionOverlayPrimitive {
  Position min_pos;
  Position max_pos;
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  uint8_t a = 80;
  std::string label;
};

struct PolygonRegionOverlayPrimitive {
  int16_t floor = 7;
  std::vector<std::pair<int32_t, int32_t>> vertices;
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  uint8_t a = 80;
  std::string label;
};

struct ZoneClusterLabelPrimitive {
  Position pos;
  std::string text;
  uint8_t r = 255;
  uint8_t g = 255;
  uint8_t b = 255;
  uint8_t a = 255;
};

using ZoneOverlayPrimitive =
    std::variant<TileCellOverlayPrimitive, RectRegionOverlayPrimitive,
                 PolygonRegionOverlayPrimitive, ZoneClusterLabelPrimitive>;

} // namespace MapEditor::Domain
