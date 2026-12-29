#include "TileSnapshot.h"
#include "TileSnapshotOpaque.h"
#include "Core/FlatHashMap.h"
#include "Utils/HashUtils.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/OpaqueTileData.h"
#include "Domain/Spawn.h"
#include <type_traits>

namespace MapEditor::Domain::History {

namespace {
using Detail::readString16;
using Detail::readValue;
using Detail::writeString16;
using Detail::writeValue;

template <typename T> void write(std::vector<uint8_t> &buf, const T &value) {
  writeValue(buf, value);
}

template <typename T> T read(const uint8_t *&ptr) { return readValue<T>(ptr); }

void writeString(std::vector<uint8_t> &buf, const std::string &str) {
  writeString16(buf, str);
}

std::string readString(const uint8_t *&ptr) { return readString16(ptr); }

void serializeItem(std::vector<uint8_t> &buf, const Item *item) {
  write(buf, item->getServerId());
  write(buf, item->getClientId());
  write(buf, item->getOwnerBrushId());
  write(buf, item->getInstanceId());

  write(buf, item->getActionId());
  write(buf, item->getUniqueId());
  write(buf, item->getCount());
  write(buf, item->getCharges());
  write(buf, item->getTier());
  write(buf, item->getDuration());

  uint16_t flags = 0;
  const std::string &text = item->getText();
  const std::string &desc = item->getDescription();
  const Position *teleport = item->getTeleportDestination();
  const uint32_t depotId = item->getDepotId();
  const uint32_t doorId = item->getDoorId();
  const PodiumData *podium = item->getPodiumData();

  if (!text.empty()) flags |= 0x0001u;
  if (!desc.empty()) flags |= 0x0002u;
  if (teleport) flags |= 0x0004u;
  if (depotId != 0) flags |= 0x0008u;
  if (doorId != 0) flags |= 0x0010u;
  if (item->isContainer() && !item->getContainerItems().empty()) {
    flags |= 0x0020u;
  }
  if (item->hasOpaqueAttributes() || item->isInvalidOtbmItem()) {
    flags |= 0x0080u;
  }
  if (podium) flags |= 0x0100u;

  write(buf, flags);

  if (flags & 0x0001u) writeString(buf, text);
  if (flags & 0x0002u) writeString(buf, desc);
  if (flags & 0x0004u) {
    write(buf, static_cast<int32_t>(teleport->x));
    write(buf, static_cast<int32_t>(teleport->y));
    write(buf, teleport->z);
  }
  if (flags & 0x0008u) write(buf, depotId);
  if (flags & 0x0010u) write(buf, doorId);

  if (flags & 0x0020u) {
    const auto &containerItems = item->getContainerItems();
    write(buf, static_cast<uint16_t>(containerItems.size()));
    for (const auto &child : containerItems) {
      serializeItem(buf, child.get());
    }
  }
  if (flags & 0x0080u) {
    Detail::writeItemOpaqueAndInvalid(buf, item);
  }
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

std::unique_ptr<Item> deserializeItem(const uint8_t *&ptr) {
  const uint32_t server_id = read<uint32_t>(ptr);
  const uint32_t client_id = read<uint32_t>(ptr);
  const auto owner_brush_id = read<Core::BrushId>(ptr);
  const uint64_t instance_id = read<uint64_t>(ptr);
  auto item = std::make_unique<Item>(server_id);
  item->setClientId(client_id);
  item->setOwnerBrushId(owner_brush_id);
  if (instance_id != 0u) {
    item->setInstanceId(instance_id);
  }

  item->setActionId(read<uint16_t>(ptr));
  item->setUniqueId(read<uint16_t>(ptr));
  item->setCount(read<uint16_t>(ptr));
  item->setCharges(read<uint16_t>(ptr));
  item->setTier(read<uint8_t>(ptr));
  item->setDuration(read<uint32_t>(ptr));

  const uint16_t flags = read<uint16_t>(ptr);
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
  if (flags & 0x0020u) {
    const uint16_t count = read<uint16_t>(ptr);
    for (uint16_t i = 0; i < count; ++i) {
      item->addContainerItem(deserializeItem(ptr));
    }
  }
  if (flags & 0x0080u) {
    Detail::readItemOpaqueAndInvalid(ptr, *item);
  }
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

void serializeCreature(std::vector<uint8_t> &buf, const Creature *creature) {
  write(buf, static_cast<uint8_t>(creature ? 1 : 0));
  if (!creature) return;
  write(buf, creature->getInstanceId());
  writeString(buf, creature->name);
  write(buf, creature->spawn_time);
  write(buf, creature->direction);
  write(buf, static_cast<uint8_t>(creature->is_npc ? 1 : 0));
  write(buf, static_cast<uint8_t>(creature->weight.has_value() ? 1 : 0));
  if (creature->weight.has_value()) write(buf, *creature->weight);
  write(buf, static_cast<uint16_t>(creature->alternatives.size()));
  for (const auto &alt : creature->alternatives) {
    writeString(buf, alt.name);
    write(buf, static_cast<uint8_t>(alt.weight.has_value() ? 1 : 0));
    if (alt.weight.has_value()) write(buf, *alt.weight);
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

std::unique_ptr<Creature> deserializeCreature(const uint8_t *&ptr,
                                              const Position &pos) {
  if (!read<uint8_t>(ptr)) return nullptr;
  const uint64_t creature_instance_id = read<uint64_t>(ptr);
  std::string name = readString(ptr);
  const int32_t spawn_time = read<int32_t>(ptr);
  const int32_t direction = read<int32_t>(ptr);
  const bool is_npc = read<uint8_t>(ptr) != 0;
  auto creature =
      std::make_unique<Creature>(name, spawn_time, direction, is_npc);
  if (creature_instance_id != 0u) {
    creature->setInstanceId(creature_instance_id);
  }
  if (read<uint8_t>(ptr) != 0u) {
    creature->weight = read<uint32_t>(ptr);
  }
  const uint16_t alt_count = read<uint16_t>(ptr);
  creature->alternatives.reserve(alt_count);
  for (uint16_t i = 0; i < alt_count; ++i) {
    std::string alt_name = readString(ptr);
    std::optional<uint32_t> alt_weight;
    if (read<uint8_t>(ptr) != 0u) alt_weight = read<uint32_t>(ptr);
    const int32_t alt_spawn_time = read<int32_t>(ptr);
    const int32_t alt_direction = read<int32_t>(ptr);
    creature->alternatives.push_back(CreatureAlternative{
        std::move(alt_name), alt_weight, alt_spawn_time, alt_direction});
  }
  auto readOutfitField = [&ptr](auto &field) {
    field = read<std::remove_reference_t<decltype(field)>>(ptr);
  };
  readOutfitField(creature->outfit.lookType);
  readOutfitField(creature->outfit.lookItem);
  readOutfitField(creature->outfit.lookHead);
  readOutfitField(creature->outfit.lookBody);
  readOutfitField(creature->outfit.lookLegs);
  readOutfitField(creature->outfit.lookFeet);
  readOutfitField(creature->outfit.lookAddons);
  readOutfitField(creature->outfit.lookMount);
  readOutfitField(creature->outfit.lookMountHead);
  readOutfitField(creature->outfit.lookMountBody);
  readOutfitField(creature->outfit.lookMountLegs);
  readOutfitField(creature->outfit.lookMountFeet);
  creature->setPosition(pos);
  return creature;
}

void serializeTilePayload(const Tile *tile, const Position &pos,
                          std::vector<uint8_t> &out) {
  write(out, static_cast<uint8_t>(1));
  write(out, pos.x);
  write(out, pos.y);
  write(out, pos.z);
  write(out, static_cast<uint32_t>(tile->getFlags()));
  write(out, tile->getHouseId());
  write(out, tile->getGroundBrushId());
  write(out, tile->getOptionalBorderBrushId());
  write(out, tile->getSpawnBrushId());
  write(out, tile->getNpcSpawnBrushId());
  write(out, tile->getCreatureBrushId(false));
  write(out, tile->getCreatureBrushId(true));
  write(out, tile->getHouseBrushId());
  write(out, tile->getHouseExitBrushId());
  const auto &exit_ids = tile->getHouseExitIds();
  write(out, static_cast<uint16_t>(exit_ids.size()));
  for (uint32_t exit_id : exit_ids) write(out, exit_id);
  write(out, tile->getWaypointBrushId());
  write(out, tile->getZoneBrushId(TileFlag::ProtectionZone));
  write(out, tile->getZoneBrushId(TileFlag::NoPvp));
  write(out, tile->getZoneBrushId(TileFlag::NoLogout));
  write(out, tile->getZoneBrushId(TileFlag::PvpZone));
  write(out, tile->getZoneBrushId(TileFlag::Refresh));
  write(out, static_cast<uint8_t>(tile->hasOptionalBorder() ? 1 : 0));

  const Item *ground = tile->getGround();
  write(out, static_cast<uint8_t>(ground ? 1 : 0));
  if (ground) serializeItem(out, ground);

  const auto &items = tile->getItems();
  write(out, static_cast<uint16_t>(items.size()));
  for (const auto &item : items) serializeItem(out, item.get());

  const Spawn *spawn = tile->getSpawn();
  write(out, static_cast<uint8_t>(spawn ? 1 : 0));
  if (spawn) {
    write(out, spawn->getInstanceId());
    write(out, spawn->radius);
    write(out, static_cast<uint8_t>(spawn->kinds));
    write(out, spawn->npc_radius);
  }

  serializeCreature(out, tile->getMonster());
  serializeCreature(out, tile->getNpc());

  const InvalidZoneState *opaque = tile->getOpaqueData();
  const bool has_opaque = opaque && opaque->hasContent();
  write(out, static_cast<uint8_t>(has_opaque ? 1 : 0));
  if (has_opaque) Detail::writeInvalidZoneState(out, *opaque);
}

} // namespace

void TileSnapshot::captureInto(const Tile *tile, const Position &pos,
                               std::vector<uint8_t> &out) {
  if (!tile) return;
  serializeTilePayload(tile, pos, out);
}

void TileSnapshot::captureRaw(const Tile *tile, const Position &pos,
                              std::vector<uint8_t> &out) {
  out.clear();
  if (!tile) return;
  serializeTilePayload(tile, pos, out);
}

std::unique_ptr<Tile>
TileSnapshot::restoreFromBytes(std::span<const uint8_t> bytes) {
  if (bytes.empty()) return nullptr;
  const uint8_t *ptr = bytes.data();
  if (!read<uint8_t>(ptr)) return nullptr;

  const int32_t x = read<int32_t>(ptr);
  const int32_t y = read<int32_t>(ptr);
  const int16_t z = read<int16_t>(ptr);
  const Position pos{x, y, z};
  auto tile = std::make_unique<Tile>(pos);

  tile->setFlags(read<uint32_t>(ptr));
  tile->setHouseId(read<uint32_t>(ptr));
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
  tile->setOptionalBorder(read<uint8_t>(ptr) != 0);

  if (read<uint8_t>(ptr) != 0) {
    tile->setGround(deserializeItem(ptr));
  }
  tile->setGroundBrushId(savedGroundBrushId);

  const uint16_t item_count = read<uint16_t>(ptr);
  for (uint16_t i = 0; i < item_count; ++i) {
    tile->addItemDirect(deserializeItem(ptr));
  }

  if (read<uint8_t>(ptr) != 0) {
    const uint64_t spawn_instance_id = read<uint64_t>(ptr);
    const int32_t radius = read<int32_t>(ptr);
    const auto kinds = static_cast<SpawnKind>(read<uint8_t>(ptr));
    const int32_t npc_radius = read<int32_t>(ptr);
    auto spawn = std::make_unique<Spawn>(pos, radius, kinds, npc_radius);
    if (spawn_instance_id != 0u) spawn->setInstanceId(spawn_instance_id);
    tile->setSpawn(std::move(spawn));
    tile->setSpawnBrushId(savedSpawnBrushId);
    tile->setNpcSpawnBrushId(savedNpcSpawnBrushId);
  }

  if (auto monster = deserializeCreature(ptr, pos)) {
    tile->setMonster(std::move(monster));
    tile->setCreatureBrushId(false, savedMonsterBrushId);
  }
  if (auto npc = deserializeCreature(ptr, pos)) {
    tile->setNpc(std::move(npc));
    tile->setCreatureBrushId(true, savedNpcBrushId);
  }

  if (read<uint8_t>(ptr) != 0) {
    tile->setOpaqueData(Detail::readInvalidZoneState(ptr));
  }
  return tile;
}

uint64_t TileSnapshot::computeVisualContentHash(const Tile *tile) noexcept {
  uint64_t h = Utils::kFnv64OffsetBasis;
  auto mix = [&h](uint64_t v) noexcept { h = Utils::fnv1a64Mix(h, v); };

  if (tile) {
    if (const Item *g = tile->getGround()) {
      mix(2u);
      mix(g->getServerId());
      mix(static_cast<uint16_t>(g->getSubtype()));
    }

    uint64_t item_sum = 0u;
    uint64_t item_xor = 0u;
    uint32_t item_count = 0u;
    for (const auto &it : tile->getItems()) {
      if (!it) continue;
      ++item_count;
      const uint64_t key =
          (static_cast<uint64_t>(it->getServerId()) << 16u) |
          static_cast<uint16_t>(it->getSubtype());
      const uint64_t kh = Core::splitMix64(key ^ 0x9E3779B97F4A7C15ULL);
      item_sum += kh;
      item_xor ^= Core::splitMix64(kh + 1u);
    }
    if (item_count > 0u) {
      mix(3u);
      mix(item_count);
      mix(item_sum);
      mix(item_xor);
    }

    auto mixCreature = [&](uint64_t tag, const Creature *c) noexcept {
      if (!c) return;
      mix(tag);
      Utils::fnv1a64MixString(h, c->name);
      mix(static_cast<uint64_t>(c->direction));
      mix(c->is_npc ? 1u : 0u);
      mix(c->outfit.lookType);
      mix(c->outfit.lookItem);
    };
    mixCreature(4u, tile->getMonster());
    mixCreature(5u, tile->getNpc());
  }

  return h;
}

} // namespace MapEditor::Domain::History
