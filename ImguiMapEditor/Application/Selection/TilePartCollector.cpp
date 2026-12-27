#include "TilePartCollector.h"
#include "Core/Config.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cstdlib>

namespace MapEditor::AppLogic {

using Domain::Selection::EntityId;
using Domain::Selection::EntityType;

namespace {
constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
} // namespace

TilePartCollector::TilePartCollector(
    const Services::ClientDataService *client_data,
    const Rendering::SpriteAlphaMaskCache *alpha_cache,
    const SelectionPickContext &ctx, Rendering::SpriteDimensionsResolver dims,
    bool show_creatures)
    : client_data_(client_data), alpha_cache_(alpha_cache), ctx_ptr_(&ctx),
      dims_(dims), show_creatures_(show_creatures) {
  raw_bottom_.reserve(16);
  raw_common_.reserve(16);
  on_bottom_.reserve(16);
  common_items_.reserve(16);
  on_top_.reserve(8);
  tmp_parts_.reserve(16);
}

int TilePartCollector::computeSearchRange(
    const Services::ClientDataService *client_data,
    const Services::SpriteManager *sprite_manager, int max_clamp,
    SearchRangeCache *cache) {
  const size_t item_count = client_data ? client_data->getItemTypes().size() : 0u;
  const void *spr_src =
      sprite_manager
          ? static_cast<const void *>(sprite_manager->getSpriteSource().get())
          : (client_data
                 ? static_cast<const void *>(client_data->getSpriteSource().get())
                 : nullptr);
  const uint64_t spr_gen =
      sprite_manager ? sprite_manager->getCacheGeneration() : 0u;
  const int eff_clamp = std::max(4, max_clamp);
  if (cache && cache->valid && cache->client_data == client_data &&
      cache->item_count == item_count && cache->sprite_source == spr_src &&
      cache->sprite_cache_gen == spr_gen && cache->max_clamp == eff_clamp) {
    return cache->range;
  }

  uint32_t max_sprite_dim_px = 64u;
  uint32_t max_draw_offset_px = 64u;
  if (client_data) {
    const auto &items = client_data->getItemTypes();
    const bool check_dims = (sprite_manager != nullptr) ||
                            (client_data->getSpriteSource() != nullptr);
    const auto dims = makeDimsResolver(client_data, sprite_manager, nullptr);
    for (const auto &item : items) {
      const uint32_t off_x =
          static_cast<uint32_t>(std::abs(static_cast<int>(item.draw_offset_x)));
      const uint32_t off_y =
          static_cast<uint32_t>(std::abs(static_cast<int>(item.draw_offset_y)));
      max_draw_offset_px = std::max(max_draw_offset_px, std::max(off_x, off_y));
      uint32_t cell_w = 32u;
      uint32_t cell_h = 32u;
      if (check_dims) {
        const uint32_t item_w =
            static_cast<uint32_t>(std::max<uint8_t>(1u, item.width));
        const uint32_t item_h =
            static_cast<uint32_t>(std::max<uint8_t>(1u, item.height));
        for (uint32_t sid : item.sprite_ids) {
          if (sid == 0) continue;
          const auto [pw, ph] = dims.resolve(sid);
          cell_w = std::max<uint32_t>(cell_w, pw);
          cell_h = std::max<uint32_t>(cell_h, ph);
          if (Rendering::computeSelectionSearchRangeTiles(
                  std::max(max_sprite_dim_px,
                           std::max(item_w * cell_w, item_h * cell_h)),
                  max_draw_offset_px) >= eff_clamp) {
            break;
          }
        }
      }
      const uint32_t total_w =
          static_cast<uint32_t>(std::max<uint8_t>(1u, item.width)) * cell_w;
      const uint32_t total_h =
          static_cast<uint32_t>(std::max<uint8_t>(1u, item.height)) * cell_h;
      max_sprite_dim_px =
          std::max(max_sprite_dim_px, std::max(total_w, total_h));
      if (Rendering::computeSelectionSearchRangeTiles(
              max_sprite_dim_px, max_draw_offset_px) >= eff_clamp) {
        break;
      }
    }
  }
  const int range = std::clamp(
      Rendering::computeSelectionSearchRangeTiles(max_sprite_dim_px,
                                                  max_draw_offset_px),
      4, eff_clamp);
  if (cache) {
    cache->valid = true;
    cache->client_data = client_data;
    cache->item_count = item_count;
    cache->sprite_source = spr_src;
    cache->sprite_cache_gen = spr_gen;
    cache->max_clamp = eff_clamp;
    cache->range = range;
  }
  return range;
}

Rendering::SpriteDimensionsResolver TilePartCollector::makeDimsResolver(
    const Services::ClientDataService *client_data,
    const Services::SpriteManager *sprite_manager,
    const Rendering::SpriteAlphaMaskCache *fallback_cache) noexcept {
  if (sprite_manager) {
    return Rendering::SpriteDimensionsResolver::fromSpriteManager(
        sprite_manager);
  }
  if (client_data && client_data->getSpriteSource()) {
    return Rendering::SpriteDimensionsResolver::fromSpriteSource(
        client_data->getSpriteSource().get());
  }
  if (fallback_cache) {
    return Rendering::SpriteDimensionsResolver::fromAlphaMaskCache(
        fallback_cache);
  }
  return {};
}

const Domain::ItemType *TilePartCollector::lookupItemType(
    const Domain::Item *item,
    const Services::ClientDataService *client_data) noexcept {
  if (!item) return nullptr;
  if (const auto *cached = item->getType()) return cached;
  if (!client_data) return nullptr;
  if (const auto *by_sid =
          client_data->getItemTypeByServerId(item->getServerId())) {
    return by_sid;
  }
  return client_data->getItemTypeByClientId(item->getServerId());
}

bool TilePartCollector::isBlockingMultiTileCommon(
    const Domain::ItemType *type,
    const Rendering::SpriteDimensionsResolver &dims) {
  if (!type || type->isGround() || type->isOnBottom() || type->isOnTop() ||
      !type->isBlocking() || type->isLyingObject()) {
    return false;
  }
  if (type->width > 1 || type->height > 1) return true;
  // Scan max (pixel_w, pixel_h) across all non-zero sprite_ids for multi-size appearances.
  uint16_t max_w = 0u;
  uint16_t max_h = 0u;
  for (uint32_t sid : type->sprite_ids) {
    if (sid == 0u) continue;
    const auto [pw, ph] = dims.resolve(sid);
    max_w = std::max(max_w, pw);
    max_h = std::max(max_h, ph);
    if (max_w > 32u || max_h > 32u) {
      return true;
    }
  }
  return false;
}

bool TilePartCollector::overlapsAabb(const Rendering::SpritePartRect &part,
                                     float min_x, float min_y, float max_x,
                                     float max_y) noexcept {
  if (part.spriteId == 0 || part.texW == 0 || part.texH == 0) return false;
  const float p_max_x = part.left + static_cast<float>(part.texW);
  const float p_max_y = part.top + static_cast<float>(part.texH);
  return p_max_x > min_x && part.left < max_x && p_max_y > min_y &&
         part.top < max_y;
}

bool TilePartCollector::mayItemOverlapAabb(
    const Domain::ItemType *type, float sx, float sy, float elev, float min_x,
    float min_y, float max_x, float max_y,
    const Rendering::SpriteDimensionsResolver *dims,
    float extra_pad) noexcept {
  if (!type) return true;
  const float pad = (dims != nullptr) ? 32.0f : 64.0f;
  const float se_x =
      sx + 32.0f - static_cast<float>(type->draw_offset_x) - elev + extra_pad;
  const float se_y =
      sy + 32.0f - static_cast<float>(type->draw_offset_y) - elev + extra_pad;
  if (se_x <= min_x || se_y <= min_y) {
    return false;
  }
  const float w_tiles = static_cast<float>(std::max<uint8_t>(1u, type->width));
  const float h_tiles = static_cast<float>(std::max<uint8_t>(1u, type->height));
  const float min_w = w_tiles * 32.0f + pad + extra_pad * 2.0f;
  const float min_h = h_tiles * 32.0f + pad + extra_pad * 2.0f;
  if ((se_x - min_w) < max_x && (se_y - min_h) < max_y) {
    return true;
  }
  uint32_t cell_w = 32u, cell_h = 32u;
  bool resolved_any = false;
  if (dims) {
    for (uint32_t sid : type->sprite_ids) {
      if (sid == 0) continue;
      const auto [pw, ph] = dims->resolve(sid);
      if (pw > 0 && ph > 0) {
        cell_w = std::max<uint32_t>(cell_w, pw);
        cell_h = std::max<uint32_t>(cell_h, ph);
        resolved_any = true;
      }
    }
  }
  if (!resolved_any) {
    cell_w = 64u;
    cell_h = 64u;
  }
  const float w = w_tiles * static_cast<float>(cell_w) + pad + extra_pad * 2.0f;
  const float h = h_tiles * static_cast<float>(cell_h) + pad + extra_pad * 2.0f;
  return (se_x - w) < max_x && (se_y - h) < max_y;
}

void TilePartCollector::computeItemParts(
    const Domain::Item *item, const Domain::ItemType *type,
    const Domain::Position &pos, float sx, float sy, float elev,
    bool hook_south, bool hook_east, bool fallback_frame0,
    std::vector<Rendering::SpritePartRect> &out) {
  out.clear();
  if (!item || !type || type->sprite_ids.empty() || !ctx_ptr_) return;
  const SelectionPickContext &ctx = *ctx_ptr_;
  Rendering::ItemPartGeometryParams params{
      pos.x,
      pos.y,
      pos.z,
      std::clamp(elev, 0.0f, kMaxElev),
      true,
      item->getSubtype(),
      hook_south,
      hook_east,
      ctx.anim_time_ms,
      ctx.view_settings ? ctx.view_settings->animate_items : true,
      (ctx.zoom > 0.0f) ? ctx.zoom : 1.0f,
      0u,
      sx,
      sy,
      1.0f,
      ctx.fluid_mapping.value_or(Domain::FluidMapping::Tfs)};
  Rendering::computeItemPartRects(*type, params, dims_, out);
  if (fallback_frame0 && alpha_cache_ && type->frames > 1 &&
      params.show_animations) {
    const bool missing = std::any_of(
        out.begin(), out.end(), [this](const Rendering::SpritePartRect &p) {
          return p.spriteId != 0 && !alpha_cache_->hasMask(p.spriteId);
        });
    if (missing) {
      params.show_animations = false;
      params.anim_global_ms = 0;
      Rendering::computeItemPartRects(*type, params, dims_, out);
    }
  }
}

void TilePartCollector::computeCreatureParts(
    const Domain::Tile &tile, const Domain::Position &pos, float sx, float sy,
    float elev, std::vector<Rendering::SpritePartRect> &out) {
  out.clear();
  const Domain::Creature *creature = tile.getCreature();
  if (!creature || !ctx_ptr_) return;
  const SelectionPickContext &ctx = *ctx_ptr_;
  Rendering::CreaturePartGeometryParams params{
      pos.x,
      pos.y,
      pos.z,
      static_cast<uint8_t>(creature->direction),
      std::clamp(elev, 0.0f, kMaxElev),
      ctx.anim_time_ms,
      (ctx.anim_creature_ms != 0) ? ctx.anim_creature_ms : ctx.anim_time_ms,
      ctx.view_settings ? ctx.view_settings->animate_items : true,
      ctx.view_settings ? ctx.view_settings->animate_creatures : true,
      (ctx.zoom > 0.0f) ? ctx.zoom : 1.0f,
      sx,
      sy,
      1.0f,
      ctx.fluid_mapping.value_or(Domain::FluidMapping::Tfs)};
  (void)Rendering::computeCreaturePartRects(*creature, params, client_data_,
                                            dims_, out);
}

void TilePartCollector::buildSlots(const Domain::Tile &tile,
                                   const Domain::Item *&out_ground,
                                   const Domain::ItemType *&out_ground_type,
                                   bool &out_ground_in_stage_d,
                                   bool &out_defer_common,
                                   bool &out_hook_south, bool &out_hook_east,
                                   float &out_creature_elev) {
  const bool allow_wall_fallback =
      !ctx_ptr_ || !ctx_ptr_->view_settings ||
      ctx_ptr_->view_settings->use_wall_hook_fallback;
  Rendering::ResolvedTileHooks hooks;
  out_ground = tile.hasGround() ? tile.getGround() : nullptr;
  out_ground_type = lookupItemType(out_ground, client_data_);
  out_ground_in_stage_d = false;
  bool has_blocking_multi = false;
  if (out_ground) {
    hooks.accumulate(out_ground_type, out_ground->getServerId(), client_data_,
                     allow_wall_fallback);
  }
  if (out_ground_type) {
    out_ground_in_stage_d = isBlockingMultiTileCommon(out_ground_type, dims_);
  }

  raw_bottom_.clear();
  raw_common_.clear();
  on_bottom_.clear();
  common_items_.clear();
  on_top_.clear();

  const auto &items = tile.getItems();
  for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
    const Domain::Item *item = items[idx].get();
    if (!item) continue;
    const Domain::ItemType *type = lookupItemType(item, client_data_);
    hooks.accumulate(type, item->getServerId(), client_data_,
                     allow_wall_fallback);
    if (type && type->isOnTop()) {
      on_top_.push_back({item, type, idx, 0.0f, false});
    } else if (type && type->isOnBottom()) {
      raw_bottom_.push_back({item, type, idx});
    } else {
      raw_common_.push_back({item, type, idx});
    }
  }
  hooks.finalize(allow_wall_fallback);
  out_hook_south = hooks.hook_south;
  out_hook_east = hooks.hook_east;

