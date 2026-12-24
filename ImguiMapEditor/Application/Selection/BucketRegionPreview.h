#pragma once

#include "Application/Selection/TilePartCollector.h"
#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Core/FlatHashMap.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Services/Map/Fill/BucketRegionCollector.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
class IBrush;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
}

namespace Services {
class BrushSettingsService;
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace AppLogic {

using Services::Map::Fill::BucketGuardMatch;
using Services::Map::Fill::BucketPlanarBitset;
using Services::Map::Fill::BucketRegionCollector;
using Services::Map::Fill::BucketRegionInput;
using Services::Map::Fill::BucketRegionResult;
using Services::Map::Fill::BucketVisualKind;

struct BucketPreviewData {
  bool valid = false;
  bool outside_selection_mask = false;
  bool use_sprite_silhouettes = false;
  BucketVisualKind visual_kind = BucketVisualKind::NormalFill;
  uint64_t revision = 0;
  Domain::Position origin{};
  std::string badge_text;
  uint32_t badge_accent_argb = 0xFF4AE8D8u;
  size_t total_matched_count = 0;
  bool viewport_clipped = false;
  UnifiedMaskData unified_mask;
  std::vector<ContourSegment> contour_segments;
  std::vector<ContourSegment> hatch_segments;
  std::vector<Domain::Position> fallback_tiles;
};

struct BucketPreviewRequest {
  const Domain::ChunkedMap *map = nullptr;
  uint64_t map_mutation_epoch = 0;
  const Brushes::BrushRegistry *registry = nullptr;
  const Services::BrushSettingsService *brush_settings = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::ViewSettings *view_settings = nullptr;
  const Brushes::IBrush *brush = nullptr;
  Domain::Position cursor_pos{};
  Domain::ViewportTileBounds viewport_bounds{};
  int16_t active_floor = 7;
  float zoom = 1.0f;
  int64_t anim_item_ms = 0;
  int64_t anim_creature_ms = 0;
  bool ignore_room_walls = false;
  bool erase_mode = false;
  uint16_t hovered_item_id = 0;
  bool build_hatch = true;
  bool extract_cpu_segments = false;
  uint64_t selection_revision = 0;
  std::span<const Domain::Position> selection_mask;
};

struct BucketRegionPreviewCache {
  bool has_key = false;
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  const Brushes::BrushRegistry *registry = nullptr;
  const Services::SpriteManager *sprite_manager = nullptr;
  const Brushes::IBrush *brush = nullptr;
  uint64_t map_mutation_epoch = 0;
  uint64_t registry_epoch = 0;
  uint64_t sprite_cache_generation = 0;
  size_t alpha_mask_count = 0;
  uint64_t selection_revision = 0;
  bool selection_masked = false;
  uint32_t house_id = 0;
  uint32_t flag_bits = 0;
  uint16_t zone_id = 0;
  bool leave_unique_items = true;
  bool zero_thickness = false;
  int16_t active_floor = 7;
  bool show_all_floors = true;
  Core::FloorVisibilityMode vis_mode = Core::FloorVisibilityMode::ClientVisible;
  bool show_creatures = true;
  bool animate_items = true;
  bool animate_creatures = true;
  bool ignore_room_walls = false;
  bool erase_mode = false;
  uint16_t hovered_item_id = 0;
  bool build_hatch = true;
  bool extract_cpu_segments = false;
  int mask_step = 1;
  int zoom_q = 100;
  Domain::Position cursor_pos{};
  Domain::ViewportTileBounds bounds{};
  BucketRegionResult region;
  Core::FlatHashSet<Domain::Selection::EntityId, Domain::Selection::EntityIdHash>
      target_entity_set;
  UnifiedSilhouetteResult silhouette_result;
  TilePartCollector::SearchRangeCache search_range_cache{};
  BucketPreviewData preview;
  uint64_t next_revision = 1;

  struct StandbySlot {
    bool occupied = false;
    uint64_t last_use_order = 0;
    size_t alpha_mask_count = 0;
    bool had_missing_masks = false;
    Domain::Position cursor_pos{};
    uint16_t hovered_item_id = 0;
    BucketRegionResult region;
    Core::FlatHashSet<Domain::Selection::EntityId, Domain::Selection::EntityIdHash>
        target_entity_set;
    BucketPreviewData preview;
  };
  static constexpr size_t kStandbySlotCount = 3;
  std::array<StandbySlot, kStandbySlotCount> standby_slots{};
  uint64_t use_clock = 0;

  void clear() noexcept;
  [[nodiscard]] bool canReuseAtCursor(const Domain::ChunkedMap &liveMap,
                                      const Domain::Position &liveCursor,
                                      uint16_t liveHoveredItemId = 0) const;
};

/**
 * Pure zero-GL, zero-ImGui, zero-TileDiff cached preview pipeline for Ctrl+D
 * Bucket Fill, sharing UnifiedSilhouetteMask with Magic Wand.
 */
struct BucketRegionPreview {
  static bool update(const BucketPreviewRequest &req,
                     BucketRegionPreviewCache &cache);
};

} // namespace AppLogic
} // namespace MapEditor
