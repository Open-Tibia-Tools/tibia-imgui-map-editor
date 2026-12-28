#include "Presentation/Overlays/HighlightStyleResolver.h"

#include "Application/Selection/SpriteContourBuilder.h"
#include "Utils/HighlightPalette.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace MapEditor::Presentation {
namespace {

[[nodiscard]] int selectMaxSearchRadius(Core::HighlightContext ctx) noexcept {
  switch (ctx) {
  case Core::HighlightContext::CommittedSelection:
  case Core::HighlightContext::AreaPerimeter:
  case Core::HighlightContext::MagicWandPreview:
  case Core::HighlightContext::BucketPreview:
  case Core::HighlightContext::BucketSwapPreview:
    return 4;
  case Core::HighlightContext::HoverTarget:
  case Core::HighlightContext::BrushPreview:
  case Core::HighlightContext::PasteDragPreview:
  case Core::HighlightContext::DestructivePreview:
  case Core::HighlightContext::DestructiveAftermath:
  case Core::HighlightContext::InvalidPreview:
  case Core::HighlightContext::SearchTarget:
    return 8;
  }
  return 4;
}

[[nodiscard]] ImU32 makeMarqueeFillColor(
    bool is_modern, Core::HighlightContext ctx,
    const MapEditor::Utils::ResolvedHighlightColors &resolved) noexcept {
  if (!is_modern) {
    if (ctx == Core::HighlightContext::DestructivePreview ||
        ctx == Core::HighlightContext::DestructiveAftermath ||
        ctx == Core::HighlightContext::InvalidPreview) {
      return IM_COL32(255, 110, 100, 36);
    }
    return IM_COL32(255, 255, 255, 36);
  }

  const float fill_alpha =
      (ctx == Core::HighlightContext::DestructivePreview ||
       ctx == Core::HighlightContext::DestructiveAftermath ||
       ctx == Core::HighlightContext::InvalidPreview)
          ? (48.0f / 255.0f)
          : (40.0f / 255.0f);
  const auto &tint = (resolved.wash_fill.a > 0.0f) ? resolved.wash_fill
                                                   : resolved.outline_core;
  const MapEditor::Utils::RgbaColor fill{
      tint.r,
      tint.g,
      tint.b,
      fill_alpha,
  };
  return static_cast<ImU32>(fill.toAbgr32());
}

} // namespace

HighlightOverlayVisuals resolveHighlightVisuals(
    const Core::HighlightSettings *settings, Core::HighlightContext ctx,
    float zoom, double now_sec, bool is_xray,
    float elapsed_override_sec) noexcept {
  Core::HighlightSettings effective{};
  if (settings != nullptr) {
    effective = *settings;
  } else {
    effective.mode = Core::HighlightMode::Classic;
  }

  const float safe_zoom = (std::isfinite(zoom) && zoom > 0.0f) ? zoom : 1.0f;
  const double time_sec =
      (elapsed_override_sec >= 0.0f)
          ? static_cast<double>(elapsed_override_sec)
          : (std::isfinite(now_sec) ? now_sec : 0.0);

  const MapEditor::Utils::ResolvedHighlightColors resolved =
      MapEditor::Utils::resolveHighlightColors(effective, ctx, safe_zoom,
                                               time_sec, is_xray);

  const float base_hatch_period = static_cast<float>(
      AppLogic::SpriteContourBuilder::computeHatchPeriodPx(safe_zoom));
  const bool is_modern = (effective.mode == Core::HighlightMode::Modern);

  HighlightOverlayVisuals out{};
  out.outline_color = static_cast<ImU32>(resolved.outline_core.toAbgr32());
  out.halo_color = static_cast<ImU32>(resolved.contrast_halo.toAbgr32());
  out.wash_color = static_cast<ImU32>(resolved.wash_fill.toAbgr32());
  out.hatch_color = static_cast<ImU32>(resolved.hatch_fill.toAbgr32());
  out.perimeter_core_color =
      static_cast<ImU32>(resolved.perimeter_core.toAbgr32());
  out.perimeter_halo_color =
      static_cast<ImU32>(resolved.perimeter_halo.toAbgr32());
  out.marquee_fill_color = makeMarqueeFillColor(is_modern, ctx, resolved);

  out.halo_width_px = resolved.halo_width_px;
  out.core_width_px = resolved.core_width_px;
  out.hatch_width_px = resolved.hatch_width_px;
  out.perimeter_core_width_px = resolved.perimeter_core_width_px;
  out.perimeter_halo_width_px = resolved.perimeter_halo_width_px;
  out.hatch_period_world_px =
      std::max(1.0f, base_hatch_period * resolved.hatch_period_scale);

  out.pulse_intensity = resolved.pulse_t;
  out.max_search_radius = selectMaxSearchRadius(ctx);

  out.is_modern = is_modern;
  out.needs_search_reticle =
      is_modern && MapEditor::Utils::isNearSearchGold(effective.modern_color);
  return out;
}

HighlightOverlayVisuals resolveHighlightVisuals(
    const Core::HighlightSettings *settings, Core::HighlightContext ctx,
    float zoom, bool is_xray, float elapsed_override_sec) noexcept {
  const double now_sec = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
  return resolveHighlightVisuals(settings, ctx, zoom, now_sec, is_xray,
                                 elapsed_override_sec);
}

} // namespace MapEditor::Presentation
