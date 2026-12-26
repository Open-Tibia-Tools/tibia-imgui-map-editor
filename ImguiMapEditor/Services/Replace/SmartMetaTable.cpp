#include "Services/Replace/SmartMetaTable.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/Replace/SemanticFlagTable.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace MapEditor::Services::Replace {
namespace {

constexpr uint32_t kFnv32OffsetBasis = 2166136261u;
constexpr uint32_t kFnv32Prime = 16777619u;

enum class SmartStructuralBit : uint32_t {
    IsGround        = 1u << 0u,
    IsWall          = 1u << 1u,
    IsBorder        = 1u << 2u,
    IsTable         = 1u << 3u,
    IsCarpet        = 1u << 4u,
    IsDoor          = 1u << 5u,
    IsContainer     = 1u << 6u,
    IsFluidOrSplash = 1u << 7u,
    IsMagicField    = 1u << 8u,
    IsRune          = 1u << 9u,
    IsCorpse        = 1u << 10u,
    IsFloorChange   = 1u << 11u,
    IsHangable      = 1u << 12u,
    IsStackable     = 1u << 13u,
    IsPickupable    = 1u << 14u,
    IsMoveable      = 1u << 15u,
    IsBlocking      = 1u << 16u,
    BlockProjectile = 1u << 17u,
    BlockPathfind   = 1u << 18u,
    HasElevation    = 1u << 19u,
    HasLight        = 1u << 20u,
    IsAnimated      = 1u << 21u,
    Decays          = 1u << 22u,
    FullTile        = 1u << 23u,
};

[[nodiscard]] constexpr bool hasStructuralBit(uint32_t bits,
                                              SmartStructuralBit bit) noexcept {
    return (bits & static_cast<uint32_t>(bit)) != 0u;
}

[[nodiscard]] constexpr bool isAsciiAlnum(unsigned char c) noexcept {
    return (c >= '0' && c <= '9') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z');
}

[[nodiscard]] constexpr char toLowerAscii(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z')
               ? static_cast<char>(c - 'A' + 'a')
               : static_cast<char>(c);
}

[[nodiscard]] constexpr bool isStopWord(std::string_view token) noexcept {
    return token == "a" || token == "an" || token == "the" ||
           token == "of" || token == "in" || token == "on" ||
           token == "to" || token == "with";
}

[[nodiscard]] constexpr uint32_t hashTokenFnv1a32(std::string_view token) noexcept {
    uint32_t hash = kFnv32OffsetBasis;
    for (const char ch : token) {
        hash ^= static_cast<uint32_t>(static_cast<unsigned char>(ch));
        hash *= kFnv32Prime;
    }
    return hash;
}

void tokenizeAsciiName(std::string_view name,
                       std::array<uint32_t, kMaxSmartNameTokens>& out_tokens,
                       uint8_t& out_count) noexcept {
    out_count = 0u;
    if (name.empty()) {
        return;
    }

    std::array<char, 64> buf{};
    size_t i = 0u;
    const size_t n = name.size();
    while (i < n && out_count < kMaxSmartNameTokens) {
        while (i < n && !isAsciiAlnum(static_cast<unsigned char>(name[i]))) {
            ++i;
        }
        size_t len = 0u;
        while (i < n && isAsciiAlnum(static_cast<unsigned char>(name[i]))) {
            if (len < buf.size()) {
                buf[len++] = toLowerAscii(static_cast<unsigned char>(name[i]));
            }
            ++i;
        }
        if (len < 2u) {
            continue;
        }
        const std::string_view token(buf.data(), len);
        if (isStopWord(token)) {
            continue;
        }
        const uint32_t hash = hashTokenFnv1a32(token);
        bool duplicate = false;
        for (uint8_t k = 0u; k < out_count; ++k) {
            if (out_tokens[k] == hash) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            out_tokens[out_count++] = hash;
        }
    }
}

[[nodiscard]] uint32_t extractStructuralBits(const Domain::ItemType& def,
                                             uint8_t brush_flags) noexcept {
    using Domain::ItemFlag;
    using Domain::ItemGroup;

    uint32_t bits = 0u;
    const auto setBit = [&](SmartStructuralBit bit, bool cond) noexcept {
        if (cond) {
            bits |= static_cast<uint32_t>(bit);
        }
    };

    setBit(SmartStructuralBit::IsGround, def.isGround());
    setBit(SmartStructuralBit::IsWall,
           def.isWall() || hasBrushFlag(brush_flags, BrushSemanticFlag::IsWall));
    setBit(SmartStructuralBit::IsBorder,
           def.isBorder() || hasBrushFlag(brush_flags, BrushSemanticFlag::IsBorder));
    setBit(SmartStructuralBit::IsTable,
           hasBrushFlag(brush_flags, BrushSemanticFlag::IsTable));
    setBit(SmartStructuralBit::IsCarpet,
           hasBrushFlag(brush_flags, BrushSemanticFlag::IsCarpet));
    setBit(SmartStructuralBit::IsDoor,
           def.isDoor() || def.group == ItemGroup::Door ||
               hasBrushFlag(brush_flags, BrushSemanticFlag::IsBrushDoor));
    setBit(SmartStructuralBit::IsContainer,
           def.isContainer() || def.group == ItemGroup::Container);
    setBit(SmartStructuralBit::IsFluidOrSplash,
           def.isFluidContainer() || def.isSplash());
    setBit(SmartStructuralBit::IsMagicField,
           def.isMagicField() || def.group == ItemGroup::MagicField);
    setBit(SmartStructuralBit::IsRune, def.isRune());
    setBit(SmartStructuralBit::IsCorpse, def.isCorpse());

    const bool floor_change =
        def.floor_change || def.floor_change_down || def.floor_change_north ||
        def.floor_change_south || def.floor_change_east || def.floor_change_west ||
        def.hasFlag(ItemFlag::FloorChange) ||
        def.hasFlag(ItemFlag::FloorChangeDown) ||
        def.hasFlag(ItemFlag::FloorChangeNorth) ||
        def.hasFlag(ItemFlag::FloorChangeSouth) ||
        def.hasFlag(ItemFlag::FloorChangeEast) ||
        def.hasFlag(ItemFlag::FloorChangeWest);
    setBit(SmartStructuralBit::IsFloorChange, floor_change);
    setBit(SmartStructuralBit::IsHangable, def.isHangable());
    setBit(SmartStructuralBit::IsStackable, def.isStackable());
    setBit(SmartStructuralBit::IsPickupable, def.isPickupable());
    setBit(SmartStructuralBit::IsMoveable, def.isMoveable());
    setBit(SmartStructuralBit::IsBlocking, def.isBlocking());
    setBit(SmartStructuralBit::BlockProjectile, def.blocksProjectile());
    setBit(SmartStructuralBit::BlockPathfind, def.hasFlag(ItemFlag::BlockPathfinder));
    setBit(SmartStructuralBit::HasElevation,
           def.hasFlag(ItemFlag::HasElevation) || def.elevation > 0u);
    setBit(SmartStructuralBit::HasLight, def.light_level > 0u);
    setBit(SmartStructuralBit::IsAnimated,
           def.frames > 1u && def.has_animation_data);
    setBit(SmartStructuralBit::Decays,
           def.decays() || def.decayDuration > 0u || def.decayTo > 0u);
    setBit(SmartStructuralBit::FullTile, def.hasFlag(ItemFlag::FullTile));
    return bits;
}

[[nodiscard]] constexpr double softNumericProximity(uint32_t a,
                                                    uint32_t b) noexcept {
    if (a == 0u || b == 0u) {
        return 0.0;
    }
    const uint32_t lo = std::min(a, b);
    const uint32_t hi = std::max(a, b);
    return 0.5 + 0.5 * (static_cast<double>(lo) / static_cast<double>(hi));
}

[[nodiscard]] constexpr uint8_t weaponFamily(Domain::WeaponType wt) noexcept {
    using Domain::WeaponType;
    switch (wt) {
        case WeaponType::Sword:
        case WeaponType::Club:
        case WeaponType::Axe:
        case WeaponType::Fist:
            return 1u;
        case WeaponType::Distance:
        case WeaponType::Wand:
        case WeaponType::Ammo:
            return 2u;
        case WeaponType::Shield:
            return 3u;
        case WeaponType::None:
            return 0u;
    }
    return 0u;
}

} // namespace

