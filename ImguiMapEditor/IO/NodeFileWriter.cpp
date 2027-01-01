#include "NodeFileWriter.h"
#include "IO/Compression/ParallelGzipWriter.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstring>
#include <system_error>

namespace MapEditor::IO {

namespace {

std::string formatErrno(int err) {
  return err == 0 ? std::string("unknown I/O error")
                  : Utils::formatErrorCode(
                        std::error_code(err, std::generic_category()));
}

} // namespace

NodeFileWriteHandle::NodeFileWriteHandle(const std::filesystem::path &path,
                                         const std::string &identifier,
                                         bool gzip_compress) {
  std::FILE *raw_file = nullptr;
#ifdef _WIN32
  const errno_t open_err = _wfopen_s(&raw_file, path.c_str(), L"wb");
  if (open_err != 0 || !raw_file) {
    setError("Failed to open '" + Utils::fromUtf8Path(path) +
             "' for writing: " + formatErrno(open_err));
    return;
  }
#else
  raw_file = std::fopen(path.c_str(), "wb");
  if (!raw_file) {
    const int err = errno;
    setError("Failed to open '" + Utils::fromUtf8Path(path) +
             "' for writing: " + formatErrno(err));
    return;
  }
#endif
  file_.reset(raw_file);
  buffer_.reserve(BUFFER_SIZE);

  if (gzip_compress) {
    gzip_writer_ = std::make_unique<ParallelGzipWriter>(file_.get());
    if (!gzip_writer_->isOk()) {
      setError(gzip_writer_->getError());
      gzip_writer_.reset();
      file_.reset();
      return;
    }
  }

  // Write 4-byte identifier (not escaped)
  std::array<uint8_t, 4> id{};
  const size_t copy_len = std::min<size_t>(identifier.size(), id.size());
  if (copy_len > 0) {
    std::memcpy(id.data(), identifier.data(), copy_len);
  }

  if (gzip_writer_) {
    if (!gzip_writer_->write(id)) {
      setError(gzip_writer_->getError());
      gzip_writer_->abort();
      gzip_writer_.reset();
      file_.reset();
      return;
    }
  } else if (std::fwrite(id.data(), 1, id.size(), file_.get()) != id.size()) {
    const int err = errno;
    setError("Failed to write header to '" + Utils::fromUtf8Path(path) +
             "': " + formatErrno(err));
    file_.reset();
    return;
  }
}

NodeFileWriteHandle::NodeFileWriteHandle(const std::string &identifier)
    : buffered_(true) {
  buffer_.reserve(BUFFER_SIZE);
  std::array<uint8_t, 4> id{};
  const size_t copy_len = std::min<size_t>(identifier.size(), id.size());
  if (copy_len > 0) {
    std::memcpy(id.data(), identifier.data(), copy_len);
  }
  buffer_.insert(buffer_.end(), id.begin(), id.end());
}

NodeFileWriteHandle::NodeFileWriteHandle(NoHeaderTag, size_t initial_reserve)
    : buffered_(true) {
  if (initial_reserve > 0) {
    buffer_.reserve(initial_reserve);
  }
}

NodeFileWriteHandle::~NodeFileWriteHandle() { close(); }

void NodeFileWriteHandle::resetBuffered() noexcept {
  buffer_.clear();
  node_depth_ = 0;
  error_ = false;
  closed_successfully_ = false;
  error_message_.clear();
}

bool NodeFileWriteHandle::startNodeSlow(uint8_t type) {
  if (error_) {
    return false;
  }
  if (!writeRawByte(NODE_START)) {
    return false;
  }
  if (!writeEscaped(type)) {
    return false;
  }
  ++node_depth_;
  return true;
}

bool NodeFileWriteHandle::endNodeSlow() {
  if (error_ || node_depth_ <= 0) {
    return false;
  }
  if (!writeRawByte(NODE_END)) {
    return false;
  }
  --node_depth_;
  return true;
}

bool NodeFileWriteHandle::writeEscapedSlow(uint8_t byte) {
  return writeEscaped(byte);
}

bool NodeFileWriteHandle::writeU16Slow(uint16_t value) {
  const auto bytes = std::bit_cast<std::array<uint8_t, 2>>(value);
  return writeEscaped(bytes[0]) && writeEscaped(bytes[1]);
}

bool NodeFileWriteHandle::writeU32Slow(uint32_t value) {
  const auto bytes = std::bit_cast<std::array<uint8_t, 4>>(value);
  return writeEscaped(bytes[0]) && writeEscaped(bytes[1]) &&
         writeEscaped(bytes[2]) && writeEscaped(bytes[3]);
}

bool NodeFileWriteHandle::writeString(const std::string &str) {
  if (str.size() > 0xFFFFu) {
    return false;
  }
  if (!writeU16(static_cast<uint16_t>(str.size()))) {
    return false;
  }
  return writeRAW(reinterpret_cast<const uint8_t *>(str.data()), str.size());
}

bool NodeFileWriteHandle::writeRAW(const uint8_t *data, size_t size) {
  if (error_ || (!buffered_ && !file_)) {
    return false;
  }
  if (size == 0) {
    return true;
  }

  size_t i = 0;
  while (i < size) {
    const size_t run_start = i;
    while (i < size && data[i] < NODE_ESCAPE) {
      ++i;
    }
    if (i > run_start) {
      size_t run_pos = run_start;
      while (run_pos < i) {
        if (buffered_) {
          buffer_.insert(buffer_.end(), data + run_pos, data + i);
          run_pos = i;
        } else {
          const size_t space =
              (buffer_.size() < BUFFER_SIZE) ? (BUFFER_SIZE - buffer_.size())
                                             : 0u;
          if (space == 0u) {
            if (!flush()) {
              return false;
            }
            continue;
          }
          const size_t take = std::min(space, i - run_pos);
          buffer_.insert(buffer_.end(), data + run_pos, data + run_pos + take);
          run_pos += take;
          if (buffer_.size() >= BUFFER_SIZE && !flush()) {
            return false;
          }
        }
      }
    }
    if (i < size) {
      if (!writeEscaped(data[i])) {
        return false;
      }
      ++i;
    }
  }
  return true;
}

bool NodeFileWriteHandle::writeRAW(const std::string &data) {
  return writeRAW(reinterpret_cast<const uint8_t *>(data.data()), data.size());
}

bool NodeFileWriteHandle::writePreEscapedBytes(
    std::span<const uint8_t> pre_escaped) {
  if (error_ || (!buffered_ && !file_)) {
    return false;
  }
  if (pre_escaped.empty()) {
    return true;
  }
  if (buffered_ || buffer_.size() + pre_escaped.size() < BUFFER_SIZE) {
    buffer_.insert(buffer_.end(), pre_escaped.begin(), pre_escaped.end());
    return true;
  }
  if (!flush()) {
    return false;
  }
  if (gzip_writer_) {
    if (!gzip_writer_->write(pre_escaped)) {
      setError(gzip_writer_->getError());
      return false;
    }
    return true;
  }
  errno = 0;
  if (std::fwrite(pre_escaped.data(), 1, pre_escaped.size(), file_.get()) !=
      pre_escaped.size()) {
    const int err = errno;
    setError("Failed writing node file data: " + formatErrno(err));
    return false;
  }
  return true;
}

bool NodeFileWriteHandle::writeRawByte(uint8_t byte) {
  if (error_ || (!buffered_ && !file_)) {
    return false;
  }
  buffer_.push_back(byte);
  if (!buffered_ && buffer_.size() >= BUFFER_SIZE) {
    return flush();
  }
  return true;
}

bool NodeFileWriteHandle::writeEscaped(uint8_t byte) {
  if (byte >= NODE_ESCAPE) {
    if (!writeRawByte(NODE_ESCAPE)) {
      return false;
    }
  }
  return writeRawByte(byte);
}

void NodeFileWriteHandle::setError(std::string message) {
  error_ = true;
  closed_successfully_ = false;
  if (error_message_.empty()) {
    error_message_ = std::move(message);
  }
}

bool NodeFileWriteHandle::flush() {
  if (buffered_) {
    return !error_;
  }
  if (!file_ || buffer_.empty()) {
    return !error_;
  }

  if (gzip_writer_) {
    if (!gzip_writer_->write(buffer_)) {
      setError(gzip_writer_->getError());
      return false;
    }
  } else {
    errno = 0;
    const size_t written =
        std::fwrite(buffer_.data(), 1, buffer_.size(), file_.get());
    if (written != buffer_.size()) {
      const int err = errno;
      setError("Failed writing node file data: " + formatErrno(err));
      return false;
    }
  }

  buffer_.clear();
  return true;
}

void NodeFileWriteHandle::abort() noexcept {
  if (gzip_writer_) {
    gzip_writer_->abort();
    gzip_writer_.reset();
  }
  buffer_.clear();
  file_.reset();
  error_ = true;
  closed_successfully_ = false;
}

void NodeFileWriteHandle::close() {
  if (buffered_) {
    if (!error_) {
      closed_successfully_ = true;
    }
    return;
  }

  if (!file_) {
    gzip_writer_.reset();
    return;
  }

  bool ok = !error_;
  if (ok && !flush()) {
    ok = false;
  }

  if (gzip_writer_) {
    if (ok) {
      if (!gzip_writer_->finish()) {
        setError(gzip_writer_->getError());
        ok = false;
      }
    } else {
      gzip_writer_->abort();
    }
    gzip_writer_.reset();
  }

  if (ok) {
    errno = 0;
    if (std::fflush(file_.get()) != 0) {
      const int err = errno;
      setError("Failed flushing output file: " + formatErrno(err));
      ok = false;
    }
  }

  errno = 0;
  const int close_ret = std::fclose(file_.release());
  if (close_ret != 0) {
    const int err = errno;
    setError("Failed closing output file: " + formatErrno(err));
    ok = false;
  }

  if (ok) {
    closed_successfully_ = true;
  } else {
    error_ = true;
    closed_successfully_ = false;
  }
}

} // namespace MapEditor::IO
