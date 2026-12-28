#include "ItemDefinitionResolver.h"
#include "IO/Readers/DatReaderBase.h"
#include "Services/ItemXmlOverrideApplier.h"

#include <algorithm>
#include <format>
#include <unordered_map>

namespace MapEditor::Services {
namespace {

using Domain::ItemDefPrecedence;
using Domain::ItemFlag;
using Domain::ItemGroup;
using Domain::ItemTypeEnum;

void enableFlag(Domain::ItemType &item, ItemFlag flag, bool enabled) noexcept {
  if (!enabled) return;
  item.flags = item.flags | flag;
}

void setFlag(Domain::ItemType &item, ItemFlag flag, bool enabled) noexcept {
  item.flags = enabled ? (item.flags | flag) : (item.flags & ~flag);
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
    case 11u: return SlotPosition::StoreInbox;
    case 12u: return SlotPosition::Purse;
    default: return SlotPosition::None;
  }
}

// Tie-break order matching Canary/Crystal loadFromProtobuf:
// container > bank (ground) > liquidcontainer (fluid) > liquidpool (splash).
[[nodiscard]] ItemGroup datGroup(const IO::DatItemFragment &dat) noexcept {
  if (dat.is_container) {
    return ItemGroup::Container;
  }
  if (dat.is_ground) {
    return ItemGroup::Ground;
  }
  if (dat.is_fluid_container) {
    return ItemGroup::Fluid;
  }
  if (dat.is_fluid) {
    return ItemGroup::Splash;
  }
  if (dat.is_podium) {
    return ItemGroup::Podium;
  }
  return ItemGroup::None;
}

} // namespace

ItemDefPrecedence ItemDefinitionResolver::precedenceForSource(
    Domain::ItemDataSource source) noexcept {
  switch (source) {
    case Domain::ItemDataSource::OTB: return ItemDefPrecedence::TfsOtb;
    case Domain::ItemDataSource::Protobuf: return ItemDefPrecedence::CanaryProtobuf;
    case Domain::ItemDataSource::SRV: return ItemDefPrecedence::Srv;
    case Domain::ItemDataSource::DAT: return ItemDefPrecedence::DatOnly;
  }
  return ItemDefPrecedence::TfsOtb;
}

std::vector<Domain::ItemType> ItemDefinitionResolver::resolve(
    Domain::ItemDataSource source,
    const std::vector<IO::ServerItemFragment> &server_items,
    const IO::DatResult &dat_result) {
  return resolve(precedenceForSource(source), server_items, dat_result);
}

std::vector<Domain::ItemType> ItemDefinitionResolver::resolve(
    ItemDefPrecedence precedence,
    const std::vector<IO::ServerItemFragment> &server_items,
    const IO::DatResult &dat_result) {
  std::vector<Domain::ItemType> resolved;

  if (precedence == ItemDefPrecedence::CanaryProtobuf ||
      precedence == ItemDefPrecedence::DatOnly) {
    resolved.reserve(dat_result.items.size());
    for (const auto &dat : dat_result.items) {
      resolved.push_back(createDatOwnedItem(dat, precedence));
    }
    normalizeResolvedItemTypes(resolved);
    return resolved;
  }

  std::unordered_map<uint32_t, const IO::DatItemFragment *> dat_by_client_id;
  dat_by_client_id.reserve(dat_result.items.size());
  for (const auto &dat : dat_result.items) {
    dat_by_client_id[dat.id] = &dat;
  }

  resolved.reserve(server_items.size());
  for (const auto &server_item : server_items) {
    Domain::ItemType item;
    applyServerFragment(item, server_item);

    // TFS OTB servers ignore legacy OTB FLAG_FLOORCHANGE* bits
    // (bits 8..12) and resolve floorchange exclusively from items.xml.
    if (precedence == ItemDefPrecedence::TfsOtb) {
      item.flags = item.flags &
                   ~(ItemFlag::FloorChange | ItemFlag::FloorChangeDown |
                     ItemFlag::FloorChangeNorth | ItemFlag::FloorChangeEast |
                     ItemFlag::FloorChangeSouth | ItemFlag::FloorChangeWest);
    }

    const auto dat_it = dat_by_client_id.find(item.client_id);
    if (dat_it != dat_by_client_id.end()) {
      applyDatVisualsOnly(item, *dat_it->second,
                          DatVisualOverwriteMode::PreserveServerFallback);
      if (precedence == ItemDefPrecedence::Srv && item.isGround() &&
          item.speed == 0 && dat_it->second->is_ground &&
          dat_it->second->ground_speed > 0) {
        item.speed = dat_it->second->ground_speed;
      }
    }

    normalizeResolvedItemType(item);
    resolved.push_back(std::move(item));
  }

  return resolved;
}

