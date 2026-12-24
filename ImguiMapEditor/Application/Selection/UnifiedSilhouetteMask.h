#pragma once

#include "Application/Selection/ISelectionStrategy.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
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

enum class SilhouetteMaskRole : uint8_t {
  Ignore = 0,
  Target = 1,
  SurfaceCutout = 2,
  Occluder = 3
};

/**
 * Packed GL_R8 silhouette mask shared by Magic Wand and Bucket Fill previews.
 * Bit layout per texel:
 *   bit 0 (0x01): VISIBLE  (mask == 1)
 *   bit 1 (0x02): OCCLUDED (mask == 2)
 *   bit 2 (0x04): EDGE_TOP
 *   bit 3 (0x08): EDGE_BOT
 *   bit 4 (0x10): EDGE_LEFT
 *   bit 5 (0x20): EDGE_RIGHT
 */
struct UnifiedMaskData {
  static constexpr uint8_t kBitVisible = 0x01u;
  static constexpr uint8_t kBitOccluded = 0x02u;
  static constexpr uint8_t kBitEdgeTop = 0x04u;
  static constexpr uint8_t kBitEdgeBot = 0x08u;
  static constexpr uint8_t kBitEdgeLeft = 0x10u;
  static constexpr uint8_t kBitEdgeRight = 0x20u;
  static constexpr uint8_t kEdgeMask = 0x3Cu;

  Domain::Position origin{};
  int min_x = 0; // relative to origin in world pixels
  int min_y = 0;
  int width = 0;
  int height = 0;
  int step = 1;
  glm::vec2 min_local_px{0.0f, 0.0f};
  glm::vec2 max_local_px{0.0f, 0.0f};
  uint64_t revision = 0;
  std::vector<uint8_t> packed_r8;

  [[nodiscard]] bool isValid() const noexcept {
    return width > 0 && height > 0 && !packed_r8.empty();
  }
  [[nodiscard]] uint8_t at(int x, int y) const noexcept {
    if (x < 0 || y < 0 || x >= width || y >= height) return 0u;
    return packed_r8[static_cast<size_t>(y) * static_cast<size_t>(width) +
                     static_cast<size_t>(x)];
  }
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
