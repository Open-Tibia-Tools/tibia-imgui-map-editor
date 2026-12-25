#include "NodeFileWriter.h"
#include "IO/SidecarPathUtils.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstring>
#include <system_error>
#ifndef ZLIB_CONST
#define ZLIB_CONST
#endif
#include <zlib.h>

namespace MapEditor::IO {

namespace {

constexpr size_t kGzipOutChunkBytes = 64 * 1024;
constexpr size_t kMaxZlibInChunk = 0x40000000u; // 1 GiB cap per uInt chunk

std::string formatErrno(int err) {
    return err == 0 ? std::string("unknown I/O error")
                    : std::generic_category().message(err);
}

} // namespace

struct NodeFileWriteHandle::GzipState {
    z_stream zs{};
    std::array<uint8_t, kGzipOutChunkBytes> out_buf{};
    bool initialized = false;
};

NodeFileWriteHandle::NodeFileWriteHandle(
    const std::filesystem::path& path,
    const std::string& identifier,
    bool gzip_compress
) {
#ifdef _WIN32
    const errno_t open_err = _wfopen_s(&file_, path.c_str(), L"wb");
    if (open_err != 0 || !file_) {
        setError("Failed to open '" + fromUtf8Path(path) + "' for writing: " +
                 formatErrno(open_err));
        return;
    }
#else
    file_ = std::fopen(path.c_str(), "wb");
    if (!file_) {
        const int err = errno;
        setError("Failed to open '" + fromUtf8Path(path) + "' for writing: " +
                 formatErrno(err));
        return;
    }
#endif

    buffer_.reserve(BUFFER_SIZE);

    if (gzip_compress) {
        gzip_state_ = std::make_unique<GzipState>();
        const int init_ret = deflateInit2(
            &gzip_state_->zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED,
            16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
        if (init_ret != Z_OK) {
            setError("zlib deflateInit2 failed (code " + std::to_string(init_ret) + ")");
            std::fclose(file_);
            file_ = nullptr;
            return;
        }
        gzip_state_->initialized = true;
    }

    // Write 4-byte identifier (not escaped)
    char id[4] = {0};
    const size_t copy_len = std::min<size_t>(identifier.size(), 4);
    if (copy_len > 0) {
        std::memcpy(id, identifier.data(), copy_len);
    }

    if (gzip_state_) {
        if (!deflateBytes(reinterpret_cast<const uint8_t*>(id), 4, Z_NO_FLUSH)) {
            deflateEnd(&gzip_state_->zs);
            gzip_state_->initialized = false;
            std::fclose(file_);
            file_ = nullptr;
            return;
        }
    } else if (std::fwrite(id, 1, 4, file_) != 4) {
        const int err = errno;
        setError("Failed to write header to '" + fromUtf8Path(path) + "': " +
                 formatErrno(err));
        std::fclose(file_);
        file_ = nullptr;
        return;
    }
}

NodeFileWriteHandle::NodeFileWriteHandle(const std::string& identifier)
    : buffered_(true) {
    buffer_.reserve(BUFFER_SIZE);
    char id[4] = {0};
    const size_t copy_len = std::min<size_t>(identifier.size(), 4);
    if (copy_len > 0) {
        std::memcpy(id, identifier.data(), copy_len);
    }
    buffer_.insert(buffer_.end(), reinterpret_cast<const uint8_t*>(id),
                   reinterpret_cast<const uint8_t*>(id) + 4);
}

NodeFileWriteHandle::~NodeFileWriteHandle() {
    close();
}

bool NodeFileWriteHandle::startNode(uint8_t type) {
    if (error_) return false;
    
    if (!writeRawByte(NODE_START)) return false;
    if (!writeEscaped(type)) return false;
    
    node_depth_++;
    return true;
}

bool NodeFileWriteHandle::endNode() {
    if (error_ || node_depth_ <= 0) return false;
    
    if (!writeRawByte(NODE_END)) return false;
    
    node_depth_--;
    return true;
}

bool NodeFileWriteHandle::writeU8(uint8_t value) {
    return writeEscaped(value);
}

bool NodeFileWriteHandle::writeU16(uint16_t value) {
    auto bytes = std::bit_cast<std::array<uint8_t, 2>>(value);
    return std::ranges::all_of(bytes, [this](uint8_t b) { return writeEscaped(b); });
}

bool NodeFileWriteHandle::writeU32(uint32_t value) {
    auto bytes = std::bit_cast<std::array<uint8_t, 4>>(value);
    return std::ranges::all_of(bytes, [this](uint8_t b) { return writeEscaped(b); });
}

bool NodeFileWriteHandle::writeU64(uint64_t value) {
    auto bytes = std::bit_cast<std::array<uint8_t, 8>>(value);
    return std::ranges::all_of(bytes, [this](uint8_t b) { return writeEscaped(b); });
}

bool NodeFileWriteHandle::writeString(const std::string& str) {
    if (str.size() > 0xFFFF) return false;
    
    if (!writeU16(static_cast<uint16_t>(str.size()))) return false;
    return writeRAW(reinterpret_cast<const uint8_t*>(str.data()), str.size());
}

bool NodeFileWriteHandle::writeLongString(const std::string& str) {
    if (!writeU32(static_cast<uint32_t>(str.size()))) return false;
    return writeRAW(reinterpret_cast<const uint8_t*>(str.data()), str.size());
}

bool NodeFileWriteHandle::writeRAW(const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; i++) {
        if (!writeEscaped(data[i])) return false;
    }
    return true;
}

bool NodeFileWriteHandle::writeRAW(const std::string& data) {
    return writeRAW(reinterpret_cast<const uint8_t*>(data.data()), data.size());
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
    // Escape special bytes
    if (byte == NODE_START || byte == NODE_END || byte == NODE_ESCAPE) {
        if (!writeRawByte(NODE_ESCAPE)) return false;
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

bool NodeFileWriteHandle::deflateBytes(const uint8_t* data, size_t size, int flush_mode) {
    if (!gzip_state_ || !gzip_state_->initialized || !file_) {
        setError("GZIP writer is not initialized");
        return false;
    }
    if (size == 0 && flush_mode == Z_NO_FLUSH) {
        return true;
    }

    z_stream& zs = gzip_state_->zs;
    auto& out_buf = gzip_state_->out_buf;
    size_t offset = 0;

    while (true) {
        const size_t remaining = size - offset;
        const uInt chunk_in = static_cast<uInt>(std::min(remaining, kMaxZlibInChunk));
        const bool is_last = (offset + chunk_in == size);
        const int mode = is_last ? flush_mode : Z_NO_FLUSH;

        zs.next_in = (chunk_in > 0) ? reinterpret_cast<const Bytef*>(data + offset) : nullptr;
        zs.avail_in = chunk_in;
        offset += chunk_in;

        while (true) {
            zs.next_out = out_buf.data();
            zs.avail_out = static_cast<uInt>(out_buf.size());

            const int ret = deflate(&zs, mode);
            if (ret == Z_STREAM_ERROR) {
                setError("zlib deflate stream error");
                return false;
            }

            const size_t produced = out_buf.size() - zs.avail_out;
            if (produced > 0) {
                errno = 0;
                if (std::fwrite(out_buf.data(), 1, produced, file_) != produced) {
                    const int err = errno;
                    setError("Failed writing compressed GZIP data: " + formatErrno(err));
                    return false;
                }
            }

            if (mode == Z_FINISH) {
                if (ret == Z_STREAM_END) {
                    return true;
                }
                if (ret == Z_BUF_ERROR && produced == 0) {
                    setError("zlib deflate stalled while finishing GZIP stream");
                    return false;
                }
            } else {
                if (zs.avail_in == 0 && zs.avail_out > 0) {
                    break;
                }
                if (ret == Z_BUF_ERROR && produced == 0 && zs.avail_in > 0) {
                    setError("zlib deflate stalled while compressing GZIP stream");
                    return false;
                }
            }
        }

        if (is_last) {
            return true;
        }
    }
}

bool NodeFileWriteHandle::flush() {
    if (buffered_) {
        return !error_;
    }
    if (!file_ || buffer_.empty()) return !error_;

    if (gzip_state_) {
        if (!deflateBytes(buffer_.data(), buffer_.size(), Z_NO_FLUSH)) {
            return false;
        }
    } else {
        errno = 0;
        const size_t written = std::fwrite(buffer_.data(), 1, buffer_.size(), file_);
        if (written != buffer_.size()) {
            const int err = errno;
            setError("Failed writing node file data: " + formatErrno(err));
            return false;
        }
    }

    buffer_.clear();
    return true;
}

void NodeFileWriteHandle::close() {
    if (buffered_) {
        if (!error_) {
            closed_successfully_ = true;
        }
        return;
    }

    if (!file_) {
        if (gzip_state_ && gzip_state_->initialized) {
            deflateEnd(&gzip_state_->zs);
            gzip_state_->initialized = false;
        }
        return;
    }

    bool ok = !error_;
    if (ok && !flush()) {
        ok = false;
    }

    if (gzip_state_ && gzip_state_->initialized) {
        if (ok && !deflateBytes(nullptr, 0, Z_FINISH)) {
            ok = false;
        }
        const int end_ret = deflateEnd(&gzip_state_->zs);
        gzip_state_->initialized = false;
        if (end_ret != Z_OK) {
            setError("zlib deflateEnd failed (code " + std::to_string(end_ret) + ")");
            ok = false;
        }
    }

    if (ok) {
        errno = 0;
        if (std::fflush(file_) != 0) {
            const int err = errno;
            setError("Failed flushing output file: " + formatErrno(err));
            ok = false;
        }
    }

    errno = 0;
    const int close_ret = std::fclose(file_);
    file_ = nullptr;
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

std::vector<uint8_t> NodeFileWriteHandle::takeBuffer() {
    if (buffered_ && !error_) {
        closed_successfully_ = true;
    }
    return std::move(buffer_);
}

} // namespace MapEditor::IO
