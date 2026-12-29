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
 * Parity contracts (P1-13 / RME PR #1188):
 * - First ground (`!tile_has_ground`) is ALWAYS placed in `tile.ground_` even
 *   when `tile_has_items == true` or when the item is a standalone void/optional
 *   ground-typed border (`border_base_ground_id == 0`, e.g. dark wooden floor
 *   3140..3151, 7.60 earth optional 371..382), matching all reference servers.
 * - Legacy equivalent-border healing (`base + border` or multiple equivalent
 *   border children) replaces plain valid ground silently via `PlaceAsGround`
 *   when `is_border` is true (via client flag or XML `is_registered_border`).
 * - Any other 2nd ground item (`is_ground_tile && tile_has_ground`) NEVER enters
 *   `tile.items_`:
 *   - Canary (`last_ground_wins_always == true`): `ReplaceGround`.
 *   - TFS (`last_ground_wins_always == false`): `DropDuplicateGround` on
 *     `HOUSETILE`, after non-ground items (`tile_has_items`), or when existing
 *     ground is invalid; otherwise `ReplaceGround` (consecutive grounds replace
 *     even a complex `G1` while `tile == nullptr` on TFS).
 */
struct OtbmTileItemPlacementInput {
  OtbmItemSlot slot = OtbmItemSlot::ChildNode;
  bool tile_has_ground = false;
  bool tile_has_items = false;
  bool tile_ground_is_complex = false;
  bool tile_ground_is_invalid = false;
  uint32_t tile_ground_id = 0u;
  uint16_t tile_ground_base_id = 0u;
  bool is_ground_tile = false;
  bool is_border = false;
  uint16_t border_base_ground_id = 0u;
  bool last_ground_wins_always = false;
  bool is_house_tile = false;
};

[[nodiscard]] constexpr OtbmTileItemAction
DecideOtbmTileItemPlacement(const OtbmTileItemPlacementInput &in) noexcept {
  if (!in.is_ground_tile) {
    return OtbmTileItemAction::InsertIntoTileItems;
  }

  // First ground on the tile (allowed even if non-ground items were parsed first).
  // Reference servers place ANY ground-typed item (including standalone
  // ground-typed borders with border_base_ground_id == 0) into tile.ground_.
  if (!in.tile_has_ground) {
    return OtbmTileItemAction::PlaceAsGround;
  }

  // Heal legacy OTBM maps saved with base+border duplicates or multiple
  // equivalent-border children.
  if (!in.tile_ground_is_complex && !in.tile_ground_is_invalid &&
      in.is_border && in.border_base_ground_id != 0 &&
      (in.border_base_ground_id == in.tile_ground_id ||
       in.border_base_ground_id == in.tile_ground_base_id)) {
    return OtbmTileItemAction::PlaceAsGround;
  }

  // Second ground on an already-grounded tile: NEVER insert into tile.items_.
  // TFS servers overwrite even a complex G1 with a consecutive G2
  // while tile == nullptr (no non-ground items yet and not a house tile).
  if (in.last_ground_wins_always) {
    return OtbmTileItemAction::ReplaceGround;
  }
  if (in.is_house_tile || in.tile_has_items || in.tile_ground_is_invalid) {
    return OtbmTileItemAction::DropDuplicateGround;
  }
  return OtbmTileItemAction::ReplaceGround;
}

} // namespace MapEditor::IO
