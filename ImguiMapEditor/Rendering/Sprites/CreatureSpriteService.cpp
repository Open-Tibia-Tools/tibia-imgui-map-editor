#include "CreatureSpriteService.h"
#include "Core/Config.h"
#include "Core/OutfitColors.h"
#include "IO/ISpriteSource.h"
#include "IO/SprReader.h"
#include "Rendering/Core/GpuDevice.h"
#include "Utils/ImageBlending.h"
#include "Utils/SpriteUtils.h"
#include <algorithm>
#include <numeric>

namespace MapEditor {
namespace Services {

CreatureSpriteService::CreatureSpriteService(
    std::shared_ptr<IO::ISpriteSource> sprite_source,
    Rendering::AtlasManager &atlas_manager)
    : sprite_source_(std::move(sprite_source)), atlas_manager_(atlas_manager) {}

CreatureSpriteService::CreatureSpriteService(
    std::shared_ptr<IO::SprReader> spr_reader,
    Rendering::AtlasManager &atlas_manager)
    : CreatureSpriteService(
          std::static_pointer_cast<IO::ISpriteSource>(std::move(spr_reader)),
          atlas_manager) {}

void CreatureSpriteService::setGpuDevice(Rendering::GpuDevice *device) {
  if (device_ != device) {
    clearCache();
    device_ = device;
  }
}

CreatureSpriteService::OutfitColorKey
CreatureSpriteService::makeOutfitCacheKey(uint32_t base_id,
                                          uint32_t template_id, uint8_t head,
                                          uint8_t body, uint8_t legs,
                                          uint8_t feet) noexcept {
  const uint32_t color_hash = (static_cast<uint32_t>(head) << 24) |
                              (static_cast<uint32_t>(body) << 16) |
                              (static_cast<uint32_t>(legs) << 8) |
                              static_cast<uint32_t>(feet);
  return OutfitColorKey{base_id, template_id, color_hash};
}

std::optional<IO::DecodedSprite> CreatureSpriteService::colorizeSprite(
    uint32_t base_sprite_id, uint32_t template_sprite_id, uint8_t head,
    uint8_t body, uint8_t legs, uint8_t feet) {

  if (base_sprite_id == 0 || !sprite_source_) {
    return std::nullopt;
  }

  auto base_sprite =
      Utils::SpriteUtils::loadDecodedSprite(sprite_source_.get(), base_sprite_id);
  if (!base_sprite || !base_sprite->valid()) {
    return std::nullopt;
  }

  // OutfitColorizer::colorize preserves alpha verbatim, so the base sprite's
  // 1-bit alpha mask is valid for all colorized outfit variants.
  if (alpha_mask_cache_ && !alpha_mask_cache_->hasMask(base_sprite_id)) {
    alpha_mask_cache_->storeFromRgba(base_sprite_id, base_sprite->width,
                                     base_sprite->height,
                                     base_sprite->rgba_data);
  }

  // Load and apply template if present
  if (template_sprite_id != 0 && template_sprite_id != base_sprite_id) {
    auto template_sprite = Utils::SpriteUtils::loadDecodedSprite(
        sprite_source_.get(), template_sprite_id);
    const size_t pixel_count = static_cast<size_t>(base_sprite->width) *
                               static_cast<size_t>(base_sprite->height);
    if (template_sprite && template_sprite->valid() &&
        template_sprite->rgba_data.size() >= pixel_count * 4) {
      Domain::Outfit outfit;
      outfit.lookHead = head;
      outfit.lookBody = body;
      outfit.lookLegs = legs;
      outfit.lookFeet = feet;

      Rendering::OutfitColorizer::colorize(base_sprite->rgba_data.data(),
                                           template_sprite->rgba_data.data(),
                                           pixel_count, outfit);
    }
  }

  return base_sprite;
}

Rendering::Texture *CreatureSpriteService::getColorizedOutfitSprite(
    uint32_t base_sprite_id, uint32_t template_sprite_id, uint8_t head,
    uint8_t body, uint8_t legs, uint8_t feet) {
  if (device_ == nullptr || !device_->isValid()) {
    return nullptr;
  }

  const OutfitColorKey cache_key = makeOutfitCacheKey(
      base_sprite_id, template_sprite_id, head, body, legs, feet);

  if (auto it = colorized_outfit_cache_.find(cache_key);
      it != colorized_outfit_cache_.end()) {
    if (auto lru = colorized_tex_lru_map_.find(cache_key);
        lru != colorized_tex_lru_map_.end()) {
      colorized_tex_lru_.splice(colorized_tex_lru_.begin(), colorized_tex_lru_,
                                lru->second);
    }
    return it->second.get();
  }

  auto colorized = colorizeSprite(base_sprite_id, template_sprite_id, head,
                                  body, legs, feet);
  if (!colorized || !colorized->valid()) {
    return nullptr;
  }

  auto texture = std::make_unique<Rendering::Texture>();
  if (!texture->create(*device_, colorized->width, colorized->height,
                       colorized->rgba_data.data())) {
    return nullptr;
  }
  Rendering::Texture *ptr = texture.get();
  colorized_tex_lru_.push_front(cache_key);
  colorized_tex_lru_map_[cache_key] = colorized_tex_lru_.begin();
  colorized_outfit_cache_[cache_key] = std::move(texture);
  while (colorized_outfit_cache_.size() > MAX_COLORIZED_TEXTURE_CACHE_SIZE &&
         !colorized_tex_lru_.empty()) {
    const OutfitColorKey oldest = colorized_tex_lru_.back();
    colorized_tex_lru_.pop_back();
    colorized_tex_lru_map_.erase(oldest);
    colorized_outfit_cache_.erase(oldest);
  }
  return ptr;
}

const Rendering::AtlasRegion *CreatureSpriteService::getColorizedOutfitRegion(
    uint32_t base_sprite_id, uint32_t template_sprite_id, uint8_t head,
    uint8_t body, uint8_t legs, uint8_t feet) {
  return getColorizedOutfitRegionWithId(base_sprite_id, template_sprite_id,
                                        head, body, legs, feet)
      .first;
}

std::pair<const Rendering::AtlasRegion *, uint32_t>
CreatureSpriteService::getColorizedOutfitRegionWithId(
    uint32_t base_sprite_id, uint32_t template_sprite_id, uint8_t head,
    uint8_t body, uint8_t legs, uint8_t feet) {
  if (!atlas_manager_.isInitialized()) {
    return {nullptr, 0u};
  }
  const OutfitColorKey cache_key = makeOutfitCacheKey(
      base_sprite_id, template_sprite_id, head, body, legs, feet);

  if (auto it = colorized_outfit_region_cache_.find(cache_key);
      it != colorized_outfit_region_cache_.end()) {
    if (auto lru = colorized_region_lru_map_.find(cache_key);
        lru != colorized_region_lru_map_.end()) {
      colorized_region_lru_.splice(colorized_region_lru_.begin(),
                                   colorized_region_lru_, lru->second);
    }
    return {it->second.region, it->second.lut_sprite_id};
  }

  auto colorized = colorizeSprite(base_sprite_id, template_sprite_id, head,
                                  body, legs, feet);
  if (!colorized || !colorized->valid()) {
    return {nullptr, 0u};
  }

  constexpr uint32_t kMaxSlots =
      Rendering::SpriteAtlasLUT::COLORIZED_OUTFIT_LUT_LIMIT -
      Rendering::SpriteAtlasLUT::COLORIZED_OUTFIT_LUT_BASE;
  uint32_t atlas_sprite_id = 0;
  bool recycled = false;
  if (!recycled_lut_ids_.empty()) {
    atlas_sprite_id = recycled_lut_ids_.back();
    recycled_lut_ids_.pop_back();
    recycled = true;
  } else if (next_colorized_id_ < kMaxSlots) {
    atlas_sprite_id =
        Rendering::SpriteAtlasLUT::COLORIZED_OUTFIT_LUT_BASE +
        next_colorized_id_++;
  } else if (!colorized_region_lru_.empty()) {
    const OutfitColorKey oldest = colorized_region_lru_.back();
    colorized_region_lru_.pop_back();
    colorized_region_lru_map_.erase(oldest);
    if (auto old_it = colorized_outfit_region_cache_.find(oldest);
        old_it != colorized_outfit_region_cache_.end()) {
      atlas_sprite_id = old_it->second.lut_sprite_id;
      colorized_outfit_region_cache_.erase(old_it);
      recycled = true;
    }
  } else {
    return {nullptr, 0u};
  }

  if (atlas_sprite_id == 0) {
    return {nullptr, 0u};
  }
  if (recycled) {
    atlas_manager_.evictSprite(atlas_sprite_id);
  }

  const Rendering::AtlasRegion *region = atlas_manager_.addSprite(
      atlas_sprite_id, colorized->rgba_data.data(), colorized->width,
      colorized->height, active_copy_pass_);
  if (region) {
    if (sprite_lut_ && sprite_lut_->isInitialized()) {
      sprite_lut_->update(atlas_sprite_id, *region, active_copy_pass_);
    }
    colorized_region_lru_.push_front(cache_key);
    colorized_region_lru_map_[cache_key] = colorized_region_lru_.begin();
    colorized_outfit_region_cache_[cache_key] =
        CachedOutfitRegion{region, atlas_sprite_id};
    return {region, atlas_sprite_id};
  }
  recycled_lut_ids_.push_back(atlas_sprite_id);
  return {nullptr, 0u};
}

Rendering::Texture *CreatureSpriteService::getCompositedCreatureTexture(
    const IO::ClientItem *outfit_data, uint8_t head, uint8_t body, uint8_t legs,
    uint8_t feet) {
  if (device_ == nullptr || !device_->isValid() || !outfit_data ||
      outfit_data->sprite_ids.empty() || !sprite_source_) {
    return nullptr;
  }

  // Full 8-bit color hash (supports all Tibia colors 0..132 without bit overlap)
  uint64_t cache_key = 14695981039346656037ULL;
  auto mix = [&](uint32_t v) {
    cache_key ^= v;
    cache_key *= 1099511628211ULL;
  };
  mix(outfit_data->id);
  mix((static_cast<uint32_t>(head) << 24) |
      (static_cast<uint32_t>(body) << 16) |
      (static_cast<uint32_t>(legs) << 8) | static_cast<uint32_t>(feet));

  auto it = composited_creature_cache_.find(cache_key);
  if (it != composited_creature_cache_.end()) {
    // LRU: Move accessed entry to front using splice (avoids reallocation)
    auto lru_it = composited_lru_map_.find(cache_key);
    composited_lru_order_.splice(composited_lru_order_.begin(),
                                 composited_lru_order_, lru_it->second);
    return it->second.get();
  }

  const int width = std::max<int>(1, outfit_data->width);
  const int height = std::max<int>(1, outfit_data->height);
  const int layers = std::max<int>(1, outfit_data->layers);
  const int pattern_x = std::max<int>(1, outfit_data->pattern_x);

  // Direction 2 = south facing
  const int dir = 2 % pattern_x;
  const int addon = 0, mount = 0, frame = 0;

  struct CreaturePart {
    int w = 0;
    int h = 0;
    IO::DecodedSprite spr;
  };
  std::vector<CreaturePart> parts;
  parts.reserve(static_cast<size_t>(width) * height);
  std::vector<int> col_widths(static_cast<size_t>(width), 32);
  std::vector<int> row_heights(static_cast<size_t>(height), 32);

  for (int h = 0; h < height; ++h) {
    for (int w = 0; w < width; ++w) {
      const uint32_t base_idx = Utils::SpriteUtils::getSpriteIndex(
          outfit_data, w, h, 0, dir, addon, mount, frame);
      if (base_idx >= outfit_data->sprite_ids.size()) {
        continue;
      }

      const uint32_t base_sprite_id = outfit_data->sprite_ids[base_idx];
      if (base_sprite_id == 0) {
        continue;
      }

      uint32_t template_sprite_id = 0;
      if (layers >= 2) {
        const uint32_t template_idx = Utils::SpriteUtils::getSpriteIndex(
            outfit_data, w, h, 1, dir, addon, mount, frame);
        if (template_idx < outfit_data->sprite_ids.size()) {
          template_sprite_id = outfit_data->sprite_ids[template_idx];
        }
      }

      auto tile = colorizeSprite(base_sprite_id, template_sprite_id, head,
                                 body, legs, feet);
      if (!tile || !tile->valid()) {
        continue;
      }

      col_widths[static_cast<size_t>(w)] = std::max(
          col_widths[static_cast<size_t>(w)], static_cast<int>(tile->width));
      row_heights[static_cast<size_t>(h)] = std::max(
          row_heights[static_cast<size_t>(h)], static_cast<int>(tile->height));
      parts.push_back(CreaturePart{w, h, std::move(*tile)});
    }
  }

  if (parts.empty()) {
    return nullptr;
  }

  const int total_w = std::accumulate(col_widths.begin(), col_widths.end(), 0);
  const int total_h = std::accumulate(row_heights.begin(), row_heights.end(), 0);
  if (total_w <= 0 || total_h <= 0) {
    return nullptr;
  }

  // Transparent background (no opaque #303030 box)
  std::vector<uint8_t> composite_rgba(
      static_cast<size_t>(total_w) * static_cast<size_t>(total_h) * 4, 0);

  std::vector<int> col_offsets(static_cast<size_t>(width), 0);
  int accum_x = total_w;
  for (int w = 0; w < width; ++w) {
    accum_x -= col_widths[static_cast<size_t>(w)];
    col_offsets[static_cast<size_t>(w)] = accum_x;
  }

  std::vector<int> row_offsets(static_cast<size_t>(height), 0);
  int accum_y = total_h;
  for (int h = 0; h < height; ++h) {
    accum_y -= row_heights[static_cast<size_t>(h)];
    row_offsets[static_cast<size_t>(h)] = accum_y;
  }

  for (const auto &part : parts) {
    const int dest_x = col_offsets[static_cast<size_t>(part.w)] +
                       (col_widths[static_cast<size_t>(part.w)] -
                        static_cast<int>(part.spr.width));
    const int dest_y = row_offsets[static_cast<size_t>(part.h)] +
                       (row_heights[static_cast<size_t>(part.h)] -
                        static_cast<int>(part.spr.height));

    Utils::ImageBlending::blendSpriteTile(
        part.spr.rgba_data.data(), part.spr.width, part.spr.height,
        composite_rgba.data(), total_w, dest_x, dest_y, total_h);
  }

  auto texture = std::make_unique<Rendering::Texture>();
  if (!texture->create(*device_, static_cast<uint32_t>(total_w),
                       static_cast<uint32_t>(total_h),
                       composite_rgba.data())) {
    return nullptr;
  }
  Rendering::Texture *result = texture.get();
  composited_creature_cache_[cache_key] = std::move(texture);

  // LRU: Add new entry to front
  composited_lru_order_.push_front(cache_key);
  composited_lru_map_[cache_key] = composited_lru_order_.begin();

  // LRU: Evict oldest entries if cache exceeds limit
  while (composited_creature_cache_.size() > MAX_COMPOSITED_CACHE_SIZE) {
    uint64_t oldest_key = composited_lru_order_.back();
    composited_lru_order_.pop_back();
    composited_lru_map_.erase(oldest_key);
    composited_creature_cache_.erase(oldest_key);
  }

  return result;
}

void CreatureSpriteService::clearCache() {
  if (atlas_manager_.isInitialized()) {
    for (const auto &[key, cached] : colorized_outfit_region_cache_) {
      atlas_manager_.evictSprite(cached.lut_sprite_id);
    }
    for (const uint32_t recycled_id : recycled_lut_ids_) {
      atlas_manager_.evictSprite(recycled_id);
    }
  }
  colorized_outfit_cache_.clear();
  colorized_tex_lru_.clear();
  colorized_tex_lru_map_.clear();
  colorized_outfit_region_cache_.clear();
  colorized_region_lru_.clear();
  colorized_region_lru_map_.clear();
  recycled_lut_ids_.clear();
  next_colorized_id_ = 0;
  composited_creature_cache_.clear();
  composited_lru_order_.clear();
  composited_lru_map_.clear();
}

size_t CreatureSpriteService::getCacheSize() const {
  return colorized_outfit_cache_.size() +
         colorized_outfit_region_cache_.size() +
         composited_creature_cache_.size();
}

} // namespace Services
} // namespace MapEditor
