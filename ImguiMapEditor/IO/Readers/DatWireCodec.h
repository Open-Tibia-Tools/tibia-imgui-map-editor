#pragma once

#include "IO/BinaryReader.h"
#include "IO/Flags/CanonicalFlags.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>

namespace MapEditor::IO::DatWire {

inline constexpr size_t kDatHeaderSize = 12u;
inline constexpr uint32_t kMaxThingSprites = 100000u;
inline constexpr std::array<size_t, 8> kBonesWireOrder{
    0u, 1u, 4u, 5u, 2u, 3u, 6u, 7u};

struct DatHeader {
    uint32_t signature = 0;
    uint16_t max_item_id = 0;
    uint16_t max_outfit_id = 0;
    uint16_t max_effect_id = 0;
    uint16_t max_missile_id = 0;
};

struct SpanByteSource {
    std::span<const uint8_t> bytes;
    size_t pos = 0;

    [[nodiscard]] bool skip(size_t n) noexcept {
        if (n > bytes.size() - pos) {
            return false;
        }
        pos += n;
        return true;
    }

    [[nodiscard]] bool readU8(uint8_t& out) noexcept {
        if (bytes.size() - pos < 1u) {
            return false;
        }
        out = bytes[pos++];
        return true;
    }

    [[nodiscard]] bool readU16(uint16_t& out) noexcept {
        if (bytes.size() - pos < 2u) {
            return false;
        }
        out = static_cast<uint16_t>(
            bytes[pos] | (static_cast<uint16_t>(bytes[pos + 1u]) << 8u));
        pos += 2u;
        return true;
    }

    [[nodiscard]] bool readS16(int16_t& out) noexcept {
        uint16_t raw = 0;
        if (!readU16(raw)) {
            return false;
        }
        out = static_cast<int16_t>(raw);
        return true;
    }

    [[nodiscard]] bool readU32(uint32_t& out) noexcept {
        if (bytes.size() - pos < 4u) {
            return false;
        }
        out = static_cast<uint32_t>(bytes[pos]) |
              (static_cast<uint32_t>(bytes[pos + 1u]) << 8u) |
              (static_cast<uint32_t>(bytes[pos + 2u]) << 16u) |
              (static_cast<uint32_t>(bytes[pos + 3u]) << 24u);
        pos += 4u;
        return true;
    }

    [[nodiscard]] bool readString(uint16_t len, std::string& out) {
        if (len > bytes.size() - pos) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(bytes.data() + pos), len);
        pos += len;
        return true;
    }
};

struct BinaryReaderSource {
    BinaryReader& reader;

    [[nodiscard]] bool skip(size_t n) {
        return reader.skip(n);
    }

    [[nodiscard]] bool readU8(uint8_t& out) {
        out = reader.readU8();
        return reader.good();
    }

    [[nodiscard]] bool readU16(uint16_t& out) {
        out = reader.readU16();
        return reader.good();
    }

    [[nodiscard]] bool readS16(int16_t& out) {
        out = reader.readS16();
        return reader.good();
    }

    [[nodiscard]] bool readU32(uint32_t& out) {
        out = reader.readU32();
        return reader.good();
    }

    [[nodiscard]] bool readString(uint16_t len, std::string& out) {
        out = reader.readString(len);
        return reader.good();
    }
};

template <typename Source>
[[nodiscard]] bool readHeader(Source& src, DatHeader& out) {
    return src.readU32(out.signature) &&
           src.readU16(out.max_item_id) &&
           src.readU16(out.max_outfit_id) &&
           src.readU16(out.max_effect_id) &&
           src.readU16(out.max_missile_id);
}

enum class FlagStatus : uint8_t {
    Handled,
    Unknown,
    ReadError,
};

struct NullFlagSink {
    void onSimpleFlag(uint8_t) noexcept {}
    void onGround(uint16_t) noexcept {}
    void onWritable(uint16_t, bool) noexcept {}
    void onLight(uint16_t, uint16_t) noexcept {}
    void onOffset(int16_t, int16_t) noexcept {}
    void onElevation(uint16_t) noexcept {}
    void onMinimapColor(uint16_t) noexcept {}
    void onLensHelp(uint16_t) noexcept {}
    void onCloth(uint16_t) noexcept {}
    void onDefaultAction(uint16_t) noexcept {}
    void onBones(const std::array<int16_t, 8>&) noexcept {}
    void onMarketItem(uint16_t, uint16_t, uint16_t, std::string&&, uint16_t, uint16_t) noexcept {}

