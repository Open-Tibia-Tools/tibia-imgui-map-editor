#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace MapEditor::IO {

/**
 * Decoded sprite pixel buffer (top-down RGBA8).
 */
struct DecodedSprite {
    uint16_t width = 32;
    uint16_t height = 32;
    std::vector<uint8_t> rgba_data; // width * height * 4 bytes, top-down RGBA8

    [[nodiscard]] bool valid() const noexcept {
        return width > 0 && height > 0 &&
               rgba_data.size() >= static_cast<size_t>(width) * height * 4;
    }
};

enum class AsyncPreviewDecodeMode : uint8_t {
    SynchronousOnly = 0,
    SharedSourceWorkers = 1,
    ThreadLocalReaderWorkers = 2
};

/**
 * Unified read-only interface for sprite backing stores (.spr and Protobuf sheets).
 * Implementations must be thread-safe for concurrent worker-thread decoding.
 */
class ISpriteSource {
public:
    virtual ~ISpriteSource() = default;

    [[nodiscard]] virtual AsyncPreviewDecodeMode
    asyncPreviewDecodeMode() const noexcept {
        return AsyncPreviewDecodeMode::SynchronousOnly;
    }

    [[nodiscard]] virtual uint32_t getSpriteCount() const = 0;
    [[nodiscard]] virtual uint32_t getSignature() const = 0;
    [[nodiscard]] virtual bool isTransparent() const = 0;
    [[nodiscard]] virtual std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t sprite_id) const = 0;
    [[nodiscard]] virtual std::optional<DecodedSprite> loadDecodedSprite(uint32_t sprite_id) = 0;

    /**
     * Load and decode a sprite without inserting it into unbounded in-memory
     * caches (used by full-catalog scans such as VisualSimilarityService).
     * Default delegates to loadDecodedSprite().
     */
    [[nodiscard]] virtual std::optional<DecodedSprite>
    loadDecodedSpriteUncached(uint32_t sprite_id) {
        return loadDecodedSprite(sprite_id);
    }

    /**
     * Content/asset fingerprint hash for validating persistent sprite caches
     * (never keyed by client display name). Returns 0 if unknown/uncacheable.
     */
    [[nodiscard]] virtual uint64_t getContentFingerprint() const noexcept {
        return 0u;
    }

    /**
     * Optionally create a lightweight independent read-only sprite reader
     * suitable for dedicated use on a single worker thread with zero mutex
     * contention against this source. Returns nullptr when not supported or
     * when this source is already efficiently shareable across worker threads.
     */
    [[nodiscard]] virtual std::unique_ptr<ISpriteSource>
    createThreadLocalReader() const {
        return nullptr;
    }

    /**
     * Load and decode a sprite with an explicit transparency override.
     * Sources without caller-configurable alpha decoding fall back to
     * loadDecodedSprite(sprite_id).
     */
    [[nodiscard]] virtual std::optional<DecodedSprite>
    loadDecodedSpriteWithTransparency(uint32_t sprite_id,
                                      bool use_transparency) {
        (void)use_transparency;
        return loadDecodedSprite(sprite_id);
    }

    /**
     * Fast visibility check returning true if the sprite has at least one pixel
     * with non-zero alpha. Default implementation decodes via loadDecodedSprite().
     */
    [[nodiscard]] virtual bool hasVisiblePixels(uint32_t sprite_id) {
        if (sprite_id == 0) {
            return false;
        }
        const auto decoded = loadDecodedSprite(sprite_id);
        if (!decoded || !decoded->valid()) {
            return false;
        }
        for (size_t i = 3; i < decoded->rgba_data.size(); i += 4) {
            if (decoded->rgba_data[i] != 0) {
                return true;
            }
        }
        return false;
    }
};

} // namespace MapEditor::IO
