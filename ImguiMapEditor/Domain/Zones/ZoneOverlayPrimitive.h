#pragma once

#include "../Position.h"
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