    template <typename Source>
    [[nodiscard]] bool consumeMarketName(Source& src, uint16_t len, std::string& /*out*/) noexcept {
        return src.skip(len);
    }
};

template <typename Source, typename Sink>
[[nodiscard]] FlagStatus dispatchCanonicalFlag(Source& src, uint8_t flag, Sink& sink) {
    using namespace CanonicalFlags;

    switch (flag) {
        case GROUND: {
            uint16_t speed = 0;
            if (!src.readU16(speed)) return FlagStatus::ReadError;
            sink.onGround(speed);
            return FlagStatus::Handled;
        }
        case WRITABLE:
        case WRITABLE_ONCE: {
            uint16_t max_len = 0;
            if (!src.readU16(max_len)) return FlagStatus::ReadError;
            sink.onWritable(max_len, flag == WRITABLE_ONCE);
            return FlagStatus::Handled;
        }
        case HAS_LIGHT: {
            uint16_t level = 0;
            uint16_t color = 0;
            if (!src.readU16(level) || !src.readU16(color)) return FlagStatus::ReadError;
            sink.onLight(level, color);
            return FlagStatus::Handled;
        }
        case HAS_OFFSET: {
            int16_t dx = 0;
            int16_t dy = 0;
            if (!src.readS16(dx) || !src.readS16(dy)) return FlagStatus::ReadError;
            sink.onOffset(dx, dy);
            return FlagStatus::Handled;
        }
        case HAS_ELEVATION: {
            uint16_t elevation = 0;
            if (!src.readU16(elevation)) return FlagStatus::ReadError;
            sink.onElevation(elevation);
            return FlagStatus::Handled;
        }
        case MINI_MAP: {
            uint16_t color = 0;
            if (!src.readU16(color)) return FlagStatus::ReadError;
            sink.onMinimapColor(color);
            return FlagStatus::Handled;
        }
        case LENS_HELP: {
            uint16_t lens = 0;
            if (!src.readU16(lens)) return FlagStatus::ReadError;
            sink.onLensHelp(lens);
            return FlagStatus::Handled;
        }
        case CLOTH: {
            uint16_t slot = 0;
            if (!src.readU16(slot)) return FlagStatus::ReadError;
            sink.onCloth(slot);
            return FlagStatus::Handled;
        }
        case MARKET_ITEM: {
            uint16_t category = 0;
            uint16_t trade_as = 0;
            uint16_t show_as = 0;
            uint16_t name_len = 0;
            std::string name;
            uint16_t profession = 0;
            uint16_t level = 0;
            if (!src.readU16(category) || !src.readU16(trade_as) ||
                !src.readU16(show_as) || !src.readU16(name_len) ||
                !sink.consumeMarketName(src, name_len, name) ||
                !src.readU16(profession) || !src.readU16(level)) {
                return FlagStatus::ReadError;
            }
            sink.onMarketItem(category, trade_as, show_as, std::move(name), profession, level);
            return FlagStatus::Handled;
        }
        case DEFAULT_ACTION: {
            uint16_t action = 0;
            if (!src.readU16(action)) return FlagStatus::ReadError;
            sink.onDefaultAction(action);
            return FlagStatus::Handled;
        }
        case HAS_BONES: {
            std::array<int16_t, 8> offsets{};
            for (const size_t idx : kBonesWireOrder) {
                if (!src.readS16(offsets[idx])) return FlagStatus::ReadError;
            }
            sink.onBones(offsets);
            return FlagStatus::Handled;
        }
        case GROUND_BORDER:
        case ON_BOTTOM:
        case ON_TOP:
        case CONTAINER:
        case STACKABLE:
        case FORCE_USE:
        case MULTI_USE:
        case FLUID_CONTAINER:
        case FLUID:
        case UNPASSABLE:
        case UNMOVEABLE:
        case BLOCK_MISSILE:
        case BLOCK_PATHFINDER:
        case PICKUPABLE:
        case HANGABLE:
        case HOOK_SOUTH:
        case HOOK_EAST:
        case ROTATABLE:
        case DONT_HIDE:
        case TRANSLUCENT:
        case LYING_OBJECT:
        case ANIMATE_ALWAYS:
        case FULL_GROUND:
        case IGNORE_LOOK:
        case WRAPPABLE:
        case UNWRAPPABLE:
        case TOP_EFFECT:
        case USABLE:
        case NO_MOVE_ANIMATION:
        case FLOOR_CHANGE:
        case CHARGEABLE:
            sink.onSimpleFlag(flag);
            return FlagStatus::Handled;
        default:
            return FlagStatus::Unknown;
    }
}

