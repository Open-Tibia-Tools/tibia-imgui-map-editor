#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>
#include "Core/Config.h"
#include "IO/ISpriteSource.h"

namespace MapEditor {
namespace IO {

/**
 * Represents a sprite loaded from SPR file
 * Contains compressed pixel data
 */
struct SpriteData {
    uint32_t id = 0;
    uint16_t compressed_size = 0;
    std::vector<uint8_t> compressed_pixels;
    bool is_empty = true;

    // Decoded RGBA data (populated lazily)
    std::vector<uint8_t> rgba_data;

    std::atomic<bool> is_decoded{false};

    /**
     * Decode the sprite to RGBA format
     * @param use_transparency If true, read 4 bytes per colored pixel (RGBA) else 3 (RGB)
     * @return true if decoding successful
     */
    bool decode(bool use_transparency = true);

    static constexpr uint32_t SPRITE_SIZE = Config::Rendering::SPRITE_SIZE;
    static constexpr uint32_t SPRITE_PIXELS = SPRITE_SIZE * SPRITE_SIZE;
    static constexpr uint32_t RGBA_SIZE = SPRITE_PIXELS * 4;

private:
    std::mutex mutex_;
};

/**
 * Result of SPR parsing
 */
struct SprResult {
    bool success = false;
    uint32_t signature = 0;
    uint32_t sprite_count = 0;
    std::string error;
};

/**
 * Reads Tibia .spr sprite files
 * Provides lazy loading of individual 32x32 sprites
 */
class SprReader : public ISpriteSource {
public:
    SprReader() = default;
    ~SprReader() override = default;

    // No copy (file handle)
    SprReader(const SprReader&) = delete;
    SprReader& operator=(const SprReader&) = delete;

    // Move disabled: std::mutex makes the reader non-movable.
    SprReader(SprReader&&) = delete;
    SprReader& operator=(SprReader&&) = delete;

    /**
     * Open a .spr file
     * @param path Path to Tibia.spr
     * @param expected_signature Expected signature for validation (0 to skip)
     * @param extended True for extended sprite IDs (Tibia 9.60+)
     * @param transparency True for alpha channel per colored pixel
     * @return Result with sprite count and validation
     */
    SprResult open(const std::filesystem::path& path,
                   uint32_t expected_signature = 0,
                   bool extended = false,
                   bool transparency = true);

    void setTransparent(bool transparency) {
        std::lock_guard lock(mutex_);
        transparency_ = transparency;
    }

    /**
     * Load a specific sprite
     * @param sprite_id Sprite ID (1-based, 0 is blank)
     * @return Sprite data or nullptr if not found/invalid
     */
    std::shared_ptr<SpriteData> loadSprite(uint32_t sprite_id);

    // ISpriteSource interface
    [[nodiscard]] AsyncPreviewDecodeMode
    asyncPreviewDecodeMode() const noexcept override {
        return AsyncPreviewDecodeMode::ThreadLocalReaderWorkers;
    }

    [[nodiscard]] uint32_t getSpriteCount() const override {
        std::lock_guard lock(mutex_);
        return sprite_count_;
    }

    [[nodiscard]] uint32_t getSignature() const override {
        std::lock_guard lock(mutex_);
        return signature_;
    }

    [[nodiscard]] bool isTransparent() const override {
        std::lock_guard lock(mutex_);
        return transparency_;
    }

    [[nodiscard]] std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t /*sprite_id*/) const override {
        return {static_cast<uint16_t>(SpriteData::SPRITE_SIZE),
                static_cast<uint16_t>(SpriteData::SPRITE_SIZE)};
    }

    [[nodiscard]] std::optional<DecodedSprite> loadDecodedSprite(uint32_t sprite_id) override;
    [[nodiscard]] std::optional<DecodedSprite>
    loadDecodedSpriteUncached(uint32_t sprite_id) override;
    [[nodiscard]] std::optional<DecodedSprite>
    loadDecodedSpriteWithTransparency(uint32_t sprite_id,
                                      bool use_transparency) override;
    [[nodiscard]] uint64_t getContentFingerprint() const noexcept override;
    [[nodiscard]] std::unique_ptr<ISpriteSource>
    createThreadLocalReader() const override;
    [[nodiscard]] bool hasVisiblePixels(uint32_t sprite_id) override;

    bool isOpen() const {
        std::lock_guard lock(mutex_);
        return file_.is_open();
    }

private:
    mutable std::mutex mutex_;
    std::filesystem::path file_path_;
    std::ifstream file_;
    size_t file_size_ = 0;
    size_t min_valid_offset_ = 0;
    uint32_t signature_ = 0;
    uint32_t sprite_count_ = 0;
    bool extended_ = false;
    bool transparency_ = true;
    uint64_t base_fingerprint_ = 0;
    std::shared_ptr<const std::vector<uint32_t>> offsets_;

    std::unordered_map<uint32_t, std::shared_ptr<SpriteData>> cache_;
};

} // namespace IO
} // namespace MapEditor
