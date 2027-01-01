#pragma once

#include "Domain/BitmaskEnum.h"
#include <cstdint>
#include <string>
#include <vector>

namespace MapEditor {
namespace Domain {

/**
 * Item groups from OTB file
 */
enum class ItemGroup : uint8_t {
  None = 0,
  Ground,
  Container,
  Weapon,
  Ammunition,
  Armor,
  Charges, // OTB group 6 (ITEM_GROUP_CHARGES)
  Teleport,
  MagicField,
  Writeable,
  Key,
  Splash,
  Fluid,
  Door,
  Deprecated,
  Podium,
  Last
};

/**
 * Item flags resolved from OTB, DAT, SRV, and XML
 */
enum class ItemFlag : uint64_t {
  None = 0,
  Unpassable = 1ULL << 0,
  BlockMissiles = 1ULL << 1,
  BlockPathfinder = 1ULL << 2,
  HasElevation = 1ULL << 3,
  Useable = 1ULL << 4,
  Pickupable = 1ULL << 5,
  Moveable = 1ULL << 6,
  Stackable = 1ULL << 7,
  FloorChangeDown = 1ULL << 8,
  FloorChangeNorth = 1ULL << 9,
  FloorChangeEast = 1ULL << 10,
  FloorChangeSouth = 1ULL << 11,
  FloorChangeWest = 1ULL << 12,
  AlwaysOnBottom = 1ULL << 13,
  CanReadText = 1ULL << 14,
  Rotatable = 1ULL << 15,
  IsHangable = 1ULL << 16,
  HookEast = 1ULL << 17,
  HookSouth = 1ULL << 18,
  CanNotDecay = 1ULL << 19,
  AllowDistRead = 1ULL << 20,
  CanWriteText = 1ULL << 21,
  ClientCharges = 1ULL << 22,
  IgnoreLook = 1ULL << 23,
  Animation = 1ULL << 24,
  FullTile = 1ULL << 25,
  ForceUse = 1ULL << 26,
  
  // Visual/gameplay flags from DAT
  Translucent = 1ULL << 27,
  DontHide = 1ULL << 28,
  OnTop = 1ULL << 29,
  NoMoveAnimation = 1ULL << 30,
  Wrappable = 1ULL << 31,
  Unwrappable = 1ULL << 32,
  TopEffect = 1ULL << 33,
  Cloth = 1ULL << 34,
  MarketItem = 1ULL << 35,
  LensHelp = 1ULL << 36,
  Decays = 1ULL << 37,
  FloorChange = 1ULL << 38,
  LyingObject = 1ULL << 39,
  WriteOnce = 1ULL << 40,
  Corpse = 1ULL << 41,
  AllowPickupable = 1ULL << 42,
  WrapKit = 1ULL << 43,
  DualWielding = 1ULL << 44,
  Podium = 1ULL << 45,
  DatHookEast = 1ULL << 46,
  DatHookSouth = 1ULL << 47,
  HasDatHooks = 1ULL << 48
};

template <> struct EnableBitmaskOperators<ItemFlag> : std::true_type {};

/**
 * Slot position flags (from items.json slotType)
 */
enum class SlotPosition : uint16_t {
  None = 0,
  Head = 1 << 0,
  Necklace = 1 << 1,
  Backpack = 1 << 2,
  Armor = 1 << 3,
  Right = 1 << 4,
  Left = 1 << 5,
  Legs = 1 << 6,
  Feet = 1 << 7,
  Ring = 1 << 8,
  Ammo = 1 << 9,
  Hand = Right | Left,
  TwoHand = 1 << 10,
  StoreInbox = 1 << 11,
  Purse = 1 << 12
};

template <> struct EnableBitmaskOperators<SlotPosition> : std::true_type {};

/**
 * Weapon types (from items.json / items.xml / Protobuf weaponType)
 */
enum class WeaponType : uint8_t {
  None = 0,
  Sword,
  Club,
  Axe,
  Shield,
  Distance,
  Wand,
  Ammo,
  Fist
};

/**
 * Item types (from items.json / items.xml type attribute)
 */
enum class ItemTypeEnum : uint8_t {
  None = 0,
  Depot,
  Mailbox,
  TrashHolder,
  Container,
  Door,
  MagicField,
  Teleport,
  Bed,
  Key,
  Podium,
  Rune
};

/**
 * Special XML item classifications preserved on resolved item definitions.
 */
enum class SpecialItemType : uint8_t {
  None = 0,
  RewardChest,
  Carpet,
  Ladder,
  Dummy,
  MagicShieldPotion
};

/**
 * Normalized tile stack-ordering tier used to detect whether morphing an item's
 * ID requires re-sorting within `Tile::items_`.
 */
struct ItemStackTier {
  bool onBottom = false;
  bool onTop = false;
  int8_t order = 0;
  bool operator==(const ItemStackTier &) const noexcept = default;
};

/**
 * Centralized, read-only item definition store structure.
 * Generated from multiple raw source fragments via ItemDefinitionResolver.
 */
class ItemDefinition {
public:
  // Identifiers
  uint32_t server_id = 0; // From OTB/SRV - used in maps
  uint32_t client_id = 0; // From DAT - used for rendering