struct PatternParseConfig {
    bool uses_extended = false;
    bool has_frame_durations = false;
    bool read_pattern_z = true;
    bool validate_anim_mode = false;
};

struct PatternDimensions {
    uint8_t width = 1;
    uint8_t height = 1;
    uint8_t layers = 1;
    uint8_t pattern_x = 1;
    uint8_t pattern_y = 1;
    uint8_t pattern_z = 1;
    uint8_t frames = 1;
    uint32_t sprite_count = 0;

    [[nodiscard]] bool hasSuspiciousDimensions() const noexcept {
        return width > 8u || height > 8u || layers > 4u ||
               ((width > 0u || height > 0u) &&
                (width == 0u || height == 0u || layers == 0u ||
                 pattern_x == 0u || pattern_y == 0u || pattern_z == 0u || frames == 0u));
    }
};

enum class PatternStatus : uint8_t {
    Ok,
    ReadError,
    InvalidAnimMode,
    SpriteCountExceeded,
};

template <typename Source, typename Sink>
[[nodiscard]] PatternStatus parsePatternGroup(Source& src,
                                              const PatternParseConfig& cfg,
                                              Sink& sink,
                                              PatternDimensions& out_dims) {
    out_dims = {};
    if (!src.readU8(out_dims.width) || !src.readU8(out_dims.height)) {
        return PatternStatus::ReadError;
    }
    if (out_dims.width > 1u || out_dims.height > 1u) {
        uint8_t exact_size = 0;
        if (!src.readU8(exact_size)) {
            return PatternStatus::ReadError;
        }
    }
    if (!src.readU8(out_dims.layers) ||
        !src.readU8(out_dims.pattern_x) ||
        !src.readU8(out_dims.pattern_y)) {
        return PatternStatus::ReadError;
    }
    if (cfg.read_pattern_z) {
        if (!src.readU8(out_dims.pattern_z)) {
            return PatternStatus::ReadError;
        }
    } else {
        out_dims.pattern_z = 1u;
    }
    if (!src.readU8(out_dims.frames)) {
        return PatternStatus::ReadError;
    }

    sink.onDimensions(out_dims);

    if (out_dims.frames > 1u && cfg.has_frame_durations) {
        uint8_t anim_mode = 0;
        uint32_t loop_count = 0;
        uint8_t start_frame = 0;
        if (!src.readU8(anim_mode)) {
            return PatternStatus::ReadError;
        }
        if (cfg.validate_anim_mode && anim_mode > 1u) {
            return PatternStatus::InvalidAnimMode;
        }
        if (!src.readU32(loop_count) || !src.readU8(start_frame)) {
            return PatternStatus::ReadError;
        }
        if (!sink.consumeFrameDurations(src, anim_mode, static_cast<int32_t>(loop_count),
                                        start_frame, out_dims.frames)) {
            return PatternStatus::ReadError;
        }
    } else if (out_dims.frames > 1u) {
        sink.onLegacyAnimation();
    }

    const uint64_t total = static_cast<uint64_t>(out_dims.width) * out_dims.height *
                           out_dims.layers * out_dims.pattern_x *
                           out_dims.pattern_y * out_dims.pattern_z * out_dims.frames;
    if (total > kMaxThingSprites) {
        return PatternStatus::SpriteCountExceeded;
    }
    out_dims.sprite_count = static_cast<uint32_t>(total);

    if (!sink.consumeSprites(src, out_dims.sprite_count, cfg.uses_extended)) {
        return PatternStatus::ReadError;
    }
    return PatternStatus::Ok;
}

