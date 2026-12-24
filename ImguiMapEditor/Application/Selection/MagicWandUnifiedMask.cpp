#include "MagicWandUnifiedMask.h"
#include "Application/Selection/MagicWandPreviewContour.h"
#include "Application/Selection/MagicWandSelector.h"
#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Application/Selection/UnifiedSilhouetteRaster.h"
#include "Brushes/BrushRegistry.h"
#include "Core/FlatHashMap.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include <algorithm>
#include <utility>

namespace MapEditor::AppLogic {

using Domain::Selection::EntityId;
using Domain::Selection::EntityIdHash;

namespace {

struct WandMaskUserData {
  const Core::FlatHashSet<EntityId, EntityIdHash> *selected = nullptr;
  const Brushes::BrushRegistry *registry = nullptr;
  bool is_ground = false;
};

SilhouetteMaskRole classifyWandEntity(const EntityId &id,
                                      const Domain::ItemType *type,
                                      const Domain::Item *item,
                                      const void *raw_user) {
  const auto *data = static_cast<const WandMaskUserData *>(raw_user);
  if (data->selected->contains(id)) {
    return SilhouetteMaskRole::Target;
  }
  // Cut out registered ground borders (e.g. sea/grass rims) while treating
  // unregistered order==1 pebbles/red gravel decals as foreground occluders.
  if (data->is_ground) {
    if (SilhouetteRaster::classifyGroundRole(id, type, item, data->registry) ==
        SilhouetteMaskRole::SurfaceCutout) {
      return SilhouetteMaskRole::SurfaceCutout;
    }
  }
  return SilhouetteMaskRole::Occluder;
}

} // namespace

bool MagicWandUnifiedMask::build(
    const Domain::ChunkedMap &map, MagicWandPreview &preview,
    const Services::ClientDataService *client_data,
    const SelectionPickContext &contour_ctx, int16_t active_floor,
    int16_t front_z, int16_t back_z, bool is_ground, int search_range,
    const Brushes::BrushRegistry *registry) {
  if (preview.entries.size() > MagicWandPreviewContour::kMaxUnifiedEntries ||
      !contour_ctx.sprite_manager) {
    return false;
  }

  const int16_t vis_bottom_z =
      static_cast<int16_t>(std::max<int>(back_z, preview.origin.z));
  Core::FlatHashSet<EntityId, EntityIdHash> selected_set;
  selected_set.reserve(preview.entries.size() * 2u);
  int16_t max_vis_matched_z = -1;
  for (const auto &entry : preview.entries) {
    const int16_t ez = entry.getPosition().z;
    if (ez >= front_z && ez <= vis_bottom_z) {
      selected_set.insert(entry.id);
      max_vis_matched_z = std::max(max_vis_matched_z, ez);
    }
  }
  if (selected_set.empty() || max_vis_matched_z < front_z) {
    return false;
  }

  WandMaskUserData user_data{&selected_set, registry, is_ground};
  UnifiedSilhouetteInput in;
  in.map = &map;
  in.client_data = client_data;
  in.pick_ctx = &contour_ctx;
  in.base_origin = {preview.origin.x, preview.origin.y, active_floor};
  in.active_floor = active_floor;
  in.front_z = front_z;
  in.back_z = max_vis_matched_z;
  in.search_range = search_range;
  in.disallow_downsample =
      !is_ground &&
      preview.entries.size() <= MagicWandPreviewContour::kMaxPerEntitySilhouettes;
  in.extract_cpu_segments = contour_ctx.extract_cpu_segments;
  in.build_hatch = contour_ctx.build_hover_hatch;
  in.seed_tiles = preview.tiles;
  in.classify_fn = &classifyWandEntity;
  in.user_data = &user_data;

  UnifiedSilhouetteResult res;
  if (!UnifiedSilhouetteMask::build(in, res)) {
    return false;
  }

  res.mask.revision = preview.revision;
  preview.unified_mask = std::move(res.mask);
  if (contour_ctx.extract_cpu_segments) {
    MagicWandEntitySilhouette sil;
    sil.pos = in.base_origin;
    sil.min_local_px = preview.unified_mask.min_local_px;
    sil.max_local_px = preview.unified_mask.max_local_px;
    sil.contour_segments = std::move(res.contour_segments);
    sil.hatch_segments = std::move(res.hatch_segments);
    preview.silhouettes.push_back(std::move(sil));
  }
  preview.use_sprite_silhouettes = true;
  return true;
}

} // namespace MapEditor::AppLogic
