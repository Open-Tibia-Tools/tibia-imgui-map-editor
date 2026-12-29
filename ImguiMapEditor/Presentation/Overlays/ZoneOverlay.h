#pragma once

#include "Domain/Zones/ZoneOverlayPrimitive.h"
#include <imgui.h>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class ICoordinateTransformer;
} // namespace MapEditor::Domain

namespace MapEditor::Rendering {

struct ZoneOverlayVisibility {
  bool map_has_zones = false;
  bool show_zones = false;
  bool is_zone_brush_active = false;
  bool show_as_minimap = false;
};

class ZoneOverlay {
public:
  ZoneOverlay() = default;

  [[nodiscard]] static bool shouldRender(const ZoneOverlayVisibility &vis,
                                         float zoom) noexcept;

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Domain::ChunkedMap *map, int16_t floor,
              bool show_zones, bool show_zone_borders = true);
  void setActiveZoneId(uint16_t id) noexcept { active_zone_id_ = id; }
  [[nodiscard]] uint16_t getActiveZoneId() const noexcept {
    return active_zone_id_;
  }

private:
  uint16_t active_zone_id_ = 0;
  std::vector<Domain::ZoneOverlayPrimitive> primitives_;
  std::vector<ImVec2> poly_points_;
};

} // namespace MapEditor::Rendering