void SmartMetaTable::clear() noexcept {
    entries_.clear();
    catalog_epoch_ = 0u;
    brush_epoch_ = 0u;
    built_store_ = nullptr;
    built_registry_ = nullptr;
    built_ = false;
}

void SmartMetaTable::ensureBuilt(const Domain::ItemDefinitionStore* item_store,
                                 const SemanticFlagTable& semantic_flags,
                                 const Brushes::BrushRegistry* brush_registry,
                                 uint64_t catalog_epoch,
                                 uint64_t brush_epoch) {
    if (built_ && catalog_epoch_ == catalog_epoch &&
        brush_epoch_ == brush_epoch && built_store_ == item_store &&
        built_registry_ == brush_registry) {
        return;
    }

    entries_.clear();
    catalog_epoch_ = catalog_epoch;
    brush_epoch_ = brush_epoch;
    built_store_ = item_store;
    built_registry_ = brush_registry;
    built_ = true;

    if (!item_store) {
        return;
    }

    const uint32_t max_id =
        std::min<uint32_t>(item_store->getMaxServerId(), 0xFFFFu);
    if (max_id == 0u) {
        return;
    }

    entries_.resize(static_cast<size_t>(max_id) + 1u);
    for (uint32_t id = 1u; id <= max_id; ++id) {
        const Domain::ItemType* def = item_store->getItemTypeByServerId(id);
        if (!def || def->client_id == 0u) {
            continue;
        }
        const auto sid = static_cast<uint16_t>(id);
        SmartMetaEntry& entry = entries_[sid];
        entry.structural_bits =
            extractStructuralBits(*def, semantic_flags.getFlags(sid));
        entry.slot_position = static_cast<uint16_t>(def->slot_position);
        entry.volume = def->volume;
        entry.ground_speed =
            def->speed != 0u ? def->speed : static_cast<uint16_t>(def->ground_speed);
        entry.attack = def->attack;
        entry.defense = def->defense;
        entry.armor = def->armor;
        entry.charges = def->charges;
        entry.decay_duration = def->decayDuration;
        entry.shoot_range = def->shootRange;
        entry.group = static_cast<uint8_t>(def->group);
        entry.item_type = static_cast<uint8_t>(def->item_type);
        entry.weapon_type = static_cast<uint8_t>(def->weapon_type);
        entry.tile_width = std::max<uint8_t>(1u, def->width);
        entry.tile_height = std::max<uint8_t>(1u, def->height);
        tokenizeAsciiName(def->name, entry.name_tokens, entry.name_token_count);
        entry.valid = true;
    }
}

