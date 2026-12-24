#pragma once
#include "Application/Selection/ISelectionStrategy.h"
#include "Application/Selection/TilePartCollector.h"
#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Core/FlatHashMap.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/SelectionMode.h"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
}

namespace Domain {
class ChunkedMap;
class ICoordinateTransformer;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
} // namespace Services

namespace Services::Selection {
class SelectionService;
}

namespace AppLogic {

struct MagicWandPreviewCache;

/**
 * Result of a dry-run Magic Wand resolve for Tab-held live preview.
 */
struct MagicWandEntitySilhouette {
  Domain::Position pos;
  glm::vec2 min_local_px{0.0f, 0.0f};
  glm::vec2 max_local_px{32.0f, 32.0f};
  std::vector<ContourSegment> contour_segments;
  std::vector<ContourSegment> hatch_segments;
};

struct MagicWandPreview {
  bool valid = false;
  bool additive = false;
  Domain::MagicWandMode mode = Domain::MagicWandMode::Viewport;
  bool use_sprite_silhouettes = false;
  uint64_t revision = 0;
  size_t floor_count = 0;
  Domain::Position origin;
  std::string target_label;
  std::vector<Domain::Selection::SelectionEntry> entries;
  std::vector<Domain::Position> tiles;
  std::vector<MagicWandEntitySilhouette> silhouettes;
  UnifiedMaskData unified_mask;
};

/**
 * Magic Wand selector (Tab + Click) and shared Tab-hold live preview.
 * Resolves the clicked target via the active ISelectionStrategy and
 * MagicWandTargetResolver across either the visible viewport or a
 * viewport-bounded 8-connected neighbourhood BFS, optionally constrained
 * to the enclosing room (with WallBrush exempted).
 */
class MagicWandSelector {
public:
  using ViewportTileBounds = Domain::ViewportTileBounds;

  [[nodiscard]] static ViewportTileBounds
  computeViewportBounds(const Domain::ICoordinateTransformer &camera,
                        int tgt_floor);

  /**
   * Perform Magic Wand selection with explicit viewport tile bounds.
   * @param additive When true (Ctrl held), adds/toggles without clearing first;
   *                 when false, clears and replaces selection.
   * @return Number of matched entities affected.
   */
  static size_t select(Domain::ChunkedMap *map,
                       Services::Selection::SelectionService &selection_service,
                       const ISelectionStrategy &strategy,
                       const Domain::Position &click_pos,
                       const glm::vec2 &pixel_offset,
                       const SelectionPickContext &pick_ctx,
                       Domain::MagicWandMode mode,
                       const ViewportTileBounds &viewport_bounds, bool additive,
                       const Brushes::BrushRegistry *brush_registry = nullptr,
                       const Services::ClientDataService *client_data = nullptr,
                       bool constrain_to_room = false);

  /**
   * Perform Magic Wand selection computing viewport bounds from camera.
   */
  static size_t select(Domain::ChunkedMap *map,
                       Services::Selection::SelectionService &selection_service,
                       const ISelectionStrategy &strategy,
                       const Domain::ICoordinateTransformer &camera,
                       const Domain::Position &click_pos,
                       const glm::vec2 &pixel_offset,
                       const SelectionPickContext &pick_ctx,
                       Domain::MagicWandMode mode, bool additive,
                       const Brushes::BrushRegistry *brush_registry = nullptr,
                       const Services::ClientDataService *client_data = nullptr,
                       bool constrain_to_room = false);

  /**
   * Compute or reuse cached Magic Wand live preview with explicit bounds.
   */
  static void computePreview(const Domain::ChunkedMap *map,
                             const ISelectionStrategy &strategy,
                             const Domain::Position &click_pos,
                             const glm::vec2 &pixel_offset,
                             const SelectionPickContext &pick_ctx,
                             Domain::MagicWandMode mode,
                             const ViewportTileBounds &viewport_bounds,
                             bool additive,
                             const Brushes::BrushRegistry *brush_registry,
                             const Services::ClientDataService *client_data,
                             bool constrain_to_room,
                             MagicWandPreviewCache &cache);

  /**
   * Compute or reuse cached Magic Wand live preview from camera viewport.
   */
  static void computePreview(const Domain::ChunkedMap *map,
                             const ISelectionStrategy &strategy,
                             const Domain::ICoordinateTransformer &camera,
                             const Domain::Position &click_pos,
                             const glm::vec2 &pixel_offset,
                             const SelectionPickContext &pick_ctx,
                             Domain::MagicWandMode mode, bool additive,
                             const Brushes::BrushRegistry *brush_registry,
                             const Services::ClientDataService *client_data,
                             bool constrain_to_room,
                             MagicWandPreviewCache &cache);
};

struct MagicWandPreviewCache {
  bool has_key = false;
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  const Brushes::BrushRegistry *registry = nullptr;
  const Services::SpriteManager *sprite_manager = nullptr;
  uint64_t map_mutation_epoch = 0;
  uint64_t sprite_cache_generation = 0;
  size_t alpha_mask_count = 0;
  Domain::Selection::EntityId seed_entity_id;
  Domain::Position click_pos;
  Domain::MagicWandMode mode = Domain::MagicWandMode::Viewport;
  Domain::SelectionFloorScope floor_scope =
      Domain::SelectionFloorScope::CurrentFloor;
  Core::FloorVisibilityMode vis_mode = Core::FloorVisibilityMode::ClientVisible;
  int16_t active_floor = 7;
  bool compensated = true;
  bool show_all_floors = true;
  bool show_creatures = true;
  bool show_spawns = true;
  bool animate_items = true;
  bool animate_creatures = true;
  bool constrain_to_room = false;
  bool visual_similarity = false;
  int visual_similarity_threshold = 75;
  bool build_hatch = false;
  int hatch_period_px = 4;
  int mask_step = 1;
  bool extract_cpu_segments = true;
  MagicWandSelector::ViewportTileBounds bounds;
  MagicWandPreview preview;
  Core::FlatHashSet<Domain::Selection::EntityId, Domain::Selection::EntityIdHash>
      cached_entry_ids;
  TilePartCollector::SearchRangeCache search_range_cache;
  uint64_t next_revision = 1;

  void clear() noexcept {
    has_key = false;
    map = nullptr;
    client_data = nullptr;
    registry = nullptr;
    sprite_manager = nullptr;
    map_mutation_epoch = 0;
    sprite_cache_generation = 0;
    alpha_mask_count = 0;
    seed_entity_id = {};
    show_creatures = true;
    show_spawns = true;
    animate_items = true;
    animate_creatures = true;
    visual_similarity = false;
    visual_similarity_threshold = 75;
    build_hatch = false;
    hatch_period_px = 4;
    mask_step = 1;
    extract_cpu_segments = true;
    cached_entry_ids.clear();
    preview = {};
  }
};

} // namespace AppLogic
} // namespace MapEditor
