#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <memory>
#include <vector>
#include <variant>
#include <unordered_map>
#include <optional>
#include "Core/BrushId.h"
#include "EntityInstanceToken.h"
#include "OpaqueTileData.h"
#include "Position.h"
#include "Utils/TransparentStringHash.h"

namespace MapEditor {
namespace Domain {

// Forward declarations
class ItemDefinition;
using ItemType = ItemDefinition;
class Item;

// Position struct is now included directly

/**
 * Typed outfit & mount display state for OTBM Podium items (OTBM attr 40).
 */
struct PodiumData {
    uint8_t direction = 0;       // 0=N, 1=E, 2=S, 3=W
    bool show_platform = true;
    bool show_outfit = true;
    bool show_mount = true;
    uint16_t look_type = 0;
    uint16_t look_type_ex = 0;   // Item appearance ID (Canary AttributeMap 128)
    uint8_t look_head = 0;
    uint8_t look_body = 0;
    uint8_t look_legs = 0;
    uint8_t look_feet = 0;
    uint8_t look_addon = 0;
    uint16_t look_mount = 0;
    uint8_t mount_head = 0;
    uint8_t mount_body = 0;
    uint8_t mount_legs = 0;
    uint8_t mount_feet = 0;

    [[nodiscard]] bool operator==(const PodiumData&) const noexcept = default;
};

/**
 * Extended attributes for rare item properties.
 * Only allocated when needed (text, teleport, doors, depots, duration, podium).
 * Keeps common Item struct small.
 */
struct ExtendedAttributes {
    std::string text;              // Writable text (books, signs)
    std::string description;       // Custom description

    std::optional<Position> teleport_dest;  // Teleport destination (nullopt if not teleport)
    uint32_t depot_id = 0;         // Depot ID (0 if not depot)
    uint32_t door_id = 0;          // Door ID (0 if not door)
    uint32_t duration = 0;         // OTBM Duration in ms (0 if unset)
    std::optional<PodiumData> podium_data;  // Typed Podium display data

    // Generic attributes from OTBM_ATTR_ATTRIBUTE_MAP
    using AttributeValue = std::variant<std::string, int64_t, float, double, bool>;
    using GenericAttributeMap =
        std::unordered_map<std::string, AttributeValue,
                           Utils::TransparentStringHash,
                           Utils::TransparentStringEqual>;
    GenericAttributeMap generic_attributes;

    // Preserved invalid OTBM item payload (missing/malformed item recovery)
    std::optional<InvalidOtbmItemData> invalid_otbm_data;

    // Preserved unknown OTBM item attributes
    std::vector<OpaqueTileAttribute> opaque_attributes;

    // Container items (allocated lazily only for containers with contents)
    std::vector<std::unique_ptr<Item>> container_items;
    
    ExtendedAttributes();
    ~ExtendedAttributes();
};

/**
 * Flat item data structure for common properties.
 * Replaces std::unordered_map<ItemAttribute, std::any> with direct members.
 * 
 * Memory layout: 10 bytes (<= 12 bytes, keeping sizeof(Item) <= 48 on x64).
 */
struct ItemData {
    uint16_t action_id = 0;     // Action ID for scripting
    uint16_t unique_id = 0;     // Unique ID for scripting
    uint16_t count = 1;         // Stack count (for stackables)
    uint16_t charges = 0;       // Item charges (runes, etc.)
    uint8_t tier = 0;           // Item tier/upgrade level
    
    // Flags for extended attributes (avoids nullptr checks)
    uint8_t has_text : 1 = 0;
    uint8_t has_description : 1 = 0;
    uint8_t has_teleport : 1 = 0;
    uint8_t has_depot : 1 = 0;
    uint8_t has_door : 1 = 0;
    uint8_t has_duration : 1 = 0;
    uint8_t has_podium : 1 = 0;
    uint8_t _padding : 1 = 0;       // Reserved for future flags
};

/**
 * Represents an item instance on a tile.
 * 
 * PERFORMANCE NOTES:
 * - Flat memory layout for cache efficiency
 * - Common attributes (action_id, unique_id, count) inline
 * - Rare attributes (text, teleport) in separate allocation
 * - Compact inline layout vs legacy std::any attribute maps
 */
class Item {
public:
    Item() = default;
    explicit Item(uint32_t server_id, uint16_t subtype = 1);
    ~Item() = default;
    