  ItemGroup group = ItemGroup::None;
  ItemFlag flags = ItemFlag::None;

  // Basic properties
  std::string name;
  std::string article;
  std::string description;

  // Movement/attributes properties
  uint16_t speed = 0; // Ground speed
  int32_t speed_bonus = 0; // Equipment / XML speed modifier (signed)
  uint8_t ground_speed = 0;
  int8_t always_on_top_order = 0; // Render order (previously top_order)

  // Rendering properties (from DAT)
  uint8_t width = 1;
  uint8_t height = 1;
  uint8_t layers = 1;
  uint8_t pattern_x = 1;
  uint8_t pattern_y = 1;
  uint8_t pattern_z = 1;
  uint8_t frames = 1;

  // Animation data (from DAT)
  bool animate_always = false;
  bool has_animation_data = false;
  uint8_t animation_mode = 1; // 0 = async, 1 = sync (legacy default sync)
  int32_t loop_count = 0;
  uint8_t start_frame = 0;
  std::vector<std::pair<uint32_t, uint32_t>> frame_durations;
  uint32_t total_duration = 0;       // Pre-calculated animation sum

  // Frame groups (creatures with idle/walking animations)
  std::vector<uint32_t> idle_sprite_ids;
  std::vector<uint32_t> walk_sprite_ids;
  uint8_t idle_frames = 1;
  uint8_t walk_frames = 1;
  bool has_frame_groups = false;

  // Light properties (visual truth from DAT/appearances; OTB preserved separately)
  uint8_t light_level = 0;
  uint8_t light_color = 0;
  uint8_t otb_light_level = 0;
  uint8_t otb_light_color = 0;

  // Minimap color (from DAT/XML)
  uint16_t minimap_color = 0;

  // Draw offset (from DAT)
  int16_t draw_offset_x = 0;
  int16_t draw_offset_y = 0;

  // Elevation (from DAT)
  uint16_t elevation = 0;

  // Sprite IDs for rendering
  std::vector<uint32_t> sprite_ids;

  // Market/Store properties
  uint16_t wareId = 0;
  uint8_t market_category = 0;
  std::string market_name;

  // Writeable properties (RME-compatible from items.json)
  uint16_t maxTextLen = 0;
  uint16_t write_once_item_id = 0;
  uint16_t rotateTo = 0;

  // Display and Stats
  std::string editor_suffix;
  float weight = 0.0f;
  int16_t armor = 0;
  int16_t defense = 0;
  int16_t attack = 0;

  SlotPosition slot_position = SlotPosition::None;
  WeaponType weapon_type = WeaponType::None;
  ItemTypeEnum item_type = ItemTypeEnum::None;
  SpecialItemType special_item_type = SpecialItemType::None;
  std::string fluid_source;

  // Floor change details
  bool floor_change = false;
  bool floor_change_down = false;
  bool floor_change_north = false;
  bool floor_change_south = false;
  bool floor_change_east = false;
  bool floor_change_west = false;
  bool floor_change_north_ex = false;
  bool floor_change_south_ex = false;
  bool floor_change_east_ex = false;
  bool floor_change_west_ex = false;

  // Attributes
  uint16_t volume = 0;
  uint32_t charges = 0;
  bool extra_chargeable = false;
  uint8_t classification = 0; // Forge upgrade classification (OTB 0x2E / Protobuf 48 / XML)
  uint8_t shootRange = 0;
  uint16_t decayTo = 0;
  bool decay_target_known = false;
  uint32_t decayDuration = 0;
  bool stopDuration = false;
  uint16_t transform_de_equip_to = 0;
  uint16_t proficiency_id = 0;
  std::string ammoType;

  // Disguise target
  uint16_t disguise_target = 0;

  // Base ground server ID for ground-equivalent border items
  uint16_t border_base_ground_id = 0;

  // Editor-only XML border membership (from borders.xml / grounds.xml).
  // Kept separate from client ItemFlag::Border (AlwaysOnBottom && topOrder==1)
  // because real 7.40-13.30 Tibia.dat/items.otb assets never mark ITEM_GROUP_GROUND
  // borders with client isBorder(), while hundreds of non-ground borders
  // intentionally carry topOrder 0 or 2 that rendering/floor-visibility rely on.
  bool is_registered_border = false;
  bool is_optional_border = false;

  bool locked_door = false;

