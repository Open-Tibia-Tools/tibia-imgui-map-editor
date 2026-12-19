#include "CreatureRenderer.h"
#include "IO/Readers/DatReaderBase.h"
#include "ItemRenderer.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Utils/SpriteUtils.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace MapEditor {
namespace Rendering {

namespace {

bool shouldReverseAddons(const IO::DatItemFragment &data, int dir) noexcept {
  switch (dir & 3) {
  case 0:
    return data.reverse_addons_north;
  case 1:
    return data.reverse_addons_east;
  case 2:
    return data.reverse_addons_south;
  case 3:
    return data.reverse_addons_west;
  }
  return false;
}

const std::vector<uint32_t> &
selectOutfitSprites(const IO::ClientItem &data, bool use_walking_group) noexcept {
  if (use_walking_group && !data.walk_sprite_ids.empty()) {
    return data.walk_sprite_ids;
  }
  if (data.has_frame_groups && !data.idle_sprite_ids.empty()) {
    return data.idle_sprite_ids;
  }
  return data.sprite_ids;
}

bool hasAnyNonZeroOutfitFrame(const IO::ClientItem *data,
                              const std::vector<uint32_t> *sprites,
                              bool use_walking_group, int cx, int cy, int dir,
                              int y_pattern, int z_pattern, int frame_count) {
  if (!data || !sprites || sprites->empty() || frame_count <= 1) {
    return false;
  }
  for (int f = 0; f < frame_count; ++f) {
    const uint32_t idx = Utils::SpriteUtils::getOutfitSpriteIndex(
        data, use_walking_group, cx, cy, 0, dir, y_pattern, z_pattern, f);
    if (idx < sprites->size() && (*sprites)[idx] != 0) {
      return true;
    }
  }
  return false;
}

void buildAddonOrder(const IO::ClientItem &data, int pattern_y_count,
                     uint16_t addons, int dir, std::vector<int> &out_order) {
  out_order.clear();
  out_order.push_back(0);
  for (int yp = 1; yp < pattern_y_count; ++yp) {
    if (yp - 1 < 31 && (addons & (1u << (yp - 1)))) {
      out_order.push_back(yp);
    }
  }
  if (out_order.size() > 2 && shouldReverseAddons(data, dir)) {
    std::reverse(out_order.begin() + 1, out_order.end());
  }
}

} // namespace

CreatureRenderer::CreatureRenderer(
    SpriteEmitter &emitter, Services::SpriteManager &sprites,
    const Services::ClientDataService *client_data, ItemRenderer *item_renderer)
    : emitter_(emitter), sprite_manager_(sprites), client_data_(client_data),
      item_renderer_(item_renderer) {}

void CreatureRenderer::queue(const Domain::Creature *creature, float screen_x,
                             float screen_y, float size, int tile_x, int tile_y,
                             int tile_z, const AnimationTicks &anim_ticks,
                             const TileColor &ground_color, float alpha,
                             uint8_t direction, bool animate_creatures,
                             float elevation_offset,
                             std::vector<uint32_t> &missing_sprites) {
  if (!creature || !client_data_) {
    return;
  }

  const float scale = size / TILE_SIZE;
  const float max_elev = Config::Rendering::MAX_TILE_ELEVATION * scale;
  const float clamped_elev = std::clamp(elevation_offset, 0.0f, max_elev);
  const float shifted_x = screen_x - clamped_elev;
  const float shifted_y = screen_y - clamped_elev;

  TileColor creature_color = ground_color;
  if (creature->isSelected()) {
    creature_color.r *= 0.5f;
    creature_color.g *= 0.5f;
    creature_color.b *= 0.5f;
  }

  // Prefer per-instance outfit when populated; otherwise fall back to creature type.
  Domain::Outfit outfit{};
  if (creature->outfit.lookType > 0 || creature->outfit.lookItem > 0) {
    outfit = creature->outfit;
  } else if (const Domain::CreatureType *ct =
                 client_data_->getCreatureType(creature->name)) {
    outfit = ct->outfit;
  } else {
    emitPlaceholder(shifted_x, shifted_y, size, alpha);
    return;
  }

  // Support lookItem creature disguises (rendered as items instead of magenta box)
  if (outfit.lookType == 0 && outfit.lookItem > 0) {
    const Domain::ItemType *item_type =
        client_data_->getItemTypeByServerId(outfit.lookItem);
    if (!item_type) {
      item_type = client_data_->getItemTypeByClientId(outfit.lookItem);
    }
    if (item_type && !item_type->sprite_ids.empty() && item_renderer_) {
      item_renderer_->queueWithColor(
          item_type, shifted_x, shifted_y, size, tile_x, tile_y, tile_z,
          anim_ticks, missing_sprites, creature_color.r, creature_color.g,
          creature_color.b, alpha, nullptr, nullptr, 0);
    } else {
      emitPlaceholder(shifted_x, shifted_y, size, alpha);
    }
    return;
  }

  if (outfit.lookType == 0) {
    emitPlaceholder(shifted_x, shifted_y, size, alpha);
    return;
  }

  const IO::ClientItem *outfit_data =
      client_data_->getOutfitData(outfit.lookType);
  if (!outfit_data) {
    emitPlaceholder(shifted_x, shifted_y, size, alpha);
    return;
  }

  const ResolvedCreatureFrame resolved = CreatureAnimation::resolveStandingFrame(
      *outfit_data, animate_creatures, anim_ticks.creature_ms);
  const std::vector<uint32_t> &sprites =
      selectOutfitSprites(*outfit_data, resolved.use_walking_group);
  if (sprites.empty()) {
    emitPlaceholder(shifted_x, shifted_y, size, alpha);
    return;
  }

  const int pattern_x = std::max<int>(
      1, resolved.use_walking_group ? outfit_data->walk_pattern_x
                                    : outfit_data->pattern_x);
  const int pattern_y_count = std::max<int>(
      1, resolved.use_walking_group ? outfit_data->walk_pattern_y
                                    : outfit_data->pattern_y);
  const int dir = ((static_cast<int>(direction) % pattern_x) + pattern_x) %
                  pattern_x;

  // Draw mount before rider
  int z_pattern = 0;
  if (outfit.lookMount > 0 && outfit_data->pattern_z > 1) {
    z_pattern = 1;
    drawMount(outfit, dir, animate_creatures, shifted_x, shifted_y, size,
              creature_color, alpha, anim_ticks, missing_sprites);
  }

  emitOutfitGrid(outfit_data, &sprites, resolved.use_walking_group, dir,
                 resolved.frame, resolved.frame_count, z_pattern,
                 pattern_y_count, outfit.lookAddons,
                 static_cast<uint8_t>(outfit.lookHead),
                 static_cast<uint8_t>(outfit.lookBody),
                 static_cast<uint8_t>(outfit.lookLegs),
                 static_cast<uint8_t>(outfit.lookFeet), shifted_x, shifted_y,
                 size, creature_color, alpha, missing_sprites);
}

void CreatureRenderer::emitOutfitGrid(
    const IO::ClientItem *outfit_data, const std::vector<uint32_t> *sprites,
    bool use_walking_group, int dir, int frame, int anim_frame_count,
    int z_pattern, int pattern_y_count, uint16_t addons, uint8_t head,
    uint8_t body, uint8_t legs, uint8_t feet, float screen_x, float screen_y,
    float size, const TileColor &color, float alpha,
    std::vector<uint32_t> &missing_sprites) {
  const int width = std::max<int>(
      1, use_walking_group ? outfit_data->walk_width : outfit_data->width);
  const int height = std::max<int>(
      1, use_walking_group ? outfit_data->walk_height : outfit_data->height);
  const int layers = std::max<int>(
      1, use_walking_group ? outfit_data->walk_layers : outfit_data->layers);
  const float scale = size / TILE_SIZE;
  const float adjusted_x =
      screen_x - (outfit_data->has_offset ? outfit_data->offset_x : 0) * scale;
  const float adjusted_y =
      screen_y - (outfit_data->has_offset ? outfit_data->offset_y : 0) * scale;

  const bool track_anim =
      emitter_.hasTileCache() && CreatureAnimation::isAnimated(*outfit_data);
  std::vector<int> y_order;
  buildAddonOrder(*outfit_data, pattern_y_count, addons, dir, y_order);

  auto recordPatch = [&](int cx, int cy, int y_pattern, uint32_t lut_id,
                         uint16_t pw, uint16_t ph) {
    if (!track_anim) {
      return;
    }
    if (auto *cpatches = emitter_.getCreatureAnimatedPatches()) {
      CreatureAnimatedPatch cp;
      cp.local_instance_index = emitter_.getTileCacheCount() - 1u;
      cp.outfit_data = outfit_data;
      cp.sprites = sprites;
      cp.frame_count = anim_frame_count;
      cp.cx = static_cast<uint16_t>(cx);
      cp.cy = static_cast<uint16_t>(cy);
      cp.dir = static_cast<uint8_t>(dir);
      cp.y_pattern = static_cast<uint8_t>(y_pattern);
      cp.z_pattern = static_cast<uint8_t>(z_pattern);
      cp.head = head;
      cp.body = body;
      cp.legs = legs;
      cp.feet = feet;
      cp.use_walking_group = use_walking_group;
      cp.last_pixel_w = pw;
      cp.last_pixel_h = ph;
      cp.current_lut_id = lut_id;
      cpatches->push_back(cp);
    }
  };

  if (width == 1 && height == 1) {
    for (int yPattern : y_order) {
      const uint32_t base_idx = Utils::SpriteUtils::getOutfitSpriteIndex(
          outfit_data, use_walking_group, 0, 0, 0, dir, yPattern, z_pattern,
          frame);
      if (base_idx >= sprites->size()) {
        continue;
      }
      const uint32_t base_id = (*sprites)[base_idx];
      if (base_id == 0) {
        if (track_anim &&
            hasAnyNonZeroOutfitFrame(outfit_data, sprites, use_walking_group, 0,
                                     0, dir, yPattern, z_pattern,
                                     anim_frame_count)) {
          emitter_.emitById(std::round(adjusted_x), std::round(adjusted_y),
                            32.0f * scale, 32.0f * scale,
                            SpriteAtlasLUT::TRANSPARENT_LUT_ID, color.r,
                            color.g, color.b, alpha);
          recordPatch(0, 0, yPattern, SpriteAtlasLUT::TRANSPARENT_LUT_ID, 32,
                      32);
        }
        continue;
      }

      uint32_t template_id = 0;
      if (layers >= 2) {
        const uint32_t t_idx = Utils::SpriteUtils::getOutfitSpriteIndex(
            outfit_data, use_walking_group, 0, 0, 1, dir, yPattern, z_pattern,
            frame);
        if (t_idx < sprites->size()) {
          template_id = (*sprites)[t_idx];
        }
      }

      const auto [region, lut_id] =
          sprite_manager_.getCreatureSpriteService()
              .getColorizedOutfitRegionWithId(base_id, template_id, head, body,
                                              legs, feet);
      if (!region) {
        if (!sprite_manager_.isFailed(base_id)) {
          missing_sprites.push_back(base_id);
        }
        if (template_id != 0 && !sprite_manager_.isFailed(template_id)) {
          missing_sprites.push_back(template_id);
        }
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
        recordPatch(0, 0, yPattern, lut_id,
                    static_cast<uint16_t>(region->pixel_width),
                    static_cast<uint16_t>(region->pixel_height));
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
    bool transparent_patch = false;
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

  for (int yPattern : y_order) {
    for (int cy = 0; cy < height; ++cy) {
      for (int cx = 0; cx < width; ++cx) {
        const size_t idx = static_cast<size_t>(yPattern) * cell_stride +
                           static_cast<size_t>(cy) * width + cx;
        const uint32_t base_idx = Utils::SpriteUtils::getOutfitSpriteIndex(
            outfit_data, use_walking_group, cx, cy, 0, dir, yPattern, z_pattern,
            frame);
        if (base_idx >= sprites->size()) {
          continue;
        }
        const uint32_t base_id = (*sprites)[base_idx];
        if (base_id == 0) {
          if (track_anim &&
              hasAnyNonZeroOutfitFrame(outfit_data, sprites, use_walking_group,
                                       cx, cy, dir, yPattern, z_pattern,
                                       anim_frame_count)) {
            parts[idx] = ResolvedPart{nullptr,
                                      SpriteAtlasLUT::TRANSPARENT_LUT_ID, true};
          }
          continue;
        }

        uint32_t template_id = 0;
        if (layers >= 2) {
          const uint32_t t_idx = Utils::SpriteUtils::getOutfitSpriteIndex(
              outfit_data, use_walking_group, cx, cy, 1, dir, yPattern,
              z_pattern, frame);
          if (t_idx < sprites->size()) {
            template_id = (*sprites)[t_idx];
          }
        }

        const auto [region, lut_id] =
            sprite_manager_.getCreatureSpriteService()
                .getColorizedOutfitRegionWithId(base_id, template_id, head,
                                                body, legs, feet);
        if (!region) {
          if (!sprite_manager_.isFailed(base_id)) {
            missing_sprites.push_back(base_id);
          }
          if (template_id != 0 && !sprite_manager_.isFailed(template_id)) {
            missing_sprites.push_back(template_id);
          }
          continue;
        }

        col_widths[cx] =
            std::max(col_widths[cx], static_cast<int>(region->pixel_width));
        row_heights[cy] =
            std::max(row_heights[cy], static_cast<int>(region->pixel_height));
        parts[idx] = ResolvedPart{region, lut_id, false};
      }
    }
  }

  const float se_x = adjusted_x + 32.0f * scale;
  const float se_y = adjusted_y + 32.0f * scale;

  for (int yPattern : y_order) {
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
            recordPatch(cx, cy, yPattern, parts[idx].lut_id,
                        static_cast<uint16_t>(region->pixel_width),
                        static_cast<uint16_t>(region->pixel_height));
          } else {
            emitter_.emit(dx, dy, quad_w, quad_h, *region, color.r, color.g,
                          color.b, alpha);
          }
        } else if (parts[idx].transparent_patch && emitter_.hasTileCache()) {
          const float quad_w = 32.0f * scale;
          const float quad_h = 32.0f * scale;
          emitter_.emitById(std::round(cell_se_x - quad_w),
                            std::round(cell_se_y - quad_h), quad_w, quad_h,
                            SpriteAtlasLUT::TRANSPARENT_LUT_ID, color.r,
                            color.g, color.b, alpha);
          recordPatch(cx, cy, yPattern, SpriteAtlasLUT::TRANSPARENT_LUT_ID, 32,
                      32);
        }
        x_off += static_cast<float>(col_widths[cx]) * scale;
      }
      y_off += static_cast<float>(row_heights[cy]) * scale;
    }
  }
}

