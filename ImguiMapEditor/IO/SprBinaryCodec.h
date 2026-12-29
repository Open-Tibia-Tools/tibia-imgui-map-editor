#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <span>
#include <string>
#include <vector>

namespace MapEditor::IO::SprBinary {

struct HeaderLayout {
    uint32_t signature = 0;
    uint32_t sprite_count = 0;
    size_t min_valid_offset = 0;
};

[[nodiscard]] inline bool readHeaderAndOffsets(std::ifstream& file,
                                               size_t file_size,
                                               bool extended,
                                               uint32_t expected_signature,
                                               uint32_t max_sprite_count,
                                               HeaderLayout& out_hdr,
                                               std::vector<uint32_t>& out_offsets,
                                               std::string* error_out = nullptr) {
    out_hdr = {};
    out_offsets.clear();

    const size_t header_size = extended ? 8u : 6u;
    if (file_size < header_size) {
        if (error_out) *error_out = "SPR file too small for header";
        return false;
    }

    file.clear();
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(&out_hdr.signature), 4);
    if (!file) {
        if (error_out) *error_out = "Failed to read signature";
        return false;
    }

    if (expected_signature != 0u && out_hdr.signature != expected_signature) {
        if (error_out) {
            *error_out = "Signature mismatch. Expected: " +
                         std::to_string(expected_signature) +
                         ", Got: " + std::to_string(out_hdr.signature);
        }
        return false;
    }

    if (extended) {
        file.read(reinterpret_cast<char*>(&out_hdr.sprite_count), 4);
    } else {
        uint16_t count16 = 0;
        file.read(reinterpret_cast<char*>(&count16), 2);
        out_hdr.sprite_count = count16;
    }
    if (!file) {
        if (error_out) *error_out = "Failed to read sprite count";
        return false;
    }

    if (max_sprite_count != 0u && out_hdr.sprite_count > max_sprite_count) {
        if (error_out) *error_out = "SPR sprite count exceeds safety limit";
        out_hdr.sprite_count = 0u;
        return false;
    }

    const uint64_t min_offset =
        static_cast<uint64_t>(header_size) +
        static_cast<uint64_t>(out_hdr.sprite_count) * 4u;
    if (min_offset > file_size) {
        if (error_out) *error_out = "SPR offset table exceeds file size";
        out_hdr.sprite_count = 0u;
        return false;
    }
    out_hdr.min_valid_offset = static_cast<size_t>(min_offset);

    out_offsets.resize(out_hdr.sprite_count);
    if (out_hdr.sprite_count > 0u) {
        file.read(reinterpret_cast<char*>(out_offsets.data()),
                  static_cast<std::streamsize>(static_cast<uint64_t>(out_hdr.sprite_count) * 4u));
        if (!file) {
            if (error_out) *error_out = "Failed to read sprite offsets";
            out_hdr.sprite_count = 0u;
            out_offsets.clear();
            return false;
        }
    }
    return true;
}

enum class PayloadReadError : uint8_t {
    Ok,
    InvalidOffset,
    SeekOrReadFailed,
    LengthOverflow,
};

[[nodiscard]] inline PayloadReadError readCompressedAtOffset(std::ifstream& file,
                                                             uint32_t offset,
                                                             size_t min_valid_offset,
                                                             size_t file_size,
                                                             std::vector<uint8_t>& out_buf,
                                                             bool& out_empty,
                                                             uint16_t* out_size = nullptr) {
    out_empty = false;
    if (out_size) *out_size = 0u;
    if (offset == 0u) {
        out_empty = true;
        return PayloadReadError::Ok;
    }

    const size_t off = static_cast<size_t>(offset);
    if (off < min_valid_offset || off + 5u > file_size) {
        return PayloadReadError::InvalidOffset;
    }

    file.clear();
    file.seekg(static_cast<std::streamoff>(off + 3u), std::ios::beg);
    if (!file) {
        file.clear();
        return PayloadReadError::SeekOrReadFailed;
    }

    uint16_t size = 0;
    file.read(reinterpret_cast<char*>(&size), 2);
    if (!file) {
        file.clear();
        return PayloadReadError::SeekOrReadFailed;
    }
    if (out_size) *out_size = size;

    if (off + 5u + static_cast<size_t>(size) > file_size) {
        return PayloadReadError::LengthOverflow;
    }
    if (size == 0u) {
        out_empty = true;
        return PayloadReadError::Ok;
    }

    out_buf.resize(size);
    file.read(reinterpret_cast<char*>(out_buf.data()), size);
    if (!file) {
        file.clear();
        return PayloadReadError::SeekOrReadFailed;
    }
    return PayloadReadError::Ok;
}

/**
 * Shared Tibia SPR RLE stream walker.
 *
 * When StrictPairs is true (used by SPR format probing), every chunk must contain
 * both a 2-byte transparent count and a 2-byte colored count followed by colored*bpp
 * bytes, and the entire buffer must be consumed cleanly.
 *
 * When StrictPairs is false (used by SprReader decoding / visibility checks),
 * trailing transparent padding that reaches max_pixels terminates cleanly.
 *
 * `on_colored_run(size_t pixel_index, uint16_t colored_count, std::span<const uint8_t> pixel_bytes)`
 * returns false to stop walking early.
 */
template <bool StrictPairs, typename OnColoredRun>
[[nodiscard]] bool walkRleStream(std::span<const uint8_t> compressed,
                                 uint8_t color_bpp,
                                 size_t max_pixels,
                                 OnColoredRun&& on_colored_run) noexcept {
    size_t read_pos = 0;
    size_t pixel_index = 0;

    while (read_pos < compressed.size()) {
        if constexpr (!StrictPairs) {
            if (pixel_index >= max_pixels) {
                break;
            }
        }
        if constexpr (StrictPairs) {
            if (read_pos + 4u > compressed.size()) {
                return false;
            }
        } else {
            if (read_pos + 2u > compressed.size()) {
                return false;
            }
        }

        const uint16_t transparent_count = static_cast<uint16_t>(
            compressed[read_pos] | (static_cast<uint16_t>(compressed[read_pos + 1u]) << 8u));
        read_pos += 2u;

        if (pixel_index + transparent_count > max_pixels) {
            return false;
        }
        pixel_index += transparent_count;

        if constexpr (!StrictPairs) {
            if (pixel_index >= max_pixels) {
                break;
            }
            if (read_pos + 2u > compressed.size()) {
                return false;
            }
        }

        const uint16_t colored_count = static_cast<uint16_t>(
            compressed[read_pos] | (static_cast<uint16_t>(compressed[read_pos + 1u]) << 8u));
        read_pos += 2u;

        const size_t next_pixel = pixel_index + colored_count;
        const size_t colored_bytes = static_cast<size_t>(colored_count) * color_bpp;
        if (next_pixel > max_pixels || read_pos + colored_bytes > compressed.size()) {
            return false;
        }

        if (colored_count > 0u) {
            const std::span<const uint8_t> run_bytes =
                compressed.subspan(read_pos, colored_bytes);
            if (!on_colored_run(pixel_index, colored_count, run_bytes)) {
                return true;
            }
        }

        read_pos += colored_bytes;
        pixel_index = next_pixel;
    }

    if constexpr (StrictPairs) {
        return read_pos == compressed.size();
    } else {
        return true;
    }
}

} // namespace MapEditor::IO::SprBinary
