#pragma once

#include <cstdint>

namespace MapEditor::Domain {

struct MinimapViewState {
  double center_x = 0.0;
  double center_y = 0.0;
  int16_t floor = 7;
  int zoom_step = 8; // 0..15, step 8 == 1:1 (1.0 tile/px)
  bool show_all_floors = true;
  bool tracking_main_camera = true;
  bool sync_camera_zoom = false;
  bool initialized = false;
};

} // namespace MapEditor::Domain
