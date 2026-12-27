#include "PixelPerfectHitTester.h"
#include "Application/Selection/TilePartCollector.h"
#include "Core/Config.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace MapEditor::AppLogic {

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
                                                fallback_cache)) {
  scratch_parts_.reserve(16);
  on_bottom_.reserve(16);
  common_items_.reserve(16);
  on_top_.reserve(8);
  raw_bottom_.reserve(16);
  raw_common_.reserve(16);
}

const Domain::ItemType *
PixelPerfectHitTester::resolveItemType(const Domain::Item *item) const {
  if (!item) {
    return nullptr;
  }
  if (const auto *cached = item->getType()) {
    return cached;
  }
  if (!client_data_) {
    return nullptr;
  }
  if (const auto *by_server =
          client_data_->getItemTypeByServerId(item->getServerId())) {
    return by_server;
  }
  return client_data_->getItemTypeByClientId(item->getServerId());
}

bool PixelPerfectHitTester::isBlockingMultiTileCommon(
    const Domain::ItemType *type) const {
  return TilePartCollector::isBlockingMultiTileCommon(type, dims_);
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
    float elevation, bool hook_south, bool hook_east,
    bool allow_placeholder_fallback, glm::vec2 &out_min_px,
    glm::vec2 &out_max_px) const {
  if (!item) {
    return false;
  }

  const float clamped_elev =
      std::clamp(elevation, 0.0f, Config::Rendering::MAX_TILE_ELEVATION);

  // Conservative bbox rejection reusing TilePartCollector::mayItemOverlapAabb.
  if (item_type && !item_type->sprite_ids.empty() &&
      !TilePartCollector::mayItemOverlapAabb(
          item_type, 0.0f, 0.0f, clamped_elev, local_px.x, local_px.y,
          local_px.x, local_px.y, &dims_, 4.0f)) {
    return false;
  }

  if (!item_type || item_type->sprite_ids.empty()) {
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

  Rendering::ItemPartGeometryParams params{};
  params.tile_x = tile_pos.x;
  params.tile_y = tile_pos.y;
  params.tile_z = tile_pos.z;
  params.elevation = clamped_elev;
  params.has_subtype = true;
  params.subtype = item->getSubtype();
  params.hook_south = hook_south;
  params.hook_east = hook_east;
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

  constexpr float kMaxElev = Config::Rendering::MAX_TILE_ELEVATION;
  const bool show_creatures =
      ctx_.view_settings ? ctx_.view_settings->show_creatures : true;
  const bool show_spawns =
      ctx_.view_settings ? ctx_.view_settings->show_spawns : true;

  bool hook_south = false;
  bool hook_east = false;
  bool has_blocking_multi = false;

  on_bottom_.clear();
  common_items_.clear();
  on_top_.clear();
  raw_bottom_.clear();
  raw_common_.clear();

  const auto &items = tile->getItems();

  const bool allow_wall_fallback =
      !ctx_.view_settings || ctx_.view_settings->use_wall_hook_fallback;
  Rendering::ResolvedTileHooks hooks;
  const Domain::Item *ground = tile->hasGround() ? tile->getGround() : nullptr;
  const Domain::ItemType *ground_type = resolveItemType(ground);
  bool ground_in_stage_d = false;
  if (ground) {
    hooks.accumulate(ground_type, ground->getServerId(), client_data_,
                     allow_wall_fallback);
  }
  if (ground_type) {
    if (isBlockingMultiTileCommon(ground_type)) {
      ground_in_stage_d = true;
    }
  }

  for (uint32_t idx = 0; idx < static_cast<uint32_t>(items.size()); ++idx) {
    const Domain::Item *item = items[idx].get();
    if (!item) {
      continue;
    }
    const Domain::ItemType *type = resolveItemType(item);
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
  hook_south = hooks.hook_south;
  hook_east = hooks.hook_east;

  // Pass 2: compute forward cumulative elevation (Ground -> OnBottom -> Common -> Creature).
  float accumulated_elevation = 0.0f;
  if (ground && !ground_in_stage_d && ground_type && ground_type->hasElevation()) {
    accumulated_elevation = std::min(
        kMaxElev,
        accumulated_elevation + static_cast<float>(ground_type->elevation));
  }

  for (const auto &rb : raw_bottom_) {
    const float elev = std::min(accumulated_elevation, kMaxElev);
    on_bottom_.push_back({rb.item, rb.type, rb.stack_index, elev, false});
    if (rb.type && rb.type->hasElevation()) {
      accumulated_elevation = std::min(
          kMaxElev,
          accumulated_elevation + static_cast<float>(rb.type->elevation));
    }
  }

  if (ground && ground_in_stage_d) {
    const float elev = std::min(accumulated_elevation, kMaxElev);
    common_items_.push_back({ground, ground_type, 0u, elev, true});
    has_blocking_multi = true;
    if (ground_type && ground_type->hasElevation()) {
      accumulated_elevation = std::min(
          kMaxElev,
          accumulated_elevation + static_cast<float>(ground_type->elevation));
    }
  }

  for (const auto &rc : raw_common_) {
    const float elev = std::min(accumulated_elevation, kMaxElev);
    common_items_.push_back({rc.item, rc.type, rc.stack_index, elev, false});
    if (isBlockingMultiTileCommon(rc.type)) {
      has_blocking_multi = true;
    }
    if (rc.type && rc.type->hasElevation()) {
      accumulated_elevation = std::min(
          kMaxElev,
          accumulated_elevation + static_cast<float>(rc.type->elevation));
    }
  }

  const bool defer_common = has_blocking_multi && !tile->hasCreature();
  const float creature_elevation = std::min(accumulated_elevation, kMaxElev);
  glm::vec2 min_px{0.0f, 0.0f};
  glm::vec2 max_px{Config::Rendering::TILE_SIZE, Config::Rendering::TILE_SIZE};

  auto testItemListReverse = [&](const std::vector<ItemSlot> &slots) -> HoverTargetInfo {
    for (auto it = slots.rbegin(); it != slots.rend(); ++it) {
      if (hitTestItem(it->item, it->type, pos, local_px, it->elevation_before,
                      hook_south, hook_east, is_origin_tile, min_px, max_px)) {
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

  if (auto hit = testItemListReverse(on_top_); hit.isValid()) return hit;
  if (defer_common) {
    if (auto hit = testItemListReverse(common_items_); hit.isValid()) return hit;
  }
  if (show_creatures && tile->hasCreature() &&
      hitTestCreature(tile->getCreature(), pos, local_px, creature_elevation,
                      is_origin_tile, min_px, max_px)) {
    return HoverTargetInfo{SelectionEntry::forCreature(pos), min_px, max_px};
  }
  if (!defer_common) {
    if (auto hit = testItemListReverse(common_items_); hit.isValid()) return hit;
  }
  if (auto hit = testItemListReverse(on_bottom_); hit.isValid()) return hit;
  if (show_spawns && is_origin_tile && tile->hasSpawn() &&
      local_px.x >= 0.0f && local_px.x < Config::Rendering::TILE_SIZE &&
      local_px.y >= 0.0f && local_px.y < Config::Rendering::TILE_SIZE) {
    return HoverTargetInfo{
        SelectionEntry::forSpawn(pos),
        {0.0f, 0.0f},
        {Config::Rendering::TILE_SIZE, Config::Rendering::TILE_SIZE}};
  }
  if (ground && !ground_in_stage_d &&
      hitTestItem(ground, ground_type, pos, local_px, 0.0f, hook_south,
                  hook_east, is_origin_tile, min_px, max_px)) {
    return HoverTargetInfo{SelectionEntry::forGround(pos, ground->getServerId()),
                           min_px, max_px};
  }

  return HoverTargetInfo::invalid();
}

} // namespace MapEditor::AppLogic
