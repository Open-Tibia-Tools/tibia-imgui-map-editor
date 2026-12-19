#include "Rendering/Passes/IngamePreviewRenderer.h"

#include "Core/Config.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Tile/TileOcclusionRules.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewPathfinder.h"
#include "Services/GamePreview/TileTraversalRules.h"
#include "Services/LightingPolicy.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace MapEditor::Rendering {
namespace {

constexpr float kTileSizeF = Config::Rendering::TILE_SIZE;
constexpr float kMaxElevation = Config::Rendering::MAX_TILE_ELEVATION;
constexpr int kTransparentNearRadius = 2;

const Domain::ItemType *resolvePreviewItemType(
    const Domain::Item *item, bool tile_opened,
    const Services::ClientDataService *client_data) {
  if (!item) return nullptr;
  const uint32_t sid = item->getServerId();
  if (tile_opened && client_data) {
    if (Services::GamePreview::isDoorItem(item, client_data)) {
      const uint16_t toggled_id =
          client_data->resolveToggledDoorId(static_cast<uint16_t>(sid));
      if (toggled_id != 0) {
        if (const auto *toggled_type = client_data->getItemTypeByServerId(toggled_id)) {
          return toggled_type;
        }
      }
    }
    if (Services::GamePreview::isToggleableHoleId(sid)) {
      const uint16_t open_id =
          Services::ClientDataService::resolveOpenedHoleId(static_cast<uint16_t>(sid));
      if (open_id != 0) {
        if (const auto *open_type = client_data->getItemTypeByServerId(open_id)) {
          return open_type;
        }
      }
    }
  }
  const Domain::ItemType *t = item->getType();
  return (t || !client_data) ? t : client_data->getItemTypeByServerId(sid);
}

bool tileAboveHasTranslucentLight(const Domain::ChunkedMap &map, int tx, int ty,
                                  const Services::ClientDataService *client_data) {
  const Domain::Tile *above =
      map.getTile(tx, ty, static_cast<int16_t>(FloorConstants::SEA_FLOOR));
  if (!above) return false;
  auto isTrans = [&](const Domain::Item *item) -> bool {
    if (!item) return false;
    const Domain::ItemType *t = item->getType();
    if (!t && client_data) t = client_data->getItemTypeByServerId(item->getServerId());
    return t && t->hasFlag(Domain::ItemFlag::Translucent);
  };
  if (isTrans(above->getGround())) return true;
  for (const auto &item : above->getItems()) {
    if (isTrans(item.get())) return true;
  }
  return false;
}

} // namespace

Domain::Position IngamePreviewRenderer::computeWalkingTile(
    const Domain::PreviewPlayerState &player) const noexcept {
  // OTClient Redemption NW/SE diagonal half-step hysteresis (creature.cpp:765-770).
  if (player.walking && player.diagonal_step &&
      std::abs(player.walk_offset_x) > 16.0f &&
      std::abs(player.walk_offset_y) > 16.0f &&
      (player.last_step_dir == Services::GamePreview::DIR_NORTHWEST ||
       player.last_step_dir == Services::GamePreview::DIR_SOUTHEAST)) {
    return player.prev_pos;
  }

  // OTClient Creature::getDisplacement() uses lookType (or lookItem disguise),
  // never lookMount.
  float disp_x = 0.0f, disp_y = 0.0f;
  if (client_data_) {
    if (player.outfit.lookType > 0) {
      if (const IO::ClientItem *od = client_data_->getOutfitData(player.outfit.lookType);
          od && od->has_offset) {
        disp_x = static_cast<float>(od->offset_x);
        disp_y = static_cast<float>(od->offset_y);
      }
    } else if (player.outfit.lookItem > 0) {
      const Domain::ItemType *it = client_data_->getItemTypeByServerId(player.outfit.lookItem);
      if (!it) it = client_data_->getItemTypeByClientId(player.outfit.lookItem);
      if (it) {
        disp_x = static_cast<float>(it->draw_offset_x);
        disp_y = static_cast<float>(it->draw_offset_y);
      }
    }
  }

  // Match OTClient v8 Creature::updateWalkingTile (creature.cpp:540-570).
  const float br_x = kTileSizeF + (player.walk_offset_x - disp_x) + (kTileSizeF - 1.0f);
  const float br_y = kTileSizeF + (player.walk_offset_y - disp_y) + (kTileSizeF - 1.0f);
  for (int xi = -1; xi <= 1; ++xi) {
    const float rx0 = static_cast<float>(xi + 1) * kTileSizeF;
    if (br_x < rx0 || br_x >= rx0 + kTileSizeF) continue;
    for (int yi = -1; yi <= 1; ++yi) {
      const float ry0 = static_cast<float>(yi + 1) * kTileSizeF;
      if (br_y >= ry0 && br_y < ry0 + kTileSizeF) {
        return Domain::Position{player.pos.x + xi, player.pos.y + yi, player.pos.z};
      }
    }
  }
  return player.pos;
}

