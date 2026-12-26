#pragma once

#include "Core/TeleportPreviewTypes.h"
#include "Domain/Position.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace UI::Properties {

enum class TeleportDestStatus : uint8_t {
  Unset = 0,
  OutOfBounds,
  VoidTile,
  Blocking,
  Walkable,
};

enum class TeleportPreviewTab : uint8_t {
  Game = 0,
  Minimap = 1,
};

/**
 * Per-window UI tab & zoom state for TeleportPreviewWidget's Game/Minimap tabs.
 * All GPU FBO caching lives in Rendering::TeleportPreviewRenderer.
 */
struct TeleportPreviewState {
  static constexpr int kDefaultMinimapZoomIndex = 1; // zoom_step 12 (120x88)
  static constexpr std::array<int, 3> kMinimapZoomSteps = {10, 12, 14};
  static constexpr std::array<float, 3> kMinimapTilesPerPixel = {0.5f, 0.25f,
                                                                 0.125f};

  TeleportPreviewTab active_tab = TeleportPreviewTab::Game;
  std::optional<TeleportPreviewTab> requested_tab;
  int minimap_zoom_index = kDefaultMinimapZoomIndex;

  void reset() noexcept {
    active_tab = TeleportPreviewTab::Game;
    requested_tab = TeleportPreviewTab::Game;
    minimap_zoom_index = kDefaultMinimapZoomIndex;
  }

  void selectTab(TeleportPreviewTab tab) noexcept {
    active_tab = tab;
    requested_tab = tab;
  }

  [[nodiscard]] int resolveMinimapZoomStep() const noexcept {
    const int idx = std::clamp(
        minimap_zoom_index, 0,
        static_cast<int>(kMinimapZoomSteps.size()) - 1);
    return kMinimapZoomSteps[static_cast<size_t>(idx)];
  }

  [[nodiscard]] float resolveMinimapTilesPerPixel() const noexcept {
    const int idx = std::clamp(
        minimap_zoom_index, 0,
        static_cast<int>(kMinimapTilesPerPixel.size()) - 1);
    return kMinimapTilesPerPixel[static_cast<size_t>(idx)];
  }
};

struct TeleportPreviewDimensions {
  float width = 0.0f;
  float height = 0.0f;
};

struct TeleportPreviewContext {
  const Domain::ChunkedMap *map = nullptr;
  const Core::TeleportPreviewProvider *provider = nullptr;
  TeleportPreviewState *state = nullptr;
  bool picking_active = false;
  bool compact = false; // false: 15x11 + Game/Minimap tabs; true: 5x5 Game only
  bool responsive_fit = false; // true: scale dynamically to avail_w & avail_h at 15:11
};

struct TeleportActionButtonsResult {
  bool pick_on_map = false;
  bool go_to_destination = false;
};

[[nodiscard]] TeleportDestStatus evaluateTeleportDestination(
    const Domain::ChunkedMap *map,
    const std::optional<Domain::Position> &dest) noexcept;

// Computes responsive 15:11 preview dimensions from available width and height,
// clamping cleanly to a 180x132 floor when height is short so scroll containers
// remain legible, and expanding smoothly past 480x352 as space grows.
[[nodiscard]] TeleportPreviewDimensions
computeResponsiveTeleportPreviewSize(float avail_w, float avail_h) noexcept;

// Renders the read-only 15x11 Game/Minimap tabbed preview centered on `dest`.
void renderTeleportPreview(const std::optional<Domain::Position> &dest,
                           const TeleportPreviewContext &ctx);

// Renders the 2 dedicated full-width action buttons directly below the 15x11
// Teleport preview: [Pick from map] and [Go to destination].
[[nodiscard]] TeleportActionButtonsResult
renderTeleportActionButtons(bool picking_active, bool can_go_to,
                            const char *go_to_disabled_tooltip);

// Renders the compact floating viewport status banner while teleport map
// picking is active. Returns true when Cancel or Esc is triggered.
[[nodiscard]] bool renderTeleportPickBanner(bool modal_popup_open);

} // namespace UI::Properties
} // namespace MapEditor
