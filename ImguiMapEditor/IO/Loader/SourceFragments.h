#pragma once

#include "Domain/ItemType.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <optional>
#include <utility>

namespace MapEditor::IO {

enum class DatCategory : uint8_t {
    Item = 0,
    Outfit = 1,
    Effect = 2,
    Missile = 3
};

struct DatItemFragment {
    uint32_t id = 0;
    DatCategory category = DatCategory::Item;
    std::string name;
    std::string description;
    
    // Sprite dimensions
    uint8_t width = 1;
    uint8_t height = 1;
    uint8_t layers = 1;
    uint8_t pattern_x = 1;
    uint8_t pattern_y = 1;
    uint8_t pattern_z = 1;
    uint8_t frames = 1;
    
    std::vector<uint32_t> sprite_ids;

    // Frame groups (10.57+)
    std::vector<uint32_t> idle_sprite_ids;
    std::vector<uint32_t> walk_sprite_ids;
    uint8_t idle_frames = 1;
    uint8_t walk_frames = 1;
    bool has_frame_groups = false;
    
    // Properties from flags
    bool is_ground = false;
    uint16_t ground_speed = 0;
    bool is_ground_border = false;
    bool is_on_bottom = false;
    bool is_on_top = false;
    bool is_container = false;
    bool is_stackable = false;
    bool force_use = false;
    bool is_useable = false;
    bool has_charges = false;
    bool is_writable = false;
    bool writable_once = false;
    uint16_t max_text_length = 0;
    bool is_fluid_container = false;
    bool is_fluid = false;
    bool is_unpassable = false;
    bool is_unmoveable = false;
    bool blocks_missiles = false;
    bool blocks_pathfinder = false;
    bool is_pickupable = false;
    bool is_hangable = false;
    bool is_horizontal = false;
    bool is_vertical = false;
    bool is_rotatable = false;
    bool has_light = false;
    uint16_t light_level = 0;
    uint16_t light_color = 0;
    bool dont_hide = false;
    bool is_translucent = false;
    bool has_offset = false;
    int16_t offset_x = 0;
    int16_t offset_y = 0;
    bool has_elevation = false;
    uint16_t elevation = 0;
    bool is_lying_object = false;
    bool animate_always = false;
    bool has_minimap_color = false;
    uint16_t minimap_color = 0;
    bool full_ground = false;
    bool ignore_look = false;
    bool is_cloth = false;
    uint16_t cloth_slot = 0;
    bool has_market_data = false;
    uint16_t market_category = 0;
    uint16_t trade_as = 0;
    uint16_t show_as = 0;
    std::string market_name;
    uint16_t market_profession = 0;
    uint16_t market_level = 0;
    bool has_default_action = false;
    uint16_t default_action = 0;
    bool floor_change = false;
    uint16_t lens_help = 0;
    bool wrappable = false;
    bool unwrappable = false;
    bool top_effect = false;
    bool no_move_animation = false;
    bool usable = false;
    bool has_bones = false;
    std::array<int16_t, 8> bones_offset{};
    bool is_podium = false;
    bool is_ammo = false;
    bool is_wrap_kit = false;
    bool is_dual_wielding = false;
    uint16_t proficiency_id = 0;
    std::optional<Domain::WeaponType> weapon_type;
    uint8_t classification = 0;
    std::optional<bool> is_corpse;
    bool decays = false;

    // Animation data
    bool has_animation_data = false;
    uint8_t animation_mode = 0;
    int32_t loop_count = 0;
    uint8_t start_frame = 0;
    std::vector<std::pair<uint32_t, uint32_t>> frame_durations;
    uint32_t total_duration = 0;

    // Walking frame group animation data & dimensions (10.57+ / Protobuf outfits)
    uint8_t walk_width = 1;
    uint8_t walk_height = 1;
    uint8_t walk_layers = 1;
    uint8_t walk_pattern_x = 1;
    uint8_t walk_pattern_y = 1;
    uint8_t walk_pattern_z = 1;
    bool walk_has_animation_data = false;
    uint8_t walk_animation_mode = 0;
    int32_t walk_loop_count = 0;
    uint8_t walk_start_frame = 0;
    std::vector<std::pair<uint32_t, uint32_t>> walk_frame_durations;
    uint32_t walk_total_duration = 0;

    // Reverse addon draw order per direction (Protobuf)
    bool reverse_addons_north = false;
    bool reverse_addons_east = false;
    bool reverse_addons_south = false;
    bool reverse_addons_west = false;
    
