#pragma once

#include "Application/Selection/TilePartCollector.h"
#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
class Tile;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace AppLogic {

/**
 * Target descriptor for single-entity pulsing search highlights.
 */
struct SearchTargetSpec {
  Domain::Position position{};
  uint64_t entity_instance_id = 0;
  uint32_t item_id = 0;
  bool is_creature = false;
  uint64_t epoch = 0;
};

/**
 * Pure-CPU input parameters for building a search target silhouette mask.
 */
struct SearchTargetSilhouetteRequest {
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::ViewSettings *view_settings = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
  SearchTargetSpec target{};
  int16_t active_floor = 7;
  float zoom = 1.0f;
  int64_t anim_item_ms = 0;
  int64_t anim_creature_ms = 0;
  uint64_t map_mutation_epoch = 0;
  bool extract_cpu_segments = false;
  bool build_hatch = false;
};

/**
 * Visual top-level entity resolved from a search target's entity_instance_id.
 */
struct ResolvedSearchTarget {
  Domain::Selection::EntityId id{};
  bool from_container = false;
};

/**
 * Output of SearchTargetSilhouetteBuilder::build / updateCached.
 */
struct SearchTargetSilhouetteResult {
  enum class Resolution : uint8_t {
    None = 0,
    ItemOrCreatureOutline = 1,
    FallbackTileOutline = 2
  };

  Resolution resolution = Resolution::None;
  bool is_xray_fallback = false;
  bool had_missing_masks = false;
  bool resolved_from_container = false;
  Domain::Selection::EntityId resolved_entity{};
  size_t visible_pixel_count = 0;
  size_t unoccluded_pixel_count = 0;
  UnifiedMaskData mask;
  std::vector<ContourSegment> contour_segments;
  std::vector<ContourSegment> hatch_segments;

  void reset() noexcept {
    resolution = Resolution::None;
    is_xray_fallback = false;
    had_missing_masks = false;
    resolved_from_container = false;
    resolved_entity = {};
    visible_pixel_count = 0;
    unoccluded_pixel_count = 0;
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
  }
};

/**
 * Hoisted per-overlay cache enabling zero-allocation 60 FPS uniform-only
 * pulsing on steady frames while invalidating cleanly on map/sprite/target
 * changes.
 */
struct SearchTargetSilhouetteCache {
  bool has_key = false;
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  const Services::SpriteManager *sprite_manager = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
  uint64_t map_mutation_epoch = 0;
  uint64_t registry_epoch = 0;
  uint64_t sprite_cache_generation = 0;
  size_t alpha_mask_count = 0;
  SearchTargetSpec target{};
  int16_t active_floor = 7;
  bool show_all_floors = true;
  Core::FloorVisibilityMode vis_mode =
      Core::FloorVisibilityMode::ClientVisible;
  bool show_creatures = true;
  bool animate_items = true;
  bool animate_creatures = true;
  bool item_anim_zoom_active = true;
  bool creature_anim_zoom_active = true;
  bool target_is_animated = false;
  int64_t anim_item_bucket = 0;
  int64_t anim_creature_bucket = 0;
  int mask_step = 1;
  int zoom_q = 100;
  bool extract_cpu_segments = false;
  bool build_hatch = false;
  uint64_t next_revision = 1;

  TilePartCollector::SearchRangeCache search_range_cache;
  UnifiedSilhouetteResult scratch_pass1;
  UnifiedSilhouetteResult scratch_pass2;
  SearchTargetSilhouetteResult result;

  void clear() noexcept;
};

/**
 * Pure-CPU, 100% headless-testable single-target silhouette builder for Search
 * Results pulsing highlights.
 *
 * Reuses UnifiedSilhouetteMask, TilePartCollector, and SpriteGeometry for 1:1
 * parity with TileRenderer / ItemRenderer / CreatureRenderer, pre-decodes the
 * target's 1-16 sprite alpha masks for zero 1-frame flash on cold jumps, and
 * automatically falls back to an unoccluded X-ray silhouette when the target is
 * buried behind walls or stacked items.
 */
struct SearchTargetSilhouetteBuilder {
  static constexpr uint16_t kMaxContainerBfsDepth = 64u;
  static constexpr size_t kMinVisiblePixels = 12u;
  static constexpr size_t kMinVisiblePercent = 20u;

  /**
   * Resolves `entity_instance_id` on `tile` into its visual top-level entity
   * (creature, ground, or top-level item — promoting nested container children
   * up to BFS depth 64 to their owning top-level container item).
   * Returns std::nullopt for id == 0, Spawn-only entries, or stale IDs.
   */
  [[nodiscard]] static std::optional<ResolvedSearchTarget>
  resolveTargetEntity(const Domain::Tile &tile, const Domain::Position &pos,
                      uint64_t entity_instance_id);

  /**
   * Single-shot pure-CPU silhouette build reusing optional caller scratch
   * buffers.
   */
  static void
  build(const SearchTargetSilhouetteRequest &req,
        SearchTargetSilhouetteResult &out,
        TilePartCollector::SearchRangeCache *range_cache = nullptr,
        UnifiedSilhouetteResult *scratch_pass1 = nullptr,
        UnifiedSilhouetteResult *scratch_pass2 = nullptr);

  /**
   * Convenience single-shot overload returning result by value.
   */
  [[nodiscard]] static SearchTargetSilhouetteResult
  build(const SearchTargetSilhouetteRequest &req);

  /**
   * Cached update for 60 FPS pulsing overlays. Rebuilds only when the target,
   * map epoch, sprite masks, visibility settings, or active animation frame
   * change, stamping a monotonic mask.revision on each rebuild.
   */
  static const SearchTargetSilhouetteResult &
  updateCached(const SearchTargetSilhouetteRequest &req,
               SearchTargetSilhouetteCache &cache);
};

} // namespace AppLogic
} // namespace MapEditor
