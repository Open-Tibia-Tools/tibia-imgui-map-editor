#include "Rendering/Passes/IngamePreviewTilePass.h"
#include "Rendering/Passes/IngamePreviewTileStack.h"

#include "Core/Config.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Tile/TileHookUtils.h"
#include "Rendering/Tile/TileOcclusionRules.h"
#include "Services/ClientDataService.h"
#include "Services/GamePreview/PreviewItemResolver.h"
#include "Services/GamePreview/PreviewPathfinder.h"
#include "Services/LightingPolicy.h"
#include <algorithm>
#include <cmath>

namespace MapEditor::Rendering {
namespace {

constexpr float kTileSizeF = Config::Rendering::TILE_SIZE;
constexpr float kMaxElevation = Config::Rendering::MAX_TILE_ELEVATION;

bool tileAboveHasTranslucentLight(
    const Domain::ChunkedMap &map, int tx, int ty,
    const Services::ClientDataService *client_data,
    const Domain::PreviewTileOverrides *preview_overrides) {
  const Domain::Tile *above =
      map.getTile(tx, ty, static_cast<int16_t>(FloorConstants::SEA_FLOOR));
  if (!above) return false;
  const Domain::TileOverrideList *above_overrides =
      (preview_overrides && !preview_overrides->empty())
          ? preview_overrides->findTile(
                Domain::Position{tx, ty, static_cast<int16_t>(FloorConstants::SEA_FLOOR)}.pack())
          : nullptr;
  auto isTrans = [&](const Domain::Item *item) -> bool {
    const Domain::ItemType *t = Services::GamePreview::resolvePreviewItemType(
        item, above_overrides, client_data);
    return t && t->hasFlag(Domain::ItemFlag::Translucent);
  };
  if (isTrans(above->getGround())) return true;
  for (const auto &item : above->getItems()) {
    if (isTrans(item.get())) return true;
  }
  return false;
}

} // namespace

IngamePreviewTilePass::IngamePreviewTilePass(
    SpriteBatch &sprite_batch, Services::SpriteManager &sprite_manager,
    Services::ClientDataService *client_data,
    const FloorVisibilityCalculator &floor_calculator,
    Services::ViewSettings clean_settings)
    : sprite_manager_(sprite_manager), client_data_(client_data),
      floor_calculator_(floor_calculator),
      preview_clean_settings_(std::move(clean_settings)),
      preview_emitter_(sprite_batch),
      preview_item_renderer_(preview_emitter_, sprite_manager, client_data),
      preview_ground_renderer_(preview_item_renderer_, client_data),
      preview_creature_renderer_(preview_emitter_, sprite_manager, client_data,
                                 &preview_item_renderer_) {
  preview_item_renderer_.setCreatureRenderer(&preview_creature_renderer_);
  missing_sprites_.reserve(Config::Performance::MISSING_SPRITES_RESERVE);
  bottom_items_.reserve(16);
  common_items_.reserve(32);
  on_top_items_.reserve(16);
  diag_slots_.reserve(32);
  floor_lights_.reserve(64);
  floor_shade_resets_.reserve(256);
}

Domain::Position IngamePreviewTilePass::computeWalkingTile(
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
  const Domain::Outfit eff_outfit =
      Services::GamePreview::resolveEffectivePlayerOutfit(player, client_data_);
  float disp_x = 0.0f, disp_y = 0.0f;
  if (client_data_) {
    if (eff_outfit.lookType > 0) {
      if (const IO::ClientItem *od = client_data_->getOutfitData(eff_outfit.lookType);
          od && od->has_offset) {
        disp_x = static_cast<float>(od->offset_x);
        disp_y = static_cast<float>(od->offset_y);
      }
    } else if (eff_outfit.lookItem > 0) {
      const Domain::ItemType *it = client_data_->getItemTypeByServerId(eff_outfit.lookItem);
      if (!it) it = client_data_->getItemTypeByClientId(eff_outfit.lookItem);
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

void IngamePreviewTilePass::emitPreviewItem(
    const ItemRenderer::RenderItem &entry, int tx, int ty, int z, float px,
    float py, float tile_alpha, bool hook_south, bool hook_east,
    const AnimationTicks &anim_ticks, bool collect_lighting,
    bool animate_podium_outfits, float *elev_out) {
  if (collect_lighting) recordItemLight(entry.type, px, py, elev_out ? *elev_out : 0.0f);
  preview_item_renderer_.queueWithColor(
      entry.type, px, py, kTileSizeF, tx, ty, z, anim_ticks, missing_sprites_,
      1.0f, 1.0f, 1.0f, tile_alpha, elev_out, entry.item,
      ItemRenderer::ItemDrawOptions{
          .tile_has_hook_south = hook_south,
          .tile_has_hook_east = hook_east,
          .animate_podium_outfits = animate_podium_outfits,
          .clamp_empty_splash_to_water =
              shouldClampEmptySplash(active_parity_flags_),
      });
}

void IngamePreviewTilePass::emitPlayerAtFloor(
    const Domain::GamePreviewState &state, const FloorPassParams &params,
    float alpha, const AnimationTicks &anim_ticks) {
  const int z_shift = params.cam_z - params.z;
  const float p_px =
      static_cast<float>(params.virtual_center_x + (state.player.pos.x - params.cam_x) -
                         z_shift) *
      kTileSizeF;
  const float p_py =
      static_cast<float>(params.virtual_center_y + (state.player.pos.y - params.cam_y) -
                         z_shift) *
      kTileSizeF;
  drawPlayer(state.player, p_px, p_py, alpha, anim_ticks,
             params.collect_lighting, state.server_light);
}

void IngamePreviewTilePass::renderGroundPass(
    const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const FloorPassParams &params, const AnimationTicks &anim_ticks) {
  const int z_shift = params.cam_z - params.z;
  const bool check_overrides = !state.player.preview_overrides.empty();
  const int min_diag = params.min_gx + params.min_gy;
  const int max_diag = params.max_gx + params.max_gy;

  // Pass 1 (OTClient v8 GameMapDrawGroundFirst): flat 1x1 grounds & borders.
  for (int diag = min_diag; diag <= max_diag; ++diag) {
    const int gx_start = std::max(params.min_gx, diag - params.max_gy);
    const int gx_end = std::min(params.max_gx, diag - params.min_gy);
    for (int gx = gx_start; gx <= gx_end; ++gx) {
      const int gy = diag - gx;
      const int tx = params.cam_x + z_shift + (gx - params.virtual_center_x);
      const int ty = params.cam_y + z_shift + (gy - params.virtual_center_y);
      const float px = static_cast<float>(gx) * kTileSizeF;
      const float py = static_cast<float>(gy) * kTileSizeF;

      if (params.collect_lighting && params.z == FloorConstants::UNDERGROUND_FLOOR &&
          tileAboveHasTranslucentLight(map, tx, ty, client_data_,
                                       &state.player.preview_overrides)) {
        floor_lights_.push_back({px + 16.0f, py + 16.0f, 1u, 215u});
      }

      const Domain::Tile *tile = map.getTile(tx, ty, static_cast<int16_t>(params.z));
      if (!tile) continue;

      const Domain::TileOverrideList *tile_overrides = check_overrides
          ? state.player.preview_overrides.findTile(
                Domain::Position{tx, ty, static_cast<int16_t>(params.z)}.pack())
          : nullptr;

      if (params.collect_lighting &&
          floor_calculator_.tileCanShade(tile, client_data_, tile_overrides)) {
        floor_shade_resets_.push_back({gx, gy});
      }

      const bool is_player_tile =
          params.show_player && params.z == state.player.pos.z &&
          tx == state.player.pos.x && ty == state.player.pos.y;
      drawTileGround(*tile, tx, ty, params.z, px, py, params.draw_alpha,
                     is_player_tile, tile_overrides, anim_ticks,
                     params.collect_lighting, params.animate_creatures);
    }
  }
}

void IngamePreviewTilePass::collectDiagonalSlots(
    int diag, const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const FloorPassParams &params) {
  const int z_shift = params.cam_z - params.z;
  const bool check_overrides = !state.player.preview_overrides.empty();

  diag_slots_.clear();
  bottom_items_.clear();
  common_items_.clear();
  on_top_items_.clear();

  const int gx_start = std::max(params.min_gx, diag - params.max_gy);
  const int gx_end = std::min(params.max_gx, diag - params.min_gy);
  for (int gx = gx_start; gx <= gx_end; ++gx) {
    const int gy = diag - gx;
    const int tx = params.cam_x + z_shift + (gx - params.virtual_center_x);
    const int ty = params.cam_y + z_shift + (gy - params.virtual_center_y);
    const bool draw_player_here = params.show_player && params.z == state.player.pos.z &&
                                  tx == params.walking_tile.x && ty == params.walking_tile.y;
    const Domain::Tile *tile = map.getTile(tx, ty, static_cast<int16_t>(params.z));
    if (!tile && !draw_player_here) continue;

    DiagTileSlot slot;
    slot.tile = tile;
    slot.tx = tx;
    slot.ty = ty;
    slot.px = static_cast<float>(gx) * kTileSizeF;
    slot.py = static_cast<float>(gy) * kTileSizeF;
    slot.tile_alpha = params.draw_alpha;
    slot.draw_player_here = draw_player_here;
    slot.tile_overrides = (tile && check_overrides)
        ? state.player.preview_overrides.findTile(
              Domain::Position{tx, ty, static_cast<int16_t>(params.z)}.pack())
        : nullptr;
    slot.bottom_begin = bottom_items_.size();
    slot.common_begin = common_items_.size();
    slot.on_top_begin = on_top_items_.size();

    if (tile) {
      const bool is_player_tile =
          params.show_player && params.z == state.player.pos.z &&
          tx == state.player.pos.x && ty == state.player.pos.y;
      const PreviewTileStackOutput stack = collectPreviewTileStack(
          *tile, slot.tile_overrides, client_data_, active_parity_flags_,
          params.show_creatures, is_player_tile,
          [this](const Domain::ItemType *t) {
            return isSingleTileSurface(t, sprite_manager_);
          },
          [this](const Domain::ItemType *t) {
            return isBlockingMultiTileCommon(t, sprite_manager_);
          },
          bottom_items_, common_items_, on_top_items_);
      slot.ground = stack.ground;
      slot.gtype = stack.gtype;
      slot.tile_ground_is_flat = stack.tile_ground_is_flat;
      slot.draw_map_creature = stack.draw_map_creature;
      slot.hook_south = stack.hook_south;
      slot.hook_east = stack.hook_east;
      slot.elevation = stack.elevation;
      slot.defer_common_after_creatures =
          stack.has_blocking_multi && !draw_player_here &&
          !slot.draw_map_creature;
    }
    slot.bottom_count = bottom_items_.size() - slot.bottom_begin;
    slot.common_count = common_items_.size() - slot.common_begin;
    slot.on_top_count = on_top_items_.size() - slot.on_top_begin;
    diag_slots_.push_back(slot);
  }
}

void IngamePreviewTilePass::emitDiagonalSlots(
    const Domain::GamePreviewState &state, const FloorPassParams &params,
    const AnimationTicks &anim_ticks, bool player_ne_sw_before_tile,
    bool &player_drawn) {
  const TileColor white(1.0f, 1.0f, 1.0f);

  // Stage 2a: NE/SW walking corner player, non-flat grounds, and bottom walls.
  for (auto &slot : diag_slots_) {
    if (slot.draw_player_here && player_ne_sw_before_tile && !player_drawn) {
      emitPlayerAtFloor(state, params, slot.tile_alpha, anim_ticks);
      player_drawn = true;
    }
    if (!slot.tile) continue;
    if (slot.ground) {
      if (!slot.tile_ground_is_flat) {
        if (slot.gtype) {
          if (params.collect_lighting) {
            recordItemLight(slot.gtype, slot.px, slot.py, slot.elevation);
          }
          preview_item_renderer_.queueWithColor(
              slot.gtype, slot.px, slot.py, kTileSizeF, slot.tx, slot.ty, params.z,
              anim_ticks, missing_sprites_, 1.0f, 1.0f, 1.0f, slot.tile_alpha,
              &slot.elevation, slot.ground,
              ItemRenderer::ItemDrawOptions{
                  .tile_has_hook_south = slot.hook_south,
                  .tile_has_hook_east = slot.hook_east,
                  .animate_podium_outfits = params.animate_creatures,
                  .clamp_empty_splash_to_water =
                      shouldClampEmptySplash(active_parity_flags_),
              });
        } else {
          preview_ground_renderer_.queue(
              slot.ground, slot.px, slot.py, kTileSizeF, slot.tx, slot.ty, params.z,
              anim_ticks, white, slot.tile_alpha, false, &preview_clean_settings_,
              missing_sprites_, &slot.elevation, nullptr, params.animate_creatures);
        }
      } else if (slot.gtype && slot.gtype->hasElevation()) {
        slot.elevation = std::min(
            kMaxElevation, slot.elevation + static_cast<float>(slot.gtype->elevation));
      }
    }
    for (size_t i = 0; i < slot.bottom_count; ++i) {
      emitPreviewItem(bottom_items_[slot.bottom_begin + i], slot.tx, slot.ty, params.z,
                      slot.px, slot.py, slot.tile_alpha, slot.hook_south, slot.hook_east,
                      anim_ticks, params.collect_lighting, params.animate_creatures,
                      &slot.elevation);
    }
  }

  // Stage 2b: non-deferred common items.
  for (auto &slot : diag_slots_) {
    if (!slot.tile || slot.defer_common_after_creatures) continue;
    for (size_t i = 0; i < slot.common_count; ++i) {
      emitPreviewItem(common_items_[slot.common_begin + i], slot.tx, slot.ty, params.z,
                      slot.px, slot.py, slot.tile_alpha, slot.hook_south, slot.hook_east,
                      anim_ticks, params.collect_lighting, params.animate_creatures,
                      &slot.elevation);
    }
  }

  // Stage 2c: map creatures and local player.
  for (auto &slot : diag_slots_) {
    if (slot.draw_map_creature && slot.tile && slot.tile->hasCreature()) {
      if (const Domain::Creature *creature = slot.tile->getCreature()) {
        preview_creature_renderer_.queue(
            creature, slot.px, slot.py, kTileSizeF, slot.tx, slot.ty, params.z,
            anim_ticks, white, slot.tile_alpha, static_cast<uint8_t>(creature->direction),
            params.animate_creatures, slot.elevation, missing_sprites_);
      }
    }
    if (slot.draw_player_here && !player_drawn) {
      emitPlayerAtFloor(state, params, slot.tile_alpha, anim_ticks);
      player_drawn = true;
    }
  }

  // Stage 2d: deferred blocking multi-tile common stacks + OnTop items.
  for (auto &slot : diag_slots_) {
    if (!slot.tile) continue;
    if (slot.defer_common_after_creatures) {
      for (size_t i = 0; i < slot.common_count; ++i) {
        emitPreviewItem(common_items_[slot.common_begin + i], slot.tx, slot.ty, params.z,
                        slot.px, slot.py, slot.tile_alpha, slot.hook_south, slot.hook_east,
                        anim_ticks, params.collect_lighting, params.animate_creatures,
                        &slot.elevation);
      }
    }
    slot.elevation = 0.0f;
    for (size_t i = 0; i < slot.on_top_count; ++i) {
      emitPreviewItem(on_top_items_[slot.on_top_begin + i], slot.tx, slot.ty, params.z,
                      slot.px, slot.py, slot.tile_alpha, slot.hook_south, slot.hook_east,
                      anim_ticks, params.collect_lighting, params.animate_creatures,
                      nullptr);
    }
  }
}

void IngamePreviewTilePass::renderFloor(
    const Domain::ChunkedMap &map, const Domain::GamePreviewState &state,
    const FloorPassParams &params, const AnimationTicks &anim_ticks) {
  floor_lights_.clear();
  floor_shade_resets_.clear();

  if (params.parity_flags_override.has_value()) {
    active_parity_flags_ = *params.parity_flags_override;
  } else if (parity_flags_override_.has_value()) {
    active_parity_flags_ = *parity_flags_override_;
  } else {
    active_parity_flags_ =
        Domain::resolveFormatRules(map.getFormatProfile(), client_version_,
                                   map.getVersion().items_major_version,
                                   map.getVersion().items_minor_version)
            .toRenderParityFlags();
    const bool lifo_hint =
        params.lifo_equal_top_order_hint ||
        (view_settings_ ? view_settings_->lifo_equal_top_order_hint
                        : preview_clean_settings_.lifo_equal_top_order_hint);
    if (lifo_hint &&
        map.getFormatProfile().server_family == Domain::ServerFamily::Tfs) {
      active_parity_flags_.stack_quirks |=
          Domain::StackOrderQuirks::LifoEqualTopOrderHint;
    }
  }
  preview_item_renderer_.setRenderParityFlags(active_parity_flags_);

  renderGroundPass(map, state, params, anim_ticks);

  // Pass 2: 4-stage per-diagonal ordering so blocking multi-tile common items
  // (e.g. railings 1571/1573) occlude creatures on the same diagonal while
  // AlwaysOnBottom walls (1060/1061) stay behind them.
  bool player_drawn = false;
  const bool player_ne_sw_before_tile =
      state.player.walking &&
      (state.player.last_step_dir == Services::GamePreview::DIR_NORTHEAST ||
       state.player.last_step_dir == Services::GamePreview::DIR_SOUTHWEST) &&
      params.walking_tile != state.player.pos;

  const int min_diag = params.min_gx + params.min_gy;
  const int max_diag = params.max_gx + params.max_gy;
  for (int diag = min_diag; diag <= max_diag; ++diag) {
    collectDiagonalSlots(diag, map, state, params);
    if (diag_slots_.empty()) continue;
    emitDiagonalSlots(state, params, anim_ticks, player_ne_sw_before_tile, player_drawn);
  }

  if (params.show_player && params.z == state.player.pos.z && !player_drawn) {
    emitPlayerAtFloor(state, params, params.draw_alpha, anim_ticks);
  }
}

void IngamePreviewTilePass::drawTileGround(
    const Domain::Tile &tile, int tx, int ty, int z, float px, float py,
    float tile_alpha, bool is_player_tile,
    const Domain::TileOverrideList *tile_overrides,
    const AnimationTicks &anim_ticks, bool collect_lighting,
    bool animate_podium_outfits) {
  const Domain::Item *raw_ground = tile.getGround();
  const Domain::ItemType *raw_gtype =
      Services::GamePreview::resolvePreviewItemType(
          raw_ground, tile_overrides, client_data_);
  const bool valid_ground =
      !shouldSkipPreviewItem(raw_ground, raw_gtype, active_parity_flags_);
  const Domain::Item *ground = valid_ground ? raw_ground : nullptr;
  const Domain::ItemType *gtype = valid_ground ? raw_gtype : nullptr;
  const bool tile_ground_is_flat =
      (ground == nullptr) ||
      (gtype != nullptr && isSingleTileSurface(gtype, sprite_manager_));
  if (!tile_ground_is_flat) return;

  const size_t top_limit =
      computeTopItemBudget(active_parity_flags_, is_player_tile);
  const bool lifo_top = Domain::hasFlag(
      active_parity_flags_.stack_quirks,
      Domain::StackOrderQuirks::LifoEqualTopOrderHint);

  float elev = 0.0f;
  ResolvedTileHooks hooks;
  if (ground) {
    hooks.accumulate(gtype, ground->getServerId(), client_data_, false);
  }
  for (const auto &item_ptr : tile.getItems()) {
    const Domain::Item *item = item_ptr.get();
    const Domain::ItemType *type =
        Services::GamePreview::resolvePreviewItemType(item, tile_overrides,
                                                      client_data_);
    if (shouldSkipPreviewItem(item, type, active_parity_flags_)) continue;
    hooks.accumulate(type, item->getServerId(), client_data_, false);
  }
  hooks.finalize(false);
  const ItemRenderer::ItemDrawOptions draw_opts{
      .tile_has_hook_south = hooks.hook_south,
      .tile_has_hook_east = hooks.hook_east,
      .animate_podium_outfits = animate_podium_outfits,
      .clamp_empty_splash_to_water =
          shouldClampEmptySplash(active_parity_flags_),
  };
  size_t thing_count = 0u;
  if (ground) {
    ++thing_count;
    if (collect_lighting) recordItemLight(gtype, px, py, elev);
    preview_item_renderer_.queueWithColor(
        gtype, px, py, kTileSizeF, tx, ty, z, anim_ticks, missing_sprites_,
        1.0f, 1.0f, 1.0f, tile_alpha, &elev, ground, draw_opts);
  }

  forEachTileItemInOrder(tile.getItems(), lifo_top, [&](const Domain::Item *item) {
    if (thing_count >= top_limit) return false;
    const Domain::ItemType *type =
        Services::GamePreview::resolvePreviewItemType(item, tile_overrides,
                                                      client_data_);
    if (shouldSkipPreviewItem(item, type, active_parity_flags_)) return true;
    if (!type->isOnTop() && type->isOnBottom() &&
        type->always_on_top_order == 1) {
      ++thing_count;
      if (isSingleTileSurface(type, sprite_manager_)) {
        if (collect_lighting) recordItemLight(type, px, py, elev);
        preview_item_renderer_.queueWithColor(
            type, px, py, kTileSizeF, tx, ty, z, anim_ticks, missing_sprites_,
            1.0f, 1.0f, 1.0f, tile_alpha, &elev, item, draw_opts);
      }
    }
    return true;
  });
}

void IngamePreviewTilePass::drawPlayer(
    const Domain::PreviewPlayerState &player, float px, float py, float alpha,
    const AnimationTicks &anim_ticks, bool collect_lighting,
    const Domain::WorldLight &server_light) {
  const Domain::Outfit eff_outfit =
      Services::GamePreview::resolveEffectivePlayerOutfit(player, client_data_);
  const IO::ClientItem *outfit_data =
      (client_data_ && eff_outfit.lookType > 0)
          ? client_data_->getOutfitData(eff_outfit.lookType) : nullptr;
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
      eff_outfit, player.direction, frame, player_px, player_py, kTileSizeF,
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

void IngamePreviewTilePass::recordItemLight(const Domain::ItemType *type,
                                            float px, float py, float elevation) {
  if (!type || type->light_level == 0) return;
  const float elev = std::clamp(elevation, 0.0f, kMaxElevation);
  floor_lights_.push_back({px + 16.0f, py + 16.0f - elev, type->light_level, type->light_color});
}

} // namespace MapEditor::Rendering
