#include "SprReader.h"
#include "IO/SprBinaryCodec.h"
#include "Utils/HashUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <span>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace IO {
namespace {

[[nodiscard]] uint64_t finalizeSprFingerprint(uint64_t base,
                                              bool transparency) noexcept {
    if (base == 0u) {
        return 0u;
    }
    uint64_t h = base;
    Utils::fnv1a64MixByte(h, transparency ? 1u : 0u);
    return h == 0u ? 1u : h;
}

void decodeRleToRgba(std::span<const uint8_t> compressed,
                     bool use_transparency,
                     std::vector<uint8_t>& out_rgba) {
    out_rgba.assign(SpriteData::RGBA_SIZE, 0u);
    if (compressed.empty()) {
        return;
    }

    const uint8_t color_bpp = use_transparency ? 4u : 3u;
    (void)SprBinary::walkRleStream<false>(
        compressed, color_bpp, SpriteData::SPRITE_PIXELS,
        [&out_rgba, use_transparency, color_bpp](size_t pixel_index,
                                                 uint16_t colored_count,
                                                 std::span<const uint8_t> run_bytes) noexcept {
            for (uint16_t i = 0; i < colored_count; ++i) {
                const size_t src = static_cast<size_t>(i) * color_bpp;
                const size_t rgba_index = (pixel_index + i) * 4u;
                out_rgba[rgba_index + 0u] = run_bytes[src + 0u];
                out_rgba[rgba_index + 1u] = run_bytes[src + 1u];
                out_rgba[rgba_index + 2u] = run_bytes[src + 2u];
                out_rgba[rgba_index + 3u] = use_transparency ? run_bytes[src + 3u] : 255u;
            }
            return true;
        });
}

[[nodiscard]] DecodedSprite makeEmptyDecodedSprite() {
    DecodedSprite decoded;
    decoded.width = static_cast<uint16_t>(SpriteData::SPRITE_SIZE);
    decoded.height = static_cast<uint16_t>(SpriteData::SPRITE_SIZE);
    decoded.rgba_data.assign(SpriteData::RGBA_SIZE, 0u);
    return decoded;
}

bool readCompressedFromStream(std::ifstream& file,
                              const std::vector<uint32_t>& offsets,
                              uint32_t sprite_count,
                              size_t min_valid_offset,
                              size_t file_size,
                              uint32_t sprite_id,
                              std::vector<uint8_t>& out_buf,
                              bool& out_empty,
                              bool log_warnings = false) {
    out_empty = false;
    if (sprite_id == 0u || sprite_id > sprite_count || !file.is_open()) {
        return false;
    }
    const uint32_t offset = offsets[sprite_id - 1u];
    uint16_t payload_size = 0;
    const SprBinary::PayloadReadError err = SprBinary::readCompressedAtOffset(
        file, offset, min_valid_offset, file_size, out_buf, out_empty, &payload_size);
    if (err == SprBinary::PayloadReadError::Ok) {
        return true;
    }
    if (log_warnings) {
        if (err == SprBinary::PayloadReadError::InvalidOffset) {
            spdlog::warn("SprReader: invalid sprite {} offset {} (min={}, file_size={})",
                         sprite_id, offset, min_valid_offset, file_size);
        } else if (err == SprBinary::PayloadReadError::LengthOverflow) {
            spdlog::warn("SprReader: sprite {} payload length {} overflows file size {}",
                         sprite_id, payload_size, file_size);
        }
    }
    return false;
}

bool hasVisiblePixelsInRle(std::span<const uint8_t> compressed,
                           bool use_transparency) noexcept {
    bool visible = false;
    const uint8_t color_bpp = use_transparency ? 4u : 3u;
    (void)SprBinary::walkRleStream<false>(
        compressed, color_bpp, SpriteData::SPRITE_PIXELS,
        [&visible, use_transparency](size_t /*pixel_index*/,
                                     uint16_t colored_count,
                                     std::span<const uint8_t> run_bytes) noexcept {
            if (!use_transparency) {
                if (colored_count > 0u) {
                    visible = true;
                    return false;
                }
                return true;
            }
            for (uint16_t i = 0; i < colored_count; ++i) {
                if (run_bytes[static_cast<size_t>(i) * 4u + 3u] != 0u) {
                    visible = true;
                    return false;
                }
            }
            return true;
        });
    return visible;
}

class SprThreadLocalReader final : public ISpriteSource {
public:
    SprThreadLocalReader(std::ifstream file,
                         std::shared_ptr<const std::vector<uint32_t>> offsets,
                         size_t file_size,
                         size_t min_valid_offset,
                         uint32_t signature,
                         uint32_t sprite_count,
                         bool transparency,
                         uint64_t content_fingerprint)
        : file_(std::move(file)),
          offsets_(std::move(offsets)),
          file_size_(file_size),
          min_valid_offset_(min_valid_offset),
          signature_(signature),
          sprite_count_(sprite_count),
          transparency_(transparency),
          content_fingerprint_(content_fingerprint) {}

