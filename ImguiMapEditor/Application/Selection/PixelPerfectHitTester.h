#pragma once
#include "Application/Selection/ISelectionStrategy.h"
#include "Domain/Position.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace MapEditor {

namespace Domain {
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class Tile;
struct Creature;
} // namespace Domain

namespace Rendering {
class SpriteAlphaMaskCache;
}

namespace Services {
class ClientDataService;
class SpriteManager;
} // namespace Services

namespace AppLogic {

/**
 * Tile-level pixel-perfect hit tester matching TileRendererDiagonal's exact
 * reverse 4-stage render order, elevation rules, and SpriteGeometry rects.
 */
class PixelPerfectHitTester {
public:
  PixelPerfectHitTester(const Services::ClientDataService *client_data,
                        Services::SpriteManager *sprite_manager,
                        Rendering::SpriteAlphaMaskCache *fallback_cache,
                        const SelectionPickContext &ctx);

  /**
   * Test a single tile at pos against a tile-local pixel coordinate.
   * @param is_origin_tile True when (dx == 0 && dy == 0) for Spawn/placeholder bounds.
   */
  [[nodiscard]] HoverTargetInfo
  findHitOnTile(const Domain::Tile *tile, const Domain::Position &pos,
                const glm::vec2 &local_px, bool is_origin_tile) const;

private:
  [[nodiscard]] const Domain::ItemType *
  resolveItemType(const Domain::Item *item) const;

  [[nodiscard]] bool
  isBlockingMultiTileCommon(const Domain::ItemType *type) const;

  [[nodiscard]] bool isSpritePixelOpaque(uint32_t sprite_id, int px, int py,
                                         int chebyshev_radius) const;

  [[nodiscard]] bool hitTestParts(const std::vector<Rendering::SpritePartRect> &parts,
                                  const glm::vec2 &local_px,
                                  int chebyshev_radius,
                                  glm::vec2 &out_min_px,
                                  glm::vec2 &out_max_px) const;

  [[nodiscard]] bool hitTestItem(const Domain::Item *item,
                                 const Domain::ItemType *item_type,
                                 const Domain::Position &tile_pos,
                                 const glm::vec2 &local_px, float elevation,
                                 bool hook_south, bool hook_east,
                                 bool allow_placeholder_fallback,
                                 glm::vec2 &out_min_px,
                                 glm::vec2 &out_max_px) const;

  [[nodiscard]] bool hitTestCreature(const Domain::Creature *creature,
                                     const Domain::Position &tile_pos,
                                     const glm::vec2 &local_px,
                                     float elevation,
                                     bool allow_placeholder_fallback,
                                     glm::vec2 &out_min_px,
                                     glm::vec2 &out_max_px) const;

  const Services::ClientDataService *client_data_ = nullptr;
  Services::SpriteManager *sprite_manager_ = nullptr;
  Rendering::SpriteAlphaMaskCache *fallback_cache_ = nullptr;
  const SelectionPickContext &ctx_;
  Rendering::SpriteDimensionsResolver dims_{};
  struct ItemSlot {
    const Domain::Item *item = nullptr;
    const Domain::ItemType *type = nullptr;
    uint32_t stack_index = 0;
    float elevation_before = 0.0f;
    bool is_ground = false;
  };
  struct RawItem {
    const Domain::Item *item = nullptr;
    const Domain::ItemType *type = nullptr;
    uint32_t stack_index = 0;
  };
  mutable std::vector<Rendering::SpritePartRect> scratch_parts_;
  mutable std::vector<ItemSlot> on_bottom_;
  mutable std::vector<ItemSlot> common_items_;
  mutable std::vector<ItemSlot> on_top_;
  mutable std::vector<RawItem> raw_bottom_;
  mutable std::vector<RawItem> raw_common_;
};

} // namespace AppLogic
} // namespace MapEditor
