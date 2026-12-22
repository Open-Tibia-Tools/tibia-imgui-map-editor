#pragma once

#include <cstdint>
#include <string>

namespace MapEditor::Domain {

enum class ActiveMapScopedBrush : uint8_t {
  None = 0,
  House,
  HouseExit,
  Waypoint,
  Zone,
};

/**
 * Per-tab snapshot of map-scoped brush targets and entity palette selections,
 * saved when leaving a tab and validated/restored when switching back.
 */
struct MapBrushSessionState {
  uint32_t house_id = 0;
  bool house_exit_mode = false;
  std::string waypoint_name;
  uint16_t zone_id = 0;
  std::string zone_name;
  uint32_t town_id = 0;
  ActiveMapScopedBrush active_brush = ActiveMapScopedBrush::None;
};

} // namespace MapEditor::Domain
