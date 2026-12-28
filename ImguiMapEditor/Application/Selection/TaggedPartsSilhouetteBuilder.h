#pragma once

#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Domain/Position.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include <cstddef>
#include <span>

namespace MapEditor {

namespace Rendering {
class SpriteAlphaMaskCache;
} // namespace Rendering

namespace AppLogic::SilhouetteRaster {

struct TaggedSpritePart {
  Rendering::SpritePartRect part{};
  SilhouetteMaskRole role = SilhouetteMaskRole::Target;
  bool is_solid_rect = false;
};

struct TaggedPartsMaskInput {
  Domain::Position origin{};
  std::span<const TaggedSpritePart> parts;
  std::span<const Rendering::SpritePartRect> solid_rects;
  const Rendering::SpriteAlphaMaskCache *alpha_cache = nullptr;
  float zoom = 1.0f;
  bool has_viewport_clip_px = false;
  int clip_min_x = 0; // relative to origin in world pixels
  int clip_min_y = 0;
  int clip_max_x = 0;
  int clip_max_y = 0;
  int max_mask_dim = 1536;
  size_t max_mask_pixels = 1'500'000u;
  int min_step = 1;
  bool extract_cpu_segments = false;
  bool build_hatch = false;
  int hatch_period_px = 4;
};

/**
 * Pure-CPU forward-painter silhouette rasterizer consuming a single
 * painter-ordered span of TaggedSpritePart (Target / SurfaceCutout / Occluder)
 * plus optional unoccluded solid footprint rectangles.
 */
[[nodiscard]] bool
buildFromTaggedParts(const TaggedPartsMaskInput &in,
                     UnifiedSilhouetteResult &out,
                     UnifiedSilhouetteScratch *scratch = nullptr);

} // namespace AppLogic::SilhouetteRaster
} // namespace MapEditor
