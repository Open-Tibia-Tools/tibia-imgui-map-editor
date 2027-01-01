#include "IO/Compression/ParallelGzipWriter.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <system_error>
#ifndef ZLIB_CONST
#define ZLIB_CONST
#endif
#include <zlib.h>

namespace MapEditor::IO {
namespace {

constexpr size_t kOutChunkBytes = 64u * 1024u;
constexpr size_t kMaxZlibInChunk = 0x40000000u; // 1 GiB cap per uInt chunk
#ifdef _WIN32
constexpr uint8_t kGzipOsByte = 0x0Bu; // NTFS filesystem
#else
constexpr uint8_t kGzipOsByte = 0x03u; // Unix
#endif

constexpr std::array<uint8_t, 10> kGzipHeader{
    0x1Fu, 0x8Bu, 0x08u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, kGzipOsByte};

std::string formatErrno(int err) {
  return err == 0 ? std::string("unknown I/O error")
                  : Utils::formatErrorCode(
                        std::error_code(err, std::generic_category()));
}

void writeLeU32(uint8_t *dst, uint32_t value) noexcept {
  dst[0] = static_cast<uint8_t>(value & 0xFFu);
  dst[1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
  dst[2] = static_cast<uint8_t>((value >> 16) & 0xFFu);
  dst[3] = static_cast<uint8_t>((value >> 24) & 0xFFu);
}

struct DeflateStreamGuard {
  z_stream zs{};
  bool active = false;

  ~DeflateStreamGuard() {
    if (active) {
      deflateEnd(&zs);
      active = false;
    }
  }
};

uLong computeCrc32(const uint8_t *data, size_t size) noexcept {
  uLong crc = crc32(0L, Z_NULL, 0);
  size_t offset = 0;
  while (offset < size) {
    const uInt chunk =
        static_cast<uInt>(std::min(size - offset, kMaxZlibInChunk));
    crc = crc32(crc, reinterpret_cast<const Bytef *>(data + offset), chunk);
    offset += chunk;
  }
  return crc;
}

bool deflateBlockToVector(z_stream &zs, const std::vector<uint8_t> &raw,
                          bool is_final, std::vector<uint8_t> &out,
                          std::string &error_out) {
  const int reset_ret = deflateReset(&zs);
  if (reset_ret != Z_OK) {
    error_out =
        "zlib deflateReset failed (code " + std::to_string(reset_ret) + ")";
    return false;
  }

  out.clear();
  const size_t initial_cap = std::max<size_t>(raw.size() / 2u + 16384u, 65536u);
  if (out.capacity() < initial_cap) {
    out.reserve(initial_cap);
  }

  const int flush_mode = is_final ? Z_FINISH : Z_SYNC_FLUSH;
  zs.next_in = raw.empty() ? nullptr : reinterpret_cast<const Bytef *>(raw.data());
  zs.avail_in = static_cast<uInt>(raw.size());

  size_t produced = 0;
  while (true) {
    if (out.size() - produced < kOutChunkBytes) {
      out.resize(produced + kOutChunkBytes);
    }
    const size_t avail = out.size() - produced;
    zs.next_out = out.data() + produced;
    zs.avail_out = static_cast<uInt>(avail);

    const int ret = deflate(&zs, flush_mode);
    if (ret == Z_STREAM_ERROR) {
      error_out = "zlib deflate stream error";
      return false;
    }

    const size_t delta = avail - zs.avail_out;
    produced += delta;

    if (is_final) {
      if (ret == Z_STREAM_END) {
        break;
      }
      if (ret == Z_BUF_ERROR && delta == 0) {
        error_out = "zlib deflate stalled while finishing GZIP block";
        return false;
      }
    } else {
      if (zs.avail_in == 0 && zs.avail_out > 0) {
        break;
      }
      if (ret == Z_BUF_ERROR && delta == 0 && zs.avail_in > 0) {
        error_out = "zlib deflate stalled while compressing GZIP block";
        return false;
      }
    }
  }

  out.resize(produced);
  return true;
}

} // namespace

ParallelGzipWriter::ParallelGzipWriter(std::FILE *file, size_t max_workers)
    : file_(file) {
  if (!file_) {
    setError("GZIP output file handle is null");
    return;
  }
  const size_t hw = std::max<size_t>(1u, std::thread::hardware_concurrency());
  num_workers_ = (max_workers == 0u) ? std::clamp<size_t>(hw, 2u, 12u)
                                     : std::max<size_t>(1u, max_workers);
  max_in_flight_ = num_workers_ * 2u;
}

ParallelGzipWriter::~ParallelGzipWriter() {
  if (!finished_ && !aborted_) {
    abort();
  }
}

void ParallelGzipWriter::setError(std::string message) {
  error_ = true;
  if (error_message_.empty()) {
    error_message_ = std::move(message);
  }
}

bool ParallelGzipWriter::writeAllToFile(const uint8_t *data, size_t size) {
  if (!file_) {
    setError("GZIP output file handle is closed");
    return false;
  }
  if (size == 0) {
    return true;
  }
  errno = 0;
  if (std::fwrite(data, 1, size, file_) != size) {
    const int err = errno;
    setError("Failed writing compressed GZIP data: " + formatErrno(err));
    return false;
  }
  return true;
}

bool ParallelGzipWriter::writeGzipHeader() {
  if (header_written_) {
    return true;
  }
  if (!writeAllToFile(kGzipHeader.data(), kGzipHeader.size())) {
    return false;
  }
  header_written_ = true;
  return true;
}

bool ParallelGzipWriter::writeGzipTrailer(uint32_t crc, uint64_t total_in) {
  std::array<uint8_t, 8> trailer{};
  writeLeU32(trailer.data(), crc);
  writeLeU32(trailer.data() + 4, static_cast<uint32_t>(total_in & 0xFFFFFFFFULL));
  return writeAllToFile(trailer.data(), trailer.size());
}

std::vector<uint8_t> ParallelGzipWriter::acquireRawBuffer() {
  std::vector<uint8_t> buf;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!free_raw_.empty()) {
      buf = std::move(free_raw_.back());
      free_raw_.pop_back();
    }
  }
  buf.clear();
  if (buf.capacity() < kBlockBytes) {
    buf.reserve(kBlockBytes);
  }
  return buf;
}