void IngamePreviewRenderer::emitPreviewItem(
    const ItemRenderer::RenderItem &entry, int tx, int ty, int z, float px,
    float py, float tile_alpha, bool hook_south, bool hook_east,
    const AnimationTicks &anim_ticks, bool collect_lighting, float *elev_out) {
  if (collect_lighting) recordItemLight(entry.type, px, py, elev_out ? *elev_out : 0.0f);
  preview_item_renderer_.queueWithColor(
      entry.type, px, py, kTileSizeF, tx, ty, z, anim_ticks, missing_sprites_,
      1.0f, 1.0f, 1.0f, tile_alpha, elev_out, entry.item, 0, hook_south, hook_east);
}

void IngamePreviewRenderer::renderFloorTiles(
    const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const FramebufferCrop &crop, const FloorRenderContext &fc,
    const AnimationTicks &anim_ticks, bool anim_creatures) {
  const int z_shift = fc.cam_z - fc.z;
  const int cover_x = fc.cam_x + z_shift;
  const int cover_y = fc.cam_y + z_shift;
  const bool check_opened = !state.player.opened_preview_tiles.empty();
  const TileColor white(1.0f, 1.0f, 1.0f);

  floor_lights_.clear();

  // Pass 1 (OTClient v8 GameMapDrawGroundFirst): flat 1x1 grounds & borders.
  for (int diag = fc.min_diag; diag <= fc.max_diag; ++diag) {
    const int gx_start = std::max(fc.min_gx, diag - fc.max_gy);
    const int gx_end = std::min(fc.max_gx, diag - fc.min_gy);
    for (int gx = gx_start; gx <= gx_end; ++gx) {
      const int gy = diag - gx;
      const int tx = fc.cam_x + z_shift + (gx - crop.virtual_center_x);
      const int ty = fc.cam_y + z_shift + (gy - crop.virtual_center_y);
      const float px = static_cast<float>(gx) * kTileSizeF;
      const float py = static_cast<float>(gy) * kTileSizeF;

      if (fc.collect_lighting && fc.z == FloorConstants::UNDERGROUND_FLOOR &&
          tileAboveHasTranslucentLight(map, tx, ty, client_data_)) {
        floor_lights_.push_back({px + 16.0f, py + 16.0f, 1u, 215u});
      }

      const Domain::Tile *tile = map.getTile(tx, ty, static_cast<int16_t>(fc.z));
      if (!tile) continue;

      const bool is_near_cam = fc.transparent_mode &&
                               std::abs(tx - cover_x) <= kTransparentNearRadius &&
                               std::abs(ty - cover_y) <= kTransparentNearRadius;
      const float tile_alpha = fc.transparent_mode
          ? (is_near_cam ? IngameFloorFade::TRANSPARENT_NEAR_ALPHA
                         : IngameFloorFade::TRANSPARENT_FAR_ALPHA)
          : fc.draw_alpha;

      if (fc.collect_lighting && !fc.fading_out && !is_near_cam &&
          floor_calculator_->tileCanShade(tile, client_data_)) {
        preview_light_map_.resetShade(gx, gy);
      }

      const bool tile_opened = check_opened &&
          state.player.opened_preview_tiles.contains(Services::GamePreview::packTilePos(
              Domain::Position{tx, ty, static_cast<int16_t>(fc.z)}));
      drawTileGround(*tile, tx, ty, fc.z, px, py, tile_alpha, tile_opened,
                     anim_ticks, fc.collect_lighting);
    }
  }

  // Pass 2: 4-stage per-diagonal ordering so blocking multi-tile common items
  // (e.g. railings 1571/1573) occlude creatures on the same diagonal while
  // AlwaysOnBottom walls (1060/1061) stay behind them.
  bool player_drawn = false;
  const bool player_ne_sw_before_tile =
      state.player.walking &&
      (state.player.last_step_dir == Services::GamePreview::DIR_NORTHEAST ||
       state.player.last_step_dir == Services::GamePreview::DIR_SOUTHWEST) &&
      fc.walking_tile != state.player.pos;
  auto emitPlayerAt = [&](float alpha) {
    const float p_px = static_cast<float>(
        crop.virtual_center_x + (state.player.pos.x - fc.cam_x) - z_shift) * kTileSizeF;
    const float p_py = static_cast<float>(
        crop.virtual_center_y + (state.player.pos.y - fc.cam_y) - z_shift) * kTileSizeF;
    drawPlayer(state.player, p_px, p_py, alpha, anim_ticks,
               fc.collect_lighting, state.server_light);
    player_drawn = true;
  };

  for (int diag = fc.min_diag; diag <= fc.max_diag; ++diag) {
    diag_slots_.clear();
    bottom_items_.clear();
    common_items_.clear();
    on_top_items_.clear();

    const int gx_start = std::max(fc.min_gx, diag - fc.max_gy);
    const int gx_end = std::min(fc.max_gx, diag - fc.min_gy);
    for (int gx = gx_start; gx <= gx_end; ++gx) {
      const int gy = diag - gx;
      const int tx = fc.cam_x + z_shift + (gx - crop.virtual_center_x);
      const int ty = fc.cam_y + z_shift + (gy - crop.virtual_center_y);
      const bool draw_player_here = fc.show_player && fc.z == state.player.pos.z &&
                                    tx == fc.walking_tile.x && ty == fc.walking_tile.y;
      const Domain::Tile *tile = map.getTile(tx, ty, static_cast<int16_t>(fc.z));
      if (!tile && !draw_player_here) continue;

      const bool is_near_cam = fc.transparent_mode &&
                               std::abs(tx - cover_x) <= kTransparentNearRadius &&
                               std::abs(ty - cover_y) <= kTransparentNearRadius;
      const float tile_alpha = fc.transparent_mode
          ? (is_near_cam ? IngameFloorFade::TRANSPARENT_NEAR_ALPHA
                         : IngameFloorFade::TRANSPARENT_FAR_ALPHA)
          : fc.draw_alpha;

      DiagTileSlot slot;
      slot.tile = tile;
      slot.tx = tx;
      slot.ty = ty;
      slot.px = static_cast<float>(gx) * kTileSizeF;
      slot.py = static_cast<float>(gy) * kTileSizeF;
      slot.tile_alpha = tile_alpha;
      slot.draw_player_here = draw_player_here;
      slot.tile_opened = tile && check_opened &&
          state.player.opened_preview_tiles.contains(Services::GamePreview::packTilePos(
              Domain::Position{tx, ty, static_cast<int16_t>(fc.z)}));
      slot.bottom_begin = bottom_items_.size();
      slot.common_begin = common_items_.size();
      slot.on_top_begin = on_top_items_.size();

      if (tile) {
        slot.ground = tile->getGround();
        slot.gtype = resolvePreviewItemType(slot.ground, slot.tile_opened, client_data_);
        slot.tile_ground_is_flat =
            (slot.ground == nullptr) ||
            (slot.gtype != nullptr && isSingleTileSurface(slot.gtype, sprite_manager_));
        if (slot.gtype) {
          slot.hook_south |= slot.gtype->hookSouth();
          slot.hook_east |= slot.gtype->hookEast();
        }
        bool has_blocking_multi = false;
        // Defense-in-depth: if a non-ground blocking multi-tile common item
        // (e.g. railing 1571/1573) sits in slot.ground, route it through the
        // common-item path so it defers to Stage 2d after creatures/player.
        if (slot.ground && slot.gtype &&
            isBlockingMultiTileCommon(slot.gtype, sprite_manager_)) {
          common_items_.push_back({slot.ground, slot.gtype});
          has_blocking_multi = true;
          slot.ground = nullptr;
          slot.gtype = nullptr;
          slot.tile_ground_is_flat = true;
        }
        for (const auto &item_ptr : tile->getItems()) {
          const Domain::Item *item = item_ptr.get();
          if (!item) continue;
          const Domain::ItemType *type = resolvePreviewItemType(item, slot.tile_opened, client_data_);
          if (!type || !type->isValidForRendering()) continue;
          slot.hook_south |= type->hookSouth();
          slot.hook_east |= type->hookEast();
          if (type->isOnBottom()) {
            if (slot.tile_ground_is_flat && type->isBorder() &&
                isSingleTileSurface(type, sprite_manager_)) {
              if (type->hasElevation()) {
                slot.elevation = std::min(
                    kMaxElevation, slot.elevation + static_cast<float>(type->elevation));
              }
            } else {
              bottom_items_.push_back({item, type});
            }
          } else if (type->isOnTop()) {
            on_top_items_.push_back({item, type});
          } else {
            common_items_.push_back({item, type});
            if (isBlockingMultiTileCommon(type, sprite_manager_)) {
              has_blocking_multi = true;
            }
          }
        }
        slot.defer_common_after_creatures =
            has_blocking_multi && !draw_player_here && !tile->hasCreature();
      }
      slot.bottom_count = bottom_items_.size() - slot.bottom_begin;
      slot.common_count = common_items_.size() - slot.common_begin;
      slot.on_top_count = on_top_items_.size() - slot.on_top_begin;
      diag_slots_.push_back(slot);
    }

    if (diag_slots_.empty()) continue;

    // Stage 2a: NE/SW walking corner player, non-flat grounds, and bottom walls.
    for (auto &slot : diag_slots_) {
      if (slot.draw_player_here && player_ne_sw_before_tile && !player_drawn) {
        emitPlayerAt(slot.tile_alpha);
      }
      if (!slot.tile) continue;
      if (slot.ground) {
        if (!slot.tile_ground_is_flat) {
          if (slot.gtype) {
            if (fc.collect_lighting) recordItemLight(slot.gtype, slot.px, slot.py, slot.elevation);
            preview_item_renderer_.queueWithColor(
                slot.gtype, slot.px, slot.py, kTileSizeF, slot.tx, slot.ty, fc.z,
                anim_ticks, missing_sprites_, 1.0f, 1.0f, 1.0f, slot.tile_alpha,
                &slot.elevation, slot.ground, 0, slot.hook_south, slot.hook_east);
          } else {
            preview_ground_renderer_.queue(
                slot.ground, slot.px, slot.py, kTileSizeF, slot.tx, slot.ty, fc.z,
                anim_ticks, white, slot.tile_alpha, false, &preview_clean_settings_,
                missing_sprites_, &slot.elevation);
          }
        } else if (slot.gtype && slot.gtype->hasElevation()) {
          slot.elevation = std::min(
              kMaxElevation, slot.elevation + static_cast<float>(slot.gtype->elevation));
        }
      }
      for (size_t i = 0; i < slot.bottom_count; ++i) {
        emitPreviewItem(bottom_items_[slot.bottom_begin + i], slot.tx, slot.ty, fc.z,
                        slot.px, slot.py, slot.tile_alpha, slot.hook_south, slot.hook_east,
                        anim_ticks, fc.collect_lighting, &slot.elevation);
      }
    }

    // Stage 2b: non-deferred common items.
    for (auto &slot : diag_slots_) {
      if (!slot.tile || slot.defer_common_after_creatures) continue;
      for (size_t i = 0; i < slot.common_count; ++i) {
        emitPreviewItem(common_items_[slot.common_begin + i], slot.tx, slot.ty, fc.z,
                        slot.px, slot.py, slot.tile_alpha, slot.hook_south, slot.hook_east,
                        anim_ticks, fc.collect_lighting, &slot.elevation);
      }
    }

    // Stage 2c: map creatures and local player.
    for (auto &slot : diag_slots_) {
      if (slot.tile && slot.tile->hasCreature()) {
        if (const Domain::Creature *creature = slot.tile->getCreature()) {
          preview_creature_renderer_.queue(
              creature, slot.px, slot.py, kTileSizeF, slot.tx, slot.ty, fc.z,
              anim_ticks, white, slot.tile_alpha, static_cast<uint8_t>(creature->direction),
              anim_creatures, slot.elevation, missing_sprites_);
        }
      }
      if (slot.draw_player_here && !player_drawn) {
        emitPlayerAt(slot.tile_alpha);
      }
    }

    // Stage 2d: deferred blocking multi-tile common stacks + OnTop items.
    for (auto &slot : diag_slots_) {
      if (!slot.tile) continue;
      if (slot.defer_common_after_creatures) {
        for (size_t i = 0; i < slot.common_count; ++i) {
          emitPreviewItem(common_items_[slot.common_begin + i], slot.tx, slot.ty, fc.z,
                          slot.px, slot.py, slot.tile_alpha, slot.hook_south, slot.hook_east,
                          anim_ticks, fc.collect_lighting, &slot.elevation);
        }
      }
      slot.elevation = 0.0f;
      for (size_t i = 0; i < slot.on_top_count; ++i) {
        emitPreviewItem(on_top_items_[slot.on_top_begin + i], slot.tx, slot.ty, fc.z,
                        slot.px, slot.py, slot.tile_alpha, slot.hook_south, slot.hook_east,
                        anim_ticks, fc.collect_lighting, nullptr);
      }
    }
  }

  if (fc.show_player && fc.z == state.player.pos.z && !player_drawn) {
    emitPlayerAt(fc.draw_alpha);
  }
}

