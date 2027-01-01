#pragma once

#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace MapEditor::IO {

/**
 * Multi-threaded single-member RFC 1952 GZIP writer (pigz-style raw DEFLATE
 * blocks joined with Z_SYNC_FLUSH and crc32_combine()).
 *
 * Streams <= kBlockBytes run synchronously on the caller thread with zero
 * worker threads spawned. Larger streams compress 2 MiB blocks in parallel
 * while keeping in-flight memory bounded and emitting blocks strictly in order.
 */
class ParallelGzipWriter {
public:
  static constexpr size_t kBlockBytes = 2u * 1024u * 1024u;

  explicit ParallelGzipWriter(std::FILE *file, size_t max_workers = 0);
  ~ParallelGzipWriter();

  ParallelGzipWriter(const ParallelGzipWriter &) = delete;
  ParallelGzipWriter &operator=(const ParallelGzipWriter &) = delete;
  ParallelGzipWriter(ParallelGzipWriter &&) = delete;
  ParallelGzipWriter &operator=(ParallelGzipWriter &&) = delete;

  [[nodiscard]] bool write(std::span<const uint8_t> data);
  [[nodiscard]] bool finish();
  void abort() noexcept;

  [[nodiscard]] bool isOk() const noexcept { return !error_; }
  [[nodiscard]] const std::string &getError() const noexcept {
    return error_message_;
  }

private:
  struct BlockJob {
    uint64_t seq = 0;
    std::vector<uint8_t> raw;
    bool is_final = false;
  };

  struct CompletedBlock {
    std::vector<uint8_t> compressed;
    std::vector<uint8_t> raw_recycled;
    unsigned long crc = 0;
    size_t raw_len = 0;
  };

  bool startWorkers();
  void workerLoop();
  bool submitBlock(std::vector<uint8_t> raw, bool is_final);
  void drainReadyLocked(std::unique_lock<std::mutex> &lock);
  void joinWorkers() noexcept;
  bool writeAllToFile(const uint8_t *data, size_t size);
  bool writeGzipHeader();
  bool writeGzipTrailer(uint32_t crc, uint64_t total_in);
  bool finishSingleThreaded();
  std::vector<uint8_t> acquireRawBuffer();
  void setError(std::string message);

  std::FILE *file_ = nullptr;
  size_t num_workers_ = 2;
  size_t max_in_flight_ = 4;

  std::vector<uint8_t> staging_;
  bool header_written_ = false;
  bool workers_started_ = false;
  bool finished_ = false;
  bool error_ = false;
  std::string error_message_;

  unsigned long total_crc_ = 0;
  uint64_t total_in_ = 0;

  std::mutex mutex_;
  std::condition_variable cv_work_;
  std::condition_variable cv_done_;
  std::deque<BlockJob> jobs_;
  std::unordered_map<uint64_t, CompletedBlock> completed_;
  std::vector<std::vector<uint8_t>> free_raw_;
  std::vector<std::vector<uint8_t>> free_comp_;
  uint64_t next_seq_ = 0;
  uint64_t next_write_seq_ = 0;
  bool no_more_jobs_ = false;
  bool aborted_ = false;
  bool worker_failed_ = false;
  std::string worker_error_;

  std::vector<std::thread> workers_;
};

} // namespace MapEditor::IO
