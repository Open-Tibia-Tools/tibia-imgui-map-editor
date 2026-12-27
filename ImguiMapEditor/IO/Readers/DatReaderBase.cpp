#include "DatReaderBase.h"
#include "IO/Flags/CanonicalFlags.h"
#include "Utils/PathUtf8.h"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <array>
#include <format>
#include <ranges>
#include <stdexcept>

namespace MapEditor {
namespace IO {

using namespace CanonicalFlags;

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

    result.signature = reader.readU32();
    if (!reader.good()) {
        result.error = "Failed to read DAT signature: " + path_utf8;
        return result;
    }

    if (expected_signature != 0 && result.signature != expected_signature) {
        result.error = "DAT signature mismatch. Expected: " +
                       std::to_string(expected_signature) +
                       ", Got: " + std::to_string(result.signature);
        return result;
    }

    result.max_item_id = reader.readU16();
    result.max_outfit_id = reader.readU16();
    result.max_effect_id = reader.readU16();
    result.max_missile_id = reader.readU16();
    if (!reader.good()) {
        result.error = "Failed to read DAT header counts: " + path_utf8;
        return result;
    }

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
    while (true) {
        const uint8_t raw_flag = reader.readU8();
        if (!reader.good()) {
            break;
        }

        if (raw_flag == LAST) {
            break;
        }

        const uint8_t flag = transformFlag(raw_flag);

        if (handleSpecificFlag(flag, item, reader)) {
            continue;
        }

        switch (flag) {
            case GROUND:
                item.is_ground = true;
                item.ground_speed = reader.readU16();
                break;

            case GROUND_BORDER:
                item.is_ground_border = true;
                item.is_on_bottom = true;
                break;

            case ON_BOTTOM:
                item.is_on_bottom = true;
                break;

            case ON_TOP:
                item.is_on_top = true;
                break;

            case CONTAINER:
                item.is_container = true;
                break;

            case STACKABLE:
                item.is_stackable = true;
                break;

            case FORCE_USE:
                item.force_use = true;
                break;

            case MULTI_USE:
                item.is_useable = true;
                break;

            case WRITABLE:
                item.is_writable = true;
                item.max_text_length = reader.readU16();
                break;

            case WRITABLE_ONCE:
                item.writable_once = true;
                item.max_text_length = reader.readU16();
                break;

            case FLUID_CONTAINER:
                item.is_fluid_container = true;
                break;

            case FLUID:
                item.is_fluid = true;
                break;

            case UNPASSABLE:
                item.is_unpassable = true;
                break;

            case UNMOVEABLE:
                item.is_unmoveable = true;
                break;

            case BLOCK_MISSILE:
                item.blocks_missiles = true;
                break;

            case BLOCK_PATHFINDER:
                item.blocks_pathfinder = true;
                break;

            case PICKUPABLE:
                item.is_pickupable = true;
                break;

            case HANGABLE:
                item.is_hangable = true;
                break;

            case HOOK_SOUTH:
                item.is_vertical = true;
                break;

            case HOOK_EAST:
                item.is_horizontal = true;
                break;

            case ROTATABLE:
                item.is_rotatable = true;
                break;

            case HAS_LIGHT:
                item.has_light = true;
                item.light_level = reader.readU16();
                item.light_color = reader.readU16();
                break;

            case DONT_HIDE:
                item.dont_hide = true;
                break;

            case TRANSLUCENT:
                item.is_translucent = true;
                break;

            case HAS_OFFSET:
                item.has_offset = true;
                item.offset_x = static_cast<int16_t>(reader.readU16());
                item.offset_y = static_cast<int16_t>(reader.readU16());
                break;

            case HAS_ELEVATION:
                item.has_elevation = true;
                item.elevation = reader.readU16();
                break;

            case LYING_OBJECT:
                item.is_lying_object = true;
                break;

            case ANIMATE_ALWAYS:
                item.animate_always = true;
                break;

            case MINI_MAP:
                item.has_minimap_color = true;
                item.minimap_color = reader.readU16();
                break;

            case LENS_HELP:
                item.lens_help = reader.readU16();
                break;

            case FULL_GROUND:
                item.full_ground = true;
                break;

            case IGNORE_LOOK:
                item.ignore_look = true;
                break;

            case CLOTH:
                item.is_cloth = true;
                item.cloth_slot = reader.readU16();
                break;

            case MARKET_ITEM:
                item.has_market_data = true;
                item.market_category = reader.readU16();
                item.trade_as = reader.readU16();
                item.show_as = reader.readU16();
                {
                    const uint16_t name_len = reader.readU16();
                    item.market_name = reader.readString(name_len);
                }
                item.market_profession = reader.readU16();
                item.market_level = reader.readU16();
                break;

            case DEFAULT_ACTION:
                item.has_default_action = true;
                item.default_action = reader.readU16();
                break;

            case WRAPPABLE:
                item.wrappable = true;
                break;

            case UNWRAPPABLE:
                item.unwrappable = true;
                break;

            case TOP_EFFECT:
                item.top_effect = true;
                break;

            case HAS_BONES: {
                item.has_bones = true;
                static constexpr std::array<size_t, 8> kBonesWireOrder{0u, 1u, 4u, 5u, 2u, 3u, 6u, 7u};
                for (const size_t idx : kBonesWireOrder) {
                    item.bones_offset[idx] = reader.readS16();
                }
                break;
            }

            case USABLE:
                item.usable = true;
                break;

            case NO_MOVE_ANIMATION:
                item.no_move_animation = true;
                break;

            case FLOOR_CHANGE:
                item.floor_change = true;
                break;

            case CHARGEABLE:
                item.has_charges = true;
                break;

            default:
                if (strict_unknown_flags_) {
                    throw std::runtime_error(std::format(
                        "Unknown DAT flag 0x{:02X} (raw: 0x{:02X}) for item {}",
                        flag, raw_flag, item.id));
                }
                spdlog::warn("Unknown flag 0x{:02X} (raw: 0x{:02X}) for item {}",
                             flag, raw_flag, item.id);
                break;
        }
    }
}

} // namespace IO
} // namespace MapEditor
