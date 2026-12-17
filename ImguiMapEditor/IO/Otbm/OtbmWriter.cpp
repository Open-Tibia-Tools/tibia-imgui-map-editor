#include "OtbmWriterInternal.h"
#include "OtbmWriter.h"
#include "../NodeFileWriter.h"
#include "../HouseXmlWriter.h"
#include "../SpawnXmlWriter.h"
#include "../WaypointXmlWriter.h"
#include "OtbmOpaqueData.h"
#include "Domain/Tile.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/ItemDefinitionStore.h"
#include <spdlog/spdlog.h>
#include <sstream>
#include <map>
#include <tuple>
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace MapEditor::IO {

namespace OtbmWriterDetail {

bool writeAttributeMap(NodeFileWriteHandle& writer, const Domain::Item& item, uint32_t effective_server_id) {
    struct Entry { 
        std::string key; 
        std::string strValue;
        uint32_t intValue = 0;
        uint8_t type = 2;  // 1=STRING, 2=INTEGER, 3=FLOAT, 4=DOUBLE, 5=BOOLEAN
        bool isString = false;
        bool isDouble = false;
        bool isBool = false;
        double doubleValue = 0.0;
    };
    std::vector<Entry> entries;
    
    if (effective_server_id > 0xFFFF) {
        entries.push_back({"serverId", {}, effective_server_id, 2});
    }
    if (item.getActionId() > 0) {
        entries.push_back({"aid", {}, item.getActionId(), 2});
    }
    if (item.getUniqueId() > 0) {
        entries.push_back({"uid", {}, item.getUniqueId(), 2});
    }
    if (!item.getText().empty()) {
        Entry e{"text", item.getText(), 0, 1};
        e.isString = true;
        entries.push_back(std::move(e));
    }
    if (!item.getDescription().empty()) {
        Entry e{"desc", item.getDescription(), 0, 1};
        e.isString = true;
        entries.push_back(std::move(e));
    }
    if (item.getTier() > 0) {
        entries.push_back({"tier", {}, item.getTier(), 2});
    }
    if (item.getCharges() > 0) {
        entries.push_back({"charges", {}, item.getCharges(), 2});
    }
    
    for (const auto& [key, val] : item.getGenericAttributes()) {
        if (key.size() > 0xFFFF) {
            spdlog::warn("Generic attribute key exceeds 65535 bytes ({}), skipping", key.size());
            continue;
        }
        if (key.rfind("podium_", 0) == 0) continue;
        if (key == "aid" || key == "uid" || key == "text" || key == "desc" || 
            key == "tier" || key == "charges") continue;
        if (effective_server_id > 0xFFFF && key == "serverId") continue;
        
        if (std::holds_alternative<std::string>(val)) {
            Entry e{key, std::get<std::string>(val), 0, 1};
            e.isString = true;
            entries.push_back(std::move(e));
        } else if (std::holds_alternative<int64_t>(val)) {
            int64_t v = std::get<int64_t>(val);
            if (v < INT32_MIN || v > INT32_MAX) {
                spdlog::warn("Generic attribute '{}' value {} out of INT32 range, skipping", key, v);
                continue;
            }
            entries.push_back({key, {}, static_cast<uint32_t>(static_cast<int32_t>(v)), 2});
        } else if (std::holds_alternative<double>(val)) {
            Entry e{key, {}, 0, 4};
            e.isDouble = true;
            e.doubleValue = std::get<double>(val);
            entries.push_back(std::move(e));
        } else if (std::holds_alternative<bool>(val)) {
            Entry e{key, {}, std::get<bool>(val) ? 1U : 0U, 5};
            e.isBool = true;
            entries.push_back(std::move(e));
        }
    }
    
    writer.writeU16(static_cast<uint16_t>(entries.size()));
    if (entries.empty()) return true;
    
    for (const auto& entry : entries) {
        writer.writeString(entry.key);
        writer.writeU8(entry.type);
        
        if (entry.isString) {
            writer.writeLongString(entry.strValue);
        } else if (entry.isDouble) {
            uint64_t raw;
            std::memcpy(&raw, &entry.doubleValue, sizeof(raw));
            writer.writeU64(raw);
        } else if (entry.isBool) {
            writer.writeU8(static_cast<uint8_t>(entry.intValue));
        } else {
            writer.writeU32(entry.intValue);
        }
    }
    
    return true;
}

// Helper to convert ID based on mode
uint32_t convertItemId(uint32_t original_id, ConversionContext& ctx) {
    if (ctx.mode == OtbmConversionMode::None || !ctx.client_data) {
        return original_id;
    }
    
    if (original_id == 0) {
        return 0;
    }
    
    if (ctx.mode == OtbmConversionMode::ToClient) {
        // Server ID -> Client ID
        const auto* item_type = ctx.client_data->getItemTypeByServerId(original_id);
        if (item_type && item_type->client_id > 0) {
            ctx.items_converted++;
            return item_type->client_id;
        }
    } else if (ctx.mode == OtbmConversionMode::ToServer) {
        // Client ID -> Server ID
        const auto* item_type = ctx.client_data->getItemTypeByClientId(original_id);
        if (item_type && item_type->server_id > 0) {
            ctx.items_converted++;
            return item_type->server_id;
        }
    }
    
    // No mapping found, keep original
    ctx.items_skipped++;
    return original_id;
}

bool writeItem(NodeFileWriteHandle& writer, const Domain::Item* item, OtbmVersion version, ConversionContext& ctx) {
    if (!item) return false;
    
    // Convert ID at write time
    uint32_t id_to_write = convertItemId(item->getServerId(), ctx);
    
    writer.startNode(static_cast<uint8_t>(OtbmNode::Item));
    writer.writeU16(id_to_write > 0xFFFF ? 0 : static_cast<uint16_t>(id_to_write));
    
    const auto* item_type = item->getType();
    uint16_t subtype = item->getCount();
    
    bool is_stackable = item_type && item_type->isStackable();
    bool is_splash = item_type && item_type->isSplash();
    bool is_fluid = item_type && item_type->isFluidContainer();
    bool type_unknown = (item_type == nullptr && subtype > 0);
    
    // MAP_OTBM_1: inline count for stackable/splash/fluid items, OR unknown type with count
    if (version == OtbmVersion::V1) {
        if (is_stackable || is_splash || is_fluid || type_unknown) {
            writer.writeU8(static_cast<uint8_t>(subtype));
        }
    }
    
    // MAP_OTBM_>=2: Count as attribute for stackable/splash/fluid (RME behavior)
    if (version >= OtbmVersion::V2) {
        if (is_stackable || is_splash || is_fluid) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Count));
            writer.writeU8(static_cast<uint8_t>(subtype));
        }
    }
    
    if (version == OtbmVersion::V4) {
        bool hasGenericAttrs = (id_to_write > 0xFFFF ||
                               item->getActionId() > 0 || item->getUniqueId() > 0 ||
                               !item->getText().empty() || !item->getDescription().empty() ||
                               item->getTier() > 0 || item->getCharges() > 0 ||
                               !item->getGenericAttributes().empty());
        if (hasGenericAttrs) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::AttributeMap));
            writeAttributeMap(writer, *item, id_to_write);
        }
    } else {
        // MAP_OTBM_<4 and MAP_OTBM_5: individual attributes
        
        // Action ID
        if (item->getActionId() > 0) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::ActionId));
            writer.writeU16(item->getActionId());
        }
        
        // Unique ID
        if (item->getUniqueId() > 0) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::UniqueId));
            writer.writeU16(item->getUniqueId());
        }
        
        // Text
        const std::string& text = item->getText();
        if (!text.empty()) {
            if (text.size() <= 0xFFFF) {
                writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Text));
                writer.writeString(text);
            } else {
                spdlog::warn("OTBM item {} text exceeds 65535 bytes ({}), omitting attribute",
                             item->getServerId(), text.size());
            }
        }
        
        // Desc (7)
        const std::string& desc = item->getDescription();
        if (!desc.empty()) {
            if (desc.size() <= 0xFFFF) {
                writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Desc));
                writer.writeString(desc);
            } else {
                spdlog::warn("OTBM item {} description exceeds 65535 bytes ({}), omitting attribute",
                             item->getServerId(), desc.size());
            }
        }
        
        // Tier (41) — omitted on OTBM 5
        if (version != OtbmVersion::V5) {
            uint8_t tier = item->getTier();
            if (tier > 0) {
                writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Tier));
                writer.writeU8(tier);
            }
        }
        
        // Charges (22) — u16
        uint16_t charges = item->getCharges();
        if (charges > 0) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Charges));
            writer.writeU16(charges);
        }
    }
    
    // Teleport destination
    const Domain::Position* dest = item->getTeleportDestination();
    if (dest) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::TeleportDest));
        writer.writeU16(static_cast<uint16_t>(dest->x));
        writer.writeU16(static_cast<uint16_t>(dest->y));
        writer.writeU8(static_cast<uint8_t>(dest->z));
    }
    
    // Door ID
    uint32_t door_id = item->getDoorId();
    if (door_id > 0) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::HouseDoorId));
        writer.writeU8(static_cast<uint8_t>(door_id));
    }
    
    // Depot ID
    uint32_t depot_id = item->getDepotId();
    if (depot_id > 0) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::DepotId));
        writer.writeU16(static_cast<uint16_t>(depot_id));
    }
    
    // Podium outfit (40) — omitted on OTBM 5
    if (version != OtbmVersion::V5 && item->hasPodiumOutfit()) {
        const auto* flags_attr = item->getGenericAttribute("podium_flags");
        const auto* dir_attr = item->getGenericAttribute("podium_direction");
        const auto* lookType_attr = item->getGenericAttribute("podium_lookType");
        const auto* lookHead_attr = item->getGenericAttribute("podium_lookHead");
        const auto* lookBody_attr = item->getGenericAttribute("podium_lookBody");
        const auto* lookLegs_attr = item->getGenericAttribute("podium_lookLegs");
        const auto* lookFeet_attr = item->getGenericAttribute("podium_lookFeet");
        const auto* lookAddon_attr = item->getGenericAttribute("podium_lookAddon");
        const auto* lookMount_attr = item->getGenericAttribute("podium_lookMount");
        const auto* lookMountHead_attr = item->getGenericAttribute("podium_lookMountHead");
        const auto* lookMountBody_attr = item->getGenericAttribute("podium_lookMountBody");
        const auto* lookMountLegs_attr = item->getGenericAttribute("podium_lookMountLegs");
        const auto* lookMountFeet_attr = item->getGenericAttribute("podium_lookMountFeet");
        
        const auto* flags_val = std::get_if<int64_t>(flags_attr);
        const auto* dir_val = std::get_if<int64_t>(dir_attr);
        const auto* lookType_val = std::get_if<int64_t>(lookType_attr);
        const auto* lookHead_val = std::get_if<int64_t>(lookHead_attr);
        const auto* lookBody_val = std::get_if<int64_t>(lookBody_attr);
        const auto* lookLegs_val = std::get_if<int64_t>(lookLegs_attr);
        const auto* lookFeet_val = std::get_if<int64_t>(lookFeet_attr);
        const auto* lookAddon_val = std::get_if<int64_t>(lookAddon_attr);
        const auto* lookMount_val = std::get_if<int64_t>(lookMount_attr);
        const auto* lookMountHead_val = std::get_if<int64_t>(lookMountHead_attr);
        const auto* lookMountBody_val = std::get_if<int64_t>(lookMountBody_attr);
        const auto* lookMountLegs_val = std::get_if<int64_t>(lookMountLegs_attr);
        const auto* lookMountFeet_val = std::get_if<int64_t>(lookMountFeet_attr);
        
        if (flags_val && dir_val && lookType_val && lookHead_val && lookBody_val && lookLegs_val &&
            lookFeet_val && lookAddon_val && lookMount_val && lookMountHead_val && lookMountBody_val &&
            lookMountLegs_val && lookMountFeet_val) {
            writer.writeU8(static_cast<uint8_t>(OtbmAttribute::PodiumOutfit));
            writer.writeU8(static_cast<uint8_t>(*flags_val));
            writer.writeU8(static_cast<uint8_t>(*dir_val));
            writer.writeU16(static_cast<uint16_t>(*lookType_val));
            writer.writeU8(static_cast<uint8_t>(*lookHead_val));
            writer.writeU8(static_cast<uint8_t>(*lookBody_val));
            writer.writeU8(static_cast<uint8_t>(*lookLegs_val));
            writer.writeU8(static_cast<uint8_t>(*lookFeet_val));
            writer.writeU8(static_cast<uint8_t>(*lookAddon_val));
            writer.writeU16(static_cast<uint16_t>(*lookMount_val));
            writer.writeU8(static_cast<uint8_t>(*lookMountHead_val));
            writer.writeU8(static_cast<uint8_t>(*lookMountBody_val));
            writer.writeU8(static_cast<uint8_t>(*lookMountLegs_val));
            writer.writeU8(static_cast<uint8_t>(*lookMountFeet_val));
        }
    }
    
    // Container items
    const auto& container_items = item->getContainerItems();
    for (const auto& contained : container_items) {
        writeItem(writer, contained.get(), version, ctx);
    }
    
    writer.endNode();
    return true;
}

