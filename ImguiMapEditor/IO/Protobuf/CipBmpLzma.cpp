#include "CipBmpLzma.h"
#include "Utils/PathUtf8.h"

#include <lzma.h>

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <format>
#include <memory>
#include <system_error>

namespace MapEditor::IO {
namespace {

constexpr size_t kMaxDecompressedBmpBytes = 2u * 1024u * 1024u;
constexpr size_t kMaxCompressedFileBytes = 64u * 1024u * 1024u;
constexpr uint32_t kMinLzmaDictSize = 4096u;
constexpr size_t kBmpFileHeaderBytes = 14u;
constexpr uint32_t kBiRgb = 0u;
constexpr uint32_t kBiBitfields = 3u;
constexpr uint32_t kStdRedMask = 0x00FF0000u;
constexpr uint32_t kStdGreenMask = 0x0000FF00u;
constexpr uint32_t kStdBlueMask = 0x000000FFu;
constexpr uint32_t kStdAlphaMask = 0xFF000000u;

struct LzmaStreamGuard {
    lzma_stream stream = LZMA_STREAM_INIT;
    LzmaStreamGuard() = default;
    LzmaStreamGuard(const LzmaStreamGuard&) = delete;
    LzmaStreamGuard& operator=(const LzmaStreamGuard&) = delete;
    ~LzmaStreamGuard() { lzma_end(&stream); }
};

struct CipBmpFileCloser {
    void operator()(std::FILE* fp) const noexcept {
        if (fp) {
            std::fclose(fp);
        }
    }
};
using ScopedCipBmpFile = std::unique_ptr<std::FILE, CipBmpFileCloser>;

[[nodiscard]] uint16_t readLeU16(const uint8_t* ptr) noexcept {
    return static_cast<uint16_t>(ptr[0]) | (static_cast<uint16_t>(ptr[1]) << 8u);
}

[[nodiscard]] uint32_t readLeU32(const uint8_t* ptr) noexcept {
    return static_cast<uint32_t>(ptr[0]) |
           (static_cast<uint32_t>(ptr[1]) << 8u) |
           (static_cast<uint32_t>(ptr[2]) << 16u) |
           (static_cast<uint32_t>(ptr[3]) << 24u);
}

[[nodiscard]] int32_t readLeI32(const uint8_t* ptr) noexcept {
    const uint32_t raw = readLeU32(ptr);
    int32_t value = 0;
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

struct ChannelMaskExtractor {
    uint32_t mask = 0;
    uint8_t shift = 0;
    uint32_t max_value = 0;

    [[nodiscard]] bool init(uint32_t channel_mask) noexcept {
        mask = channel_mask;
        if (mask == 0u) {
            shift = 0u;
            max_value = 0u;
            return true;
        }
        shift = static_cast<uint8_t>(std::countr_zero(mask));
        max_value = mask >> shift;
        return (static_cast<uint64_t>(max_value) & (static_cast<uint64_t>(max_value) + 1ull)) == 0ull;
    }

    [[nodiscard]] uint8_t extract(uint32_t pixel, uint8_t default_when_zero) const noexcept {
        if (mask == 0u) {
            return default_when_zero;
        }
        const uint32_t raw = (pixel & mask) >> shift;
        if (max_value == 255u) {
            return static_cast<uint8_t>(raw);
        }
        return static_cast<uint8_t>((static_cast<uint64_t>(raw) * 255ull + (max_value / 2u)) / max_value);
    }
};

[[nodiscard]] bool parseCipLzmaHeader(std::span<const uint8_t> compressed,
                                      size_t& out_stream_offset,
                                      lzma_options_lzma& out_options,
                                      std::string& error) {
    size_t pos = 0u;
    while (pos < compressed.size() && compressed[pos] == 0x00u) {
        ++pos;
    }
    if (pos >= compressed.size()) {
        error = "Missing Protobuf sprite sheet header";
        return false;
    }

    const auto& magic = CipBmpLzma::kCipMagic;
    if (pos + magic.size() > compressed.size() ||
        !std::equal(magic.begin(), magic.end(), compressed.begin() + static_cast<std::ptrdiff_t>(pos))) {
        error = "Invalid Protobuf sprite sheet magic bytes";
        return false;
    }
    pos += magic.size();

    uint32_t varint_shift = 0u;
    bool varint_terminated = false;
    while (pos < compressed.size()) {
        const uint8_t byte = compressed[pos++];
        if (varint_shift >= 64u || (varint_shift == 63u && (byte & 0x7Eu) != 0u)) {
            error = "Protobuf sprite sheet varint overflows 64 bits";
            return false;
        }
        if ((byte & 0x80u) == 0u) {
            varint_terminated = true;
            break;
        }
        varint_shift += 7u;
    }
    if (!varint_terminated) {
        error = "Truncated Protobuf sprite sheet varint";
        return false;
    }

    if (pos + 13u > compressed.size()) {
        error = "Incomplete LZMA header in Protobuf sprite sheet";
        return false;
    }

    const uint8_t lclppb = compressed[pos++];
    if (lclppb >= 225u) {
        error = std::format("Invalid LZMA properties byte {}", lclppb);
        return false;
    }

    out_options = {};
    out_options.lc = lclppb % 9u;
    const uint8_t remainder = lclppb / 9u;
    out_options.lp = remainder % 5u;
    out_options.pb = remainder / 5u;

    const uint32_t dict_size = readLeU32(compressed.data() + pos);
    pos += 4u;
    if (dict_size > CipBmpLzma::kMaxLzmaDictSize) {
        error = std::format("LZMA dictionary size {} exceeds {} byte limit", dict_size, CipBmpLzma::kMaxLzmaDictSize);
        return false;
    }
    out_options.dict_size = std::max(dict_size, kMinLzmaDictSize);

    // Skip 8-byte LZMA-Alone uncompressed size field and rely on EOPM termination.
    pos += 8u;
    out_stream_offset = pos;
    return true;
}

[[nodiscard]] bool decompressLzmaRaw(std::span<const uint8_t> raw_stream,
                                     const lzma_options_lzma& options,
                                     std::vector<uint8_t>& out_bmp,
                                     std::string& error) {
    LzmaStreamGuard guard;
    lzma_options_lzma mutable_options = options;
    const std::array<lzma_filter, 2> filters{
        lzma_filter{LZMA_FILTER_LZMA1, &mutable_options},
        lzma_filter{LZMA_VLI_UNKNOWN, nullptr},
    };
    const lzma_ret init_ret = lzma_raw_decoder(&guard.stream, filters.data());
    if (init_ret != LZMA_OK) {
        error = std::format("Failed to initialize LZMA raw decoder (code {})", static_cast<int>(init_ret));
        return false;
    }

    guard.stream.next_in = raw_stream.empty() ? nullptr : raw_stream.data();
    guard.stream.avail_in = raw_stream.size();

    // Standard 384x384 32-bit BMP is 122 + 589824 = 589946 bytes.
    // Decompress directly into out_bmp with zero intermediate chunk copies.
    constexpr size_t kInitialOut = 122u + CipBmpLzma::kSheetRgbaBytes + 64u;
    out_bmp.resize(kInitialOut);
    size_t written = 0u;

    while (true) {
        if (written == out_bmp.size()) {
            const size_t next_size = std::min(out_bmp.size() * 2u, kMaxDecompressedBmpBytes);
            if (next_size <= out_bmp.size()) {
                error = std::format("Decompressed BMP exceeds {} byte safety cap", kMaxDecompressedBmpBytes);
                return false;
            }
            out_bmp.resize(next_size);
        }
        const size_t avail = out_bmp.size() - written;
        guard.stream.next_out = out_bmp.data() + written;
        guard.stream.avail_out = avail;
        const lzma_ret ret = lzma_code(&guard.stream, LZMA_FINISH);
        const size_t produced = avail - guard.stream.avail_out;
        written += produced;
        if (ret == LZMA_STREAM_END) {
            out_bmp.resize(written);
            return true;
        }
        if (ret != LZMA_OK) {
            error = std::format("LZMA decompression failed (code {})", static_cast<int>(ret));
            return false;
        }
        if (produced == 0u && guard.stream.avail_in == 0u) {
            error = "Truncated LZMA stream without end-of-payload marker";
            return false;
        }
    }
}

void convertBmpRow24(const uint8_t* src, uint8_t* dst) noexcept {
    for (int col = 0; col < CipBmpLzma::kSheetDimension; ++col) {
        const uint8_t b = src[static_cast<size_t>(col) * 3u + 0u];
        const uint8_t g = src[static_cast<size_t>(col) * 3u + 1u];
        const uint8_t r = src[static_cast<size_t>(col) * 3u + 2u];
        const size_t idx = static_cast<size_t>(col) * 4u;
        if (r == 0xFFu && g == 0x00u && b == 0xFFu) {
            dst[idx + 0u] = 0u;
            dst[idx + 1u] = 0u;
            dst[idx + 2u] = 0u;
            dst[idx + 3u] = 0u;
        } else {
            dst[idx + 0u] = r;
            dst[idx + 1u] = g;
            dst[idx + 2u] = b;
            dst[idx + 3u] = 0xFFu;
        }
    }
}

void convertBmpRow32Standard(const uint8_t* src, uint8_t* dst) noexcept {
    // Branchless packed 32-bit BGRA -> RGBA conversion (zeros transparent pixels)
    for (int col = 0; col < CipBmpLzma::kSheetDimension; ++col) {
        const size_t idx = static_cast<size_t>(col) * 4u;
        uint32_t px = 0;
        std::memcpy(&px, src + idx, 4u);
        const uint32_t alpha = px & 0xFF000000u;
        const uint32_t keep_mask = (alpha != 0u) ? 0xFFFFFFFFu : 0u;
        // Little-endian BGRA (B=0..7, G=8..15, R=16..23, A=24..31) -> RGBA
        const uint32_t rgba =
            ((px & 0xFF00FF00u) | ((px & 0x00FF0000u) >> 16u) | ((px & 0x000000FFu) << 16u)) &
            keep_mask;
        std::memcpy(dst + idx, &rgba, 4u);
    }
}

void convertBmpRow32Bitfields(const uint8_t* src,
                              uint8_t* dst,
                              const ChannelMaskExtractor& r_ext,
                              const ChannelMaskExtractor& g_ext,
                              const ChannelMaskExtractor& b_ext,
                              const ChannelMaskExtractor& a_ext) noexcept {
    const bool key_magenta = (a_ext.mask == 0u);
    for (int col = 0; col < CipBmpLzma::kSheetDimension; ++col) {
        const size_t idx = static_cast<size_t>(col) * 4u;
        const uint32_t pixel = readLeU32(src + idx);
        const uint8_t r = r_ext.extract(pixel, 0u);
        const uint8_t g = g_ext.extract(pixel, 0u);
        const uint8_t b = b_ext.extract(pixel, 0u);
        const uint8_t a = a_ext.extract(pixel, 0xFFu);
        if (a == 0u || (key_magenta && r == 0xFFu && g == 0x00u && b == 0xFFu)) {
            dst[idx + 0u] = 0u;
            dst[idx + 1u] = 0u;
            dst[idx + 2u] = 0u;
            dst[idx + 3u] = 0u;
        } else {
            dst[idx + 0u] = r;
            dst[idx + 1u] = g;
            dst[idx + 2u] = b;
            dst[idx + 3u] = a;
        }
    }
}

[[nodiscard]] bool decodeBmpToRgba(std::span<const uint8_t> bmp,
                                   std::vector<uint8_t>& out_rgba,
                                   std::string& error) {
    if (bmp.size() < 54u) {
        error = std::format("Decompressed BMP is too small ({} bytes)", bmp.size());
        return false;
    }
    if (bmp[0] != 'B' || bmp[1] != 'M') {
        error = "Decompressed data is missing BMP 'BM' signature";
        return false;
    }

    const uint32_t bf_off_bits = readLeU32(bmp.data() + 10u);
    const uint32_t bi_size = readLeU32(bmp.data() + 14u);
    if (bf_off_bits < 54u || bf_off_bits > bmp.size() ||
        bi_size < 40u || static_cast<uint64_t>(kBmpFileHeaderBytes) + bi_size > bf_off_bits) {
        error = "Invalid BMP header offsets";
        return false;
    }

    const int32_t bi_width = readLeI32(bmp.data() + 18u);
    const int32_t bi_height = readLeI32(bmp.data() + 22u);
    if (bi_width != CipBmpLzma::kSheetDimension ||
        (bi_height != CipBmpLzma::kSheetDimension && bi_height != -CipBmpLzma::kSheetDimension)) {
        error = std::format("Expected {}x{} BMP sheet, got {}x{}",
                            CipBmpLzma::kSheetDimension, CipBmpLzma::kSheetDimension, bi_width, bi_height);
        return false;
    }

    const uint16_t bi_planes = readLeU16(bmp.data() + 26u);
    const uint16_t bi_bit_count = readLeU16(bmp.data() + 28u);
    const uint32_t bi_compression = readLeU32(bmp.data() + 30u);
    if (bi_planes != 1u || (bi_bit_count != 24u && bi_bit_count != 32u) ||
        (bi_compression != kBiRgb && bi_compression != kBiBitfields) ||
        (bi_compression == kBiBitfields && bi_bit_count != 32u)) {
        error = "Unsupported BMP pixel format";
        return false;
    }

    const size_t row_stride = ((static_cast<size_t>(CipBmpLzma::kSheetDimension) * bi_bit_count + 31u) / 32u) * 4u;
    const size_t required_bytes = row_stride * static_cast<size_t>(CipBmpLzma::kSheetDimension);
    if (bmp.size() - bf_off_bits < required_bytes) {
        error = "Truncated BMP pixel buffer";
        return false;
    }

    uint32_t r_mask = kStdRedMask;
    uint32_t g_mask = kStdGreenMask;
    uint32_t b_mask = kStdBlueMask;
    uint32_t a_mask = kStdAlphaMask;

    if (bi_compression == kBiBitfields) {
        if (bi_size >= 56u) {
            r_mask = readLeU32(bmp.data() + 54u);
            g_mask = readLeU32(bmp.data() + 58u);
            b_mask = readLeU32(bmp.data() + 62u);
            a_mask = readLeU32(bmp.data() + 66u);
        } else if (bi_size >= 52u) {
            r_mask = readLeU32(bmp.data() + 54u);
            g_mask = readLeU32(bmp.data() + 58u);
            b_mask = readLeU32(bmp.data() + 62u);
            a_mask = 0u;
        } else {
            const size_t masks_offset = kBmpFileHeaderBytes + bi_size;
            if (masks_offset + 12u > bf_off_bits) {
                error = "BMP BI_BITFIELDS header is missing color masks";
                return false;
            }
            r_mask = readLeU32(bmp.data() + masks_offset + 0u);
            g_mask = readLeU32(bmp.data() + masks_offset + 4u);
            b_mask = readLeU32(bmp.data() + masks_offset + 8u);
            a_mask = 0u;
        }
    }

    ChannelMaskExtractor r_ext{}, g_ext{}, b_ext{}, a_ext{};
    if (!r_ext.init(r_mask) || !g_ext.init(g_mask) || !b_ext.init(b_mask) || !a_ext.init(a_mask)) {
        error = "BMP BI_BITFIELDS specifies non-contiguous channel masks";
        return false;
    }

    const bool top_down = bi_height < 0;
    const bool is_standard_bgra = (r_mask == kStdRedMask && g_mask == kStdGreenMask &&
                                   b_mask == kStdBlueMask && a_mask == kStdAlphaMask);

    out_rgba.resize(CipBmpLzma::kSheetRgbaBytes);
    const uint8_t* const pixel_base = bmp.data() + bf_off_bits;
    constexpr size_t kOutRowBytes = static_cast<size_t>(CipBmpLzma::kSheetDimension) * 4u;

    for (int dst_row = 0; dst_row < CipBmpLzma::kSheetDimension; ++dst_row) {
        const int src_row = top_down ? dst_row : (CipBmpLzma::kSheetDimension - 1 - dst_row);
        const uint8_t* const src = pixel_base + static_cast<size_t>(src_row) * row_stride;
        uint8_t* const dst = out_rgba.data() + static_cast<size_t>(dst_row) * kOutRowBytes;

        if (bi_bit_count == 24u) {
            convertBmpRow24(src, dst);
        } else if (is_standard_bgra) {
            convertBmpRow32Standard(src, dst);
        } else {
            convertBmpRow32Bitfields(src, dst, r_ext, g_ext, b_ext, a_ext);
        }
    }

    return true;
}

} // namespace

bool CipBmpLzma::decode(std::span<const uint8_t> compressed,
                        std::vector<uint8_t>& out_rgba,
                        DecodeScratch& scratch,
                        std::string& error) {
    error.clear();
    out_rgba.clear();

    if (compressed.empty()) {
        error = "Compressed Protobuf sprite sheet buffer is empty";
        return false;
    }

    size_t stream_offset = 0u;
    lzma_options_lzma options{};
    if (!parseCipLzmaHeader(compressed, stream_offset, options, error)) {
        return false;
    }

    if (!decompressLzmaRaw(compressed.subspan(stream_offset), options, scratch.decompressed_bmp, error)) {
        return false;
    }

    if (!decodeBmpToRgba(scratch.decompressed_bmp, out_rgba, error)) {
        out_rgba.clear();
        return false;
    }
    return true;
}

bool CipBmpLzma::decodeFile(const std::filesystem::path& path,
                            std::vector<uint8_t>& out_rgba,
                            DecodeScratch& scratch,
                            std::string& error) {
    error.clear();
    out_rgba.clear();

    const std::string path_utf8 = Utils::fromUtf8Path(path);
    std::FILE* raw_file = nullptr;
#ifdef _WIN32
    if (_wfopen_s(&raw_file, path.c_str(), L"rb") != 0) {
        raw_file = nullptr;
    }
#else
    raw_file = std::fopen(path.c_str(), "rb");
#endif
    ScopedCipBmpFile file(raw_file);
    if (!file) {
        error = std::format("Failed to open Protobuf sprite sheet '{}'", path_utf8);
        return false;
    }

    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = std::format("Failed to stat Protobuf sprite sheet '{}': {}",
                            path_utf8, Utils::formatErrorCode(ec));
        return false;
    }
    if (size == 0u) {
        error = std::format("Protobuf sprite sheet '{}' is empty", path_utf8);
        return false;
    }
    if (size > kMaxCompressedFileBytes) {
        error = std::format("Protobuf sprite sheet '{}' exceeds {} byte limit",
                            path_utf8, kMaxCompressedFileBytes);
        return false;
    }

    scratch.compressed_file.resize(static_cast<size_t>(size));
    const size_t got = std::fread(scratch.compressed_file.data(), 1u,
                                  scratch.compressed_file.size(), file.get());
    file.reset();
    if (got != scratch.compressed_file.size()) {
        error = std::format("Failed to read Protobuf sprite sheet '{}'", path_utf8);
        return false;
    }

    return decode(scratch.compressed_file, out_rgba, scratch, error);
}

} // namespace MapEditor::IO
