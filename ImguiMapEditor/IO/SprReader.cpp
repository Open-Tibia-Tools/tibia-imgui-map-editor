#include "SprReader.h"
#include "Utils/PathUtf8.h"
#include <array>
#include <cstring>
#include <fstream>
#include <span>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace IO {
namespace {

bool hasVisiblePixelsInRle(std::span<const uint8_t> compressed,
                           bool use_transparency) noexcept {
    const uint8_t color_bpp = use_transparency ? 4u : 3u;
    size_t read_pos = 0;
    size_t pixel_index = 0;

    while (read_pos < compressed.size() &&
           pixel_index < SpriteData::SPRITE_PIXELS) {
        if (read_pos + 2 > compressed.size()) {
            break;
        }
        const uint16_t transparent_count = static_cast<uint16_t>(
            compressed[read_pos] | (compressed[read_pos + 1] << 8));
        read_pos += 2;

        if (pixel_index + transparent_count > SpriteData::SPRITE_PIXELS) {
            break;
        }
        pixel_index += transparent_count;

        if (pixel_index >= SpriteData::SPRITE_PIXELS) {
            break;
        }

        if (read_pos + 2 > compressed.size()) {
            break;
        }
        const uint16_t colored_count = static_cast<uint16_t>(
            compressed[read_pos] | (compressed[read_pos + 1] << 8));
        read_pos += 2;

        if (pixel_index + colored_count > SpriteData::SPRITE_PIXELS) {
            break;
        }

        const size_t colored_bytes =
            static_cast<size_t>(colored_count) * color_bpp;
        if (read_pos + colored_bytes > compressed.size()) {
            break;
        }

        if (!use_transparency) {
            if (colored_count > 0) {
                return true;
            }
        } else {
            for (uint16_t i = 0; i < colored_count; ++i) {
                const uint8_t alpha =
                    compressed[read_pos + static_cast<size_t>(i) * 4u + 3u];
                if (alpha != 0) {
                    return true;
                }
            }
        }

        read_pos += colored_bytes;
        pixel_index += colored_count;
    }

    return false;
}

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
        rgba_data.assign(RGBA_SIZE, 0);
        is_decoded.store(true, std::memory_order_release);
        return true;
    }

    rgba_data.assign(RGBA_SIZE, 0);

    const uint8_t color_bpp = use_transparency ? 4 : 3;
    size_t read_pos = 0;
    size_t pixel_index = 0;

    while (read_pos < compressed_pixels.size() && pixel_index < SPRITE_PIXELS) {
        if (read_pos + 2 > compressed_pixels.size()) {
            break;
        }

        const uint16_t transparent_count = static_cast<uint16_t>(
            compressed_pixels[read_pos] | (compressed_pixels[read_pos + 1] << 8));
        read_pos += 2;

        if (pixel_index + transparent_count > SPRITE_PIXELS) {
            break;
        }
        pixel_index += transparent_count;

        if (pixel_index >= SPRITE_PIXELS) {
            break;
        }

        if (read_pos + 2 > compressed_pixels.size()) {
            break;
        }

        const uint16_t colored_count = static_cast<uint16_t>(
            compressed_pixels[read_pos] | (compressed_pixels[read_pos + 1] << 8));
        read_pos += 2;

        if (pixel_index + colored_count > SPRITE_PIXELS) {
            break;
        }

        const size_t colored_bytes = static_cast<size_t>(colored_count) * color_bpp;
        if (read_pos + colored_bytes > compressed_pixels.size()) {
            break;
        }

        for (uint16_t i = 0; i < colored_count; ++i) {
            const uint8_t r = compressed_pixels[read_pos++];
            const uint8_t g = compressed_pixels[read_pos++];
            const uint8_t b = compressed_pixels[read_pos++];
            const uint8_t a = use_transparency ? compressed_pixels[read_pos++] : 255;

            const size_t rgba_index = pixel_index * 4;
            rgba_data[rgba_index + 0] = r;
            rgba_data[rgba_index + 1] = g;
            rgba_data[rgba_index + 2] = b;
            rgba_data[rgba_index + 3] = a;

            pixel_index++;
        }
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
    extended_ = extended;
    transparency_ = transparency;
    file_size_ = 0;
    min_valid_offset_ = 0;
    signature_ = 0;
    sprite_count_ = 0;
    cache_.clear();
    offsets_.clear();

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
    file_.seekg(0, std::ios::beg);

    const size_t header_size = extended_ ? 8u : 6u;
    if (file_size_ < header_size) {
        result.error = "SPR file too small for header";
        return result;
    }

    uint32_t signature = 0;
    file_.read(reinterpret_cast<char*>(&signature), 4);
    if (!file_) {
        result.error = "Failed to read signature";
        return result;
    }

    result.signature = signature;
    signature_ = signature;

    if (expected_signature != 0 && signature != expected_signature) {
        result.error = "Signature mismatch. Expected: " +
                       std::to_string(expected_signature) +
                       ", Got: " + std::to_string(signature);
        return result;
    }

    if (extended_) {
        file_.read(reinterpret_cast<char*>(&sprite_count_), 4);
    } else {
        uint16_t count16 = 0;
        file_.read(reinterpret_cast<char*>(&count16), 2);
        sprite_count_ = count16;
    }

    if (!file_) {
        result.error = "Failed to read sprite count";
        return result;
    }

    const uint64_t min_offset = static_cast<uint64_t>(header_size) + static_cast<uint64_t>(sprite_count_) * 4u;
    if (min_offset > file_size_) {
        result.error = "SPR offset table exceeds file size";
        sprite_count_ = 0;
        return result;
    }
    min_valid_offset_ = static_cast<size_t>(min_offset);
    result.sprite_count = sprite_count_;

    offsets_.resize(sprite_count_);
    if (sprite_count_ > 0) {
        file_.read(reinterpret_cast<char*>(offsets_.data()),
                   static_cast<std::streamsize>(sprite_count_) * 4);
    }

    if (!file_) {
        result.error = "Failed to read sprite offsets";
        offsets_.clear();
        sprite_count_ = 0;
        return result;
    }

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

    if (sprite_id > sprite_count_ || !file_.is_open()) {
        return nullptr;
    }

    const uint32_t offset = offsets_[sprite_id - 1];
    if (offset == 0) {
        auto sprite = std::make_shared<SpriteData>();
        sprite->id = sprite_id;
        sprite->is_empty = true;
        cache_[sprite_id] = sprite;
        return sprite;
    }

    const size_t off = static_cast<size_t>(offset);
    if (off < min_valid_offset_ || off + 5 > file_size_) {
        spdlog::warn("SprReader: invalid sprite {} offset {} (min={}, file_size={})",
                     sprite_id, offset, min_valid_offset_, file_size_);
        return nullptr;
    }

    file_.seekg(static_cast<std::streamoff>(off + 3), std::ios::beg);
    if (!file_) {
        return nullptr;
    }

    uint16_t size = 0;
    file_.read(reinterpret_cast<char*>(&size), 2);
    if (!file_) {
        return nullptr;
    }

    if (off + 5 + static_cast<size_t>(size) > file_size_) {
        spdlog::warn("SprReader: sprite {} payload length {} overflows file size {}",
                     sprite_id, size, file_size_);
        return nullptr;
    }

    auto sprite = std::make_shared<SpriteData>();
    sprite->id = sprite_id;
    sprite->compressed_size = size;

    if (size > 0) {
        sprite->compressed_pixels.resize(size);
        file_.read(reinterpret_cast<char*>(sprite->compressed_pixels.data()), size);
        if (!file_) {
            return nullptr;
        }
        sprite->is_empty = false;
    } else {
        sprite->is_empty = true;
    }

    cache_[sprite_id] = sprite;
    return sprite;
}

