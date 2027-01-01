#include "Rendering/Tile/ItemRenderer.h"
#include "Core/Config.h"
#include "Domain/PatternCalculator.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/ColorFilter.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/PodiumRenderer.h"
#include "Services/ClientDataService.h"
#include "Services/SecondaryClientConstants.h"
#include "Services/SecondaryClientData.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Rendering {

namespace {

bool hasAnyNonZeroSpriteAcrossFrames(const Domain::ItemType *t,
                                     uint16_t pattern_layer_base,
                                     uint16_t cell_index) {
  const int frames = std::max<int>(1, t->frames);
  if (frames <= 1 || t->sprite_ids.empty()) {
    return false;
  }
  const size_t pat_x = std::max<size_t>(1, t->pattern_x);
  const size_t pat_y = std::max<size_t>(1, t->pattern_y);
  const size_t pat_z = std::max<size_t>(1, t->pattern_z);
  const size_t layers = std::max<size_t>(1, t->layers);
  const size_t cells = static_cast<size_t>(std::max<int>(1, t->width)) *
                       static_cast<size_t>(std::max<int>(1, t->height));
  const size_t frame_stride = pat_z * pat_y * pat_x * layers;
  const size_t n = t->sprite_ids.size();
  for (int f = 0; f < frames; ++f) {
    size_t idx =
        (static_cast<size_t>(f) * frame_stride + pattern_layer_base) * cells +
        cell_index;
    if (idx >= n) {
      idx %= n;
    }
    if (t->sprite_ids[idx] != 0) {
      return true;
    }
  }
  return false;
}

} // namespace

ItemRenderer::ItemRenderer(SpriteEmitter &emitter,
                           Services::SpriteManager &sprites,
                           const Services::ClientDataService *client_data)
    : emitter_(emitter), sprite_manager_(sprites), client_data_(client_data) {}

const AtlasRegion *ItemRenderer::lookupRegion(uint32_t sprite_id) const {
  return readonly_lookup_ ? sprite_manager_.getLoadedRegion(sprite_id)
                          : sprite_manager_.getSpriteRegion(sprite_id);
}

void ItemRenderer::emitSingleQuad(float draw_x, float draw_y, float quad_w,
                                  float quad_h, uint32_t sprite_id,
                                  const AtlasRegion &region, float r, float g,
                                  float b, float alpha, uint32_t render_flags,
                                  uint32_t house_id) const {
  if (emitter_.hasTileCache()) {
    emitter_.emitById(draw_x, draw_y, quad_w, quad_h, sprite_id, r, g, b, alpha,
                      render_flags, house_id);
  } else {
    emitter_.emit(draw_x, draw_y, quad_w, quad_h, region, r, g, b, alpha,
                  render_flags, house_id);
  }
}

