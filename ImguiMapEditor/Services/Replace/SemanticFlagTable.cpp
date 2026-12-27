#include "Services/Replace/SemanticFlagTable.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace MapEditor::Services::Replace {
namespace {

void markBorderBlockItems(const Brushes::BorderBlock& block,
                          const auto& mark_border) {
    for (size_t edge_idx = 0u; edge_idx < Brushes::BorderBlock::kEdgeTypeCount;
         ++edge_idx) {
        const auto edge = static_cast<Brushes::EdgeType>(edge_idx);
        for (const auto& [item_id, _] : block.getItems(edge)) {
            if (item_id > 0u && item_id <= 0xFFFFu) {
                mark_border(static_cast<uint16_t>(item_id));
            }
        }
    }
    for (const auto& sc : block.getSpecificCases()) {
        for (const auto& action : sc.getReplaceActions()) {
            if (action.withId > 0u && action.withId <= 0xFFFFu) {
                mark_border(static_cast<uint16_t>(action.withId));
            }
        }
    }
}

[[nodiscard]] uint16_t extractSemanticBits(const Domain::ItemType& def,
                                           uint8_t brush_flags) noexcept {
    using Domain::ItemFlag;
    uint16_t bits = static_cast<uint16_t>(brush_flags & 0x1Fu);
    if (def.hasFlag(ItemFlag::Pickupable)) bits |= (uint16_t{1} << 5u);
    if (def.hasFlag(ItemFlag::Moveable)) bits |= (uint16_t{1} << 6u);
    if (def.hasFlag(ItemFlag::Unpassable)) bits |= (uint16_t{1} << 7u);
    if (def.hasFlag(ItemFlag::BlockMissiles)) bits |= (uint16_t{1} << 8u);
    if (def.hasFlag(ItemFlag::BlockPathfinder)) bits |= (uint16_t{1} << 9u);
    if (def.hasFlag(ItemFlag::HasElevation)) bits |= (uint16_t{1} << 10u);
    if (def.hasFlag(ItemFlag::Stackable)) bits |= (uint16_t{1} << 11u);
    if (def.hasFlag(ItemFlag::IsHangable)) bits |= (uint16_t{1} << 12u);
    if (def.hasFlag(ItemFlag::Corpse)) bits |= (uint16_t{1} << 13u);
    if (def.hasFlag(ItemFlag::FloorChange) || def.floor_change) {
        bits |= (uint16_t{1} << 14u);
    }
    if (def.hasFlag(ItemFlag::FullTile)) bits |= (uint16_t{1} << 15u);
    return bits;
}

} // namespace

void SemanticFlagTable::clear() noexcept {
    flags_.clear();
    catalog_epoch_ = 0u;
    brush_epoch_ = 0u;
    built_registry_ = nullptr;
    built_ = false;
}

void SemanticFlagTable::setFlag(uint16_t server_id, BrushSemanticFlag flag) {
    if (server_id == 0u) {
        return;
    }
    const size_t idx = static_cast<size_t>(server_id);
    if (idx >= flags_.size()) {
        flags_.resize(idx + 1u, 0u);
    }
    flags_[idx] |= static_cast<uint8_t>(flag);
}

void SemanticFlagTable::ensureBuilt(
    const Domain::ItemDefinitionStore* item_store,
    const Brushes::BrushRegistry* brush_registry,
    uint64_t catalog_epoch,
    uint64_t brush_epoch) {
    if (built_ && catalog_epoch_ == catalog_epoch &&
        brush_epoch_ == brush_epoch && built_registry_ == brush_registry) {
        return;
    }

    flags_.clear();
    catalog_epoch_ = catalog_epoch;
    brush_epoch_ = brush_epoch;
    built_registry_ = brush_registry;
    built_ = true;

    const uint32_t max_id =
        item_store ? std::min<uint32_t>(item_store->getMaxServerId(), 0xFFFFu)
                   : 0u;
    if (max_id > 0u) {
        flags_.assign(static_cast<size_t>(max_id) + 1u, 0u);
    }
    if (!brush_registry) {
        return;
    }

    const auto mark_border = [this](uint16_t item_id) {
        setFlag(item_id, BrushSemanticFlag::IsBorder);
    };

    std::vector<uint16_t> owned_ids;
    for (const Brushes::IBrush* brush : brush_registry->getAllBrushes()) {
        if (!brush) {
            continue;
        }
        owned_ids.clear();
        switch (brush->getType()) {
            case Brushes::BrushType::Wall:
            case Brushes::BrushType::WallDecoration: {
                const auto* wall = Brushes::asBrush<Brushes::WallBrush>(brush);
                if (!wall) {
                    break;
                }
                wall->collectOwnedItemIds(owned_ids);
                for (const uint16_t item_id : owned_ids) {
                    setFlag(item_id, BrushSemanticFlag::IsWall);
                    if (wall->findDoorForItem(item_id).has_value()) {
                        setFlag(item_id, BrushSemanticFlag::IsBrushDoor);
                    }
                }
                break;
            }
            case Brushes::BrushType::Table: {
                brush->collectOwnedItemIds(owned_ids);
                for (const uint16_t item_id : owned_ids) {
                    setFlag(item_id, BrushSemanticFlag::IsTable);
                }
                break;
            }
            case Brushes::BrushType::Carpet: {
                brush->collectOwnedItemIds(owned_ids);
                for (const uint16_t item_id : owned_ids) {
                    setFlag(item_id, BrushSemanticFlag::IsCarpet);
                }
                break;
            }
            case Brushes::BrushType::Border: {
                brush->collectOwnedItemIds(owned_ids);
                for (const uint16_t item_id : owned_ids) {
                    setFlag(item_id, BrushSemanticFlag::IsBorder);
                }
                break;
            }
            case Brushes::BrushType::Ground: {
                const auto* ground =
                    Brushes::asBrush<Brushes::GroundBrush>(brush);
                if (!ground) {
                    break;
                }
                for (const auto& rule : ground->getBorderRules()) {
                    markBorderBlockItems(rule.block, mark_border);
                }
                if (const auto& opt = ground->getOptionalBorder()) {
                    markBorderBlockItems(*opt, mark_border);
                }
                break;
            }
            default:
                break;
        }
    }

    if (max_id > 0u) {
        for (uint32_t id = 1u; id <= max_id; ++id) {
            const auto sid = static_cast<uint16_t>(id);
            if (brush_registry->getBorderItemMetadata(sid) != nullptr) {
                setFlag(sid, BrushSemanticFlag::IsBorder);
            }
        }
    }
}