    // Move semantics
    Item(Item&& other) noexcept = default;
    Item& operator=(Item&& other) noexcept = default;
    
    // Copy semantics
    Item(const Item& other);
    Item& operator=(const Item& other);
    
    // ========== Identifiers ==========
    
    uint32_t getServerId() const { return server_id_; }
    uint32_t getClientId() const { return client_id_; }
    void setServerId(uint32_t id) { server_id_ = id; }
    void setClientId(uint32_t id) { client_id_ = id; }

    [[nodiscard]] uint64_t getInstanceId() const noexcept {
        return instance_id_.value;
    }
    void setInstanceId(uint64_t id) noexcept { instance_id_.value = id; }
    
    // ========== Common Attributes (Inline, Fast Access) ==========
    
    uint16_t getActionId() const { return data_.action_id; }
    void setActionId(uint16_t id) { data_.action_id = id; }
    
    uint16_t getUniqueId() const { return data_.unique_id; }
    void setUniqueId(uint16_t id) { data_.unique_id = id; }
    
    uint16_t getCount() const { return data_.count; }
    void setCount(uint16_t count) { data_.count = count; }
    
    uint16_t getCharges() const { return data_.charges; }
    void setCharges(uint16_t charges) { data_.charges = charges; }
    
    uint8_t getTier() const { return data_.tier; }
    void setTier(uint8_t tier) { data_.tier = tier; }
    
    // Subtype (legacy compatibility - maps to count for stackables)
    uint16_t getSubtype() const { return data_.count; }
    void setSubtype(uint16_t subtype) { data_.count = subtype; }
    
    // ========== Extended Attributes (Rare, Heap-Allocated) ==========
    
    [[nodiscard]] uint32_t getDuration() const noexcept;
    void setDuration(uint32_t duration);

    const std::string& getText() const;
    void setText(const std::string& text);
    
    const std::string& getDescription() const;
    void setDescription(const std::string& desc);
    
    const Position* getTeleportDestination() const;
    void setTeleportDestination(const Position& dest);
    void clearTeleportDestination();
    
    uint32_t getDepotId() const;
    void setDepotId(uint32_t id);
    
    uint32_t getDoorId() const;
    void setDoorId(uint32_t id);
    
    // Generic Attributes (transparent O(1) lookup via string_view)
    void setGenericAttribute(std::string_view key, const ExtendedAttributes::AttributeValue& value);
    [[nodiscard]] const ExtendedAttributes::AttributeValue* getGenericAttribute(std::string_view key) const noexcept;
    [[nodiscard]] bool hasGenericAttribute(std::string_view key) const noexcept;
    void eraseGenericAttribute(std::string_view key);
    const ExtendedAttributes::GenericAttributeMap& getGenericAttributes() const;
    
    // Podium outfit helpers
    [[nodiscard]] const PodiumData* getPodiumData() const noexcept;
    void setPodiumData(const PodiumData& podium);
    void clearPodiumData() noexcept;
    [[nodiscard]] bool hasPodiumOutfit() const noexcept;

    // Invalid OTBM item preservation
    [[nodiscard]] bool isInvalidOtbmItem() const noexcept {
        return extended_ && extended_->invalid_otbm_data.has_value();
    }
    [[nodiscard]] const InvalidOtbmItemData* getInvalidOtbmData() const noexcept;
    void setInvalidOtbmData(std::optional<InvalidOtbmItemData> data);

    // Unknown OTBM item attribute preservation
    [[nodiscard]] const std::vector<OpaqueTileAttribute>& getOpaqueAttributes() const;
    void addOpaqueAttribute(OpaqueTileAttribute attr);
    [[nodiscard]] bool hasOpaqueAttributes() const noexcept {
        return extended_ && !extended_->opaque_attributes.empty();
    }