void ItemDefinitionResolver::applyServerFragment(
    Domain::ItemType &item,
    const IO::ServerItemFragment &server_item) {
  item.server_id = server_item.server_id;
  item.client_id = server_item.client_id;
  item.group = server_item.group;
  item.name = server_item.name;
  item.description = server_item.description;
  item.speed = server_item.speed;
  item.otb_light_level = server_item.light_level;
  item.otb_light_color = server_item.light_color;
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

  // Preserve OTB/SRV gameplay flags (including HasElevation from OTB FLAG_HAS_HEIGHT)
  item.flags = server_item.flags;
  if (server_item.group == ItemGroup::Writeable) {
    enableFlag(item, ItemFlag::CanWriteText, true);
  }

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
  if (server_item.group == ItemGroup::Podium ||
      item.item_type == ItemTypeEnum::Podium) {
    enableFlag(item, ItemFlag::Podium, true);
  }
}

Domain::ItemType ItemDefinitionResolver::createDatOwnedItem(
    const IO::DatItemFragment &dat, ItemDefPrecedence precedence) {
  Domain::ItemType item;
  item.server_id = dat.id;
  item.client_id = dat.id;
  item.name = dat.name.empty() ? std::format("Item {}", dat.id) : dat.name;
  if (!dat.description.empty()) {
    item.description = dat.description;
  }
  applyDatVisualsOnly(item, dat, DatVisualOverwriteMode::ReplaceVisuals);
  applyDatClassificationAndGameplay(item, dat, precedence);
  normalizeResolvedItemType(item);
  return item;
}

