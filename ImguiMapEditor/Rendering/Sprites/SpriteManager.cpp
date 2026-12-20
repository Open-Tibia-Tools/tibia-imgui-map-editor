#include "SpriteManager.h"
#include "Core/OutfitColors.h"
#include "Services/SecondaryClientConstants.h"
#include <glad/glad.h>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Services {

SpriteManager::SpriteManager(std::shared_ptr<IO::ISpriteSource> sprite_source,
                             bool use_transparency)
    : sprite_source_(std::move(sprite_source)),
      use_transparency_(use_transparency) {
  // Create unified UiSpriteFactory and attach ItemCompositor facade
  ui_sprite_factory_ = std::make_unique<UiSpriteFactory>(sprite_source_);
  ui_sprite_factory_->ensureGeneration(generation_);
  item_compositor_ = std::make_unique<ItemCompositor>(sprite_source_);
  item_compositor_->setUiSpriteFactory(ui_sprite_factory_.get());
  // Create CreatureSpriteService
  creature_sprite_service_ =
      std::make_unique<CreatureSpriteService>(sprite_source_, atlas_manager_);
  creature_sprite_service_->setSpriteLUT(&sprite_lut_);
  creature_sprite_service_->setAlphaMaskCache(&alpha_mask_cache_);
  // Create OverlaySpriteCache for ImGui rendering
  overlay_sprite_cache_ =
      std::make_unique<Rendering::OverlaySpriteCache>(sprite_source_);
}

SpriteManager::SpriteManager(std::shared_ptr<IO::SprReader> spr_reader,
                             bool use_transparency)
    : SpriteManager(std::static_pointer_cast<IO::ISpriteSource>(
                        std::move(spr_reader)),
                    use_transparency) {}

SpriteManager::~SpriteManager() {
  // Load queue will shutdown its threads in its destructor
}

// ========== ASYNC LOADING API ==========

bool SpriteManager::initializeAsync(size_t worker_threads) {
  if (async_loader_ && async_loader_->isInitialized()) {
    return true; // Already initialized
  }

  // Create async loader
  async_loader_ = std::make_unique<SpriteAsyncLoader>();

  // Set up loader callback (runs on worker threads)
  auto loader =
      [this](uint32_t sprite_id) -> std::optional<IO::DecodedSprite> {
    return loadSpriteData(sprite_id);
  };

  if (!async_loader_->initialize(worker_threads, std::move(loader))) {
    return false;
  }

  // Initialize sprite atlas LUT for GPU-side ID->UV lookup
  if (!sprite_lut_.initialize()) {
    spdlog::warn("SpriteManager: Failed to initialize SpriteAtlasLUT, GPU "
                 "lookup disabled");
  } else {
    if (const auto *white = atlas_manager_.getWhitePixel()) {
      sprite_lut_.update(Rendering::SpriteAtlasLUT::WHITE_PIXEL_LUT_ID, *white);
    }
    if (const auto *invalid = atlas_manager_.getInvalidItemPlaceholder()) {
      sprite_lut_.update(Rendering::SpriteAtlasLUT::INVALID_PLACEHOLDER_LUT_ID,
                         *invalid);
    }
  }

  spdlog::info("SpriteManager: Async loading enabled with {} threads",
               worker_threads);
  return true;
}

std::optional<IO::DecodedSprite>
SpriteManager::loadSpriteData(uint32_t sprite_id) {
  // This runs on worker threads - must be thread-safe!

  IO::ISpriteSource *source = nullptr;
  uint32_t base_id = sprite_id;
  bool is_secondary = false;

  if (sprite_id >= SECONDARY_SPRITE_OFFSET) {
    source = secondary_sprite_source_provider_
                 ? secondary_sprite_source_provider_()
                 : nullptr;
    if (!source) {
      return std::nullopt; // No secondary client loaded
    }
    base_id = sprite_id - SECONDARY_SPRITE_OFFSET;
    is_secondary = true;
  } else {
    if (!sprite_source_) {
      return std::nullopt;
    }
    source = sprite_source_.get();
  }

  // Preserve explicit use_transparency_ override for primary legacy .spr
  if (!is_secondary) {
    if (auto *spr = dynamic_cast<IO::SprReader *>(source)) {
      auto sprite = spr->loadSprite(base_id);
      if (!sprite) {
        return std::nullopt;
      }
      if (!sprite->is_decoded) {
        sprite->decode(use_transparency_);
      }
      if (sprite->rgba_data.size() < IO::SpriteData::RGBA_SIZE) {
        return std::nullopt;
      }
      IO::DecodedSprite decoded;
      decoded.width = static_cast<uint16_t>(IO::SpriteData::SPRITE_SIZE);
      decoded.height = static_cast<uint16_t>(IO::SpriteData::SPRITE_SIZE);
      decoded.rgba_data = sprite->rgba_data;
      return decoded;
    }
  }

  auto decoded = source->loadDecodedSprite(base_id);
  if (!decoded || !decoded->valid()) {
    return std::nullopt;
  }
  return decoded;
}