void ItemRenderer::queueWithColor(
    const Domain::ItemType *item_type, float screen_x, float screen_y,
    float size, int tile_x, int tile_y, int tile_z,
    const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
    float r, float g, float b, float alpha, float *accumulated_elevation,
    const Domain::Item *item_inst, const ItemDrawOptions &options) {
  if (!item_type || item_type->sprite_ids.empty())
    return;

  const uint32_t sprite_id_offset = options.sprite_id_offset;
  const bool tile_has_hook_south = options.tile_has_hook_south;
  const bool tile_has_hook_east = options.tile_has_hook_east;
  const uint32_t render_flags = options.render_flags;
  const uint32_t house_id = options.house_id;

  const float scale = size / TILE_SIZE;
  float adjusted_x = screen_x;
  float adjusted_y = screen_y;
  const float max_elev = Config::Rendering::MAX_TILE_ELEVATION * scale;
  const float prior_elevation =
      accumulated_elevation ? *accumulated_elevation : 0.0f;
  const Domain::PodiumData *podium =
      item_inst ? item_inst->getPodiumData() : nullptr;

  if (accumulated_elevation) {
    const float clamped = std::min(*accumulated_elevation, max_elev);
    adjusted_x -= clamped;
    adjusted_y -= clamped;
  }
  const float elev_origin_x = adjusted_x;
  const float elev_origin_y = adjusted_y;

  if (item_type->draw_offset_x != 0 || item_type->draw_offset_y != 0) {
    adjusted_x -= item_type->draw_offset_x * scale;
    adjusted_y -= item_type->draw_offset_y * scale;
  }

  if (accumulated_elevation && item_type->elevationPixels() > 0u) {
    *accumulated_elevation = std::min(
        max_elev,
        *accumulated_elevation +
            static_cast<float>(item_type->elevationPixels()) * scale);
  }

  const bool draw_base_sprite = (!podium || podium->show_platform);
  if (draw_base_sprite) {
    const int pat_x_count = std::max<int>(1, item_type->pattern_x);
    const int pat_y_count = std::max<int>(1, item_type->pattern_y);
    const int pat_z_count = std::max<int>(1, item_type->pattern_z);
    const bool has_patterns =
        (pat_x_count > 1 || pat_y_count > 1 || pat_z_count > 1);

    Domain::MapPatternContext pctx;
    pctx.tile_x = tile_x;
    pctx.tile_y = tile_y;
    pctx.tile_z = tile_z;
    pctx.has_subtype = (item_inst != nullptr);
    pctx.subtype =
        item_inst ? static_cast<uint16_t>(item_inst->getSubtype()) : 0u;
    const bool clamp_empty_splash =
        options.clamp_empty_splash_to_water ||
        Domain::hasFlag(parity_flags_.stack_quirks,
                        Domain::StackOrderQuirks::ClampEmptySplashToWater);
    if (clamp_empty_splash && item_type->isSplash() &&
        (!pctx.has_subtype || pctx.subtype == Domain::LIQUID_NONE)) {
      pctx.has_subtype = true;
      pctx.subtype = Domain::SequentialFluids::kWater;
    }
    pctx.hook_south = tile_has_hook_south;
    pctx.hook_east = tile_has_hook_east;
    pctx.fluid_mapping = parity_flags_.fluid_mapping;

    // Fast path: any 1x1x1 item (covers ~95% of all ground tiles & items,
    // including patterned grounds, animated 1x1 items, hangables, fluids, and
    // stackables) without allocating/zeroing multi-sprite grid buffers.
    if (item_type->width <= 1 && item_type->height <= 1 &&
        item_type->layers <= 1) {
      uint32_t sprite_id = 0;
      uint16_t base_pattern_slot = 0;
      const size_t num_sprites = item_type->sprite_ids.size();

      if (item_inst && item_type->isStackable() && pat_x_count == 1 &&
          pat_y_count == 1 && pat_z_count == 1 && item_type->frames <= 1 &&
          num_sprites > 1) {
        const size_t idx =
            Domain::stackableCountToIndex(item_inst->getSubtype());
        sprite_id = item_type->sprite_ids[std::min(idx, num_sprites - 1)];
      } else if (!has_patterns && item_type->frames <= 1) {
        sprite_id = item_type->sprite_ids[0];
      } else {
        const Domain::PatternCoord pat =
            Domain::calculateMapPattern(*item_type, pctx);
        const int frames = std::max<int>(1, item_type->frames);
        const int frame =
            (frames > 1)
                ? ItemAnimation::getPhase(*item_type, anim_ticks.global_ms,
                                          tile_x, tile_y, tile_z)
                : 0;
        base_pattern_slot = static_cast<uint16_t>(
            (pat.z * pat_y_count + pat.y) * pat_x_count + pat.x);
        size_t sprite_index = static_cast<size_t>(
            (((frame % frames) * pat_z_count + pat.z) * pat_y_count + pat.y) *
                pat_x_count +
            pat.x);
        if (sprite_index >= num_sprites) {
          sprite_index %= num_sprites;
        }
        sprite_id = item_type->sprite_ids[sprite_index];
      }

      if (sprite_id > 0 && sprite_id_offset > 0) {
        sprite_id += sprite_id_offset;
      }

      if (sprite_id > 0) {
        const AtlasRegion *region = lookupRegion(sprite_id);
        if (region) {
          const float quad_w = static_cast<float>(region->pixel_width) * scale;
          const float quad_h = static_cast<float>(region->pixel_height) * scale;
          const float draw_x = std::round(
              adjusted_x -
              static_cast<float>(std::max(0, region->pixel_width - 32)) *
                  scale);
          const float draw_y = std::round(
              adjusted_y -
              static_cast<float>(std::max(0, region->pixel_height - 32)) *
                  scale);
          emitSingleQuad(draw_x, draw_y, quad_w, quad_h, sprite_id, *region, r,
                         g, b, alpha, render_flags, house_id);
          if (item_type->frames > 1 && emitter_.hasTileCache()) {
            if (auto *patches = emitter_.getAnimatedPatches()) {
              AnimatedPatch patch;
              patch.local_instance_index = emitter_.getTileCacheCount() - 1u;
              patch.item_type = item_type;
              patch.tile_x = tile_x;
              patch.tile_y = tile_y;
              patch.tile_z = static_cast<int16_t>(tile_z);
              patch.pattern_layer_base = base_pattern_slot;
              patch.cell_index = 0;
              patch.sprite_id_offset = sprite_id_offset;
              patch.current_sprite_id = sprite_id;
              patch.last_pixel_w = static_cast<uint16_t>(region->pixel_width);
              patch.last_pixel_h = static_cast<uint16_t>(region->pixel_height);
              patch.anchor_x = adjusted_x;
              patch.anchor_y = adjusted_y;
              patch.single_cell_1x1 = true;
              patches->push_back(patch);
            }
          }
        } else if (!sprite_manager_.isFailed(sprite_id)) {
          missing_sprites.push_back(sprite_id);
        }
      } else if (item_type->frames > 1 && emitter_.hasTileCache() &&
                 hasAnyNonZeroSpriteAcrossFrames(item_type, base_pattern_slot,
                                                 0)) {
        const float quad_w = 32.0f * scale;
        const float quad_h = 32.0f * scale;
        emitter_.emitById(std::round(adjusted_x), std::round(adjusted_y),
                          quad_w, quad_h, SpriteAtlasLUT::TRANSPARENT_LUT_ID, r,
                          g, b, alpha, render_flags, house_id);
        if (auto *patches = emitter_.getAnimatedPatches()) {
          AnimatedPatch patch;
          patch.local_instance_index = emitter_.getTileCacheCount() - 1u;
          patch.item_type = item_type;
          patch.tile_x = tile_x;
          patch.tile_y = tile_y;
          patch.tile_z = static_cast<int16_t>(tile_z);
          patch.pattern_layer_base = base_pattern_slot;
          patch.cell_index = 0;
          patch.sprite_id_offset = sprite_id_offset;
          patch.current_sprite_id = 0;
          patch.last_pixel_w = 32;
          patch.last_pixel_h = 32;
          patch.anchor_x = adjusted_x;
          patch.anchor_y = adjusted_y;
          patch.single_cell_1x1 = true;
          patches->push_back(patch);
        }
      }
    } else {
      uint16_t base_pattern_slot = 0;
      if (item_type->frames > 1 && emitter_.hasTileCache()) {
        const int layers = std::max<int>(1, item_type->layers);
        const Domain::PatternCoord pat =
            Domain::calculateMapPattern(*item_type, pctx);
        base_pattern_slot = static_cast<uint16_t>(
            ((pat.z * pat_y_count + pat.y) * pat_x_count + pat.x) * layers);
      }

      const ItemPartGeometryParams geom_params{
          .tile_x = tile_x,
          .tile_y = tile_y,
          .tile_z = tile_z,
          .elevation = 0.0f,
          .has_subtype = pctx.has_subtype,
          .subtype = pctx.subtype,
          .hook_south = tile_has_hook_south,
          .hook_east = tile_has_hook_east,
          .anim_global_ms = anim_ticks.global_ms,
          .show_animations = true,
          .zoom = 1.0f,
          .sprite_id_offset = sprite_id_offset,
          .origin_x = elev_origin_x,
          .origin_y = elev_origin_y,
          .scale = scale,
          .fluid_mapping = parity_flags_.fluid_mapping,
          .include_empty_slots =
              (item_type->frames > 1 && emitter_.hasTileCache()),
      };
      emitMultiSpriteGrid(item_type, geom_params, missing_sprites, r, g, b,
                          alpha, base_pattern_slot, render_flags, house_id);
    }
  }

  if (podium && !readonly_lookup_) {
    PodiumRenderer::queue(*podium, item_type, creature_renderer_, client_data_,
                          screen_x, screen_y, size, TileColor(r, g, b), alpha,
                          prior_elevation, anim_ticks,
                          options.animate_podium_outfits, parity_flags_,
                          missing_sprites);
  }
}