void IngamePreviewRenderer::drawTileGround(
    const Domain::Tile &tile, int tx, int ty, int z, float px, float py,
    float tile_alpha, bool tile_opened, const AnimationTicks &anim_ticks,
    bool collect_lighting) {
  const Domain::Item *ground = tile.getGround();
  const Domain::ItemType *gtype = resolvePreviewItemType(ground, tile_opened, client_data_);
  const bool tile_ground_is_flat =
      (ground == nullptr) || (gtype != nullptr && isSingleTileSurface(gtype, sprite_manager_));
  if (!tile_ground_is_flat) return;

  float elev = 0.0f;
  bool hook_south = false, hook_east = false;
  if (ground) {
    hook_south |= gtype->hookSouth();
    hook_east |= gtype->hookEast();
    if (collect_lighting) recordItemLight(gtype, px, py, elev);
    preview_item_renderer_.queueWithColor(
        gtype, px, py, kTileSizeF, tx, ty, z, anim_ticks, missing_sprites_,
        1.0f, 1.0f, 1.0f, tile_alpha, &elev, ground, 0, hook_south, hook_east);
  }

  for (const auto &item_ptr : tile.getItems()) {
    const Domain::Item *item = item_ptr.get();
    if (!item) continue;
    const Domain::ItemType *type = resolvePreviewItemType(item, tile_opened, client_data_);
    if (!type || !type->isValidForRendering()) continue;
    if (type->isOnBottom() && type->isBorder() && isSingleTileSurface(type, sprite_manager_)) {
      hook_south |= type->hookSouth();
      hook_east |= type->hookEast();
      if (collect_lighting) recordItemLight(type, px, py, elev);
      preview_item_renderer_.queueWithColor(
          type, px, py, kTileSizeF, tx, ty, z, anim_ticks, missing_sprites_,
          1.0f, 1.0f, 1.0f, tile_alpha, &elev, item, 0, hook_south, hook_east);
    }
  }
}

