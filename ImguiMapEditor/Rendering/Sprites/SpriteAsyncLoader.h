#pragma once

#include <functional>
#include <memory>
#include <unordered_set>
#include <vector>

// INTENTIONAL LAYER EXCEPTION: SpriteAsyncLoader is the designated boundary
// between CPU sprite data and GPU uploads. It owns Rendering::PixelBufferObject
// (the PBO fence-sync boundary) and receives AtlasManager/SpriteAtlasLUT
// references to drive glTexSubImage* uploads. All GL calls happen inside
// process() on the main thread via the frame-tick contract.
#include "Core/FlatHashMap.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Core/PixelBufferObject.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "SpriteAlphaMaskCache.h"
#include "SpriteLoadQueue.h"
#include <concepts>
#include <type_traits>
#include <utility>

namespace MapEditor {
namespace Services {

/**
 * Handles the async loading pipeline for sprites.
 * Orchestrates the flow of data from background threads (SpriteLoadQueue)
 * to GPU staging (PixelBufferObject) and finally to the Texture Atlas.
 *
 * Extracted from SpriteManager to separate pipeline orchestration from
 * high-level sprite management.
 */
class SpriteAsyncLoader {
public:
  using DataLoader = SpriteLoadQueue::SpriteLoader;

  SpriteAsyncLoader() = default;
  ~SpriteAsyncLoader();

  // Non-copyable
  SpriteAsyncLoader(const SpriteAsyncLoader &) = delete;
  SpriteAsyncLoader &operator=(const SpriteAsyncLoader &) = delete;

  /**
   * Initialize the loader components (Queue, PBO).
   * @param worker_threads Number of background threads
   * @param loader Callback to load decoded sprite data
   * @return true if successful
   */
  bool initialize(size_t worker_threads, DataLoader loader);

  /**
   * Initialize using an ISpriteSource directly.
   */
  bool initialize(size_t worker_threads,
                  std::shared_ptr<IO::ISpriteSource> sprite_source);

  /**
   * Adapter overload for legacy 32x32 RGBA loaders returning vector<uint8_t>.
   */
  template <typename F>
    requires std::invocable<F, uint32_t> &&
             (!std::is_convertible_v<std::invoke_result_t<F, uint32_t>,
                                     std::optional<IO::DecodedSprite>>) &&
             std::is_convertible_v<std::invoke_result_t<F, uint32_t>,
                                   std::vector<uint8_t>>
  bool initialize(size_t worker_threads, F &&legacy_loader) {
    return initialize(
        worker_threads,
        DataLoader([fn = std::forward<F>(legacy_loader)](
                       uint32_t id) -> std::optional<IO::DecodedSprite> {
          auto rgba = fn(id);
          if (rgba.empty()) {
            return std::nullopt;
          }
          IO::DecodedSprite decoded;
          decoded.width = 32;
          decoded.height = 32;
          decoded.rgba_data = std::move(rgba);
          return decoded;
        }));
  }

  /**
   * Process completed loads from the queue and upload to atlas.
   * Call once per frame.
   * @param atlas_manager Atlas to upload to
   * @param sprite_lut Optional LUT to update with new regions
   * @return Number of sprites uploaded this frame
   */
  size_t process(Rendering::AtlasManager &atlas_manager,
                 Rendering::SpriteAtlasLUT *sprite_lut,
                 Rendering::SpriteAlphaMaskCache *alpha_mask_cache = nullptr);

  /**
   * Request async load of multiple sprites.
   * Filters out already pending requests.
   * @param sprite_ids List of IDs to load
   */
  void request(const std::vector<uint32_t> &sprite_ids);

  /**
   * Request async load of a single sprite.
   * @param sprite_id ID to load
   */
  void request(uint32_t sprite_id);

  bool isPending(uint32_t sprite_id) const;
  bool isFailed(uint32_t sprite_id) const;

  size_t getPendingCount() const;

  /**
   * Clear all pending state.
   */
  void clear();

  /**
   * Check if async loading is initialized.
   */
  bool isInitialized() const { return initialized_; }

private:
  std::unique_ptr<SpriteLoadQueue> load_queue_;
  std::unique_ptr<Rendering::PixelBufferObject> pbo_;
  Core::FlatHashSet<uint32_t> pending_loads_;
  Core::FlatHashSet<uint32_t> failed_loads_;
  bool initialized_ = false;
};

} // namespace Services
} // namespace MapEditor