size_t SpriteManager::processAsyncLoads() {
  if (!async_loader_ || !async_loader_->isInitialized()) {
    return 0;
  }

  // Delegate processing to loader
  // We pass the LUT and alpha mask cache so both update during upload
  size_t uploaded =
      async_loader_->process(atlas_manager_, &sprite_lut_, &alpha_mask_cache_);

  // Notify listeners that sprites have been loaded (for cache invalidation)
  // Only fire when sprites were uploaded AND no more pending - prevents
  // constant invalidation during bulk loading. Chunks will be regenerated
  // once all initially visible sprites have finished loading.
  if (uploaded > 0 && async_loader_->getPendingCount() == 0 && on_sprites_loaded_) {
    on_sprites_loaded_();
  }

  return uploaded;
}

void SpriteManager::syncLUTWithAtlas() {
  if (!async_loader_ || !async_loader_->isInitialized() || !sprite_lut_.isInitialized()) {
    return;
  }

  size_t count = 0;
  atlas_manager_.forEachSprite(
      [this, &count](uint32_t sprite_id, const Rendering::AtlasRegion &region) {
        if (sprite_id == Rendering::AtlasManager::WHITE_PIXEL_ID) {
          sprite_lut_.update(Rendering::SpriteAtlasLUT::WHITE_PIXEL_LUT_ID,
                             region);
          return;
        }
        if (sprite_id == Rendering::AtlasManager::INVALID_PLACEHOLDER_ID) {
          sprite_lut_.update(
              Rendering::SpriteAtlasLUT::INVALID_PLACEHOLDER_LUT_ID, region);
          return;
        }
        if (sprite_id >= Rendering::SpriteAtlasLUT::MAX_SPRITES) {
          return;
        }
        if (sprite_id >= Rendering::SpriteAtlasLUT::COLORIZED_OUTFIT_LUT_BASE) {
          sprite_lut_.update(sprite_id, region);
        } else {
          sprite_lut_.stageUpdate(sprite_id, region);
        }
        count++;
      });
  sprite_lut_.flushDirty();

  spdlog::info("SpriteManager: Synchronized {} existing sprites to LUT", count);
}

void SpriteManager::requestSpritesAsync(
    const std::vector<uint32_t> &sprite_ids) {
  if (!async_loader_ || !async_loader_->isInitialized()) {
    return;
  }

  std::vector<uint32_t> to_request;
  to_request.reserve(sprite_ids.size());

  for (uint32_t id : sprite_ids) {
    // Skip if already in atlas or pending
    if (id == 0)
      continue;
    if (atlas_manager_.hasSprite(id))
      continue;

    // We don't check pending here because async_loader_ does it efficiently
    to_request.push_back(id);
  }

  if (!to_request.empty()) {
    async_loader_->request(to_request);
  }
}

bool SpriteManager::isLoading(uint32_t sprite_id) const {
  return async_loader_ && async_loader_->isPending(sprite_id);
}

bool SpriteManager::isFailed(uint32_t sprite_id) const {
  return async_loader_ && async_loader_->isFailed(sprite_id);
}

std::pair<uint16_t, uint16_t>
SpriteManager::getSpriteDimensions(uint32_t sprite_id) const {
  if (sprite_id == 0) {
    return {32u, 32u};
  }
  if (const auto [mw, mh] = alpha_mask_cache_.getDimensions(sprite_id);
      mw > 0 && mh > 0) {
    return {mw, mh};
  }
  if (const auto *region = atlas_manager_.getRegion(sprite_id)) {
    return {static_cast<uint16_t>(region->pixel_width),
            static_cast<uint16_t>(region->pixel_height)};
  }
  if (sprite_id >= SECONDARY_SPRITE_OFFSET) {
    if (auto *sec = secondary_sprite_source_provider_
                        ? secondary_sprite_source_provider_()
                        : nullptr) {
      return sec->getSpriteDimensions(sprite_id - SECONDARY_SPRITE_OFFSET);
    }
    return {32u, 32u};
  }
  if (sprite_source_) {
    return sprite_source_->getSpriteDimensions(sprite_id);
  }
  return {32u, 32u};
}

size_t SpriteManager::getPendingLoadCount() const {
  return async_loader_ ? async_loader_->getPendingCount() : 0;
}

// ========== BATCHED RENDERING API ==========

const Rendering::AtlasRegion *
SpriteManager::getSpriteRegion(uint32_t sprite_id) {
  if (sprite_id == 0) {
    return nullptr;
  }

  // Check if already in atlas
  const auto *region = atlas_manager_.getRegion(sprite_id);
  if (region) {
    return region;
  }

  if (async_loader_ && async_loader_->isInitialized()) {
    // Async mode: queue load if not pending, return nullptr
    async_loader_->request(sprite_id);
    return nullptr; // Caller should use placeholder
  } else {
    // Sync mode: load immediately (may stall!)
    return loadSpriteToAtlas(sprite_id);
  }
}

const Rendering::AtlasRegion *
SpriteManager::preloadSprite(uint32_t sprite_id) {
  return loadSpriteToAtlas(sprite_id);
}

