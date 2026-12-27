#include "ItemRenderer.h"
#include "../../Core/Config.h"
#include "../ColorFilter.h"
#include "../Animation/ItemAnimation.h"
#include "Rendering/Tile/PodiumRenderer.h"
#include "Services/ClientDataService.h"
#include "Services/SecondaryClientConstants.h"
#include "Services/SecondaryClientData.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Utils/PatternCalculator.h"
#include <algorithm>
#include <array>
#include <cmath>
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

void ItemRenderer::queueInvalidPlaceholder(float screen_x, float screen_y,
                                           float size, float alpha, float r,
                                           float g, float b) {
  const auto *region = sprite_manager_.getAtlasManager().getWhitePixel();
  if (!region)
    return;

  if (emitter_.hasTileCache()) {
    emitter_.emitById(std::round(screen_x), std::round(screen_y), size, size,
                      SpriteAtlasLUT::WHITE_PIXEL_LUT_ID, r, g, b,
                      alpha * 0.7f);
  } else {
    emitter_.emit(std::round(screen_x), std::round(screen_y), size, size,
                  *region, r, g, b, alpha * 0.7f);
  }
}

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

  if (item_type->draw_offset_x != 0 || item_type->draw_offset_y != 0) {
    adjusted_x -= item_type->draw_offset_x * scale;
    adjusted_y -= item_type->draw_offset_y * scale;
  }

  if (accumulated_elevation && item_type->hasElevation()) {
    *accumulated_elevation = std::min(
        max_elev,
        *accumulated_elevation + static_cast<float>(item_type->elevation) * scale);
  }

  const bool draw_base_sprite = (!podium || podium->show_platform);
  if (draw_base_sprite) {
    const int pat_x_count = std::max<int>(1, item_type->pattern_x);
    const int pat_y_count = std::max<int>(1, item_type->pattern_y);
    const int pat_z_count = std::max<int>(1, item_type->pattern_z);
    const bool has_patterns =
        (pat_x_count > 1 || pat_y_count > 1 || pat_z_count > 1);

    Utils::MapPatternContext pctx;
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
        const Utils::PatternCoord pat =
            Utils::calculateMapPattern(*item_type, pctx);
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
          patches->push_back(patch);
        }
      }
    } else {
      const int layers = std::max<int>(1, item_type->layers);
      const int frames = std::max<int>(1, item_type->frames);
      const Utils::PatternCoord pat =
          Utils::calculateMapPattern(*item_type, pctx);
      const int frame =
          (frames > 1)
              ? ItemAnimation::getPhase(*item_type, anim_ticks.global_ms,
                                        tile_x, tile_y, tile_z)
              : 0;

      const uint16_t base_pattern_slot = static_cast<uint16_t>(
          ((pat.z * pat_y_count + pat.y) * pat_x_count + pat.x) * layers);
      const size_t pattern_offset = static_cast<size_t>(
          ((((frame % frames) * pat_z_count + pat.z) * pat_y_count + pat.y) *
               pat_x_count +
           pat.x) *
          layers);

      emitMultiSpriteGrid(item_type, adjusted_x, adjusted_y, scale,
                          pattern_offset, sprite_id_offset, missing_sprites, r,
                          g, b, alpha, tile_x, tile_y, tile_z,
                          base_pattern_slot, render_flags, house_id);
    }
  }

  if (podium && !readonly_lookup_) {
    PodiumRenderer::queue(*podium, item_type, creature_renderer_, this,
                          client_data_, screen_x, screen_y, size, tile_x,
                          tile_y, tile_z, TileColor(r, g, b), alpha,
                          prior_elevation, anim_ticks,
                          options.animate_podium_outfits, parity_flags_,
                          missing_sprites);
  }
}

