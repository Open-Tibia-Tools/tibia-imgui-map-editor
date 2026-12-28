#pragma once

#include "Application/Selection/TaggedPartsSilhouetteBuilder.h"
#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Core/Config.h"
#include "Domain/Position.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include "Services/Preview/PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor {

namespace Rendering {
class SpriteAlphaMaskCache;
} // namespace Rendering

namespace Services {
class SpriteManager;
} // namespace Services

namespace AppLogic {

/**
 * Painter-ordered virtual preview sprite part input (pure CPU, ImGui-free).
 * Mirrors Presentation::PreviewResolvedSpritePart without creating an
 * Application -> Presentation layer dependency.
 */
struct PreviewSilhouettePartInput {
  Rendering::SpritePartRect part{};
  Services::Preview::PreviewItemRole role =
      Services::Preview::PreviewItemRole::Primary;
  bool is_occluder = false;
  bool is_invalid = false;
  bool is_erase_preview = false;
  bool is_creature = false;
  bool is_primary_footprint = true;
};

/**
 * Pure CPU solid-rectangle fallback input (e.g., technical/invisible items
 * that emit tile indicators instead of opaque sprites).
 */
struct PreviewSilhouetteSolidRectInput {
  Rendering::SpritePartRect rect{};
  Services::Preview::PreviewItemRole role =
      Services::Preview::PreviewItemRole::Primary;
  bool is_invalid = false;
  bool is_erase_preview = false;
  bool is_primary_footprint = true;
};

enum class PreviewAlertKind : uint8_t {
  None = 0,
  InvalidPlacement,
  DoomedEntities,
  LiveEraseAftermath,
};

struct PreviewSilhouetteRequest {
  Domain::Position origin{}; // {anchor.x, anchor.y, viewFloor}
  std::span<const PreviewSilhouettePartInput> parts;
  std::span<const PreviewSilhouetteSolidRectInput> solid_rects;
  std::span<const Rendering::SpritePartRect> erase_footprint_rects;
  Services::SpriteManager *sprite_manager = nullptr;
  const Rendering::SpriteAlphaMaskCache *alpha_cache_override = nullptr;
  float zoom = 1.0f;
  int view_floor = Config::Map::GROUND_LAYER;
  size_t primary_tile_count = 0;
  uint64_t provider_id = 0;
  uint64_t content_revision = 0;
  uint64_t parts_revision = 0;
  uint32_t map_revision = 0;
  bool anchor_invariant_rigid = false;
  bool has_occluders = false;
  bool force_perimeter_lod = false;
  bool has_viewport_clip_px = false;
  int clip_min_x = 0; // relative to origin in world pixels
  int clip_min_y = 0;
  int clip_max_x = 0;
  int clip_max_y = 0;
  bool extract_cpu_segments = false;
  bool build_hatch = false;
};

struct PreviewSilhouetteResult {
  enum class Resolution : uint8_t {
    None = 0,
    SpriteSilhouette,
    PerimeterOnlyLod,
  };

  Resolution resolution = Resolution::None;
  PreviewAlertKind alert_kind = PreviewAlertKind::None;
  bool alert_needs_hatch = false;
  bool is_coarse_motion = false;
  bool had_missing_masks = false;
  bool reused_rigid_translation = false;
  UnifiedSilhouetteResult primary;
  UnifiedSilhouetteResult alert;

  void reset() noexcept {
    resolution = Resolution::None;
    alert_kind = PreviewAlertKind::None;
    alert_needs_hatch = false;
    is_coarse_motion = false;
    had_missing_masks = false;
    reused_rigid_translation = false;
    primary.resetForBuild();
    alert.resetForBuild();
  }
};

/**
 * Reusable hoisted cache and scratch buffers for zero-allocation preview
 * silhouette updates across 60 FPS cursor moves and pulsing frames.
 */
struct PreviewSilhouetteCache {
  bool has_key = false;
  bool is_rigid_unclipped = false;
  Domain::Position cached_origin{};
  Domain::Position last_anchor{};
  bool has_last_anchor = false;
  int view_floor = Config::Map::GROUND_LAYER;
  uint64_t provider_id = 0;
  uint64_t content_revision = 0;
  uint64_t parts_revision = 0;
  uint32_t map_revision = 0;
  uint64_t sprite_cache_generation = 0;
  size_t alpha_mask_count = 0;
  size_t primary_tile_count = 0;
  size_t erase_rect_count = 0;
  int mask_step = 1;
  int zoom_q = 100;
  bool has_viewport_clip_px = false;
  int clip_min_x = 0;
  int clip_min_y = 0;
  int clip_max_x = 0;
  int clip_max_y = 0;
  bool extract_cpu_segments = false;
  bool build_hatch = false;
  bool anchor_invariant_rigid = false;
  bool has_occluders = false;
  bool force_perimeter_lod = false;
  uint64_t next_revision = 1;

  UnifiedSilhouetteScratch scratch;
  std::vector<SilhouetteRaster::TaggedSpritePart> primary_tagged;
  std::vector<SilhouetteRaster::TaggedSpritePart> alert_tagged;
  std::vector<Rendering::SpritePartRect> primary_solid;
  std::vector<Rendering::SpritePartRect> alert_solid;
  std::vector<uint32_t> missing_sprites;
  PreviewSilhouetteResult result;

  void clear() noexcept;
};

/**
 * Pure-CPU, headless CTest-safe silhouette builder for virtual brush,
 * autoborder, paste, drag, and erase previews.
 *
 * Shares SilhouetteRaster::buildFromTaggedParts and UnifiedSilhouetteScratch
 * with Selection/MagicWand/Bucket silhouettes.
 */
struct PreviewSilhouetteBuilder {
  static constexpr size_t kFullResMaxPrimaryTiles = 128u;
  static constexpr size_t kMaxSpritePrimaryTiles = 512u;
  static constexpr float kMinSpriteTilePx = 8.0f;
  static constexpr int kMaxPreviewMaskDim = 1024;
  static constexpr size_t kMaxPreviewMaskPixels = 524'288u; // 512 KB R8 cap
  static constexpr size_t kMaxSyncPredecodeSprites = 64u;

  static void build(const PreviewSilhouetteRequest &req,
                    PreviewSilhouetteResult &out,
                    PreviewSilhouetteCache *scratch_host = nullptr,
                    bool anchor_moved = false,
                    bool *out_used_rigid_unclipped = nullptr);

  [[nodiscard]] static const PreviewSilhouetteResult &
  updateCached(const PreviewSilhouetteRequest &req,
               PreviewSilhouetteCache &cache);
};

} // namespace AppLogic
} // namespace MapEditor
