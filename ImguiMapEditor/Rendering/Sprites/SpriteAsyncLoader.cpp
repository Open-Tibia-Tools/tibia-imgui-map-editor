#include "SpriteAsyncLoader.h"

#include "Core/Config.h"
#include "Rendering/Core/GpuDevice.h"
#include <SDL3/SDL_error.h>
#include <spdlog/spdlog.h>
#include <span>
#include <utility>

namespace MapEditor::Services {

namespace {

class GpuSpriteAtlasUploader final : public Rendering::ISpriteAtlasUploader {
public:
  GpuSpriteAtlasUploader(Rendering::GpuDevice &device,
                         Rendering::SpriteUploadStager &stager,
                         Rendering::AtlasManager &atlas,
                         Rendering::SpriteAtlasLUT *lut) noexcept
      : device_(device), stager_(stager), atlas_(atlas), lut_(lut) {}

  bool beginBatch() override {
    batch_uploaded_ = 0u;
    if (!atlas_.isInitialized() && !atlas_.initialize(device_)) {
      return false;
    }
    return stager_.beginBatch(true);
  }

  const Rendering::AtlasRegion *
  uploadSprite(uint32_t sprite_id, const uint8_t *rgba_data, uint32_t width,
               uint32_t height, SDL_GPUCopyPass *copy_pass) override {
    const Rendering::AtlasRegion *region = atlas_.addSpriteFromStager(
        sprite_id, stager_, rgba_data, static_cast<int>(width),
        static_cast<int>(height), copy_pass);
    if (region == nullptr) {
      return nullptr;
    }

    if (lut_ != nullptr && lut_->isInitialized()) {
      lut_->stageUpdate(sprite_id, *region);
    }
    ++batch_uploaded_;

    if (stager_.pendingCount() >=
        static_cast<size_t>(Config::Performance::MAX_SPRITES_PER_UPLOAD)) {
      if (!flushTransfers(copy_pass, false)) {
        return region;
      }
      if (!stager_.beginBatch(true)) {
        spdlog::error("GpuSpriteAtlasUploader: failed to reopen stager batch");
      }
    }
    return region;
  }

  size_t flush(SDL_GPUCopyPass *copy_pass) override {
    (void)flushTransfers(copy_pass, true);
    return std::exchange(batch_uploaded_, 0u);
  }

private:
  bool flushTransfers(SDL_GPUCopyPass *copy_pass, bool flush_lut) {
    const bool has_stager = stager_.pendingCount() > 0u;
    const bool has_lut =
        flush_lut && lut_ != nullptr && lut_->isInitialized() &&
        lut_->pendingDirtyCount() > 0u;

    if (!has_stager && !has_lut) {
      return true;
    }

    if (copy_pass != nullptr) {
      if (has_stager) {
        stager_.flush(copy_pass);
      }
      if (has_lut) {
        lut_->flushDirty(device_, copy_pass);
      }
      return true;
    }

    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device_.handle());
    if (cmd == nullptr) {
      spdlog::error("GpuSpriteAtlasUploader: SDL_AcquireGPUCommandBuffer "
                    "failed: {}",
                    SDL_GetError());
      stager_.reset();
      return false;
    }
    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
    if (pass == nullptr) {
      spdlog::error("GpuSpriteAtlasUploader: SDL_BeginGPUCopyPass failed: {}",
                    SDL_GetError());
      SDL_CancelGPUCommandBuffer(cmd);
      stager_.reset();
      return false;
    }

    if (has_stager) {
      stager_.flush(pass);
    }
    if (has_lut) {
      lut_->flushDirty(device_, pass);
    }

    SDL_EndGPUCopyPass(pass);
    if (!SDL_SubmitGPUCommandBuffer(cmd)) {
      spdlog::error("GpuSpriteAtlasUploader: SDL_SubmitGPUCommandBuffer "
                    "failed: {}",
                    SDL_GetError());
      return false;
    }
    return true;
  }

  Rendering::GpuDevice &device_;
  Rendering::SpriteUploadStager &stager_;
  Rendering::AtlasManager &atlas_;
  Rendering::SpriteAtlasLUT *lut_ = nullptr;
  size_t batch_uploaded_ = 0u;
};

} // namespace

SpriteAsyncLoader::~SpriteAsyncLoader() {
  load_queue_.reset();
  stager_.shutdown();
}

void SpriteAsyncLoader::setGpuDevice(Rendering::GpuDevice *device) {
  if (gpu_device_ == device &&
      (device == nullptr || stager_.isInitialized())) {
    return;
  }
  stager_.shutdown();
  gpu_device_ = device;
  if (gpu_device_ != nullptr && gpu_device_->isValid()) {
    if (!stager_.initialize(gpu_device_->handle(),
                            Rendering::SpriteUploadStager::DEFAULT_CHUNK_SIZE)) {
      spdlog::error("SpriteAsyncLoader: Failed to initialize "
                    "SpriteUploadStager");
    }
  }
}

