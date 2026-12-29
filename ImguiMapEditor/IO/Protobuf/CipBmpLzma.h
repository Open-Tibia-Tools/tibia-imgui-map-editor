#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace MapEditor::IO {

class CipBmpLzma {
public:
    CipBmpLzma() = delete;

    /// Caller-owned reusable scratch buffers for decoding sprite sheets without
    /// hidden thread-local retention.
    struct DecodeScratch {
        std::vector<uint8_t> compressed_file;
        std::vector<uint8_t> decompressed_bmp;
    };

    static constexpr int kSheetDimension = 384;
    static constexpr size_t kSheetPixelCount = 384u * 384u;
    static constexpr size_t kSheetRgbaBytes = kSheetPixelCount * 4u; // 589824
    static constexpr uint32_t kMaxLzmaDictSize = 64u * 1024u * 1024u;
    static constexpr std::array<uint8_t, 5> kCipMagic{0x70, 0x0A, 0xFA, 0x80, 0x24};

    /// Decodes a Protobuf `.bmp.lzma` buffer into top-down 384x384 RGBA8 pixels.
    [[nodiscard]] static bool decode(std::span<const uint8_t> compressed,
                                     std::vector<uint8_t>& out_rgba,
                                     DecodeScratch& scratch,
                                     std::string& error);

    /// Reads and decodes a Protobuf `.bmp.lzma` file into top-down 384x384 RGBA8 pixels.
    [[nodiscard]] static bool decodeFile(const std::filesystem::path& path,
                                         std::vector<uint8_t>& out_rgba,
                                         DecodeScratch& scratch,
                                         std::string& error);
};

} // namespace MapEditor::IO
