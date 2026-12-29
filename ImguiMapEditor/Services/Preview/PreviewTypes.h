#pragma once
#include "Core/RenderLodPolicy.h"
#include "Core/TileIndicatorTypes.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class ChunkTileMask;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Preview {

/**
 * Per-frame zoom/LOD and viewport context pushed upstream from MapPanel into
 * PreviewService and active IPreviewProvider instances before getTiles() /
 * getFootprintMask().
 */
struct PreviewFrameContext {
  Domain::ViewportTileBounds viewport_bounds{};
  Core::PreviewDetailTier detail_tier = Core::PreviewDetailTier::FullWysiwyg;
  bool has_viewport = false;

  [[nodiscard]] constexpr bool
  operator==(const PreviewFrameContext &) const noexcept = default;
};

/**
 * Lightweight non-owning view over a provider's cached Domain::ChunkTileMask
 * for GPU TileMaskOverlayRenderer rendering (0 B upload per cursor move for
 * anchor-relative rigid/feathered/Paste/Drag masks).
 */
struct PreviewFootprintMaskView {
  const Domain::ChunkTileMask *mask = nullptr;
  const Domain::ChunkTileMask *invalid_mask = nullptr;
  Domain::Position origin{};
  bool is_world_space = false;
  bool is_destructive = false;
  bool is_invalid = false;
  uint32_t zone_color = 0;
  bool use_map_bounds = true;
};

/**
 * Style for rendering preview items.
 */
enum class PreviewStyle {
  Ghost,  // Semi-transparent blue tint (default for paint/paste/drag)
  Outline // Colored outline only
};

/**
 * Semantic role of an item or creature within a preview tile.
 * Distinguishes active brush targets from untouched map context items copied
 * solely for Z-layering/elevation, autoborder neighbor deltas, and erase
 * targets/survivors.
 */
enum class PreviewItemRole : uint8_t {
  Primary = 0,     // Newly placed / active brush target on primary footprint
  AutoBorderDelta, // Added/changed on neighbor tile due to autoborder/alignment
  ContextExisting, // Untouched existing map item copied for layering/elevation
  Doomed,          // Existing map item/creature that will be erased
  Surviving,       // Existing map item/creature surviving an erase preview
};

/**
 * Single item within a preview tile.
 * Lightweight POD structure for efficient storage.
 */
struct PreviewItemData {
  uint32_t itemId = 0;          // Server item ID
  uint16_t subtype = 0;         // Stack count or fluid type
  float elevationOffset = 0.0f; // Accumulated elevation (unzoomed world px)
  std::optional<uint16_t> explicit_subtype;
  PreviewItemRole role = PreviewItemRole::Primary;

  PreviewItemData() = default;
  PreviewItemData(uint32_t id, uint16_t sub = 0, float elev = 0.0f,
                  std::optional<uint16_t> explicitSub = std::nullopt,
                  PreviewItemRole itemRole = PreviewItemRole::Primary)
      : itemId(id), subtype(sub), elevationOffset(elev),
        explicit_subtype(explicitSub), role(itemRole) {}
};

/**
 * A tile containing preview items, creature, or spawn.
 * Position is relative to anchor (0,0,0 = cursor position).
 */
struct PreviewTileData {
  Domain::Position relativePosition{0, 0, 0};
  std::vector<PreviewItemData> items;
  std::vector<PreviewItemData> removed_items;

  // Creature name for creature drag preview (outfit looked up from
  // CreatureType)
  std::optional<std::string> creature_name;
  std::optional<Domain::Outfit> creature_outfit;
  uint8_t creature_direction = 2; // 0=North, 1=East, 2=South, 3=West
  bool creature_is_npc = false;
  PreviewItemRole creature_role = PreviewItemRole::Primary;

  // Spawn indicator for spawn drag preview
  bool has_spawn = false;
  bool spawn_is_npc = false;
  int32_t spawn_radius = 0; // Radius for drawing spawn border rectangle

  // Zone brush color overlay (for Flag, Eraser, House, Waypoint, Zone)
  // ARGB format, 0 means no zone overlay
  uint32_t zone_color = 0;