const Rendering::AtlasRegion *
SpriteManager::loadSpriteToAtlas(uint32_t sprite_id) {
  auto decoded = loadSpriteData(sprite_id);
  if (!decoded || !decoded->valid()) {
    spdlog::trace("Failed to load sprite {} for atlas", sprite_id);
    return nullptr;
  }

  alpha_mask_cache_.storeFromRgba(sprite_id, decoded->width, decoded->height,
                                  decoded->rgba_data);

  // Add to atlas
  const auto *region = atlas_manager_.addSprite(
      sprite_id, decoded->rgba_data.data(), decoded->width, decoded->height);

  // Update LUT for GPU lookup
  if (region && sprite_lut_.isInitialized()) {
    sprite_lut_.update(sprite_id, *region);
  }

  return region;
}

bool SpriteManager::hasSprite(uint32_t sprite_id) const {
  if (!sprite_source_ || sprite_id == 0) {
    return false;
  }
  return sprite_id <= sprite_source_->getSpriteCount();
}

bool SpriteManager::ensureAlphaMaskLoaded(uint32_t sprite_id) {
  if (sprite_id == 0) {
    return false;
  }
  if (alpha_mask_cache_.hasMask(sprite_id)) {
    return true;
  }
  auto decoded = loadSpriteData(sprite_id);
  if (!decoded || !decoded->valid()) {
    return false;
  }
  alpha_mask_cache_.storeFromRgba(sprite_id, decoded->width, decoded->height,
                                  decoded->rgba_data);
  return alpha_mask_cache_.hasMask(sprite_id);
}

bool SpriteManager::getOrComputeVisualSignature(
    uint32_t sprite_id, Rendering::SpriteVisualSignature &out) {
  if (sprite_id == 0) {
    return false;
  }
  if (const auto *cached = visual_signature_cache_.find(sprite_id)) {
    if (!cached->valid) {
      return false;
    }
    out = *cached;
    return true;
  }
  Rendering::SpriteVisualSignature sig;
  if (auto decoded = loadSpriteData(sprite_id); decoded && decoded->valid()) {
    sig = Rendering::SpriteVisualSignature::computeFromRgba(
        decoded->width, decoded->height, decoded->rgba_data);
  }
  visual_signature_cache_.store(sprite_id, sig);
  if (!sig.valid) {
    return false;
  }
  out = sig;
  return true;
}

void SpriteManager::clearCache() {
  atlas_manager_.clear();
  alpha_mask_cache_.clear();
  visual_signature_cache_.clear();
  if (sprite_lut_.isInitialized()) {
    sprite_lut_.clear();
    if (const auto *white = atlas_manager_.getWhitePixel()) {
      sprite_lut_.update(Rendering::SpriteAtlasLUT::WHITE_PIXEL_LUT_ID, *white);
    }
    if (const auto *invalid = atlas_manager_.getInvalidItemPlaceholder()) {
      sprite_lut_.update(Rendering::SpriteAtlasLUT::INVALID_PLACEHOLDER_LUT_ID,
                         *invalid);
    }
  }
  if (async_loader_) {
    async_loader_->clear();
  }
  // Delegate to sub-services and bump cache generation
  ++generation_;
  ++cache_generation_;
  if (ui_sprite_factory_) {
    ui_sprite_factory_->ensureGeneration(generation_);
  }
  if (item_compositor_) {
    item_compositor_->clearCache();
  }
  if (creature_sprite_service_) {
    creature_sprite_service_->clearCache();
  }
  if (overlay_sprite_cache_) {
    overlay_sprite_cache_->clearCache();
  }
  spdlog::debug("Sprite cache cleared");
}

const Rendering::AtlasRegion *SpriteManager::getInvalidItemPlaceholder() {
  return atlas_manager_.getInvalidItemPlaceholder();
}

size_t SpriteManager::optimizeItemSprites(std::vector<Domain::ItemType> &items,
                                          bool preload_sprites) {
  size_t cached_count = 0;
  size_t simple_items = 0;
  spdlog::info("Caching sprite regions for {} item types...", items.size());

  for (auto &item_type : items) {
    if (item_type.width == 1 && item_type.height == 1 &&
        item_type.layers == 1 && item_type.pattern_x == 1 &&
        item_type.pattern_y == 1 && item_type.pattern_z == 1 &&
        item_type.frames == 1 && !item_type.sprite_ids.empty()) {
      simple_items++;
      const uint32_t sprite_id = item_type.sprite_ids[0];
      if (sprite_id == 0) {
        continue;
      }
      const Rendering::AtlasRegion *region = preload_sprites
          ? preloadSprite(sprite_id)
          : getSpriteRegion(sprite_id);
      if (region) {
        cached_count++;
      }
    }
  }

  spdlog::info(
      "Sprite caching complete: {} of {} simple items cached ({:.1f}%)",
      cached_count, simple_items,
      simple_items > 0 ? (100.0 * cached_count / simple_items) : 0.0);
  return cached_count;
}

} // namespace Services
} // namespace MapEditor
