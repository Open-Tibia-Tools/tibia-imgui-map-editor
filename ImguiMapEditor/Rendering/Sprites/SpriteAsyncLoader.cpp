#include "SpriteAsyncLoader.h"

#include "Core/Config.h"
#include "Rendering/Core/GpuDevice.h"
#include <SDL3/SDL_error.h>
#include <spdlog/spdlog.h>
#include <span>
#include <utility>

namespace MapEditor::Services {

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

  load_queue_ =
      std::make_unique<SpriteLoadQueue>(worker_threads, std::move(loader));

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

bool SpriteAsyncLoader::flushTransfers(Rendering::SpriteAtlasLUT *sprite_lut,
                                       SDL_GPUCopyPass *copy_pass,
                                       bool flush_lut) {
  const bool has_stager = stager_.pendingCount() > 0u;
  const bool has_lut =
      flush_lut && sprite_lut != nullptr && sprite_lut->isInitialized() &&
      sprite_lut->pendingDirtyCount() > 0u;

  if (!has_stager && !has_lut) {
    return true;
  }

  if (copy_pass != nullptr) {
    if (has_stager) {
      stager_.flush(copy_pass);
    }
    if (has_lut) {
      sprite_lut->flushDirty(*gpu_device_, copy_pass);
    }
    return true;
  }

  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(gpu_device_->handle());
  if (cmd == nullptr) {
    spdlog::error("SpriteAsyncLoader: SDL_AcquireGPUCommandBuffer failed: {}",
                  SDL_GetError());
    stager_.reset();
    return false;
  }
  SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
  if (pass == nullptr) {
    spdlog::error("SpriteAsyncLoader: SDL_BeginGPUCopyPass failed: {}",
                  SDL_GetError());
    SDL_CancelGPUCommandBuffer(cmd);
    stager_.reset();
    return false;
  }

  if (has_stager) {
    stager_.flush(pass);
  }
  if (has_lut) {
    sprite_lut->flushDirty(*gpu_device_, pass);
  }

  SDL_EndGPUCopyPass(pass);
  if (!SDL_SubmitGPUCommandBuffer(cmd)) {
    spdlog::error("SpriteAsyncLoader: SDL_SubmitGPUCommandBuffer failed: {}",
                  SDL_GetError());
    return false;
  }
  return true;
}

void SpriteAsyncLoader::rollbackStagedBatch(
    Rendering::AtlasManager &atlas_manager,
    Rendering::SpriteAtlasLUT *sprite_lut, bool mark_failed) {
  if (staged_batch_ids_.empty()) {
    return;
  }
  if (sprite_lut != nullptr && sprite_lut->isInitialized()) {
    sprite_lut->discardStagedIds(staged_batch_ids_);
  }
  for (uint32_t id : staged_batch_ids_) {
    atlas_manager.evictSprite(id);
    if (mark_failed) {
      failed_loads_.insert(id);
    }
  }
  staged_batch_ids_.clear();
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

  load_queue_->drainCompletedSprites(completed_scratch_);
  if (completed_scratch_.empty()) {
    return 0;
  }

  const uint64_t clear_generation = load_queue_->getClearGeneration();
  auto isResultStale = [&](const SpriteLoadQueue::LoadResult &r) noexcept {
    if (r.generation < clear_generation) {
      return true;
    }
    if (range_fence_.min_generation > 0u &&
        r.sprite_id >= range_fence_.min_id &&
        r.sprite_id < range_fence_.max_id_exclusive &&
        r.generation < range_fence_.min_generation) {
      return true;
    }
    return false;
  };

  const bool batch_ready =
      (atlas_manager.isInitialized() ||
       atlas_manager.initialize(*gpu_device_)) &&
      stager_.beginBatch(true);
  if (!batch_ready) {
    for (const auto &result : completed_scratch_) {
      if (!isResultStale(result)) {
        pending_loads_.erase(result.sprite_id);
      }
    }
    completed_scratch_.clear();
    return 0;
  }

  staged_batch_ids_.clear();
  size_t batch_uploaded = 0u;
  bool aborted = false;

  for (size_t i = 0; i < completed_scratch_.size(); ++i) {
    auto &result = completed_scratch_[i];
    if (isResultStale(result)) {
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

      const Rendering::AtlasRegion *region = atlas_manager.addSpriteFromStager(
          result.sprite_id, stager_, result.rgba_data.data(),
          static_cast<int>(result.width), static_cast<int>(result.height),
          copy_pass);
      if (region == nullptr) {
        failed_loads_.insert(result.sprite_id);
      } else {
        if (sprite_lut != nullptr && sprite_lut->isInitialized()) {
          sprite_lut->stageUpdate(result.sprite_id, *region);
        }
        staged_batch_ids_.push_back(result.sprite_id);

        if (stager_.pendingCount() >=
            static_cast<size_t>(Config::Performance::MAX_SPRITES_PER_UPLOAD)) {
          if (!flushTransfers(sprite_lut, copy_pass, false)) {
            rollbackStagedBatch(atlas_manager, sprite_lut, true);
            pending_loads_.erase(result.sprite_id);
            for (size_t rem = i + 1u; rem < completed_scratch_.size(); ++rem) {
              if (!isResultStale(completed_scratch_[rem])) {
                pending_loads_.erase(completed_scratch_[rem].sprite_id);
              }
            }
            aborted = true;
            break;
          }
          batch_uploaded += staged_batch_ids_.size();
          staged_batch_ids_.clear();
          if (!stager_.beginBatch(true)) {
            spdlog::error("SpriteAsyncLoader: failed to reopen stager batch");
            pending_loads_.erase(result.sprite_id);
            for (size_t rem = i + 1u; rem < completed_scratch_.size(); ++rem) {
              if (!isResultStale(completed_scratch_[rem])) {
                pending_loads_.erase(completed_scratch_[rem].sprite_id);
              }
            }
            aborted = true;
            break;
          }
        }
      }
    } else {
      failed_loads_.insert(result.sprite_id);
    }

    pending_loads_.erase(result.sprite_id);
  }

  completed_scratch_.clear();
  if (!aborted) {
    if (flushTransfers(sprite_lut, copy_pass, true)) {
      batch_uploaded += staged_batch_ids_.size();
      staged_batch_ids_.clear();
    } else {
      rollbackStagedBatch(atlas_manager, sprite_lut, true);
    }
  } else if (batch_uploaded > 0u) {
    // Flush LUT updates for earlier batches that already succeeded before abort.
    (void)flushTransfers(sprite_lut, copy_pass, true);
  }
  return batch_uploaded;
}

void SpriteAsyncLoader::request(const std::vector<uint32_t> &sprite_ids) {
  if (!initialized_ || !load_queue_) {
    return;
  }

  request_scratch_.clear();
  if (request_scratch_.capacity() < sprite_ids.size()) {
    request_scratch_.reserve(sprite_ids.size());
  }

  for (uint32_t id : sprite_ids) {
    if (id == 0 || failed_loads_.contains(id)) {
      continue;
    }
    if (pending_loads_.insert(id)) {
      request_scratch_.push_back(id);
    }
  }

  if (!request_scratch_.empty()) {
    load_queue_->requestSprites(request_scratch_);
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

size_t SpriteAsyncLoader::getFailedCount() const {
  return failed_loads_.size();
}

void SpriteAsyncLoader::clear() {
  pending_loads_.clear();
  failed_loads_.clear();
  request_scratch_.clear();
  completed_scratch_.clear();
  staged_batch_ids_.clear();
  range_fence_ = {};
  if (load_queue_) {
    load_queue_->clearPending();
  }
  stager_.reset();
}

void SpriteAsyncLoader::clearRange(uint32_t min_id, uint32_t max_id_exclusive) {
  if (min_id >= max_id_exclusive) {
    return;
  }
  auto eraseRange = [min_id, max_id_exclusive](Core::FlatHashSet<uint32_t> &set) {
    if (set.empty()) {
      return;
    }
    std::vector<uint32_t> to_erase;
    set.forEach([&](uint32_t id) {
      if (id >= min_id && id < max_id_exclusive) {
        to_erase.push_back(id);
      }
    });
    for (uint32_t id : to_erase) {
      set.erase(id);
    }
  };
  eraseRange(pending_loads_);
  eraseRange(failed_loads_);
  if (load_queue_) {
    const uint64_t next_gen =
        load_queue_->cancelRangeAndBumpGeneration(min_id, max_id_exclusive);
    range_fence_ = RangeGenerationFence{
        .min_id = min_id,
        .max_id_exclusive = max_id_exclusive,
        .min_generation = next_gen,
    };
  }
}

} // namespace MapEditor::Services
