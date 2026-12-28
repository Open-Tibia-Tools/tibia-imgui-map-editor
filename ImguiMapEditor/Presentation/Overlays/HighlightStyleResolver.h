#pragma once

#include "Core/HighlightSettings.h"
#include <imgui.h>

namespace MapEditor::Presentation {

/**
 * Presentation-ready visual parameters for GPU silhouette overlays, outer area
 * perimeters, marquee/lasso gestures, and search target beacons.
 *
 * Intentionally independent of SilhouetteImGuiBridge.h so callers map into
 * SilhouetteOverlayStyle cleanly without extra header coupling.
 */
struct HighlightOverlayVisuals {
  ImU32 outline_color = 0;
  ImU32 halo_color = 0;
  ImU32 wash_color = 0;
  ImU32 hatch_color = 0;
  ImU32 perimeter_core_color = 0;
  ImU32 perimeter_halo_color = 0;
  ImU32 marquee_fill_color = 0;

  float halo_width_px = 3.0f;
  float core_width_px = 1.8f;
  float hatch_width_px = 1.0f;
  float perimeter_core_width_px = 1.4f;
  float perimeter_halo_width_px = 2.6f;
  float hatch_period_world_px = 4.0f;

  float pulse_intensity = 0.0f;
  int max_search_radius = 4;

  bool is_modern = false;
  bool needs_search_reticle = false;
};

/**
 * Resolves Presentation-layer highlight visuals from Core::HighlightSettings,
 * Utils/HighlightPalette, and an explicit clock timestamp `now_sec`.
 *
 * - Passing `settings == nullptr` safely falls back to HighlightMode::Classic
 *   (preserving standalone overlay unit/GL tests without OverlayManager).
 * - Passing `elapsed_override_sec >= 0.0f` drives one-shot envelopes such as
 *   SearchTarget's 2.0s active pulse -> 0.5s cosine settle.
 */
[[nodiscard]] HighlightOverlayVisuals resolveHighlightVisuals(
    const Core::HighlightSettings *settings, Core::HighlightContext ctx,
    float zoom, double now_sec, bool is_xray = false,
    float elapsed_override_sec = -1.0f) noexcept;

/**
 * Convenience overload sampling the unified ImGui::GetTime() clock (returns
 * 0.0 safely when called without an active ImGui context in headless tests).
 */
[[nodiscard]] HighlightOverlayVisuals resolveHighlightVisuals(
    const Core::HighlightSettings *settings, Core::HighlightContext ctx,
    float zoom, bool is_xray = false,
    float elapsed_override_sec = -1.0f) noexcept;

} // namespace MapEditor::Presentation