    uint32_t getTotalSprites() const {
        return static_cast<uint32_t>(width) * height * layers *
               pattern_x * pattern_y * pattern_z * frames;
    }
};

struct ServerItemFragment {
    uint32_t server_id = 0;
    uint32_t client_id = 0;
    
    Domain::ItemGroup group = Domain::ItemGroup::None;
    Domain::ItemFlag flags = Domain::ItemFlag::None;
    uint32_t otb_flags = 0;
    
    std::string name;
    std::string description;
    
    uint16_t speed = 0;
    uint8_t light_level = 0;
    uint8_t light_color = 0;
    int8_t top_order = 0;
    uint16_t wareId = 0;
    uint16_t maxTextLen = 0;
    uint16_t disguise_target = 0;
    uint16_t minimap_color = 0;
    uint8_t classification = 0;
    std::optional<std::array<uint8_t, 16>> sprite_hash;
    
    // SRV-specific metadata attributes
    Domain::ItemTypeEnum item_type = Domain::ItemTypeEnum::None;
    uint16_t volume = 0;
    float weight = 0.0f;
    int16_t attack = 0;
    int16_t defense = 0;
    int16_t armor = 0;
    uint32_t charges = 0;
    uint16_t rotateTo = 0;
};

enum class XmlSpecialItemType : uint8_t {
    None = 0,
    RewardChest,
    Carpet,
    Ladder,
    Dummy,
    MagicShieldPotion
};

struct XmlItemFragment {
    uint32_t server_id = 0;
    std::optional<uint32_t> client_id;
    std::optional<Domain::ItemGroup> group;
    std::optional<Domain::ItemTypeEnum> item_type;
    std::optional<XmlSpecialItemType> special_item_type;
    
    std::optional<std::string> name;
    std::optional<std::string> article;
    std::optional<std::string> description;
    std::optional<std::string> editor_suffix;
    
    std::optional<float> weight;
    std::optional<int16_t> armor;
    std::optional<int16_t> defense;
    std::optional<int16_t> attack;
    std::optional<uint8_t> shootRange;
    std::optional<std::string> ammoType;
    std::optional<uint16_t> volume;
    std::optional<uint16_t> rotateTo;
    
    std::optional<bool> can_read_text;
    std::optional<bool> can_write_text;
    std::optional<uint16_t> maxTextLen;
    std::optional<uint16_t> write_once_item_id;
    std::optional<bool> allow_dist_read;
    
    std::optional<uint8_t> light_level;
    std::optional<uint8_t> light_color;
    std::optional<int32_t> speed_bonus;
    std::optional<uint32_t> charges;
    std::optional<bool> extra_chargeable;
    std::optional<uint8_t> classification;
    std::optional<int32_t> decayTo; // Negative value (e.g. -1) explicitly clears decay
    std::optional<uint32_t> decayDuration;
    std::optional<bool> stopDuration;
    std::optional<uint16_t> transform_de_equip_to;
    std::optional<uint16_t> minimap_color;
    
    std::optional<bool> is_moveable;
    std::optional<bool> is_pickupable;
    std::optional<bool> allow_pickupable;
    std::optional<bool> is_unpassable;
    std::optional<bool> blocks_projectile;
    std::optional<bool> blocks_pathfinder;
    std::optional<bool> is_walkstack;
    std::optional<bool> is_alwaysontop;
    std::optional<int8_t> top_order;
    std::optional<bool> force_use;
    std::optional<bool> useable;
    std::optional<bool> full_tile;
    std::optional<bool> is_wrappable;
    std::optional<uint16_t> wrapable_to;
    std::optional<uint16_t> unwrapable_to;
    std::optional<bool> is_dual_wielding;
    std::optional<std::string> fluid_source;
    
    // Floor change flags
    std::optional<bool> floor_change;
    std::optional<bool> floor_change_down;
    std::optional<bool> floor_change_north;
    std::optional<bool> floor_change_south;
    std::optional<bool> floor_change_east;
    std::optional<bool> floor_change_west;
    std::optional<bool> floor_change_north_ex;
    std::optional<bool> floor_change_south_ex;
    std::optional<bool> floor_change_east_ex;
    std::optional<bool> floor_change_west_ex;
    
    std::optional<Domain::SlotPosition> slot_position;
    std::optional<Domain::WeaponType> weapon_type;
    std::optional<bool> is_corpse;
};

// Aliases for compatibility/readability in readers
using ClientItem = DatItemFragment;

} // namespace MapEditor::IO
