#include "SpriteManager.h"

#include "Core/OutfitColors.h"
#include "Rendering/Core/GpuDevice.h"
#include "Services/SecondaryClientConstants.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Services {

SpriteManager::SpriteManager(std::shared_ptr<IO::ISpriteSource> sprite_source,
                             bool use_transparency)
    : sprite_source_(std::move(sprite_source)),
      use_transparency_(use_transparency) {
  ui_sprite_factory_ = std::make_unique<UiSpriteFactory>(sprite_source_);
  ui_sprite_factory_->ensureGeneration(generation_);
  item_compositor_ = std::make_unique<ItemCompositor>(sprite_source_);
  item_compositor_->setUiSpriteFactory(ui_sprite_factory_.get());

  creature_sprite_service_ =
      std::make_unique<CreatureSpriteService>(sprite_source_, atlas_manager_);
  creature_sprite_service_->setSpriteLUT(&sprite_lut_);
  creature_sprite_service_->setAlphaMaskCache(&alpha_mask_cache_);

  overlay_sprite_cache_ =
      std::make_unique<Rendering::OverlaySpriteCache>(sprite_source_);
}

SpriteManager::SpriteManager(std::shared_ptr<IO::SprReader> spr_reader,
                             bool use_transparency)
    : SpriteManager(
          std::static_pointer_cast<IO::ISpriteSource>(std::move(spr_reader)),
          use_transparency) {}

SpriteManager::~SpriteManager() {
  async_loader_.reset();
  shutdownGpu();
}

void SpriteManager::setGpuDevice(Rendering::GpuDevice *device) {
  if (device == nullptr) {
    shutdownGpu();
    return;
  }
  if (gpu_device_ != nullptr && gpu_device_ != device) {
    shutdownGpu();
  }
  gpu_device_ = device;
  if (async_loader_) {
    async_loader_->setGpuDevice(gpu_device_);
  }
  if (ui_sprite_factory_) {
    ui_sprite_factory_->setGpuDevice(gpu_device_);
  }
  if (item_compositor_) {
    item_compositor_->setGpuDevice(gpu_device_);
  }
  if (creature_sprite_service_) {
    creature_sprite_service_->setGpuDevice(gpu_device_);
  }
  if (overlay_sprite_cache_) {
    overlay_sprite_cache_->setGpuDevice(gpu_device_);
  }
  if (gpu_device_->isValid()) {
    ensureGpuResourcesInitialized();
  }
}

void SpriteManager::shutdownGpu() noexcept {
  if (async_loader_) {
    async_loader_->setGpuDevice(nullptr);
  }
  if (ui_sprite_factory_) {
    ui_sprite_factory_->setGpuDevice(nullptr);
  }
  if (item_compositor_) {
    item_compositor_->setGpuDevice(nullptr);
  }
  if (creature_sprite_service_) {
    creature_sprite_service_->setGpuDevice(nullptr);
  }
  if (overlay_sprite_cache_) {
    overlay_sprite_cache_->setGpuDevice(nullptr);
  }
  sprite_lut_.shutdown();
  atlas_manager_.shutdown();
  gpu_device_ = nullptr;
}

void SpriteManager::ensureGpuResourcesInitialized() {
  if (gpu_device_ == nullptr || !gpu_device_->isValid()) {
    return;
  }
  if (ui_sprite_factory_) {
    ui_sprite_factory_->setGpuDevice(gpu_device_);
  }
  if (item_compositor_) {
    item_compositor_->setGpuDevice(gpu_device_);
  }
  if (creature_sprite_service_) {
    creature_sprite_service_->setGpuDevice(gpu_device_);
  }
  if (overlay_sprite_cache_) {
    overlay_sprite_cache_->setGpuDevice(gpu_device_);
  }
  if (!atlas_manager_.isInitialized() &&
      !atlas_manager_.initialize(*gpu_device_)) {
    spdlog::warn("SpriteManager: Failed to initialize AtlasManager");
  }
  if (!sprite_lut_.isInitialized()) {
    if (!sprite_lut_.initialize(*gpu_device_)) {
      spdlog::warn("SpriteManager: Failed to initialize SpriteAtlasLUT");
    } else {
      uploadSentinelLutEntries(nullptr);
      if (atlas_manager_.getTotalSpriteCount() > 0u) {
        syncLUTWithAtlas(nullptr);
      }
    }
  } else {
    uploadSentinelLutEntries(nullptr);
  }
}

