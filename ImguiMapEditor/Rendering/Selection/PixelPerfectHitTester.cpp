#include "PixelPerfectHitTester.h"
#include "Rendering/Selection/TilePartCollector.h"
#include "Core/Config.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace MapEditor::Rendering {

using namespace Domain::Selection;

namespace {

constexpr int kFluidChebyshevRadius = 4;
constexpr int kHangableChebyshevRadius = 2;

void computeUnionBounds(const std::vector<Rendering::SpritePartRect> &parts,
                        glm::vec2 &out_min_px, glm::vec2 &out_max_px) noexcept {
  if (parts.empty()) {
    out_min_px = {0.0f, 0.0f};
    out_max_px = {Config::Rendering::TILE_SIZE, Config::Rendering::TILE_SIZE};
    return;
  }

  float min_x = std::numeric_limits<float>::max();
  float min_y = std::numeric_limits<float>::max();
  float max_x = std::numeric_limits<float>::lowest();
  float max_y = std::numeric_limits<float>::lowest();
  for (const auto &part : parts) {
    min_x = std::min(min_x, part.left);
    min_y = std::min(min_y, part.top);
    max_x = std::max(max_x, part.left + part.width);
    max_y = std::max(max_y, part.top + part.height);
  }
  out_min_px = {min_x, min_y};
  out_max_px = {max_x, max_y};
}

} // namespace

PixelPerfectHitTester::PixelPerfectHitTester(
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager,
    Rendering::SpriteAlphaMaskCache *fallback_cache,
    const SelectionPickContext &ctx)
    : client_data_(client_data), sprite_manager_(sprite_manager),
      fallback_cache_(fallback_cache), ctx_(ctx),
      dims_(TilePartCollector::makeDimsResolver(client_data, sprite_manager,
                                                fallback_cache)),
      collector_(client_data,
                 sprite_manager ? &sprite_manager->getAlphaMaskCache()
                                : fallback_cache,
                 ctx, dims_,
                 ctx.view_settings ? ctx.view_settings->show_creatures : true) {
  scratch_parts_.reserve(16);
}

bool PixelPerfectHitTester::isSpritePixelOpaque(uint32_t sprite_id, int px,
                                                int py,
                                                int chebyshev_radius) const {
  if (sprite_id == 0) {
    return false;
  }

  if (sprite_manager_) {
    auto &cache = sprite_manager_->getAlphaMaskCache();
    if (!cache.hasMask(sprite_id)) {
      if (!ctx_.allow_lazy_decode) {
        return false;
      }
      sprite_manager_->ensureAlphaMaskLoaded(sprite_id);
    }
    return (chebyshev_radius > 0)
               ? cache.isPixelOpaqueInRadius(sprite_id, px, py,
                                             chebyshev_radius)
               : cache.isPixelOpaque(sprite_id, px, py);
  }

  if (fallback_cache_) {
    if (!fallback_cache_->hasMask(sprite_id)) {
      if (!ctx_.allow_lazy_decode) {
        return false;
      }
      if (client_data_) {
        if (auto src = client_data_->getSpriteSource()) {
          if (auto decoded = src->loadDecodedSprite(sprite_id);
              decoded && decoded->valid()) {
            fallback_cache_->storeFromRgba(sprite_id, decoded->width,
                                           decoded->height, decoded->rgba_data);
          }
        }
      }
    }
    return (chebyshev_radius > 0)
               ? fallback_cache_->isPixelOpaqueInRadius(sprite_id, px, py,
                                                        chebyshev_radius)
               : fallback_cache_->isPixelOpaque(sprite_id, px, py);
  }

  return false;
}

bool PixelPerfectHitTester::hitTestParts(
    const std::vector<Rendering::SpritePartRect> &parts,
    const glm::vec2 &local_px, int chebyshev_radius, glm::vec2 &out_min_px,
    glm::vec2 &out_max_px) const {
  auto *cache =
      sprite_manager_ ? &sprite_manager_->getAlphaMaskCache() : fallback_cache_;
  for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
    const auto &part = *it;
    if (part.spriteId == 0 || part.texW == 0 || part.texH == 0) {
      continue;
    }

    const int px = static_cast<int>(std::floor(local_px.x - part.left));
    const int py = static_cast<int>(std::floor(local_px.y - part.top));
    if (px < -chebyshev_radius ||
        px >= static_cast<int>(part.texW) + chebyshev_radius ||
        py < -chebyshev_radius ||
        py >= static_cast<int>(part.texH) + chebyshev_radius) {
      continue;
    }

    if (cache) {
      auto view = cache->getMaskView(part.spriteId);
      if (view.isValid()) {
        if ((chebyshev_radius > 0)
                ? view.isOpaqueInRadius(px, py, chebyshev_radius)
                : view.isOpaque(px, py)) {
          computeUnionBounds(parts, out_min_px, out_max_px);
          return true;
        }
        continue;
      }
    }
    if (isSpritePixelOpaque(part.spriteId, px, py, chebyshev_radius)) {
      computeUnionBounds(parts, out_min_px, out_max_px);
      return true;
    }
  }
  return false;
}

