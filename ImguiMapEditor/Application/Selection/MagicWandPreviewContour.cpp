#include "MagicWandPreviewContour.h"
#include "Application/Selection/HoverContourOcclusion.h"
#include "Application/Selection/MagicWandSelector.h"
#include "Application/Selection/MagicWandTargetResolver.h"
#include "Application/Selection/MagicWandUnifiedMask.h"
#include "Application/Selection/TilePartCollector.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/SelectionSettings.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace MapEditor::AppLogic {

int MagicWandPreviewContour::computeMaskStep(float zoom) noexcept {
  if (zoom <= 0.0f || zoom >= 0.5f) {
    return 1;
  }
  return std::clamp(
      static_cast<int>(std::floor(0.5f / std::max(zoom, 0.025f))), 1, 32);
}

bool MagicWandPreviewContour::shouldUseSilhouettes(
    const MagicWandTarget & /*target*/, size_t entry_count,
    const SelectionPickContext &pick_ctx) noexcept {
  return entry_count > 0u && pick_ctx.sprite_manager != nullptr;
}

void MagicWandPreviewContour::build(
    const Domain::ChunkedMap &map, const MagicWandTarget &target,
    MagicWandPreview &preview, const Services::ClientDataService *client_data,
    const SelectionPickContext &pick_ctx,
    const Brushes::BrushRegistry *registry) {
  preview.silhouettes.clear();
  preview.unified_mask = {};
  preview.use_sprite_silhouettes = false;
  if (!shouldUseSilhouettes(target, preview.entries.size(), pick_ctx)) {
    return;
  }

  const int16_t active_floor = static_cast<int16_t>(std::clamp<int>(
      pick_ctx.current_floor, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR));
  const bool show_all_floors =
      pick_ctx.view_settings ? pick_ctx.view_settings->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      pick_ctx.view_settings ? pick_ctx.view_settings->floor_visibility_mode
                             : Core::FloorVisibilityMode::ClientVisible;
  const auto vis_range = Rendering::FloorIterator::calculateRangeWithToggle(
      active_floor, show_all_floors, vis_mode);
  const int16_t front_z = static_cast<int16_t>(vis_range.end_z);
  const int16_t back_z = static_cast<int16_t>(vis_range.start_z);

  SelectionPickContext contour_ctx = pick_ctx;
  contour_ctx.allow_lazy_decode = false;
  contour_ctx.build_hover_contour = true;
  contour_ctx.build_hover_hatch =
      pick_ctx.build_hover_hatch ||
      (pick_ctx.selection_settings &&
       pick_ctx.selection_settings->hover_highlight_hatch);

  const bool is_ground =
      (target.kind == MagicWandTargetKind::GroundBrush) ||
      (target.kind == MagicWandTargetKind::ItemFamily &&
       target.clicked_ground_slot);

  const int search_range =
      (pick_ctx.search_range_override > 0)
          ? std::clamp(pick_ctx.search_range_override, 4, 8)
          : TilePartCollector::computeSearchRange(client_data,
                                                  pick_ctx.sprite_manager, 8);

  // Path A: unified multi-floor forward-painter mask with adaptive downsampling.
  if (MagicWandUnifiedMask::build(map, preview, client_data, contour_ctx,
                                  active_floor, front_z, back_z, is_ground,
                                  search_range, registry)) {
    return;
  }

  // Path B: per-entity silhouettes for scattered non-ground selections.
  if (is_ground || preview.entries.size() > kMaxPerEntitySilhouettes) {
    return;
  }

  preview.silhouettes.reserve(preview.entries.size());

  for (const auto &entry : preview.entries) {
    const int16_t ez = entry.getPosition().z;
    if (ez < front_z || ez > back_z) {
      continue;
    }
    HoverTargetInfo hit{
        entry,
        {0.0f, 0.0f},
        {Config::Rendering::TILE_SIZE, Config::Rendering::TILE_SIZE}};
    HoverContourOcclusion::buildOccludedContour(
        map, hit, client_data, pick_ctx.sprite_manager, nullptr, contour_ctx,
        active_floor, front_z, search_range);
    preview.silhouettes.push_back(MagicWandEntitySilhouette{
        entry.getPosition(), hit.rect_min_local_px, hit.rect_max_local_px,
        std::move(hit.contour_segments), std::move(hit.hatch_segments)});
  }

  preview.use_sprite_silhouettes = !preview.silhouettes.empty();
}

} // namespace MapEditor::AppLogic