std::optional<DecodedSprite> SprReader::loadDecodedSprite(uint32_t sprite_id) {
    return loadDecodedSpriteWithTransparency(sprite_id, isTransparent());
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

    if (sprite_id > sprite_count_ || !file_.is_open()) {
        return false;
    }

    const uint32_t offset = offsets_[sprite_id - 1];
    if (offset == 0) {
        return false;
    }

    const size_t off = static_cast<size_t>(offset);
    if (off < min_valid_offset_ || off + 5 > file_size_) {
        return false;
    }

    file_.seekg(static_cast<std::streamoff>(off + 3), std::ios::beg);
    if (!file_) {
        return false;
    }

    uint16_t size = 0;
    file_.read(reinterpret_cast<char *>(&size), 2);
    if (!file_ || size == 0 || off + 5 + static_cast<size_t>(size) > file_size_) {
        return false;
    }

    if (size <= 4096u) {
        std::array<uint8_t, 4096> stackBuf{};
        file_.read(reinterpret_cast<char *>(stackBuf.data()), size);
        if (!file_) {
            return false;
        }
        return hasVisiblePixelsInRle(std::span<const uint8_t>(stackBuf.data(), size),
                                     transparency_);
    }

    std::vector<uint8_t> heapBuf(size);
    file_.read(reinterpret_cast<char *>(heapBuf.data()), size);
    if (!file_) {
        return false;
    }
    return hasVisiblePixelsInRle(heapBuf, transparency_);
}

} // namespace IO
} // namespace MapEditor