    [[nodiscard]] uint32_t getSpriteCount() const override { return sprite_count_; }
    [[nodiscard]] uint32_t getSignature() const override { return signature_; }
    [[nodiscard]] bool isTransparent() const override { return transparency_; }
    [[nodiscard]] std::pair<uint16_t, uint16_t>
    getSpriteDimensions(uint32_t /*sprite_id*/) const override {
        return {static_cast<uint16_t>(SpriteData::SPRITE_SIZE),
                static_cast<uint16_t>(SpriteData::SPRITE_SIZE)};
    }
    [[nodiscard]] uint64_t getContentFingerprint() const noexcept override {
        return content_fingerprint_;
    }

    [[nodiscard]] std::optional<DecodedSprite>
    loadDecodedSprite(uint32_t sprite_id) override {
        return loadDecodedSpriteWithTransparency(sprite_id, transparency_);
    }

    [[nodiscard]] std::optional<DecodedSprite>
    loadDecodedSpriteUncached(uint32_t sprite_id) override {
        return loadDecodedSpriteWithTransparency(sprite_id, transparency_);
    }

    [[nodiscard]] std::optional<DecodedSprite>
    loadDecodedSpriteWithTransparency(uint32_t sprite_id,
                                      bool use_transparency) override {
        if (sprite_id == 0u) {
            return makeEmptyDecodedSprite();
        }
        bool is_empty = false;
        if (!readCompressed(sprite_id, is_empty)) {
            return std::nullopt;
        }
        if (is_empty) {
            return makeEmptyDecodedSprite();
        }
        DecodedSprite decoded;
        decoded.width = static_cast<uint16_t>(SpriteData::SPRITE_SIZE);
        decoded.height = static_cast<uint16_t>(SpriteData::SPRITE_SIZE);
        decodeRleToRgba(scratch_compressed_, use_transparency, decoded.rgba_data);
        return decoded;
    }

    [[nodiscard]] bool hasVisiblePixels(uint32_t sprite_id) override {
        if (sprite_id == 0u) {
            return false;
        }
        bool is_empty = false;
        if (!readCompressed(sprite_id, is_empty) || is_empty) {
            return false;
        }
        return hasVisiblePixelsInRle(scratch_compressed_, transparency_);
    }

private:
    bool readCompressed(uint32_t sprite_id, bool& out_empty) {
        if (!offsets_) {
            return false;
        }
        return readCompressedFromStream(
            file_, *offsets_, sprite_count_, min_valid_offset_, file_size_,
            sprite_id, scratch_compressed_, out_empty);
    }

    std::ifstream file_;
    std::shared_ptr<const std::vector<uint32_t>> offsets_;
    size_t file_size_ = 0;
    size_t min_valid_offset_ = 0;
    uint32_t signature_ = 0;
    uint32_t sprite_count_ = 0;
    bool transparency_ = true;
    uint64_t content_fingerprint_ = 0;
    std::vector<uint8_t> scratch_compressed_;
};

} // namespace