bool ParallelGzipWriter::startWorkers() {
  if (workers_started_) {
    return true;
  }
  if (!writeGzipHeader()) {
    return false;
  }
  workers_started_ = true;
  workers_.reserve(num_workers_);
  for (size_t i = 0; i < num_workers_; ++i) {
    workers_.emplace_back(&ParallelGzipWriter::workerLoop, this);
  }
  return true;
}

void ParallelGzipWriter::workerLoop() {
  DeflateStreamGuard guard;
  const int init_ret =
      deflateInit2(&guard.zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                   Z_DEFAULT_STRATEGY);
  if (init_ret != Z_OK) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!worker_failed_) {
      worker_failed_ = true;
      worker_error_ =
          "zlib deflateInit2 failed (code " + std::to_string(init_ret) + ")";
    }
    cv_done_.notify_all();
    return;
  }
  guard.active = true;

  while (true) {
    BlockJob job;
    std::vector<uint8_t> comp;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_work_.wait(lock, [&]() {
        return aborted_ || !jobs_.empty() || no_more_jobs_;
      });
      if (aborted_ || (jobs_.empty() && no_more_jobs_)) {
        return;
      }
      job = std::move(jobs_.front());
      jobs_.pop_front();
      if (!free_comp_.empty()) {
        comp = std::move(free_comp_.back());
        free_comp_.pop_back();
      }
    }

    const size_t raw_len = job.raw.size();
    const uLong crc =
        raw_len > 0 ? computeCrc32(job.raw.data(), raw_len) : 0UL;

    std::string block_err;
    if (!deflateBlockToVector(guard.zs, job.raw, job.is_final, comp,
                              block_err)) {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!worker_failed_) {
        worker_failed_ = true;
        worker_error_ = std::move(block_err);
      }
      cv_done_.notify_all();
      return;
    }

    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (aborted_) {
        return;
      }
      completed_.emplace(job.seq,
                         CompletedBlock{
                             .compressed = std::move(comp),
                             .raw_recycled = std::move(job.raw),
                             .crc = crc,
                             .raw_len = raw_len,
                         });
    }
    cv_done_.notify_one();
  }
}

void ParallelGzipWriter::drainReadyLocked(std::unique_lock<std::mutex> &lock) {
  while (!error_ && !aborted_) {
    const auto it = completed_.find(next_write_seq_);
    if (it == completed_.end()) {
      break;
    }
    CompletedBlock blk = std::move(it->second);
    completed_.erase(it);
    if (free_raw_.size() < max_in_flight_) {
      blk.raw_recycled.clear();
      free_raw_.push_back(std::move(blk.raw_recycled));
    }

    lock.unlock();
    const bool ok =
        writeAllToFile(blk.compressed.data(), blk.compressed.size());
    if (ok && blk.raw_len > 0) {
      total_crc_ = (total_in_ == 0)
                       ? blk.crc
                       : crc32_combine(total_crc_, blk.crc,
                                       static_cast<z_off_t>(blk.raw_len));
      total_in_ += blk.raw_len;
    }
    lock.lock();

    if (free_comp_.size() < max_in_flight_) {
      blk.compressed.clear();
      free_comp_.push_back(std::move(blk.compressed));
    }
    if (!ok) {
      aborted_ = true;
      no_more_jobs_ = true;
      jobs_.clear();
      cv_work_.notify_all();
      break;
    }
    ++next_write_seq_;
  }
}

