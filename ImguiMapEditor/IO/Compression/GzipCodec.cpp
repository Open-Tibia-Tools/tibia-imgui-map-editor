#include "GzipCodec.h"
#include "IO/SidecarPathUtils.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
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

struct DeflateGuard {
    z_stream zs{};
    bool active = false;

    ~DeflateGuard() {
        if (active) {
            deflateEnd(&zs);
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
    uint8_t b[4]{};
    if (!file.read(reinterpret_cast<char*>(b), 4)) {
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
                         std::string& error) {
    out.clear();
    error.clear();

    std::error_code ec;
    const uintmax_t file_size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = "Failed to stat GZIP file '" + fromUtf8Path(path) + "': " + ec.message();
        return false;
    }
    if (file_size < kGzipMinFileSize) {
        error = "File is too small to be a valid GZIP stream: " + fromUtf8Path(path);
        return false;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        error = "Failed to open GZIP file: " + fromUtf8Path(path);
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

    while (true) {
        if (guard.zs.avail_in == 0) {
            in.read(reinterpret_cast<char*>(in_buf.data()), static_cast<std::streamsize>(in_buf.size()));
            const std::streamsize got = in.gcount();
            if (in.bad()) {
                error = "Read error while reading GZIP file: " + fromUtf8Path(path);
                out.clear();
                return false;
            }
            if (got <= 0) {
                if (!saw_stream_end) {
                    error = "Truncated GZIP stream: " + fromUtf8Path(path);
                    out.clear();
                    return false;
                }
                break;
            }
            guard.zs.next_in = in_buf.data();
            guard.zs.avail_in = static_cast<uInt>(got);
            saw_stream_end = false;
        }

        while (guard.zs.avail_in > 0) {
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
    uint8_t header[2]{};
    if (!in.read(reinterpret_cast<char*>(header), 2)) {
        return false;
    }
    return isGzipMagic(header);
}

bool GzipCodec::decompressFile(const std::filesystem::path& path,
                               std::vector<uint8_t>& out,
                               std::string& error) {
    return inflateFileInternal(path, kDefaultMaxDecompressedBytes, false, out, error);
}

bool GzipCodec::decompressPrefix(const std::filesystem::path& path,
                                 size_t max_bytes,
                                 std::vector<uint8_t>& out,
                                 std::string& error) {
    return inflateFileInternal(path, max_bytes, true, out, error);
}

bool GzipCodec::compressBufferToFile(const std::filesystem::path& path,
                                     std::span<const uint8_t> data,
                                     std::string& error) {
    error.clear();

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        error = "Failed to open output file for GZIP compression: " + fromUtf8Path(path);
        return false;
    }

    DeflateGuard guard;
    if (deflateInit2(&guard.zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        error = "zlib deflateInit2 failed";
        return false;
    }
    guard.active = true;

    std::array<uint8_t, kIoChunkBytes> out_buf{};
    constexpr size_t kMaxZlibChunk = 0x40000000u; // 1 GiB per uInt chunk
    size_t offset = 0;

    while (true) {
        const size_t remaining = data.size() - offset;
        const uInt chunk_in = static_cast<uInt>(std::min(remaining, kMaxZlibChunk));
        const bool is_last = (offset + chunk_in == data.size());

        guard.zs.next_in = (chunk_in > 0) ? reinterpret_cast<const Bytef*>(data.data() + offset) : nullptr;
        guard.zs.avail_in = chunk_in;
        offset += chunk_in;

        const int flush = is_last ? Z_FINISH : Z_NO_FLUSH;
        while (true) {
            guard.zs.next_out = out_buf.data();
            guard.zs.avail_out = static_cast<uInt>(out_buf.size());

            const int ret = deflate(&guard.zs, flush);
            if (ret == Z_STREAM_ERROR) {
                error = "zlib deflate stream error";
                return false;
            }

            const size_t produced = out_buf.size() - guard.zs.avail_out;
            if (produced > 0) {
                out.write(reinterpret_cast<const char*>(out_buf.data()), static_cast<std::streamsize>(produced));
                if (!out.good()) {
                    error = "Failed writing compressed GZIP data to: " + fromUtf8Path(path);
                    return false;
                }
            }

            if (is_last) {
                if (ret == Z_STREAM_END) {
                    out.flush();
                    if (!out.good()) {
                        error = "Failed flushing GZIP file: " + fromUtf8Path(path);
                        return false;
                    }
                    out.close();
                    if (out.fail()) {
                        error = "Failed closing GZIP file: " + fromUtf8Path(path);
                        return false;
                    }
                    return true;
                }
            } else if (guard.zs.avail_in == 0 && guard.zs.avail_out > 0) {
                break;
            }
        }
    }
}

} // namespace MapEditor::IO