bool writeTile(
    NodeFileWriteHandle& writer,
    const Domain::Position& pos,
    const Domain::Tile& tile,
    size_t& items_written,
    OtbmVersion version,
    ConversionContext& ctx
) {
    // Calculate local coordinates within 256x256 area
    uint8_t local_x = static_cast<uint8_t>(pos.x & 0xFF);
    uint8_t local_y = static_cast<uint8_t>(pos.y & 0xFF);
    
    bool is_house_tile = tile.getHouseId() > 0;
    
    if (is_house_tile) {
        writer.startNode(static_cast<uint8_t>(OtbmNode::HouseTile));
        writer.writeU8(local_x);
        writer.writeU8(local_y);
        writer.writeU32(tile.getHouseId());
    } else {
        writer.startNode(static_cast<uint8_t>(OtbmNode::Tile));
        writer.writeU8(local_x);
        writer.writeU8(local_y);
    }
    
    // Tile flags - only save map flags, not editor flags (Selected, Modified)
    // Map flags are bits 0-5 (ProtectionZone, NoPvP, NoLogout, PvpZone, Refresh)
    // Editor flags are bits 8+ (Selected=0x100, Modified=0x200)
    constexpr uint32_t MAP_FLAGS_MASK =
        static_cast<uint32_t>(Domain::TileFlag::ProtectionZone) |
        static_cast<uint32_t>(Domain::TileFlag::Deprecated) |
        static_cast<uint32_t>(Domain::TileFlag::NoPvp) |
        static_cast<uint32_t>(Domain::TileFlag::NoLogout) |
        static_cast<uint32_t>(Domain::TileFlag::PvpZone) |
        static_cast<uint32_t>(Domain::TileFlag::Refresh);
    uint32_t flags = static_cast<uint32_t>(tile.getFlags()) & MAP_FLAGS_MASK;
    
    // Combine with preserved unknown flags from opaque data
    const auto* opaque = tile.getOpaqueData();
    if (opaque && opaque->unknownMapFlags != 0) {
        flags |= opaque->unknownMapFlags;
    }
    
    if (flags != 0) {
        writer.writeU8(static_cast<uint8_t>(OtbmAttribute::TileFlags));
        writer.writeU32(flags);
    }
    
    // Write opaque tile attributes (unknown attribute bytes preserved verbatim)
    if (opaque) {
        for (const auto& oa : opaque->opaqueAttributes) {
            writer.writeU8(oa.attributeId);
            writer.writeRAW(oa.rawBytes.data(), oa.rawBytes.size());
        }
    }
    
    // Ground item - use compact format for simple items, full node for complex
    if (tile.hasGround()) {
        auto* ground = tile.getGround();
        if (ground) {
            uint32_t ground_id = convertItemId(ground->getServerId(), ctx);
            
            if (ground->isComplex() || ground_id > 0xFFFF) {
                // Complex or extended ground item - use full child node
                writeItem(writer, ground, version, ctx);
            } else {
                // Simple ground item - use compact inline format (saves ~2 bytes per item)
                writer.writeU8(static_cast<uint8_t>(OtbmAttribute::Item));
                writer.writeU16(static_cast<uint16_t>(ground_id));
            }
            items_written++;
        }
    }
    
    // Other items - always use full node format (they may have stacking, etc.)
    for (const auto& item : tile.getItems()) {
        if (item) {
            writeItem(writer, item.get(), version, ctx);
            items_written++;
        }
    }
    
    // Write opaque child nodes (unknown child node types preserved verbatim)
    if (opaque) {
        for (const auto& ocn : opaque->opaqueChildNodes) {
            writer.startNode(ocn.nodeType);
            if (!ocn.rawBytes.empty()) {
                writer.writeRAW(ocn.rawBytes.data(), ocn.rawBytes.size());
            }
            writer.endNode();
        }
    }

    // OTBM 5 TileZone child node (node 19)
    if (version == OtbmVersion::V5 && !tile.getZoneIds().empty()) {
        writer.startNode(static_cast<uint8_t>(OtbmNode::TileZone));
        const auto& zone_ids = tile.getZoneIds();
        writer.writeU16(static_cast<uint16_t>(zone_ids.size()));
        for (uint16_t zid : zone_ids) {
            writer.writeU16(zid);
        }
        writer.endNode();
    }
    
    writer.endNode();
    return true;
}

} // namespace OtbmWriterDetail

} // namespace MapEditor::IO
