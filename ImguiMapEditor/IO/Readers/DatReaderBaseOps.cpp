#include "DatReaderBase.h"
#include <algorithm>
#include <array>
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

ParsedFrameGroup readTexturePatternGroup(BinaryReader& reader,
                                         bool uses_extended,
                                         bool has_frame_durations,
                                         bool read_pattern_z) {
    ParsedFrameGroup grp;
    grp.width = reader.readU8();
    grp.height = reader.readU8();

    if (grp.width > 1 || grp.height > 1) {
        reader.readU8(); // exact size
    }

    grp.layers = reader.readU8();
    grp.pattern_x = reader.readU8();
    grp.pattern_y = reader.readU8();
    grp.pattern_z = read_pattern_z ? reader.readU8() : uint8_t{1};
    grp.frames = reader.readU8();

    if (!reader.good()) {
        return grp;
    }

    if (grp.frames > 1) {
        if (has_frame_durations) {
            grp.has_animation_data = true;
            grp.animation_mode = reader.readU8();
            grp.loop_count = static_cast<int32_t>(reader.readU32());
            grp.start_frame = reader.readU8();

            grp.frame_durations.reserve(grp.frames);
            for (uint8_t f = 0; f < grp.frames; ++f) {
                const uint32_t min_duration = reader.readU32();
                const uint32_t max_duration = std::max(min_duration, reader.readU32());
                grp.frame_durations.emplace_back(min_duration, max_duration);
                grp.total_duration += (min_duration + max_duration) / 2;
            }
        } else {
            // Legacy pre-10.50: keep frame_durations empty and synchronized so
            // runtime evaluators apply exact fixed-step rules (500ms items / 205|80ms outfits).
            grp.has_animation_data = false;
            grp.animation_mode = 1;
            grp.total_duration = 0;
        }
    }

    const uint32_t sprite_count = static_cast<uint32_t>(grp.width) * grp.height * grp.layers *
                                  grp.pattern_x * grp.pattern_y * grp.pattern_z * grp.frames;

    if (sprite_count > 100000) {
        throw std::runtime_error("DAT sprite count exceeds safety limit: " + std::to_string(sprite_count));
    }

    grp.sprites.reserve(sprite_count);
    for (uint32_t i = 0; i < sprite_count; ++i) {
        grp.sprites.push_back(uses_extended ? reader.readU32() : reader.readU16());
        if (!reader.good()) {
            break;
        }
    }

    return grp;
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
    const bool use_extended = effectiveUsesExtendedSprites();
    const bool use_durations = effectiveHasFrameDurations();
    const bool use_frame_groups = effectiveHasFrameGroups();
    const bool read_pz = shouldReadPatternZ();

    if (!(use_frame_groups && item.category == DatCategory::Outfit)) {
        ParsedFrameGroup grp = readTexturePatternGroup(reader, use_extended, use_durations, read_pz);
        applyDefaultGroup(item, grp);
        return;
    }

    const uint8_t group_count = reader.readU8();
    if (!reader.good()) {
        return;
    }

    if (group_count == 0) {
        applyDefaultPlaceholder(item);
        return;
    }

    if (group_count > 4) {
        throw std::runtime_error("Invalid outfit frame group count: " + std::to_string(group_count));
    }

    std::array<bool, 2> seen_groups{false, false};
    bool has_idle = false;
    bool has_walk = false;
    ParsedFrameGroup walk_backup;

    for (uint8_t g = 0; g < group_count; ++g) {
        const uint8_t raw_type = reader.readU8();
        if (!reader.good()) {
            return;
        }

        if (raw_type > 1) {
            // 10.57 clients may emit a zero-dimension dummy slot (group_type == 2).
            ParsedFrameGroup extra = readTexturePatternGroup(reader, use_extended, use_durations, read_pz);
            if (!extra.sprites.empty()) {
                throw std::runtime_error("Unknown non-empty frame group type: " + std::to_string(raw_type));
            }
            continue;
        }

        uint8_t target_slot = (group_count == 1) ? uint8_t{0} : raw_type;
        if (seen_groups[target_slot]) {
            if (!seen_groups[0]) {
                target_slot = 0;
            } else if (!seen_groups[1]) {
                target_slot = 1;
            } else {
                ParsedFrameGroup extra = readTexturePatternGroup(reader, use_extended, use_durations, read_pz);
                if (!extra.sprites.empty()) {
                    throw std::runtime_error("Duplicate outfit frame group type: " + std::to_string(raw_type));
                }
                continue;
            }
        }

        seen_groups[target_slot] = true;
        ParsedFrameGroup grp = readTexturePatternGroup(reader, use_extended, use_durations, read_pz);

        if (target_slot == 0) {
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
