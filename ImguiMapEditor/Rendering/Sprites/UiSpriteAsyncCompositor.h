#pragma once

#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Sprites/SpriteFrameCache.h"
#include "Rendering/Sprites/UiOutfitSpriteCompositor.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <variant>
#include <vector>

namespace MapEditor::Services {

struct ItemSpriteLayout {
  static constexpr size_t kInlineSpriteCapacity = 16u;

  uint8_t width = 1;
  uint8_t height = 1;
  uint8_t layers = 1;
  uint8_t pattern_x = 1;
  uint8_t pattern_y = 1;
  uint8_t pattern_z = 1;
  uint8_t frames = 1;
  uint8_t ui_pat_x = 0;
  uint8_t ui_pat_y = 0;
  uint8_t ui_pat_z = 0;
  int requested_frame = 0;
  std::array<uint32_t, kInlineSpriteCapacity> inline_sprites{};
  std::vector<uint32_t> overflow_sprites;
  size_t sprite_count = 0;

  [[nodiscard]] static ItemSpriteLayout
  fromItemType(const Domain::ItemType &type, uint8_t pat_x, uint8_t pat_y,
               uint8_t pat_z, int frame);

  [[nodiscard]] uint32_t spriteAt(size_t index) const noexcept {
    if (index >= sprite_count) {
      return 0u;
    }
    return (index < kInlineSpriteCapacity)
               ? inline_sprites[index]
               : overflow_sprites[index - kInlineSpriteCapacity];
  }
};

[[nodiscard]] SpriteFrame
composeItemFrameFromLayout(IO::ISpriteSource *src,
                           const ItemSpriteLayout &layout);

class UiSpriteAsyncCompositor {
public:
  static constexpr size_t kMaxPendingJobs = 512u;

  struct CompletedFrame {
    uint64_t key = 0;
    SpriteFrame frame;
  };

  explicit UiSpriteAsyncCompositor(
      std::shared_ptr<IO::ISpriteSource> sprite_source);
  ~UiSpriteAsyncCompositor();

  UiSpriteAsyncCompositor(const UiSpriteAsyncCompositor &) = delete;
  UiSpriteAsyncCompositor &operator=(const UiSpriteAsyncCompositor &) = delete;
  UiSpriteAsyncCompositor(UiSpriteAsyncCompositor &&) = delete;
  UiSpriteAsyncCompositor &operator=(UiSpriteAsyncCompositor &&) = delete;

  void enqueueItem(uint64_t key, ItemSpriteLayout layout, bool high_priority);
  void enqueueOutfit(uint64_t key, OutfitComposeSpec spec, bool high_priority);
  void drainCompleted(std::vector<CompletedFrame> &out);
  void cancelAll();

  [[nodiscard]] bool hasWorkers() const noexcept {
    return workers_started_.load(std::memory_order_acquire);
  }

private:
  using JobPayload = std::variant<ItemSpriteLayout, OutfitComposeSpec>;

  struct Job {
    uint64_t key = 0;
    uint64_t epoch = 0;
    JobPayload payload;
  };

  [[nodiscard]] bool canRunAsync() const noexcept;
  void enqueueJob(uint64_t key, JobPayload payload, bool high_priority);
  void startWorkersLocked();
  void workerLoop();

  std::shared_ptr<IO::ISpriteSource> sprite_source_;
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::vector<std::thread> workers_;
  std::deque<Job> high_prio_jobs_;
  std::deque<Job> normal_prio_jobs_;
  std::unordered_set<uint64_t> in_flight_keys_;
  std::vector<CompletedFrame> completed_;
  uint64_t cancel_epoch_ = 0;
  bool stop_ = false;
  std::atomic<bool> workers_started_{false};
};

} // namespace MapEditor::Services
