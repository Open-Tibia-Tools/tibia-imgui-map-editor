#include "Services/Replace/SmartMetaTable.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/Replace/SemanticFlagTable.h"
#include "Utils/AsciiStringUtils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace MapEditor::Services::Replace {
namespace {

using Domain::ItemFlag;
using Domain::ItemGroup;
using Domain::ItemTypeEnum;
using Domain::SlotPosition;
using Domain::WeaponType;
using Domain::Replace::ItemArchetype;

constexpr uint32_t kFnv32OffsetBasis = 2166136261u;
constexpr uint32_t kFnv32Prime = 16777619u;
constexpr size_t kArchetypeCount = 9u;

// Official CipSoft DAT / Protobuf market categories (1..27).
constexpr uint8_t kMarketArmors = 1u;
constexpr uint8_t kMarketAmulets = 2u;
constexpr uint8_t kMarketBoots = 3u;
constexpr uint8_t kMarketContainers = 4u;
constexpr uint8_t kMarketFood = 6u;
constexpr uint8_t kMarketHelmetsHats = 7u;
constexpr uint8_t kMarketLegs = 8u;
constexpr uint8_t kMarketPotions = 10u;
constexpr uint8_t kMarketRings = 11u;
constexpr uint8_t kMarketRunes = 12u;
constexpr uint8_t kMarketShields = 13u;
constexpr uint8_t kMarketTools = 14u;
constexpr uint8_t kMarketAmmunition = 16u;
constexpr uint8_t kMarketAxes = 17u;
constexpr uint8_t kMarketClubs = 18u;
constexpr uint8_t kMarketDistanceWeapons = 19u;
constexpr uint8_t kMarketSwords = 20u;
constexpr uint8_t kMarketWandsRods = 21u;
constexpr uint8_t kMarketQuiver = 25u;
constexpr uint8_t kMarketFistWeapons = 27u;

enum class SmartStructuralBit : uint32_t {
    IsGround        = 1u << 0u,  IsWall          = 1u << 1u,
    IsBorder        = 1u << 2u,  IsTable         = 1u << 3u,
    IsCarpet        = 1u << 4u,  IsDoor          = 1u << 5u,
    IsContainer     = 1u << 6u,  IsFluidOrSplash = 1u << 7u,
    IsMagicField    = 1u << 8u,  IsRune          = 1u << 9u,
    IsCorpse        = 1u << 10u, IsFloorChange   = 1u << 11u,
    IsHangable      = 1u << 12u, IsStackable     = 1u << 13u,
    IsPickupable    = 1u << 14u, IsMoveable      = 1u << 15u,
    IsBlocking      = 1u << 16u, BlockProjectile = 1u << 17u,
    BlockPathfind   = 1u << 18u, HasElevation    = 1u << 19u,
    HasLight        = 1u << 20u, IsAnimated      = 1u << 21u,
    Decays          = 1u << 22u, FullTile        = 1u << 23u,
    AlwaysOnBottom  = 1u << 24u, OnTop           = 1u << 25u,
    IsCloth         = 1u << 26u, HookEast        = 1u << 27u,
    HookSouth       = 1u << 28u, MarketItem      = 1u << 29u,
};

[[nodiscard]] constexpr bool hasBit(uint32_t bits, SmartStructuralBit bit) noexcept {
    return (bits & static_cast<uint32_t>(bit)) != 0u;
}
[[nodiscard]] constexpr bool isAsciiDigit(unsigned char c) noexcept {
    return c >= '0' && c <= '9';
}
[[nodiscard]] constexpr bool isAsciiAlnum(unsigned char c) noexcept {
    return isAsciiDigit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
[[nodiscard]] constexpr char toLowerAscii(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
}
[[nodiscard]] constexpr bool isStopWord(std::string_view token) noexcept {
    return token == "a" || token == "an" || token == "the" || token == "of" ||
           token == "in" || token == "on" || token == "to" || token == "with";
}
[[nodiscard]] constexpr bool isSyntheticItemName(std::string_view name) noexcept {
    if (name.size() < 6u) return false;
    if (toLowerAscii(static_cast<unsigned char>(name[0])) != 'i' ||
        toLowerAscii(static_cast<unsigned char>(name[1])) != 't' ||
        toLowerAscii(static_cast<unsigned char>(name[2])) != 'e' ||
        toLowerAscii(static_cast<unsigned char>(name[3])) != 'm' ||
        name[4] != ' ') {
        return false;
    }
    for (size_t i = 5u; i < name.size(); ++i) {
        if (!isAsciiDigit(static_cast<unsigned char>(name[i]))) return false;
    }
    return true;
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
    if (name.empty()) return;
    std::array<char, 64> buf{};
    size_t i = 0u;
    const size_t n = name.size();
    while (i < n && out_count < kMaxSmartNameTokens) {
        while (i < n && !isAsciiAlnum(static_cast<unsigned char>(name[i]))) ++i;
        size_t len = 0u;
        while (i < n && isAsciiAlnum(static_cast<unsigned char>(name[i]))) {
            if (len < buf.size()) buf[len++] = toLowerAscii(static_cast<unsigned char>(name[i]));
            ++i;
        }
        if (len < 2u) continue;
        const std::string_view token(buf.data(), len);
        if (isStopWord(token)) continue;
        const uint32_t hash = hashTokenFnv1a32(token);
        bool dup = false;
        for (uint8_t k = 0u; k < out_count; ++k) {
            if (out_tokens[k] == hash) { dup = true; break; }
        }
        if (!dup) out_tokens[out_count++] = hash;
    }
}

[[nodiscard]] constexpr bool isEquipmentMarketCategory(uint8_t cat) noexcept {
    switch (cat) {
        case kMarketArmors: case kMarketAmulets: case kMarketBoots:
        case kMarketHelmetsHats: case kMarketLegs: case kMarketRings:
        case kMarketShields: case kMarketAmmunition: case kMarketAxes:
        case kMarketClubs: case kMarketDistanceWeapons: case kMarketSwords:
        case kMarketWandsRods: case kMarketQuiver: case kMarketFistWeapons:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] constexpr ItemSubClass subClassFromMarketCategory(uint8_t cat) noexcept {
    switch (cat) {
        case kMarketHelmetsHats:     return ItemSubClass::Helmet;
        case kMarketArmors:          return ItemSubClass::BodyArmor;
        case kMarketLegs:            return ItemSubClass::Legs;
        case kMarketBoots:           return ItemSubClass::Boots;
        case kMarketShields:
        case kMarketQuiver:          return ItemSubClass::Shield;
        case kMarketAxes: case kMarketClubs:
        case kMarketSwords: case kMarketFistWeapons:
                                     return ItemSubClass::MeleeWeapon;
        case kMarketDistanceWeapons: return ItemSubClass::RangedWeapon;
        case kMarketWandsRods:       return ItemSubClass::WandRod;
        case kMarketAmulets:
        case kMarketRings:           return ItemSubClass::Jewelry;
        case kMarketAmmunition:      return ItemSubClass::Ammo;
        case kMarketFood:            return ItemSubClass::Food;
        case kMarketPotions:         return ItemSubClass::Potion;
        case kMarketRunes:           return ItemSubClass::Rune;
        case kMarketTools:           return ItemSubClass::Tool;
        default:                     return ItemSubClass::None;
    }
}

[[nodiscard]] constexpr bool isWearableArmorSubClass(ItemSubClass sc) noexcept {
    return sc == ItemSubClass::Helmet || sc == ItemSubClass::BodyArmor ||
           sc == ItemSubClass::Legs || sc == ItemSubClass::Boots;
}
[[nodiscard]] constexpr bool isWeaponSubClass(ItemSubClass sc) noexcept {
    return sc == ItemSubClass::MeleeWeapon || sc == ItemSubClass::RangedWeapon ||
           sc == ItemSubClass::WandRod;
}
[[nodiscard]] constexpr bool isStorageContainerArchetype(ItemArchetype a) noexcept {
    return a == ItemArchetype::WorldContainer || a == ItemArchetype::CarryContainer;
}
[[nodiscard]] constexpr bool isPropOrCarryArchetype(ItemArchetype a) noexcept {
    return a == ItemArchetype::WorldProp || a == ItemArchetype::CarryItem;
}
[[nodiscard]] constexpr bool isCorpseEntry(const SmartMetaEntry& e) noexcept {
    return e.sub_class == ItemSubClass::Corpse ||
           hasBit(e.structural_bits, SmartStructuralBit::IsCorpse);
}

// Catches Tibia items.xml corpses that omit corpseType (e.g. final-stage
// "dead human", "dead troll", "slain pharaoh", "the remains of a death blob").
[[nodiscard]] bool isCorpseNameHint(std::string_view name, bool is_container) noexcept {
    if (name.empty()) return false;
    if (Utils::startsWithInsensitive(name, "slain ") ||
        Utils::startsWithInsensitive(name, "lifeless ") ||
        Utils::startsWithInsensitive(name, "corpse ") ||
        Utils::equalsIgnoreCaseAscii(name, "corpse")) {
        return true;
    }
    if (Utils::startsWithInsensitive(name, "dead ")) {
        constexpr std::array<std::string_view, 8> kNonCorpseDeadWords{{
            "tree", "bamboo", "bush", "plant", "flower", "grass", "saddle", "weight",
        }};
        for (const std::string_view word : kNonCorpseDeadWords) {
            if (Utils::containsInsensitive(name, word)) return false;
        }
        return true;
    }
    if (is_container && Utils::containsInsensitive(name, "remains")) {
        return true;
    }
    return false;
}

[[nodiscard]] uint32_t extractStructuralBits(const Domain::ItemType& def,
                                             uint8_t brush_flags) noexcept {
    uint32_t bits = 0u;
    const auto set = [&](SmartStructuralBit bit, bool cond) noexcept {
        if (cond) bits |= static_cast<uint32_t>(bit);
    };
    set(SmartStructuralBit::IsGround, def.isGround());
    set(SmartStructuralBit::IsWall,
        def.isWall() || hasBrushFlag(brush_flags, BrushSemanticFlag::IsWall));
    set(SmartStructuralBit::IsBorder,
        def.isBorder() || hasBrushFlag(brush_flags, BrushSemanticFlag::IsBorder));
    set(SmartStructuralBit::IsTable, hasBrushFlag(brush_flags, BrushSemanticFlag::IsTable));
    set(SmartStructuralBit::IsCarpet, hasBrushFlag(brush_flags, BrushSemanticFlag::IsCarpet));
    set(SmartStructuralBit::IsDoor,
        def.isDoor() || def.group == ItemGroup::Door ||
            hasBrushFlag(brush_flags, BrushSemanticFlag::IsBrushDoor));
    const bool is_container =
        def.isContainer() || def.group == ItemGroup::Container ||
        def.item_type == ItemTypeEnum::Container;
    set(SmartStructuralBit::IsContainer, is_container);
    set(SmartStructuralBit::IsFluidOrSplash, def.isFluidContainer() || def.isSplash());
    set(SmartStructuralBit::IsMagicField,
        def.isMagicField() || def.group == ItemGroup::MagicField);
    set(SmartStructuralBit::IsRune, def.isRune());
    set(SmartStructuralBit::IsCorpse,
        def.isCorpse() || isCorpseNameHint(def.name, is_container));
    const bool fc = def.floor_change || def.floor_change_down || def.floor_change_north ||
                    def.floor_change_south || def.floor_change_east || def.floor_change_west ||
                    def.hasFlag(ItemFlag::FloorChange) || def.hasFlag(ItemFlag::FloorChangeDown) ||
                    def.hasFlag(ItemFlag::FloorChangeNorth) || def.hasFlag(ItemFlag::FloorChangeSouth) ||
                    def.hasFlag(ItemFlag::FloorChangeEast) || def.hasFlag(ItemFlag::FloorChangeWest);
    set(SmartStructuralBit::IsFloorChange, fc);
    set(SmartStructuralBit::IsHangable, def.isHangable());
    set(SmartStructuralBit::IsStackable, def.isStackable());
    set(SmartStructuralBit::IsPickupable, def.isPickupable());
    set(SmartStructuralBit::IsMoveable, def.isMoveable());
    set(SmartStructuralBit::IsBlocking, def.isBlocking());
    set(SmartStructuralBit::BlockProjectile, def.blocksProjectile());
    set(SmartStructuralBit::BlockPathfind, def.hasFlag(ItemFlag::BlockPathfinder));
    set(SmartStructuralBit::HasElevation, def.hasFlag(ItemFlag::HasElevation) || def.elevation > 0u);
    set(SmartStructuralBit::HasLight, def.light_level > 0u);
    set(SmartStructuralBit::IsAnimated, def.frames > 1u || def.animate_always);
    set(SmartStructuralBit::Decays, def.decays() || def.decayDuration > 0u || def.decayTo > 0u);
    set(SmartStructuralBit::FullTile, def.hasFlag(ItemFlag::FullTile));
    set(SmartStructuralBit::AlwaysOnBottom, def.isOnBottom());
    set(SmartStructuralBit::OnTop, def.isOnTop());
    set(SmartStructuralBit::IsCloth, def.hasFlag(ItemFlag::Cloth));
    set(SmartStructuralBit::HookEast, def.hookEast());
    set(SmartStructuralBit::HookSouth, def.hookSouth());
    set(SmartStructuralBit::MarketItem, def.hasFlag(ItemFlag::MarketItem) || def.market_category > 0u);
    return bits;
}

[[nodiscard]] ItemSubClass classifyEquipmentSubClass(const Domain::ItemType& def) noexcept {
    if (const ItemSubClass mcat = subClassFromMarketCategory(def.market_category);
        mcat != ItemSubClass::None) {
        return mcat;
    }
    switch (def.weapon_type) {
        case WeaponType::Sword: case WeaponType::Club:
        case WeaponType::Axe:   case WeaponType::Fist:     return ItemSubClass::MeleeWeapon;
        case WeaponType::Distance:                         return ItemSubClass::RangedWeapon;
        case WeaponType::Wand:                             return ItemSubClass::WandRod;
        case WeaponType::Shield:                           return ItemSubClass::Shield;
        case WeaponType::Ammo:                             return ItemSubClass::Ammo;
        case WeaponType::None:                             break;
    }
    if (def.hasSlotPosition(SlotPosition::Head)) return ItemSubClass::Helmet;
    if (def.hasSlotPosition(SlotPosition::Armor)) return ItemSubClass::BodyArmor;
    if (def.hasSlotPosition(SlotPosition::Legs)) return ItemSubClass::Legs;
    if (def.hasSlotPosition(SlotPosition::Feet)) return ItemSubClass::Boots;
    if (def.hasSlotPosition(SlotPosition::Necklace | SlotPosition::Ring)) return ItemSubClass::Jewelry;
    if (def.defense > 0 && def.armor == 0 && def.attack == 0 &&
        def.slot_position == SlotPosition::None) {
        return ItemSubClass::Shield;
    }
    if (def.group == ItemGroup::Weapon) return ItemSubClass::MeleeWeapon;
    if (def.group == ItemGroup::Ammunition) return ItemSubClass::Ammo;
    if (def.group == ItemGroup::Armor || def.armor > 0) return ItemSubClass::BodyArmor;
    return ItemSubClass::None;
}

void classifyArchetypeAndSubClass(const Domain::ItemType& def, uint32_t bits,
                                  ItemArchetype& out_arch, ItemSubClass& out_sub) noexcept {
    if (hasBit(bits, SmartStructuralBit::IsGround)) {
        out_arch = ItemArchetype::FullGround;
        out_sub = ItemSubClass::None;
        return;
    }
    if (hasBit(bits, SmartStructuralBit::IsBorder) ||
        hasBit(bits, SmartStructuralBit::IsCarpet) ||
        (def.isOnBottom() && def.always_on_top_order == 1)) {
        out_arch = ItemArchetype::BorderCarpet;
        out_sub = ItemSubClass::None;
        return;
    }
    const bool is_door = hasBit(bits, SmartStructuralBit::IsDoor);
    const bool is_fc = hasBit(bits, SmartStructuralBit::IsFloorChange);
    if (hasBit(bits, SmartStructuralBit::IsWall) || is_door || is_fc ||
        (def.isBlocking() && def.blocksProjectile() &&
         !def.isMoveable() && !def.isPickupable() &&
         (def.isOnBottom() || def.hookEast() || def.hookSouth()))) {
        out_arch = ItemArchetype::WallArchitecture;
        out_sub = is_door ? ItemSubClass::Door
                          : (is_fc ? ItemSubClass::FloorChange : ItemSubClass::None);
        return;
    }
    if (hasBit(bits, SmartStructuralBit::IsHangable)) {
        out_arch = ItemArchetype::WallHangable;
        out_sub = ItemSubClass::None;
        return;
    }
    if (hasBit(bits, SmartStructuralBit::IsFluidOrSplash)) {
        out_arch = def.isPickupable() ? ItemArchetype::CarryItem
                                      : ItemArchetype::WorldProp;
        out_sub = ItemSubClass::FluidVessel;
        return;
    }
    const bool is_corpse_or_decaying_container =
        hasBit(bits, SmartStructuralBit::IsCorpse) ||
        (hasBit(bits, SmartStructuralBit::IsContainer) &&
         hasBit(bits, SmartStructuralBit::Decays));
    if (is_corpse_or_decaying_container) {
        out_arch = def.isPickupable() ? ItemArchetype::CarryItem
                                      : ItemArchetype::WorldProp;
        out_sub = ItemSubClass::Corpse;
        return;
    }
    if (hasBit(bits, SmartStructuralBit::IsContainer) ||
        (def.market_category == kMarketContainers && def.isPickupable())) {
        const bool carry = def.isPickupable() || def.hasSlotPosition(SlotPosition::Backpack);
        out_arch = carry ? ItemArchetype::CarryContainer : ItemArchetype::WorldContainer;
        out_sub = ItemSubClass::None;
        return;
    }
    const bool has_equip_slot =
        def.slot_position != SlotPosition::None && !def.hasSlotPosition(SlotPosition::Backpack);
    const bool is_shield_stat =
        def.defense > 0 && def.armor == 0 && def.attack == 0 &&
        def.slot_position == SlotPosition::None;
    const bool is_equip_signal =
        def.isArmor() || def.isWeapon() || def.isAmmo() || is_shield_stat ||
        def.hasFlag(ItemFlag::Cloth) || has_equip_slot ||
        isEquipmentMarketCategory(def.market_category);
    if (is_equip_signal && (def.isPickupable() || !def.isBlocking())) {
        out_arch = ItemArchetype::Equipment;
        out_sub = classifyEquipmentSubClass(def);
        return;
    }
    if (def.isPickupable()) {
        out_arch = ItemArchetype::CarryItem;
        out_sub = hasBit(bits, SmartStructuralBit::IsRune)
                      ? ItemSubClass::Rune
                      : subClassFromMarketCategory(def.market_category);
        return;
    }
    out_arch = ItemArchetype::WorldProp;
    out_sub = def.isMoveable() ? ItemSubClass::MoveableProp : ItemSubClass::StaticProp;
}

// Symmetric 9x9 Archetype Compatibility Matrix A[src][tgt] in [0.35, 1.00].
constexpr std::array<std::array<double, kArchetypeCount>, kArchetypeCount> kArchetypeAffinityLut{{
    //  Gnd   Brd   Wall  Hang  Prop  WCont CCont Carry Equip
    {{ 1.00, 0.55, 0.40, 0.35, 0.40, 0.35, 0.35, 0.35, 0.35 }}, // 0 FullGround
    {{ 0.55, 1.00, 0.50, 0.40, 0.50, 0.35, 0.35, 0.35, 0.35 }}, // 1 BorderCarpet
    {{ 0.40, 0.50, 1.00, 0.65, 0.78, 0.55, 0.38, 0.40, 0.40 }}, // 2 WallArchitecture
    {{ 0.35, 0.40, 0.65, 1.00, 0.72, 0.48, 0.45, 0.55, 0.55 }}, // 3 WallHangable
    {{ 0.40, 0.50, 0.78, 0.72, 1.00, 0.85, 0.55, 0.52, 0.48 }}, // 4 WorldProp
    {{ 0.35, 0.35, 0.55, 0.48, 0.85, 1.00, 0.75, 0.55, 0.48 }}, // 5 WorldContainer
    {{ 0.35, 0.35, 0.38, 0.45, 0.55, 0.75, 1.00, 0.72, 0.62 }}, // 6 CarryContainer
    {{ 0.35, 0.35, 0.40, 0.55, 0.52, 0.55, 0.72, 1.00, 0.80 }}, // 7 CarryItem
    {{ 0.35, 0.35, 0.40, 0.55, 0.48, 0.48, 0.62, 0.80, 1.00 }}, // 8 Equipment
}};

[[nodiscard]] double computeIntraClassRefinement(const SmartMetaEntry& src,
                                                 const SmartMetaEntry& tgt) noexcept {
    if (src.archetype != tgt.archetype) return 1.0;
    const auto bitDiff = [&](SmartStructuralBit b) noexcept {
        return hasBit(src.structural_bits, b) != hasBit(tgt.structural_bits, b);
    };
    const bool corpse_diff = isCorpseEntry(src) != isCorpseEntry(tgt);

    switch (src.archetype) {
        case ItemArchetype::Equipment: {
            if (src.sub_class == ItemSubClass::None && tgt.sub_class == ItemSubClass::None) {
                return 1.0;
            }
            if (src.sub_class == ItemSubClass::None || tgt.sub_class == ItemSubClass::None) {
                return 0.80;
            }
            if (src.sub_class == tgt.sub_class) {
                if (src.weapon_type != 0u && tgt.weapon_type != 0u &&
                    src.weapon_type != tgt.weapon_type) {
                    return 0.88;
                }
                if (src.market_category != 0u && tgt.market_category != 0u &&
                    src.market_category != tgt.market_category) {
                    return 0.90;
                }
                return 1.0;
            }
            if (isWearableArmorSubClass(src.sub_class) && isWearableArmorSubClass(tgt.sub_class)) {
                return 0.70;
            }
            if ((isWearableArmorSubClass(src.sub_class) && tgt.sub_class == ItemSubClass::Shield) ||
                (isWearableArmorSubClass(tgt.sub_class) && src.sub_class == ItemSubClass::Shield)) {
                return 0.58;
            }
            if (isWeaponSubClass(src.sub_class) && isWeaponSubClass(tgt.sub_class)) {
                return 0.72;
            }
            return 0.55;
        }
        case ItemArchetype::WallArchitecture: {
            double m = 1.0;
            if (bitDiff(SmartStructuralBit::IsDoor)) m *= 0.80;
            if (bitDiff(SmartStructuralBit::IsFloorChange)) m *= 0.80;
            const bool sh = hasBit(src.structural_bits, SmartStructuralBit::HookEast) ||
                            hasBit(src.structural_bits, SmartStructuralBit::HookSouth);
            const bool th = hasBit(tgt.structural_bits, SmartStructuralBit::HookEast) ||
                            hasBit(tgt.structural_bits, SmartStructuralBit::HookSouth);
            if (sh && th && (bitDiff(SmartStructuralBit::HookEast) ||
                             bitDiff(SmartStructuralBit::HookSouth))) {
                m *= 0.88;
            }
            return m;
        }
        case ItemArchetype::WorldProp: {
            double m = 1.0;
            if (bitDiff(SmartStructuralBit::IsTable)) m *= 0.85;
            if (bitDiff(SmartStructuralBit::IsMoveable)) m *= 0.88;
            if (bitDiff(SmartStructuralBit::IsBlocking)) m *= 0.90;
            if (bitDiff(SmartStructuralBit::BlockProjectile)) m *= 0.94;
            if (bitDiff(SmartStructuralBit::IsFluidOrSplash)) m *= 0.50;
            if (corpse_diff) m *= 0.45;
            if (bitDiff(SmartStructuralBit::Decays)) m *= 0.76;
            return m;
        }
        case ItemArchetype::BorderCarpet:
            return bitDiff(SmartStructuralBit::IsCarpet) ? 0.80 : 1.0;
        case ItemArchetype::CarryItem: {
            double m = 1.0;
            if (src.sub_class != ItemSubClass::None && tgt.sub_class != ItemSubClass::None &&
                src.sub_class != tgt.sub_class) {
                m *= 0.82;
            } else if (src.market_category != 0u && tgt.market_category != 0u &&
                       src.market_category != tgt.market_category) {
                m *= 0.85;
            }
            if (bitDiff(SmartStructuralBit::IsRune)) m *= 0.82;
            if (bitDiff(SmartStructuralBit::IsFluidOrSplash)) m *= 0.50;
            if (corpse_diff) m *= 0.45;
            if (bitDiff(SmartStructuralBit::Decays)) m *= 0.76;
            return m;
        }
        case ItemArchetype::FullGround: {
            double m = 1.0;
            if (bitDiff(SmartStructuralBit::IsBlocking)) m *= 0.88;
            if (bitDiff(SmartStructuralBit::HasLight)) m *= 0.90;
            return m;
        }
        case ItemArchetype::WorldContainer:
        case ItemArchetype::CarryContainer: {
            double m = 1.0;
            if (corpse_diff) m *= 0.45;
            if (bitDiff(SmartStructuralBit::Decays)) m *= 0.68;
            return m;
        }
        case ItemArchetype::WallHangable:
        default:
            return 1.0;
    }
}

[[nodiscard]] double computeCrossClassRefinement(const SmartMetaEntry& src,
                                                 const SmartMetaEntry& tgt) noexcept {
    if (src.archetype == tgt.archetype) return 1.0;
    double m = 1.0;
    const bool src_cont = isStorageContainerArchetype(src.archetype);
    const bool tgt_cont = isStorageContainerArchetype(tgt.archetype);
    const bool src_fluid = hasBit(src.structural_bits, SmartStructuralBit::IsFluidOrSplash);
    const bool tgt_fluid = hasBit(tgt.structural_bits, SmartStructuralBit::IsFluidOrSplash);
    if ((src_cont && tgt_fluid) || (tgt_cont && src_fluid)) {
        m *= 0.45;
    }
    const auto isCorpseOrDecaying = [](const SmartMetaEntry& e) noexcept {
        return isCorpseEntry(e) || hasBit(e.structural_bits, SmartStructuralBit::Decays);
    };
    if ((src_cont && isPropOrCarryArchetype(tgt.archetype) && isCorpseOrDecaying(tgt)) ||
        (tgt_cont && isPropOrCarryArchetype(src.archetype) && isCorpseOrDecaying(src))) {
        m *= 0.55;
    }
    return m;
}

[[nodiscard]] constexpr double computeFootprintFactor(
    ItemArchetype src_arch, uint8_t src_tw, uint8_t src_th,
    uint8_t tgt_tw, uint8_t tgt_th) noexcept {
    const uint8_t sw = std::max<uint8_t>(1u, src_tw);
    const uint8_t sh = std::max<uint8_t>(1u, src_th);
    const uint8_t tw = std::max<uint8_t>(1u, tgt_tw);
    const uint8_t th = std::max<uint8_t>(1u, tgt_th);
    if (sw == tw && sh == th) return 1.0;
    const bool both_multi = (sw > 1u || sh > 1u) && (tw > 1u || th > 1u);
    switch (src_arch) {
        case ItemArchetype::WorldProp:
        case ItemArchetype::WorldContainer:   return both_multi ? 0.92 : 0.85;
        case ItemArchetype::WallArchitecture:
        case ItemArchetype::BorderCarpet:
        case ItemArchetype::FullGround:       return both_multi ? 0.82 : 0.72;
        case ItemArchetype::WallHangable:
        case ItemArchetype::CarryContainer:
        case ItemArchetype::CarryItem:
        case ItemArchetype::Equipment:
        default:                              return both_multi ? 0.85 : 0.75;
    }
}

[[nodiscard]] constexpr uint8_t macroUniverse(ItemArchetype arch) noexcept {
    switch (arch) {
        case ItemArchetype::FullGround:
        case ItemArchetype::BorderCarpet:     return 0u;
        case ItemArchetype::WallArchitecture:
        case ItemArchetype::WallHangable:
        case ItemArchetype::WorldProp:
        case ItemArchetype::WorldContainer:   return 1u;
        case ItemArchetype::CarryContainer:
        case ItemArchetype::CarryItem:
        case ItemArchetype::Equipment:        return 2u;
    }
    return 1u;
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
                                 uint64_t catalog_epoch, uint64_t brush_epoch) {
    if (built_ && catalog_epoch_ == catalog_epoch && brush_epoch_ == brush_epoch &&
        built_store_ == item_store && built_registry_ == brush_registry) {
        return;
    }
    entries_.clear();
    catalog_epoch_ = catalog_epoch;
    brush_epoch_ = brush_epoch;
    built_store_ = item_store;
    built_registry_ = brush_registry;
    built_ = true;
    if (!item_store) return;

    const uint32_t max_id = std::min<uint32_t>(item_store->getMaxServerId(), 0xFFFFu);
    if (max_id == 0u) return;

    entries_.resize(static_cast<size_t>(max_id) + 1u);
    for (uint32_t id = 1u; id <= max_id; ++id) {
        const Domain::ItemType* def = item_store->getItemTypeByServerId(id);
        if (!def || def->client_id == 0u) continue;
        const auto sid = static_cast<uint16_t>(id);
        SmartMetaEntry& entry = entries_[sid];
        entry.structural_bits = extractStructuralBits(*def, semantic_flags.getFlags(sid));
        entry.market_category = def->market_category;
        entry.always_on_top_order = def->always_on_top_order;
        entry.is_cloth = def->hasFlag(ItemFlag::Cloth);
        entry.slot_position = static_cast<uint16_t>(def->slot_position);
        entry.volume = def->volume;
        entry.ground_speed =
            def->speed != 0u ? def->speed : static_cast<uint16_t>(def->ground_speed);
        entry.attack = def->attack;
        entry.defense = def->defense;
        entry.armor = def->armor;
        entry.group = static_cast<uint8_t>(def->group);
        entry.item_type = static_cast<uint8_t>(def->item_type);
        entry.weapon_type = static_cast<uint8_t>(def->weapon_type);
        classifyArchetypeAndSubClass(*def, entry.structural_bits, entry.archetype, entry.sub_class);

        std::string_view effective_name;
        if (!def->name.empty() && !isSyntheticItemName(def->name)) {
            effective_name = def->name;
        } else if (!def->market_name.empty()) {
            effective_name = def->market_name;
        }
        tokenizeAsciiName(effective_name, entry.name_tokens, entry.name_token_count);
        entry.valid = true;
    }
}

double computeSmartNameSimilarity(const SmartMetaEntry& src,
                                  const SmartMetaEntry& tgt) noexcept {
    if (src.name_token_count == 0u || tgt.name_token_count == 0u) return 0.0;
    uint32_t shared = 0u;
    for (uint8_t i = 0u; i < src.name_token_count; ++i) {
        for (uint8_t j = 0u; j < tgt.name_token_count; ++j) {
            if (tgt.name_tokens[j] == src.name_tokens[i]) { ++shared; break; }
        }
    }
    const uint32_t total = static_cast<uint32_t>(src.name_token_count) +
                           static_cast<uint32_t>(tgt.name_token_count);
    return (2.0 * static_cast<double>(shared)) / static_cast<double>(total);
}

double computeSoftDomainAffinity(const SmartMetaEntry& src, const SmartMetaEntry& tgt,
                                 uint8_t src_tw, uint8_t src_th,
                                 uint8_t tgt_tw, uint8_t tgt_th,
                                 double affinity_strength) noexcept {
    const double strength =
        std::isfinite(affinity_strength) ? std::clamp(affinity_strength, 0.0, 1.5) : 1.0;
    if (strength <= 1e-6) return 1.0;
    const size_t s_idx = std::min<size_t>(static_cast<size_t>(src.archetype), kArchetypeCount - 1u);
    const size_t t_idx = std::min<size_t>(static_cast<size_t>(tgt.archetype), kArchetypeCount - 1u);
    const double raw_m = std::clamp(
        kArchetypeAffinityLut[s_idx][t_idx] * computeIntraClassRefinement(src, tgt) *
            computeCrossClassRefinement(src, tgt) *
            computeFootprintFactor(src.archetype, src_tw, src_th, tgt_tw, tgt_th),
        0.15, 1.0);
    return raw_m >= 0.999999 ? 1.0 : std::clamp(std::pow(raw_m, strength), 0.15, 1.0);
}

uint8_t computeClassTier(const SmartMetaEntry& src, const SmartMetaEntry& tgt) noexcept {
    if (src.archetype == tgt.archetype) {
        if (src.sub_class == tgt.sub_class) {
            return uint8_t{0u};
        }
        const auto isDistinctSub = [](ItemSubClass sc) noexcept {
            return sc == ItemSubClass::Corpse || sc == ItemSubClass::FluidVessel;
        };
        if (isDistinctSub(src.sub_class) || isDistinctSub(tgt.sub_class)) {
            return uint8_t{1u};
        }
        return (src.sub_class == ItemSubClass::None || tgt.sub_class == ItemSubClass::None)
                   ? uint8_t{0u}
                   : uint8_t{1u};
    }
    return macroUniverse(src.archetype) == macroUniverse(tgt.archetype) ? uint8_t{2u} : uint8_t{3u};
}

const char* archetypeDisplayName(ItemArchetype archetype) noexcept {
    switch (archetype) {
        case ItemArchetype::FullGround:       return "Ground";
        case ItemArchetype::BorderCarpet:     return "Border/Carpet";
        case ItemArchetype::WallArchitecture: return "Wall/Pillar";
        case ItemArchetype::WallHangable:     return "Hangable";
        case ItemArchetype::WorldProp:        return "World Prop";
        case ItemArchetype::WorldContainer:   return "World Crate";
        case ItemArchetype::CarryContainer:   return "Container";
        case ItemArchetype::CarryItem:        return "Carry Item";
        case ItemArchetype::Equipment:        return "Equipment";
    }
    return "World Prop";
}

const char* smartMetaDisplayLabel(const SmartMetaEntry& meta) noexcept {
    switch (meta.sub_class) {
        case ItemSubClass::Helmet:       return "Helmet";
        case ItemSubClass::BodyArmor:    return "Armor";
        case ItemSubClass::Legs:         return "Legs";
        case ItemSubClass::Boots:        return "Boots";
        case ItemSubClass::Shield:       return "Shield";
        case ItemSubClass::MeleeWeapon:
        case ItemSubClass::RangedWeapon: return "Weapon";
        case ItemSubClass::WandRod:      return "Wand/Rod";
        case ItemSubClass::Jewelry:      return "Jewelry";
        case ItemSubClass::Ammo:         return "Ammo";
        case ItemSubClass::Door:         return "Door";
        case ItemSubClass::FloorChange:  return "Stairs";
        case ItemSubClass::Food:         return "Food";
        case ItemSubClass::Potion:       return "Potion";
        case ItemSubClass::Rune:         return "Rune";
        case ItemSubClass::Tool:         return "Tool";
        case ItemSubClass::FluidVessel:  return "Fluid Vessel";
        case ItemSubClass::Corpse:       return "Corpse";
        case ItemSubClass::StaticProp:
        case ItemSubClass::MoveableProp:
        case ItemSubClass::None:         break;
    }
    return archetypeDisplayName(meta.archetype);
}

} // namespace MapEditor::Services::Replace
