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
    if (!request_batches_.empty() &&
        request_batches_.back().size() < kBatchSize) {
      request_batches_.back().push_back(sprite_id);
    } else {
      std::vector<uint32_t> batch;
      batch.reserve(kBatchSize);
      batch.push_back(sprite_id);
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
    for (size_t i = 0; i < sorted.size(); i += kBatchSize) {
      const size_t end = std::min(i + kBatchSize, sorted.size());
      request_batches_.emplace_back(
          sorted.begin() + static_cast<ptrdiff_t>(i),
          sorted.begin() + static_cast<ptrdiff_t>(end));
    }
  }
  request_cv_.notify_all();
}

std::vector<SpriteLoadQueue::LoadResult>
SpriteLoadQueue::getCompletedSprites() {
  std::vector<LoadResult> result;
  {
    std::lock_guard<std::mutex> lock(completed_mutex_);
    result = std::move(completed_);
    completed_.clear();
  }
  return result;
}

void SpriteLoadQueue::clearPending() {
  std::lock_guard<std::mutex> lock(request_mutex_);
  request_batches_.clear();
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
    std::vector<uint32_t> batch;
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

    if (batch.empty())
      continue;

    local_results.clear();
    for (uint32_t sprite_id : batch) {
      if (sprite_id == 0)
        continue;

      LoadResult result;
      result.sprite_id = sprite_id;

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
      completed_.reserve(completed_.size() + local_results.size());
      for (auto &r : local_results) {
        completed_.push_back(std::move(r));
      }
    }
  }
}

} // namespace Services
} // namespace MapEditor