void IngamePreviewRenderer::drawPlayer(
    const Domain::PreviewPlayerState &player, float px, float py, float alpha,
    const AnimationTicks &anim_ticks, bool collect_lighting,
    const Domain::WorldLight &server_light) {
  const IO::ClientItem *outfit_data =
      (client_data_ && player.outfit.lookType > 0)
          ? client_data_->getOutfitData(player.outfit.lookType) : nullptr;
  const bool is_walking = player.walking || player.idle_grace_ms > 0;
  const bool is_diagonal_pause =
      player.diagonal_step &&
      player.walk_elapsed_ms >= player.cardinal_duration_ms && player.walking;
  const int client_version = client_data_ ? client_data_->getClientVersionNumber() : 0;
  const int64_t effective_cardinal_ms =
      player.walking ? player.cardinal_duration_ms : player.last_cardinal_duration_ms;

  ResolvedCreatureFrame frame{false, 0, 1};
  if (outfit_data) {
    frame = CreatureAnimation::resolveWalkingFrame(
        *outfit_data, is_walking, is_diagonal_pause, client_version,
        effective_cardinal_ms, player.walk_anim_ms, anim_ticks.creature_ms);
  }

  const bool actively_walking = is_walking && !is_diagonal_pause;
  const float player_px = px + player.walk_offset_x;
  const float player_py = py + player.walk_offset_y;
  preview_creature_renderer_.queueOutfit(
      player.outfit, player.direction, frame, player_px, player_py, kTileSizeF,
      TileColor(1.0f, 1.0f, 1.0f), alpha, player.current_elevation, anim_ticks,
      actively_walking, client_version, effective_cardinal_ms, player.walk_anim_ms,
      missing_sprites_, /*snap_coords=*/false);

  if (collect_lighting) {
    const Domain::WorldLight pl = Services::computeEffectivePlayerLight(
        player.pos.z, server_light, player.light);
    if (pl.intensity > 0) {
      const float elev = std::clamp(player.current_elevation, 0.0f, kMaxElevation);
      floor_lights_.push_back({player_px + 16.0f, player_py + 16.0f - elev, pl.intensity, pl.color});
    }
  }
}

void IngamePreviewRenderer::recordItemLight(const Domain::ItemType *type,
                                            float px, float py, float elevation) {
  if (!type || type->light_level == 0) return;
  const float elev = std::clamp(elevation, 0.0f, kMaxElevation);
  floor_lights_.push_back({px + 16.0f, py + 16.0f - elev, type->light_level, type->light_color});
}

} // namespace MapEditor::Rendering
