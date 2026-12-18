#include "CreatureRenderer.h"
#include "IO/Readers/DatReaderBase.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Utils/SpriteUtils.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <spdlog/spdlog.h>
#include <vector>

namespace MapEditor {
namespace Rendering {

CreatureRenderer::CreatureRenderer(
    SpriteEmitter &emitter, Services::SpriteManager &sprites,
    const Services::ClientDataService *client_data)
    : emitter_(emitter), sprite_manager_(sprites), client_data_(client_data) {}

void CreatureRenderer::queue(const Domain::Creature *creature, float screen_x,
                             float screen_y, float size, int tile_x, int tile_y,
                             int tile_z, const AnimationTicks &anim_ticks,
                             const TileColor &ground_color, float alpha,
                             uint8_t direction, int animation_frame,
                             std::vector<uint32_t> &missing_sprites) {
  if (!creature || !client_data_)
    return;

  const Domain::CreatureType *creature_type =
      client_data_->getCreatureType(creature->name);
  if (!creature_type || creature_type->outfit.lookType == 0) {
    emitPlaceholder(screen_x, screen_y, size, alpha);
    return;
  }

  const Domain::Outfit &outfit = creature_type->outfit;
  const IO::ClientItem *outfit_data =
      client_data_->getOutfitData(outfit.lookType);
  if (!outfit_data || outfit_data->sprite_ids.empty()) {
    emitPlaceholder(screen_x, screen_y, size, alpha);
    return;
  }

  TileColor creature_color = ground_color;
  if (creature->isSelected()) {
    creature_color.r *= 0.5f;
    creature_color.g *= 0.5f;
    creature_color.b *= 0.5f;
  }

  const int pattern_x = std::max<int>(1, outfit_data->pattern_x);
  int dir = direction % pattern_x;

  // Select sprite source and animation frame
  const std::vector<uint32_t> *sprites = &outfit_data->sprite_ids;
  int frame = 0;
  int anim_frame_count = 1;
  if (outfit_data->has_frame_groups && animation_frame == 0) {
    if (!outfit_data->idle_sprite_ids.empty()) {
      sprites = &outfit_data->idle_sprite_ids;
      anim_frame_count = std::max<int>(1, outfit_data->idle_frames);
      frame = ItemAnimation::getPhaseFromFrames(
          anim_frame_count, anim_ticks.global_ms,
          outfit_data->has_animation_data ? &outfit_data->frame_durations : nullptr,
          outfit_data->total_duration);
    } else {
      anim_frame_count = std::max<int>(1, outfit_data->frames);
      frame = ItemAnimation::getPhaseFromFrames(
          anim_frame_count, anim_ticks.global_ms,
          outfit_data->has_animation_data ? &outfit_data->frame_durations : nullptr,
          outfit_data->total_duration);
    }
  } else if (animation_frame > 0 && !outfit_data->walk_sprite_ids.empty()) {
    sprites = &outfit_data->walk_sprite_ids;
    frame = animation_frame % std::max<int>(1, outfit_data->walk_frames);
  } else {
    int f = std::max<int>(1, outfit_data->frames);
    frame = (f > 1) ? (animation_frame % f) : 0;
  }

  // Draw mount before rider
  int z_pattern = 0;
  if (outfit.lookMount > 0 && outfit_data->pattern_z > 1) {
    z_pattern = 1;
    drawMount(outfit, dir, animation_frame, screen_x, screen_y, size,
              creature_color, alpha, anim_ticks, missing_sprites);
  }

  // Draw outfit + addons (yPattern iteration)
  const int pattern_y_count = std::max<int>(1, outfit_data->pattern_y);
  emitOutfitGrid(outfit_data, sprites, dir, frame, anim_frame_count, z_pattern,
                 pattern_y_count, outfit.lookAddons,
                 static_cast<uint8_t>(outfit.lookHead),
                 static_cast<uint8_t>(outfit.lookBody),
                 static_cast<uint8_t>(outfit.lookLegs),
                 static_cast<uint8_t>(outfit.lookFeet), screen_x, screen_y,
                 size, creature_color, alpha, missing_sprites);
}

void CreatureRenderer::emitOutfitGrid(
    const IO::ClientItem *outfit_data, const std::vector<uint32_t> *sprites,
    int dir, int frame, int anim_frame_count, int z_pattern,
    int pattern_y_count, uint16_t addons, uint8_t head, uint8_t body,
    uint8_t legs, uint8_t feet, float screen_x, float screen_y, float size,
    const TileColor &color, float alpha,
    std::vector<uint32_t> &missing_sprites) {
  const int width = std::max<int>(1, outfit_data->width);
  const int height = std::max<int>(1, outfit_data->height);
  const int layers = std::max<int>(1, outfit_data->layers);
  const float scale = size / TILE_SIZE;
  const float adjusted_x =
      screen_x - (outfit_data->has_offset ? outfit_data->offset_x : 0) * scale;
  const float adjusted_y =
      screen_y - (outfit_data->has_offset ? outfit_data->offset_y : 0) * scale;

  if (width == 1 && height == 1) {
    for (int yPattern = 0; yPattern < pattern_y_count; ++yPattern) {
      if (yPattern > 0 && !(addons & (1 << (yPattern - 1))))
        continue;

      const uint32_t base_idx = Utils::SpriteUtils::getSpriteIndex(
          outfit_data, 0, 0, 0, dir, yPattern, z_pattern, frame);
      if (base_idx >= sprites->size())
        continue;

      const uint32_t base_id = (*sprites)[base_idx];
      if (base_id == 0)
        continue;

      uint32_t template_id = 0;
      if (layers >= 2) {
        const uint32_t t_idx = Utils::SpriteUtils::getSpriteIndex(
            outfit_data, 0, 0, 1, dir, yPattern, z_pattern, frame);
        if (t_idx < sprites->size())
          template_id = (*sprites)[t_idx];
      }

      const auto [region, lut_id] =
          sprite_manager_.getCreatureSpriteService()
              .getColorizedOutfitRegionWithId(base_id, template_id, head, body,
                                              legs, feet);
      if (!region) {
        if (!sprite_manager_.isFailed(base_id))
          missing_sprites.push_back(base_id);
        if (template_id != 0 && !sprite_manager_.isFailed(template_id))
          missing_sprites.push_back(template_id);
        continue;
      }

      const float quad_w = static_cast<float>(region->pixel_width) * scale;
      const float quad_h = static_cast<float>(region->pixel_height) * scale;
      const float dx = std::round(
          adjusted_x -
          static_cast<float>(std::max(0, region->pixel_width - 32)) * scale);
      const float dy = std::round(
          adjusted_y -
          static_cast<float>(std::max(0, region->pixel_height - 32)) * scale);

      if (emitter_.hasTileCache()) {
        emitter_.emitById(dx, dy, quad_w, quad_h, lut_id, color.r, color.g,
                          color.b, alpha);
        if (anim_frame_count > 1) {
          if (auto *cpatches = emitter_.getCreatureAnimatedPatches()) {
            CreatureAnimatedPatch cp;
            cp.local_instance_index = emitter_.getTileCacheCount() - 1u;
            cp.outfit_data = outfit_data;
            cp.sprites = sprites;
            cp.frame_count = anim_frame_count;
            cp.cx = 0;
            cp.cy = 0;
            cp.dir = static_cast<uint8_t>(dir);
            cp.y_pattern = static_cast<uint8_t>(yPattern);
            cp.z_pattern = static_cast<uint8_t>(z_pattern);
            cp.head = head;
            cp.body = body;
            cp.legs = legs;
            cp.feet = feet;
            cp.current_lut_id = lut_id;
            cpatches->push_back(cp);
          }
        }
      } else {
        emitter_.emit(dx, dy, quad_w, quad_h, *region, color.r, color.g,
                      color.b, alpha);
      }
    }
    return;
  }

  struct ResolvedPart {
    const AtlasRegion *region = nullptr;
    uint32_t lut_id = 0;
  };
  constexpr size_t STACK_SLOTS = 256;
  constexpr size_t STACK_AXES = 16;
  std::array<ResolvedPart, STACK_SLOTS> stack_parts{};
  std::vector<ResolvedPart> heap_parts;
  const size_t cell_stride = static_cast<size_t>(width) * height;
  const size_t total_parts = static_cast<size_t>(pattern_y_count) * cell_stride;
  ResolvedPart *parts = stack_parts.data();
  if (total_parts > STACK_SLOTS) {
    heap_parts.assign(total_parts, ResolvedPart{});
    parts = heap_parts.data();
  }

  std::array<int, STACK_AXES> stack_col_w{};
  std::array<int, STACK_AXES> stack_row_h{};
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

  for (int yPattern = 0; yPattern < pattern_y_count; ++yPattern) {
    if (yPattern > 0 && !(addons & (1 << (yPattern - 1))))
      continue;

    for (int cy = 0; cy < height; ++cy) {
      for (int cx = 0; cx < width; ++cx) {
        const uint32_t base_idx = Utils::SpriteUtils::getSpriteIndex(
            outfit_data, cx, cy, 0, dir, yPattern, z_pattern, frame);
        if (base_idx >= sprites->size())
          continue;

        const uint32_t base_id = (*sprites)[base_idx];
        if (base_id == 0)
          continue;

        uint32_t template_id = 0;
        if (layers >= 2) {
          const uint32_t t_idx = Utils::SpriteUtils::getSpriteIndex(
              outfit_data, cx, cy, 1, dir, yPattern, z_pattern, frame);
          if (t_idx < sprites->size())
            template_id = (*sprites)[t_idx];
        }

        const auto [region, lut_id] =
            sprite_manager_.getCreatureSpriteService()
                .getColorizedOutfitRegionWithId(base_id, template_id, head,
                                                body, legs, feet);
        if (!region) {
          if (!sprite_manager_.isFailed(base_id))
            missing_sprites.push_back(base_id);
          if (template_id != 0 && !sprite_manager_.isFailed(template_id))
            missing_sprites.push_back(template_id);
          continue;
        }

        col_widths[cx] =
            std::max(col_widths[cx], static_cast<int>(region->pixel_width));
        row_heights[cy] =
            std::max(row_heights[cy], static_cast<int>(region->pixel_height));
        const size_t idx = static_cast<size_t>(yPattern) * cell_stride +
                           static_cast<size_t>(cy) * width + cx;
        parts[idx] = ResolvedPart{region, lut_id};
      }
    }
  }

  const float se_x = adjusted_x + 32.0f * scale;
  const float se_y = adjusted_y + 32.0f * scale;

  for (int yPattern = 0; yPattern < pattern_y_count; ++yPattern) {
    if (yPattern > 0 && !(addons & (1 << (yPattern - 1))))
      continue;

    float y_off = 0.0f;
    for (int cy = 0; cy < height; ++cy) {
      const float cell_se_y = se_y - y_off;
      float x_off = 0.0f;
      for (int cx = 0; cx < width; ++cx) {
        const float cell_se_x = se_x - x_off;
        const size_t idx = static_cast<size_t>(yPattern) * cell_stride +
                           static_cast<size_t>(cy) * width + cx;
        if (const AtlasRegion *region = parts[idx].region) {
          const float quad_w = static_cast<float>(region->pixel_width) * scale;
          const float quad_h = static_cast<float>(region->pixel_height) * scale;
          const float dx = std::round(cell_se_x - quad_w);
          const float dy = std::round(cell_se_y - quad_h);
          if (emitter_.hasTileCache()) {
            emitter_.emitById(dx, dy, quad_w, quad_h, parts[idx].lut_id,
                              color.r, color.g, color.b, alpha);
            if (anim_frame_count > 1) {
              if (auto *cpatches = emitter_.getCreatureAnimatedPatches()) {
                CreatureAnimatedPatch cp;
                cp.local_instance_index = emitter_.getTileCacheCount() - 1u;
                cp.outfit_data = outfit_data;
                cp.sprites = sprites;
                cp.frame_count = anim_frame_count;
                cp.cx = static_cast<uint16_t>(cx);
                cp.cy = static_cast<uint16_t>(cy);
                cp.dir = static_cast<uint8_t>(dir);
                cp.y_pattern = static_cast<uint8_t>(yPattern);
                cp.z_pattern = static_cast<uint8_t>(z_pattern);
                cp.head = head;
                cp.body = body;
                cp.legs = legs;
                cp.feet = feet;
                cp.current_lut_id = parts[idx].lut_id;
                cpatches->push_back(cp);
              }
            }
          } else {
            emitter_.emit(dx, dy, quad_w, quad_h, *region, color.r, color.g,
                          color.b, alpha);
          }
        }
        x_off += static_cast<float>(col_widths[cx]) * scale;
      }
      y_off += static_cast<float>(row_heights[cy]) * scale;
    }
  }
}

void CreatureRenderer::drawMount(const Domain::Outfit &outfit, int dir,
                                 int animation_frame, float screen_x,
                                 float screen_y, float size,
                                 const TileColor &color, float alpha,
                                 const AnimationTicks &anim_ticks,
                                 std::vector<uint32_t> &missing_sprites) {
  const IO::ClientItem *mount_data =
      client_data_->getOutfitData(outfit.lookMount);
  if (!mount_data || mount_data->sprite_ids.empty())
    return;

  const std::vector<uint32_t> *mount_sprites = &mount_data->sprite_ids;
  int mount_dir = dir % std::max<int>(1, mount_data->pattern_x);

  int mount_anim_frames = 1;
  if (animation_frame > 0 && !mount_data->walk_sprite_ids.empty()) {
    mount_sprites = &mount_data->walk_sprite_ids;
  } else if (mount_data->has_frame_groups &&
             !mount_data->idle_sprite_ids.empty()) {
    mount_sprites = &mount_data->idle_sprite_ids;
    mount_anim_frames = std::max<int>(1, mount_data->idle_frames);
  } else if (mount_data->frames > 1) {
    mount_anim_frames = std::max<int>(1, mount_data->frames);
  }

  int mount_frame =
      selectMountFrame(mount_data, animation_frame, anim_ticks.global_ms);

  emitOutfitGrid(mount_data, mount_sprites, mount_dir, mount_frame,
                 mount_anim_frames, 0, 1, 0,
                 static_cast<uint8_t>(outfit.lookMountHead),
                 static_cast<uint8_t>(outfit.lookMountBody),
                 static_cast<uint8_t>(outfit.lookMountLegs),
                 static_cast<uint8_t>(outfit.lookMountFeet), screen_x, screen_y,
                 size, color, alpha, missing_sprites);
}

int CreatureRenderer::selectMountFrame(const IO::ClientItem *mount_data,
                                        int animation_frame, int64_t global_ms) {
  if (animation_frame > 0 && !mount_data->walk_sprite_ids.empty()) {
    return animation_frame % std::max<int>(1, mount_data->walk_frames);
  }
  if (mount_data->has_frame_groups && !mount_data->idle_sprite_ids.empty()) {
    return ItemAnimation::getPhaseFromFrames(
        static_cast<int>(mount_data->idle_frames), global_ms,
        mount_data->has_animation_data ? &mount_data->frame_durations : nullptr,
        mount_data->total_duration);
  }
  if (mount_data->frames > 1) {
    return ItemAnimation::getPhaseFromFrames(
        static_cast<int>(mount_data->frames), global_ms,
        mount_data->has_animation_data ? &mount_data->frame_durations : nullptr,
        mount_data->total_duration);
  }
  return 0;
}

void CreatureRenderer::emitPlaceholder(float screen_x, float screen_y,
                                        float size, float alpha) {
  const AtlasRegion *white = sprite_manager_.getAtlasManager().getWhitePixel();
  if (white) {
    if (emitter_.hasTileCache()) {
      emitter_.emitById(screen_x, screen_y, size, size,
                        SpriteAtlasLUT::WHITE_PIXEL_LUT_ID,
                        Config::Colors::INVALID_CREATURE_R,
                        Config::Colors::INVALID_CREATURE_G,
                        Config::Colors::INVALID_CREATURE_B, alpha * 0.7f);
    } else {
      emitter_.emit(screen_x, screen_y, size, size, *white,
                    Config::Colors::INVALID_CREATURE_R,
                    Config::Colors::INVALID_CREATURE_G,
                    Config::Colors::INVALID_CREATURE_B, alpha * 0.7f);
    }
  }
}

} // namespace Rendering
} // namespace MapEditor