  // Helper methods over the final resolved item definition.
  bool hasFlag(ItemFlag flag) const { return Domain::hasFlag(flags, flag); }

  bool isReadable() const {
    return hasFlag(ItemFlag::CanReadText);
  }

  bool isGround() const { return group == ItemGroup::Ground; }
  [[nodiscard]] bool isDeprecated() const noexcept {
    return group == ItemGroup::Deprecated;
  }
  bool isContainer() const {
    return group == ItemGroup::Container || item_type == ItemTypeEnum::Container;
  }
  bool isSplash() const { return group == ItemGroup::Splash; }
  bool isFluidContainer() const { return group == ItemGroup::Fluid; }
  bool isDoor() const {
    return item_type == ItemTypeEnum::Door;
  }
  bool isTeleport() const {
    return item_type == ItemTypeEnum::Teleport;
  }
  bool isMagicField() const {
    return item_type == ItemTypeEnum::MagicField;
  }
  bool isWriteable() const {
    return hasFlag(ItemFlag::CanWriteText);
  }
  [[nodiscard]] bool isWriteOnce() const noexcept {
    return hasFlag(ItemFlag::WriteOnce);
  }
  [[nodiscard]] bool hasCharges() const noexcept {
    if (isStackable()) {
      return false;
    }
    return group == ItemGroup::Charges || hasFlag(ItemFlag::ClientCharges) ||
           charges > 0 || extra_chargeable;
  }
  [[nodiscard]] uint16_t containerSize() const noexcept { return volume; }
  bool isKey() const {
    return item_type == ItemTypeEnum::Key;
  }
  bool isPodium() const {
    return hasFlag(ItemFlag::Podium) || item_type == ItemTypeEnum::Podium ||
           group == ItemGroup::Podium;
  }
  bool isDepot() const { return item_type == ItemTypeEnum::Depot; }
  bool isMailbox() const { return item_type == ItemTypeEnum::Mailbox; }
  bool isTrashHolder() const { return item_type == ItemTypeEnum::TrashHolder; }
  bool isBed() const { return item_type == ItemTypeEnum::Bed; }
  [[nodiscard]] bool isRune() const noexcept {
    return item_type == ItemTypeEnum::Rune;
  }
  [[nodiscard]] bool isRewardChest() const noexcept {
    return special_item_type == SpecialItemType::RewardChest;
  }
  [[nodiscard]] bool isCarpet() const noexcept {
    return special_item_type == SpecialItemType::Carpet;
  }
  [[nodiscard]] bool isLadder() const noexcept {
    return special_item_type == SpecialItemType::Ladder;
  }
  [[nodiscard]] bool isDummy() const noexcept {
    return special_item_type == SpecialItemType::Dummy;
  }
  [[nodiscard]] bool isMagicShieldPotion() const noexcept {
    return special_item_type == SpecialItemType::MagicShieldPotion;
  }
  [[nodiscard]] bool hasFluidSource() const noexcept {
    return !fluid_source.empty();
  }
  [[nodiscard]] bool hasSlotPosition(SlotPosition mask) const noexcept {
    return (slot_position & mask) != SlotPosition::None;
  }
  [[nodiscard]] bool isWeapon() const noexcept {
    return weapon_type != WeaponType::Ammo &&
           (weapon_type != WeaponType::None || group == ItemGroup::Weapon);
  }
  [[nodiscard]] bool isAmmo() const noexcept {
    return weapon_type == WeaponType::Ammo || group == ItemGroup::Ammunition;
  }
  [[nodiscard]] bool isArmor() const noexcept {
    constexpr SlotPosition kArmorSlots =
        SlotPosition::Head | SlotPosition::Necklace | SlotPosition::Armor |
        SlotPosition::Legs | SlotPosition::Feet | SlotPosition::Ring;
    return hasSlotPosition(kArmorSlots) ||
           (hasSlotPosition(SlotPosition::Ammo) &&
            weapon_type != WeaponType::Ammo) ||
           group == ItemGroup::Armor || armor > 0;
  }

  bool isRotatable() const {
    return hasFlag(ItemFlag::Rotatable) && rotateTo != 0;
  }

  // Logical gameplay elevation (OTB/DAT HasElevation / CONST_PROP_HASHEIGHT)
  [[nodiscard]] bool hasElevation() const noexcept {
    return hasFlag(ItemFlag::HasElevation);
  }
  // Visual pixel elevation from client .dat (decoupled from gameplay HasElevation)
  [[nodiscard]] uint16_t elevationPixels() const noexcept {
    return elevation;
  }
  // Visual hook orientation from client .dat (falls back to OTB hooks if DAT absent)
  [[nodiscard]] bool visualHookSouth() const noexcept {
    return hasFlag(ItemFlag::HasDatHooks) ? hasFlag(ItemFlag::DatHookSouth)
                                          : hasFlag(ItemFlag::HookSouth);
  }
  [[nodiscard]] bool visualHookEast() const noexcept {
    return hasFlag(ItemFlag::HasDatHooks) ? hasFlag(ItemFlag::DatHookEast)
                                          : hasFlag(ItemFlag::HookEast);
  }

