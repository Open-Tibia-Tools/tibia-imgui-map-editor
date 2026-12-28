#include "TileSnapshot.h"
#include "TileSnapshotOpaque.h"
#include "../Item.h"
#include "../OpaqueTileData.h"
#include "../Spawn.h"
#include "../Creature.h"

namespace MapEditor::Domain::History {

// Binary serialization format:
// [has_data: 1 byte]
// [Position: 10 bytes (x:4, y:4, z:2)]
// [flags: 4 bytes]
// [house_id: 4 bytes]
// [optional_border: 1 byte]
// [has_ground: 1 byte]
// [ground_server_id: 2 bytes] (if has_ground)
// [ground_client_id: 2 bytes] (if has_ground)
// [item_count: 2 bytes]
// [items: variable]
// [has_spawn: 1 byte]
// [spawn_data: variable] (if has_spawn)
// [has_creature: 1 byte]
// [creature_data: variable] (if has_creature)
// [has_opaque: 1 byte]
// [opaque_data: variable] (if has_opaque)

namespace {
using Detail::readString16;
using Detail::readValue;
using Detail::writeString16;
using Detail::writeValue;

template<typename T>
void write(std::vector<uint8_t>& buf, const T& value) {
    writeValue(buf, value);
}

template<typename T>
T read(const uint8_t*& ptr) {
    return readValue<T>(ptr);
}

void writeString(std::vector<uint8_t>& buf, const std::string& str) {
    writeString16(buf, str);
}

std::string readString(const uint8_t*& ptr) {
    return readString16(ptr);
}

void serializeItem(std::vector<uint8_t>& buf, const Item* item) {
    // Core IDs
    write(buf, item->getServerId());
    write(buf, item->getClientId());
    write(buf, item->getOwnerBrushId());
    write(buf, item->getInstanceId());
    
    // ItemData inline properties
    write(buf, item->getActionId());
    write(buf, item->getUniqueId());
    write(buf, item->getCount());
    write(buf, item->getCharges());
    write(buf, item->getTier());
    write(buf, item->getDuration());
    
    // Extended attribute flags (what optional data follows)
    uint16_t flags = 0;
    const std::string& text = item->getText();
    const std::string& desc = item->getDescription();
    const Position* teleport = item->getTeleportDestination();
    const uint32_t depotId = item->getDepotId();
    const uint32_t doorId = item->getDoorId();
    const PodiumData* podium = item->getPodiumData();
    
    if (!text.empty()) flags |= 0x0001u;
    if (!desc.empty()) flags |= 0x0002u;
    if (teleport) flags |= 0x0004u;
    if (depotId != 0) flags |= 0x0008u;
    if (doorId != 0) flags |= 0x0010u;
    if (item->isContainer() && !item->getContainerItems().empty()) flags |= 0x0020u;
    if (item->hasOpaqueAttributes() || item->isInvalidOtbmItem()) flags |= 0x0080u;
    if (podium) flags |= 0x0100u;
    
    write(buf, flags);
    
    // Write optional extended data
    if (flags & 0x0001u) writeString(buf, text);
    if (flags & 0x0002u) writeString(buf, desc);
    if (flags & 0x0004u) {
        write(buf, static_cast<int32_t>(teleport->x));
        write(buf, static_cast<int32_t>(teleport->y));
        write(buf, teleport->z);
    }
    if (flags & 0x0008u) write(buf, depotId);
    if (flags & 0x0010u) write(buf, doorId);
    
    // Container items (recursive)
    if (flags & 0x0020u) {
        const auto& containerItems = item->getContainerItems();
        write(buf, static_cast<uint16_t>(containerItems.size()));
        for (const auto& child : containerItems) {
            serializeItem(buf, child.get());
        }
    }

    // Unknown item attributes & invalid OTBM payload
    if (flags & 0x0080u) {
        Detail::writeItemOpaqueAndInvalid(buf, item);
    }

    // Typed Podium display data
    if (flags & 0x0100u) {
        write(buf, podium->direction);
        write(buf, static_cast<uint8_t>(podium->show_platform ? 1u : 0u));
        write(buf, static_cast<uint8_t>(podium->show_outfit ? 1u : 0u));
        write(buf, static_cast<uint8_t>(podium->show_mount ? 1u : 0u));
        write(buf, podium->look_type);
        write(buf, podium->look_head);
        write(buf, podium->look_body);
        write(buf, podium->look_legs);
        write(buf, podium->look_feet);
        write(buf, podium->look_addon);
        write(buf, podium->look_mount);
        write(buf, podium->mount_head);
        write(buf, podium->mount_body);
        write(buf, podium->mount_legs);
        write(buf, podium->mount_feet);
    }
}

std::unique_ptr<Item> deserializeItem(const uint8_t*& ptr) {
    // Core IDs
    uint32_t server_id = read<uint32_t>(ptr);
    uint32_t client_id = read<uint32_t>(ptr);
    auto owner_brush_id = read<Core::BrushId>(ptr);
    uint64_t instance_id = read<uint64_t>(ptr);
    auto item = std::make_unique<Item>(server_id);
    item->setClientId(client_id);
    item->setOwnerBrushId(owner_brush_id);
    if (instance_id != 0u) {
        item->setInstanceId(instance_id);
    }
    
    // ItemData inline properties + uint32_t duration
    item->setActionId(read<uint16_t>(ptr));
    item->setUniqueId(read<uint16_t>(ptr));
    item->setCount(read<uint16_t>(ptr));
    item->setCharges(read<uint16_t>(ptr));
    item->setTier(read<uint8_t>(ptr));
    item->setDuration(read<uint32_t>(ptr));
    
    // Extended attribute flags
    const uint16_t flags = read<uint16_t>(ptr);
    
    // Read optional extended data
    if (flags & 0x0001u) item->setText(readString(ptr));
    if (flags & 0x0002u) item->setDescription(readString(ptr));
    if (flags & 0x0004u) {
        Position dest;
        dest.x = read<int32_t>(ptr);
        dest.y = read<int32_t>(ptr);
        dest.z = read<int16_t>(ptr);
        item->setTeleportDestination(dest);
    }
    if (flags & 0x0008u) item->setDepotId(read<uint32_t>(ptr));
    if (flags & 0x0010u) item->setDoorId(read<uint32_t>(ptr));
    
    // Container items (recursive)
    if (flags & 0x0020u) {
        uint16_t count = read<uint16_t>(ptr);
        for (uint16_t i = 0; i < count; ++i) {
            item->addContainerItem(deserializeItem(ptr));
        }
    }

    // Unknown item attributes & invalid OTBM payload
    if (flags & 0x0080u) {
        Detail::readItemOpaqueAndInvalid(ptr, *item);
    }

    // Typed Podium display data
    if (flags & 0x0100u) {
        PodiumData podium;
        podium.direction = read<uint8_t>(ptr);
        podium.show_platform = read<uint8_t>(ptr) != 0u;
        podium.show_outfit = read<uint8_t>(ptr) != 0u;
        podium.show_mount = read<uint8_t>(ptr) != 0u;
        podium.look_type = read<uint16_t>(ptr);
        podium.look_head = read<uint8_t>(ptr);
        podium.look_body = read<uint8_t>(ptr);
        podium.look_legs = read<uint8_t>(ptr);
        podium.look_feet = read<uint8_t>(ptr);
        podium.look_addon = read<uint8_t>(ptr);
        podium.look_mount = read<uint16_t>(ptr);
        podium.mount_head = read<uint8_t>(ptr);
        podium.mount_body = read<uint8_t>(ptr);
        podium.mount_legs = read<uint8_t>(ptr);
        podium.mount_feet = read<uint8_t>(ptr);
        item->setPodiumData(podium);
    }
    
    return item;
}

void serializeCreature(std::vector<uint8_t>& buf, const Creature* creature) {
    write(buf, static_cast<uint8_t>(creature ? 1 : 0));
    if (!creature) {
        return;
    }
    write(buf, creature->getInstanceId());
    writeString(buf, creature->name);
    write(buf, creature->spawn_time);
    write(buf, creature->direction);
    write(buf, static_cast<uint8_t>(creature->is_npc ? 1 : 0));
    write(buf, static_cast<uint8_t>(creature->weight.has_value() ? 1 : 0));
    if (creature->weight.has_value()) {
        write(buf, *creature->weight);
    }
    write(buf, static_cast<uint16_t>(creature->alternatives.size()));
    for (const auto& alt : creature->alternatives) {
        writeString(buf, alt.name);
        write(buf, static_cast<uint8_t>(alt.weight.has_value() ? 1 : 0));
        if (alt.weight.has_value()) {
            write(buf, *alt.weight);
        }
        write(buf, alt.spawn_time);
        write(buf, alt.direction);
    }
    write(buf, creature->outfit.lookType);
    write(buf, creature->outfit.lookItem);
    write(buf, creature->outfit.lookHead);
    write(buf, creature->outfit.lookBody);
    write(buf, creature->outfit.lookLegs);
    write(buf, creature->outfit.lookFeet);
    write(buf, creature->outfit.lookAddons);
    write(buf, creature->outfit.lookMount);
    write(buf, creature->outfit.lookMountHead);
    write(buf, creature->outfit.lookMountBody);
    write(buf, creature->outfit.lookMountLegs);
    write(buf, creature->outfit.lookMountFeet);
}

std::unique_ptr<Creature> deserializeCreature(const uint8_t*& ptr, const Position& pos) {
    if (!read<uint8_t>(ptr)) {
        return nullptr;
    }
    uint64_t creature_instance_id = read<uint64_t>(ptr);
    std::string name = readString(ptr);
    int32_t spawn_time = read<int32_t>(ptr);
    int32_t direction = read<int32_t>(ptr);
    bool is_npc = read<uint8_t>(ptr) != 0;
    auto creature = std::make_unique<Creature>(name, spawn_time, direction, is_npc);
    if (creature_instance_id != 0u) {
        creature->setInstanceId(creature_instance_id);
    }
    if (read<uint8_t>(ptr) != 0u) {
        creature->weight = read<uint32_t>(ptr);
    }
    uint16_t alt_count = read<uint16_t>(ptr);
    creature->alternatives.reserve(alt_count);
    for (uint16_t i = 0; i < alt_count; ++i) {
        std::string alt_name = readString(ptr);
        std::optional<uint32_t> alt_weight;
        if (read<uint8_t>(ptr) != 0u) {
            alt_weight = read<uint32_t>(ptr);
        }
        int32_t alt_spawn_time = read<int32_t>(ptr);
        int32_t alt_direction = read<int32_t>(ptr);
        creature->alternatives.push_back(CreatureAlternative{
            std::move(alt_name), alt_weight, alt_spawn_time, alt_direction});
    }
    creature->outfit.lookType = read<uint16_t>(ptr);
    creature->outfit.lookItem = read<uint16_t>(ptr);
    creature->outfit.lookHead = read<uint16_t>(ptr);
    creature->outfit.lookBody = read<uint16_t>(ptr);
    creature->outfit.lookLegs = read<uint16_t>(ptr);
    creature->outfit.lookFeet = read<uint16_t>(ptr);
    creature->outfit.lookAddons = read<uint16_t>(ptr);
    creature->outfit.lookMount = read<uint16_t>(ptr);
    creature->outfit.lookMountHead = read<uint16_t>(ptr);
    creature->outfit.lookMountBody = read<uint16_t>(ptr);
    creature->outfit.lookMountLegs = read<uint16_t>(ptr);
    creature->outfit.lookMountFeet = read<uint16_t>(ptr);
    creature->setPosition(pos);
    return creature;
}

} // anonymous namespace

TileSnapshot TileSnapshot::capture(const Tile* tile, const Position& pos) {
    TileSnapshot snapshot;
    snapshot.position_ = pos;
    
    if (!tile) {
        // Empty tile - no data needed
        return snapshot;
    }
    
    snapshot.serializeTile(tile);
    return snapshot;
}

void TileSnapshot::serializeTile(const Tile* tile) {
    data_.clear();
    data_.reserve(256);  // Pre-allocate reasonable size
    
    // Marker that we have data
    write(data_, static_cast<uint8_t>(1));
    
    // Position
    write(data_, position_.x);
    write(data_, position_.y);
    write(data_, position_.z);
    
    // Flags
    write(data_, static_cast<uint32_t>(tile->getFlags()));
    
    // House ID
    write(data_, tile->getHouseId());
    write(data_, tile->getGroundBrushId());
    write(data_, tile->getOptionalBorderBrushId());
    write(data_, tile->getSpawnBrushId());
    write(data_, tile->getNpcSpawnBrushId());
    write(data_, tile->getCreatureBrushId(false));
    write(data_, tile->getCreatureBrushId(true));
    write(data_, tile->getHouseBrushId());
    write(data_, tile->getHouseExitBrushId());
    const auto& exit_ids = tile->getHouseExitIds();
    write(data_, static_cast<uint16_t>(exit_ids.size()));
    for (uint32_t exit_id : exit_ids) {
        write(data_, exit_id);
    }
    write(data_, tile->getWaypointBrushId());
    write(data_, tile->getZoneBrushId(TileFlag::ProtectionZone));
    write(data_, tile->getZoneBrushId(TileFlag::NoPvp));
    write(data_, tile->getZoneBrushId(TileFlag::NoLogout));
    write(data_, tile->getZoneBrushId(TileFlag::PvpZone));
    write(data_, tile->getZoneBrushId(TileFlag::Refresh));

    // Optional border marker
    write(data_, static_cast<uint8_t>(tile->hasOptionalBorder() ? 1 : 0));
    
    // Ground item
    const Item* ground = tile->getGround();
    write(data_, static_cast<uint8_t>(ground ? 1 : 0));
    if (ground) {
        serializeItem(data_, ground);
    }
    
    // Stacked items
    const auto& items = tile->getItems();
    write(data_, static_cast<uint16_t>(items.size()));
    for (const auto& item : items) {
        serializeItem(data_, item.get());
    }

    // Spawn
    const Spawn* spawn = tile->getSpawn();
    write(data_, static_cast<uint8_t>(spawn ? 1 : 0));
    if (spawn) {
        write(data_, spawn->getInstanceId());
        write(data_, spawn->radius);  // Use public member
        write(data_, static_cast<uint8_t>(spawn->kinds));
        write(data_, spawn->npc_radius);
    }
    
    // Creatures (independent Monster and NPC slots)
    serializeCreature(data_, tile->getMonster());
    serializeCreature(data_, tile->getNpc());

    // Opaque OTBM tile state
    const InvalidZoneState* opaque = tile->getOpaqueData();
    const bool has_opaque = opaque && opaque->hasContent();
    write(data_, static_cast<uint8_t>(has_opaque ? 1 : 0));
    if (has_opaque) {
        Detail::writeInvalidZoneState(data_, *opaque);
    }
}

std::unique_ptr<Tile> TileSnapshot::restore() const {
    return deserializeTile();
}

std::unique_ptr<Tile> TileSnapshot::deserializeTile() const {
    if (data_.empty()) {
        return nullptr;  // Empty tile
    }
    
    const uint8_t* ptr = data_.data();
    
    // Check marker
    uint8_t has_data = read<uint8_t>(ptr);
    if (!has_data) {
        return nullptr;
    }
    
    // Position
    int32_t x = read<int32_t>(ptr);
    int32_t y = read<int32_t>(ptr);
    int16_t z = read<int16_t>(ptr);
    Position pos{x, y, z};
    
    auto tile = std::make_unique<Tile>(pos);
    
    // Flags
    uint32_t flags = read<uint32_t>(ptr);
    tile->setFlags(flags);
    
    // House ID
    uint32_t house_id = read<uint32_t>(ptr);
    tile->setHouseId(house_id);
    const auto savedGroundBrushId = read<Core::BrushId>(ptr);
    tile->setOptionalBorderBrushId(read<Core::BrushId>(ptr));
    const auto savedSpawnBrushId = read<Core::BrushId>(ptr);
    const auto savedNpcSpawnBrushId = read<Core::BrushId>(ptr);
    const auto savedMonsterBrushId = read<Core::BrushId>(ptr);
    const auto savedNpcBrushId = read<Core::BrushId>(ptr);
    tile->setSpawnBrushId(savedSpawnBrushId);
    tile->setNpcSpawnBrushId(savedNpcSpawnBrushId);
    tile->setCreatureBrushId(false, savedMonsterBrushId);
    tile->setCreatureBrushId(true, savedNpcBrushId);
    tile->setHouseBrushId(read<Core::BrushId>(ptr));
    tile->setHouseExitBrushId(read<Core::BrushId>(ptr));
    const uint16_t exit_count = read<uint16_t>(ptr);
    for (uint16_t i = 0; i < exit_count; ++i) {
        tile->addHouseExitId(read<uint32_t>(ptr));
    }
    tile->setWaypointBrushId(read<Core::BrushId>(ptr));
    tile->setZoneBrushId(TileFlag::ProtectionZone, read<Core::BrushId>(ptr));
    tile->setZoneBrushId(TileFlag::NoPvp, read<Core::BrushId>(ptr));
    tile->setZoneBrushId(TileFlag::NoLogout, read<Core::BrushId>(ptr));
    tile->setZoneBrushId(TileFlag::PvpZone, read<Core::BrushId>(ptr));
    tile->setZoneBrushId(TileFlag::Refresh, read<Core::BrushId>(ptr));

    // Optional border
    uint8_t has_optional_border = read<uint8_t>(ptr);
    tile->setOptionalBorder(has_optional_border != 0);
    
    // Ground item
    uint8_t has_ground = read<uint8_t>(ptr);
    if (has_ground) {
        tile->setGround(deserializeItem(ptr));
    }
    tile->setGroundBrushId(savedGroundBrushId);
    
    // Stacked items - use addItemDirect to preserve exact order (no sorting)
    uint16_t item_count = read<uint16_t>(ptr);
    for (uint16_t i = 0; i < item_count; ++i) {
        auto item = deserializeItem(ptr);
        tile->addItemDirect(std::move(item));  // Direct append, no sorting
    }

    // Spawn
    uint8_t has_spawn = read<uint8_t>(ptr);
    if (has_spawn) {
        uint64_t spawn_instance_id = read<uint64_t>(ptr);
        int32_t radius = read<int32_t>(ptr);
        auto kinds = static_cast<SpawnKind>(read<uint8_t>(ptr));
        int32_t npc_radius = read<int32_t>(ptr);
        auto spawn = std::make_unique<Spawn>(pos, radius, kinds, npc_radius);
        if (spawn_instance_id != 0u) {
            spawn->setInstanceId(spawn_instance_id);
        }
        tile->setSpawn(std::move(spawn));
        tile->setSpawnBrushId(savedSpawnBrushId);
        tile->setNpcSpawnBrushId(savedNpcSpawnBrushId);
    }
    
    // Creatures (independent Monster and NPC slots)
    if (auto monster = deserializeCreature(ptr, pos)) {
        tile->setMonster(std::move(monster));
        tile->setCreatureBrushId(false, savedMonsterBrushId);
    }
    if (auto npc = deserializeCreature(ptr, pos)) {
        tile->setNpc(std::move(npc));
        tile->setCreatureBrushId(true, savedNpcBrushId);
    }

    // Opaque OTBM tile state
    uint8_t has_opaque = read<uint8_t>(ptr);
    if (has_opaque) {
        tile->setOpaqueData(Detail::readInvalidZoneState(ptr));
    }
    
    return tile;
}

size_t TileSnapshot::memsize() const {
    return sizeof(*this) + data_.capacity();
}

} // namespace MapEditor::Domain::History