void SpriteManager::uploadSentinelLutEntries(SDL_GPUCopyPass *copy_pass) {
  if (!sprite_lut_.isInitialized() || !atlas_manager_.isInitialized()) {
    return;
  }
  if (const auto *white = atlas_manager_.getWhitePixel(copy_pass)) {
    sprite_lut_.update(Rendering::SpriteAtlasLUT::WHITE_PIXEL_LUT_ID, *white,
                       copy_pass);
  }
  if (const auto *invalid =
          atlas_manager_.getInvalidItemPlaceholder(copy_pass)) {
    sprite_lut_.update(Rendering::SpriteAtlasLUT::INVALID_PLACEHOLDER_LUT_ID,
                       *invalid, copy_pass);
  }
}

bool SpriteManager::initializeAsync(size_t worker_threads) {
  if (async_loader_ && async_loader_->isInitialized()) {
    return true;
  }

  async_loader_ = std::make_unique<SpriteAsyncLoader>();
  if (gpu_device_ != nullptr) {
    async_loader_->setGpuDevice(gpu_device_);
  }

  auto loader =
      [this](uint32_t sprite_id) -> std::optional<IO::DecodedSprite> {
    return loadSpriteData(sprite_id);
  };

  if (!async_loader_->initialize(worker_threads, std::move(loader))) {
    async_loader_.reset();
    return false;
  }

  ensureGpuResourcesInitialized();

  spdlog::info("SpriteManager: Async loading enabled with {} threads",
               worker_threads);
  return true;
}

std::optional<IO::DecodedSprite>
SpriteManager::loadSpriteData(uint32_t sprite_id) {
  IO::ISpriteSource *source = nullptr;
  uint32_t base_id = sprite_id;
  bool is_secondary = false;

  if (sprite_id >= SECONDARY_SPRITE_OFFSET) {
    source = secondary_sprite_source_provider_
                 ? secondary_sprite_source_provider_()
                 : nullptr;
    if (source == nullptr) {
      return std::nullopt;
    }
    base_id = sprite_id - SECONDARY_SPRITE_OFFSET;
    is_secondary = true;
  } else {
    if (!sprite_source_) {
      return std::nullopt;
    }
    source = sprite_source_.get();
  }

  auto decoded =
      is_secondary
          ? source->loadDecodedSprite(base_id)
          : source->loadDecodedSpriteWithTransparency(base_id,
                                                      use_transparency_);
  if (!decoded || !decoded->valid()) {
    return std::nullopt;
  }
  return decoded;
}

size_t SpriteManager::processAsyncLoads(SDL_GPUCopyPass *copy_pass) {
  if (!async_loader_ || !async_loader_->isInitialized()) {
    return 0;
  }

  const size_t uploaded = async_loader_->process(
      atlas_manager_, &sprite_lut_, &alpha_mask_cache_, copy_pass);

  if (uploaded > 0 && async_loader_->getPendingCount() == 0 &&
      on_sprites_loaded_) {
    on_sprites_loaded_();
  }

  return uploaded;
}

