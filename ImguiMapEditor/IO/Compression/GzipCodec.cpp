#include "GzipCodec.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <array>
#include <fstream>
#ifndef ZLIB_CONST
#define ZLIB_CONST
#endif
#include <zlib.h>

namespace MapEditor::IO {
namespace {

constexpr size_t kIoChunkBytes = 256 * 1024;
constexpr size_t kGzipMinFileSize = 18;
constexpr size_t kMaxInitialReserve = 512ULL * 1024ULL * 1024ULL;

struct InflateGuard {
    z_stream zs{};
    bool active = false;

    ~InflateGuard() {
        if (active) {
            inflateEnd(&zs);
        }
    }
};

uint32_t readGzipIsizeHint(const std::filesystem::path& path, uintmax_t file_size) {
    if (file_size < kGzipMinFileSize) {
        return 0;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return 0;
    }
    file.seekg(static_cast<std::streamoff>(file_size - 4), std::ios::beg);
    std::array<uint8_t, 4> b{};
    if (!file.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(b.size()))) {
        return 0;
    }
    return static_cast<uint32_t>(b[0]) |
           (static_cast<uint32_t>(b[1]) << 8) |
           (static_cast<uint32_t>(b[2]) << 16) |
           (static_cast<uint32_t>(b[3]) << 24);
}

bool inflateFileInternal(const std::filesystem::path& path,
                         size_t max_bytes,
                         bool stop_at_limit,
                         std::vector<uint8_t>& out,
                         std::string& error,
                         const std::function<bool()>& is_cancelled = {},
                         const std::function<void(int)>& on_progress = {}) {
    out.clear();
    error.clear();

    std::error_code ec;
    const uintmax_t file_size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = "Failed to stat GZIP file '" + Utils::fromUtf8Path(path) + "': " +
                Utils::formatErrorCode(ec);
        return false;
    }
    if (file_size < kGzipMinFileSize) {
        error = "File is too small to be a valid GZIP stream: " + Utils::fromUtf8Path(path);
        return false;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        error = "Failed to open GZIP file: " + Utils::fromUtf8Path(path);
        return false;
    }

    InflateGuard guard;
    if (inflateInit2(&guard.zs, 16 + MAX_WBITS) != Z_OK) {
        error = "zlib inflateInit2 failed";
        return false;
    }
    guard.active = true;

    if (stop_at_limit) {
        out.reserve(std::min<size_t>(max_bytes, 256 * 1024));
    } else {
        const uint32_t hint = readGzipIsizeHint(path, file_size);
        if (hint > 0) {
            out.reserve(std::min<size_t>(hint, kMaxInitialReserve));
        } else {
            out.reserve(static_cast<size_t>(std::min<uintmax_t>(file_size * 4, kMaxInitialReserve)));
        }
    }

    if (stop_at_limit && max_bytes == 0) {
        return true;
    }

    std::vector<uint8_t> in_buf(kIoChunkBytes);
    bool saw_stream_end = false;
    size_t out_written = 0;
    uintmax_t total_compressed_read = 0;
    int last_pct = -1;

    while (true) {
        if (is_cancelled && is_cancelled()) {
            error = "Cancelled";
            out.clear();
            return false;
        }
        if (guard.zs.avail_in == 0) {
            in.read(reinterpret_cast<char*>(in_buf.data()), static_cast<std::streamsize>(in_buf.size()));
            const std::streamsize got = in.gcount();
            if (in.bad()) {
                error = "Read error while reading GZIP file: " + Utils::fromUtf8Path(path);
                out.clear();
                return false;
            }
            if (got <= 0) {
                if (!saw_stream_end) {
                    error = "Truncated GZIP stream: " + Utils::fromUtf8Path(path);
                    out.clear();
                    return false;
                }
                break;
            }
            if (!stop_at_limit && on_progress && file_size > 0u) {
                total_compressed_read += static_cast<uintmax_t>(got);
                const int pct = static_cast<int>(
                    std::min<uintmax_t>(100u, (total_compressed_read * 100u) / file_size));
                if (pct > last_pct) {
                    last_pct = pct;
                    on_progress(pct);
                }
            }
            guard.zs.next_in = in_buf.data();
            guard.zs.avail_in = static_cast<uInt>(got);
            saw_stream_end = false;
        }

        while (guard.zs.avail_in > 0) {
            if (is_cancelled && is_cancelled()) {
                error = "Cancelled";
                out.clear();
                return false;
            }
            if (out_written >= max_bytes) {
                if (stop_at_limit) {
                    out.resize(out_written);
                    return true;
                }
                error = "Decompressed GZIP output exceeds safety limit";
                out.clear();
                return false;
            }

            const size_t remaining_budget = max_bytes - out_written;
            const size_t step = std::min<size_t>(kIoChunkBytes, remaining_budget);
            if (out.size() < out_written + step) {
                out.resize(out_written + step);
            }
            const size_t wanted = std::min<size_t>(out.size() - out_written, remaining_budget);
            guard.zs.next_out = out.data() + out_written;
            guard.zs.avail_out = static_cast<uInt>(wanted);

            const int ret = inflate(&guard.zs, Z_NO_FLUSH);
            const size_t produced = wanted - guard.zs.avail_out;
            out_written += produced;

            if (ret == Z_STREAM_END) {
                saw_stream_end = true;
                if (stop_at_limit && out_written >= max_bytes) {
                    out.resize(out_written);
                    return true;
                }
                if (guard.zs.avail_in > 0 || in.peek() != std::ifstream::traits_type::eof()) {
                    if (inflateReset(&guard.zs) != Z_OK) {
                        error = "zlib inflateReset failed";
                        out.clear();
                        return false;
                    }
                    continue;
                }
                out.resize(out_written);
                return true;
            }

            if (ret != Z_OK && ret != Z_BUF_ERROR) {
                error = "GZIP decompression error (zlib code " + std::to_string(ret) + ")";
                out.clear();
                return false;
            }

            if (stop_at_limit && out_written >= max_bytes) {
                out.resize(out_written);
                return true;
            }

            if (ret == Z_BUF_ERROR && produced == 0 && guard.zs.avail_in > 0) {
                error = "GZIP decompression stalled unexpectedly";
                out.clear();
                return false;
            }
        }
    }

    out.resize(out_written);
    return true;
}

} // namespace

bool GzipCodec::isGzipMagic(std::span<const uint8_t> data) noexcept {
    return data.size() >= 2 && data[0] == 0x1Fu && data[1] == 0x8Bu;
}

bool GzipCodec::isGzipFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    std::array<uint8_t, 2> header{};
    if (!in.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()))) {
        return false;
    }
    return isGzipMagic(header);
}

bool GzipCodec::decompressFile(const std::filesystem::path& path,
                               std::vector<uint8_t>& out,
                               std::string& error,
                               const std::function<bool()>& is_cancelled,
                               const std::function<void(int)>& on_progress) {
    return inflateFileInternal(path, kDefaultMaxDecompressedBytes, false, out, error, is_cancelled, on_progress);
}

bool GzipCodec::decompressPrefix(const std::filesystem::path& path,
                                 size_t max_bytes,
                                 std::vector<uint8_t>& out,
                                 std::string& error) {
    return inflateFileInternal(path, max_bytes, true, out, error);
}

} // namespace MapEditor::IO
