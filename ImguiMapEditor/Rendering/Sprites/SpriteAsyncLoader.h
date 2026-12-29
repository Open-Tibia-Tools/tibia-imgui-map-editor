#pragma once

#include "Core/FlatHashMap.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Core/SpriteUploadStager.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/ISpriteAtlasUploader.h"
#include "SpriteAlphaMaskCache.h"
#include "SpriteLoadQueue.h"
#include <SDL3/SDL_gpu.h>
#include <memory>
#include <vector>

namespace MapEditor::Rendering {
class GpuDevice;
}

namespace MapEditor::Services {

/**
 * Handles the async loading pipeline for sprites.
 * Orchestrates background decoding (SpriteLoadQueue) and batched GPU upload
 * via SpriteUploadStager (or a custom ISpriteAtlasUploader for headless tests).
 */
class SpriteAsyncLoader {
public:
  using DataLoader = SpriteLoadQueue::SpriteLoader;

  SpriteAsyncLoader() = default;
  ~SpriteAsyncLoader();

  SpriteAsyncLoader(const SpriteAsyncLoader &) = delete;
  SpriteAsyncLoader &operator=(const SpriteAsyncLoader &) = delete;

  bool initialize(size_t worker_threads, DataLoader loader);

  bool initialize(size_t worker_threads,
                  std::shared_ptr<IO::ISpriteSource> sprite_source);

  void setGpuDevice(Rendering::GpuDevice *device);

  size_t process(Rendering::AtlasManager &atlas_manager,
                 Rendering::SpriteAtlasLUT *sprite_lut,
                 Rendering::SpriteAlphaMaskCache *alpha_mask_cache = nullptr,
                 SDL_GPUCopyPass *copy_pass = nullptr);

  size_t process(Rendering::ISpriteAtlasUploader &uploader,
                 Rendering::SpriteAlphaMaskCache *alpha_mask_cache = nullptr,
                 SDL_GPUCopyPass *copy_pass = nullptr);

  void request(const std::vector<uint32_t> &sprite_ids);
  void request(uint32_t sprite_id);

  [[nodiscard]] bool isPending(uint32_t sprite_id) const;
  [[nodiscard]] bool isFailed(uint32_t sprite_id) const;
  [[nodiscard]] size_t getPendingCount() const;

  void clear();

  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

private:
  std::unique_ptr<SpriteLoadQueue> load_queue_;
  Rendering::GpuDevice *gpu_device_ = nullptr;
  Rendering::SpriteUploadStager stager_;
  Core::FlatHashSet<uint32_t> pending_loads_;
  Core::FlatHashSet<uint32_t> failed_loads_;
  bool initialized_ = false;
};

} // namespace MapEditor::Services
