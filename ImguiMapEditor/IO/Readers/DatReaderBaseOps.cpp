#include "DatReaderBase.h"
#include "DatWireCodec.h"
#include <algorithm>
#include <stdexcept>

namespace MapEditor {
namespace IO {
namespace {

struct ParsedFrameGroup {
    uint8_t width = 1;
    uint8_t height = 1;
    uint8_t layers = 1;
    uint8_t pattern_x = 1;
    uint8_t pattern_y = 1;
    uint8_t pattern_z = 1;
    uint8_t frames = 1;

    bool has_animation_data = false;
    uint8_t animation_mode = 0;
    int32_t loop_count = 0;
    uint8_t start_frame = 0;
    std::vector<std::pair<uint32_t, uint32_t>> frame_durations;
    uint32_t total_duration = 0;
    std::vector<uint32_t> sprites;
};

struct FrameGroupPatternSink {
    ParsedFrameGroup& grp;

    void onDimensions(const DatWire::PatternDimensions& dims) noexcept {
        grp.width = dims.width;
        grp.height = dims.height;
        grp.layers = dims.layers;
        grp.pattern_x = dims.pattern_x;
        grp.pattern_y = dims.pattern_y;
        grp.pattern_z = dims.pattern_z;
        grp.frames = dims.frames;
    }

    void onLegacyAnimation() noexcept {
        // Legacy pre-10.50: keep frame_durations empty and synchronized so
        // runtime evaluators apply exact fixed-step rules (500ms items / 205|80ms outfits).
        grp.has_animation_data = false;
        grp.animation_mode = 1;
        grp.total_duration = 0;
    }

    [[nodiscard]] bool consumeFrameDurations(DatWire::BinaryReaderSource& src,
                                             uint8_t anim_mode,
                                             int32_t loop_count,
                                             uint8_t start_frame,
                                             uint8_t frames) {
        grp.has_animation_data = true;
        grp.animation_mode = anim_mode;
        grp.loop_count = loop_count;
        grp.start_frame = start_frame;

        grp.frame_durations.reserve(frames);
        for (uint8_t f = 0; f < frames; ++f) {
            uint32_t min_duration = 0;
            uint32_t raw_max = 0;
            if (!src.readU32(min_duration) || !src.readU32(raw_max)) {
                return false;
            }
            const uint32_t max_duration = std::max(min_duration, raw_max);
            grp.frame_durations.emplace_back(min_duration, max_duration);
            grp.total_duration += (min_duration + max_duration) / 2u;
        }
        return true;
    }

