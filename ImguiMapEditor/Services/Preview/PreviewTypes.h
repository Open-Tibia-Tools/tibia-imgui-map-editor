#pragma once
#include "Core/TileIndicatorTypes.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Services::Preview {

/**
 * Style for rendering preview items.
 */
enum class PreviewStyle {
  Ghost,  // Semi-transparent blue tint (default for paint/paste/drag)
  Outline // Colored outline only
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

  PreviewItemData() = default;
  PreviewItemData(uint32_t id, uint16_t sub = 0, float elev = 0.0f,
                  std::optional<uint16_t> explicitSub = std::nullopt)
      : itemId(id), subtype(sub), elevationOffset(elev),
        explicit_subtype(explicitSub) {}
};

/**
 * A tile containing preview items, creature, or spawn.
 * Position is relative to anchor (0,0,0 = cursor position).
 */
struct PreviewTileData {
  Domain::Position relativePosition{0, 0, 0};
  std::vector<PreviewItemData> items;

  // Creature name for creature drag preview (outfit looked up from
  // CreatureType)
  std::optional<std::string> creature_name;
  std::optional<Domain::Outfit> creature_outfit;
  uint8_t creature_direction = 2; // 0=North, 1=East, 2=South, 3=West
  bool creature_is_npc = false;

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

  // Non-zero for tiles belonging to the same composite stamp instance.
  uint16_t composite_group_id = 0;

  PreviewTileData() = default;
  explicit PreviewTileData(const Domain::Position &pos)
      : relativePosition(pos) {}
  PreviewTileData(int x, int y, int z = 0)
      : relativePosition(x, y, static_cast<int16_t>(z)) {}

  bool empty() const {
    return items.empty() && !creature_name.has_value() && !has_spawn &&
           zone_color == 0 &&
           indicator_type == Core::TileIndicatorType::None &&
           preview_flags == Domain::TileFlag::None &&
           !is_floor_below_punch && !is_erase_preview;
  }

  void addItem(uint32_t itemId, uint16_t subtype = 0, float elevation = 0.0f,
               std::optional<uint16_t> explicitSubtype = std::nullopt) {
    items.emplace_back(itemId, subtype, elevation, explicitSubtype);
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
};

} // namespace MapEditor::Services::Preview
