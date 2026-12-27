#include "ItemDefinitionResolver.h"
#include "IO/Readers/DatReaderBase.h"
#include "Utils/AsciiStringUtils.h"

#include <algorithm>
#include <format>
#include <unordered_map>

namespace MapEditor::Services {
namespace {

using Domain::ItemFlag;
using Domain::ItemGroup;
using Domain::ItemTypeEnum;

void enableFlag(Domain::ItemType &item, ItemFlag flag, bool enabled) {
  if (!enabled) return;
  item.flags = item.flags | flag;
}

void setFlag(Domain::ItemType &item, ItemFlag flag, bool enabled) {
  item.flags = enabled ? (item.flags | flag) : (item.flags & ~flag);
}

bool marksLockedDoor(const Domain::ItemType &item) {
  return Utils::containsInsensitive(item.editor_suffix, "locked") ||
         Utils::containsInsensitive(item.description, "it is locked");
}

[[nodiscard]] Domain::SlotPosition mapDatClothSlot(uint16_t cloth_slot) noexcept {
  using Domain::SlotPosition;
  switch (cloth_slot) {
    case 0u: return SlotPosition::TwoHand;
    case 1u: return SlotPosition::Head;
    case 2u: return SlotPosition::Necklace;
    case 3u: return SlotPosition::Backpack;
    case 4u: return SlotPosition::Armor;
    case 5u: return SlotPosition::Right;
    case 6u: return SlotPosition::Left;
    case 7u: return SlotPosition::Legs;
    case 8u: return SlotPosition::Feet;
    case 9u: return SlotPosition::Ring;
    case 10u: return SlotPosition::Ammo;
    default: return SlotPosition::None;
  }
}

ItemGroup datGroup(const IO::ClientItem &dat) {
  if (dat.is_ground) {
    return ItemGroup::Ground;
  }
  if (dat.is_podium) {
    return ItemGroup::Podium;
  }
  if (dat.is_container) {
    return ItemGroup::Container;
  }
  if (dat.is_fluid_container) {
    return ItemGroup::Fluid;
  }
  if (dat.is_fluid) {
    return ItemGroup::Splash;
  }
  return ItemGroup::None;
}

void mergeXmlStackingOverride(Domain::ItemType &item,
                              const IO::XmlItemFragment &xml) {
  if (xml.is_alwaysontop.has_value()) {
    if (xml.is_alwaysontop.value()) {
      if (item.hasFlag(ItemFlag::OnTop) || item.always_on_top_order == 3) {
        setFlag(item, ItemFlag::AlwaysOnBottom, false);
        setFlag(item, ItemFlag::OnTop, true);
        item.always_on_top_order = 3;
      } else {
        setFlag(item, ItemFlag::AlwaysOnBottom, true);
        setFlag(item, ItemFlag::OnTop, false);
        if (item.always_on_top_order == 0) {
          item.always_on_top_order = 2;
        }
      }
    } else {
      setFlag(item, ItemFlag::AlwaysOnBottom, false);
      setFlag(item, ItemFlag::OnTop, false);
      item.always_on_top_order = 0;
    }
  }
  if (xml.top_order.has_value()) {
    const int8_t clamped = std::clamp<int8_t>(xml.top_order.value(), 0, 3);
    item.always_on_top_order = clamped;
    if (clamped == 0) {
      setFlag(item, ItemFlag::AlwaysOnBottom, false);
      setFlag(item, ItemFlag::OnTop, false);
    } else if (clamped == 3) {
      setFlag(item, ItemFlag::AlwaysOnBottom, false);
      setFlag(item, ItemFlag::OnTop, true);
    } else {
      setFlag(item, ItemFlag::AlwaysOnBottom, true);
      setFlag(item, ItemFlag::OnTop, false);
    }
  }
}

void mergeXmlFloorChangeOverride(Domain::ItemType &item,
                                 const IO::XmlItemFragment &xml) {
  if (xml.floor_change.has_value()) {
    item.floor_change = xml.floor_change.value();
    setFlag(item, ItemFlag::FloorChange, item.floor_change);
  }
  if (xml.floor_change_down.has_value()) item.floor_change_down = xml.floor_change_down.value();
  if (xml.floor_change_north.has_value()) item.floor_change_north = xml.floor_change_north.value();
  if (xml.floor_change_south.has_value()) item.floor_change_south = xml.floor_change_south.value();
  if (xml.floor_change_east.has_value()) item.floor_change_east = xml.floor_change_east.value();
  if (xml.floor_change_west.has_value()) item.floor_change_west = xml.floor_change_west.value();
  if (xml.floor_change_north_ex.has_value()) item.floor_change_north_ex = xml.floor_change_north_ex.value();
  if (xml.floor_change_south_ex.has_value()) item.floor_change_south_ex = xml.floor_change_south_ex.value();
  if (xml.floor_change_east_ex.has_value()) item.floor_change_east_ex = xml.floor_change_east_ex.value();
  if (xml.floor_change_west_ex.has_value()) item.floor_change_west_ex = xml.floor_change_west_ex.value();
}

} // namespace

std::vector<Domain::ItemType> ItemDefinitionResolver::resolve(
    Domain::ItemDataSource source,
    const std::vector<IO::ServerItemFragment> &server_items,
    const IO::DatResult &dat_result) {
  std::unordered_map<uint32_t, const IO::ClientItem *> dat_by_client_id;
  dat_by_client_id.reserve(dat_result.items.size());
  for (const auto &dat : dat_result.items) {
    dat_by_client_id[dat.id] = &dat;
  }

  std::vector<Domain::ItemType> resolved;

  if (source == Domain::ItemDataSource::DAT ||
      source == Domain::ItemDataSource::Protobuf) {
    resolved.reserve(dat_result.items.size());
    for (const auto &dat : dat_result.items) {
      resolved.push_back(createDatOnlyItem(dat));
    }
    normalizeResolvedItemTypes(resolved);
    return resolved;
  }

  resolved.reserve(server_items.size());
  for (const auto &server_item : server_items) {
    Domain::ItemType item;
    
    // 1. Server Metadata Precedence (OTB/SRV)
    item.server_id = server_item.server_id;
    item.client_id = server_item.client_id;
    item.group = server_item.group;
    item.name = server_item.name;
    item.description = server_item.description;
    item.speed = server_item.speed;
    item.light_level = server_item.light_level;
    item.light_color = server_item.light_color;
    item.always_on_top_order = server_item.top_order;
    item.wareId = server_item.wareId;
    item.maxTextLen = server_item.maxTextLen;
    item.disguise_target = server_item.disguise_target;
    item.volume = server_item.volume;
    item.weight = server_item.weight;
    item.attack = server_item.attack;
    item.defense = server_item.defense;
    item.armor = server_item.armor;
    item.charges = server_item.charges;
    item.classification = server_item.classification;
    item.rotateTo = server_item.rotateTo;
    item.minimap_color = server_item.minimap_color;
    
    // Copy flags (derive CanWriteText from OTB Writeable group before XML overrides)
    item.flags = server_item.flags;
    if (server_item.group == ItemGroup::Writeable) {
      enableFlag(item, ItemFlag::CanWriteText, true);
    }
    
    // Translate some SRV/OTB types if they have explicit groups/types
    if (server_item.item_type != ItemTypeEnum::None) {
        item.item_type = server_item.item_type;
    } else {
        if (server_item.group == ItemGroup::Container) item.item_type = ItemTypeEnum::Container;
        else if (server_item.group == ItemGroup::Door) item.item_type = ItemTypeEnum::Door;
        else if (server_item.group == ItemGroup::Teleport) item.item_type = ItemTypeEnum::Teleport;
        else if (server_item.group == ItemGroup::MagicField) item.item_type = ItemTypeEnum::MagicField;
        else if (server_item.group == ItemGroup::Key) item.item_type = ItemTypeEnum::Key;
        else if (server_item.group == ItemGroup::Podium) item.item_type = ItemTypeEnum::Podium;
    }

    // 2. DAT Visuals Precedence
    // Resolver picks one final client id before DAT lookup
    const auto dat_it = dat_by_client_id.find(item.client_id);
    if (dat_it != dat_by_client_id.end()) {
      applyDatFragment(item, *dat_it->second, false);
    }
    
    normalizeResolvedItemType(item);
    resolved.push_back(std::move(item));
  }

  return resolved;
}

void ItemDefinitionResolver::normalizeResolvedItemTypes(
    std::vector<Domain::ItemType> &items) {
  for (auto &item : items) {
    normalizeResolvedItemType(item);
  }
}

Domain::ItemType
ItemDefinitionResolver::createDatOnlyItem(const IO::ClientItem &dat) {
  Domain::ItemType item;
  item.server_id = dat.id;
  item.client_id = dat.id;
  item.name = dat.name.empty() ? std::format("Item {}", dat.id) : dat.name;
  if (!dat.description.empty()) {
    item.description = dat.description;
  }
  applyDatFragment(item, dat, true);
  normalizeResolvedItemType(item);
  return item;
}

void ItemDefinitionResolver::applyDatFragment(Domain::ItemType &item,
                                              const IO::ClientItem &dat,
                                              bool datOwnsClassification) {
  // Visual dimensions
  item.width = dat.width;
  item.height = dat.height;
  item.layers = dat.layers;
  item.pattern_x = dat.pattern_x;
  item.pattern_y = dat.pattern_y;
  item.pattern_z = dat.pattern_z;
  item.frames = dat.frames;
  item.sprite_ids = dat.sprite_ids;

  // Frame groups
  item.idle_sprite_ids = dat.idle_sprite_ids;
  item.walk_sprite_ids = dat.walk_sprite_ids;
  item.idle_frames = dat.idle_frames;
  item.walk_frames = dat.walk_frames;
  item.has_frame_groups = dat.has_frame_groups;

  // Classification
  const ItemGroup group_from_dat = datGroup(dat);
  if (datOwnsClassification) {
    item.group = group_from_dat;
  }

  // Speed
  if (dat.is_ground && dat.ground_speed > 0 &&
      (datOwnsClassification || item.speed == 0)) {
    item.speed = dat.ground_speed;
  }
  item.ground_speed = static_cast<uint8_t>(
      std::min<uint16_t>(dat.ground_speed, uint16_t{255}));

  // Light
  if (dat.has_light && (datOwnsClassification || item.light_level == 0)) {
    item.light_level = static_cast<uint8_t>(
        std::min<uint16_t>(dat.light_level, uint16_t{255}));
    item.light_color = static_cast<uint8_t>(
        std::min<uint16_t>(dat.light_color, uint16_t{255}));
  }

  // Offset
  item.draw_offset_x = dat.offset_x;
  item.draw_offset_y = dat.offset_y;
  
  // Elevation
  item.elevation = dat.elevation;

  // Minimap
  if (dat.has_minimap_color && (datOwnsClassification || item.minimap_color == 0)) {
    item.minimap_color = dat.minimap_color;
  }

  // Visual animation details
  item.animate_always = dat.animate_always;
  item.has_animation_data = dat.has_animation_data;
  item.animation_mode = dat.animation_mode;
  item.loop_count = dat.loop_count;
  item.start_frame = dat.start_frame;
  item.frame_durations = dat.frame_durations;
  item.total_duration = dat.total_duration;
  
  // Stacking order (AlwaysOnTopOrder):
  //   1 = GroundBorder / clip, 2 = OnBottom / bottom, 3 = OnTop / top
  if (item.always_on_top_order == 0) {
    if (dat.is_ground_border) {
      item.always_on_top_order = 1;
    } else if (dat.is_on_bottom) {
      item.always_on_top_order = 2;
    } else if (dat.is_on_top) {
      item.always_on_top_order = 3;
    }
  }

  // Final visual/gameplay flags from DAT OR'ed into final flags
  enableFlag(item, ItemFlag::Unpassable, dat.is_unpassable);
  enableFlag(item, ItemFlag::BlockMissiles, dat.blocks_missiles);
  enableFlag(item, ItemFlag::BlockPathfinder, dat.blocks_pathfinder);
  enableFlag(item, ItemFlag::Pickupable, dat.is_pickupable);
  enableFlag(item, ItemFlag::Stackable, dat.is_stackable);
  enableFlag(item, ItemFlag::Useable, dat.is_useable || dat.usable);
  enableFlag(item, ItemFlag::CanReadText, dat.is_writable || dat.writable_once);
  enableFlag(item, ItemFlag::CanWriteText, dat.is_writable);
  enableFlag(item, ItemFlag::WriteOnce, dat.writable_once);
  enableFlag(item, ItemFlag::IsHangable, dat.is_hangable);
  enableFlag(item, ItemFlag::HookEast, dat.is_horizontal);
  enableFlag(item, ItemFlag::HookSouth, dat.is_vertical);
  enableFlag(item, ItemFlag::Rotatable, dat.is_rotatable);
  enableFlag(item, ItemFlag::HasElevation, dat.has_elevation && dat.elevation > 0);
  enableFlag(item, ItemFlag::IgnoreLook, dat.ignore_look);
  enableFlag(item, ItemFlag::FullTile, dat.full_ground);
  enableFlag(item, ItemFlag::Animation,
          dat.animate_always || dat.has_animation_data || dat.frames > 1);
  enableFlag(item, ItemFlag::ClientCharges, dat.has_charges);
  enableFlag(item, ItemFlag::ForceUse, dat.force_use);
  
  // Custom DAT flags
  enableFlag(item, ItemFlag::AlwaysOnBottom, dat.is_on_bottom);
  enableFlag(item, ItemFlag::OnTop, dat.is_on_top);
  enableFlag(item, ItemFlag::DontHide, dat.dont_hide);
  enableFlag(item, ItemFlag::Translucent, dat.is_translucent);
  enableFlag(item, ItemFlag::LyingObject, dat.is_lying_object);
  enableFlag(item, ItemFlag::NoMoveAnimation, dat.no_move_animation);
  enableFlag(item, ItemFlag::Wrappable, dat.wrappable);
  enableFlag(item, ItemFlag::Unwrappable, dat.unwrappable);
  enableFlag(item, ItemFlag::TopEffect, dat.top_effect);
  enableFlag(item, ItemFlag::Cloth, dat.is_cloth);
  enableFlag(item, ItemFlag::MarketItem, dat.has_market_data);
  enableFlag(item, ItemFlag::LensHelp, dat.lens_help > 0);

  if (dat.market_category > 0u &&
      (datOwnsClassification || item.market_category == 0u)) {
    item.market_category = static_cast<uint8_t>(
        std::min<uint16_t>(dat.market_category, uint16_t{255u}));
  }
  if (!dat.market_name.empty() &&
      (datOwnsClassification || item.market_name.empty())) {
    item.market_name = dat.market_name;
  }

  if ((dat.is_writable || dat.writable_once) && item.maxTextLen == 0) {
    item.maxTextLen = dat.max_text_length;
  }
  if (dat.classification > 0 &&
      (datOwnsClassification || item.classification == 0)) {
    item.classification = dat.classification;
  }
  if (dat.floor_change) {
    enableFlag(item, ItemFlag::FloorChange, true);
  }
  if (dat.is_podium && item.item_type == ItemTypeEnum::None) {
    item.item_type = ItemTypeEnum::Podium;
  }
  if (dat.weapon_type.has_value() &&
      *dat.weapon_type != Domain::WeaponType::None &&
      item.weapon_type == Domain::WeaponType::None) {
    item.weapon_type = *dat.weapon_type;
  }
  if (dat.is_ammo) {
    if (item.weapon_type == Domain::WeaponType::None) {
      item.weapon_type = Domain::WeaponType::Ammo;
    }
    if (item.group == ItemGroup::None) {
      item.group = ItemGroup::Ammunition;
    }
  }
  if (dat.is_corpse.value_or(false)) {
    enableFlag(item, ItemFlag::Corpse, true);
  }
  if (dat.is_cloth && item.slot_position == Domain::SlotPosition::None) {
    item.slot_position = mapDatClothSlot(dat.cloth_slot);
  }
  if (dat.decays && !item.hasFlag(ItemFlag::CanNotDecay)) {
    enableFlag(item, ItemFlag::Decays, true);
  }

  // Handle moveability in DatOnly (where no OTB metadata exists)
  if (datOwnsClassification) {
    enableFlag(item, ItemFlag::Moveable, !dat.is_unmoveable);
  }
}

void ItemDefinitionResolver::mergeXmlOverride(Domain::ItemType &item, const IO::XmlItemFragment &xml) {
    if (xml.client_id.has_value()) {
        item.client_id = xml.client_id.value();
    }
    if (xml.group.has_value()) {
        item.group = xml.group.value();
    }
    if (xml.item_type.has_value()) {
        item.item_type = xml.item_type.value();
    }
    if (xml.name.has_value()) {
        item.name = xml.name.value();
    }
    if (xml.article.has_value()) {
        item.article = xml.article.value();
    }
    if (xml.description.has_value()) {
        item.description = xml.description.value();
    }
    if (xml.editor_suffix.has_value()) {
        item.editor_suffix = xml.editor_suffix.value();
    }
    if (xml.weight.has_value()) {
        item.weight = xml.weight.value();
    }
    if (xml.armor.has_value()) {
        item.armor = xml.armor.value();
    }
    if (xml.defense.has_value()) {
        item.defense = xml.defense.value();
    }
    if (xml.attack.has_value()) {
        item.attack = xml.attack.value();
    }
    if (xml.shootRange.has_value()) {
        item.shootRange = xml.shootRange.value();
    }
    if (xml.ammoType.has_value()) {
        item.ammoType = xml.ammoType.value();
    }
    if (xml.volume.has_value()) {
        item.volume = xml.volume.value();
    }
    if (xml.rotateTo.has_value()) {
        item.rotateTo = xml.rotateTo.value();
        setFlag(item, ItemFlag::Rotatable, item.rotateTo != 0);
    }
    if (xml.can_read_text.has_value()) {
        setFlag(item, ItemFlag::CanReadText, xml.can_read_text.value());
    }
    if (xml.can_write_text.has_value()) {
        setFlag(item, ItemFlag::CanWriteText, xml.can_write_text.value());
    }
    if (xml.maxTextLen.has_value()) {
        item.maxTextLen = xml.maxTextLen.value();
        if (item.maxTextLen != 0) {
            setFlag(item, ItemFlag::CanReadText, true);
        } else if (!xml.can_read_text.has_value()) {
            setFlag(item, ItemFlag::CanReadText, false);
        }
    }
    if (xml.allow_dist_read.has_value()) {
        setFlag(item, ItemFlag::AllowDistRead, xml.allow_dist_read.value());
    }
    if (xml.light_level.has_value()) {
        item.light_level = xml.light_level.value();
    }
    if (xml.light_color.has_value()) {
        item.light_color = xml.light_color.value();
    }
    if (xml.speed.has_value()) {
        item.speed = xml.speed.value();
    }
    if (xml.charges.has_value()) {
        item.charges = xml.charges.value();
    }
    if (xml.extra_chargeable.has_value()) {
        item.extra_chargeable = xml.extra_chargeable.value();
    }
    if (xml.classification.has_value()) {
        item.classification = xml.classification.value();
    }
    if (xml.decayTo.has_value()) {
        if (xml.decayTo.value() < 0) {
            item.decayTo = 0;
            item.decay_target_known = false;
            setFlag(item, ItemFlag::Decays, false);
        } else {
            item.decayTo = static_cast<uint16_t>(xml.decayTo.value());
            item.decay_target_known = true;
            if (!item.hasFlag(ItemFlag::CanNotDecay)) {
                setFlag(item, ItemFlag::Decays, true);
            }
        }
    }
    if (xml.decayDuration.has_value()) {
        item.decayDuration = xml.decayDuration.value();
    }
    if (xml.stopDuration.has_value()) {
        item.stopDuration = xml.stopDuration.value();
    }
    if (xml.minimap_color.has_value()) {
        item.minimap_color = xml.minimap_color.value();
    }
    if (xml.is_pickupable.has_value()) {
        setFlag(item, ItemFlag::Pickupable, xml.is_pickupable.value());
    }
    if (xml.is_unpassable.has_value()) {
        setFlag(item, ItemFlag::Unpassable, xml.is_unpassable.value());
    }
    if (xml.blocks_projectile.has_value()) {
        setFlag(item, ItemFlag::BlockMissiles, xml.blocks_projectile.value());
    }
    // Note: XML walkstack controls creature stacking, not DAT/OTB BlockPathfinder.
    // Preserve the resolved BlockPathfinder flag here.
    mergeXmlStackingOverride(item, xml);
    if (xml.force_use.has_value()) {
        setFlag(item, ItemFlag::ForceUse, xml.force_use.value());
    }
    if (xml.useable.has_value()) {
        setFlag(item, ItemFlag::Useable, xml.useable.value());
    }
    if (xml.full_tile.has_value()) {
        setFlag(item, ItemFlag::FullTile, xml.full_tile.value());
    }
    mergeXmlFloorChangeOverride(item, xml);
    
    if (xml.slot_position.has_value()) {
        item.slot_position = xml.slot_position.value();
    }
    if (xml.weapon_type.has_value()) {
        item.weapon_type = xml.weapon_type.value();
    }
    if (xml.is_corpse.has_value()) {
        setFlag(item, ItemFlag::Corpse, xml.is_corpse.value());
    }
    if (marksLockedDoor(item)) {
        item.locked_door = true;
    }
    item.xml_loaded = true;
}

void ItemDefinitionResolver::normalizeResolvedItemType(Domain::ItemType &item) {
  // Translate groups to classification types if not overridden
  if (item.item_type == ItemTypeEnum::None) {
    if (item.group == ItemGroup::Container) {
      item.item_type = ItemTypeEnum::Container;
    } else if (item.group == ItemGroup::Door) {
      item.item_type = ItemTypeEnum::Door;
    } else if (item.group == ItemGroup::Teleport) {
      item.item_type = ItemTypeEnum::Teleport;
    } else if (item.group == ItemGroup::MagicField) {
      item.item_type = ItemTypeEnum::MagicField;
    } else if (item.group == ItemGroup::Key) {
      item.item_type = ItemTypeEnum::Key;
    } else if (item.group == ItemGroup::Podium) {
      item.item_type = ItemTypeEnum::Podium;
    }
  }

  // Enforce strictly disjoint AlwaysOnBottom (orders 1..2) vs OnTop (order 3)
  // across OTB+DAT, SRV+DAT, DAT-only, and Protobuf-only pipelines.
  item.always_on_top_order =
      std::clamp<int8_t>(item.always_on_top_order, 0, 3);
  if (item.always_on_top_order == 3 ||
      (item.always_on_top_order == 0 && item.hasFlag(ItemFlag::OnTop))) {
    item.flags = (item.flags | ItemFlag::OnTop) & ~ItemFlag::AlwaysOnBottom;
    item.always_on_top_order = 3;
  } else if (item.always_on_top_order == 1 || item.always_on_top_order == 2) {
    item.flags = (item.flags | ItemFlag::AlwaysOnBottom) & ~ItemFlag::OnTop;
  } else if (item.hasFlag(ItemFlag::AlwaysOnBottom)) {
    item.flags = (item.flags | ItemFlag::AlwaysOnBottom) & ~ItemFlag::OnTop;
    item.always_on_top_order = 2;
  }

  // Ensure logical dependencies are set correctly
  if (item.elevation > 0) {
    item.flags = item.flags | ItemFlag::HasElevation;
  }
  if (item.maxTextLen > 0) {
    item.flags = item.flags | ItemFlag::CanReadText;
  }
  if (item.rotateTo != 0) {
    item.flags = item.flags | ItemFlag::Rotatable;
  }
  
  // Bidirectional sync between ItemFlag::FloorChange* bits and bool fields
  if (item.hasFlag(ItemFlag::FloorChangeDown)) item.floor_change_down = true;
  if (item.hasFlag(ItemFlag::FloorChangeNorth)) item.floor_change_north = true;
  if (item.hasFlag(ItemFlag::FloorChangeEast)) item.floor_change_east = true;
  if (item.hasFlag(ItemFlag::FloorChangeSouth)) item.floor_change_south = true;
  if (item.hasFlag(ItemFlag::FloorChangeWest)) item.floor_change_west = true;

  if (item.floor_change_down) item.flags = item.flags | ItemFlag::FloorChangeDown;
  if (item.floor_change_north) item.flags = item.flags | ItemFlag::FloorChangeNorth;
  if (item.floor_change_east) item.flags = item.flags | ItemFlag::FloorChangeEast;
  if (item.floor_change_south) item.flags = item.flags | ItemFlag::FloorChangeSouth;
  if (item.floor_change_west) item.flags = item.flags | ItemFlag::FloorChangeWest;

  // Floor change flag consistency
  if (item.floor_change || item.floor_change_down || item.floor_change_north ||
      item.floor_change_south || item.floor_change_east || item.floor_change_west ||
      item.floor_change_north_ex || item.floor_change_south_ex ||
      item.floor_change_east_ex || item.floor_change_west_ex ||
      item.hasFlag(ItemFlag::FloorChange)) {
      item.floor_change = true;
      item.flags = item.flags | ItemFlag::FloorChange;
  }
}

} // namespace MapEditor::Services
