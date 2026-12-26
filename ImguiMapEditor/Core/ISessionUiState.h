#pragma once

namespace MapEditor {

namespace Domain::Search {
struct SearchCanvasPulseTarget;
}

namespace Services::Preview {
class PreviewService;
}

namespace Core {

/**
 * Per-tab camera, floor, and lighting view state preserved across tab switches.
 */
struct SessionViewState {
  float camera_x = 0.0f;
  float camera_y = 0.0f;
  float zoom = 1.0f;
  int current_floor = 7;
  bool lighting_enabled = false;
  int server_light_intensity = 40;
  int server_light_color = 215;
  int client_ambient_percent = 0;
  int ambient_light = 128; // Legacy compat
  bool show_ingame_box = false;
};

/**
 * Per-tab Browse Tile window visibility state preserved across tab switches.
 */
struct BrowseTileState {
  bool is_open = false;
  float split_ratio_v = 0.45f;
  float split_ratio_h = 0.44f;
};

/**
 * Narrow role interface for per-tab UI state (camera/lighting view state,
 * Browse Tile visibility state, and active preview service).
 */
class ISessionUiState {
public:
  virtual ~ISessionUiState() = default;

  [[nodiscard]] virtual SessionViewState &getViewState() = 0;
  [[nodiscard]] virtual const SessionViewState &getViewState() const = 0;
  [[nodiscard]] virtual BrowseTileState &getBrowseTileState() = 0;
  [[nodiscard]] virtual const BrowseTileState &getBrowseTileState() const = 0;
  [[nodiscard]] virtual Services::Preview::PreviewService &
  getPreviewService() = 0;
  [[nodiscard]] virtual const Services::Preview::PreviewService &
  getPreviewService() const = 0;
  [[nodiscard]] virtual const Domain::Search::SearchCanvasPulseTarget &
  getSearchPulseTarget() const = 0;
  virtual void dismissSearchCanvasPulse() = 0;

protected:
  ISessionUiState() = default;
  ISessionUiState(const ISessionUiState &) = default;
  ISessionUiState &operator=(const ISessionUiState &) = default;
  ISessionUiState(ISessionUiState &&) = default;
  ISessionUiState &operator=(ISessionUiState &&) = default;
};

} // namespace Core
} // namespace MapEditor