  // Get the first sprite ID for rendering
  uint32_t getFirstSpriteId() const {
    return sprite_ids.empty() ? 0 : sprite_ids[0];
  }

  // Calculate total sprite count
  size_t getSpriteCount() const {
    return static_cast<size_t>(width) * height * layers * pattern_x *
           pattern_y * pattern_z * frames;
  }

  bool isValidForRendering() const {
    return client_id > 0 && !sprite_ids.empty();
  }

  // Unified helpers to replace old boolean fields
  bool isBlocking() const { return hasFlag(ItemFlag::Unpassable); }
  bool isMoveable() const { return hasFlag(ItemFlag::Moveable); }
  bool isPickupable() const { return hasFlag(ItemFlag::Pickupable); }
  bool isStackable() const { return hasFlag(ItemFlag::Stackable); }
  bool isOnBottom() const { return hasFlag(ItemFlag::AlwaysOnBottom); }
  bool isOnTop() const { return hasFlag(ItemFlag::OnTop); }
  bool isDontHide() const { return hasFlag(ItemFlag::DontHide); }
  bool isLyingObject() const { return hasFlag(ItemFlag::LyingObject); }
  bool blocksProjectile() const { return hasFlag(ItemFlag::BlockMissiles); }
  bool canReadText() const { return hasFlag(ItemFlag::CanReadText); }
  bool canWriteText() const { return hasFlag(ItemFlag::CanWriteText); }
  bool allowDistRead() const { return hasFlag(ItemFlag::AllowDistRead); }
  bool isBorder() const {
    return hasFlag(ItemFlag::AlwaysOnBottom) && always_on_top_order == 1;
  }
  [[nodiscard]] bool isRegisteredBorder() const noexcept {
    return is_registered_border;
  }
  [[nodiscard]] bool isOptionalBorder() const noexcept {
    return is_optional_border;
  }
  bool isBlockingGround() const {
    return hasFlag(ItemFlag::Unpassable) &&
           hasFlag(ItemFlag::BlockMissiles) &&
           !hasFlag(ItemFlag::Moveable) && always_on_top_order == 0 &&
           !hasFlag(ItemFlag::FullTile);
  }
  bool isLocked() const { return isDoor() && locked_door; }
  bool isWall() const {
    return hasFlag(ItemFlag::Unpassable) &&
           hasFlag(ItemFlag::BlockMissiles) &&
           !hasFlag(ItemFlag::Moveable) && always_on_top_order == 2;
  }
  bool hookSouth() const { return hasFlag(ItemFlag::HookSouth); }
  bool hookEast() const { return hasFlag(ItemFlag::HookEast); }
  bool isHangable() const { return hasFlag(ItemFlag::IsHangable); }
  [[nodiscard]] bool allowPickupable() const noexcept {
    return hasFlag(ItemFlag::AllowPickupable);
  }
  [[nodiscard]] bool isWrapKit() const noexcept {
    return hasFlag(ItemFlag::WrapKit);
  }
  [[nodiscard]] bool isDualWielding() const noexcept {
    return hasFlag(ItemFlag::DualWielding);
  }
  [[nodiscard]] bool isCorpse() const noexcept {
    return hasFlag(ItemFlag::Corpse);
  }
  bool decays() const { return hasFlag(ItemFlag::Decays); }
  int8_t alwaysOnTopOrder() const { return always_on_top_order; }

  [[nodiscard]] ItemStackTier stackTier() const noexcept {
    const bool onBottom = isOnBottom();
    return ItemStackTier{
        .onBottom = onBottom,
        .onTop = isOnTop(),
        .order = onBottom ? always_on_top_order : int8_t{0},
    };
  }
};

// Aliasing ItemType to ItemDefinition for codebase compatibility
using ItemType = ItemDefinition;

[[nodiscard]] inline ItemStackTier
getItemStackTier(const ItemType *type) noexcept {
  return type ? type->stackTier() : ItemStackTier{};
}

// Normalized stack ordering bucket:
// 1 = Order1/Clip, 2 = Order2/Wall, 3 = Common/Order0, 4 = OnTop/Order3
[[nodiscard]] inline int itemStackBucket(const ItemType *type) noexcept {
  if (!type) {
    return 3;
  }
  if (type->isOnTop()) {
    return 4;
  }
  if (type->isOnBottom()) {
    return (type->alwaysOnTopOrder() <= 1) ? 1 : 2;
  }
  return 3;
}

} // namespace Domain
} // namespace MapEditor