    // Check whether heap-allocated extended storage exists on this item
    [[nodiscard]] bool hasExtendedAttributes() const noexcept {
        return extended_ != nullptr;
    }
    
    // ========== Type Lookup ==========
    
    const ItemType* getType() const { return type_; }
    void setType(const ItemType* type) { type_ = type; }

    Core::BrushId getOwnerBrushId() const { return owner_brush_id_; }
    void setOwnerBrushId(Core::BrushId brushId) { owner_brush_id_ = brushId; }
    
    // ========== Container Support ==========
    
    void addContainerItem(std::unique_ptr<Item> item);
    void clearContainerItems() noexcept;
    [[nodiscard]] const std::vector<std::unique_ptr<Item>>& getContainerItems() const;
    [[nodiscard]] std::vector<std::unique_ptr<Item>>& mutableContainerItems();
    bool isContainer() const { return extended_ && !extended_->container_items.empty(); }
    
    // ========== Utility ==========
    
    /**
     * Check if this item has any attributes that require full node serialization.
     * Items without attributes can use compact inline format in OTBM.
     * Complex = server_id > 0xFFFF, actionId, uniqueId, count != 1, charges,
     * duration, tier, or any non-empty extended attribute / container content.
     */
    [[nodiscard]] bool isComplex() const noexcept {
        // Inline attributes that require full OTBM node serialization
        if (server_id_ > 0xFFFF) return true;
        if (data_.action_id > 0 || data_.unique_id > 0) return true;
        if (data_.count != 1 || data_.charges > 0 || data_.tier > 0) return true;

        // Non-empty extended attributes (text, description, teleport, depot,
        // door, duration, podium, container items, generic/opaque attrs, invalid OTBM data)
        return hasNonEmptyExtendedAttributes();
    }

    /**
     * Check if this item carries special/unique user attributes preserved by
     * EraserBrush / DoodadBrush when "leave unique items" is enabled (RME parity).
     * Unlike isComplex(), plain stack counts, fluid/splash subtypes, and default
     * charges do not mark an item as unique.
     */
    [[nodiscard]] bool hasSpecialAttributes() const noexcept {
        if (data_.action_id > 0 || data_.unique_id > 0 || data_.tier > 0) {
            return true;
        }
        return hasNonEmptyExtendedAttributes();
    }

    std::unique_ptr<Item> clone() const;
    bool hasSameState(const Item* other) const;

private:
    [[nodiscard]] bool hasNonEmptyExtendedAttributes() const noexcept {
        if (!extended_) {
            return false;
        }
        if ((data_.has_text && !extended_->text.empty()) ||
            (data_.has_description && !extended_->description.empty()) ||
            (data_.has_teleport && extended_->teleport_dest.has_value()) ||
            (data_.has_depot && extended_->depot_id > 0) ||
            (data_.has_door && extended_->door_id > 0) ||
            (data_.has_duration && extended_->duration > 0) ||
            (data_.has_podium && extended_->podium_data.has_value())) {
            return true;
        }
        return !extended_->container_items.empty() ||
               !extended_->generic_attributes.empty() ||
               extended_->invalid_otbm_data.has_value() ||
               !extended_->opaque_attributes.empty();
    }
    void ensureExtended();  // Allocate extended attributes if needed
    void releaseExtendedIfEmpty() noexcept;
    void copyExtendedFrom(const Item& other);
    
    uint32_t server_id_ = 0;
    uint32_t client_id_ = 0;
    EntityInstanceToken instance_id_;
    
    const ItemType* type_ = nullptr;
    
    // Flat inline data (12 bytes) - common case
    ItemData data_;
    Core::BrushId owner_brush_id_ = Core::InvalidBrushId;
    
    // Extended attributes & container items (heap-allocated only when needed)
    std::unique_ptr<ExtendedAttributes> extended_;
};

} // namespace Domain
} // namespace MapEditor