bool SpriteAsyncLoader::initialize(size_t worker_threads, DataLoader loader) {
  if (initialized_) {
    return true;
  }

  load_queue_ = std::make_unique<SpriteLoadQueue>(worker_threads);
  load_queue_->setLoader(std::move(loader));

  if (gpu_device_ != nullptr && gpu_device_->isValid() &&
      !stager_.isInitialized()) {
    if (!stager_.initialize(gpu_device_->handle(),
                            Rendering::SpriteUploadStager::DEFAULT_CHUNK_SIZE)) {
      spdlog::error("SpriteAsyncLoader: Failed to initialize "
                    "SpriteUploadStager");
      load_queue_.reset();
      return false;
    }
  }

  initialized_ = true;
  spdlog::info("SpriteAsyncLoader: Initialized with {} threads",
               worker_threads);
  return true;
}

bool SpriteAsyncLoader::initialize(
    size_t worker_threads, std::shared_ptr<IO::ISpriteSource> sprite_source) {
  if (!sprite_source) {
    return false;
  }
  return initialize(worker_threads,
                    [src = std::move(sprite_source)](
                        uint32_t sprite_id) -> std::optional<IO::DecodedSprite> {
                      return src->loadDecodedSprite(sprite_id);
                    });
}

size_t SpriteAsyncLoader::process(
    Rendering::AtlasManager &atlas_manager,
    Rendering::SpriteAtlasLUT *sprite_lut,
    Rendering::SpriteAlphaMaskCache *alpha_mask_cache,
    SDL_GPUCopyPass *copy_pass) {
  if (!initialized_ || !load_queue_ || gpu_device_ == nullptr ||
      !gpu_device_->isValid()) {
    return 0;
  }
  if (!stager_.isInitialized() &&
      !stager_.initialize(gpu_device_->handle(),
                          Rendering::SpriteUploadStager::DEFAULT_CHUNK_SIZE)) {
    return 0;
  }

  GpuSpriteAtlasUploader uploader(*gpu_device_, stager_, atlas_manager,
                                  sprite_lut);
  return process(uploader, alpha_mask_cache, copy_pass);
}

size_t SpriteAsyncLoader::process(
    Rendering::ISpriteAtlasUploader &uploader,
    Rendering::SpriteAlphaMaskCache *alpha_mask_cache,
    SDL_GPUCopyPass *copy_pass) {
  if (!initialized_ || !load_queue_) {
    return 0;
  }

  auto completed = load_queue_->getCompletedSprites();
  if (completed.empty()) {
    return 0;
  }

  if (!uploader.beginBatch()) {
    const uint64_t current_generation = load_queue_->getGeneration();
    for (const auto &result : completed) {
      if (result.generation == current_generation) {
        pending_loads_.erase(result.sprite_id);
      }
    }
    return 0;
  }

  const uint64_t current_generation = load_queue_->getGeneration();
  for (auto &result : completed) {
    if (result.generation != current_generation) {
      continue;
    }
    if (result.success && !result.rgba_data.empty()) {
      const size_t expected_bytes = static_cast<size_t>(result.width) *
                                    static_cast<size_t>(result.height) * 4u;
      if (result.rgba_data.size() < expected_bytes) {
        pending_loads_.erase(result.sprite_id);
        failed_loads_.insert(result.sprite_id);
        continue;
      }

      if (alpha_mask_cache != nullptr) {
        alpha_mask_cache->storeFromRgba(
            result.sprite_id, result.width, result.height,
            std::span<const uint8_t>(result.rgba_data.data(), expected_bytes));
      }

      if (uploader.uploadSprite(result.sprite_id, result.rgba_data.data(),
                                result.width, result.height,
                                copy_pass) == nullptr) {
        failed_loads_.insert(result.sprite_id);
      }
    } else {
      failed_loads_.insert(result.sprite_id);
    }

    pending_loads_.erase(result.sprite_id);
  }

  return uploader.flush(copy_pass);
}

void SpriteAsyncLoader::request(const std::vector<uint32_t> &sprite_ids) {
  if (!initialized_ || !load_queue_) {
    return;
  }

  std::vector<uint32_t> to_request;
  to_request.reserve(sprite_ids.size());

  for (uint32_t id : sprite_ids) {
    if (id == 0 || failed_loads_.contains(id)) {
      continue;
    }
    if (pending_loads_.insert(id)) {
      to_request.push_back(id);
    }
  }

  if (!to_request.empty()) {
    load_queue_->requestSprites(to_request);
  }
}

void SpriteAsyncLoader::request(uint32_t sprite_id) {
  if (!initialized_ || !load_queue_ || sprite_id == 0 ||
      failed_loads_.contains(sprite_id)) {
    return;
  }

  if (pending_loads_.insert(sprite_id)) {
    load_queue_->requestSprite(sprite_id);
  }
}

bool SpriteAsyncLoader::isPending(uint32_t sprite_id) const {
  return pending_loads_.contains(sprite_id);
}

bool SpriteAsyncLoader::isFailed(uint32_t sprite_id) const {
  return failed_loads_.contains(sprite_id);
}

size_t SpriteAsyncLoader::getPendingCount() const {
  return pending_loads_.size();
}

void SpriteAsyncLoader::clear() {
  pending_loads_.clear();
  failed_loads_.clear();
  if (load_queue_) {
    load_queue_->clearPending();
  }
  stager_.reset();
}

} // namespace MapEditor::Services
