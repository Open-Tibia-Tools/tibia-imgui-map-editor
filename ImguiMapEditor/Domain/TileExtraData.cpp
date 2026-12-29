#include "TileExtraData.h"
#include "OpaqueTileData.h"
#include "Tile.h"
#include <algorithm>
#include <memory>
#include <utility>

namespace MapEditor {
namespace Domain {

namespace {

bool spawnsEqual(const Spawn *s1, const Spawn *s2) noexcept {
  if (!s1 && !s2) {
    return true;
  }
  if (!s1 || !s2) {
    return false;
  }
  return s1->radius == s2->radius && s1->kinds == s2->kinds &&
         s1->npc_radius == s2->npc_radius;
}

bool creaturesEqual(const Creature *c1, const Creature *c2) {
  if (!c1 && !c2) {
    return true;
  }
  if (!c1 || !c2) {
    return false;
  }
  return c1->name == c2->name && c1->spawn_time == c2->spawn_time &&
         c1->direction == c2->direction && c1->is_npc == c2->is_npc &&
         c1->weight == c2->weight && c1->alternatives == c2->alternatives &&
         c1->outfit == c2->outfit;
}

} // namespace

TileExtraData::TileExtraData() = default;
TileExtraData::~TileExtraData() = default;
TileExtraData::TileExtraData(TileExtraData &&) noexcept = default;
TileExtraData &TileExtraData::operator=(TileExtraData &&) noexcept = default;

bool TileExtraData::hasHouseExit(uint32_t house_id) const noexcept {
  if (house_id == 0) {
    return false;
  }
  return std::find(house_exit_ids.begin(), house_exit_ids.end(), house_id) !=
         house_exit_ids.end();
}

bool TileExtraData::addHouseExitId(uint32_t house_id) {
  if (house_id == 0) {
    return false;
  }
  if (std::find(house_exit_ids.begin(), house_exit_ids.end(), house_id) !=
      house_exit_ids.end()) {
    return false;
  }
  house_exit_ids.push_back(house_id);
  return true;
}

bool TileExtraData::removeHouseExitId(uint32_t house_id) {
  if (house_id == 0) {
    return false;
  }
  const size_t erased = std::erase(house_exit_ids, house_id);
  if (erased == 0) {
    return false;
  }
  if (house_exit_ids.empty()) {
    house_exit_brush_id = Core::InvalidBrushId;
  }
  return true;
}

bool TileExtraData::clearHouseExitIds() noexcept {
  if (house_exit_ids.empty()) {
    return false;
  }
  house_exit_ids.clear();
  house_exit_brush_id = Core::InvalidBrushId;
  return true;
}

const std::vector<uint32_t> &TileExtraData::emptyHouseExitIds() noexcept {
  static const std::vector<uint32_t> kEmpty;
  return kEmpty;
}

Core::BrushId TileExtraData::getZoneBrushId(TileFlag flag) const noexcept {
  switch (flag) {
  case TileFlag::ProtectionZone:
    return protection_zone_brush_id;
  case TileFlag::NoPvp:
    return no_pvp_brush_id;
  case TileFlag::NoLogout:
    return no_logout_brush_id;
  case TileFlag::PvpZone:
    return pvp_zone_brush_id;
  case TileFlag::Refresh:
    return refresh_brush_id;
  case TileFlag::None:
  case TileFlag::Deprecated:
    return Core::InvalidBrushId;
  }
  return Core::InvalidBrushId;
}

void TileExtraData::setZoneBrushId(TileFlag flag,
                                   Core::BrushId brush_id) noexcept {
  switch (flag) {
  case TileFlag::ProtectionZone:
    protection_zone_brush_id = brush_id;
    break;
  case TileFlag::NoPvp:
    no_pvp_brush_id = brush_id;
    break;
  case TileFlag::NoLogout:
    no_logout_brush_id = brush_id;
    break;
  case TileFlag::PvpZone:
    pvp_zone_brush_id = brush_id;
    break;
  case TileFlag::Refresh:
    refresh_brush_id = brush_id;
    break;
  case TileFlag::None:
  case TileFlag::Deprecated:
    break;
  }
}

bool TileExtraData::hasOpaqueContent() const noexcept {
  return opaque_data && opaque_data->hasContent();
}

bool TileExtraData::mergeOpaqueMapFlags(uint32_t current_known_flags,
                                        uint32_t raw_flags,
                                        uint32_t unknown_bits) {
  if (!opaque_data) {
    opaque_data = std::make_unique<InvalidZoneState>();
  }
  const uint32_t next_raw =
      opaque_data->rawMapFlags | current_known_flags | raw_flags;
  const uint32_t next_unknown = opaque_data->unknownMapFlags | unknown_bits;
  if (next_raw == opaque_data->rawMapFlags &&
      next_unknown == opaque_data->unknownMapFlags) {
    return false;
  }
  opaque_data->rawMapFlags = next_raw;
  opaque_data->unknownMapFlags = next_unknown;
  return true;
}

const Creature *
TileExtraData::findCreatureByInstanceId(uint64_t instance_id) const noexcept {
  if (instance_id == 0u) {
    return nullptr;
  }
  if (monster && monster->getInstanceId() == instance_id) {
    return monster.get();
  }
  if (npc && npc->getInstanceId() == instance_id) {
    return npc.get();
  }
  return nullptr;
}

Creature *
TileExtraData::findCreatureByInstanceId(uint64_t instance_id) noexcept {
  if (instance_id == 0u) {
    return nullptr;
  }
  if (monster && monster->getInstanceId() == instance_id) {
    return monster.get();
  }
  if (npc && npc->getInstanceId() == instance_id) {
    return npc.get();
  }
  return nullptr;
}

void TileExtraData::clearSpawn() noexcept {
  spawn.reset();
  spawn_brush_id = Core::InvalidBrushId;
  npc_spawn_brush_id = Core::InvalidBrushId;
}

std::unique_ptr<Spawn> TileExtraData::takeSpawn() noexcept {
  spawn_brush_id = Core::InvalidBrushId;
  npc_spawn_brush_id = Core::InvalidBrushId;
  return std::move(spawn);
}

void TileExtraData::setCreatureSlot(bool is_npc,
                                    std::unique_ptr<Creature> creature) noexcept {
  auto &slot = is_npc ? npc : monster;
  if (creature) {
    slot = std::move(creature);
  } else {
    slot.reset();
    (is_npc ? npc_brush_id : creature_brush_id) = Core::InvalidBrushId;
  }
}

std::unique_ptr<Creature> TileExtraData::takeCreature(bool is_npc) noexcept {
  auto &slot = is_npc ? npc : monster;
  if (!slot) {
    return nullptr;
  }
  (is_npc ? npc_brush_id : creature_brush_id) = Core::InvalidBrushId;
  return std::move(slot);
}

uint8_t TileExtraData::clearAllCreatures() noexcept {
  const uint8_t count = getCreatureCount();
  if (count == 0) {
    return 0;
  }
  monster.reset();
  npc.reset();
  creature_brush_id = Core::InvalidBrushId;
  npc_brush_id = Core::InvalidBrushId;
  return count;
}

std::unique_ptr<TileExtraData> TileExtraData::clone() const {
  auto dst = std::make_unique<TileExtraData>();
  dst->ground_brush_id = ground_brush_id;
  dst->optional_border_brush_id = optional_border_brush_id;
  dst->spawn_brush_id = spawn_brush_id;
  dst->npc_spawn_brush_id = npc_spawn_brush_id;
  dst->creature_brush_id = creature_brush_id;
  dst->npc_brush_id = npc_brush_id;
  dst->house_brush_id = house_brush_id;
  dst->house_exit_brush_id = house_exit_brush_id;
  dst->house_exit_ids = house_exit_ids;
  dst->waypoint_brush_id = waypoint_brush_id;
  dst->protection_zone_brush_id = protection_zone_brush_id;
  dst->no_pvp_brush_id = no_pvp_brush_id;
  dst->no_logout_brush_id = no_logout_brush_id;
  dst->pvp_zone_brush_id = pvp_zone_brush_id;
  dst->refresh_brush_id = refresh_brush_id;
  if (spawn) {
    dst->spawn = std::make_unique<Spawn>(*spawn);
  }
  if (monster) {
    dst->monster = std::make_unique<Creature>(*monster);
  }
  if (npc) {
    dst->npc = std::make_unique<Creature>(*npc);
  }
  if (opaque_data) {
    dst->opaque_data = std::make_unique<InvalidZoneState>(*opaque_data);
  }
  return dst;
}

bool TileExtraData::hasSameState(const TileExtraData *lhs,
                                 const TileExtraData *rhs) {
  if (lhs == rhs) {
    return true;
  }
  static const TileExtraData kDefault;
  const TileExtraData &a = lhs ? *lhs : kDefault;
  const TileExtraData &b = rhs ? *rhs : kDefault;

  if (a.ground_brush_id != b.ground_brush_id ||
      a.optional_border_brush_id != b.optional_border_brush_id ||
      a.spawn_brush_id != b.spawn_brush_id ||
      a.npc_spawn_brush_id != b.npc_spawn_brush_id ||
      a.creature_brush_id != b.creature_brush_id ||
      a.npc_brush_id != b.npc_brush_id ||
      a.house_brush_id != b.house_brush_id ||
      a.house_exit_brush_id != b.house_exit_brush_id ||
      a.house_exit_ids != b.house_exit_ids ||
      a.waypoint_brush_id != b.waypoint_brush_id ||
      a.protection_zone_brush_id != b.protection_zone_brush_id ||
      a.no_pvp_brush_id != b.no_pvp_brush_id ||
      a.no_logout_brush_id != b.no_logout_brush_id ||
      a.pvp_zone_brush_id != b.pvp_zone_brush_id ||
      a.refresh_brush_id != b.refresh_brush_id) {
    return false;
  }

  const bool has_op1 = a.hasOpaqueContent();
  const bool has_op2 = b.hasOpaqueContent();
  if (has_op1 != has_op2) {
    return false;
  }
  if (has_op1 && !(*a.opaque_data == *b.opaque_data)) {
    return false;
  }

  if (!spawnsEqual(a.spawn.get(), b.spawn.get())) {
    return false;
  }

  return creaturesEqual(a.monster.get(), b.monster.get()) &&
         creaturesEqual(a.npc.get(), b.npc.get());
}

} // namespace Domain
} // namespace MapEditor