bool SpriteData::decode(bool use_transparency) {
    if (is_decoded.load(std::memory_order_acquire)) {
        return true;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    if (is_decoded.load(std::memory_order_relaxed)) {
        return true;
    }

    if (is_empty || compressed_pixels.empty()) {
        rgba_data.assign(RGBA_SIZE, 0u);
    } else {
        decodeRleToRgba(compressed_pixels, use_transparency, rgba_data);
    }

    is_decoded.store(true, std::memory_order_release);
    return true;
}

SprResult SprReader::open(const std::filesystem::path& path,
                          uint32_t expected_signature,
                          bool extended,
                          bool transparency) {
    std::lock_guard lock(mutex_);

    SprResult result;
    file_path_.clear();
    extended_ = extended;
    transparency_ = transparency;
    file_size_ = 0;
    min_valid_offset_ = 0;
    signature_ = 0;
    sprite_count_ = 0;
    base_fingerprint_ = 0;
    cache_.clear();
    offsets_.reset();

    if (file_.is_open()) {
        file_.close();
    }

    const std::string path_utf8 = Utils::fromUtf8Path(path);
    file_.open(path, std::ios::binary | std::ios::ate);
    if (!file_) {
        result.error = "Failed to open file: " + path_utf8;
        return result;
    }

    const std::ifstream::pos_type end_pos = file_.tellg();
    if (end_pos < 0) {
        result.error = "Failed to query SPR file size: " + path_utf8;
        return result;
    }
    file_size_ = static_cast<size_t>(end_pos);
    SprBinary::HeaderLayout hdr;
    auto offsets = std::make_shared<std::vector<uint32_t>>();
    if (!SprBinary::readHeaderAndOffsets(file_, file_size_, extended_, expected_signature,
                                         /*max_sprite_count=*/0u, hdr, *offsets, &result.error)) {
        result.signature = hdr.signature;
        signature_ = hdr.signature;
        sprite_count_ = 0;
        return result;
    }

    result.signature = hdr.signature;
    signature_ = hdr.signature;
    min_valid_offset_ = hdr.min_valid_offset;
    sprite_count_ = hdr.sprite_count;
    result.sprite_count = sprite_count_;

    // Compute content fingerprint from header, full offset table, and sampled payloads.
    uint64_t fp = Utils::kFnv64OffsetBasis;
    constexpr std::array<uint8_t, 4> kSprTag{'S', 'P', 'R', 1u};
    Utils::fnv1a64MixBytes(fp, kSprTag);
    Utils::fnv1a64MixU32(fp, signature_);
    Utils::fnv1a64MixU32(fp, sprite_count_);
    Utils::fnv1a64MixU64(fp, static_cast<uint64_t>(file_size_));
    Utils::fnv1a64MixByte(fp, extended_ ? 1u : 0u);
    for (const uint32_t off : *offsets) {
        Utils::fnv1a64MixU32(fp, off);
    }

    if (sprite_count_ > 0) {
        constexpr uint32_t kSampleTarget = 32u;
        const uint32_t step = std::max<uint32_t>(1u, sprite_count_ / kSampleTarget);
        uint32_t sampled = 0;
        std::array<uint8_t, 21> sample_buf{};
        for (uint32_t idx = 0; idx < sprite_count_ && sampled < kSampleTarget; idx += step) {
            const uint32_t raw_off = (*offsets)[idx];
            if (raw_off == 0u) {
                continue;
            }
            const size_t off = static_cast<size_t>(raw_off);
            if (off < min_valid_offset_ || off + 5u > file_size_) {
                continue;
            }
            const size_t to_read = std::min<size_t>(sample_buf.size(), file_size_ - off);
            file_.seekg(static_cast<std::streamoff>(off), std::ios::beg);
            if (!file_) {
                file_.clear();
                break;
            }
            file_.read(reinterpret_cast<char*>(sample_buf.data()),
                       static_cast<std::streamsize>(to_read));
            if (!file_) {
                file_.clear();
                break;
            }
            Utils::fnv1a64MixU32(fp, idx);
            Utils::fnv1a64MixBytes(fp, std::span<const uint8_t>(sample_buf.data(), to_read));
            ++sampled;
        }
        file_.clear();
    }

    base_fingerprint_ = (fp == 0u) ? 1u : fp;
    file_path_ = path;
    offsets_ = std::move(offsets);

    spdlog::info("Opened SPR with {} sprites", sprite_count_);
    result.success = true;
    return result;
}

std::shared_ptr<SpriteData> SprReader::loadSprite(uint32_t sprite_id) {
    if (sprite_id == 0) {
        auto sprite = std::make_shared<SpriteData>();
        sprite->id = 0;
        sprite->is_empty = true;
        return sprite;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    if (auto it = cache_.find(sprite_id); it != cache_.end()) {
        return it->second;
    }

    if (!offsets_) {
        return nullptr;
    }

    auto sprite = std::make_shared<SpriteData>();
    sprite->id = sprite_id;
    bool is_empty = false;
    if (!readCompressedFromStream(file_, *offsets_, sprite_count_,
                                  min_valid_offset_, file_size_, sprite_id,
                                  sprite->compressed_pixels, is_empty, true)) {
        return nullptr;
    }
    sprite->is_empty = is_empty;
    sprite->compressed_size = static_cast<uint16_t>(sprite->compressed_pixels.size());
    cache_[sprite_id] = sprite;
    return sprite;
}

std::optional<DecodedSprite> SprReader::loadDecodedSprite(uint32_t sprite_id) {
    return loadDecodedSpriteWithTransparency(sprite_id, isTransparent());
}

std::optional<DecodedSprite>
SprReader::loadDecodedSpriteUncached(uint32_t sprite_id) {
    if (sprite_id == 0u) {
        return makeEmptyDecodedSprite();
    }

    std::vector<uint8_t> compressed_buf;
    bool use_transparency = true;
    bool is_empty = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        use_transparency = transparency_;

        if (auto it = cache_.find(sprite_id); it != cache_.end()) {
            const auto& spr = it->second;
            if (!spr) {
                return std::nullopt;
            }
            if (spr->is_decoded.load(std::memory_order_acquire)) {
                if (spr->rgba_data.size() < SpriteData::RGBA_SIZE) {
                    return std::nullopt;
                }
                DecodedSprite decoded;
                decoded.width = static_cast<uint16_t>(SpriteData::SPRITE_SIZE);
                decoded.height = static_cast<uint16_t>(SpriteData::SPRITE_SIZE);
                decoded.rgba_data = spr->rgba_data;
                return decoded;
            }
            if (spr->is_empty || spr->compressed_pixels.empty()) {
                is_empty = true;
            } else {
                compressed_buf = spr->compressed_pixels;
            }
        } else {
            if (!offsets_ ||
                !readCompressedFromStream(file_, *offsets_, sprite_count_,
                                          min_valid_offset_, file_size_,
                                          sprite_id, compressed_buf, is_empty)) {
                return std::nullopt;
            }
        }
    }

    if (is_empty) {
        return makeEmptyDecodedSprite();
    }

    DecodedSprite decoded;
    decoded.width = static_cast<uint16_t>(SpriteData::SPRITE_SIZE);
    decoded.height = static_cast<uint16_t>(SpriteData::SPRITE_SIZE);
    decodeRleToRgba(compressed_buf, use_transparency, decoded.rgba_data);
    return decoded;
}

uint64_t SprReader::getContentFingerprint() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return finalizeSprFingerprint(base_fingerprint_, transparency_);
}