  float accum = 0.0f;
  if (out_ground && !out_ground_in_stage_d && out_ground_type &&
      out_ground_type->hasElevation()) {
    accum =
        std::min(kMaxElev, accum + static_cast<float>(out_ground_type->elevation));
  }
  // Zero-allocation 2-pass order 1 before != 1 matching ItemRenderer / TileRendererDiagonal.
  for (const auto &rb : raw_bottom_) {
    if (rb.type && rb.type->always_on_top_order == 1) {
      on_bottom_.push_back(
          {rb.item, rb.type, rb.stack_index, std::min(accum, kMaxElev), false});
      if (rb.type->hasElevation()) {
        accum = std::min(kMaxElev, accum + static_cast<float>(rb.type->elevation));
      }
    }
  }
  for (const auto &rb : raw_bottom_) {
    if (!rb.type || rb.type->always_on_top_order != 1) {
      on_bottom_.push_back(
          {rb.item, rb.type, rb.stack_index, std::min(accum, kMaxElev), false});
      if (rb.type && rb.type->hasElevation()) {
        accum = std::min(kMaxElev, accum + static_cast<float>(rb.type->elevation));
      }
    }
  }
  if (out_ground && out_ground_in_stage_d) {
    common_items_.push_back({out_ground, out_ground_type, 0u,
                             std::min(accum, kMaxElev), true});
    has_blocking_multi = true;
    if (out_ground_type && out_ground_type->hasElevation()) {
      accum = std::min(kMaxElev,
                       accum + static_cast<float>(out_ground_type->elevation));
    }
  }
  for (const auto &rc : raw_common_) {
    const float elev = std::min(accum, kMaxElev);
    common_items_.push_back({rc.item, rc.type, rc.stack_index, elev, false});
    if (isBlockingMultiTileCommon(rc.type, dims_)) {
      has_blocking_multi = true;
    }
    if (rc.type && rc.type->hasElevation()) {
      accum = std::min(kMaxElev, accum + static_cast<float>(rc.type->elevation));
    }
  }
  out_defer_common = has_blocking_multi && !tile.hasCreature();
  out_creature_elev = std::min(accum, kMaxElev);
}

