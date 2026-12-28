#pragma once

#include "Application/Selection/ISelectionStrategy.h"
#include "Application/Selection/SilhouetteMorphology.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Services/Selection/SelectionPreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor {

namespace Domain {
class Chunk;
class ChunkedMap;
class ITileOverrideProvider;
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
  const Domain::ITileOverrideProvider *tile_override = nullptr;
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
  bool cutout_same_diag_ne_occluders = false;
  int close_target_holes_radius_px = 0;
  bool has_viewport_clip_px = false;
  int clip_min_x = 0; // relative to base_origin in world pixels
  int clip_min_y = 0;
  int clip_max_x = 0;
  int clip_max_y = 0;
  bool use_explicit_bounds_px = false;
  int explicit_min_x = 0; // relative to base_origin in world pixels
  int explicit_min_y = 0;
  int explicit_max_x = 0;
  int explicit_max_y = 0;
  int max_mask_dim_override = 0;       // 0 = default budget
  size_t max_mask_pixels_override = 0; // 0 = default budget
  int min_step_override = 1;           // clamped [1..32]
  std::span<const Domain::Position> seed_tiles;
  std::span<const Domain::Position> synthetic_solid_tiles;
  SilhouetteMaskRole (*classify_fn)(const Domain::Selection::EntityId &,
                                    const Domain::ItemType *,
                                    const Domain::Item *, const void *) = nullptr;
  uint8_t (*classify_group_fn)(const Domain::Selection::EntityId &,
                               const Domain::ItemType *,
                               const Domain::Item *, const void *) = nullptr;
  bool (*chunk_has_target_fn)(int32_t cx, int32_t cy, int16_t z,
                              const void *user_data) = nullptr;
  const void *user_data = nullptr;
  std::vector<uint8_t> *out_packed_groups = nullptr;
};

/**
 * Reusable hoisted scratch buffers for zero-allocation silhouette rebuilds
 * after warmup.
 */
struct UnifiedSilhouetteScratch {
  struct ChunkVisit {
    const Domain::Chunk *chunk = nullptr;
    int32_t cx = 0;
    int32_t cy = 0;
    bool has_override = false;
  };

  std::vector<uint8_t> raw_mask;
  std::vector<uint8_t> target_blocks;
  std::vector<Domain::Chunk *> chunks;
  std::vector<std::pair<int32_t, int32_t>> override_chunks;
  std::vector<ChunkVisit> chunk_visits;
  std::vector<int> vertical_left_start;
  std::vector<int> vertical_right_start;
  std::vector<uint8_t> group_ids;
  std::vector<uint32_t> depth_keys;
  SilhouetteMorphologyScratch morphology_scratch;

  void clear() noexcept {
    raw_mask.clear();
    target_blocks.clear();
    chunks.clear();
    override_chunks.clear();
    chunk_visits.clear();
    vertical_left_start.clear();
    vertical_right_start.clear();
    group_ids.clear();
    depth_keys.clear();
    morphology_scratch.clear();
  }
};

struct UnifiedSilhouetteResult {
  UnifiedMaskData mask;
  std::vector<ContourSegment> contour_segments;
  std::vector<ContourSegment> hatch_segments;
  std::vector<uint8_t> scratch_raw_mask;
  bool had_missing_masks = false;

  void resetForBuild() noexcept {
    mask.reset();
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
                                  UnifiedSilhouetteResult &out,
                                  UnifiedSilhouetteScratch *scratch = nullptr);
};

} // namespace AppLogic
} // namespace MapEditor
