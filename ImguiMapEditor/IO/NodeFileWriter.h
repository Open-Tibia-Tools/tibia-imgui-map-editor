#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace MapEditor::IO {

class ParallelGzipWriter;

/**
 * Node markers for binary node file format (same as reader)
 */
constexpr uint8_t NODE_START = 0xFE;
constexpr uint8_t NODE_END = 0xFF;
constexpr uint8_t NODE_ESCAPE = 0xFD;

/**
 * Binary node file writer.
 * Writes OTBM-style node tree files with escape encoding.
 */
class NodeFileWriteHandle {
public:
  struct NoHeaderTag {};

  NodeFileWriteHandle(const std::filesystem::path &path,
                      const std::string &identifier,
                      bool gzip_compress = false);
  explicit NodeFileWriteHandle(const std::string &identifier);
  explicit NodeFileWriteHandle(NoHeaderTag, size_t initial_reserve = 65536u);
  ~NodeFileWriteHandle();

  // Non-copyable
  NodeFileWriteHandle(const NodeFileWriteHandle &) = delete;
  NodeFileWriteHandle &operator=(const NodeFileWriteHandle &) = delete;

  bool isOk() const {
    return !error_ && (buffered_ || file_ != nullptr || closed_successfully_);
  }

  std::string getError() const { return error_message_; }

  void resetBuffered() noexcept;

  /**
   * Start a new node with the given type.
   */
  bool startNode(uint8_t type) {
    if (canWriteFast(3u)) {
      buffer_.push_back(NODE_START);
      appendEscapedFast(type);
      ++node_depth_;
      return true;
    }
    return startNodeSlow(type);
  }

  /**
   * End the current node.
   */
  bool endNode() {
    if (node_depth_ <= 0) {
      return false;
    }
    if (canWriteFast(1u)) {
      buffer_.push_back(NODE_END);
      --node_depth_;
      return true;
    }
    return endNodeSlow();
  }

  // Write methods (with escape encoding)
  bool writeU8(uint8_t value) {
    if (canWriteFast(2u)) {
      appendEscapedFast(value);
      return true;
    }
    return writeEscapedSlow(value);
  }

  bool writeU16(uint16_t value) {
    if (canWriteFast(4u)) {
      appendEscapedFast(static_cast<uint8_t>(value & 0xFFu));
      appendEscapedFast(static_cast<uint8_t>((value >> 8) & 0xFFu));
      return true;
    }
    return writeU16Slow(value);
  }

  bool writeU32(uint32_t value) {
    if (canWriteFast(8u)) {
      appendEscapedFast(static_cast<uint8_t>(value & 0xFFu));
      appendEscapedFast(static_cast<uint8_t>((value >> 8) & 0xFFu));
      appendEscapedFast(static_cast<uint8_t>((value >> 16) & 0xFFu));
      appendEscapedFast(static_cast<uint8_t>((value >> 24) & 0xFFu));
      return true;
    }
    return writeU32Slow(value);
  }

  bool writeString(const std::string &str);
  bool writeRAW(const uint8_t *data, size_t size);
  bool writeRAW(const std::string &data);

  /**
   * Append already-escaped OTBM wire bytes directly without re-escaping.
   */
  bool writePreEscapedBytes(std::span<const uint8_t> pre_escaped);

  /**
   * Abort any in-flight background compression and close output handle without
   * writing a trailer.
   */
  void abort() noexcept;

  /**
   * Close and flush the file.
   */
  void close();

  const std::vector<uint8_t> &getBuffer() const { return buffer_; }

private:
  bool canWriteFast(size_t max_expanded_bytes) const noexcept {
    return !error_ &&
           (buffered_ || (file_ != nullptr &&
                          buffer_.size() + max_expanded_bytes < BUFFER_SIZE));
  }

  void appendEscapedFast(uint8_t byte) noexcept {
    if (byte >= NODE_ESCAPE) {
      buffer_.push_back(NODE_ESCAPE);
    }
    buffer_.push_back(byte);
  }

  bool startNodeSlow(uint8_t type);
  bool endNodeSlow();
  bool writeEscapedSlow(uint8_t byte);
  bool writeU16Slow(uint16_t value);
  bool writeU32Slow(uint32_t value);
  bool writeRawByte(uint8_t byte);
  bool writeEscaped(uint8_t byte);
  void setError(std::string message);
  bool flush();

  struct FileCloser {
    void operator()(std::FILE *f) const noexcept {
      if (f) {
        std::fclose(f);
      }
    }
  };

  std::unique_ptr<std::FILE, FileCloser> file_;
  std::unique_ptr<ParallelGzipWriter> gzip_writer_;
  bool buffered_ = false;
  bool error_ = false;
  bool closed_successfully_ = false;
  std::string error_message_;
  int node_depth_ = 0;

  // Write buffer for performance
  std::vector<uint8_t> buffer_;
  static constexpr size_t BUFFER_SIZE = 256u * 1024u;
};

} // namespace MapEditor::IO
