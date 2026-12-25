#pragma once

#include <cstddef>
#include <cstdint>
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

/**
 * Unified read-only interface for sprite backing stores (.spr and Protobuf sheets).
 * Implementations must be thread-safe for concurrent worker-thread decoding.
 */
class ISpriteSource {
public:
    virtual ~ISpriteSource() = default;

    [[nodiscard]] virtual uint32_t getSpriteCount() const = 0;
    [[nodiscard]] virtual uint32_t getSignature() const = 0;
    [[nodiscard]] virtual bool isTransparent() const = 0;
    [[nodiscard]] virtual std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t sprite_id) const = 0;
    [[nodiscard]] virtual std::optional<DecodedSprite> loadDecodedSprite(uint32_t sprite_id) = 0;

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