  // Optional GPU-replica tile indicator overlay (e.g., TownTempleBrush)
  Core::TileIndicatorType indicator_type = Core::TileIndicatorType::None;

  // Optional tile flag wash preview (e.g., PastePreviewProvider)
  Domain::TileFlag preview_flags = Domain::TileFlag::None;

  // True when placement at this tile is currently invalid (renders red tint).
  bool is_invalid = false;

  // True when Draw-on-floor-below punches a hole on this floor-z tile.
  bool is_floor_below_punch = false;

  // True when this preview tile represents a full replacement/erase snapshot
  // (do not merge hook flags from the underlying map tile).
  bool replace_map_hooks = false;

  // True when this preview tile represents an erase preview whose underlying
  // map tile should be visually masked before drawing post-erase items.
  bool is_erase_preview = false;

  // True when this tile belongs to an Erase / Ctrl+Erase brush cursor
  // footprint (merges into one unified Modern outer cursor frame with zero
  // wash fill while Classic mode uses zone_color unchanged).
  bool is_erase_footprint = false;

  // True when this tile is part of the primary brush/paste/drag footprint
  // (false for autoborder/alignment neighbor-only diff tiles).
  bool is_primary_footprint = true;

  // True when WYSIWYG silhouette should morphologically close internal pebble
  // gaps into a tight outer contour (e.g. sparse gravel/debris CarpetBrush)
  // while preserving strict 2.5D occlusion behind upright props/roofs.
  bool use_closed_outer_silhouette = false;

  // Non-zero for tiles belonging to the same composite stamp instance.
  uint16_t composite_group_id = 0;

  PreviewTileData() = default;
  explicit PreviewTileData(const Domain::Position &pos)
      : relativePosition(pos) {}
  PreviewTileData(int x, int y, int z = 0)
      : relativePosition(x, y, static_cast<int16_t>(z)) {}

  bool empty() const {
    return items.empty() && removed_items.empty() && !creature_name.has_value() &&
           !has_spawn && zone_color == 0 &&
           indicator_type == Core::TileIndicatorType::None &&
           preview_flags == Domain::TileFlag::None &&
           !is_floor_below_punch && !is_erase_preview && !is_erase_footprint;
  }

  void addItem(uint32_t itemId, uint16_t subtype = 0, float elevation = 0.0f,
               std::optional<uint16_t> explicitSubtype = std::nullopt,
               PreviewItemRole role = PreviewItemRole::Primary) {
    items.emplace_back(itemId, subtype, elevation, explicitSubtype, role);
  }

  void addRemovedItem(uint32_t itemId, uint16_t subtype = 0,
                      std::optional<uint16_t> explicitSubtype = std::nullopt) {
    removed_items.emplace_back(itemId, subtype, 0.0f, explicitSubtype,
                               PreviewItemRole::Doomed);
  }
};

/**
 * Bounding box for preview culling.
 * All coordinates are relative to anchor.
 */
struct PreviewBounds {
  int32_t minX = 0, maxX = 0;
  int32_t minY = 0, maxY = 0;
  int32_t minZ = 0, maxZ = 0;

  PreviewBounds() = default;

  void expand(int32_t x, int32_t y, int32_t z) noexcept {
    if (x < minX)
      minX = x;
    if (x > maxX)
      maxX = x;
    if (y < minY)
      minY = y;
    if (y > maxY)
      maxY = y;
    if (z < minZ)
      minZ = z;
    if (z > maxZ)
      maxZ = z;
  }

  void expand(const Domain::Position &pos) noexcept { expand(pos.x, pos.y, pos.z); }

  static PreviewBounds fromSingle() noexcept {
    return PreviewBounds(); // Default constructor gives all zeros
  }

  static PreviewBounds fromRange(const Domain::Position &minPos,
                                 const Domain::Position &maxPos) noexcept {
    PreviewBounds b;
    b.minX = minPos.x;
    b.maxX = maxPos.x;
    b.minY = minPos.y;
    b.maxY = maxPos.y;
    b.minZ = minPos.z;
    b.maxZ = maxPos.z;
    return b;
  }
};

} // namespace MapEditor::Services::Preview