void ItemRenderer::emitMultiSpriteGrid(
    const Domain::ItemType *item_type,
    const ItemPartGeometryParams &geom_params,
    std::vector<uint32_t> &missing_sprites, float r, float g, float b,
    float alpha, uint16_t base_pattern_slot, uint32_t render_flags,
    uint32_t house_id) {
  if (item_type->sprite_ids.empty()) {
    return;
  }

  struct LookupContext {
    const ItemRenderer *self;
    std::vector<uint32_t> *missing;
  } lookup_ctx{this, &missing_sprites};

  const SpriteDimensionsResolver dims{
      [](uint32_t sprite_id,
         const void *user_data) -> std::pair<uint16_t, uint16_t> {
        const auto *ctx = static_cast<const LookupContext *>(user_data);
        if (const AtlasRegion *reg = ctx->self->lookupRegion(sprite_id)) {
          return {static_cast<uint16_t>(reg->pixel_width),
                  static_cast<uint16_t>(reg->pixel_height)};
        }
        if (!ctx->self->sprite_manager_.isFailed(sprite_id)) {
          ctx->missing->push_back(sprite_id);
        }
        return {32u, 32u};
      },
      &lookup_ctx};

  computeItemPartRects(*item_type, geom_params, dims,
                       multi_sprite_parts_scratch_);

  const bool record_anim_patches =
      item_type->frames > 1 && emitter_.hasTileCache();
  const int single_sprite_layer_repeats =
      (item_type->sprite_ids.size() == 1u)
          ? std::max<int>(1, item_type->layers)
          : 1;

  for (const SpritePartRect &part : multi_sprite_parts_scratch_) {
    if (part.spriteId > 0) {
      const AtlasRegion *region =
          sprite_manager_.getLoadedRegion(part.spriteId);
      if (!region) {
        continue;
      }
      const float draw_x = std::round(part.left);
      const float draw_y = std::round(part.top);
      for (int rep = 0; rep < single_sprite_layer_repeats; ++rep) {
        emitSingleQuad(draw_x, draw_y, part.width, part.height, part.spriteId,
                       *region, r, g, b, alpha, render_flags, house_id);
      }
      if (record_anim_patches) {
        if (auto *patches = emitter_.getAnimatedPatches()) {
          AnimatedPatch patch;
          patch.local_instance_index = emitter_.getTileCacheCount() - 1u;
          patch.item_type = item_type;
          patch.tile_x = geom_params.tile_x;
          patch.tile_y = geom_params.tile_y;
          patch.tile_z = static_cast<int16_t>(geom_params.tile_z);
          patch.pattern_layer_base =
              static_cast<uint16_t>(base_pattern_slot + part.layerIndex);
          patch.cell_index = part.cellIndex;
          patch.sprite_id_offset = geom_params.sprite_id_offset;
          patch.current_sprite_id = part.spriteId;
          patch.last_pixel_w = static_cast<uint16_t>(region->pixel_width);
          patch.last_pixel_h = static_cast<uint16_t>(region->pixel_height);
          patches->push_back(patch);
        }
      }
    } else if (record_anim_patches &&
               hasAnyNonZeroSpriteAcrossFrames(
                   item_type,
                   static_cast<uint16_t>(base_pattern_slot + part.layerIndex),
                   part.cellIndex)) {
      emitter_.emitById(std::round(part.left), std::round(part.top), part.width,
                        part.height, SpriteAtlasLUT::TRANSPARENT_LUT_ID, r, g,
                        b, alpha, render_flags, house_id);
      if (auto *patches = emitter_.getAnimatedPatches()) {
        AnimatedPatch patch;
        patch.local_instance_index = emitter_.getTileCacheCount() - 1u;
        patch.item_type = item_type;
        patch.tile_x = geom_params.tile_x;
        patch.tile_y = geom_params.tile_y;
        patch.tile_z = static_cast<int16_t>(geom_params.tile_z);
        patch.pattern_layer_base =
            static_cast<uint16_t>(base_pattern_slot + part.layerIndex);
        patch.cell_index = part.cellIndex;
        patch.sprite_id_offset = geom_params.sprite_id_offset;
        patch.current_sprite_id = 0;
        patch.last_pixel_w = 32;
        patch.last_pixel_h = 32;
        patches->push_back(patch);
      }
    }
  }
}

} // namespace Rendering
} // namespace MapEditor
