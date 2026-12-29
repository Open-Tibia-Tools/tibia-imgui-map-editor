#pragma once
#include "Application/Selection/ISelectionStrategy.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include <cstdint>
#include <span>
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
 * shared by HoverContourOcclusion, MagicWandUnifiedMask, and
 * PixelPerfectHitTester.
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

  struct BuiltTileSlots {
    const Domain::Item *ground = nullptr;
    const Domain::ItemType *ground_type = nullptr;
    bool ground_in_stage_d = false;
    bool defer_common = false;
    bool hook_south = false;
    bool hook_east = false;
    float creature_elevation = 0.0f;
    std::span<const ItemSlot> on_bottom;
    std::span<const ItemSlot> common_items;
    std::span<const ItemSlot> on_top;
  };

  struct SearchRangeCache {
    bool valid = false;
    const Services::ClientDataService *client_data = nullptr;
    size_t item_count = 0;
    const void *sprite_source = nullptr;
    uint64_t sprite_cache_gen = 0;
    int max_clamp = 0;
    int range = 4;
  };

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
                     int max_clamp = 14, SearchRangeCache *cache = nullptr);

  [[nodiscard]] static const Domain::ItemType *
  lookupItemType(const Domain::Item *item,
                 const Services::ClientDataService *client_data) noexcept;

  [[nodiscard]] static bool
  isBlockingMultiTileCommon(const Domain::ItemType *type,
                            const Rendering::SpriteDimensionsResolver &dims);

  [[nodiscard]] static bool overlapsAabb(const Rendering::SpritePartRect &part,
                                         float min_x, float min_y, float max_x,
                                         float max_y) noexcept;

  [[nodiscard]] static bool mayItemOverlapAabb(
      const Domain::ItemType *type, float sx, float sy, float elev,
      float min_x, float min_y, float max_x, float max_y,
      const Rendering::SpriteDimensionsResolver *dims = nullptr,
      float extra_pad = 0.0f) noexcept;

  [[nodiscard]] BuiltTileSlots buildSlots(const Domain::Tile &tile);

  template <typename ClassifyFn, typename AabbFilterFn, typename VisitFn>
  void visitTileClassified(const Domain::Tile &tile,
                           const Domain::Position &pos, float shift_x,
                           float shift_y, bool fallback_frame0,
                           ClassifyFn &&classify, AabbFilterFn &&passes_aabb,
                           VisitFn &&visit) {
    const BuiltTileSlots slots = buildSlots(tile);

    auto emitItem = [&](const ItemSlot &slot) {
      const Domain::Selection::EntityId id =
          slot.is_ground
              ? Domain::Selection::EntityId{pos, Domain::Selection::EntityType::Ground, 0u}
              : Domain::Selection::EntityId{pos, Domain::Selection::EntityType::Item, slot.stack_index};
      const auto role = classify(id, slot.type, slot.item);
      if (!passes_aabb(id, role, slot.type, shift_x, shift_y,
                       slot.elevation_before, dims_)) {
        return;
      }
      computeItemParts(slot.item, slot.type, pos,
                       {.shift_x = shift_x,
                        .shift_y = shift_y,
                        .elevation = slot.elevation_before,
                        .hook_south = slots.hook_south,
                        .hook_east = slots.hook_east,
                        .fallback_frame0 = fallback_frame0},
                       tmp_parts_);
      visit(id, role, slot.type, slot.item, tmp_parts_);
    };

    if (slots.ground && !slots.ground_in_stage_d) {
      emitItem({slots.ground, slots.ground_type, 0u, 0.0f, true});
    }
    for (const auto &s : slots.on_bottom) emitItem(s);
    if (!slots.defer_common) {
      for (const auto &s : slots.common_items) emitItem(s);
    }
    if (show_creatures_) {
      auto emitCreature = [&](const Domain::Creature *creature, uint32_t slot) {
        if (!creature) return;
        const Domain::Selection::EntityId cid{
            pos, Domain::Selection::EntityType::Creature, slot};
        const auto role = classify(cid, nullptr, nullptr);
        if (passes_aabb(cid, role, nullptr, shift_x, shift_y,
                        slots.creature_elevation, dims_)) {
          computeCreatureParts(*creature, pos, shift_x, shift_y,
                               slots.creature_elevation, tmp_parts_);
          visit(cid, role, nullptr, nullptr, tmp_parts_);
        }
      };
      emitCreature(tile.getMonster(), 0u);
      emitCreature(tile.getNpc(), 1u);
    }
    if (slots.defer_common) {
      for (const auto &s : slots.common_items) emitItem(s);
    }
    for (const auto &s : slots.on_top) emitItem(s);
  }

  void collectTileWithHit(
      const Domain::Tile &tile, const Domain::Position &pos, float shift_x,
      float shift_y, const Domain::Selection::EntityId *match_hit_id,
      std::vector<Rendering::SpritePartRect> *out_hit_parts,
      std::vector<Rendering::SpritePartRect> &out_occluders, bool filter_aabb,
      float hit_min_x, float hit_min_y, float hit_max_x, float hit_max_y);

private:
  struct ItemPartOptions {
    float shift_x = 0.0f;
    float shift_y = 0.0f;
    float elevation = 0.0f;
    bool hook_south = false;
    bool hook_east = false;
    bool fallback_frame0 = false;
  };

  void computeItemParts(const Domain::Item *item, const Domain::ItemType *type,
                        const Domain::Position &pos,
                        const ItemPartOptions &opts,
                        std::vector<Rendering::SpritePartRect> &out);

  void computeCreatureParts(const Domain::Creature &creature,
                            const Domain::Position &pos, float sx, float sy,
                            float elev,
                            std::vector<Rendering::SpritePartRect> &out);

  const Services::ClientDataService *client_data_ = nullptr;
  const Rendering::SpriteAlphaMaskCache *alpha_cache_ = nullptr;
  const SelectionPickContext *ctx_ptr_ = nullptr;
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
