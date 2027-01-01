#include "CreatureRenderer.h"
#include "Domain/Position.h"
#include "IO/Readers/DatReaderBase.h"
#include "ItemRenderer.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include "Services/Visual/SpriteUtils.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace MapEditor {
namespace Rendering {

namespace {

bool hasAnyNonZeroOutfitFrame(const IO::ClientItem *data,
                              const std::vector<uint32_t> *sprites,
                              bool use_walking_group, int cx, int cy, int dir,
                              int y_pattern, int z_pattern, int frame_count) {
  if (!data || !sprites || sprites->empty() || frame_count <= 1) {
    return false;
  }
  for (int f = 0; f < frame_count; ++f) {
    const uint32_t idx = Services::Visual::SpriteUtils::getOutfitSpriteIndex(
        data, use_walking_group, cx, cy, 0, dir, y_pattern, z_pattern, f);
    if (idx < sprites->size() && (*sprites)[idx] != 0) {
      return true;
    }
  }
  return false;
}

void recordMissingSprite(Services::SpriteManager &sprite_manager,
                         uint32_t base_id, uint32_t template_id,
                         std::vector<uint32_t> &missing_sprites) {
  if (!sprite_manager.isFailed(base_id)) {
    missing_sprites.push_back(base_id);
  }
  if (template_id != 0 && !sprite_manager.isFailed(template_id)) {
    missing_sprites.push_back(template_id);
  }
}

std::pair<float, float> applyElevationOffset(float screen_x, float screen_y,
                                             float size,
                                             float elevation_offset) noexcept {
  const float scale = size / CreatureRenderer::TILE_SIZE;
  const float max_elev = Config::Rendering::MAX_TILE_ELEVATION * scale;
  const float clamped = std::clamp(elevation_offset, 0.0f, max_elev);
  return {screen_x - clamped, screen_y - clamped};
}

bool emitLookItemDisguise(const Services::ClientDataService *client_data,
                          ItemRenderer *item_renderer, uint16_t look_item,
                          float shifted_x, float shifted_y, float size,
                          int tile_x, int tile_y, int tile_z,
                          const AnimationTicks &anim_ticks,
                          const TileColor &color, float alpha,
                          std::vector<uint32_t> &missing_sprites) {
  const Domain::ItemType *item_type =
      client_data->resolveItemTypeByLookId(look_item);
  if (!item_type || item_type->sprite_ids.empty() || !item_renderer) {
    return false;
  }
  item_renderer->queueWithColor(item_type, shifted_x, shifted_y, size, tile_x,
                                tile_y, tile_z, anim_ticks, missing_sprites,
                                color.r, color.g, color.b, alpha, nullptr,
                                nullptr);
  return true;
}

struct OutfitGridContext {
  SpriteEmitter &emitter;
  Services::SpriteManager &sprite_manager;
  const IO::ClientItem *outfit_data = nullptr;
  const std::vector<uint32_t> *sprites = nullptr;
  const TileColor &color;
  std::vector<uint32_t> &missing_sprites;
  int layers = 1;
  int dir = 0;
  int frame = 0;
  int anim_frame_count = 1;
  int z_pattern = 0;
  uint8_t head = 0;
  uint8_t body = 0;
  uint8_t legs = 0;
  uint8_t feet = 0;
  float scale = 1.0f;
  float alpha = 1.0f;
  bool use_walking_group = false;
  bool track_anim = false;
  bool snap_coords = true;
};

void recordAnimatedOutfitPatch(const OutfitGridContext &ctx, int cx, int cy,
                               int y_pattern, uint32_t lut_id, uint16_t pw,
                               uint16_t ph, float se_x = 0.0f,
                               float se_y = 0.0f,
                               bool single_cell_1x1 = false) {
  if (!ctx.track_anim) {
    return;
  }
  if (auto *cpatches = ctx.emitter.getCreatureAnimatedPatches()) {
    CreatureAnimatedPatch cp{};
    cp.local_instance_index = ctx.emitter.getTileCacheCount() - 1u;
    cp.outfit_data = ctx.outfit_data;
    cp.sprites = ctx.sprites;
    cp.frame_count = ctx.anim_frame_count;
    cp.cx = static_cast<uint16_t>(cx);
    cp.cy = static_cast<uint16_t>(cy);
    cp.dir = static_cast<uint8_t>(ctx.dir);
    cp.y_pattern = static_cast<uint8_t>(y_pattern);
    cp.z_pattern = static_cast<uint8_t>(ctx.z_pattern);
    cp.head = ctx.head;
    cp.body = ctx.body;
    cp.legs = ctx.legs;
    cp.feet = ctx.feet;
    cp.use_walking_group = ctx.use_walking_group;
    cp.last_pixel_w = pw;
    cp.last_pixel_h = ph;
    cp.current_lut_id = lut_id;
    cp.se_x = se_x;
    cp.se_y = se_y;
    cp.last_frame = static_cast<int16_t>(ctx.frame);
    cp.single_cell_1x1 = single_cell_1x1;
    cpatches->push_back(cp);
  }
}

std::pair<const AtlasRegion *, uint32_t>
fetchOutfitPartRegion(const OutfitGridContext &ctx, int cx, int cy,
                      int y_pattern, uint32_t &out_base_id,
                      uint32_t &out_template_id) {
  out_base_id = 0;
  out_template_id = 0;
  const uint32_t base_idx = Services::Visual::SpriteUtils::getOutfitSpriteIndex(
      ctx.outfit_data, ctx.use_walking_group, cx, cy, 0, ctx.dir, y_pattern,
      ctx.z_pattern, ctx.frame);
  if (base_idx >= ctx.sprites->size()) {
    return {nullptr, 0};
  }
  out_base_id = (*ctx.sprites)[base_idx];
  if (out_base_id == 0) {
    return {nullptr, 0};
  }
  if (ctx.layers >= 2) {
    const uint32_t t_idx = Services::Visual::SpriteUtils::getOutfitSpriteIndex(
        ctx.outfit_data, ctx.use_walking_group, cx, cy, 1, ctx.dir, y_pattern,
        ctx.z_pattern, ctx.frame);
    if (t_idx < ctx.sprites->size()) {
      out_template_id = (*ctx.sprites)[t_idx];
    }
  }
  return ctx.sprite_manager.getCreatureSpriteService()
      .getColorizedOutfitRegionWithId(out_base_id, out_template_id, ctx.head,
                                      ctx.body, ctx.legs, ctx.feet);
}

void emitOutfitPartQuad(const OutfitGridContext &ctx, int cx, int cy,
                        int y_pattern, const AtlasRegion &region,
                        uint32_t lut_id, float cell_se_x, float cell_se_y,
                        bool clamp_min_32, bool single_cell_1x1 = false) {
  const float quad_w = static_cast<float>(region.pixel_width) * ctx.scale;
  const float quad_h = static_cast<float>(region.pixel_height) * ctx.scale;
  const float raw_x =
      cell_se_x -
      (clamp_min_32 ? std::max(quad_w, 32.0f * ctx.scale) : quad_w);
  const float raw_y =
      cell_se_y -
      (clamp_min_32 ? std::max(quad_h, 32.0f * ctx.scale) : quad_h);
  const float dx = ctx.snap_coords ? std::round(raw_x) : raw_x;
  const float dy = ctx.snap_coords ? std::round(raw_y) : raw_y;
  if (ctx.emitter.hasTileCache()) {
    ctx.emitter.emitById(dx, dy, quad_w, quad_h, lut_id, ctx.color.r,
                         ctx.color.g, ctx.color.b, ctx.alpha);
    recordAnimatedOutfitPatch(ctx, cx, cy, y_pattern, lut_id,
                              static_cast<uint16_t>(region.pixel_width),
                              static_cast<uint16_t>(region.pixel_height),
                              cell_se_x, cell_se_y, single_cell_1x1);
  } else {
    ctx.emitter.emit(dx, dy, quad_w, quad_h, region, ctx.color.r, ctx.color.g,
                     ctx.color.b, ctx.alpha);
  }
}

void emitTransparentOutfitQuad(const OutfitGridContext &ctx, int cx, int cy,
                               int y_pattern, float dx, float dy,
                               float se_x = 0.0f, float se_y = 0.0f,
                               bool single_cell_1x1 = false) {
  const float tile_px = 32.0f * ctx.scale;
  const float tx = ctx.snap_coords ? std::round(dx) : dx;
  const float ty = ctx.snap_coords ? std::round(dy) : dy;
  ctx.emitter.emitById(tx, ty, tile_px, tile_px,
                       SpriteAtlasLUT::TRANSPARENT_LUT_ID, ctx.color.r,
                       ctx.color.g, ctx.color.b, ctx.alpha);
  recordAnimatedOutfitPatch(ctx, cx, cy, y_pattern,
                            SpriteAtlasLUT::TRANSPARENT_LUT_ID, 32, 32, se_x,
                            se_y, single_cell_1x1);
}

void emitMultiCellOutfitGrid(const OutfitGridContext &ctx, int width,
                             int height, int pattern_y_count,
                             std::span<const int> y_order, float se_x,
                             float se_y) {
  struct ResolvedPart {
    const AtlasRegion *region = nullptr;
    uint32_t lut_id = 0;
    bool transparent_patch = false;
  };
  constexpr size_t kStackSlots = 256;
  constexpr size_t kStackAxes = 16;
  std::array<ResolvedPart, kStackSlots> stack_parts{};
  std::vector<ResolvedPart> heap_parts;
  const size_t cell_stride = static_cast<size_t>(width) * height;
  const size_t total_parts = static_cast<size_t>(pattern_y_count) * cell_stride;
  ResolvedPart *parts = total_parts > kStackSlots
                            ? (heap_parts.assign(total_parts, {}),
                               heap_parts.data())
                            : stack_parts.data();

  std::array<int, kStackAxes> stack_col_w{}, stack_row_h{};
  std::vector<int> heap_col_w, heap_row_h;
  auto initAxis = [](int count, auto &stack_arr, auto &heap_vec) -> int * {
    if (count > static_cast<int>(kStackAxes)) {
      heap_vec.assign(static_cast<size_t>(count), 32);
      return heap_vec.data();
    }
    std::fill(stack_arr.begin(), stack_arr.begin() + count, 32);
    return stack_arr.data();
  };
  int *col_widths = initAxis(width, stack_col_w, heap_col_w);
  int *row_heights = initAxis(height, stack_row_h, heap_row_h);

  for (const int y_pattern : y_order) {
    for (int cy = 0; cy < height; ++cy) {
      for (int cx = 0; cx < width; ++cx) {
        const size_t idx = static_cast<size_t>(y_pattern) * cell_stride +
                           static_cast<size_t>(cy) * width + cx;
        uint32_t base_id = 0, template_id = 0;
        const auto [region, lut_id] = fetchOutfitPartRegion(
            ctx, cx, cy, y_pattern, base_id, template_id);
        if (base_id == 0) {
          if (ctx.track_anim &&
              hasAnyNonZeroOutfitFrame(ctx.outfit_data, ctx.sprites,
                                       ctx.use_walking_group, cx, cy, ctx.dir,
                                       y_pattern, ctx.z_pattern,
                                       ctx.anim_frame_count)) {
            parts[idx] = {nullptr, SpriteAtlasLUT::TRANSPARENT_LUT_ID, true};
          }
          continue;
        }
        if (!region) {
          recordMissingSprite(ctx.sprite_manager, base_id, template_id,
                              ctx.missing_sprites);
          continue;
        }
        col_widths[cx] =
            std::max(col_widths[cx], static_cast<int>(region->pixel_width));
        row_heights[cy] =
            std::max(row_heights[cy], static_cast<int>(region->pixel_height));
        parts[idx] = {region, lut_id, false};
      }
    }
  }

  for (const int y_pattern : y_order) {
    float y_off = 0.0f;
    for (int cy = 0; cy < height; ++cy) {
      const float cell_se_y = se_y - y_off;
      float x_off = 0.0f;
      for (int cx = 0; cx < width; ++cx) {
        const float cell_se_x = se_x - x_off;
        const size_t idx = static_cast<size_t>(y_pattern) * cell_stride +
                           static_cast<size_t>(cy) * width + cx;
        if (const AtlasRegion *region = parts[idx].region) {
          emitOutfitPartQuad(ctx, cx, cy, y_pattern, *region, parts[idx].lut_id,
                             cell_se_x, cell_se_y, false);
        } else if (parts[idx].transparent_patch && ctx.emitter.hasTileCache()) {
          emitTransparentOutfitQuad(ctx, cx, cy, y_pattern,
                                    cell_se_x - 32.0f * ctx.scale,
                                    cell_se_y - 32.0f * ctx.scale);
        }
        x_off += static_cast<float>(col_widths[cx]) * ctx.scale;
      }
      y_off += static_cast<float>(row_heights[cy]) * ctx.scale;
    }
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
                             std::vector<uint32_t> &missing_sprites,
                             const ISelectionDataProvider *selection_provider) {
  if (!creature || !client_data_) return;
  const auto [shifted_x, shifted_y] =
      applyElevationOffset(screen_x, screen_y, size, elevation_offset);

  TileColor creature_color = ground_color;
  const Domain::Position tile_pos{static_cast<int32_t>(tile_x),
                                  static_cast<int32_t>(tile_y),
                                  static_cast<int16_t>(tile_z)};
  if (selection_provider && selection_provider->isCreatureSelected(tile_pos)) {
    creature_color.r *= 0.5f;
    creature_color.g *= 0.5f;
    creature_color.b *= 0.5f;
  }

  const Domain::Outfit outfit = client_data_->resolveCreatureDisplayOutfit(
      creature->outfit, creature->name, creature->is_npc);
  if (!Domain::hasAppearance(outfit)) {
    emitPlaceholder(shifted_x, shifted_y, size, alpha);
    return;
  }

  if (outfit.lookType == 0 && outfit.lookItem > 0) {
    if (!emitLookItemDisguise(client_data_, item_renderer_, outfit.lookItem,
                              shifted_x, shifted_y, size, tile_x, tile_y,
                              tile_z, anim_ticks, creature_color, alpha,
                              missing_sprites)) {
      emitPlaceholder(shifted_x, shifted_y, size, alpha);
    }
    return;
  }

  const IO::ClientItem *outfit_data =
      outfit.lookType > 0 ? client_data_->getOutfitData(outfit.lookType) : nullptr;
  if (!outfit_data) {
    emitPlaceholder(shifted_x, shifted_y, size, alpha);
    return;
  }

  const ResolvedCreatureFrame resolved = CreatureAnimation::resolveStandingFrame(
      *outfit_data, animate_creatures, anim_ticks.creature_ms);
  queueResolvedOutfit(outfit, outfit_data, resolved, direction, shifted_x,
                      shifted_y, size, creature_color, alpha, anim_ticks,
                      animate_creatures, false, 0, 0, 0, false, missing_sprites);
}

void CreatureRenderer::queueOutfit(
    const Domain::Outfit &outfit, uint8_t direction,
    const ResolvedCreatureFrame &frame, float screen_x, float screen_y,
    float size, const TileColor &color, float alpha, float elevation_offset,
    const AnimationTicks &anim_ticks, bool is_walking, int client_version,
    int64_t step_duration_ms, int64_t walk_elapsed_ms,
    std::vector<uint32_t> &missing_sprites, bool snap_coords) {
  if (!client_data_) return;
  const auto [shifted_x, shifted_y] =
      applyElevationOffset(screen_x, screen_y, size, elevation_offset);

  if (outfit.lookType == 0 && outfit.lookItem > 0) {
    if (!emitLookItemDisguise(client_data_, item_renderer_, outfit.lookItem,
                              shifted_x, shifted_y, size, 0, 0, 0, anim_ticks,
                              color, alpha, missing_sprites)) {
      emitPlaceholder(shifted_x, shifted_y, size, alpha);
    }
    return;
  }

  const IO::ClientItem *outfit_data =
      outfit.lookType > 0 ? client_data_->getOutfitData(outfit.lookType) : nullptr;
  if (!outfit_data) {
    emitPlaceholder(shifted_x, shifted_y, size, alpha);
    return;
  }

  const bool use_walk =
      frame.use_walking_group && !outfit_data->walk_sprite_ids.empty();
  const int safe_count = std::max<int>(1, frame.frame_count);
  const ResolvedCreatureFrame safe_frame{
      use_walk, std::clamp(frame.frame, 0, safe_count - 1), safe_count};
  queueResolvedOutfit(outfit, outfit_data, safe_frame, direction, shifted_x,
                      shifted_y, size, color, alpha, anim_ticks, true,
                      is_walking, client_version, step_duration_ms,
                      walk_elapsed_ms, true, missing_sprites, snap_coords);
}

void CreatureRenderer::queueStandingOutfit(
    const Domain::Outfit &outfit, uint8_t direction, float screen_x,
    float screen_y, float size, const TileColor &color, float alpha,
    float elevation_offset, const AnimationTicks &anim_ticks,
    bool animate_outfit, std::vector<uint32_t> &missing_sprites,
    bool snap_coords) {
  if (!client_data_ || outfit.lookType == 0) {
    return;
  }
  const IO::ClientItem *outfit_data =
      client_data_->getOutfitData(outfit.lookType);
  if (!outfit_data) {
    return;
  }
  const ResolvedCreatureFrame resolved = CreatureAnimation::resolveStandingFrame(
      *outfit_data, animate_outfit, anim_ticks.creature_ms);
  const std::vector<uint32_t> &sprites =
      selectOutfitSprites(*outfit_data, resolved.use_walking_group);
  if (sprites.empty()) {
    return;
  }
  const auto [shifted_x, shifted_y] =
      applyElevationOffset(screen_x, screen_y, size, elevation_offset);
  queueResolvedOutfit(outfit, outfit_data, resolved, direction, shifted_x,
                      shifted_y, size, color, alpha, anim_ticks, animate_outfit,
                      false, 0, 0, 0, false, missing_sprites, snap_coords);
}

void CreatureRenderer::queueResolvedOutfit(
    const Domain::Outfit &outfit, const IO::ClientItem *outfit_data,
    const ResolvedCreatureFrame &resolved, uint8_t direction, float shifted_x,
    float shifted_y, float size, const TileColor &color, float alpha,
    const AnimationTicks &anim_ticks, bool animate_creatures, bool is_walking,
    int client_version, int64_t step_duration_ms, int64_t walk_elapsed_ms,
    bool is_ingame_player, std::vector<uint32_t> &missing_sprites,
    bool snap_coords) {
  const std::vector<uint32_t> &sprites = selectOutfitSprites(*outfit_data, resolved.use_walking_group);
  if (sprites.empty()) { emitPlaceholder(shifted_x, shifted_y, size, alpha); return; }

  const int pattern_x = std::max<int>(1, resolved.use_walking_group ? outfit_data->walk_pattern_x : outfit_data->pattern_x);
  const int pattern_y_count = std::max<int>(1, resolved.use_walking_group ? outfit_data->walk_pattern_y : outfit_data->pattern_y);
  const int pattern_z_count = std::max<int>(1, resolved.use_walking_group ? outfit_data->walk_pattern_z : outfit_data->pattern_z);
  const int dir = ((static_cast<int>(direction) % pattern_x) + pattern_x) % pattern_x;

  float draw_x = shifted_x, draw_y = shifted_y;
  int z_pattern = 0;
  if (outfit.lookMount > 0 && pattern_z_count > 1) {
    if (const IO::ClientItem *mount_data = client_data_->getOutfitData(outfit.lookMount)) {
      z_pattern = 1;
      const float scale = size / TILE_SIZE;
      const float mount_ox = (mount_data->has_offset ? mount_data->offset_x : 0) * scale;
      const float mount_oy = (mount_data->has_offset ? mount_data->offset_y : 0) * scale;
      const float outfit_ox = (outfit_data->has_offset ? outfit_data->offset_x : 0) * scale;
      const float outfit_oy = (outfit_data->has_offset ? outfit_data->offset_y : 0) * scale;
      // Match OTClient Creature::internalDrawOutfit + ThingType::draw:
      //   dest -= mount.displacement; mount->draw(dest);   -> shifted - 2*mount_offset
      //   dest += outfit.displacement; outfit->draw(dest); -> shifted - mount_offset
      // Keeping mounted rider shifted (+mount_offset) relative to the mount
      // (matching UiSpriteFactory::composeOutfitFrame and SpriteGeometry).
      draw_x -= mount_ox;
      draw_y -= mount_oy;
      drawMount(outfit, mount_data, dir, animate_creatures, is_ingame_player, draw_x, draw_y,
                size, color, alpha, anim_ticks, missing_sprites, is_walking, client_version,
                step_duration_ms, walk_elapsed_ms, snap_coords);
      draw_x += outfit_ox;
      draw_y += outfit_oy;
    }
  }

  emitOutfitGrid(outfit_data, &sprites, resolved.use_walking_group, dir, resolved.frame, resolved.frame_count,
                 z_pattern, pattern_y_count, outfit.lookAddons,
                 static_cast<uint8_t>(outfit.lookHead), static_cast<uint8_t>(outfit.lookBody),
                 static_cast<uint8_t>(outfit.lookLegs), static_cast<uint8_t>(outfit.lookFeet),
                 draw_x, draw_y, size, color, alpha, missing_sprites, snap_coords);
}

void CreatureRenderer::emitOutfitGrid(
    const IO::ClientItem *outfit_data, const std::vector<uint32_t> *sprites,
    bool use_walking_group, int dir, int frame, int anim_frame_count,
    int z_pattern, int pattern_y_count, uint16_t addons, uint8_t head,
    uint8_t body, uint8_t legs, uint8_t feet, float screen_x, float screen_y,
    float size, const TileColor &color, float alpha,
    std::vector<uint32_t> &missing_sprites, bool snap_coords) {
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
  std::array<int, 32> y_order{};
  const size_t y_count =
      fillOutfitAddonOrder(*outfit_data, pattern_y_count, addons, dir, y_order);

  const OutfitGridContext ctx{
      .emitter = emitter_,
      .sprite_manager = sprite_manager_,
      .outfit_data = outfit_data,
      .sprites = sprites,
      .color = color,
      .missing_sprites = missing_sprites,
      .layers = layers,
      .dir = dir,
      .frame = frame,
      .anim_frame_count = anim_frame_count,
      .z_pattern = z_pattern,
      .head = head,
      .body = body,
      .legs = legs,
      .feet = feet,
      .scale = scale,
      .alpha = alpha,
      .use_walking_group = use_walking_group,
      .track_anim = track_anim,
      .snap_coords = snap_coords,
  };

  const float se_x = adjusted_x + 32.0f * scale;
  const float se_y = adjusted_y + 32.0f * scale;
  const std::span<const int> active_y_order(y_order.data(), y_count);
  if (width == 1 && height == 1) {
    for (const int y_pattern : active_y_order) {
      uint32_t base_id = 0, template_id = 0;
      const auto [region, lut_id] =
          fetchOutfitPartRegion(ctx, 0, 0, y_pattern, base_id, template_id);
      if (base_id == 0) {
        if (track_anim &&
            hasAnyNonZeroOutfitFrame(outfit_data, sprites, use_walking_group, 0,
                                     0, dir, y_pattern, z_pattern,
                                     anim_frame_count)) {
          emitTransparentOutfitQuad(ctx, 0, 0, y_pattern, adjusted_x,
                                    adjusted_y, se_x, se_y, true);
        }
        continue;
      }
      if (!region) {
        recordMissingSprite(sprite_manager_, base_id, template_id,
                            missing_sprites);
        continue;
      }
      emitOutfitPartQuad(ctx, 0, 0, y_pattern, *region, lut_id, se_x, se_y,
                         true, true);
    }
    return;
  }

  emitMultiCellOutfitGrid(ctx, width, height, pattern_y_count, active_y_order,
                          se_x, se_y);
}

void CreatureRenderer::drawMount(
    const Domain::Outfit &outfit, const IO::ClientItem *mount_data, int dir,
    bool animate_creatures, bool is_ingame_player, float screen_x,
    float screen_y, float size, const TileColor &color, float alpha,
    const AnimationTicks &anim_ticks, std::vector<uint32_t> &missing_sprites,
    bool is_walking, int client_version, int64_t step_duration_ms,
    int64_t walk_elapsed_ms, bool snap_coords) {
  if (!mount_data) return;
  const ResolvedCreatureFrame resolved =
      is_ingame_player
          ? CreatureAnimation::resolveWalkingFrame(
                *mount_data, is_walking, false, client_version,
                step_duration_ms, walk_elapsed_ms, anim_ticks.creature_ms)
          : CreatureAnimation::resolveStandingFrame(
                *mount_data, animate_creatures, anim_ticks.creature_ms);
  const std::vector<uint32_t> &mount_sprites = selectOutfitSprites(*mount_data, resolved.use_walking_group);
  if (mount_sprites.empty()) return;
  const int mount_pat_x = std::max<int>(1, resolved.use_walking_group ? mount_data->walk_pattern_x : mount_data->pattern_x);
  const int mount_dir = ((dir % mount_pat_x) + mount_pat_x) % mount_pat_x;
  emitOutfitGrid(mount_data, &mount_sprites, resolved.use_walking_group, mount_dir, resolved.frame, resolved.frame_count,
                 0, 1, 0, static_cast<uint8_t>(outfit.lookMountHead), static_cast<uint8_t>(outfit.lookMountBody),
                 static_cast<uint8_t>(outfit.lookMountLegs), static_cast<uint8_t>(outfit.lookMountFeet),
                 screen_x, screen_y, size, color, alpha, missing_sprites, snap_coords);
}

void CreatureRenderer::emitPlaceholder(float screen_x, float screen_y,
                                        float size, float alpha) {
  const AtlasRegion *white = sprite_manager_.getAtlasManager().getWhitePixel();
  if (!white) return;
  constexpr float kR = Config::Colors::INVALID_CREATURE_R;
  constexpr float kG = Config::Colors::INVALID_CREATURE_G;
  constexpr float kB = Config::Colors::INVALID_CREATURE_B;
  if (emitter_.hasTileCache()) {
    emitter_.emitById(screen_x, screen_y, size, size,
                      SpriteAtlasLUT::WHITE_PIXEL_LUT_ID, kR, kG, kB, alpha * 0.7f);
  } else {
    emitter_.emit(screen_x, screen_y, size, size, *white, kR, kG, kB, alpha * 0.7f);
  }
}

} // namespace Rendering
} // namespace MapEditor