void SpriteManager::syncLUTWithAtlas(SDL_GPUCopyPass *copy_pass) {
  if (!sprite_lut_.isInitialized() || gpu_device_ == nullptr ||
      !gpu_device_->isValid()) {
    return;
  }

  size_t count = 0;
  atlas_manager_.forEachSprite(
      [this, &count, copy_pass](uint32_t sprite_id,
                                const Rendering::AtlasRegion &region) {
        if (sprite_id == Rendering::AtlasManager::WHITE_PIXEL_ID) {
          sprite_lut_.update(Rendering::SpriteAtlasLUT::WHITE_PIXEL_LUT_ID,
                             region, copy_pass);
          return;
        }
        if (sprite_id == Rendering::AtlasManager::INVALID_PLACEHOLDER_ID) {
          sprite_lut_.update(
              Rendering::SpriteAtlasLUT::INVALID_PLACEHOLDER_LUT_ID, region,
              copy_pass);
          return;
        }
        if (sprite_id >= Rendering::SpriteAtlasLUT::MAX_SPRITES) {
          return;
        }
        sprite_lut_.stageUpdate(sprite_id, region);
        ++count;
      });
  sprite_lut_.flushDirty(*gpu_device_, copy_pass);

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
    if (id == 0 || atlas_manager_.hasSprite(id)) {
      continue;
    }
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

const Rendering::AtlasRegion *
SpriteManager::getSpriteRegion(uint32_t sprite_id, SDL_GPUCopyPass *copy_pass) {
  if (sprite_id == 0) {
    return nullptr;
  }

  if (const auto *region = atlas_manager_.getRegion(sprite_id)) {
    return region;
  }

  if (async_loader_ && async_loader_->isInitialized()) {
    async_loader_->request(sprite_id);
    return nullptr;
  }
  SDL_GPUCopyPass *effective_pass =
      (copy_pass != nullptr) ? copy_pass : active_copy_pass_;
  return loadSpriteToAtlas(sprite_id, effective_pass);
}

const Rendering::AtlasRegion *
SpriteManager::preloadSprite(uint32_t sprite_id, SDL_GPUCopyPass *copy_pass) {
  SDL_GPUCopyPass *effective_pass =
      (copy_pass != nullptr) ? copy_pass : active_copy_pass_;
  return loadSpriteToAtlas(sprite_id, effective_pass);
}

const Rendering::AtlasRegion *
SpriteManager::loadSpriteToAtlas(uint32_t sprite_id,
                                 SDL_GPUCopyPass *copy_pass) {
  auto decoded = loadSpriteData(sprite_id);
  if (!decoded || !decoded->valid()) {
    spdlog::trace("Failed to load sprite {} for atlas", sprite_id);
    return nullptr;
  }

  alpha_mask_cache_.storeFromRgba(sprite_id, decoded->width, decoded->height,
                                  decoded->rgba_data);

  SDL_GPUCopyPass *effective_pass =
      (copy_pass != nullptr) ? copy_pass : active_copy_pass_;
  const auto *region =
      atlas_manager_.addSprite(sprite_id, decoded->rgba_data.data(),
                               decoded->width, decoded->height, effective_pass);

  if (region != nullptr && sprite_lut_.isInitialized()) {
    sprite_lut_.update(sprite_id, *region, effective_pass);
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
  if (gpu_device_ != nullptr && gpu_device_->isValid()) {
    if (!atlas_manager_.initialize(*gpu_device_)) {
      spdlog::warn("SpriteManager::clearCache: Failed to re-initialize AtlasManager");
    }
  }
  if (sprite_lut_.isInitialized()) {
    sprite_lut_.clear();
    uploadSentinelLutEntries(nullptr);
  }
  if (async_loader_) {
    async_loader_->clear();
  }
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

void SpriteManager::setActiveCopyPass(SDL_GPUCopyPass *copy_pass) noexcept {
  active_copy_pass_ = copy_pass;
  if (creature_sprite_service_) {
    creature_sprite_service_->setActiveCopyPass(copy_pass);
  }
}

const Rendering::AtlasRegion *
SpriteManager::getInvalidItemPlaceholder(SDL_GPUCopyPass *copy_pass) {
  SDL_GPUCopyPass *effective_pass =
      (copy_pass != nullptr) ? copy_pass : active_copy_pass_;
  return atlas_manager_.getInvalidItemPlaceholder(effective_pass);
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
      ++simple_items;
      const uint32_t sprite_id = item_type.sprite_ids[0];
      if (sprite_id == 0) {
        continue;
      }
      const Rendering::AtlasRegion *region = preload_sprites
                                                 ? preloadSprite(sprite_id)
                                                 : getSpriteRegion(sprite_id);
      if (region != nullptr) {
        ++cached_count;
      }
    }
  }

  spdlog::info(
      "Sprite caching complete: {} of {} simple items cached ({:.1f}%)",
      cached_count, simple_items,
      simple_items > 0 ? (100.0 * cached_count / simple_items) : 0.0);
  return cached_count;
}

} // namespace MapEditor::Services