bool PixelPerfectHitTester::hitTestItem(
    const Domain::Item *item, const Domain::ItemType *item_type,
    const Domain::Position &tile_pos, const glm::vec2 &local_px,
    const ItemHitTestOptions &opts, glm::vec2 &out_min_px,
    glm::vec2 &out_max_px) const {
  if (!item) {
    return false;
  }

  const float clamped_elev =
      std::clamp(opts.elevation, 0.0f, Config::Rendering::MAX_TILE_ELEVATION);

  // Conservative bbox rejection reusing TilePartCollector::mayItemOverlapAabb.
  if (item_type && !item_type->sprite_ids.empty() &&
      !TilePartCollector::mayItemOverlapAabb(
          item_type, 0.0f, 0.0f, clamped_elev, local_px.x, local_px.y,
          local_px.x, local_px.y, &dims_, 4.0f)) {
    return false;
  }

  if (!item_type || item_type->sprite_ids.empty()) {
    scratch_parts_.clear();
    if (!opts.allow_placeholder_fallback) {
      return false;
    }
    const float min_x = -clamped_elev;
    const float min_y = -clamped_elev;
    const float max_x = Config::Rendering::TILE_SIZE - clamped_elev;
    const float max_y = Config::Rendering::TILE_SIZE - clamped_elev;
    if (local_px.x >= min_x && local_px.x < max_x && local_px.y >= min_y &&
        local_px.y < max_y) {
      out_min_px = {min_x, min_y};
      out_max_px = {max_x, max_y};
      return true;
    }
    return false;
  }

  Rendering::ItemPartGeometryParams params{};
  params.tile_x = tile_pos.x;
  params.tile_y = tile_pos.y;
  params.tile_z = tile_pos.z;
  params.elevation = clamped_elev;
  params.has_subtype = true;
  params.subtype = item->getSubtype();
  params.hook_south = opts.hook_south;
  params.hook_east = opts.hook_east;
  params.anim_global_ms = ctx_.anim_time_ms;
  params.show_animations =
      ctx_.view_settings ? ctx_.view_settings->animate_items : true;
  params.zoom = (ctx_.zoom > 0.0f) ? ctx_.zoom : 1.0f;
  params.origin_x = 0.0f;
  params.origin_y = 0.0f;
  params.scale = 1.0f;
  params.fluid_mapping =
      ctx_.fluid_mapping.value_or(Domain::FluidMapping::Tfs);

  Rendering::computeItemPartRects(*item_type, params, dims_, scratch_parts_);
  const int radius = item_type->isFluidContainer() ? kFluidChebyshevRadius
                     : (item_type->isHangable() ? kHangableChebyshevRadius : 0);
  if (hitTestParts(scratch_parts_, local_px, radius, out_min_px, out_max_px)) {
    return true;
  }
  if (!ctx_.allow_lazy_decode && item_type->frames > 1 && params.show_animations) {
    const auto *cache =
        sprite_manager_ ? &sprite_manager_->getAlphaMaskCache() : fallback_cache_;
    const bool any_uncached =
        cache && std::any_of(scratch_parts_.begin(), scratch_parts_.end(),
                             [cache](const Rendering::SpritePartRect &p) {
                               return p.spriteId != 0 && !cache->hasMask(p.spriteId);
                             });
    if (any_uncached) {
      params.show_animations = false;
      params.anim_global_ms = 0;
      Rendering::computeItemPartRects(*item_type, params, dims_, scratch_parts_);
      return hitTestParts(scratch_parts_, local_px, radius, out_min_px, out_max_px);
    }
  }
  return false;
}

