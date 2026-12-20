#include "SpriteLoadQueue.h"
#include <algorithm>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Services {

namespace {
constexpr size_t kBatchSize = 24;
}

SpriteLoadQueue::SpriteLoadQueue(size_t thread_count) {
  workers_.reserve(thread_count);
  for (size_t i = 0; i < thread_count; ++i) {
    workers_.emplace_back(&SpriteLoadQueue::workerLoop, this);
  }
  spdlog::info("SpriteLoadQueue: Started {} worker threads", thread_count);
}

SpriteLoadQueue::~SpriteLoadQueue() { shutdown(); }

void SpriteLoadQueue::setLoader(SpriteLoader loader) {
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
        request_batches_.back().sprite_ids.size() < kBatchSize) {
      request_batches_.back().sprite_ids.push_back(sprite_id);
    } else {
      RequestBatch batch;
      batch.generation = gen;
      batch.sprite_ids.reserve(kBatchSize);
      batch.sprite_ids.push_back(sprite_id);
      request_batches_.push_back(std::move(batch));
    }
  }
  request_cv_.notify_one();
}

void SpriteLoadQueue::requestSprites(const std::vector<uint32_t> &sprite_ids) {
  if (sprite_ids.empty())
    return;

  // Sort sprite IDs so consecutive IDs (which share the same Protobuf .bmp.lzma
  // sheet) are grouped into the same worker batch instead of causing multiple
  // worker threads to contend on single-flight sheet decodes.
  std::vector<uint32_t> sorted;
  sorted.reserve(sprite_ids.size());
  for (uint32_t id : sprite_ids) {
    if (id != 0) {
      sorted.push_back(id);
    }
  }
  if (sorted.empty())
    return;
  std::sort(sorted.begin(), sorted.end());
  sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

  {
    std::lock_guard<std::mutex> lock(request_mutex_);
    const uint64_t gen = generation_.load(std::memory_order_acquire);
    for (size_t i = 0; i < sorted.size(); i += kBatchSize) {
      const size_t end = std::min(i + kBatchSize, sorted.size());
      request_batches_.push_back(RequestBatch{
          gen,
          std::vector<uint32_t>(sorted.begin() + static_cast<ptrdiff_t>(i),
                                sorted.begin() + static_cast<ptrdiff_t>(end))});
    }
  }
  request_cv_.notify_all();
}

std::vector<SpriteLoadQueue::LoadResult>
SpriteLoadQueue::getCompletedSprites() {
  std::vector<LoadResult> result;
  {
    std::lock_guard<std::mutex> lock(completed_mutex_);
    const uint64_t gen = generation_.load(std::memory_order_acquire);
    result = std::move(completed_);
    completed_.clear();
    std::erase_if(result,
                  [gen](const LoadResult &r) { return r.generation != gen; });
  }
  return result;
}

void SpriteLoadQueue::clearPending() {
  // Lock order: request_mutex_ -> completed_mutex_ (matches workerLoop never
  // holding both simultaneously).
  std::lock_guard<std::mutex> req_lock(request_mutex_);
  generation_.fetch_add(1, std::memory_order_acq_rel);
  request_batches_.clear();
  std::lock_guard<std::mutex> comp_lock(completed_mutex_);
  completed_.clear();
}

void SpriteLoadQueue::shutdown() {
  if (shutdown_.exchange(true)) {
    return;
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

  while (!shutdown_) {
    RequestBatch batch;
    {
      std::unique_lock<std::mutex> lock(request_mutex_);
      request_cv_.wait(
          lock, [this] { return shutdown_ || !request_batches_.empty(); });

      if (shutdown_ && request_batches_.empty()) {
        return;
      }

      if (!request_batches_.empty()) {
        batch = std::move(request_batches_.front());
        request_batches_.pop_front();
      }
    }

    if (batch.sprite_ids.empty() ||
        batch.generation != generation_.load(std::memory_order_acquire))
      continue;

    local_results.clear();
    for (uint32_t sprite_id : batch.sprite_ids) {
      if (batch.generation != generation_.load(std::memory_order_acquire))
        break;
      if (sprite_id == 0)
        continue;

      LoadResult result;
      result.sprite_id = sprite_id;
      result.generation = batch.generation;

      if (loader_) {
        try {
          auto decoded = loader_(sprite_id);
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
        }
      }
      local_results.push_back(std::move(result));
    }

    if (!local_results.empty()) {
      std::lock_guard<std::mutex> lock(completed_mutex_);
      if (batch.generation == generation_.load(std::memory_order_acquire)) {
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
