#pragma once

#include <cstdint>

namespace MapEditor::IO {

/**
 * Identifies where an item was decoded inside an OTBM tile node.
 */
enum class OtbmItemSlot : uint8_t {
  TileAttribute,
  ChildNode,
};

/**
 * Placement action for a decoded OTBM tile item.
 */
enum class OtbmTileItemAction : uint8_t {
  PlaceAsGround,
  InsertIntoTileItems,
};

/**
 * Decides how a deserialized OTBM item should be placed onto a tile.
 *
 * Ground-equivalent borders live directly in tile ground, prevents unrelated
 * child OTBM_ITEM nodes from overwriting existing ground or promoting
 * standalone void borders, and heals legacy duplicate (base + border) tiles.
 * Mirrors RME Redux `DecideOtbmTileItemPlacement`.
 */
[[nodiscard]] constexpr OtbmTileItemAction DecideOtbmTileItemPlacement(
    OtbmItemSlot slot,
    bool tile_has_ground,
    bool tile_has_items,
    bool tile_ground_is_complex,
    bool tile_ground_is_invalid,
    uint32_t tile_ground_id,
    uint16_t tile_ground_base_id,
    bool is_ground_tile,
    bool is_border,
    uint16_t border_base_ground_id) noexcept {
  if (slot == OtbmItemSlot::TileAttribute) {
    return is_ground_tile ? OtbmTileItemAction::PlaceAsGround
                          : OtbmTileItemAction::InsertIntoTileItems;
  }

  if (!is_ground_tile) {
    return OtbmTileItemAction::InsertIntoTileItems;
  }

  if (!tile_has_ground && !tile_has_items) {
    return (!is_border || border_base_ground_id != 0)
               ? OtbmTileItemAction::PlaceAsGround
               : OtbmTileItemAction::InsertIntoTileItems;
  }

  // Heal legacy OTBM maps saved with base+border duplicates or multiple
  // equivalent-border children.
  if (tile_has_ground && !tile_ground_is_complex && !tile_ground_is_invalid &&
      is_border && border_base_ground_id != 0 &&
      (border_base_ground_id == tile_ground_id ||
       border_base_ground_id == tile_ground_base_id)) {
    return OtbmTileItemAction::PlaceAsGround;
  }

  return OtbmTileItemAction::InsertIntoTileItems;
}

} // namespace MapEditor::IO
