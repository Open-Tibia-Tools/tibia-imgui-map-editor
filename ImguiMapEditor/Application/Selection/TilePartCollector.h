#pragma once
#include "Application/Selection/ISelectionStrategy.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include <cstdint>
#include <functional>
#include <vector>

namespace MapEditor {

namespace Domain {
class Item;
class Tile;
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
 * Reusable, zero-per-tile-allocation 4-stage Tibia painter's-order collector
 * shared by HoverContourOcclusion and MagicWandUnifiedMask.
 */
class TilePartCollector {
public:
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

  using PartVisitor = std::function<void(
      const Domain::Selection::EntityId &id,
      const std::vector<Rendering::SpritePartRect> &parts)>;

  TilePartCollector(const Services::ClientDataService *client_data,
                    const Rendering::SpriteAlphaMaskCache *alpha_cache,
                    const SelectionPickContext &ctx,
                    Rendering::SpriteDimensionsResolver dims,
                    bool show_creatures);

  [[nodiscard]] static Rendering::SpriteDimensionsResolver makeDimsResolver(
      const Services::ClientDataService *client_data,
      const Services::SpriteManager *sprite_manager,
      const Rendering::SpriteAlphaMaskCache *fallback_cache) noexcept;

  [[nodiscard]] static int
  computeSearchRange(const Services::ClientDataService *client_data,
                     const Services::SpriteManager *sprite_manager,
                     int max_clamp = 14);

  [[nodiscard]] static const Domain::ItemType *
  lookupItemType(const Domain::Item *item,
                 const Services::ClientDataService *client_data) noexcept;

  [[nodiscard]] static bool
  isBlockingMultiTileCommon(const Domain::ItemType *type,
                            const Rendering::SpriteDimensionsResolver &dims);

  [[nodiscard]] static bool overlapsAabb(const Rendering::SpritePartRect &part,
                                         float min_x, float min_y, float max_x,
                                         float max_y) noexcept;

  void visitTile(const Domain::Tile &tile, const Domain::Position &pos,
                 float shift_x, float shift_y, bool fallback_frame0,
                 const PartVisitor &visit);

  void collectTileWithHit(
      const Domain::Tile &tile, const Domain::Position &pos, float shift_x,
      float shift_y, const Domain::Selection::EntityId *match_hit_id,
      std::vector<Rendering::SpritePartRect> *out_hit_parts,
      std::vector<Rendering::SpritePartRect> &out_occluders, bool filter_aabb,
      float hit_min_x, float hit_min_y, float hit_max_x, float hit_max_y);

private:
  void computeItemParts(const Domain::Item *item, const Domain::ItemType *type,
                        const Domain::Position &pos, float sx, float sy,
                        float elev, bool hook_south, bool hook_east,
                        bool fallback_frame0,
                        std::vector<Rendering::SpritePartRect> &out);

  void computeCreatureParts(const Domain::Tile &tile,
                            const Domain::Position &pos, float sx, float sy,
                            float elev,
                            std::vector<Rendering::SpritePartRect> &out);

  void buildSlots(const Domain::Tile &tile, const Domain::Item *&out_ground,
                  const Domain::ItemType *&out_ground_type,
                  bool &out_ground_in_stage_d, bool &out_defer_common,
                  bool &out_hook_south, bool &out_hook_east,
                  float &out_creature_elev);

  const Services::ClientDataService *client_data_ = nullptr;
  const Rendering::SpriteAlphaMaskCache *alpha_cache_ = nullptr;
  const SelectionPickContext &ctx_;
  Rendering::SpriteDimensionsResolver dims_{};
  bool show_creatures_ = true;

  std::vector<RawItem> raw_bottom_;
  std::vector<RawItem> raw_common_;
  std::vector<ItemSlot> on_bottom_;
  std::vector<ItemSlot> common_items_;
  std::vector<ItemSlot> on_top_;
  std::vector<Rendering::SpritePartRect> tmp_parts_;
};

} // namespace AppLogic
} // namespace MapEditor
