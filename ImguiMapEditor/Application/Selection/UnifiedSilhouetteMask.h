#pragma once

#include "Application/Selection/ISelectionStrategy.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class Tile;
} // namespace Domain

namespace Services {
class ClientDataService;
} // namespace Services

namespace AppLogic {

using Services::Selection::UnifiedMaskData;

enum class SilhouetteMaskRole : uint8_t {
  Ignore = 0,
  Target = 1,
  SurfaceCutout = 2,
  Occluder = 3
};

struct UnifiedSilhouetteInput {
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  const SelectionPickContext *pick_ctx = nullptr;
  Domain::Position base_origin{};
  int16_t active_floor = 7;
  int16_t front_z = 7;
  int16_t back_z = 7;
  int search_range = 4;
  bool disallow_downsample = false;
  bool extract_cpu_segments = false;
  bool build_hatch = false;
  bool has_viewport_clip_px = false;
  int clip_min_x = 0; // relative to base_origin in world pixels
  int clip_min_y = 0;
  int clip_max_x = 0;
  int clip_max_y = 0;
  std::span<const Domain::Position> seed_tiles;
  std::span<const Domain::Position> synthetic_solid_tiles;
  SilhouetteMaskRole (*classify_fn)(const Domain::Selection::EntityId &,
                                    const Domain::ItemType *,
                                    const Domain::Item *, const void *) = nullptr;
  const void *user_data = nullptr;
};

struct UnifiedSilhouetteResult {
  UnifiedMaskData mask;
  std::vector<ContourSegment> contour_segments;
  std::vector<ContourSegment> hatch_segments;
  std::vector<uint8_t> scratch_raw_mask;
  bool had_missing_masks = false;

  void resetForBuild() noexcept {
    mask.origin = {};
    mask.min_x = 0;
    mask.min_y = 0;
    mask.width = 0;
    mask.height = 0;
    mask.step = 1;
    mask.min_local_px = {0.0f, 0.0f};
    mask.max_local_px = {0.0f, 0.0f};
    mask.revision = 0;
    mask.packed_r8.clear();
    contour_segments.clear();
    hatch_segments.clear();
    scratch_raw_mask.clear();
    had_missing_masks = false;
  }
};

/**
 * Shared pure-CPU forward-painter 3-state silhouette rasterizer.
 * Zero OpenGL dependencies (100% headless CTest-able).
 */
struct UnifiedSilhouetteMask {
  static constexpr int kMaxMaskDim = 2560;
  static constexpr size_t kMaxMaskPixels = 4'000'000u;

  [[nodiscard]] static bool build(const UnifiedSilhouetteInput &in,
                                  UnifiedSilhouetteResult &out);
};

} // namespace AppLogic
} // namespace MapEditor