void ItemDefinitionResolver::applyDatVisualsOnly(
    Domain::ItemType &item,
    const IO::DatItemFragment &dat,
    DatVisualOverwriteMode mode) {
  // Visual dimensions & sprites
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

  // Client visual ground speed
  item.ground_speed = static_cast<uint8_t>(
      std::min<uint16_t>(dat.ground_speed, uint16_t{255}));

  // Client visual light (DAT truth wins when present; fallback to OTB otherwise)
  if (dat.has_light) {
    item.light_level = static_cast<uint8_t>(
        std::min<uint16_t>(dat.light_level, uint16_t{255}));
    item.light_color = static_cast<uint8_t>(
        std::min<uint16_t>(dat.light_color, uint16_t{255}));
  } else {
    item.light_level = item.otb_light_level;
    item.light_color = item.otb_light_color;
  }

  // Draw offset & visual pixel elevation (never mutates gameplay HasElevation flag)
  item.draw_offset_x = dat.offset_x;
  item.draw_offset_y = dat.offset_y;
  item.elevation = dat.elevation;

  // Minimap color
  if (mode == DatVisualOverwriteMode::ReplaceVisuals) {
    item.minimap_color = dat.has_minimap_color ? dat.minimap_color : uint16_t{0};
  } else if (dat.has_minimap_color && item.minimap_color == 0) {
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
  const bool dat_animated =
      dat.animate_always || dat.has_animation_data || dat.frames > 1;
  if (mode == DatVisualOverwriteMode::ReplaceVisuals) {
    setFlag(item, ItemFlag::Animation, dat_animated);
  } else {
    enableFlag(item, ItemFlag::Animation, dat_animated);
  }

  // Visual-only DAT flags (including visual hook orientation for hangables)
  setFlag(item, ItemFlag::DontHide, dat.dont_hide);
  setFlag(item, ItemFlag::Translucent, dat.is_translucent);
  setFlag(item, ItemFlag::LyingObject, dat.is_lying_object);
  setFlag(item, ItemFlag::NoMoveAnimation, dat.no_move_animation);
  setFlag(item, ItemFlag::TopEffect, dat.top_effect);
  setFlag(item, ItemFlag::LensHelp, dat.lens_help > 0);
  setFlag(item, ItemFlag::HasDatHooks, true);
  setFlag(item, ItemFlag::DatHookEast, dat.is_horizontal);
  setFlag(item, ItemFlag::DatHookSouth, dat.is_vertical);
}

void ItemDefinitionResolver::applyDatClassificationAndGameplay(
    Domain::ItemType &item, const IO::DatItemFragment &dat,
    ItemDefPrecedence precedence) {
  item.group = datGroup(dat);

  if (dat.ground_speed > 0) {
    item.speed = dat.ground_speed;
  }

  // Stacking order tie-break matching Canary/Crystal: clip (1) > top (3) > bottom (2)
  if (dat.is_ground_border) {
    item.always_on_top_order = 1;
    setFlag(item, ItemFlag::AlwaysOnBottom, true);
    setFlag(item, ItemFlag::OnTop, false);
  } else if (dat.is_on_top) {
    item.always_on_top_order = 3;
    setFlag(item, ItemFlag::OnTop, true);
    setFlag(item, ItemFlag::AlwaysOnBottom, false);
  } else if (dat.is_on_bottom) {
    item.always_on_top_order = 2;
    setFlag(item, ItemFlag::AlwaysOnBottom, true);
    setFlag(item, ItemFlag::OnTop, false);
  }

  enableFlag(item, ItemFlag::Unpassable, dat.is_unpassable);
  enableFlag(item, ItemFlag::BlockMissiles, dat.blocks_missiles);
  enableFlag(item, ItemFlag::BlockPathfinder, dat.blocks_pathfinder);
  enableFlag(item, ItemFlag::Pickupable, dat.is_pickupable);
  enableFlag(item, ItemFlag::Moveable, !dat.is_unmoveable);
  enableFlag(item, ItemFlag::Stackable, dat.is_stackable);
  enableFlag(item, ItemFlag::Useable, dat.is_useable || dat.usable);
  enableFlag(item, ItemFlag::CanReadText, dat.is_writable || dat.writable_once);
  // Canary/Crystal read only canReadText from appearances.dat; writable
  // & maxTextLen come exclusively from items.xml. DatOnly retains DAT flags.
  if (precedence != ItemDefPrecedence::CanaryProtobuf) {
    enableFlag(item, ItemFlag::CanWriteText, dat.is_writable);
    enableFlag(item, ItemFlag::WriteOnce, dat.writable_once);
  }
  enableFlag(item, ItemFlag::IsHangable, dat.is_hangable);
  enableFlag(item, ItemFlag::HookEast, dat.is_horizontal);
  enableFlag(item, ItemFlag::HookSouth, dat.is_vertical);
  enableFlag(item, ItemFlag::Rotatable, dat.is_rotatable);
  enableFlag(item, ItemFlag::HasElevation, dat.has_elevation);
  enableFlag(item, ItemFlag::IgnoreLook, dat.ignore_look);
  enableFlag(item, ItemFlag::FullTile, dat.full_ground);
  enableFlag(item, ItemFlag::ClientCharges, dat.has_charges);
  enableFlag(item, ItemFlag::ForceUse, dat.force_use);
  enableFlag(item, ItemFlag::FloorChange, dat.floor_change);
  enableFlag(item, ItemFlag::Wrappable, dat.wrappable);
  enableFlag(item, ItemFlag::Unwrappable, dat.unwrappable);
  enableFlag(item, ItemFlag::Cloth, dat.is_cloth);
  enableFlag(item, ItemFlag::MarketItem, dat.has_market_data);
  enableFlag(item, ItemFlag::WrapKit, dat.is_wrap_kit);
  enableFlag(item, ItemFlag::DualWielding, dat.is_dual_wielding);

  if (dat.trade_as > 0u && item.wareId == 0u) {
    item.wareId = dat.trade_as;
  }
  if (dat.market_category > 0u) {
    item.market_category = static_cast<uint8_t>(
        std::min<uint16_t>(dat.market_category, uint16_t{255u}));
    if (dat.market_category == 12u && item.item_type == ItemTypeEnum::None) {
      item.item_type = ItemTypeEnum::Rune;
    }
  }
  if (!dat.market_name.empty()) {
    item.market_name = dat.market_name;
  }

  if (precedence != ItemDefPrecedence::CanaryProtobuf &&
      (dat.is_writable || dat.writable_once) && item.maxTextLen == 0) {
    item.maxTextLen = dat.max_text_length;
  }
  if (dat.classification > 0) {
    item.classification = dat.classification;
  }
  if (dat.proficiency_id > 0u) {
    item.proficiency_id = dat.proficiency_id;
  }
  if (dat.is_podium) {
    enableFlag(item, ItemFlag::Podium, true);
    if (item.item_type == ItemTypeEnum::None) {
      item.item_type = ItemTypeEnum::Podium;
    }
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
}

void ItemDefinitionResolver::normalizeResolvedItemTypes(
    std::vector<Domain::ItemType> &items) {
  for (auto &item : items) {
    normalizeResolvedItemType(item);
  }
}

void ItemDefinitionResolver::mergeXmlOverride(
    Domain::ItemType &item, const IO::XmlItemFragment &xml,
    bool allow_pickupable_aliases_pickupable) {
  ItemXmlOverrideApplier::apply(item, xml, allow_pickupable_aliases_pickupable);
}

void ItemDefinitionResolver::normalizeResolvedItemType(Domain::ItemType &item) {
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

  if (item.group == ItemGroup::Podium ||
      item.item_type == ItemTypeEnum::Podium) {
    item.flags = item.flags | ItemFlag::Podium;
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
