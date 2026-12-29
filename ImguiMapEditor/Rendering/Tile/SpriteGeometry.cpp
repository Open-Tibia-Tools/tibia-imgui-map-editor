#include "Rendering/Tile/SpriteGeometry.h"
#include "Domain/PatternCalculator.h"
#include "Domain/SubtypePattern.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/ClientDataService.h"
#include "Services/Visual/SpriteUtils.h"
#include <algorithm>
#include <array>
#include <cstddef>

namespace MapEditor::Rendering {

namespace {

constexpr size_t kStackSlots = 256u;
constexpr size_t kStackAxes = 16u;

struct ResolvedSlot {
  uint32_t sprite_id = 0;
  uint16_t pw = 32;
  uint16_t ph = 32;
};

int *initAxisBuffer(int count, std::array<int, kStackAxes> &stack_arr,
                    std::vector<int> &heap_vec) {
  if (count > static_cast<int>(kStackAxes)) {
    heap_vec.assign(static_cast<size_t>(count), 32);
    return heap_vec.data();
  }
  std::fill(stack_arr.begin(), stack_arr.begin() + count, 32);
  return stack_arr.data();
}

ResolvedSlot *acquireSlotBuffer(size_t total_slots,
                                std::array<ResolvedSlot, kStackSlots> &stack_buf,
                                std::vector<ResolvedSlot> &heap_buf) {
  if (total_slots > kStackSlots) {
    heap_buf.assign(total_slots, ResolvedSlot{});
    return heap_buf.data();
  }
  return stack_buf.data();
}

void emitSeAnchoredGrid(const ResolvedSlot *slots, int width, int height,
                        int inner_count, const int *col_widths,
                        const int *row_heights, float se_x, float se_y,
                        float scale, bool include_empty_slots,
                        std::vector<SpritePartRect> &out_parts) {
  float y_off = 0.0f;
  for (int cy = 0; cy < height; ++cy) {
    const float cell_se_y = se_y - y_off;
    float x_off = 0.0f;
    for (int cx = 0; cx < width; ++cx) {
      const float cell_se_x = se_x - x_off;
      const size_t base = (static_cast<size_t>(cy) * width + cx) * inner_count;
      const uint16_t cell_idx = static_cast<uint16_t>(cy * width + cx);
      for (int k = 0; k < inner_count; ++k) {
        const ResolvedSlot &slot = slots[base + k];
        if (slot.sprite_id > 0) {
          const float qw = static_cast<float>(slot.pw) * scale;
          const float qh = static_cast<float>(slot.ph) * scale;
          out_parts.push_back({slot.sprite_id, cell_se_x - qw, cell_se_y - qh,
                               qw, qh, slot.pw, slot.ph,
                               static_cast<uint16_t>(k), cell_idx});
        } else if (include_empty_slots) {
          const float qw = Config::Rendering::TILE_SIZE * scale;
          const float qh = Config::Rendering::TILE_SIZE * scale;
          out_parts.push_back({0u, cell_se_x - qw, cell_se_y - qh, qw, qh,
                               32u, 32u, static_cast<uint16_t>(k), cell_idx});
        }
      }
      x_off += static_cast<float>(col_widths[cx]) * scale;
    }
    y_off += static_cast<float>(row_heights[cy]) * scale;
  }
}

void appendItemMultiSpriteGrid(const Domain::ItemType &item_type,
                               float adjusted_x, float adjusted_y, float scale,
                               size_t pattern_offset, uint32_t sprite_id_offset,
                               bool include_empty_slots,
                               const SpriteDimensionsResolver &dims,
                               std::vector<SpritePartRect> &out_parts) {
  const int width = std::max<int>(1, item_type.width);
  const int height = std::max<int>(1, item_type.height);
  const int layers = std::max<int>(1, item_type.layers);
  const auto &sprite_ids = item_type.sprite_ids;
  const size_t num_sprites = sprite_ids.size();
  if (num_sprites == 0) return;

  const float se_x = adjusted_x + Config::Rendering::TILE_SIZE * scale;
  const float se_y = adjusted_y + Config::Rendering::TILE_SIZE * scale;

  if (num_sprites == 1) {
    uint32_t sid = sprite_ids[0];
    if (sid > 0 && sprite_id_offset > 0) sid += sprite_id_offset;
    if (sid == 0) return;
    const auto [pw, ph] = dims.resolve(sid);
    const float cw = static_cast<float>(std::max<int>(32, pw)) * scale;
    const float ch = static_cast<float>(std::max<int>(32, ph)) * scale;
    const float qw = static_cast<float>(pw) * scale;
    const float qh = static_cast<float>(ph) * scale;
    for (int cy = 0; cy < height; ++cy) {
      const float dy = (se_y - static_cast<float>(cy) * ch) - qh;
      for (int cx = 0; cx < width; ++cx) {
        const float dx = (se_x - static_cast<float>(cx) * cw) - qw;
        out_parts.push_back({sid, dx, dy, qw, qh, pw, ph, 0u,
                             static_cast<uint16_t>(cy * width + cx)});
      }
    }
    return;
  }

  std::array<ResolvedSlot, kStackSlots> stack_slots{};
  std::vector<ResolvedSlot> heap_slots;
  const size_t total_slots = static_cast<size_t>(width) * height * layers;
  ResolvedSlot *slots = acquireSlotBuffer(total_slots, stack_slots, heap_slots);

  std::array<int, kStackAxes> stack_col_w{}, stack_row_h{};
  std::vector<int> heap_col_w, heap_row_h;
  int *col_widths = initAxisBuffer(width, stack_col_w, heap_col_w);
  int *row_heights = initAxisBuffer(height, stack_row_h, heap_row_h);

  for (int cy = 0; cy < height; ++cy) {
    for (int cx = 0; cx < width; ++cx) {
      for (int layer = 0; layer < layers; ++layer) {
        size_t sidx =
            ((pattern_offset + static_cast<size_t>(layer)) * height + cy) *
                width +
            cx;
        if (sidx >= num_sprites) sidx %= num_sprites;
        uint32_t sid = sprite_ids[sidx];
        if (sid > 0 && sprite_id_offset > 0) sid += sprite_id_offset;
        const size_t slot_idx =
            (static_cast<size_t>(cy) * width + cx) * layers + layer;
        if (sid > 0) {
          const auto [pw, ph] = dims.resolve(sid);
          slots[slot_idx] = ResolvedSlot{sid, pw, ph};
          col_widths[cx] = std::max<int>(col_widths[cx], pw);
          row_heights[cy] = std::max<int>(row_heights[cy], ph);
        } else {
          slots[slot_idx] = ResolvedSlot{};
        }
      }
    }
  }

  emitSeAnchoredGrid(slots, width, height, layers, col_widths, row_heights,
                     se_x, se_y, scale, include_empty_slots, out_parts);
}

void appendOutfitGridParts(const IO::ClientItem &outfit_data,
                           const std::vector<uint32_t> &sprites,
                           bool use_walking_group, int dir, int frame,
                           int z_pattern, int pattern_y_count, uint16_t addons,
                           float screen_x, float screen_y, float scale,
                           const SpriteDimensionsResolver &dims,
                           std::vector<SpritePartRect> &out_parts) {
  const int width = std::max<int>(
      1, use_walking_group ? outfit_data.walk_width : outfit_data.width);
  const int height = std::max<int>(
      1, use_walking_group ? outfit_data.walk_height : outfit_data.height);
  const float adjusted_x =
      screen_x - (outfit_data.has_offset ? outfit_data.offset_x : 0) * scale;
  const float adjusted_y =
      screen_y - (outfit_data.has_offset ? outfit_data.offset_y : 0) * scale;
  const float se_x = adjusted_x + Config::Rendering::TILE_SIZE * scale;
  const float se_y = adjusted_y + Config::Rendering::TILE_SIZE * scale;

  std::array<int, 32> y_order{};
  const size_t y_count =
      fillOutfitAddonOrder(outfit_data, pattern_y_count, addons, dir, y_order);

  auto fetchBaseId = [&](int cx, int cy, int yp) -> uint32_t {
    const uint32_t idx = Services::Visual::SpriteUtils::getOutfitSpriteIndex(
        &outfit_data, use_walking_group, cx, cy, 0, dir, yp, z_pattern, frame);
    return (idx < sprites.size()) ? sprites[idx] : 0u;
  };

  if (width == 1 && height == 1) {
    for (size_t i = 0; i < y_count; ++i) {
      const uint32_t base_id = fetchBaseId(0, 0, y_order[i]);
      if (base_id == 0) continue;
      const auto [pw, ph] = dims.resolve(base_id);
      const float qw = static_cast<float>(pw) * scale;
      const float qh = static_cast<float>(ph) * scale;
      const float dx = se_x - std::max(qw, Config::Rendering::TILE_SIZE * scale);
      const float dy = se_y - std::max(qh, Config::Rendering::TILE_SIZE * scale);
      out_parts.push_back({base_id, dx, dy, qw, qh, pw, ph});
    }
    return;
  }

  std::array<ResolvedSlot, kStackSlots> stack_parts{};
  std::vector<ResolvedSlot> heap_parts;
  const int capped_pat_y = std::min(pattern_y_count, 32);
  const size_t cell_stride = static_cast<size_t>(width) * height;
  ResolvedSlot *parts = acquireSlotBuffer(
      static_cast<size_t>(capped_pat_y) * cell_stride, stack_parts, heap_parts);

  std::array<int, kStackAxes> stack_col_w{}, stack_row_h{};
  std::vector<int> heap_col_w, heap_row_h;
  int *col_widths = initAxisBuffer(width, stack_col_w, heap_col_w);
  int *row_heights = initAxisBuffer(height, stack_row_h, heap_row_h);

  for (size_t i = 0; i < y_count; ++i) {
    const int yp = y_order[i];
    for (int cy = 0; cy < height; ++cy) {
      for (int cx = 0; cx < width; ++cx) {
        const size_t idx = static_cast<size_t>(yp) * cell_stride +
                           static_cast<size_t>(cy) * width + cx;
        const uint32_t base_id = fetchBaseId(cx, cy, yp);
        if (base_id == 0) {
          parts[idx] = ResolvedSlot{};
          continue;
        }
        const auto [pw, ph] = dims.resolve(base_id);
        col_widths[cx] = std::max<int>(col_widths[cx], pw);
        row_heights[cy] = std::max<int>(row_heights[cy], ph);
        parts[idx] = ResolvedSlot{base_id, pw, ph};
      }
    }
  }

  for (size_t i = 0; i < y_count; ++i) {
    emitSeAnchoredGrid(parts + static_cast<size_t>(y_order[i]) * cell_stride,
                       width, height, 1, col_widths, row_heights, se_x, se_y,
                       scale, false, out_parts);
  }
}

} // namespace

SpriteDimensionsResolver SpriteDimensionsResolver::fromSpriteManager(
    const Services::SpriteManager *sprite_manager) noexcept {
  return {[](uint32_t id, const void *ud) -> std::pair<uint16_t, uint16_t> {
            const auto *m = static_cast<const Services::SpriteManager *>(ud);
            return m ? m->getSpriteDimensions(id)
                     : std::pair<uint16_t, uint16_t>{32u, 32u};
          },
          sprite_manager};
}

SpriteDimensionsResolver SpriteDimensionsResolver::fromAlphaMaskCache(
    const SpriteAlphaMaskCache *mask_cache) noexcept {
  return {[](uint32_t id, const void *ud) -> std::pair<uint16_t, uint16_t> {
            const auto *c = static_cast<const SpriteAlphaMaskCache *>(ud);
            if (!c) return {32u, 32u};
            const auto [w, h] = c->getDimensions(id);
            return (w > 0 && h > 0) ? std::pair<uint16_t, uint16_t>{w, h}
                                    : std::pair<uint16_t, uint16_t>{32u, 32u};
          },
          mask_cache};
}

SpriteDimensionsResolver SpriteDimensionsResolver::fromSpriteSource(
    const IO::ISpriteSource *sprite_source) noexcept {
  return {[](uint32_t id, const void *ud) -> std::pair<uint16_t, uint16_t> {
            const auto *s = static_cast<const IO::ISpriteSource *>(ud);
            return s ? s->getSpriteDimensions(id)
                     : std::pair<uint16_t, uint16_t>{32u, 32u};
          },
          sprite_source};
}

bool shouldReverseOutfitAddons(const IO::DatItemFragment &data,
                               int dir) noexcept {
  switch (dir & 3) {
  case 0: return data.reverse_addons_north;
  case 1: return data.reverse_addons_east;
  case 2: return data.reverse_addons_south;
  case 3: return data.reverse_addons_west;
  }
  return false;
}

const std::vector<uint32_t> &
selectOutfitSprites(const IO::ClientItem &data,
                    bool use_walking_group) noexcept {
  if (use_walking_group && !data.walk_sprite_ids.empty()) {
    return data.walk_sprite_ids;
  }
  if (data.has_frame_groups && !data.idle_sprite_ids.empty()) {
    return data.idle_sprite_ids;
  }
  return data.sprite_ids;
}

size_t fillOutfitAddonOrder(const IO::ClientItem &data, int pattern_y_count,
                            uint16_t addons, int dir,
                            std::array<int, 32> &out_order) noexcept {
  size_t count = 0;
  out_order[count++] = 0;
  const int capped = std::min(pattern_y_count, 32);
  for (int yp = 1; yp < capped; ++yp) {
    if ((addons & (1u << (yp - 1))) != 0) {
      out_order[count++] = yp;
    }
  }
  if (count > 2 && shouldReverseOutfitAddons(data, dir)) {
    std::reverse(out_order.begin() + 1,
                 out_order.begin() + static_cast<ptrdiff_t>(count));
  }
  return count;
}

void computeItemPartRects(const Domain::ItemType &item_type,
                          const ItemPartGeometryParams &params,
                          const SpriteDimensionsResolver &dims,
                          std::vector<SpritePartRect> &out_parts) {
  out_parts.clear();
  if (item_type.sprite_ids.empty()) return;

  const float scale = std::max(0.0f, params.scale);
  const float clamped_elev = std::clamp(
      params.elevation * scale, 0.0f, Config::Rendering::MAX_TILE_ELEVATION * scale);
  float adjusted_x = params.origin_x - clamped_elev -
                     static_cast<float>(item_type.draw_offset_x) * scale;
  float adjusted_y = params.origin_y - clamped_elev -
                     static_cast<float>(item_type.draw_offset_y) * scale;

  const int pat_x = std::max<int>(1, item_type.pattern_x);
  const int pat_y = std::max<int>(1, item_type.pattern_y);
  const int pat_z = std::max<int>(1, item_type.pattern_z);
  const int frames = std::max<int>(1, item_type.frames);
  const bool has_patterns = (pat_x > 1 || pat_y > 1 || pat_z > 1);
  const bool animate =
      params.show_animations && !LODPolicy::isLodActive(params.zoom) &&
      params.zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const int64_t effective_ms = animate ? params.anim_global_ms : 0;

  Domain::MapPatternContext pctx{
      .tile_x = params.tile_x,
      .tile_y = params.tile_y,
      .tile_z = params.tile_z,
      .subtype = params.subtype,
      .has_subtype = params.has_subtype,
      .hook_south = params.hook_south,
      .hook_east = params.hook_east,
      .fluid_mapping = params.fluid_mapping,
  };

  if (item_type.width <= 1 && item_type.height <= 1 && item_type.layers <= 1) {
    uint32_t sprite_id = 0;
    const size_t num_sprites = item_type.sprite_ids.size();
    if (params.has_subtype && item_type.isStackable() && pat_x == 1 &&
        pat_y == 1 && pat_z == 1 && frames <= 1 && num_sprites > 1) {
      const size_t idx = Domain::stackableCountToIndex(params.subtype);
      sprite_id = item_type.sprite_ids[std::min(idx, num_sprites - 1u)];
    } else if (!has_patterns && frames <= 1) {
      sprite_id = item_type.sprite_ids[0];
    } else {
      const Domain::PatternCoord pat = Domain::calculateMapPattern(item_type, pctx);
      const int frame =
          (frames > 1)
              ? ItemAnimation::getPhase(item_type, effective_ms, params.tile_x,
                                        params.tile_y, params.tile_z)
              : 0;
      size_t sidx = static_cast<size_t>(
          (((frame % frames) * pat_z + pat.z) * pat_y + pat.y) * pat_x + pat.x);
      if (sidx >= num_sprites) sidx %= num_sprites;
      sprite_id = item_type.sprite_ids[sidx];
    }

    if (sprite_id > 0 && params.sprite_id_offset > 0) {
      sprite_id += params.sprite_id_offset;
    }
    if (sprite_id > 0) {
      const auto [pw, ph] = dims.resolve(sprite_id);
      const float dx =
          adjusted_x - static_cast<float>(std::max<int>(0, pw - 32)) * scale;
      const float dy =
          adjusted_y - static_cast<float>(std::max<int>(0, ph - 32)) * scale;
      out_parts.push_back({sprite_id, dx, dy, static_cast<float>(pw) * scale,
                           static_cast<float>(ph) * scale, pw, ph});
    }
    return;
  }

  const int layers = std::max<int>(1, item_type.layers);
  const Domain::PatternCoord pat = Domain::calculateMapPattern(item_type, pctx);
  const int frame =
      (frames > 1)
          ? ItemAnimation::getPhase(item_type, effective_ms, params.tile_x,
                                    params.tile_y, params.tile_z)
          : 0;
  const size_t pattern_offset = static_cast<size_t>(
      ((((frame % frames) * pat_z + pat.z) * pat_y + pat.y) * pat_x + pat.x) *
      layers);
  appendItemMultiSpriteGrid(item_type, adjusted_x, adjusted_y, scale,
                            pattern_offset, params.sprite_id_offset,
                            params.include_empty_slots, dims, out_parts);
}

bool computeOutfitPartRects(const Domain::Outfit &outfit,
                            const IO::ClientItem *outfit_data,
                            const IO::ClientItem *mount_data,
                            const CreaturePartGeometryParams &params,
                            const SpriteDimensionsResolver &dims,
                            std::vector<SpritePartRect> &out_parts) {
  out_parts.clear();
  if (!outfit_data) return false;

  const float scale = std::max(0.0f, params.scale);
  const float clamped_elev = std::clamp(
      params.elevation * scale, 0.0f, Config::Rendering::MAX_TILE_ELEVATION * scale);
  float draw_x = params.origin_x - clamped_elev;
  float draw_y = params.origin_y - clamped_elev;

  const bool animate =
      params.show_animations && !LODPolicy::isLodActive(params.zoom) &&
      params.zoom >= Config::Rendering::ANIMATION_ZOOM_THRESHOLD;
  const ResolvedCreatureFrame resolved = CreatureAnimation::resolveStandingFrame(
      *outfit_data, animate, params.anim_creature_ms);
  const auto &sprites =
      selectOutfitSprites(*outfit_data, resolved.use_walking_group);
  if (sprites.empty()) return false;

  const int pat_x = std::max<int>(
      1, resolved.use_walking_group ? outfit_data->walk_pattern_x
                                    : outfit_data->pattern_x);
  const int pat_y = std::max<int>(
      1, resolved.use_walking_group ? outfit_data->walk_pattern_y
                                    : outfit_data->pattern_y);
  const int dir = ((static_cast<int>(params.direction) % pat_x) + pat_x) % pat_x;

  int z_pattern = 0;
  if (outfit.lookMount > 0 && outfit_data->pattern_z > 1 && mount_data) {
    z_pattern = 1;
    const float mount_ox = (mount_data->has_offset ? mount_data->offset_x : 0) * scale;
    const float mount_oy = (mount_data->has_offset ? mount_data->offset_y : 0) * scale;
    const float outfit_ox = (outfit_data->has_offset ? outfit_data->offset_x : 0) * scale;
    const float outfit_oy = (outfit_data->has_offset ? outfit_data->offset_y : 0) * scale;
    // Match CreatureRenderer / OTClient mount offset parity:
    // mount draws at (draw - mount_offset) - mount_offset; rider draws at
    // (draw - mount_offset + outfit_offset) - outfit_offset = draw - mount_offset.
    draw_x -= mount_ox;
    draw_y -= mount_oy;
    const ResolvedCreatureFrame mres = CreatureAnimation::resolveStandingFrame(
        *mount_data, animate, params.anim_creature_ms);
    const auto &msprites = selectOutfitSprites(*mount_data, mres.use_walking_group);
    if (!msprites.empty()) {
      const int mpx = std::max<int>(
          1, mres.use_walking_group ? mount_data->walk_pattern_x
                                    : mount_data->pattern_x);
      const int mdir = ((dir % mpx) + mpx) % mpx;
      appendOutfitGridParts(*mount_data, msprites, mres.use_walking_group, mdir,
                            mres.frame, 0, 1, 0, draw_x, draw_y, scale, dims,
                            out_parts);
    }
    draw_x += outfit_ox;
    draw_y += outfit_oy;
  }

  appendOutfitGridParts(*outfit_data, sprites, resolved.use_walking_group, dir,
                        resolved.frame, z_pattern, pat_y, outfit.lookAddons,
                        draw_x, draw_y, scale, dims, out_parts);
  return true;
}

bool computeCreaturePartRects(const Domain::Creature &creature,
                              const CreaturePartGeometryParams &params,
                              const Services::ClientDataService *client_data,
                              const SpriteDimensionsResolver &dims,
                              std::vector<SpritePartRect> &out_parts) {
  out_parts.clear();
  if (!client_data) return false;

  const Domain::Outfit outfit = client_data->resolveCreatureDisplayOutfit(
      creature.outfit, creature.name, creature.is_npc);
  if (!Domain::hasAppearance(outfit)) {
    return false;
  }

  if (outfit.lookType == 0 && outfit.lookItem > 0) {
    const Domain::ItemType *item_type =
        client_data->resolveItemTypeByLookId(outfit.lookItem);
    if (!item_type || item_type->sprite_ids.empty()) return false;

    ItemPartGeometryParams ip{params.tile_x, params.tile_y, params.tile_z,
                              params.elevation, false, 0, false, false,
                              params.anim_global_ms, params.show_item_animations,
                              params.zoom, 0, params.origin_x, params.origin_y,
                              params.scale, params.fluid_mapping};
    computeItemPartRects(*item_type, ip, dims, out_parts);
    return true;
  }

  const IO::ClientItem *outfit_data =
      outfit.lookType > 0 ? client_data->getOutfitData(outfit.lookType) : nullptr;
  if (!outfit_data) return false;

  const IO::ClientItem *mount_data =
      outfit.lookMount > 0 ? client_data->getOutfitData(outfit.lookMount) : nullptr;
  CreaturePartGeometryParams resolved_params = params;
  resolved_params.direction = static_cast<uint8_t>(creature.direction);
  return computeOutfitPartRects(outfit, outfit_data, mount_data,
                                resolved_params, dims, out_parts);
}

} // namespace MapEditor::Rendering
