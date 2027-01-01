#include "CreatureSpriteService.h"
#include "Core/OutfitColors.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Core/GpuDevice.h"
#include "Services/Visual/SpriteUtils.h"
#include <utility>

namespace MapEditor {
namespace Services {

CreatureSpriteService::CreatureSpriteService(
    std::shared_ptr<IO::ISpriteSource> sprite_source,
    Rendering::AtlasManager &atlas_manager)
    : sprite_source_(std::move(sprite_source)), atlas_manager_(atlas_manager) {}

void CreatureSpriteService::setGpuDevice(Rendering::GpuDevice *device) {
  if (device_ != device) {
    clearCache();
    upload_stager_.shutdown();
    copy_pass_batch_active_ = false;
    device_ = device;
  }
}

void CreatureSpriteService::beginCopyPassBatch() {
  if (copy_pass_batch_active_ || device_ == nullptr || !device_->isValid()) {
    return;
  }
  if (!upload_stager_.isInitialized() &&
      !upload_stager_.initialize(device_->handle())) {
    return;
  }
  copy_pass_batch_active_ = upload_stager_.beginBatch(true);
}

void CreatureSpriteService::flushCopyPassBatch(SDL_GPUCopyPass *copy_pass) {
  if (!copy_pass_batch_active_) {
    return;
  }
  upload_stager_.flush(copy_pass);
  copy_pass_batch_active_ = false;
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

  auto base_sprite = Visual::SpriteUtils::loadDecodedSprite(
      sprite_source_.get(), base_sprite_id);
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
    auto template_sprite = Visual::SpriteUtils::loadDecodedSprite(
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
    if (auto evict_it = colorized_outfit_cache_.find(oldest);
        evict_it != colorized_outfit_cache_.end()) {
      if (evict_it->second) {
        device_->deferReleaseTexture(evict_it->second->releaseGpuHandle());
      }
      colorized_outfit_cache_.erase(evict_it);
    }
  }
  return ptr;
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

  const bool use_batch =
      copy_pass_batch_active_ && active_copy_pass_ != nullptr;
  const Rendering::AtlasRegion *region =
      use_batch
          ? atlas_manager_.addSpriteFromStager(
                atlas_sprite_id, upload_stager_, colorized->rgba_data.data(),
                colorized->width, colorized->height, active_copy_pass_)
          : atlas_manager_.addSprite(atlas_sprite_id,
                                     colorized->rgba_data.data(),
                                     colorized->width, colorized->height,
                                     active_copy_pass_);
  if (region) {
    if (sprite_lut_ && sprite_lut_->isInitialized()) {
      if (use_batch) {
        sprite_lut_->stageUpdate(atlas_sprite_id, *region);
      } else {
        sprite_lut_->update(atlas_sprite_id, *region, active_copy_pass_);
      }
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

void CreatureSpriteService::clearCache() {
  if (copy_pass_batch_active_) {
    upload_stager_.reset();
    copy_pass_batch_active_ = false;
  }
  if (atlas_manager_.isInitialized()) {
    for (const auto &[key, cached] : colorized_outfit_region_cache_) {
      atlas_manager_.evictSprite(cached.lut_sprite_id);
    }
    for (const uint32_t recycled_id : recycled_lut_ids_) {
      atlas_manager_.evictSprite(recycled_id);
    }
  }
  if (device_ != nullptr && device_->isValid()) {
    for (auto &[key, tex] : colorized_outfit_cache_) {
      if (tex) {
        device_->deferReleaseTexture(tex->releaseGpuHandle());
      }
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
}

} // namespace Services
} // namespace MapEditor