void CreatureRenderer::drawMount(const Domain::Outfit &outfit, int dir,
                                 bool animate_creatures, float screen_x,
                                 float screen_y, float size,
                                 const TileColor &color, float alpha,
                                 const AnimationTicks &anim_ticks,
                                 std::vector<uint32_t> &missing_sprites) {
  const IO::ClientItem *mount_data =
      client_data_->getOutfitData(outfit.lookMount);
  if (!mount_data) {
    return;
  }

  const ResolvedCreatureFrame resolved = CreatureAnimation::resolveStandingFrame(
      *mount_data, animate_creatures, anim_ticks.creature_ms);
  const std::vector<uint32_t> &mount_sprites =
      selectOutfitSprites(*mount_data, resolved.use_walking_group);
  if (mount_sprites.empty()) {
    return;
  }

  const int mount_pat_x = std::max<int>(
      1, resolved.use_walking_group ? mount_data->walk_pattern_x
                                    : mount_data->pattern_x);
  const int mount_dir = ((dir % mount_pat_x) + mount_pat_x) % mount_pat_x;

  emitOutfitGrid(mount_data, &mount_sprites, resolved.use_walking_group,
                 mount_dir, resolved.frame, resolved.frame_count, 0, 1, 0,
                 static_cast<uint8_t>(outfit.lookMountHead),
                 static_cast<uint8_t>(outfit.lookMountBody),
                 static_cast<uint8_t>(outfit.lookMountLegs),
                 static_cast<uint8_t>(outfit.lookMountFeet), screen_x, screen_y,
                 size, color, alpha, missing_sprites);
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
