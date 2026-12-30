#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

namespace MapEditor::Core {

class ScopedOwner;

/**
 * Weak generation token bound to a ScopedOwner.
 * Callbacks or queued UI prompts bound to an invalidated token are dropped
 * safely so late async/modal responses never touch destroyed owners.
 *
 * Threading contract:
 *  - isAlive() performs lock-free atomic loads and is data-race-free from any
 *    thread.
 *  - Checking isAlive() before invoking a callback on a raw owner pointer is
 *    TOCTOU-free ONLY when both ~ScopedOwner()/cancelPending() and callback
 *    dispatch execute on the main thread.
 */
class ScopedOwnerToken {
public:
  ScopedOwnerToken() = default;

  [[nodiscard]] bool isAlive() const noexcept {
    if (expected_generation_ == 0u) {
      return false;
    }
    const auto ptr = generation_.lock();
    return ptr && ptr->load(std::memory_order_acquire) == expected_generation_;
  }

  [[nodiscard]] bool isBound() const noexcept {
    return expected_generation_ != 0u && !generation_.expired();
  }

private:
  friend class ScopedOwner;

  ScopedOwnerToken(
      const std::shared_ptr<const std::atomic<uint64_t>> &generation,
      uint64_t expected_generation) noexcept
      : generation_(generation), expected_generation_(expected_generation) {}

  std::weak_ptr<const std::atomic<uint64_t>> generation_;
  uint64_t expected_generation_ = 0;
};

/**
 * RAII cancellation owner for async callbacks and queued modal choices.
 * Destroying or calling cancelPending() atomically advances the generation so
 * every previously issued ScopedOwnerToken immediately becomes invalid.
 */
class ScopedOwner {
public:
  ScopedOwner() : generation_(std::make_shared<std::atomic<uint64_t>>(1u)) {}

  ~ScopedOwner() { cancelPending(); }

  ScopedOwner(const ScopedOwner &) = delete;
  ScopedOwner &operator=(const ScopedOwner &) = delete;
  ScopedOwner(ScopedOwner &&) = delete;
  ScopedOwner &operator=(ScopedOwner &&) = delete;

  void cancelPending() noexcept {
    if (generation_) {
      generation_->fetch_add(1u, std::memory_order_acq_rel);
    }
  }

  [[nodiscard]] ScopedOwnerToken token() const noexcept {
    return ScopedOwnerToken(
        generation_,
        generation_ ? generation_->load(std::memory_order_acquire) : 0u);
  }

private:
  std::shared_ptr<std::atomic<uint64_t>> generation_;
};

} // namespace MapEditor::Core