bool ParallelGzipWriter::submitBlock(std::vector<uint8_t> raw, bool is_final) {
  std::unique_lock<std::mutex> lock(mutex_);
  drainReadyLocked(lock);
  while (!error_ && !aborted_ && !worker_failed_ &&
         (next_seq_ - next_write_seq_) >= max_in_flight_) {
    cv_done_.wait(lock, [&]() {
      return aborted_ || worker_failed_ || completed_.contains(next_write_seq_);
    });
    drainReadyLocked(lock);
  }
  if (worker_failed_) {
    setError(worker_error_);
    aborted_ = true;
    no_more_jobs_ = true;
    jobs_.clear();
    cv_work_.notify_all();
    return false;
  }
  if (error_ || aborted_) {
    return false;
  }

  jobs_.push_back(BlockJob{
      .seq = next_seq_++,
      .raw = std::move(raw),
      .is_final = is_final,
  });
  if (is_final) {
    no_more_jobs_ = true;
    cv_work_.notify_all();
  } else {
    cv_work_.notify_one();
  }
  return true;
}

bool ParallelGzipWriter::write(std::span<const uint8_t> data) {
  if (error_ || aborted_ || finished_) {
    return false;
  }
  if (data.empty()) {
    return true;
  }

  if (staging_.capacity() < kBlockBytes && next_seq_ == 0u &&
      staging_.size() + data.size() >= 65536u) {
    staging_.reserve(kBlockBytes);
  }

  size_t offset = 0;
  while (offset < data.size()) {
    if (staging_.size() == kBlockBytes) {
      if (!startWorkers()) {
        return false;
      }
      if (!submitBlock(std::move(staging_), false)) {
        return false;
      }
      staging_ = acquireRawBuffer();
    }
    const size_t space = kBlockBytes - staging_.size();
    const size_t take = std::min(space, data.size() - offset);
    const auto *src = data.data() + offset;
    staging_.insert(staging_.end(), src, src + take);
    offset += take;
  }
  return true;
}

bool ParallelGzipWriter::finishSingleThreaded() {
  if (!writeGzipHeader()) {
    return false;
  }

  DeflateStreamGuard guard;
  const int init_ret =
      deflateInit2(&guard.zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                   Z_DEFAULT_STRATEGY);
  if (init_ret != Z_OK) {
    setError("zlib deflateInit2 failed (code " + std::to_string(init_ret) +
             ")");
    return false;
  }
  guard.active = true;

  std::array<uint8_t, kOutChunkBytes> out_buf{};
  guard.zs.next_in =
      staging_.empty() ? nullptr
                       : reinterpret_cast<const Bytef *>(staging_.data());
  guard.zs.avail_in = static_cast<uInt>(staging_.size());

  while (true) {
    guard.zs.next_out = out_buf.data();
    guard.zs.avail_out = static_cast<uInt>(out_buf.size());

    const int ret = deflate(&guard.zs, Z_FINISH);
    if (ret == Z_STREAM_ERROR) {
      setError("zlib deflate stream error");
      return false;
    }

    const size_t produced = out_buf.size() - guard.zs.avail_out;
    if (produced > 0 && !writeAllToFile(out_buf.data(), produced)) {
      return false;
    }
    if (ret == Z_STREAM_END) {
      break;
    }
    if (ret == Z_BUF_ERROR && produced == 0) {
      setError("zlib deflate stalled while finishing GZIP stream");
      return false;
    }
  }

  const uLong crc =
      staging_.empty() ? 0UL : computeCrc32(staging_.data(), staging_.size());
  return writeGzipTrailer(static_cast<uint32_t>(crc), staging_.size());
}

void ParallelGzipWriter::joinWorkers() noexcept {
  for (auto &w : workers_) {
    if (w.joinable()) {
      w.join();
    }
  }
  workers_.clear();
}

bool ParallelGzipWriter::finish() {
  if (finished_) {
    return !error_;
  }
  if (aborted_) {
    return false;
  }
  if (error_) {
    abort();
    return false;
  }

  if (next_seq_ == 0u) {
    const bool ok = finishSingleThreaded();
    staging_.clear();
    finished_ = true;
    return ok;
  }

  if (!submitBlock(std::move(staging_), true)) {
    joinWorkers();
    finished_ = true;
    return false;
  }
  staging_.clear();

  {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!error_ && !aborted_ && next_write_seq_ < next_seq_) {
      drainReadyLocked(lock);
      if (next_write_seq_ == next_seq_ || error_ || aborted_) {
        break;
      }
      if (worker_failed_) {
        setError(worker_error_);
        aborted_ = true;
        no_more_jobs_ = true;
        jobs_.clear();
        cv_work_.notify_all();
        break;
      }
      cv_done_.wait(lock, [&]() {
        return aborted_ || worker_failed_ ||
               completed_.contains(next_write_seq_);
      });
    }
  }

  joinWorkers();
  finished_ = true;
  if (error_) {
    return false;
  }
  return writeGzipTrailer(static_cast<uint32_t>(total_crc_), total_in_);
}

void ParallelGzipWriter::abort() noexcept {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    aborted_ = true;
    no_more_jobs_ = true;
    jobs_.clear();
    completed_.clear();
    free_raw_.clear();
    free_comp_.clear();
  }
  cv_work_.notify_all();
  cv_done_.notify_all();
  joinWorkers();
  staging_.clear();
}

} // namespace MapEditor::IO