bool PixelPerfectHitTester::hitTestCreature(
    const Domain::Creature *creature, const Domain::Position &tile_pos,
    const glm::vec2 &local_px, float elevation, bool allow_placeholder_fallback,
    glm::vec2 &out_min_px, glm::vec2 &out_max_px) const {
  if (!creature) {
    return false;
  }

  const float clamped_elev =
      std::clamp(elevation, 0.0f, Config::Rendering::MAX_TILE_ELEVATION);

  Rendering::CreaturePartGeometryParams params{};
  params.tile_x = tile_pos.x;
  params.tile_y = tile_pos.y;
  params.tile_z = tile_pos.z;
  params.direction = static_cast<uint8_t>(creature->direction);
  params.elevation = clamped_elev;
  params.anim_global_ms = ctx_.anim_time_ms;
  params.anim_creature_ms =
      (ctx_.anim_creature_ms != 0) ? ctx_.anim_creature_ms : ctx_.anim_time_ms;
  params.show_item_animations =
      ctx_.view_settings ? ctx_.view_settings->animate_items : true;
  params.show_animations =
      ctx_.view_settings ? ctx_.view_settings->animate_creatures : true;
  params.zoom = (ctx_.zoom > 0.0f) ? ctx_.zoom : 1.0f;
  params.origin_x = 0.0f;
  params.origin_y = 0.0f;
  params.scale = 1.0f;
  params.fluid_mapping =
      ctx_.fluid_mapping.value_or(Domain::FluidMapping::Tfs);

  const bool has_parts = Rendering::computeCreaturePartRects(
      *creature, params, client_data_, dims_, scratch_parts_);
  if (!has_parts) {
    scratch_parts_.clear();
    if (!allow_placeholder_fallback) {
      return false;
    }
    const float min_x = -clamped_elev;
    const float min_y = -clamped_elev;
    const float max_x = Config::Rendering::TILE_SIZE - clamped_elev;
    const float max_y = Config::Rendering::TILE_SIZE - clamped_elev;
    if (local_px.x >= min_x && local_px.x < max_x && local_px.y >= min_y &&
        local_px.y < max_y) {
      out_min_px = {min_x, min_y};
      out_max_px = {max_x, max_y};
      return true;
    }
    return false;
  }

  return hitTestParts(scratch_parts_, local_px, 0, out_min_px, out_max_px);
}

HoverTargetInfo PixelPerfectHitTester::findHitOnTile(
    const Domain::Tile *tile, const Domain::Position &pos,
    const glm::vec2 &local_px, bool is_origin_tile) const {
  if (!tile) {
    return HoverTargetInfo::invalid();
  }

  const bool show_creatures =
      ctx_.view_settings ? ctx_.view_settings->show_creatures : true;
  const bool show_spawns =
      ctx_.view_settings ? ctx_.view_settings->show_spawns : true;

  const TilePartCollector::BuiltTileSlots slots = collector_.buildSlots(*tile);
  glm::vec2 min_px{0.0f, 0.0f};
  glm::vec2 max_px{Config::Rendering::TILE_SIZE, Config::Rendering::TILE_SIZE};

  auto testItemListReverse =
      [&](std::span<const TilePartCollector::ItemSlot> item_slots)
      -> HoverTargetInfo {
    for (auto it = item_slots.rbegin(); it != item_slots.rend(); ++it) {
      if (hitTestItem(it->item, it->type, pos, local_px,
                      {.elevation = it->elevation_before,
                       .hook_south = slots.hook_south,
                       .hook_east = slots.hook_east,
                       .allow_placeholder_fallback = is_origin_tile},
                      min_px, max_px)) {
        HoverTargetInfo hit;
        hit.entry = it->is_ground
                        ? SelectionEntry::forGround(pos, it->item->getServerId())
                        : SelectionEntry::forItem(pos, it->stack_index,
                                                  it->item->getServerId());
        hit.rect_min_local_px = min_px;
        hit.rect_max_local_px = max_px;
        return hit;
      }
    }
    return HoverTargetInfo::invalid();
  };

  if (auto hit = testItemListReverse(slots.on_top); hit.isValid()) return hit;
  if (slots.defer_common) {
    if (auto hit = testItemListReverse(slots.common_items); hit.isValid()) {
      return hit;
    }
  }
  if (show_creatures) {
    // Reverse painter's order: NPC is rendered after Monster, so test NPC first.
    for (const Domain::Creature *creature :
         {tile->getNpc(), tile->getMonster()}) {
      if (creature &&
          hitTestCreature(creature, pos, local_px, slots.creature_elevation,
                          is_origin_tile, min_px, max_px)) {
        return HoverTargetInfo{SelectionEntry::forCreature(pos), min_px,
                               max_px};
      }
    }
  }
  if (!slots.defer_common) {
    if (auto hit = testItemListReverse(slots.common_items); hit.isValid()) {
      return hit;
    }
  }
  if (auto hit = testItemListReverse(slots.on_bottom); hit.isValid()) {
    return hit;
  }
  if (show_spawns && is_origin_tile && tile->hasSpawn() &&
      local_px.x >= 0.0f && local_px.x < Config::Rendering::TILE_SIZE &&
      local_px.y >= 0.0f && local_px.y < Config::Rendering::TILE_SIZE) {
    return HoverTargetInfo{
        SelectionEntry::forSpawn(pos),
        {0.0f, 0.0f},
        {Config::Rendering::TILE_SIZE, Config::Rendering::TILE_SIZE}};
  }
  if (slots.ground && !slots.ground_in_stage_d &&
      hitTestItem(slots.ground, slots.ground_type, pos, local_px,
                  {.elevation = 0.0f,
                   .hook_south = slots.hook_south,
                   .hook_east = slots.hook_east,
                   .allow_placeholder_fallback = is_origin_tile},
                  min_px, max_px)) {
    return HoverTargetInfo{
        SelectionEntry::forGround(pos, slots.ground->getServerId()), min_px,
        max_px};
  }

  return HoverTargetInfo::invalid();
}

} // namespace MapEditor::Rendering
