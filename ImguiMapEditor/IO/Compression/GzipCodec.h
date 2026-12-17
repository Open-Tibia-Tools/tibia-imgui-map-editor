#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace MapEditor::IO {

/**
 * GZIP compression/decompression helpers using zlib (16 + MAX_WBITS).
 */
class GzipCodec {
public:
    GzipCodec() = delete;

    static constexpr size_t kDefaultMaxDecompressedBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL; // 2 GiB

    [[nodiscard]] static bool isGzipMagic(std::span<const uint8_t> data) noexcept;
    [[nodiscard]] static bool isGzipFile(const std::filesystem::path& path);

    [[nodiscard]] static bool decompressFile(const std::filesystem::path& path,
                                             std::vector<uint8_t>& out,
                                             std::string& error);

    [[nodiscard]] static bool decompressPrefix(const std::filesystem::path& path,
                                               size_t max_bytes,
                                               std::vector<uint8_t>& out,
                                               std::string& error);

    [[nodiscard]] static bool compressBufferToFile(const std::filesystem::path& path,
                                                   std::span<const uint8_t> data,
                                                   std::string& error);
};

} // namespace MapEditor::IO
