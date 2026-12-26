#include "Services/Properties/PropertyPlanner.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

namespace MapEditor::Services::Properties::PropertyPlanner {

namespace {

constexpr std::array<std::string_view, 6> kMirroredV4Keys = {
    "aid", "uid", "text", "desc", "tier", "charges",
};

[[nodiscard]] constexpr uint8_t clampColor(uint8_t c) noexcept {
  return std::min<uint8_t>(c, static_cast<uint8_t>(kMaxOutfitColor));
}

[[nodiscard]] Domain::PodiumData
clampPodiumData(const Domain::PodiumData &p) noexcept {
  return Domain::PodiumData{
      .direction = std::min<uint8_t>(p.direction, static_cast<uint8_t>(kMaxDirection)),
      .show_platform = p.show_platform,
      .show_outfit = p.show_outfit,
      .show_mount = p.show_mount,
      .look_type = p.look_type,
      .look_head = clampColor(p.look_head),
      .look_body = clampColor(p.look_body),
      .look_legs = clampColor(p.look_legs),
      .look_feet = clampColor(p.look_feet),
      .look_addon = std::min<uint8_t>(p.look_addon, static_cast<uint8_t>(kMaxOutfitAddon)),
      .look_mount = p.look_mount,
      .mount_head = clampColor(p.mount_head),
      .mount_body = clampColor(p.mount_body),
      .mount_legs = clampColor(p.mount_legs),
      .mount_feet = clampColor(p.mount_feet),
  };
}

[[nodiscard]] Domain::Position clampTeleportDest(const Domain::Position &pos,
                                                 uint16_t width,
                                                 uint16_t height) noexcept {
  const int32_t max_x = width > 0 ? static_cast<int32_t>(width - 1u) : Config::Map::MAX_SIZE;
  const int32_t max_y = height > 0 ? static_cast<int32_t>(height - 1u) : Config::Map::MAX_SIZE;
  return Domain::Position{
      std::clamp<int32_t>(pos.x, 0, max_x),
      std::clamp<int32_t>(pos.y, 0, max_y),
      static_cast<int16_t>(std::clamp<int32_t>(
          pos.z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR)),
  };
}

[[nodiscard]] bool hasStaleMirroredInt(const Domain::Item &item,
                                       std::string_view key,
                                       int64_t expected) noexcept {
  const auto *attr = item.getGenericAttribute(key);
  if (!attr) return false;
  const auto *val = std::get_if<int64_t>(attr);
  return !val || *val != expected;
}

[[nodiscard]] bool hasStaleMirroredString(const Domain::Item &item,
                                          std::string_view key,
                                          std::string_view expected) noexcept {
  const auto *attr = item.getGenericAttribute(key);
  if (!attr) return false;
  const auto *val = std::get_if<std::string>(attr);
  return !val || *val != expected;
}

[[nodiscard]] const Domain::Item *
findItemRecursiveConst(const Domain::Item *item, uint64_t instance_id,
                       std::vector<uint64_t> *out_path) noexcept {
  if (!item) return nullptr;
  if (item->getInstanceId() == instance_id) return item;
  if (!item->isContainer()) return nullptr;
  if (out_path) out_path->push_back(item->getInstanceId());
  for (const auto &child : item->getContainerItems()) {
    if (const auto *found = findItemRecursiveConst(child.get(), instance_id, out_path)) {
      return found;
    }
  }
  if (out_path) out_path->pop_back();
  return nullptr;
}

[[nodiscard]] Domain::Item *
findItemRecursiveMutable(Domain::Item *item, uint64_t instance_id) noexcept {
  if (!item) return nullptr;
  if (item->getInstanceId() == instance_id) return item;
  if (!item->isContainer()) return nullptr;
  for (const auto &child : std::as_const(*item).getContainerItems()) {
    if (auto *found = findItemRecursiveMutable(child.get(), instance_id)) {
      return found;
    }
  }
  return nullptr;
}

} // namespace

const Domain::Item *
findItemByInstanceId(const Domain::Tile &tile, uint64_t instance_id,
                     std::vector<uint64_t> *out_container_path) noexcept {
  if (instance_id == 0u) return nullptr;
  if (out_container_path) out_container_path->clear();
  if (const auto *found = findItemRecursiveConst(tile.getGround(), instance_id,
                                                 out_container_path)) {
    return found;
  }
  for (const auto &item : tile.getItems()) {
    if (out_container_path) out_container_path->clear();
    if (const auto *found = findItemRecursiveConst(item.get(), instance_id,
                                                   out_container_path)) {
      return found;
    }
  }
  if (out_container_path) out_container_path->clear();
  return nullptr;
}

Domain::Item *findItemByInstanceIdMutable(Domain::Tile &tile,
                                          uint64_t instance_id) noexcept {
  if (instance_id == 0u) return nullptr;
  if (auto *found = findItemRecursiveMutable(tile.getGround(), instance_id)) {
    return found;
  }
  for (const auto &item : tile.getItems()) {
    if (auto *found = findItemRecursiveMutable(item.get(), instance_id)) {
      return found;
    }
  }
  return nullptr;
}

const Domain::Item *
findItemByInstanceId(const Domain::ChunkedMap &map, const Domain::Position &pos,
                     uint64_t instance_id,
                     std::vector<uint64_t> *out_container_path) noexcept {
  const Domain::Tile *tile = map.getTile(pos);
  return tile ? findItemByInstanceId(*tile, instance_id, out_container_path)
              : nullptr;
}

bool isTargetAlive(const Domain::ChunkedMap &map,
                   const PropertyTarget &target) noexcept {
  if (!target.isValid()) return false;
  const Domain::Tile *tile = map.getTile(target.pos);
  if (!tile) return false;
  switch (target.kind) {
  case PropertyTargetKind::Spawn:
    return tile->getSpawn() && tile->getSpawn()->getInstanceId() == target.instance_id;
  case PropertyTargetKind::Creature:
    return tile->getCreature() && tile->getCreature()->getInstanceId() == target.instance_id;
  case PropertyTargetKind::Item:
    return findItemByInstanceId(*tile, target.instance_id) != nullptr;
  case PropertyTargetKind::None:
    return false;
  }
  return false;
}

ItemPropertyEdit readItemProperties(const Domain::Item &item) {
  const Domain::Position *tele = item.getTeleportDestination();
  const Domain::PodiumData *pod = item.getPodiumData();
  const uint16_t sid = (item.getServerId() <= 0xFFFFu)
                           ? static_cast<uint16_t>(item.getServerId())
                           : uint16_t{0u};
  return ItemPropertyEdit{
      .server_id = sid,
      .action_id = static_cast<int32_t>(item.getActionId()),
      .unique_id = static_cast<int32_t>(item.getUniqueId()),
      .count = static_cast<int32_t>(item.getCount()),
      .charges = static_cast<int32_t>(item.getCharges()),
      .tier = static_cast<int32_t>(item.getTier()),
      .depot_id = item.getDepotId(),
      .fluid_type = item.getSubtype(),
      .text = item.getText(),
      .teleport_dest = tele ? std::optional<Domain::Position>(*tele) : std::nullopt,
      .door_id = item.getDoorId(),
      .podium = pod ? std::optional<Domain::PodiumData>(clampPodiumData(*pod)) : std::nullopt,
  };
}

CreaturePropertyEdit
readCreatureProperties(const Domain::Creature &creature) noexcept {
  return {.spawn_time = creature.spawn_time,
          .direction = std::clamp(creature.direction, 0, kMaxDirection)};
}

SpawnPropertyEdit readSpawnProperties(const Domain::Spawn &spawn) noexcept {
  return {.radius = spawn.radius, .npc_radius = spawn.npc_radius};
}

ItemPropertyPlan planItemEditForItem(
    const Domain::Item &item, const ItemPropertyCapabilities &caps,
    const ItemPropertyEdit &edit, uint16_t map_width, uint16_t map_height,
    const Domain::ItemDefinitionStore *item_store) {
  ItemPropertyPlan plan{};
  plan.action_id = static_cast<uint16_t>(std::clamp<int32_t>(edit.action_id, 0, kMaxActionId));
  plan.unique_id = static_cast<uint16_t>(std::clamp<int32_t>(edit.unique_id, 0, kMaxUniqueId));

  if (edit.server_id != 0u && edit.server_id != item.getServerId() &&
      std::ranges::find(caps.rotate_variants, edit.server_id) !=
          caps.rotate_variants.end()) {
    plan.update_server_id = true;
    plan.server_id = edit.server_id;
    plan.next_type =
        item_store ? item_store->getItemTypeByServerId(edit.server_id) : nullptr;
  }

  const bool aid_changed =
      item.getActionId() != plan.action_id || hasStaleMirroredInt(item, "aid", plan.action_id);
  const bool uid_changed =
      item.getUniqueId() != plan.unique_id || hasStaleMirroredInt(item, "uid", plan.unique_id);

  if (caps.isFluidOrSplash()) {
    if (item.getSubtype() != edit.fluid_type) {
      plan.update_fluid = true;
      plan.fluid_type = edit.fluid_type;
    }
  } else if (caps.has_charges) {
    const uint16_t next_charges = static_cast<uint16_t>(
        std::clamp<int32_t>(edit.charges, 0, caps.max_count_or_charges));
    const bool charges_changed =
        item.getCharges() != next_charges || hasStaleMirroredInt(item, "charges", next_charges);
    const bool stale_zero_subtype =
        next_charges == 0u && !caps.is_stackable && item.getSubtype() != 1u;
    if (charges_changed || stale_zero_subtype) {
      plan.update_charges = true;
      plan.charges = next_charges;
      if (next_charges > 0u) {
        plan.sync_subtype_from_charges = true;
        plan.synced_subtype = next_charges;
      } else if (!caps.is_stackable) {
        plan.sync_subtype_from_charges = true;
        plan.synced_subtype = 1u;
      }
    }
  } else if (caps.is_stackable) {
    const uint16_t next_count = static_cast<uint16_t>(
        std::clamp<int32_t>(edit.count, kMinStackCount, kMaxStackCount));
    if (item.getCount() != next_count) {
      plan.update_count = true;
      plan.count = next_count;
    }
  }

  if (caps.supports_tier) {
    const uint8_t next_tier = static_cast<uint8_t>(std::clamp<int32_t>(edit.tier, 0, 255));
    if (item.getTier() != next_tier || hasStaleMirroredInt(item, "tier", next_tier)) {
      plan.update_tier = true;
      plan.tier = next_tier;
    }
  }
  if (caps.is_depot) {
    const uint32_t next_depot = std::min<uint32_t>(edit.depot_id, kMaxDepotId);
    if (item.getDepotId() != next_depot) {
      plan.update_depot_id = true;
      plan.depot_id = next_depot;
    }
  }
  if (caps.door_id_editable) {
    const uint32_t next_door = std::min<uint32_t>(edit.door_id, kMaxDoorId);
    if (item.getDoorId() != next_door) {
      plan.update_door_id = true;
      plan.door_id = next_door;
    }
  }
  if (caps.shows_text_section &&
      (item.getText() != edit.text || hasStaleMirroredString(item, "text", edit.text))) {
    plan.update_text = true;
    plan.text = edit.text;
  }
  if (caps.is_teleport) {
    const std::optional<Domain::Position> next_tele =
        edit.teleport_dest.has_value()
            ? std::optional<Domain::Position>(
                  clampTeleportDest(*edit.teleport_dest, map_width, map_height))
            : std::nullopt;
    const Domain::Position *cur = item.getTeleportDestination();
    if ((next_tele.has_value() != (cur != nullptr)) ||
        (next_tele.has_value() && *cur != *next_tele)) {
      plan.update_teleport = true;
      plan.teleport_dest = next_tele;
    }
  }
  if (caps.is_podium && edit.podium.has_value()) {
    const Domain::PodiumData clamped = clampPodiumData(*edit.podium);
    const Domain::PodiumData *cur = item.getPodiumData();
    if (!cur || *cur != clamped) {
      plan.update_podium = true;
      plan.podium = clamped;
    }
  }

  plan.has_changes = plan.update_server_id || aid_changed || uid_changed ||
                     plan.update_charges || plan.update_count ||
                     plan.update_fluid || plan.update_tier ||
                     plan.update_depot_id || plan.update_door_id ||
                     plan.update_text || plan.update_teleport || plan.update_podium;
  return plan;
}

ItemPropertyPlan planItemEdit(const Domain::ChunkedMap &map,
                              const PropertyTarget &target,
                              const ItemPropertyCapabilities &caps,
                              const ItemPropertyEdit &edit,
                              const Domain::ItemDefinitionStore *item_store) {
  ItemPropertyPlan plan{.target = target};
  if (target.kind != PropertyTargetKind::Item || !target.isValid()) {
    plan.target_missing = true;
    return plan;
  }
  const Domain::Item *item = findItemByInstanceId(map, target.pos, target.instance_id);
  if (!item) {
    plan.target_missing = true;
    return plan;
  }
  plan = planItemEditForItem(*item, caps, edit, map.getWidth(), map.getHeight(),
                             item_store);
  plan.target = target;
  return plan;
}

CreaturePropertyPlan planCreatureEdit(const Domain::ChunkedMap &map,
                                      const PropertyTarget &target,
                                      const CreaturePropertyEdit &edit) {
  CreaturePropertyPlan plan{.target = target};
  const Domain::Tile *tile = map.getTile(target.pos);
  const Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
  if (target.kind != PropertyTargetKind::Creature || !target.isValid() ||
      !creature || creature->getInstanceId() != target.instance_id) {
    plan.target_missing = true;
    return plan;
  }
  plan.spawn_time = std::clamp(edit.spawn_time, Config::Spawn::MIN_SPAWN_TIME,
                               Config::Spawn::MAX_SPAWN_TIME);
  plan.direction = std::clamp(edit.direction, 0, kMaxDirection);
  plan.has_changes = (creature->spawn_time != plan.spawn_time ||
                      creature->direction != plan.direction);
  return plan;
}

SpawnPropertyPlan planSpawnEdit(const Domain::ChunkedMap &map,
                                const PropertyTarget &target,
                                const SpawnPropertyEdit &edit,
                                int32_t max_radius) {
  SpawnPropertyPlan plan{.target = target};
  const Domain::Tile *tile = map.getTile(target.pos);
  const Domain::Spawn *spawn = tile ? tile->getSpawn() : nullptr;
  if (target.kind != PropertyTargetKind::Spawn || !target.isValid() ||
      !spawn || spawn->getInstanceId() != target.instance_id) {
    plan.target_missing = true;
    return plan;
  }
  const int32_t effective_max = std::max<int32_t>(Config::Spawn::MIN_RADIUS, max_radius);
  const bool uses_split = map.getFormatProfile().usesSplitSpawns();
  plan.radius = std::clamp<int32_t>(edit.radius, Config::Spawn::MIN_RADIUS, effective_max);
  plan.npc_radius = uses_split ? (edit.npc_radius.has_value()
                                      ? std::clamp<int32_t>(*edit.npc_radius, 0, effective_max)
                                      : spawn->npc_radius)
                               : 0;
  plan.has_changes = !(spawn->radius == plan.radius &&
                       (uses_split ? spawn->npc_radius == plan.npc_radius
                                   : spawn->npc_radius <= plan.radius));
  return plan;
}

bool applyItemPlanToItem(Domain::Item &item, const ItemPropertyPlan &plan,
                         const Domain::ItemDefinitionStore *item_store) {
  if (!plan.has_changes) return false;
  if (plan.update_server_id && plan.server_id != 0u) {
    item.setServerId(plan.server_id);
    const Domain::ItemType *next_type =
        plan.next_type ? plan.next_type
                       : (item_store ? item_store->getItemTypeByServerId(plan.server_id)
                                     : nullptr);
    if (next_type) {
      item.setType(next_type);
      item.setClientId(next_type->client_id);
    }
  }
  item.setActionId(plan.action_id);
  item.setUniqueId(plan.unique_id);
  if (plan.update_fluid) {
    item.setSubtype(plan.fluid_type);
  } else if (plan.update_charges) {
    item.setCharges(plan.charges);
    if (plan.sync_subtype_from_charges) item.setSubtype(plan.synced_subtype);
  } else if (plan.update_count) {
    item.setCount(plan.count);
  }
  if (plan.update_tier) item.setTier(plan.tier);
  if (plan.update_depot_id) item.setDepotId(plan.depot_id);
  if (plan.update_door_id) item.setDoorId(plan.door_id);
  if (plan.update_text) item.setText(plan.text);
  if (plan.update_teleport) {
    if (plan.teleport_dest.has_value()) item.setTeleportDestination(*plan.teleport_dest);
    else item.clearTeleportDestination();
  }
  if (plan.update_podium) item.setPodiumData(plan.podium);
  for (const std::string_view key : kMirroredV4Keys) {
    item.eraseGenericAttribute(key);
  }
  return true;
}

} // namespace MapEditor::Services::Properties::PropertyPlanner
