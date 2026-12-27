#include "ProtobufToDatConverter.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <utility>

namespace MapEditor::IO {
namespace {

[[nodiscard]] uint16_t clampU16(uint32_t v) noexcept {
    return static_cast<uint16_t>(std::min<uint32_t>(v, std::numeric_limits<uint16_t>::max()));
}

[[nodiscard]] int16_t clampI16(int32_t v) noexcept {
    return static_cast<int16_t>(std::clamp<int32_t>(
        v, std::numeric_limits<int16_t>::min(), std::numeric_limits<int16_t>::max()));
}

[[nodiscard]] uint16_t professionsToLegacyMask(const std::vector<PbPlayerProfession>& professions) noexcept {
    uint16_t mask = 0;
    for (const PbPlayerProfession prof : professions) {
        switch (prof) {
            case PbPlayerProfession::Knight: mask |= static_cast<uint16_t>(1u << 0u); break;
            case PbPlayerProfession::Paladin: mask |= static_cast<uint16_t>(1u << 1u); break;
            case PbPlayerProfession::Sorcerer: mask |= static_cast<uint16_t>(1u << 2u); break;
            case PbPlayerProfession::Druid: mask |= static_cast<uint16_t>(1u << 3u); break;
            case PbPlayerProfession::Monk: mask |= static_cast<uint16_t>(1u << 4u); break;
            case PbPlayerProfession::Promoted: mask |= static_cast<uint16_t>(1u << 5u); break;
            case PbPlayerProfession::Any:
            case PbPlayerProfession::None:
                break;
        }
    }
    return mask;
}

[[nodiscard]] std::optional<Domain::WeaponType> convertWeaponType(PbWeaponType type) noexcept {
    switch (type) {
        case PbWeaponType::Sword:    return Domain::WeaponType::Sword;
        case PbWeaponType::Axe:      return Domain::WeaponType::Axe;
        case PbWeaponType::Club:     return Domain::WeaponType::Club;
        case PbWeaponType::Fist:     return Domain::WeaponType::Fist;
        case PbWeaponType::Bow:
        case PbWeaponType::Crossbow:
        case PbWeaponType::Throw:    return Domain::WeaponType::Distance;
        case PbWeaponType::WandRod:  return Domain::WeaponType::Wand;
        case PbWeaponType::NoWeapon:
        default:                     return std::nullopt;
    }
}

[[nodiscard]] const ProtobufFrameGroup* selectDefaultFrameGroup(const ProtobufAppearance& appearance) noexcept {
    const ProtobufFrameGroup* fallback = nullptr;
    for (const auto& fg : appearance.frameGroups) {
        if (!fg.spriteInfo.has_value()) {
            continue;
        }
        if (fallback == nullptr) {
            fallback = &fg;
        }
        if (fg.fixedFrameGroup == PbFixedFrameGroup::ObjectInitial ||
            fg.fixedFrameGroup == PbFixedFrameGroup::OutfitIdle) {
            return &fg;
        }
    }
    return fallback;
}

[[nodiscard]] const ProtobufFrameGroup* selectWalkingFrameGroup(
    const ProtobufAppearance& appearance,
    const ProtobufFrameGroup* standing) noexcept {
    for (const auto& fg : appearance.frameGroups) {
        if (&fg != standing && fg.spriteInfo.has_value() &&
            fg.fixedFrameGroup == PbFixedFrameGroup::OutfitMoving) {
            return &fg;
        }
    }
    return nullptr;
}

struct ConvertedGroup {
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
    std::vector<uint32_t> sprite_ids;
};

[[nodiscard]] ConvertedGroup convertFrameGroup(const ProtobufSpriteInfo& si) {
    ConvertedGroup out;
    out.width = 1;
    out.height = 1;
    out.pattern_x = static_cast<uint8_t>(std::clamp<uint32_t>(si.patternWidth.value_or(1u), 1u, 255u));
    out.pattern_y = static_cast<uint8_t>(std::clamp<uint32_t>(si.patternHeight.value_or(1u), 1u, 255u));
    out.pattern_z = static_cast<uint8_t>(std::clamp<uint32_t>(si.patternDepth.value_or(1u), 1u, 255u));
    out.layers = static_cast<uint8_t>(std::clamp<uint32_t>(si.layers.value_or(1u), 1u, 255u));

    const size_t phase_count = si.animation.has_value() ? si.animation->spritePhases.size() : 0u;
    out.frames = static_cast<uint8_t>(std::clamp<size_t>(phase_count, 1u, 255u));
    out.sprite_ids = si.spriteIds;

    if (si.animation.has_value()) {
        const auto& anim = *si.animation;
        out.has_animation_data = out.frames > 1;
        out.animation_mode = anim.synchronized.value_or(false) ? 1u : 0u;
        if (anim.loopType == PbAnimationLoopType::PingPong) {
            out.loop_count = -1;
        } else if (anim.loopType == PbAnimationLoopType::Counted) {
            const uint32_t raw_loops = std::max<uint32_t>(anim.loopCount.value_or(0u), 1u);
            out.loop_count = static_cast<int32_t>(std::min<uint32_t>(
                raw_loops, static_cast<uint32_t>(std::numeric_limits<int32_t>::max())));
        } else if (anim.loopType == PbAnimationLoopType::Infinite) {
            out.loop_count = 0;
        } else {
            out.loop_count = static_cast<int32_t>(std::min<uint32_t>(
                anim.loopCount.value_or(0u),
                static_cast<uint32_t>(std::numeric_limits<int32_t>::max())));
        }
        if (anim.randomStartPhase.value_or(false)) {
            out.start_frame = 255u;
        } else {
            out.start_frame = static_cast<uint8_t>(std::min<uint32_t>(anim.defaultStartPhase.value_or(0u), 254u));
        }

        out.frame_durations.reserve(anim.spritePhases.size());
        for (const auto& phase : anim.spritePhases) {
            const uint32_t min_d = phase.durationMin.value_or(0u);
            const uint32_t max_d = std::max(min_d, phase.durationMax.value_or(0u));
            out.frame_durations.emplace_back(min_d, max_d);
            out.total_duration += (min_d + max_d) / 2u;
        }
    }

    return out;
}

void applyFlags(const ProtobufAppearanceFlags& f, ClientItem& item) {
    if (f.bank.has_value()) {
        item.ground_speed = clampU16(f.bank->waypoints.value_or(0u));
    }

    // Mutually-exclusive group tie-break matching Canary loadFromProtobuf:
    // container > bank (ground) > liquidcontainer (fluid) > liquidpool (splash).
    if (f.container) {
        item.is_container = true;
    } else if (f.bank.has_value()) {
        item.is_ground = true;
    } else if (f.liquidcontainer) {
        item.is_fluid_container = true;
    } else if (f.liquidpool) {
        item.is_fluid = true;
    }

    // Mutually-exclusive stacking tie-break matching Canary loadFromProtobuf:
    // clip (1) > top (3) > bottom (2).
    if (f.clip) {
        item.is_ground_border = true;
        item.is_on_bottom = true;
    } else if (f.top) {
        item.is_on_top = true;
    } else if (f.bottom) {
        item.is_on_bottom = true;
    }

    item.is_stackable = f.cumulative;
    item.usable = f.usable;
    item.force_use = f.forceuse;
    item.is_useable = f.multiuse;

    if (f.write.has_value()) {
        item.is_writable = true;
        item.max_text_length = clampU16(f.write->maxTextLength.value_or(0u));
    }
    if (f.writeOnce.has_value()) {
        item.writable_once = true;
        const uint16_t len_once = clampU16(f.writeOnce->maxTextLengthOnce.value_or(0u));
        item.max_text_length = std::max(item.max_text_length, len_once);
    }

    item.is_unpassable = f.unpass;
    item.is_unmoveable = f.unmove;
    item.blocks_missiles = f.unsight;
    item.blocks_pathfinder = f.avoid;
    item.no_move_animation = f.noMovementAnimation;
    item.is_pickupable = f.take;
    item.is_hangable = f.hang;

    if (f.hook.has_value()) {
        if (f.hook->direction == PbHookType::South) item.is_vertical = true;
        else if (f.hook->direction == PbHookType::East) item.is_horizontal = true;
    }
    if (f.hookSouth) item.is_vertical = true;
    if (f.hookEast) item.is_horizontal = true;

    item.is_rotatable = f.rotate;

    if (f.light.has_value()) {
        item.has_light = true;
        item.light_level = clampU16(f.light->brightness.value_or(0u));
        item.light_color = clampU16(f.light->color.value_or(0u));
    }

    item.dont_hide = f.dontHide;
    item.is_translucent = f.translucent;

    if (f.shift.has_value()) {
        item.has_offset = true;
        item.offset_x = clampI16(f.shift->x.value_or(0));
        item.offset_y = clampI16(f.shift->y.value_or(0));
    }

    if (f.height.has_value()) {
        item.has_elevation = true;
        item.elevation = clampU16(f.height->elevation.value_or(0u));
    }

    item.is_lying_object = f.lyingObject;
    item.animate_always = f.animateAlways;

    if (f.automap.has_value()) {
        item.has_minimap_color = true;
        item.minimap_color = clampU16(f.automap->color.value_or(0u));
    }

    if (f.lenshelp.has_value()) {
        item.lens_help = clampU16(f.lenshelp->id.value_or(0u));
    }

    item.full_ground = f.fullbank;
    item.ignore_look = f.ignoreLook;

    if (f.clothes.has_value()) {
        item.is_cloth = true;
        item.cloth_slot = clampU16(f.clothes->slot.value_or(0u));
    }

    if (f.defaultAction.has_value()) {
        item.has_default_action = true;
        item.default_action = static_cast<uint16_t>(f.defaultAction->action.value_or(PbPlayerAction::None));
    }

    if (f.market.has_value()) {
        item.has_market_data = true;
        if (f.market->category.has_value()) {
            const int32_t raw_cat = static_cast<int32_t>(*f.market->category);
            item.market_category =
                raw_cat > 0 ? clampU16(static_cast<uint32_t>(raw_cat)) : uint16_t{0u};
        } else {
            item.market_category = 0u;
        }
        item.trade_as = clampU16(f.market->tradeAsObjectId.value_or(0u));
        item.show_as = clampU16(f.market->showAsObjectId.value_or(0u));
        item.market_name = f.market->name.value_or(std::string{});
        item.market_profession = professionsToLegacyMask(f.market->restrictToProfession);
        item.market_level = clampU16(f.market->minimumLevel.value_or(0u));
    }

    item.wrappable = f.wrap;
    item.unwrappable = f.unwrap;
    item.top_effect = f.topeffect;
    item.is_podium = f.showOffSocket;
    item.is_ammo = f.ammo;
    item.is_wrap_kit = f.decoItemKit;
    item.is_dual_wielding = f.dualWielding;
    if (f.proficiency.has_value() && f.proficiency->proficiencyId.has_value()) {
        item.proficiency_id = clampU16(*f.proficiency->proficiencyId);
    }
    item.is_corpse = f.corpse || f.playerCorpse;
    if (f.weaponType.has_value()) {
        item.weapon_type = convertWeaponType(*f.weaponType);
    }
    if (f.upgradeClassification.has_value() &&
        f.upgradeClassification->upgradeClassification.has_value()) {
        item.classification = static_cast<uint8_t>(std::min<uint32_t>(
            *f.upgradeClassification->upgradeClassification, 255u));
    }
    item.decays = f.expire || f.expirestop || f.wearout || f.clockexpire;
    item.reverse_addons_north = f.reverseAddonsNorth;
    item.reverse_addons_east = f.reverseAddonsEast;
    item.reverse_addons_south = f.reverseAddonsSouth;
    item.reverse_addons_west = f.reverseAddonsWest;
}

void convertCategory(const std::vector<ProtobufAppearance>& src,
                     DatCategory category,
                     uint32_t min_id,
                     std::vector<ClientItem>& dst,
                     uint32_t& out_max_id,
                     std::vector<std::string>* warnings) {
    dst.reserve(src.size());
    for (const auto& entry : src) {
        if (!entry.id.has_value()) {
            if (warnings) warnings->push_back("Skipping protobuf appearance without id.");
            continue;
        }
        const uint32_t id = *entry.id;
        out_max_id = std::max(out_max_id, id);
        if (id < min_id) {
            continue;
        }

        const ProtobufFrameGroup* default_group = selectDefaultFrameGroup(entry);
        if (default_group == nullptr || !default_group->spriteInfo.has_value() ||
            default_group->spriteInfo->spriteIds.empty()) {
            if (warnings) {
                warnings->push_back(std::format("Skipping protobuf appearance {} with no sprite data.", id));
            }
            continue;
        }

        ClientItem item;
        item.id = id;
        item.category = category;
        item.name = entry.name.value_or(std::string{});
        item.description = entry.description.value_or(std::string{});

        const ConvertedGroup def = convertFrameGroup(*default_group->spriteInfo);
        item.width = def.width;
        item.height = def.height;
        item.layers = def.layers;
        item.pattern_x = def.pattern_x;
        item.pattern_y = def.pattern_y;
        item.pattern_z = def.pattern_z;
        item.frames = def.frames;
        item.sprite_ids = def.sprite_ids;
        item.has_animation_data = def.has_animation_data;
        item.animation_mode = def.animation_mode;
        item.loop_count = def.loop_count;
        item.start_frame = def.start_frame;
        item.frame_durations = def.frame_durations;
        item.total_duration = def.total_duration;

        if (category == DatCategory::Outfit) {
            const ProtobufFrameGroup* walk_group = selectWalkingFrameGroup(entry, default_group);
            if (walk_group != nullptr && !walk_group->spriteInfo->spriteIds.empty()) {
                const ConvertedGroup walk = convertFrameGroup(*walk_group->spriteInfo);
                item.has_frame_groups = true;
                item.idle_sprite_ids = item.sprite_ids;
                item.idle_frames = item.frames;
                item.walk_width = walk.width;
                item.walk_height = walk.height;
                item.walk_layers = walk.layers;
                item.walk_pattern_x = walk.pattern_x;
                item.walk_pattern_y = walk.pattern_y;
                item.walk_pattern_z = walk.pattern_z;
                item.walk_sprite_ids = walk.sprite_ids;
                item.walk_frames = walk.frames;
                item.walk_has_animation_data = walk.has_animation_data;
                item.walk_animation_mode = walk.animation_mode;
                item.walk_loop_count = walk.loop_count;
                item.walk_start_frame = walk.start_frame;
                item.walk_frame_durations = walk.frame_durations;
                item.walk_total_duration = walk.total_duration;
            }
        }

        if (entry.flags.has_value()) {
            applyFlags(*entry.flags, item);
        }

        dst.push_back(std::move(item));
    }
}

} // namespace

DatResult ProtobufToDatConverter::convert(const ProtobufAppearancesDocument& doc,
                                          std::vector<std::string>* warnings) {
    DatResult result;
    convertCategory(doc.objects, DatCategory::Item, 100u, result.items, result.max_item_id, warnings);
    convertCategory(doc.outfits, DatCategory::Outfit, 1u, result.outfits, result.max_outfit_id, warnings);
    convertCategory(doc.effects, DatCategory::Effect, 1u, result.effects, result.max_effect_id, warnings);
    convertCategory(doc.missiles, DatCategory::Missile, 1u, result.missiles, result.max_missile_id, warnings);
    result.success = true;
    return result;
}

} // namespace MapEditor::IO
