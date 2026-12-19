#include "Services/AsyncClientDetector.h"

#include <exception>
#include <utility>

#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Services {

AsyncClientDetector::~AsyncClientDetector() {
  shutdown();
}

uint64_t AsyncClientDetector::submit(AsyncDetectionRequest request) {
  std::lock_guard lock(mutex_);
  if (stopping_) {
    stopping_ = false;
  }
  ensureWorkerStartedLocked();

  const uint64_t req_id = ++latest_request_id_;
  completed_.reset();
  pending_ = QueuedJob{
      .request_id = req_id,
      .request = std::move(request),
  };
  cv_.notify_one();
  return req_id;
}

uint64_t AsyncClientDetector::submit(
    std::filesystem::path client_path,
    std::vector<ClientVersionHint> hints,
    std::string metadata_file,
    std::string sprites_file,
    std::filesystem::path bundled_data_root,
    uint32_t target_client_index) {
  return submit(AsyncDetectionRequest{
      .client_path = std::move(client_path),
      .metadata_file = std::move(metadata_file),
      .sprites_file = std::move(sprites_file),
      .hints = std::move(hints),
      .bundled_data_root = std::move(bundled_data_root),
      .target_client_index = target_client_index,
  });
}

void AsyncClientDetector::cancel() {
  std::lock_guard lock(mutex_);
  ++latest_request_id_;
  pending_.reset();
  completed_.reset();
}

std::optional<AsyncDetectionCompleted> AsyncClientDetector::process() {
  std::lock_guard lock(mutex_);
  if (!completed_.has_value()) {
    return std::nullopt;
  }
  if (completed_->request_id != latest_request_id_) {
    completed_.reset();
    return std::nullopt;
  }
  auto result = std::move(completed_);
  completed_.reset();
  return result;
}

bool AsyncClientDetector::isBusy() const noexcept {
  std::lock_guard lock(mutex_);
  return pending_.has_value() ||
         (active_request_id_ != 0u && active_request_id_ == latest_request_id_);
}

uint64_t AsyncClientDetector::latestRequestId() const noexcept {
  std::lock_guard lock(mutex_);
  return latest_request_id_;
}

void AsyncClientDetector::shutdown() {
  std::thread to_join;
  {
    std::lock_guard lock(mutex_);
    if (!worker_.joinable()) {
      pending_.reset();
      completed_.reset();
      active_request_id_ = 0;
      return;
    }
    stopping_ = true;
    ++latest_request_id_;
    pending_.reset();
    completed_.reset();
    to_join = std::move(worker_);
  }
  cv_.notify_all();
  if (to_join.joinable()) {
    to_join.join();
  }
}

void AsyncClientDetector::ensureWorkerStartedLocked() {
  if (!worker_.joinable()) {
    worker_ = std::thread(&AsyncClientDetector::workerLoop, this);
  }
}

void AsyncClientDetector::workerLoop() {
  while (true) {
    QueuedJob job;
    {
      std::unique_lock lock(mutex_);
      cv_.wait(lock, [this]() { return stopping_ || pending_.has_value(); });
      if (stopping_) {
        active_request_id_ = 0;
        return;
      }
      job = std::move(*pending_);
      pending_.reset();
      active_request_id_ = job.request_id;
    }

    DetailedAssetDetection detected;
    try {
      detected = ClientAssetDetector::detectDetailed(
          job.request.client_path,
          job.request.metadata_file,
          job.request.sprites_file,
          job.request.hints,
          job.request.bundled_data_root);
    } catch (const std::exception &e) {
      spdlog::error("AsyncClientDetector worker exception: {}", e.what());
      detected.fatal_error = std::string("Detection failed: ") + e.what();
      detected.base.warnings.push_back(detected.fatal_error);
    }

    {
      std::lock_guard lock(mutex_);
      active_request_id_ = 0;
      if (!stopping_ && job.request_id == latest_request_id_) {
        completed_ = AsyncDetectionCompleted{
            .request_id = job.request_id,
            .target_client_index = job.request.target_client_index,
            .client_path = std::move(job.request.client_path),
            .result = std::move(detected),
        };
      }
    }
  }
}

} // namespace Services
} // namespace MapEditor
