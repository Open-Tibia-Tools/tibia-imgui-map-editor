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
};

} // namespace MapEditor::IO
