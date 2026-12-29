#include "DatReaderBase.h"

#include <algorithm>
#include <array>
#include <format>
#include <ranges>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

#include "DatWireCodec.h"
#include "IO/Flags/CanonicalFlags.h"
#include "Utils/PathUtf8.h"

namespace MapEditor::IO {

namespace {

struct ClientItemFlagSink {
    ClientItem& item;

    void onSimpleFlag(uint8_t flag) noexcept {
        using namespace CanonicalFlags;
        switch (flag) {
            case GROUND_BORDER:
                item.is_ground_border = true;
                item.is_on_bottom = true;
                break;
            case ON_BOTTOM: item.is_on_bottom = true; break;
            case ON_TOP: item.is_on_top = true; break;
            case CONTAINER: item.is_container = true; break;
            case STACKABLE: item.is_stackable = true; break;
            case FORCE_USE: item.force_use = true; break;
            case MULTI_USE: item.is_useable = true; break;
            case FLUID_CONTAINER: item.is_fluid_container = true; break;
            case FLUID: item.is_fluid = true; break;
            case UNPASSABLE: item.is_unpassable = true; break;
            case UNMOVEABLE: item.is_unmoveable = true; break;
            case BLOCK_MISSILE: item.blocks_missiles = true; break;
            case BLOCK_PATHFINDER: item.blocks_pathfinder = true; break;
            case PICKUPABLE: item.is_pickupable = true; break;
            case HANGABLE: item.is_hangable = true; break;
            case HOOK_SOUTH: item.is_vertical = true; break;
            case HOOK_EAST: item.is_horizontal = true; break;
            case ROTATABLE: item.is_rotatable = true; break;
            case DONT_HIDE: item.dont_hide = true; break;
            case TRANSLUCENT: item.is_translucent = true; break;
            case LYING_OBJECT: item.is_lying_object = true; break;
            case ANIMATE_ALWAYS: item.animate_always = true; break;
            case FULL_GROUND: item.full_ground = true; break;
            case IGNORE_LOOK: item.ignore_look = true; break;
            case WRAPPABLE: item.wrappable = true; break;
            case UNWRAPPABLE: item.unwrappable = true; break;
            case TOP_EFFECT: item.top_effect = true; break;
            case USABLE: item.usable = true; break;
            case NO_MOVE_ANIMATION: item.no_move_animation = true; break;
            case FLOOR_CHANGE: item.floor_change = true; break;
            case CHARGEABLE: item.has_charges = true; break;
            default: break;
        }
    }

    void onGround(uint16_t speed) noexcept {
        item.is_ground = true;
        item.ground_speed = speed;
    }

    void onWritable(uint16_t max_len, bool once) noexcept {
        if (once) {
            item.writable_once = true;
        } else {
            item.is_writable = true;
        }
        item.max_text_length = max_len;
    }

    void onLight(uint16_t level, uint16_t color) noexcept {
        item.has_light = true;
        item.light_level = level;
        item.light_color = color;
    }

    void onOffset(int16_t dx, int16_t dy) noexcept {
        item.has_offset = true;
        item.offset_x = dx;
        item.offset_y = dy;
    }

    void onElevation(uint16_t elevation) noexcept {
        item.has_elevation = true;
        item.elevation = elevation;
    }

    void onMinimapColor(uint16_t color) noexcept {
        item.has_minimap_color = true;
        item.minimap_color = color;
    }

    void onLensHelp(uint16_t lens) noexcept {
        item.lens_help = lens;
    }

    void onCloth(uint16_t slot) noexcept {
        item.is_cloth = true;
        item.cloth_slot = slot;
    }

    void onDefaultAction(uint16_t action) noexcept {
        item.has_default_action = true;
        item.default_action = action;
    }

    void onBones(const std::array<int16_t, 8>& offsets) noexcept {
        item.has_bones = true;
        item.bones_offset = offsets;
    }

    void onMarketItem(uint16_t category, uint16_t trade_as, uint16_t show_as,
                      std::string&& name, uint16_t profession, uint16_t level) noexcept {
        item.has_market_data = true;
        item.market_category = category;
        item.trade_as = trade_as;
        item.show_as = show_as;
        item.market_name = std::move(name);
        item.market_profession = profession;
        item.market_level = level;
    }

