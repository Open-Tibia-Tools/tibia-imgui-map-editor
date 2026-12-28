#pragma once

#include "Application/Selection/TilePartCollector.h"
#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace Rendering {
class ISelectionDataProvider;
} // namespace Rendering

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
} // namespace Services

namespace AppLogic {

enum class SelectionSilhouetteTier : uint8_t {
  None = 0,
  UnclippedSprite = 1,
  ViewportClippedSprite = 2,
  PerimeterAndWashLod = 3
};

/**
 * Pure-CPU input parameters for building committed selection silhouettes.
 */
struct SelectionSilhouetteRequest {
  const Domain::ChunkedMap *map = nullptr;
  const Rendering::ISelectionDataProvider *selection_provider = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::ViewSettings *view_settings = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  int16_t active_floor = 7;
  float zoom = 1.0f;
  Domain::ViewportTileBounds viewport_tiles{};
  bool has_viewport_bounds = false;
  bool camera_moving = false;
  int64_t anim_item_ms = 0;
  int64_t anim_creature_ms = 0;
  uint64_t map_mutation_epoch = 0;
  bool extract_cpu_segments = false;
  bool build_hatch = false;
};

/**
 * Output of SelectionSilhouetteBuilder::build / updateCached.
 */
struct SelectionSilhouetteResult {
  enum class Resolution : uint8_t {
    None = 0,
    SpriteSilhouette = 1,
    PerimeterAndWashLod = 2
  };

  Resolution resolution = Resolution::None;
  SelectionSilhouetteTier tier = SelectionSilhouetteTier::None;
  bool is_xray_fallback = false;
  bool is_coarse_motion = false;
  bool had_missing_masks = false;
  bool has_animated_targets = false;
  size_t visible_selected_tiles = 0;
  size_t visible_pixel_count = 0;
  size_t unoccluded_pixel_count = 0;
  UnifiedMaskData mask;
  std::vector<ContourSegment> contour_segments;
  std::vector<ContourSegment> hatch_segments;

  void reset() noexcept {
    resolution = Resolution::None;
    tier = SelectionSilhouetteTier::None;
    is_xray_fallback = false;
    is_coarse_motion = false;
    had_missing_masks = false;
    has_animated_targets = false;
    visible_selected_tiles = 0;
    visible_pixel_count = 0;
    unoccluded_pixel_count = 0;
    mask.reset();
    contour_segments.clear();
    hatch_segments.clear();
  }
};

/**
 * Hoisted per-overlay cache enabling zero-allocation 60 FPS uniform-only
 * pulsing and 6-tile pan-hysteresis reuse for committed selections.
 */
struct SelectionSilhouetteCache {
  struct EnvKey {
    const Domain::ChunkedMap *map = nullptr;
    const Rendering::ISelectionDataProvider *selection_provider = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    const Services::SpriteManager *sprite_manager = nullptr;
    const Brushes::BrushRegistry *brush_registry = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    uint64_t selection_revision = 0;
    size_t selection_count = 0;
    size_t unique_tile_count = 0;
    uint64_t map_mutation_epoch = 0;
    uint64_t registry_epoch = 0;
    uint64_t sprite_cache_generation = 0;
    int16_t active_floor = 7;
    bool show_all_floors = true;
    Core::FloorVisibilityMode vis_mode =
        Core::FloorVisibilityMode::ClientVisible;
    bool show_creatures = true;
    bool show_as_minimap = false;
    bool animate_items = true;
    bool animate_creatures = true;
    bool item_anim_zoom_active = true;
    bool creature_anim_zoom_active = true;
    int mask_step = 1;
    bool extract_cpu_segments = false;
    bool build_hatch = false;

    bool operator==(const EnvKey &) const noexcept = default;
  };

  bool has_key = false;
  EnvKey env_key{};
  size_t alpha_mask_count = 0;
  bool has_animated_targets = false;
  int64_t anim_item_bucket = 0;
  int64_t anim_creature_bucket = 0;
  int zoom_q = 100;
  bool was_coarse_motion = false;
  SelectionSilhouetteTier tier = SelectionSilhouetteTier::None;
  bool has_cached_clip_bounds = false;
  Domain::ViewportTileBounds cached_clip_tiles{};
  Domain::ViewportTileBounds last_viewport_tiles{};
  uint64_t next_revision = 1;

  TilePartCollector::SearchRangeCache search_range_cache;
  UnifiedSilhouetteScratch silhouette_scratch;
  UnifiedSilhouetteResult scratch_pass1;
  UnifiedSilhouetteResult scratch_pass2;
  std::vector<Domain::Position> scratch_seed_tiles;
  std::vector<Domain::Position> scratch_synthetic_tiles;
  std::vector<uint32_t> scratch_predecode_ids;
  SelectionSilhouetteResult result;

  void clear() noexcept;
};

/**
 * Pure-CPU, 100% headless-testable committed-selection silhouette builder.
 *
 * Classifies entities directly via O(1) ISelectionDataProvider (zero
 * FlatHashSet allocation), matches TerrainPass upper-floor occlusion rules,
 * falls back to unoccluded X-ray for heavily buried small selections (<=16
 * entities), and enforces a strict 3-tier LOD + pan-hysteresis budget for
 * smooth 60 FPS editing even on 500x500 selections.
 */
struct SelectionSilhouetteBuilder {
  static constexpr int kUnclippedMaxWorldDim = 1536;
  static constexpr size_t kUnclippedMaxTiles = 1536u;
  static constexpr size_t kViewportMaxVisibleTiles = 1024u;
  static constexpr int kViewportMaxMaskDim = 1536;
  static constexpr size_t kViewportMaxMaskPixels = 1'200'000u;
  static constexpr int kPanHysteresisTiles = 6;
  static constexpr float kFarZoomLodThreshold = 0.25f;
  static constexpr size_t kFarZoomLodMinTiles = 65u;
  static constexpr size_t kMaxXrayEntities = 16u;
  static constexpr size_t kMinVisiblePixels = 12u;
  static constexpr size_t kMinVisiblePercent = 20u;
  static constexpr size_t kMaxAnimatedSpriteTiles = 256u;
  static constexpr int64_t kAnimatedBucketMs = 100;
  static constexpr size_t kMaxSyncPredecodeSprites = 64u;

  static void build(const SelectionSilhouetteRequest &req,
                    SelectionSilhouetteResult &out,
                    SelectionSilhouetteCache *scratch_cache = nullptr);

  [[nodiscard]] static SelectionSilhouetteResult
  build(const SelectionSilhouetteRequest &req);

  static const SelectionSilhouetteResult &
  updateCached(const SelectionSilhouetteRequest &req,
               SelectionSilhouetteCache &cache);
};

} // namespace AppLogic
} // namespace MapEditor