void ItemRenderer::emitMultiSpriteGrid(
    const Domain::ItemType *item_type, float adjusted_x, float adjusted_y,
    float scale, size_t pattern_offset, uint32_t sprite_id_offset,
    std::vector<uint32_t> &missing_sprites, float r, float g, float b,
    float alpha, int tile_x, int tile_y, int tile_z,
    uint16_t base_pattern_slot, uint32_t render_flags, uint32_t house_id) {
  const int width = std::max<int>(1, item_type->width);
  const int height = std::max<int>(1, item_type->height);
  const int layers = std::max<int>(1, item_type->layers);
  const auto &sprite_ids = item_type->sprite_ids;
  const size_t num_sprites = sprite_ids.size();
  if (num_sprites == 0)
    return;

  if (num_sprites == 1) {
    uint32_t sprite_id = sprite_ids[0];
    if (sprite_id > 0 && sprite_id_offset > 0) {
      sprite_id += sprite_id_offset;
    }

    if (sprite_id > 0) {
      const auto *region = lookupRegion(sprite_id);
      if (!region) {
        if (!sprite_manager_.isFailed(sprite_id)) {
          size_t total_iterations =
              static_cast<size_t>(width) * height * layers;
          missing_sprites.insert(missing_sprites.end(), total_iterations,
                                 sprite_id);
        }
        return;
      }

      const int cell_w = std::max(32, static_cast<int>(region->pixel_width));
      const int cell_h = std::max(32, static_cast<int>(region->pixel_height));
      const float se_x = adjusted_x + 32.0f * scale;
      const float se_y = adjusted_y + 32.0f * scale;
      const float quad_w = static_cast<float>(region->pixel_width) * scale;
      const float quad_h = static_cast<float>(region->pixel_height) * scale;

      float y_off = 0.0f;
      for (int cy = 0; cy < height; ++cy) {
        const float cell_se_y = se_y - y_off;
        const float draw_y = std::round(cell_se_y - quad_h);
        float x_off = 0.0f;
        for (int cx = 0; cx < width; ++cx) {
          const float cell_se_x = se_x - x_off;
          const float draw_x = std::round(cell_se_x - quad_w);
          for (int layer = 0; layer < layers; ++layer) {
            emitSingleQuad(draw_x, draw_y, quad_w, quad_h, sprite_id, *region,
                           r, g, b, alpha, render_flags, house_id);
          }
          x_off += static_cast<float>(cell_w) * scale;
        }
        y_off += static_cast<float>(cell_h) * scale;
      }
    }
    return;
  }

  struct ResolvedSlot {
    uint32_t sprite_id = 0;
    const AtlasRegion *region = nullptr;
  };

  constexpr size_t STACK_SLOTS = 256;
  constexpr size_t STACK_AXES = 16;
  std::array<ResolvedSlot, STACK_SLOTS> stack_slots;
  std::vector<ResolvedSlot> heap_slots;
  const size_t total_slots = static_cast<size_t>(width) * height * layers;
  ResolvedSlot *slots = stack_slots.data();
  if (total_slots > STACK_SLOTS) {
    heap_slots.resize(total_slots);
    slots = heap_slots.data();
  }

  std::array<int, STACK_AXES> stack_col_w;
  std::array<int, STACK_AXES> stack_row_h;
  std::vector<int> heap_col_w;
  std::vector<int> heap_row_h;
  int *col_widths = stack_col_w.data();
  int *row_heights = stack_row_h.data();
  if (width > static_cast<int>(STACK_AXES)) {
    heap_col_w.assign(static_cast<size_t>(width), 32);
    col_widths = heap_col_w.data();
  } else {
    std::fill(stack_col_w.begin(), stack_col_w.begin() + width, 32);
  }
  if (height > static_cast<int>(STACK_AXES)) {
    heap_row_h.assign(static_cast<size_t>(height), 32);
    row_heights = heap_row_h.data();
  } else {
    std::fill(stack_row_h.begin(), stack_row_h.begin() + height, 32);
  }

  for (int cy = 0; cy < height; ++cy) {
    for (int cx = 0; cx < width; ++cx) {
      for (int layer = 0; layer < layers; ++layer) {
        size_t sprite_index =
            ((pattern_offset + layer) * height + cy) * width + cx;
        if (sprite_index >= num_sprites) {
          sprite_index %= num_sprites;
        }

        uint32_t sprite_id = sprite_ids[sprite_index];
        if (sprite_id > 0 && sprite_id_offset > 0) {
          sprite_id += sprite_id_offset;
        }

        const AtlasRegion *region =
            (sprite_id > 0) ? lookupRegion(sprite_id) : nullptr;
        const size_t slot_idx =
            (static_cast<size_t>(cy) * width + cx) * layers + layer;
        slots[slot_idx] = ResolvedSlot{sprite_id, region};

        if (sprite_id > 0) {
          if (region) {
            col_widths[cx] =
                std::max(col_widths[cx], static_cast<int>(region->pixel_width));
            row_heights[cy] = std::max(
                row_heights[cy], static_cast<int>(region->pixel_height));
          } else if (!sprite_manager_.isFailed(sprite_id)) {
            missing_sprites.push_back(sprite_id);
          }
        }
      }
    }
  }

  const float se_x = adjusted_x + 32.0f * scale;
  const float se_y = adjusted_y + 32.0f * scale;

  float y_off = 0.0f;
  for (int cy = 0; cy < height; ++cy) {
    const float cell_se_y = se_y - y_off;
    float x_off = 0.0f;
    for (int cx = 0; cx < width; ++cx) {
      const float cell_se_x = se_x - x_off;
      for (int layer = 0; layer < layers; ++layer) {
        const size_t slot_idx =
            (static_cast<size_t>(cy) * width + cx) * layers + layer;
        const ResolvedSlot &slot = slots[slot_idx];
        if (slot.sprite_id > 0 && slot.region) {
          const float quad_w =
              static_cast<float>(slot.region->pixel_width) * scale;
          const float quad_h =
              static_cast<float>(slot.region->pixel_height) * scale;
          const float draw_x = std::round(cell_se_x - quad_w);
          const float draw_y = std::round(cell_se_y - quad_h);
          emitSingleQuad(draw_x, draw_y, quad_w, quad_h, slot.sprite_id,
                         *slot.region, r, g, b, alpha, render_flags, house_id);
          if (item_type->frames > 1 && emitter_.hasTileCache()) {
            if (auto *patches = emitter_.getAnimatedPatches()) {
              AnimatedPatch patch;
              patch.local_instance_index = emitter_.getTileCacheCount() - 1u;
              patch.item_type = item_type;
              patch.tile_x = tile_x;
              patch.tile_y = tile_y;
              patch.tile_z = static_cast<int16_t>(tile_z);
              patch.pattern_layer_base =
                  static_cast<uint16_t>(base_pattern_slot + layer);
              patch.cell_index = static_cast<uint16_t>(cy * width + cx);
              patch.sprite_id_offset = sprite_id_offset;
              patch.current_sprite_id = slot.sprite_id;
              patch.last_pixel_w =
                  static_cast<uint16_t>(slot.region->pixel_width);
              patch.last_pixel_h =
                  static_cast<uint16_t>(slot.region->pixel_height);
              patches->push_back(patch);
            }
          }
        } else if (slot.sprite_id == 0 && item_type->frames > 1 &&
                   emitter_.hasTileCache() &&
                   hasAnyNonZeroSpriteAcrossFrames(
                       item_type,
                       static_cast<uint16_t>(base_pattern_slot + layer),
                       static_cast<uint16_t>(cy * width + cx))) {
          const float quad_w = 32.0f * scale;
          const float quad_h = 32.0f * scale;
          emitter_.emitById(std::round(cell_se_x - quad_w),
                            std::round(cell_se_y - quad_h), quad_w, quad_h,
                            SpriteAtlasLUT::TRANSPARENT_LUT_ID, r, g, b, alpha,
                            render_flags, house_id);
          if (auto *patches = emitter_.getAnimatedPatches()) {
            AnimatedPatch patch;
            patch.local_instance_index = emitter_.getTileCacheCount() - 1u;
            patch.item_type = item_type;
            patch.tile_x = tile_x;
            patch.tile_y = tile_y;
            patch.tile_z = static_cast<int16_t>(tile_z);
            patch.pattern_layer_base =
                static_cast<uint16_t>(base_pattern_slot + layer);
            patch.cell_index = static_cast<uint16_t>(cy * width + cx);
            patch.sprite_id_offset = sprite_id_offset;
            patch.current_sprite_id = 0;
            patch.last_pixel_w = 32;
            patch.last_pixel_h = 32;
            patches->push_back(patch);
          }
        }
      }
      x_off += static_cast<float>(col_widths[cx]) * scale;
    }
    y_off += static_cast<float>(row_heights[cy]) * scale;
  }
}

} // namespace Rendering
} // namespace MapEditor