    [[nodiscard]] bool consumeMarketName(DatWire::BinaryReaderSource& src,
                                         uint16_t len,
                                         std::string& out) {
        return src.readString(len, out);
    }
};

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

void applyWalkGroup(ClientItem& item, const ParsedFrameGroup& grp) {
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

DatResult DatReaderBase::read(const std::filesystem::path& path,
                              uint32_t expected_signature,
                              bool strict_unknown_flags) {
    DatResult result;
    const bool prev_strict = strict_unknown_flags_;
    struct StrictRestoreGuard {
        bool& target;
        bool saved;
        ~StrictRestoreGuard() { target = saved; }
    } strict_guard{strict_unknown_flags_, prev_strict};
    if (strict_unknown_flags) {
        strict_unknown_flags_ = true;
    }

    const std::string path_utf8 = Utils::fromUtf8Path(path);
    BinaryReader reader(path);
    if (!reader.isOpen()) {
        result.error = "Failed to open DAT file: " + path_utf8;
        return result;
    }

    DatWire::BinaryReaderSource src{reader};
    DatWire::DatHeader hdr;
    if (!DatWire::readHeader(src, hdr)) {
        result.error = "Failed to read DAT header: " + path_utf8;
        return result;
    }

    result.signature = hdr.signature;
    if (expected_signature != 0 && result.signature != expected_signature) {
        result.error = "DAT signature mismatch. Expected: " +
                       std::to_string(expected_signature) +
                       ", Got: " + std::to_string(result.signature);
        return result;
    }

    result.max_item_id = hdr.max_item_id;
    result.max_outfit_id = hdr.max_outfit_id;
    result.max_effect_id = hdr.max_effect_id;
    result.max_missile_id = hdr.max_missile_id;

    spdlog::debug("DAT header: items={}, outfits={}, effects={}, missiles={}",
                  result.max_item_id, result.max_outfit_id,
                  result.max_effect_id, result.max_missile_id);

    try {
        readCategory(reader, result.items, DatCategory::Item, 100, result.max_item_id);
        readCategory(reader, result.outfits, DatCategory::Outfit, 1, result.max_outfit_id);
        readCategory(reader, result.effects, DatCategory::Effect, 1, result.max_effect_id);
        readCategory(reader, result.missiles, DatCategory::Missile, 1, result.max_missile_id);
    } catch (const std::exception& e) {
        result.error = std::string("Error reading DAT: ") + e.what();
        return result;
    }

    if (reader.hasError()) {
        result.error = "DAT stream read error: " + reader.getError();
        return result;
    }

    spdlog::info("Loaded DAT using {}: {} items, {} outfits, {} effects, {} missiles",
                 getName(), result.items.size(), result.outfits.size(),
                 result.effects.size(), result.missiles.size());

    result.success = true;
    return result;
}

void DatReaderBase::readCategory(BinaryReader& reader, std::vector<ClientItem>& items,
                                 DatCategory category, uint32_t min_id, uint32_t max_id) {
    if (max_id < min_id) {
        return;
    }

    items.reserve(static_cast<size_t>(max_id - min_id + 1));

    for (uint32_t id : std::views::iota(min_id, max_id + 1)) {
        if (reader.hasError() || reader.eof()) {
            throw std::runtime_error("Unexpected EOF while reading DAT category item " + std::to_string(id));
        }

        ClientItem item;
        item.id = id;
        item.category = category;

        readItemFlags(item, reader);
        if (reader.hasError()) {
            throw std::runtime_error("Read error in flags for item " + std::to_string(id));
        }

        readSpriteData(item, reader);
        if (reader.hasError()) {
            throw std::runtime_error("Read error in sprite data for item " + std::to_string(id));
        }

        items.push_back(std::move(item));
    }
}

void DatReaderBase::readItemFlags(ClientItem& item, BinaryReader& reader) {
    DatWire::BinaryReaderSource src{reader};
    ClientItemFlagSink sink{item};

    while (true) {
        uint8_t raw_flag = 0;
        if (!src.readU8(raw_flag)) {
            break;
        }

        if (raw_flag == CanonicalFlags::LAST) {
            break;
        }

        const uint8_t flag = transformFlag(raw_flag);

        if (handleSpecificFlag(flag, item, reader)) {
            continue;
        }

        const DatWire::FlagStatus status = DatWire::dispatchCanonicalFlag(src, flag, sink);
        if (status == DatWire::FlagStatus::ReadError) {
            break;
        }
        if (status == DatWire::FlagStatus::Unknown) {
            if (strict_unknown_flags_) {
                throw std::runtime_error(std::format(
                    "Unknown DAT flag 0x{:02X} (raw: 0x{:02X}) for item {}",
                    flag, raw_flag, item.id));
            }
            spdlog::warn("Unknown flag 0x{:02X} (raw: 0x{:02X}) for item {}",
                         flag, raw_flag, item.id);
        }
    }
}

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
                applyWalkGroup(item, grp);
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

} // namespace MapEditor::IO