std::unique_ptr<ISpriteSource> SprReader::createThreadLocalReader() const {
    std::filesystem::path path;
    std::shared_ptr<const std::vector<uint32_t>> offsets;
    size_t file_size = 0;
    size_t min_valid_offset = 0;
    uint32_t signature = 0;
    uint32_t sprite_count = 0;
    bool transparency = true;
    uint64_t fingerprint = 0;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!file_.is_open() || file_path_.empty() || !offsets_) {
            return nullptr;
        }
        path = file_path_;
        offsets = offsets_;
        file_size = file_size_;
        min_valid_offset = min_valid_offset_;
        signature = signature_;
        sprite_count = sprite_count_;
        transparency = transparency_;
        fingerprint = finalizeSprFingerprint(base_fingerprint_, transparency_);
    }

    std::ifstream worker_file(path, std::ios::binary);
    if (!worker_file.is_open()) {
        return nullptr;
    }

    return std::make_unique<SprThreadLocalReader>(
        std::move(worker_file), std::move(offsets), file_size, min_valid_offset,
        signature, sprite_count, transparency, fingerprint);
}

std::optional<DecodedSprite>
SprReader::loadDecodedSpriteWithTransparency(uint32_t sprite_id,
                                             bool use_transparency) {
    auto sprite = loadSprite(sprite_id);
    if (!sprite) {
        return std::nullopt;
    }
    if (!sprite->is_decoded.load(std::memory_order_acquire)) {
        if (!sprite->decode(use_transparency)) {
            return std::nullopt;
        }
    }
    if (sprite->rgba_data.size() < SpriteData::RGBA_SIZE) {
        return std::nullopt;
    }
    DecodedSprite decoded;
    decoded.width = static_cast<uint16_t>(SpriteData::SPRITE_SIZE);
    decoded.height = static_cast<uint16_t>(SpriteData::SPRITE_SIZE);
    decoded.rgba_data = sprite->rgba_data;
    return decoded;
}

bool SprReader::hasVisiblePixels(uint32_t sprite_id) {
    if (sprite_id == 0) {
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    if (auto it = cache_.find(sprite_id); it != cache_.end()) {
        const auto &spr = it->second;
        if (!spr || spr->is_empty || spr->compressed_pixels.empty()) {
            return false;
        }
        if (spr->is_decoded.load(std::memory_order_acquire)) {
            for (size_t i = 3; i < spr->rgba_data.size(); i += 4) {
                if (spr->rgba_data[i] != 0) {
                    return true;
                }
            }
            return false;
        }
        return hasVisiblePixelsInRle(spr->compressed_pixels, transparency_);
    }

    if (!offsets_) {
        return false;
    }
    std::vector<uint8_t> compressed_buf;
    bool is_empty = false;
    if (!readCompressedFromStream(file_, *offsets_, sprite_count_,
                                  min_valid_offset_, file_size_, sprite_id,
                                  compressed_buf, is_empty) ||
        is_empty) {
        return false;
    }
    return hasVisiblePixelsInRle(compressed_buf, transparency_);
}

} // namespace IO
} // namespace MapEditor