bool matchesSuggestionFilter(
    uint16_t source_id,
    uint16_t target_id,
    Domain::Replace::SuggestionFilterMode mode,
    const Domain::ItemDefinitionStore& item_store,
    const SemanticFlagTable& semantic_flags,
    const Domain::Replace::VisualIndexEntrySnapshot& src_data,
    const Domain::Replace::VisualIndexEntrySnapshot& tgt_data) noexcept {
    using Domain::ItemFlag;
    using Domain::ItemGroup;
    using Domain::ItemTypeEnum;
    using Domain::SlotPosition;
    using Domain::WeaponType;
    using Domain::Replace::SuggestionFilterMode;

    if (mode == SuggestionFilterMode::None || source_id == target_id) {
        return true;
    }

    const Domain::ItemType* src_def = item_store.getItemTypeByServerId(source_id);
    const Domain::ItemType* tgt_def = item_store.getItemTypeByServerId(target_id);
    if (!src_def || !tgt_def) {
        return false;
    }

    const uint8_t src_brush = semantic_flags.getFlags(source_id);
    const uint8_t tgt_brush = semantic_flags.getFlags(target_id);

    // 1. Physical boundaries: ground, wall, door, table, carpet, border
    if (src_def->isGround() != tgt_def->isGround() ||
        hasBrushFlag(src_brush, BrushSemanticFlag::IsWall) !=
            hasBrushFlag(tgt_brush, BrushSemanticFlag::IsWall)) {
        return false;
    }
    const bool src_door = src_def->isDoor() ||
                          src_def->group == ItemGroup::Door ||
                          hasBrushFlag(src_brush, BrushSemanticFlag::IsBrushDoor);
    const bool tgt_door = tgt_def->isDoor() ||
                          tgt_def->group == ItemGroup::Door ||
                          hasBrushFlag(tgt_brush, BrushSemanticFlag::IsBrushDoor);
    if (src_door != tgt_door) {
        return false;
    }
    if (hasBrushFlag(src_brush, BrushSemanticFlag::IsTable) !=
            hasBrushFlag(tgt_brush, BrushSemanticFlag::IsTable) ||
        hasBrushFlag(src_brush, BrushSemanticFlag::IsCarpet) !=
            hasBrushFlag(tgt_brush, BrushSemanticFlag::IsCarpet) ||
        hasBrushFlag(src_brush, BrushSemanticFlag::IsBorder) !=
            hasBrushFlag(tgt_brush, BrushSemanticFlag::IsBorder)) {
        return false;
    }

    // 2. Multi-tile dimensions
    const bool src_multi = src_data.tile_width > 1u || src_data.tile_height > 1u;
    const bool tgt_multi = tgt_data.tile_width > 1u || tgt_data.tile_height > 1u;
    if (mode == SuggestionFilterMode::Exact) {
        if (src_data.tile_width != tgt_data.tile_width ||
            src_data.tile_height != tgt_data.tile_height) {
            return false;
        }
    } else if (src_multi != tgt_multi) {
        return false;
    }

    // 3-5. Light, Animation, Elevation
    if (mode == SuggestionFilterMode::Exact) {
        if (src_data.has_light != tgt_data.has_light ||
            src_data.is_animated != tgt_data.is_animated) {
            return false;
        }
        const bool src_elev =
            src_def->hasFlag(ItemFlag::HasElevation) || src_data.draw_height > 0u;
        const bool tgt_elev =
            tgt_def->hasFlag(ItemFlag::HasElevation) || tgt_data.draw_height > 0u;
        if (src_elev != tgt_elev) {
            return false;
        }
    }

    // 6. Containers & Storage
    const bool src_container = src_def->isContainer() ||
                               src_def->group == ItemGroup::Container ||
                               src_def->item_type == ItemTypeEnum::Container;
    const bool tgt_container = tgt_def->isContainer() ||
                               tgt_def->group == ItemGroup::Container ||
                               tgt_def->item_type == ItemTypeEnum::Container;
    if (src_container != tgt_container) {
        return false;
    }
    if (src_container && mode == SuggestionFilterMode::Exact &&
        src_def->hasSlotPosition(SlotPosition::Backpack) !=
            tgt_def->hasSlotPosition(SlotPosition::Backpack)) {
        return false;
    }

    // 7. Weapons & Combat Gear
    const WeaponType src_weapon = src_def->weapon_type;
    const WeaponType tgt_weapon = tgt_def->weapon_type;
    const bool src_is_weapon =
        src_weapon != WeaponType::None || src_def->group == ItemGroup::Weapon;
    const bool tgt_is_weapon =
        tgt_weapon != WeaponType::None || tgt_def->group == ItemGroup::Weapon;

    const SlotPosition src_slot = src_def->slot_position;
    const SlotPosition tgt_slot = tgt_def->slot_position;
    if (mode == SuggestionFilterMode::Exact) {
        if (src_is_weapon != tgt_is_weapon) {
            return false;
        }
        if (src_weapon != WeaponType::None && tgt_weapon != WeaponType::None &&
            src_weapon != tgt_weapon) {
            return false;
        }
        if ((src_slot & SlotPosition::TwoHand) !=
            (tgt_slot & SlotPosition::TwoHand)) {
            return false;
        }
    } else {
        if (src_is_weapon && !tgt_is_weapon) {
            return false;
        }
        if (src_weapon != WeaponType::None && tgt_weapon != WeaponType::None) {
            const bool src_distance = src_weapon == WeaponType::Distance ||
                                      src_weapon == WeaponType::Ammo;
            const bool tgt_distance = tgt_weapon == WeaponType::Distance ||
                                      tgt_weapon == WeaponType::Ammo;
            if (src_distance != tgt_distance) {
                return false;
            }
        }
    }

    // 8. Equipment Slots
    if (src_slot != SlotPosition::None && tgt_slot != SlotPosition::None) {
        if (mode == SuggestionFilterMode::Exact) {
            constexpr SlotPosition kEquipSlotMask =
                SlotPosition::Head | SlotPosition::Armor | SlotPosition::Legs |
                SlotPosition::Feet | SlotPosition::Ring | SlotPosition::Necklace;
            const SlotPosition src_eq = src_slot & kEquipSlotMask;
            const SlotPosition tgt_eq = tgt_slot & kEquipSlotMask;
            if ((src_eq != SlotPosition::None || tgt_eq != SlotPosition::None) &&
                src_eq != tgt_eq) {
                return false;
            }
        } else {
            constexpr SlotPosition kArmorSlots =
                SlotPosition::Head | SlotPosition::Armor |
                SlotPosition::Legs | SlotPosition::Feet;
            constexpr SlotPosition kJewelrySlots =
                SlotPosition::Ring | SlotPosition::Necklace;
            if ((src_slot & kArmorSlots) != SlotPosition::None &&
                (tgt_slot & kArmorSlots) == SlotPosition::None) {
                return false;
            }
            if ((src_slot & kJewelrySlots) != SlotPosition::None &&
                (tgt_slot & kJewelrySlots) == SlotPosition::None) {
                return false;
            }
        }
    }

    // 9. Runes & Magic Fields
    const bool src_rune = src_def->isRune();
    const bool tgt_rune = tgt_def->isRune();
    if (src_rune != tgt_rune &&
        (mode == SuggestionFilterMode::Exact || src_rune)) {
        return false;
    }
    const bool src_field = src_def->group == ItemGroup::MagicField ||
                           src_def->isMagicField();
    const bool tgt_field = tgt_def->group == ItemGroup::MagicField ||
                           tgt_def->isMagicField();
    if (src_field != tgt_field) {
        return false;
    }

    // 10. 16-bit Semantic Flags & ItemGroup
    const uint16_t src_semantic = extractSemanticBits(*src_def, src_brush);
    const uint16_t tgt_semantic = extractSemanticBits(*tgt_def, tgt_brush);
    if (mode == SuggestionFilterMode::Exact) {
        if (src_semantic != tgt_semantic) {
            return false;
        }
        if (src_def->group != ItemGroup::None &&
            tgt_def->group != ItemGroup::None &&
            src_def->group != tgt_def->group) {
            return false;
        }
        return true;
    }
    return (tgt_semantic & src_semantic) == src_semantic;
}

} // namespace MapEditor::Services::Replace