void TilePartCollector::collectTileWithHit(
    const Domain::Tile &tile, const Domain::Position &pos, float shift_x,
    float shift_y, const EntityId *match_hit_id,
    std::vector<Rendering::SpritePartRect> *out_hit_parts,
    std::vector<Rendering::SpritePartRect> &out_occluders, bool filter_aabb,
    float hit_min_x, float hit_min_y, float hit_max_x, float hit_max_y) {
  const Domain::Item *ground = nullptr;
  const Domain::ItemType *ground_type = nullptr;
  bool ground_in_stage_d = false, defer_common = false;
  bool hook_south = false, hook_east = false;
  float creature_elev = 0.0f;
  buildSlots(tile, ground, ground_type, ground_in_stage_d, defer_common,
             hook_south, hook_east, creature_elev);

  const bool fallback_frame0 = ctx_ptr_ ? !ctx_ptr_->allow_lazy_decode : true;
  bool seen_hit = (match_hit_id == nullptr);
  auto flushTmp = [&]() {
    for (const auto &p : tmp_parts_) {
      if (!filter_aabb ||
          overlapsAabb(p, hit_min_x, hit_min_y, hit_max_x, hit_max_y)) {
        out_occluders.push_back(p);
      }
    }
  };
  auto visitItem = [&](const ItemSlot &slot) {
    const bool is_hit =
        match_hit_id &&
        ((slot.is_ground && match_hit_id->type == EntityType::Ground) ||
         (!slot.is_ground && match_hit_id->type == EntityType::Item &&
          match_hit_id->stack_index == slot.stack_index));
    if (is_hit && out_hit_parts) {
      computeItemParts(slot.item, slot.type, pos, shift_x, shift_y,
                       slot.elevation_before, hook_south, hook_east,
                       fallback_frame0, *out_hit_parts);
      seen_hit = true;
      return;
    }
    if (!seen_hit) return;
    if (filter_aabb &&
        !mayItemOverlapAabb(slot.type, shift_x, shift_y, slot.elevation_before,
                            hit_min_x, hit_min_y, hit_max_x, hit_max_y, &dims_)) {
      return;
    }
    computeItemParts(slot.item, slot.type, pos, shift_x, shift_y,
                     slot.elevation_before, hook_south, hook_east,
                     fallback_frame0, tmp_parts_);
    flushTmp();
  };

  if (ground && !ground_in_stage_d) {
    visitItem({ground, ground_type, 0u, 0.0f, true});
  }
  for (const auto &s : on_bottom_) visitItem(s);
  if (!defer_common) {
    for (const auto &s : common_items_) visitItem(s);
  }
  if (show_creatures_ && tile.hasCreature()) {
    const bool is_hit =
        match_hit_id && match_hit_id->type == EntityType::Creature;
    if (is_hit && out_hit_parts) {
      computeCreatureParts(tile, pos, shift_x, shift_y, creature_elev,
                           *out_hit_parts);
      seen_hit = true;
    } else if (seen_hit) {
      computeCreatureParts(tile, pos, shift_x, shift_y, creature_elev,
                           tmp_parts_);
      flushTmp();
    }
  }
  if (defer_common) {
    for (const auto &s : common_items_) visitItem(s);
  }
  for (const auto &s : on_top_) visitItem(s);
}

} // namespace MapEditor::AppLogic
