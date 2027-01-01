#include "Services/ItemXmlOverrideApplier.h"
#include "Utils/AsciiStringUtils.h"

#include <algorithm>

namespace MapEditor::Services {
namespace {

using Domain::ItemFlag;
using Domain::ItemGroup;
using Domain::ItemTypeEnum;

void setItemXmlFlag(Domain::ItemType &item, ItemFlag flag, bool enabled) noexcept {
  item.flags = enabled ? (item.flags | flag) : (item.flags & ~flag);
}

bool marksLockedDoor(const Domain::ItemType &item) {
  return Utils::containsInsensitive(item.editor_suffix, "locked") ||
         Utils::containsInsensitive(item.description, "it is locked");
}

void mergeXmlStackingOverride(Domain::ItemType &item,
                              const IO::XmlItemFragment &xml) {
  if (xml.is_alwaysontop.has_value()) {
    if (*xml.is_alwaysontop) {
      if (item.hasFlag(ItemFlag::OnTop) || item.always_on_top_order == 3) {
        setItemXmlFlag(item, ItemFlag::AlwaysOnBottom, false);
        setItemXmlFlag(item, ItemFlag::OnTop, true);
        item.always_on_top_order = 3;
      } else {
        setItemXmlFlag(item, ItemFlag::AlwaysOnBottom, true);
        setItemXmlFlag(item, ItemFlag::OnTop, false);
        if (item.always_on_top_order == 0) {
          item.always_on_top_order = 2;
        }
      }
    } else {
      setItemXmlFlag(item, ItemFlag::AlwaysOnBottom, false);
      setItemXmlFlag(item, ItemFlag::OnTop, false);
      item.always_on_top_order = 0;
    }
  }
  if (xml.top_order.has_value()) {
    const int8_t clamped = std::clamp<int8_t>(*xml.top_order, 0, 3);
    item.always_on_top_order = clamped;
    if (clamped == 0) {
      setItemXmlFlag(item, ItemFlag::AlwaysOnBottom, false);
      setItemXmlFlag(item, ItemFlag::OnTop, false);
    } else if (clamped == 3) {
      setItemXmlFlag(item, ItemFlag::AlwaysOnBottom, false);
      setItemXmlFlag(item, ItemFlag::OnTop, true);
    } else {
      setItemXmlFlag(item, ItemFlag::AlwaysOnBottom, true);
      setItemXmlFlag(item, ItemFlag::OnTop, false);
    }
  }
}

void mergeXmlFloorChangeOverride(Domain::ItemType &item,
                                 const IO::XmlItemFragment &xml) {
  const bool has_any_floorchange =
      xml.floor_change.has_value() || xml.floor_change_down.has_value() ||
      xml.floor_change_north.has_value() || xml.floor_change_south.has_value() ||
      xml.floor_change_east.has_value() || xml.floor_change_west.has_value() ||
      xml.floor_change_north_ex.has_value() ||
      xml.floor_change_south_ex.has_value() ||
      xml.floor_change_east_ex.has_value() ||
      xml.floor_change_west_ex.has_value();
  if (has_any_floorchange) {
    // Clear any prior floorchange direction bits before applying XML
    // override so legacy OTB bits never combine into conflicting directions.
    item.floor_change_down = false;
    item.floor_change_north = false;
    item.floor_change_south = false;
    item.floor_change_east = false;
    item.floor_change_west = false;
    item.floor_change_north_ex = false;
    item.floor_change_south_ex = false;
    item.floor_change_east_ex = false;
    item.floor_change_west_ex = false;
    item.flags = item.flags &
                 ~(ItemFlag::FloorChangeDown | ItemFlag::FloorChangeNorth |
                   ItemFlag::FloorChangeEast | ItemFlag::FloorChangeSouth |
                   ItemFlag::FloorChangeWest);
  }
  if (xml.floor_change.has_value()) {
    item.floor_change = *xml.floor_change;
    setItemXmlFlag(item, ItemFlag::FloorChange, item.floor_change);
  }
  if (xml.floor_change_down.has_value()) item.floor_change_down = *xml.floor_change_down;
  if (xml.floor_change_north.has_value()) item.floor_change_north = *xml.floor_change_north;
  if (xml.floor_change_south.has_value()) item.floor_change_south = *xml.floor_change_south;
  if (xml.floor_change_east.has_value()) item.floor_change_east = *xml.floor_change_east;
  if (xml.floor_change_west.has_value()) item.floor_change_west = *xml.floor_change_west;
  if (xml.floor_change_north_ex.has_value()) item.floor_change_north_ex = *xml.floor_change_north_ex;
  if (xml.floor_change_south_ex.has_value()) item.floor_change_south_ex = *xml.floor_change_south_ex;
  if (xml.floor_change_east_ex.has_value()) item.floor_change_east_ex = *xml.floor_change_east_ex;
  if (xml.floor_change_west_ex.has_value()) item.floor_change_west_ex = *xml.floor_change_west_ex;
}

[[nodiscard]] Domain::SpecialItemType mapSpecialItemType(
    IO::XmlSpecialItemType special) noexcept {
  switch (special) {
    case IO::XmlSpecialItemType::None: return Domain::SpecialItemType::None;
    case IO::XmlSpecialItemType::RewardChest:
      return Domain::SpecialItemType::RewardChest;
    case IO::XmlSpecialItemType::Carpet: return Domain::SpecialItemType::Carpet;
    case IO::XmlSpecialItemType::Ladder: return Domain::SpecialItemType::Ladder;
    case IO::XmlSpecialItemType::Dummy: return Domain::SpecialItemType::Dummy;
    case IO::XmlSpecialItemType::MagicShieldPotion:
      return Domain::SpecialItemType::MagicShieldPotion;
  }
  return Domain::SpecialItemType::None;
}

void applyIdentityAndClassification(Domain::ItemType &item,
                                    const IO::XmlItemFragment &xml) {
  if (xml.client_id.has_value()) {
    item.client_id = *xml.client_id;
  }
  if (xml.item_type.has_value()) {
    item.item_type = *xml.item_type;
    if (*xml.item_type == ItemTypeEnum::Container) {
      item.group = ItemGroup::Container;
    }
  }
  if (xml.special_item_type.has_value()) {
    item.special_item_type = mapSpecialItemType(*xml.special_item_type);
    if (*xml.special_item_type == IO::XmlSpecialItemType::RewardChest) {
      item.group = ItemGroup::Container;
    }
  }
  if (xml.group.has_value()) {
    item.group = *xml.group;
  }
  if (xml.name.has_value()) {
    item.name = *xml.name;
  }
  if (xml.article.has_value()) {
    item.article = *xml.article;
  }
  if (xml.description.has_value()) {
    item.description = *xml.description;
  }
  if (xml.editor_suffix.has_value()) {
    item.editor_suffix = *xml.editor_suffix;
  }
  if (xml.fluid_source.has_value()) {
    item.fluid_source = *xml.fluid_source;
  }
}

void applyStatsAndText(Domain::ItemType &item,
                       const IO::XmlItemFragment &xml) {
  if (xml.weight.has_value()) item.weight = *xml.weight;
  if (xml.armor.has_value()) item.armor = *xml.armor;
  if (xml.defense.has_value()) item.defense = *xml.defense;
  if (xml.attack.has_value()) item.attack = *xml.attack;
  if (xml.shootRange.has_value()) item.shootRange = *xml.shootRange;
  if (xml.ammoType.has_value()) item.ammoType = *xml.ammoType;
  if (xml.volume.has_value()) item.volume = *xml.volume;
  if (xml.rotateTo.has_value()) {
    // Never force ItemFlag::Rotatable from XML rotateTo (matches reference servers).
    item.rotateTo = *xml.rotateTo;
  }
  if (xml.can_write_text.has_value()) {
    const bool writable = *xml.can_write_text;
    setItemXmlFlag(item, ItemFlag::CanWriteText, writable);
    setItemXmlFlag(item, ItemFlag::CanReadText, writable);
  }
  if (xml.can_read_text.has_value()) {
    setItemXmlFlag(item, ItemFlag::CanReadText, *xml.can_read_text);
  }
  if (xml.maxTextLen.has_value()) item.maxTextLen = *xml.maxTextLen;
  if (xml.write_once_item_id.has_value()) {
    item.write_once_item_id = *xml.write_once_item_id;
  }
  if (xml.allow_dist_read.has_value()) {
    setItemXmlFlag(item, ItemFlag::AllowDistRead, *xml.allow_dist_read);
  }
}

void applyLightDecayAndEquipment(Domain::ItemType &item,
                                 const IO::XmlItemFragment &xml) {
  if (xml.light_level.has_value()) item.light_level = *xml.light_level;
  if (xml.light_color.has_value()) item.light_color = *xml.light_color;
  if (xml.speed_bonus.has_value()) item.speed_bonus = *xml.speed_bonus;
  if (xml.charges.has_value()) item.charges = *xml.charges;
  if (xml.extra_chargeable.has_value()) {
    item.extra_chargeable = *xml.extra_chargeable;
  }
  if (xml.classification.has_value()) item.classification = *xml.classification;
  if (xml.decayTo.has_value()) {
    if (*xml.decayTo < 0) {
      item.decayTo = 0;
      item.decay_target_known = false;
      setItemXmlFlag(item, ItemFlag::Decays, false);
    } else {
      item.decayTo = static_cast<uint16_t>(*xml.decayTo);
      item.decay_target_known = true;
      if (!item.hasFlag(ItemFlag::CanNotDecay)) {
        setItemXmlFlag(item, ItemFlag::Decays, true);
      }
    }
  }
  if (xml.decayDuration.has_value()) item.decayDuration = *xml.decayDuration;
  if (xml.stopDuration.has_value()) item.stopDuration = *xml.stopDuration;
  if (xml.transform_de_equip_to.has_value()) {
    item.transform_de_equip_to = *xml.transform_de_equip_to;
  }
  if (xml.minimap_color.has_value()) item.minimap_color = *xml.minimap_color;
  if (xml.slot_position.has_value()) item.slot_position = *xml.slot_position;
  if (xml.weapon_type.has_value()) item.weapon_type = *xml.weapon_type;
}

void applyBehaviorFlags(Domain::ItemType &item,
                        const IO::XmlItemFragment &xml,
                        bool allow_pickupable_aliases_pickupable) {
  if (xml.is_moveable.has_value()) {
    setItemXmlFlag(item, ItemFlag::Moveable, *xml.is_moveable);
  }
  if (xml.is_pickupable.has_value()) {
    setItemXmlFlag(item, ItemFlag::Pickupable, *xml.is_pickupable);
  }
  if (xml.allow_pickupable.has_value()) {
    setItemXmlFlag(item, ItemFlag::AllowPickupable, *xml.allow_pickupable);
    if (allow_pickupable_aliases_pickupable) {
      setItemXmlFlag(item, ItemFlag::Pickupable, *xml.allow_pickupable);
    }
  }
  if (xml.is_unpassable.has_value()) {
    setItemXmlFlag(item, ItemFlag::Unpassable, *xml.is_unpassable);
  }
  if (xml.blocks_projectile.has_value()) {
    setItemXmlFlag(item, ItemFlag::BlockMissiles, *xml.blocks_projectile);
  }
  if (xml.blocks_pathfinder.has_value()) {
    setItemXmlFlag(item, ItemFlag::BlockPathfinder, *xml.blocks_pathfinder);
  }
  // Note: XML walkstack controls creature stacking, not DAT/OTB BlockPathfinder.
  mergeXmlStackingOverride(item, xml);
  if (xml.force_use.has_value()) {
    setItemXmlFlag(item, ItemFlag::ForceUse, *xml.force_use);
  }
  if (xml.useable.has_value()) {
    setItemXmlFlag(item, ItemFlag::Useable, *xml.useable);
  }
  if (xml.full_tile.has_value()) {
    setItemXmlFlag(item, ItemFlag::FullTile, *xml.full_tile);
  }
  if (xml.is_wrappable.has_value()) {
    setItemXmlFlag(item, ItemFlag::Wrappable, *xml.is_wrappable);
  }
  if (xml.wrapable_to.has_value() && *xml.wrapable_to > 0u) {
    setItemXmlFlag(item, ItemFlag::Wrappable, true);
  }
  if (xml.unwrapable_to.has_value() && *xml.unwrapable_to > 0u) {
    setItemXmlFlag(item, ItemFlag::Unwrappable, true);
  }
  if (xml.is_dual_wielding.has_value()) {
    setItemXmlFlag(item, ItemFlag::DualWielding, *xml.is_dual_wielding);
  }
  mergeXmlFloorChangeOverride(item, xml);
  if (xml.is_corpse.has_value()) {
    setItemXmlFlag(item, ItemFlag::Corpse, *xml.is_corpse);
  }
}

} // namespace

void ItemXmlOverrideApplier::apply(Domain::ItemType &item,
                                   const IO::XmlItemFragment &xml,
                                   bool allow_pickupable_aliases_pickupable) {
  applyIdentityAndClassification(item, xml);
  applyStatsAndText(item, xml);
  applyLightDecayAndEquipment(item, xml);
  applyBehaviorFlags(item, xml, allow_pickupable_aliases_pickupable);
  if (marksLockedDoor(item)) {
    item.locked_door = true;
  }
}

} // namespace MapEditor::Services