    [[nodiscard]] bool consumeSprites(DatWire::BinaryReaderSource& src,
                                      uint32_t sprite_count,
                                      bool uses_extended) {
        grp.sprites.reserve(sprite_count);
        for (uint32_t i = 0; i < sprite_count; ++i) {
            uint32_t sprite_id = 0;
            if (uses_extended) {
                if (!src.readU32(sprite_id)) {
                    return false;
                }
            } else {
                uint16_t compact = 0;
                if (!src.readU16(compact)) {
                    return false;
                }
                sprite_id = compact;
            }
            grp.sprites.push_back(sprite_id);
        }
        return true;
    }
};

void throwOnPatternFailure(DatWire::PatternStatus status,
                           const DatWire::PatternDimensions& dims) {
    if (status == DatWire::PatternStatus::SpriteCountExceeded) {
        const uint64_t total = static_cast<uint64_t>(dims.width) * dims.height *
                               dims.layers * dims.pattern_x * dims.pattern_y *
                               dims.pattern_z * dims.frames;
        throw std::runtime_error("DAT sprite count exceeds safety limit: " +
                                 std::to_string(total));
    }
}

void applyDefaultGroup(ClientItem& item, const ParsedFrameGroup& grp) {
    item.width = grp.width;
    item.height = grp.height;
    item.layers = grp.layers;
    item.pattern_x = grp.pattern_x;
    item.pattern_y = grp.pattern_y;
    item.pattern_z = grp.pattern_z;
    item.frames = grp.frames;
    item.sprite_ids = grp.sprites;
    item.has_animation_data = grp.has_animation_data;
    item.animation_mode = grp.animation_mode;
    item.loop_count = grp.loop_count;
    item.start_frame = grp.start_frame;
    item.frame_durations = grp.frame_durations;
    item.total_duration = grp.total_duration;
}

void applyDefaultPlaceholder(ClientItem& item) {
    item.width = 1;
    item.height = 1;
    item.layers = 1;
    item.pattern_x = 1;
    item.pattern_y = 1;
    item.pattern_z = 1;
    item.frames = 1;
    item.sprite_ids = {0};
}

} // namespace

void DatReaderBase::readSpriteData(ClientItem& item, BinaryReader& reader) {
    DatWire::BinaryReaderSource src{reader};
    const DatWire::PatternParseConfig cfg{
        .uses_extended = effectiveUsesExtendedSprites(),
        .has_frame_durations = effectiveHasFrameDurations(),
        .read_pattern_z = shouldReadPatternZ(),
        .validate_anim_mode = false,
    };

    if (!(effectiveHasFrameGroups() && item.category == DatCategory::Outfit)) {
        ParsedFrameGroup grp;
        FrameGroupPatternSink sink{grp};
        DatWire::PatternDimensions dims;
        const DatWire::PatternStatus ps = DatWire::parsePatternGroup(src, cfg, sink, dims);
        throwOnPatternFailure(ps, dims);
        applyDefaultGroup(item, grp);
        return;
    }

    bool has_idle = false;
    bool has_walk = false;
    ParsedFrameGroup walk_backup;

    const auto grp_detail = DatWire::parseOutfitFrameGroups(
        src,
        /*strict_slots=*/false,
        /*allow_empty_groups=*/true,
        [&](DatWire::BinaryReaderSource& s, uint8_t target_slot, DatWire::PatternDimensions& dims) {
            ParsedFrameGroup grp;
            FrameGroupPatternSink sink{grp};
            const DatWire::PatternStatus ps = DatWire::parsePatternGroup(s, cfg, sink, dims);
            if (ps != DatWire::PatternStatus::Ok) {
                throwOnPatternFailure(ps, dims);
                return ps;
            }
            if (target_slot == 0u) {
                has_idle = true;
                applyDefaultGroup(item, grp);
                item.idle_sprite_ids = item.sprite_ids;
                item.idle_frames = grp.frames;
            } else {
                has_walk = true;
                item.has_frame_groups = true;
                item.walk_width = grp.width;
                item.walk_height = grp.height;
                item.walk_layers = grp.layers;
                item.walk_pattern_x = grp.pattern_x;
                item.walk_pattern_y = grp.pattern_y;
                item.walk_pattern_z = grp.pattern_z;
                item.walk_sprite_ids = grp.sprites;
                item.walk_frames = grp.frames;
                item.walk_has_animation_data = grp.has_animation_data;
                item.walk_animation_mode = grp.animation_mode;
                item.walk_loop_count = grp.loop_count;
                item.walk_start_frame = grp.start_frame;
                item.walk_frame_durations = grp.frame_durations;
                item.walk_total_duration = grp.total_duration;
                walk_backup = std::move(grp);
            }
            return DatWire::PatternStatus::Ok;
        },
        [&](DatWire::BinaryReaderSource& s, DatWire::PatternDimensions& dims) {
            ParsedFrameGroup extra;
            FrameGroupPatternSink sink{extra};
            const DatWire::PatternStatus ps = DatWire::parsePatternGroup(s, cfg, sink, dims);
            throwOnPatternFailure(ps, dims);
            return ps;
        });

    switch (grp_detail.status) {
        case DatWire::OutfitGroupStatus::Ok:
            break;
        case DatWire::OutfitGroupStatus::ReadError:
        case DatWire::OutfitGroupStatus::InvalidPattern:
            return;
        case DatWire::OutfitGroupStatus::InvalidGroupCount:
            throw std::runtime_error("Invalid outfit frame group count: " +
                                     std::to_string(grp_detail.bad_value));
        case DatWire::OutfitGroupStatus::NonEmptyUnknownGroup:
            throw std::runtime_error("Unknown non-empty frame group type: " +
                                     std::to_string(grp_detail.bad_value));
        case DatWire::OutfitGroupStatus::DuplicateGroup:
            throw std::runtime_error("Duplicate outfit frame group type: " +
                                     std::to_string(grp_detail.bad_value));
        case DatWire::OutfitGroupStatus::EmptyGroupsDisallowed:
            break;
    }

    if (!has_idle) {
        if (has_walk) {
            applyDefaultGroup(item, walk_backup);
            item.idle_sprite_ids = item.sprite_ids;
            item.idle_frames = item.frames;
            item.has_frame_groups = false;
        } else {
            applyDefaultPlaceholder(item);
        }
    }
}

} // namespace IO
} // namespace MapEditor