double computeSmartNameSimilarity(const SmartMetaEntry& src,
                                  const SmartMetaEntry& tgt) noexcept {
    if (src.name_token_count == 0u || tgt.name_token_count == 0u) {
        return 0.0;
    }
    uint32_t shared = 0u;
    for (uint8_t i = 0u; i < src.name_token_count; ++i) {
        const uint32_t tok = src.name_tokens[i];
        for (uint8_t j = 0u; j < tgt.name_token_count; ++j) {
            if (tgt.name_tokens[j] == tok) {
                ++shared;
                break;
            }
        }
    }
    const uint32_t total = static_cast<uint32_t>(src.name_token_count) +
                           static_cast<uint32_t>(tgt.name_token_count);
    return (2.0 * static_cast<double>(shared)) / static_cast<double>(total);
}

double computeSmartAttributeSimilarity(
    const SmartMetaEntry& src,
    const SmartMetaEntry& tgt,
    const Domain::Replace::OklabTuningParams& tuning) noexcept {
    const auto cleanWeight = [](float w) noexcept -> double {
        return (std::isfinite(w) && w > 0.0f) ? static_cast<double>(w) : 0.0;
    };

    double matched = 0.0;
    double total = 0.0;
    const auto addSignal = [&](double weight, double sim) noexcept {
        matched += weight * sim;
        total += weight;
    };
    const auto addCoreFlag = [&](SmartStructuralBit bit, double weight) noexcept {
        const bool a = hasStructuralBit(src.structural_bits, bit);
        const bool b = hasStructuralBit(tgt.structural_bits, bit);
        addSignal(weight, (a == b) ? 1.0 : 0.0);
    };
    const auto addCondFlag = [&](SmartStructuralBit bit, double weight) noexcept {
        const bool a = hasStructuralBit(src.structural_bits, bit);
        const bool b = hasStructuralBit(tgt.structural_bits, bit);
        if (a || b) {
            addSignal(weight, (a && b) ? 1.0 : 0.0);
        }
    };

    // 1. Multi-tile footprint
    if (const double w_fp = cleanWeight(tuning.attr_footprint_weight); w_fp > 0.0) {
        if (src.tile_width == tgt.tile_width && src.tile_height == tgt.tile_height) {
            addSignal(w_fp, 1.0);
        } else {
            const bool src_multi = src.tile_width > 1u || src.tile_height > 1u;
            const bool tgt_multi = tgt.tile_width > 1u || tgt.tile_height > 1u;
            addSignal(w_fp, (src_multi && tgt_multi) ? 0.6 : 0.3);
        }
    }

    // 2. Core physical interaction flags (base scale = 1.0)
    if (const double w_phys = cleanWeight(tuning.attr_physical_flags_weight); w_phys > 0.0) {
        addCoreFlag(SmartStructuralBit::IsBlocking, 1.0 * w_phys);
        addCoreFlag(SmartStructuralBit::BlockProjectile, 0.75 * w_phys);
        addCoreFlag(SmartStructuralBit::BlockPathfind, 0.5 * w_phys);
        addCoreFlag(SmartStructuralBit::IsPickupable, 1.0 * w_phys);
        addCoreFlag(SmartStructuralBit::IsMoveable, 0.75 * w_phys);
        addCoreFlag(SmartStructuralBit::HasLight, 0.75 * w_phys);
        addCoreFlag(SmartStructuralBit::IsAnimated, 0.75 * w_phys);
        addCoreFlag(SmartStructuralBit::HasElevation, 0.75 * w_phys);

        const bool src_decays =
            hasStructuralBit(src.structural_bits, SmartStructuralBit::Decays);
        const bool tgt_decays =
            hasStructuralBit(tgt.structural_bits, SmartStructuralBit::Decays);
        if (src_decays || tgt_decays) {
            double sim = 0.0;
            if (src_decays && tgt_decays) {
                sim = (src.decay_duration > 0u && tgt.decay_duration > 0u)
                          ? softNumericProximity(src.decay_duration, tgt.decay_duration)
                          : 1.0;
            }
            addSignal(1.0 * w_phys, sim);
        }
    }

    // 3. Conditional structural / brush / category identity (default multiplier = 2.5)
    if (const double w_cat = cleanWeight(tuning.attr_brush_category_weight); w_cat > 0.0) {
        const double s_cat = w_cat / 2.5;
        addCondFlag(SmartStructuralBit::IsGround, 3.0 * s_cat);
        addCondFlag(SmartStructuralBit::IsWall, 2.5 * s_cat);
        addCondFlag(SmartStructuralBit::IsBorder, 2.5 * s_cat);
        addCondFlag(SmartStructuralBit::IsTable, 2.5 * s_cat);
        addCondFlag(SmartStructuralBit::IsCarpet, 2.5 * s_cat);
        addCondFlag(SmartStructuralBit::IsDoor, 2.5 * s_cat);
        addCondFlag(SmartStructuralBit::IsFluidOrSplash, 2.5 * s_cat);
        addCondFlag(SmartStructuralBit::IsMagicField, 2.5 * s_cat);
        addCondFlag(SmartStructuralBit::IsRune, 2.5 * s_cat);
        addCondFlag(SmartStructuralBit::IsCorpse, 2.5 * s_cat);
        addCondFlag(SmartStructuralBit::IsFloorChange, 2.5 * s_cat);
        addCondFlag(SmartStructuralBit::IsHangable, 2.0 * s_cat);
        addCondFlag(SmartStructuralBit::IsStackable, 1.5 * s_cat);
        addCondFlag(SmartStructuralBit::FullTile, 1.5 * s_cat);

        if (src.group != 0u || tgt.group != 0u) {
            addSignal(2.0 * s_cat, src.group == tgt.group ? 1.0 : 0.0);
        }
        if (src.item_type != 0u || tgt.item_type != 0u) {
            addSignal(2.0 * s_cat, src.item_type == tgt.item_type ? 1.0 : 0.0);
        }
    }

    // 4. Container & volume signals (default multiplier = 3.5)
    if (const double w_cont = cleanWeight(tuning.attr_container_weight); w_cont > 0.0) {
        const double s_cont = w_cont / 3.5;
        addCondFlag(SmartStructuralBit::IsContainer, 3.5 * s_cont);
        if (src.volume > 0u || tgt.volume > 0u) {
            addSignal(2.0 * s_cont, softNumericProximity(src.volume, tgt.volume));
        }
    }

    // 5. Combat, equipment slots, charges & range signals (default multiplier = 3.0)
    if (const double w_combat = cleanWeight(tuning.attr_combat_weight); w_combat > 0.0) {
        const double s_combat = w_combat / 3.0;
        const auto src_wt = static_cast<Domain::WeaponType>(src.weapon_type);
        const auto tgt_wt = static_cast<Domain::WeaponType>(tgt.weapon_type);
        const bool src_is_weapon =
            src_wt != Domain::WeaponType::None ||
            src.group == static_cast<uint8_t>(Domain::ItemGroup::Weapon);
        const bool tgt_is_weapon =
            tgt_wt != Domain::WeaponType::None ||
            tgt.group == static_cast<uint8_t>(Domain::ItemGroup::Weapon);
        if (src_is_weapon || tgt_is_weapon) {
            double sim = 0.0;
            if (src_is_weapon && tgt_is_weapon) {
                if (src_wt != Domain::WeaponType::None && src_wt == tgt_wt) {
                    sim = 1.0;
                } else if (src_wt == Domain::WeaponType::None ||
                           tgt_wt == Domain::WeaponType::None ||
                           weaponFamily(src_wt) == weaponFamily(tgt_wt)) {
                    sim = 0.70;
                } else {
                    sim = 0.40;
                }
            }
            addSignal(3.5 * s_combat, sim);
        }

        if (src.attack > 0 || tgt.attack > 0) {
            const uint32_t a = src.attack > 0 ? static_cast<uint32_t>(src.attack) : 0u;
            const uint32_t b = tgt.attack > 0 ? static_cast<uint32_t>(tgt.attack) : 0u;
            addSignal(2.5 * s_combat, softNumericProximity(a, b));
        }
        if (src.defense > 0 || tgt.defense > 0) {
            const uint32_t a = src.defense > 0 ? static_cast<uint32_t>(src.defense) : 0u;
            const uint32_t b = tgt.defense > 0 ? static_cast<uint32_t>(tgt.defense) : 0u;
            addSignal(2.0 * s_combat, softNumericProximity(a, b));
        }
        if (src.armor > 0 || tgt.armor > 0) {
            const uint32_t a = src.armor > 0 ? static_cast<uint32_t>(src.armor) : 0u;
            const uint32_t b = tgt.armor > 0 ? static_cast<uint32_t>(tgt.armor) : 0u;
            addSignal(2.5 * s_combat, softNumericProximity(a, b));
        }
        if (src.slot_position != 0u || tgt.slot_position != 0u) {
            const uint32_t inter = static_cast<uint32_t>(
                std::popcount(static_cast<uint16_t>(src.slot_position & tgt.slot_position)));
            const uint32_t uni = static_cast<uint32_t>(
                std::popcount(static_cast<uint16_t>(src.slot_position | tgt.slot_position)));
            addSignal(3.0 * s_combat, uni > 0u
                                          ? static_cast<double>(inter) / static_cast<double>(uni)
                                          : 0.0);
        }
        if (src.charges > 0u || tgt.charges > 0u) {
            addSignal(1.5 * s_combat, softNumericProximity(src.charges, tgt.charges));
        }
        if (src.shoot_range > 0u || tgt.shoot_range > 0u) {
            addSignal(1.5 * s_combat, softNumericProximity(src.shoot_range, tgt.shoot_range));
        }
    }

    // 6. Ground speed signal (default weight = 1.5)
    if (const double w_speed = cleanWeight(tuning.attr_ground_speed_weight); w_speed > 0.0) {
        const bool either_ground =
            hasStructuralBit(src.structural_bits, SmartStructuralBit::IsGround) ||
            hasStructuralBit(tgt.structural_bits, SmartStructuralBit::IsGround);
        if (either_ground && (src.ground_speed > 0u || tgt.ground_speed > 0u)) {
            addSignal(w_speed, softNumericProximity(src.ground_speed, tgt.ground_speed));
        }
    }

    return total > 0.0 ? std::clamp(matched / total, 0.0, 1.0) : 1.0;
}

} // namespace MapEditor::Services::Replace