enum class OutfitGroupStatus : uint8_t {
    Ok,
    ReadError,
    EmptyGroupsDisallowed,
    InvalidGroupCount,
    InvalidPattern,
    NonEmptyUnknownGroup,
    DuplicateGroup,
};

struct OutfitGroupErrorDetail {
    OutfitGroupStatus status = OutfitGroupStatus::Ok;
    uint8_t bad_value = 0;
    uint32_t bad_sprite_count = 0;
    PatternStatus pattern_status = PatternStatus::Ok;
};

template <typename Source, typename OnSlotPattern, typename OnExtraPattern>
[[nodiscard]] OutfitGroupErrorDetail parseOutfitFrameGroups(
    Source& src,
    bool strict_slots,
    bool allow_empty_groups,
    OnSlotPattern&& on_slot_pattern,
    OnExtraPattern&& on_extra_pattern) {
    uint8_t group_count = 0;
    if (!src.readU8(group_count)) {
        return OutfitGroupErrorDetail{.status = OutfitGroupStatus::ReadError};
    }
    if (group_count == 0u) {
        if (!allow_empty_groups) {
            return OutfitGroupErrorDetail{.status = OutfitGroupStatus::EmptyGroupsDisallowed};
        }
        return OutfitGroupErrorDetail{.status = OutfitGroupStatus::Ok};
    }
    if (group_count > 4u) {
        return OutfitGroupErrorDetail{
            .status = OutfitGroupStatus::InvalidGroupCount,
            .bad_value = group_count,
        };
    }

    std::array<bool, 2> seen{false, false};
    size_t valid_groups = 0;
    for (uint8_t g = 0; g < group_count; ++g) {
        uint8_t raw_type = 0;
        if (!src.readU8(raw_type)) {
            return OutfitGroupErrorDetail{.status = OutfitGroupStatus::ReadError};
        }
        if (raw_type > 1u) {
            PatternDimensions dims;
            const PatternStatus ps = on_extra_pattern(src, dims);
            if (ps != PatternStatus::Ok) {
                return OutfitGroupErrorDetail{
                    .status = OutfitGroupStatus::InvalidPattern,
                    .bad_value = raw_type,
                    .bad_sprite_count = dims.sprite_count,
                    .pattern_status = ps,
                };
            }
            if (dims.sprite_count > 0u) {
                return OutfitGroupErrorDetail{
                    .status = OutfitGroupStatus::NonEmptyUnknownGroup,
                    .bad_value = raw_type,
                };
            }
            continue;
        }

        uint8_t target_slot = (group_count == 1u) ? uint8_t{0} : raw_type;
        if (seen[target_slot]) {
            if (strict_slots) {
                return OutfitGroupErrorDetail{
                    .status = OutfitGroupStatus::DuplicateGroup,
                    .bad_value = raw_type,
                };
            }
            if (!seen[0]) {
                target_slot = 0u;
            } else if (!seen[1]) {
                target_slot = 1u;
            } else {
                PatternDimensions dims;
                const PatternStatus ps = on_extra_pattern(src, dims);
                if (ps != PatternStatus::Ok) {
                    return OutfitGroupErrorDetail{
                        .status = OutfitGroupStatus::InvalidPattern,
                        .bad_value = raw_type,
                        .bad_sprite_count = dims.sprite_count,
                        .pattern_status = ps,
                    };
                }
                if (dims.sprite_count > 0u) {
                    return OutfitGroupErrorDetail{
                        .status = OutfitGroupStatus::DuplicateGroup,
                        .bad_value = raw_type,
                    };
                }
                continue;
            }
        }

        seen[target_slot] = true;
        PatternDimensions dims;
        const PatternStatus ps = on_slot_pattern(src, target_slot, dims);
        if (ps != PatternStatus::Ok) {
            return OutfitGroupErrorDetail{
                .status = OutfitGroupStatus::InvalidPattern,
                .bad_value = raw_type,
                .bad_sprite_count = dims.sprite_count,
                .pattern_status = ps,
            };
        }
        ++valid_groups;
    }

    if (valid_groups == 0u && !allow_empty_groups) {
        return OutfitGroupErrorDetail{.status = OutfitGroupStatus::EmptyGroupsDisallowed};
    }
    return OutfitGroupErrorDetail{.status = OutfitGroupStatus::Ok};
}

} // namespace MapEditor::IO::DatWire
