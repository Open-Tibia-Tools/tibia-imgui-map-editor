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
  ReplaceGround,
  DropDuplicateGround,
};

/**
 * Decides how a deserialized OTBM item should be placed onto a tile.
 *
 * Parity contracts:
 * - First ground (`!tile_has_ground`) is placed in `tile.ground_` even if
 *   `tile_has_items == true` (matching all 7 servers), except standalone void
 *   ground-typed borders (`ChildNode` with `is_border && border_base_ground_id == 0`).
 * - Legacy equivalent-border healing (`base + border` or equivalent border)
 *   replaces plain ground silently via `PlaceAsGround`.
 * - Any other 2nd ground item (`is_ground_tile && tile_has_ground`) NEVER enters
 *   `tile.items_`:
 *   - Canary (`last_ground_wins_always == true`): `ReplaceGround`.
 *   - TFS (`last_ground_wins_always == false`): `DropDuplicateGround` on
 *     `HOUSETILE`, after non-ground items (`tile_has_items`), or when existing
 *     ground is complex/invalid; otherwise `ReplaceGround` (consecutive plain grounds).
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
    uint16_t border_base_ground_id,
    bool last_ground_wins_always = false,
    bool is_house_tile = false) noexcept {
  if (!is_ground_tile) {
    return OtbmTileItemAction::InsertIntoTileItems;
  }

  // First ground on the tile (allowed even if non-ground items were parsed first).
  // Reference servers place ANY ground-typed item (including standalone
  // ground-typed borders with border_base_ground_id == 0) into tile.ground_.
  if (!tile_has_ground) {
    return OtbmTileItemAction::PlaceAsGround;
  }

  // Heal legacy OTBM maps saved with base+border duplicates or multiple
  // equivalent-border children.
  if (!tile_ground_is_complex && !tile_ground_is_invalid && is_border &&
      border_base_ground_id != 0 &&
      (border_base_ground_id == tile_ground_id ||
       border_base_ground_id == tile_ground_base_id)) {
    return OtbmTileItemAction::PlaceAsGround;
  }

  // Second ground on an already-grounded tile: NEVER insert into tile.items_.
  // TFS servers overwrite even a complex G1 with a consecutive G2
  // while tile == nullptr (no non-ground items yet and not a house tile).
  if (last_ground_wins_always) {
    return OtbmTileItemAction::ReplaceGround;
  }
  if (is_house_tile || tile_has_items || tile_ground_is_invalid) {
    return OtbmTileItemAction::DropDuplicateGround;
  }
  return OtbmTileItemAction::ReplaceGround;
}

} // namespace MapEditor::IO
