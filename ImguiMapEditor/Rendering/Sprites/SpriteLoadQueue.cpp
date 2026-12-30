#include "SpriteLoadQueue.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor {
namespace Services {

SpriteLoadQueue::SpriteLoadQueue(size_t thread_count, SpriteLoader loader)
    : loader_(std::move(loader)) {
  workers_.reserve(thread_count);
  for (size_t i = 0; i < thread_count; ++i) {
    workers_.emplace_back(&SpriteLoadQueue::workerLoop, this);
  }
  spdlog::info("SpriteLoadQueue: Started {} worker threads", thread_count);
}

SpriteLoadQueue::~SpriteLoadQueue() { shutdown(); }

void SpriteLoadQueue::setLoader(SpriteLoader loader) {
  std::lock_guard<std::mutex> lock(request_mutex_);
  loader_ = std::move(loader);
}

void SpriteLoadQueue::requestSprite(uint32_t sprite_id) {
  if (sprite_id == 0)
    return;
  {
    std::lock_guard<std::mutex> lock(request_mutex_);
    const uint64_t gen = generation_.load(std::memory_order_acquire);
    if (!request_batches_.empty() &&
        request_batches_.back().generation == gen &&
        request_batches_.back().count < kBatchSize) {
      auto &back = request_batches_.back();
      back.sprite_ids[back.count++] = sprite_id;
    } else {
      RequestBatch batch;
      batch.generation = gen;
      batch.sprite_ids[0] = sprite_id;
      batch.count = 1;
      request_batches_.push_back(batch);
    }
  }
  request_cv_.notify_one();
}

void SpriteLoadQueue::requestSprites(std::span<const uint32_t> sprite_ids) {
  if (sprite_ids.empty())
    return;

  // Sort sprite IDs so consecutive IDs (which share the same Protobuf .bmp.lzma
  // sheet) are grouped into the same worker batch instead of causing multiple
  // worker threads to contend on single-flight sheet decodes.
  sort_scratch_.clear();
  if (sort_scratch_.capacity() < sprite_ids.size()) {
    sort_scratch_.reserve(sprite_ids.size());
  }
  for (uint32_t id : sprite_ids) {
    if (id != 0) {
      sort_scratch_.push_back(id);
    }
  }
  if (sort_scratch_.empty())
    return;
  std::sort(sort_scratch_.begin(), sort_scratch_.end());
  sort_scratch_.erase(std::unique(sort_scratch_.begin(), sort_scratch_.end()),
                      sort_scratch_.end());

  {
    std::lock_guard<std::mutex> lock(request_mutex_);
    const uint64_t gen = generation_.load(std::memory_order_acquire);
    for (size_t i = 0; i < sort_scratch_.size(); i += kBatchSize) {
      const size_t batch_len =
          std::min(kBatchSize, sort_scratch_.size() - i);
      RequestBatch batch;
      batch.generation = gen;
      batch.count = static_cast<uint8_t>(batch_len);
      std::copy_n(sort_scratch_.data() + i, batch_len,
                  batch.sprite_ids.data());
      request_batches_.push_back(batch);
    }
  }
  request_cv_.notify_all();
}

void SpriteLoadQueue::drainCompletedSprites(std::vector<LoadResult> &out) {
  out.clear();
  {
    std::lock_guard<std::mutex> lock(completed_mutex_);
    const uint64_t min_gen = clear_generation_.load(std::memory_order_acquire);
    std::swap(out, completed_);
    std::erase_if(out, [min_gen](const LoadResult &r) {
      return r.generation < min_gen;
    });
  }
}

void SpriteLoadQueue::clearPending() {
  // Lock order: request_mutex_ -> completed_mutex_ (matches workerLoop never
  // holding both simultaneously).
  std::lock_guard<std::mutex> req_lock(request_mutex_);
  const uint64_t next_gen = generation_.fetch_add(1, std::memory_order_acq_rel) + 1u;
  clear_generation_.store(next_gen, std::memory_order_release);
  request_batches_.clear();
  std::lock_guard<std::mutex> comp_lock(completed_mutex_);
  completed_.clear();
}

uint64_t SpriteLoadQueue::cancelRangeAndBumpGeneration(
    uint32_t min_id, uint32_t max_id_exclusive) {
  std::lock_guard<std::mutex> req_lock(request_mutex_);
  const uint64_t next_gen =
      generation_.fetch_add(1, std::memory_order_acq_rel) + 1u;
  for (auto &batch : request_batches_) {
    uint8_t write_idx = 0;
    for (uint8_t i = 0; i < batch.count; ++i) {
      const uint32_t id = batch.sprite_ids[i];
      if (id < min_id || id >= max_id_exclusive) {
        batch.sprite_ids[write_idx++] = id;
      }
    }
    batch.count = write_idx;
  }
  std::erase_if(request_batches_,
                [](const RequestBatch &b) { return b.count == 0; });
  std::lock_guard<std::mutex> comp_lock(completed_mutex_);
  std::erase_if(completed_, [min_id, max_id_exclusive](const LoadResult &r) {
    return r.sprite_id >= min_id && r.sprite_id < max_id_exclusive;
  });
  return next_gen;
}

void SpriteLoadQueue::shutdown() {
  {
    std::lock_guard<std::mutex> lock(request_mutex_);
    if (shutdown_.exchange(true, std::memory_order_acq_rel)) {
      return;
    }
    request_batches_.clear();
  }
  request_cv_.notify_all();
  for (auto &worker : workers_) {
    if (worker.joinable()) {
      worker.join();
    }
  }
  workers_.clear();
  spdlog::debug("SpriteLoadQueue: Shutdown complete");
}

void SpriteLoadQueue::workerLoop() {
  std::vector<LoadResult> local_results;
  local_results.reserve(kBatchSize);

  while (!shutdown_.load(std::memory_order_acquire)) {
    RequestBatch batch;
    SpriteLoader local_loader;
    {
      std::unique_lock<std::mutex> lock(request_mutex_);
      request_cv_.wait(lock, [this] {
        return shutdown_.load(std::memory_order_acquire) ||
               !request_batches_.empty();
      });

      if (shutdown_.load(std::memory_order_acquire)) {
        return;
      }

      if (!request_batches_.empty()) {
        batch = request_batches_.front();
        request_batches_.pop_front();
        local_loader = loader_;
      }
    }

    if (batch.count == 0 ||
        batch.generation < clear_generation_.load(std::memory_order_acquire)) {
      continue;
    }

    local_results.clear();
    for (uint8_t idx = 0; idx < batch.count; ++idx) {
      if (shutdown_.load(std::memory_order_acquire) ||
          batch.generation < clear_generation_.load(std::memory_order_acquire)) {
        break;
      }
      const uint32_t sprite_id = batch.sprite_ids[idx];
      if (sprite_id == 0)
        continue;

      LoadResult result;
      result.sprite_id = sprite_id;
      result.generation = batch.generation;

      if (local_loader) {
        try {
          auto decoded = local_loader(sprite_id);
          if (decoded && decoded->valid()) {
            result.width = decoded->width;
            result.height = decoded->height;
            result.rgba_data = std::move(decoded->rgba_data);
            result.success = true;
          }
        } catch (const std::exception &e) {
          spdlog::error("SpriteLoadQueue: Exception loading sprite {}: {}",
                        sprite_id, e.what());
          result.success = false;
        } catch (...) {
          spdlog::error("SpriteLoadQueue: Unknown exception loading sprite {}",
                        sprite_id);
          result.success = false;
        }
      }
      local_results.push_back(std::move(result));
    }

    if (!local_results.empty() && !shutdown_.load(std::memory_order_acquire)) {
      std::lock_guard<std::mutex> lock(completed_mutex_);
      if (batch.generation >=
          clear_generation_.load(std::memory_order_acquire)) {
        completed_.reserve(completed_.size() + local_results.size());
        for (auto &r : local_results) {
          completed_.push_back(std::move(r));
        }
      }
    }
  }
}

} // namespace Services
} // namespace MapEditor
