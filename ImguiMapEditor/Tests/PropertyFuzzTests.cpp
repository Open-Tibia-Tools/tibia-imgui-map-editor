#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "Services/ItemFactory.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Tests/TestTempDir.h"
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::IO;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;

constexpr uint64_t kSeed = 0x50524F50u;
constexpr int kFuzzSteps = 550;
constexpr uint32_t kStressDurationMs = 0x12345678u; // > 65535
constexpr float kStressFloat32 = 0.1f;
constexpr double kStressDouble64 = 0.1;

constexpr std::array<std::string_view, 6> kMirroredV4Keys = {
    "aid", "uid", "text", "desc", "tier", "charges",
};
constexpr std::array<uint16_t, 6> kCollidingUidPool = {
    1000u, 1500u, 2000u, 2500u, 3000u, 5555u,
};
constexpr std::array<OtbmVersion, 5> kAllOtbmVersions = {
    OtbmVersion::V1, OtbmVersion::V2, OtbmVersion::V3,
    OtbmVersion::V4, OtbmVersion::V5,
};

void requireStep(bool cond, int step, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::format(
        "PropertyFuzzTests FAILED (seed=0x{:X}, step={}): {}",
        kSeed, step, msg));
  }
}

struct FuzzCatalog {
  ItemDefinitionStore store;

  FuzzCatalog() {
    std::vector<ItemType> items;
    auto add = [&](uint16_t sid, const char *name, auto &&fn) {
      ItemType t{};
      t.server_id = sid;
      t.client_id = sid;
      t.name = name;
      fn(t);
      items.push_back(std::move(t));
    };
    add(100, "grass", [](ItemType &t) { t.group = ItemGroup::Ground; });
    add(200, "crate", [](ItemType &) {});
    add(201, "gold coin", [](ItemType &t) { t.flags = ItemFlag::Stackable | ItemFlag::Pickupable; });
    add(202, "sd rune", [](ItemType &t) { t.flags = ItemFlag::ClientCharges | ItemFlag::Pickupable; t.charges = 3; });
    add(203, "wand", [](ItemType &t) { t.flags = ItemFlag::ClientCharges | ItemFlag::Pickupable; t.extra_chargeable = true; });
    add(204, "vial", [](ItemType &t) { t.group = ItemGroup::Fluid; t.flags = ItemFlag::Pickupable; });
    add(205, "splash", [](ItemType &t) { t.group = ItemGroup::Splash; t.flags = ItemFlag::Stackable; });
    add(300, "depot", [](ItemType &t) { t.item_type = ItemTypeEnum::Depot; t.volume = 12; });
    add(301, "backpack", [](ItemType &t) { t.item_type = ItemTypeEnum::Container; t.flags = ItemFlag::Pickupable; t.volume = 8; });
    add(302, "bag", [](ItemType &t) { t.item_type = ItemTypeEnum::Container; t.flags = ItemFlag::Pickupable; t.volume = 4; });
    add(400, "book", [](ItemType &t) {
      t.group = ItemGroup::Writeable; t.flags = ItemFlag::CanReadText | ItemFlag::CanWriteText | ItemFlag::Pickupable; t.maxTextLen = 200;
    });
    add(401, "sign", [](ItemType &t) { t.flags = ItemFlag::CanReadText; });
    add(500, "teleport", [](ItemType &t) { t.item_type = ItemTypeEnum::Teleport; });
    add(600, "podium", [](ItemType &t) { t.item_type = ItemTypeEnum::Podium; });
    add(700, "soulcutter", [](ItemType &t) { t.weapon_type = WeaponType::Sword; t.flags = ItemFlag::Pickupable; t.classification = 4; });
    add(800, "door", [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    store.setItems(std::move(items));
  }

  std::unique_ptr<Item> makeItem(uint16_t sid) const {
    return ItemFactory::create(sid, store.getItemTypeByServerId(sid));
  }
};

void checkItemInvariants(const Item &item, const Position &pos,
                         std::unordered_set<uint64_t> &seen_ids,
                         std::vector<std::tuple<uint16_t, Position, uint64_t>> &uid_items,
                         int step) {
  const uint64_t id = item.getInstanceId();
  requireStep(id != 0u && seen_ids.insert(id).second, step,
              "Every live item & nested child must have a unique non-zero EntityInstanceToken");
  for (const auto &[key, _] : item.getGenericAttributes()) {
    requireStep(!key.starts_with("podium_"), step, "Stale podium_* key in generic_attributes");
    for (const std::string_view m : kMirroredV4Keys) {
      requireStep(key != m, step, "Stale mirrored V4 key in generic_attributes");
    }
  }
  if (item.getUniqueId() >= kMinUniqueId) uid_items.emplace_back(item.getUniqueId(), pos, id);
  if (item.isContainer()) {
    for (const auto &child : item.getContainerItems()) {
      requireStep(child != nullptr, step, "Null container child");
      checkItemInvariants(*child, pos, seen_ids, uid_items, step);
    }
  }
}

void verifyInvariants(const ChunkedMap &map, const PropertyUniquenessIndex &uid_index,
                      const std::vector<Position> &positions, int step) {
  std::unordered_set<uint64_t> seen_item_ids, seen_entity_ids;
  std::vector<std::tuple<uint16_t, Position, uint64_t>> uid_items;
  for (const Position &pos : positions) {
    const Tile *t = map.getTile(pos);
    if (!t) continue;
    if (const Item *g = t->getGround()) checkItemInvariants(*g, pos, seen_item_ids, uid_items, step);
    for (const auto &it : t->getItems()) checkItemInvariants(*it, pos, seen_item_ids, uid_items, step);
    if (const Creature *c = t->getCreature()) {
      requireStep(c->getInstanceId() != 0u && seen_entity_ids.insert(c->getInstanceId()).second,
                  step, "Creature must have unique non-zero EntityInstanceToken");
    }
    if (const Spawn *s = t->getSpawn()) {
      requireStep(s->getInstanceId() != 0u && seen_entity_ids.insert(s->getInstanceId()).second,
                  step, "Spawn must have unique non-zero EntityInstanceToken");
    }
  }

  PropertyUniquenessIndex fresh;
  fresh.rebuild(map);
  requireStep(uid_index.isBuilt() &&
                  uid_index.trackedUniqueIdCount() == fresh.trackedUniqueIdCount(),
              step, "PropertyUniquenessIndex tracked UID count mismatch vs fresh rebuild");
  for (const uint16_t uid : kCollidingUidPool) {
    requireStep(uid_index.countOccurrences(uid) == fresh.countOccurrences(uid) &&
                    uid_index.getPositionsForUid(uid) == fresh.getPositionsForUid(uid),
                step, "PropertyUniquenessIndex probe mismatch vs fresh rebuild");
  }
  for (const auto &[uid, pos, id] : uid_items) {
    requireStep(uid_index.countOccurrences(uid) == fresh.countOccurrences(uid) &&
                    uid_index.getPositionsForUid(uid) == fresh.getPositionsForUid(uid) &&
                    uid_index.findConflict(uid, pos, id) == fresh.findConflict(uid, pos, id),
                step, "PropertyUniquenessIndex live-item conflict mismatch vs fresh rebuild");
  }
}

struct TileSnapshotState {
  Position pos{};
  std::unique_ptr<Item> ground;
  std::vector<std::unique_ptr<Item>> items;
  std::optional<std::pair<int32_t, int32_t>> creature;
  std::optional<std::pair<int32_t, int32_t>> spawn;
};

std::vector<TileSnapshotState> captureState(const ChunkedMap &map,
                                            const std::vector<Position> &positions) {
  std::vector<TileSnapshotState> out;
  out.reserve(positions.size());
  for (const Position &pos : positions) {
    TileSnapshotState s{.pos = pos};
    if (const Tile *t = map.getTile(pos)) {
      if (t->getGround()) s.ground = t->getGround()->clone();
      for (const auto &it : t->getItems()) s.items.push_back(it->clone());
      if (const Creature *c = t->getCreature()) s.creature = {c->spawn_time, c->direction};
      if (const Spawn *sp = t->getSpawn()) s.spawn = {sp->radius, sp->npc_radius};
    }
    out.push_back(std::move(s));
  }
  return out;
}

void assertStateMatches(const ChunkedMap &map, const std::vector<TileSnapshotState> &expected,
                        int step, std::string_view msg) {
  for (const auto &s : expected) {
    const Tile *t = map.getTile(s.pos);
    requireStep(t != nullptr && (t->getGround() != nullptr) == (s.ground != nullptr) &&
                    t->getItemCount() == s.items.size() &&
                    (t->getCreature() != nullptr) == s.creature.has_value() &&
                    (t->getSpawn() != nullptr) == s.spawn.has_value(),
                step, msg);
    if (s.ground) requireStep(s.ground->hasSameState(t->getGround()), step, msg);
    for (size_t i = 0; i < s.items.size(); ++i) {
      requireStep(s.items[i]->hasSameState(t->getItem(i)), step, msg);
    }
    if (s.creature) {
      requireStep(t->getCreature()->spawn_time == s.creature->first &&
                      t->getCreature()->direction == s.creature->second,
                  step, msg);
    }
    if (s.spawn) {
      requireStep(t->getSpawn()->radius == s.spawn->first &&
                      t->getSpawn()->npc_radius == s.spawn->second,
                  step, msg);
    }
  }
}

void normalizeOtbmPair(Item &expected, Item &reloaded,
                       const EffectiveFormatRules &rules, int step) {
  for (const auto &[key, _] : reloaded.getGenericAttributes()) {
    requireStep(!key.starts_with("podium_"), step, "Reloaded item must not have podium_* attr");
  }
  if (!rules.allowsItemAttr(ItemAttrMask::Duration)) {
    expected.setDuration(0);
  }
  if (!rules.allowsItemAttr(ItemAttrMask::Tier) && !rules.encode_tier_in_attribute_map) {
    expected.setTier(0);
  }
  if (rules.podium_encoding == PodiumWireEncoding::None) {
    expected.clearPodiumData();
  } else if (rules.podium_encoding == PodiumWireEncoding::CanaryAttributeMap128 &&
             expected.getPodiumData() != nullptr) {
    PodiumData norm = *expected.getPodiumData();
    if (!norm.show_outfit || (norm.look_type == 0u && norm.look_type_ex == 0u)) {
      norm.show_outfit = false;
      norm.look_type = 0u;
      norm.look_type_ex = 0u;
      norm.look_head = 0u;
      norm.look_body = 0u;
      norm.look_legs = 0u;
      norm.look_feet = 0u;
      norm.look_addon = 0u;
    }
    if (!norm.show_mount || norm.look_mount == 0u) {
      norm.show_mount = false;
      norm.look_mount = 0u;
      norm.mount_head = 0u;
      norm.mount_body = 0u;
      norm.mount_legs = 0u;
      norm.mount_feet = 0u;
    }
    expected.setPodiumData(norm);
  }
  if (!rules.allowsItemAttr(ItemAttrMask::AttributeMap)) {
    std::vector<std::string> keys;
    for (const auto &[k, _] : expected.getGenericAttributes()) keys.push_back(k);
    for (const auto &k : keys) expected.eraseGenericAttribute(k);
  } else {
    for (const std::string_view m : kMirroredV4Keys) reloaded.eraseGenericAttribute(m);
  }
  if (expected.isContainer() && reloaded.isContainer()) {
    const auto &ec = expected.getContainerItems();
    const auto &rc = reloaded.getContainerItems();
    requireStep(ec.size() == rc.size(), step, "OTBM container child count mismatch");
    for (size_t i = 0; i < ec.size(); ++i) normalizeOtbmPair(*ec[i], *rc[i], rules, step);
  }
}

void verifyOtbmRoundTrip(const ChunkedMap &map, const ItemDefinitionStore &store,
                         const std::filesystem::path &dir,
                         const std::vector<Position> &positions,
                         const Position &stress_pos, OtbmVersion ver, int step) {
  const auto path = dir / std::format("fuzz_v{}.otbm", toRawOtbmVersion(ver));
  // Exercise all 3 server wire profiles across the version matrix:
  // V1..V3 -> TFS 10.98+ (Attr40 podium, native Duration/Tier, no AttributeMap)
  // V4     -> Canary full (use_attribute_map=true: AttributeMap 128 podium/tier/desc/Float32/Double64, no Duration)
  // V5     -> Canary strict / Crystal (use_attribute_map=false: strict 9-attr wire set)
  MapFormatProfile target_profile = map.getFormatProfile();
  target_profile.otbm_version = ver;
  if (ver == OtbmVersion::V4) {
    target_profile.server_family = ServerFamily::Canary;
    target_profile.use_attribute_map = true;
  } else if (ver == OtbmVersion::V5) {
    target_profile.server_family = ServerFamily::Canary;
    target_profile.use_attribute_map = false;
  } else {
    target_profile.server_family = ServerFamily::Tfs;
    target_profile.use_attribute_map = false;
  }
  const EffectiveFormatRules rules = resolveFormatRules(
      target_profile, nullptr, map.getVersion().items_major_version,
      map.getVersion().items_minor_version);

  OtbmWriteOptions wopts;
  wopts.rules = rules;
  const auto w = OtbmWriter::write(path, map, ver, &store, OtbmConversionMode::None,
                                   OtbmWriteTarget::Otbm, nullptr, wopts);
  requireStep(w.success, step, "OtbmWriter failed: " + w.error);
  OtbmReadOptions ropts;
  ropts.client_data = &store;
  ropts.rules = rules;
  const auto r = OtbmReader::read(path, ropts);
  requireStep(r.success && r.map != nullptr, step, "OtbmReader failed: " + r.error);

  for (const Position &pos : positions) {
    const Tile *src = map.getTile(pos), *dst = r.map->getTile(pos);
    requireStep(src && dst && src->getItemCount() == dst->getItemCount(),
                step, "OTBM tile or item count mismatch");
    if (src->getGround()) {
      auto eg = src->getGround()->clone(), rg = dst->getGround()->clone();
      normalizeOtbmPair(*eg, *rg, rules, step);
      requireStep(eg->hasSameState(rg.get()), step, "OTBM ground hasSameState mismatch");
    }
    for (size_t i = 0; i < src->getItemCount(); ++i) {
      auto ei = src->getItem(i)->clone(), ri = dst->getItem(i)->clone();
      normalizeOtbmPair(*ei, *ri, rules, step);
      requireStep(ei->hasSameState(ri.get()), step, "OTBM item hasSameState mismatch");
    }
  }

  const Item *stress = r.map->getTile(stress_pos)->getItem(0);
  if (rules.allowsItemAttr(ItemAttrMask::Duration)) {
    requireStep(stress->getDuration() == kStressDurationMs, step,
                "TFS OTBM round-trip lost uint32_t Duration > 65535");
  } else {
    requireStep(stress->getDuration() == 0u, step,
                "Canary OTBM round-trip must omit Duration (16)");
  }
  if (rules.allowsItemAttr(ItemAttrMask::AttributeMap)) {
    const auto *fa = stress->getGenericAttribute("be4_f32");
    const auto *da = stress->getGenericAttribute("be4_f64");
    requireStep(fa && std::holds_alternative<float>(*fa) &&
                    std::bit_cast<uint32_t>(std::get<float>(*fa)) ==
                        std::bit_cast<uint32_t>(kStressFloat32),
                step, "BE-4 Canary V4 lost bit-exact Float32");
    requireStep(da && std::holds_alternative<double>(*da) &&
                    std::bit_cast<uint64_t>(std::get<double>(*da)) ==
                        std::bit_cast<uint64_t>(kStressDouble64),
                step, "BE-4 Canary V4 lost bit-exact Double64");
  }
}

void collectLiveItems(const Item &item, const Position &pos,
                      std::vector<std::pair<Position, uint64_t>> &out) {
  out.emplace_back(pos, item.getInstanceId());
  if (item.isContainer()) {
    for (const auto &c : item.getContainerItems()) {
      if (c) collectLiveItems(*c, pos, out);
    }
  }
}

int randRange(std::mt19937_64 &rng, int lo, int hi) {
  return std::uniform_int_distribution<int>(lo, hi)(rng);
}

ItemPropertyEdit buildRandomItemEdit(std::mt19937_64 &rng, const Item &item,
                                     const ItemPropertyCapabilities &caps) {
  ItemPropertyEdit edit = PropertyPlanner::readItemProperties(item);
  edit.action_id = (randRange(rng, 0, 3) == 0) ? 0 : randRange(rng, 100, 65535);
  const int ur = randRange(rng, 0, 5);
  edit.unique_id = (ur == 0) ? 0
                   : (ur <= 3)
                       ? static_cast<int32_t>(kCollidingUidPool[static_cast<size_t>(randRange(rng, 0, 5))])
                       : randRange(rng, 1000, 65535);
  if (caps.isFluidOrSplash()) {
    const int idx = randRange(rng, 0, static_cast<int>(kValidFluidTypes.size()));
    edit.fluid_type = (idx == 0) ? LIQUID_NONE
                                 : kValidFluidTypes[static_cast<size_t>(idx - 1)].id;
  } else if (caps.has_charges) {
    edit.charges = (randRange(rng, 0, 2) == 0)
                       ? 0
                       : randRange(rng, 1, static_cast<int>(caps.max_count_or_charges));
  } else if (caps.is_stackable) {
    edit.count = randRange(rng, 1, 100);
  }
  if (caps.supports_tier) edit.tier = randRange(rng, 0, 10);
  if (caps.is_depot) edit.depot_id = static_cast<uint32_t>(randRange(rng, 0, 50));
  if (caps.door_id_editable) edit.door_id = static_cast<uint32_t>(randRange(rng, 0, 255));
  if (caps.shows_text_section) {
    const int mode = randRange(rng, 0, 3);
    if (mode == 0) edit.text.clear();
    else if (mode == 1) edit.text = std::format("Note {}", randRange(rng, 1, 999));
    else if (mode == 2) edit.text = std::string(300, 'X');
    else edit.text = "Multi\nLine\nText";
  }
  if (caps.is_teleport) {
    if (randRange(rng, 0, 3) == 0) edit.teleport_dest.reset();
    else edit.teleport_dest = Position{randRange(rng, 0, 63), randRange(rng, 0, 63),
                                       static_cast<int16_t>(randRange(rng, 0, 15))};
  }
  if (caps.is_podium) {
    auto col = [&]() { return static_cast<uint8_t>(randRange(rng, 0, 132)); };
    edit.podium = PodiumData{
        .direction = static_cast<uint8_t>(randRange(rng, 0, 3)),
        .show_platform = randRange(rng, 0, 1) != 0,
        .show_outfit = randRange(rng, 0, 1) != 0,
        .show_mount = randRange(rng, 0, 1) != 0,
        .look_type = static_cast<uint16_t>(randRange(rng, 0, 500)),
        .look_head = col(), .look_body = col(), .look_legs = col(), .look_feet = col(),
        .look_addon = static_cast<uint8_t>(randRange(rng, 0, 3)),
        .look_mount = static_cast<uint16_t>(randRange(rng, 0, 900)),
        .mount_head = col(), .mount_body = col(), .mount_legs = col(), .mount_feet = col(),
    };
  }
  return edit;
}

void runContainerFuzzStep(std::mt19937_64 &rng, ChunkedMap &map,
                          HistoryManager &history,
                          PropertyUniquenessIndex &uid_index,
                          const FuzzCatalog &cat, const Position &pos,
                          size_t root_slot, int step) {
  const size_t hist_before = history.entryCount();
  const bool had_redo_before = history.canRedo();
  const uint32_t rev_before = map.getRevision();
  const uint64_t root_id = map.getTile(pos)->getItem(root_slot)->getInstanceId();
  const auto snap_before = captureState(map, {pos});

  ContainerEditSession sess;
  requireStep(sess.open(map, pos, root_id), step, "ContainerEditSession::open failed");
  const int sub_ops = randRange(rng, 2, 4);
  for (int k = 0; k < sub_ops; ++k) {
    const auto &kids = sess.getWorkingRoot()->getContainerItems();
    const int action = randRange(rng, 0, 5);
    if (action == 0) {
      constexpr std::array<uint16_t, 5> kIds = {201u, 202u, 302u, 400u, 700u};
      (void)sess.addItem({}, kIds[static_cast<size_t>(randRange(rng, 0, 4))], &cat.store);
    } else if (action == 1 && !kids.empty()) {
      const size_t idx = static_cast<size_t>(randRange(rng, 0, static_cast<int>(kids.size()) - 1));
      ContainerPath path{idx};
      if (kids[idx]->isContainer() && !kids[idx]->getContainerItems().empty()) {
        (void)sess.openNestedContainer(path, &cat.store);
        path.push_back(0u);
      }
      if (const Item *tgt = sess.getItemAt(path)) {
        const auto caps = PropertyCapabilityResolver::resolveItemCapabilities(
            *tgt, map.getTile(pos), &cat.store, map.getVersion());
        (void)sess.applyEditToItem(path, caps, buildRandomItemEdit(rng, *tgt, caps),
                                   map.getWidth(), map.getHeight());
      }
    } else if (action == 2 && kids.size() >= 2u) {
      const size_t a = static_cast<size_t>(randRange(rng, 0, static_cast<int>(kids.size()) - 1));
      const size_t b = static_cast<size_t>(randRange(rng, 0, static_cast<int>(kids.size()) - 1));
      if (ContainerEditSession::isItemContainer(*kids[a], &cat.store)) {
        requireStep(!sess.moveItem({}, a, {a}, 0, &cat.store), step,
                    "ContainerEditSession must reject self-cycle move");
      }
      if (a != b && ContainerEditSession::isItemContainer(*kids[b], &cat.store)) {
        (void)sess.moveItem({}, a, {b}, 0, &cat.store);
      } else {
        (void)sess.moveItem({}, a, {}, b, &cat.store);
      }
    } else if (action == 3 && !kids.empty()) {
      (void)sess.copyContents({});
      (void)sess.pasteContents({}, &cat.store);
    } else if (action == 4 && kids.size() > 1u) {
      const size_t idx = static_cast<size_t>(randRange(rng, 0, static_cast<int>(kids.size()) - 1));
      (void)sess.removeItem({}, idx);
    } else if (action == 5) {
      for (size_t i = 0; i < kids.size(); ++i) {
        if (ContainerEditSession::isItemContainer(*kids[i], &cat.store)) {
          (void)sess.openNestedContainer({i}, &cat.store);
          (void)sess.addItem({i}, 201u, &cat.store);
          break;
        }
      }
    }
  }

  if (randRange(rng, 0, 1) == 0) {
    sess.close();
    requireStep(history.entryCount() == hist_before && map.getRevision() == rev_before,
                step, "Cancelled ContainerEditSession altered history or revision");
    assertStateMatches(map, snap_before, step, "Cancelled ContainerEditSession mutated map");
  } else {
    const bool had_changes = sess.hasChanges(map);
    const auto res = PropertyApplier::applyContainerSessionCommit(map, &history, sess);
    if (!had_changes) {
      requireStep(!res.applied && history.entryCount() == hist_before &&
                      map.getRevision() == rev_before,
                  step, "No-op ContainerEditSession altered history or revision");
    } else {
      requireStep(res.applied && history.canUndo() && !history.canRedo() &&
                      history.getUndoDescription() == "Edit container properties" &&
                      (had_redo_before || history.entryCount() == hist_before + 1u),
                  step, "ContainerEditSession commit must push exactly 1 undo entry");
      uid_index.onTilesMutated(map, res.mutated_positions);
    }
  }
}

void populateFuzzMap(ChunkedMap &map, const FuzzCatalog &cat,
                     const std::vector<Position> &positions) {
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = OtbmVersion::V4,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
  });
  auto house = std::make_unique<House>(1);
  house->addTile(positions[0]);
  house->addTile(positions[1]);
  map.addHouse(std::move(house));
  for (size_t i = 0; i < positions.size(); ++i) {
    Tile *t = map.getOrCreateTile(positions[i]);
    t->setGround(cat.makeItem(100));
    if (i < 2) t->setHouseId(1);
  }

  Tile *t0 = map.getTile(positions[0]);
  for (uint16_t id : {800u, 201u, 202u, 203u}) t0->addItem(cat.makeItem(id));
  t0->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  t0->setSpawn(std::make_unique<Spawn>(positions[0], 4, SpawnKind::Monster | SpawnKind::Npc, 2));

  Tile *t1 = map.getTile(positions[1]);
  for (uint16_t id : {204u, 205u, 700u, 400u, 401u}) t1->addItem(cat.makeItem(id));

  Tile *t2 = map.getTile(positions[2]);
  t2->addItem(cat.makeItem(500));
  auto depot = cat.makeItem(300); depot->addContainerItem(cat.makeItem(201));
  t2->addItem(std::move(depot));
  t2->addItem(cat.makeItem(600)); t2->addItem(cat.makeItem(200));

  Tile *t3 = map.getTile(positions[3]);
  auto bp3 = cat.makeItem(301), bag3 = cat.makeItem(302);
  bag3->addContainerItem(cat.makeItem(201));
  bp3->addContainerItem(std::move(bag3));
  bp3->addContainerItem(cat.makeItem(700)); bp3->addContainerItem(cat.makeItem(400));
  t3->addItem(std::move(bp3));
  t3->setCreature(std::make_unique<Creature>("Demon", 120, 0, false));
  t3->setSpawn(std::make_unique<Spawn>(positions[3], 6, SpawnKind::Monster | SpawnKind::Npc, 3));

  Tile *t4 = map.getTile(positions[4]);
  auto stress = cat.makeItem(200);
  stress->setDuration(kStressDurationMs);
  stress->setGenericAttribute("be4_f32", kStressFloat32);
  stress->setGenericAttribute("be4_f64", kStressDouble64);
  stress->setGenericAttribute("custom_tag", std::string("keep_me"));
  stress->setGenericAttribute("custom_flag", true);
  t4->addItem(std::move(stress));
  t4->addItem(cat.makeItem(600)); t4->addItem(cat.makeItem(500));

  Tile *t5 = map.getTile(positions[5]);
  auto bp5 = cat.makeItem(301); bp5->addContainerItem(cat.makeItem(201));
  t5->addItem(std::move(bp5)); t5->addItem(cat.makeItem(800));
}

void runSeededFuzzCorpus(const FuzzCatalog &cat, const std::filesystem::path &tmp_dir) {
  const std::vector<Position> positions = {
      {10, 10, 7}, {11, 10, 7}, {12, 10, 7},
      {13, 10, 7}, {14, 10, 7}, {15, 10, 7},
  };
  ChunkedMap map;
  populateFuzzMap(map, cat, positions);

  HistoryManager history(HistoryConfig{.max_entries = 1000});
  PropertyUniquenessIndex uid_index;
  uid_index.rebuild(map);
  verifyInvariants(map, uid_index, positions, 0);

  std::mt19937_64 rng{kSeed};
  size_t otbm_idx = 0;

  const int op_end = kFuzzSteps;
  for (int step = 1; step <= op_end; ++step) {
    const int op = randRange(rng, 0, 99);
    const size_t hist_before = history.entryCount();
    const uint32_t rev_before = map.getRevision();
    auto checkApply = [&](bool has_changes, const PropertyApplyResult &res, std::string_view kind) {
      if (!has_changes) {
        requireStep(!res.applied && history.entryCount() == hist_before && map.getRevision() == rev_before,
                    step, std::format("No-op {} edit altered history or revision", kind));
      } else {
        requireStep(res.applied && !res.target_missing, step, std::format("Planned {} edit failed", kind));
        uid_index.onTilesMutated(map, res.mutated_positions);
      }
    };

    if (op < 35) {
      std::vector<std::pair<Position, uint64_t>> live;
      for (const Position &p : positions) {
        for (const auto &it : map.getTile(p)->getItems()) collectLiveItems(*it, p, live);
      }
      const auto [pos, id] = live[static_cast<size_t>(randRange(rng, 0, static_cast<int>(live.size()) - 1))];
      const Tile *tile = map.getTile(pos);
      const Item *item = PropertyPlanner::findItemByInstanceId(*tile, id);
      const auto caps = PropertyCapabilityResolver::resolveItemCapabilities(*item, tile, &cat.store, map.getVersion());
      const auto plan = PropertyPlanner::planItemEdit(
          map, {PropertyTargetKind::Item, pos, id}, caps, buildRandomItemEdit(rng, *item, caps));
      checkApply(plan.has_changes, PropertyApplier::applyItemEdit(map, &history, nullptr, plan), "item");
    } else if (op < 45) {
      const Position pos = (randRange(rng, 0, 1) == 0) ? positions[0] : positions[3];
      const auto plan = PropertyPlanner::planCreatureEdit(
          map, {PropertyTargetKind::Creature, pos, map.getTile(pos)->getCreature()->getInstanceId()},
          {.spawn_time = randRange(rng, 1, 86400), .direction = randRange(rng, 0, 3)});
      checkApply(plan.has_changes, PropertyApplier::applyCreatureEdit(map, &history, nullptr, plan), "creature");
    } else if (op < 55) {
      const Position pos = (randRange(rng, 0, 1) == 0) ? positions[0] : positions[3];
      const std::optional<int32_t> npc_r =
          (randRange(rng, 0, 2) == 0) ? std::nullopt : std::optional<int32_t>(randRange(rng, 0, 30));
      const auto plan = PropertyPlanner::planSpawnEdit(
          map, {PropertyTargetKind::Spawn, pos, map.getTile(pos)->getSpawn()->getInstanceId()},
          {.radius = randRange(rng, 1, 30), .npc_radius = npc_r});
      checkApply(plan.has_changes, PropertyApplier::applySpawnEdit(map, &history, nullptr, plan), "spawn");
    } else if (op < 75) {
      const int pick = randRange(rng, 0, 2);
      const Position pos = (pick == 0) ? positions[3] : (pick == 1 ? positions[5] : positions[2]);
      runContainerFuzzStep(rng, map, history, uid_index, cat, pos, pick == 2 ? 1u : 0u, step);
    } else if (op < 85) {
      const Tile *tile = map.getTile(positions[0]);
      const Item *item = tile->getItem(1);
      const auto caps = PropertyCapabilityResolver::resolveItemCapabilities(*item, tile, &cat.store, map.getVersion());
      const auto noop = PropertyPlanner::planItemEdit(
          map, {PropertyTargetKind::Item, positions[0], item->getInstanceId()},
          caps, PropertyPlanner::readItemProperties(*item));
      checkApply(false, PropertyApplier::applyItemEdit(map, &history, nullptr, noop), "noop-item");
      ContainerEditSession untouched;
      requireStep(untouched.open(map, positions[3], map.getTile(positions[3])->getItem(0)->getInstanceId()) &&
                      !untouched.hasChanges(map),
                  step, "Untouched ContainerEditSession::open/hasChanges failed");
      checkApply(false, PropertyApplier::applyContainerSessionCommit(map, &history, untouched), "noop-container");
    } else if (op < 95) {
      if (history.canUndo() && randRange(rng, 0, 1) == 0) {
        const auto pre_undo = captureState(map, positions);
        std::vector<Position> changed;
        requireStep(!history.undo(&map, &cat.store, nullptr, &changed).empty(), step, "undo failed");
        uid_index.onTilesMutated(map, changed);
        verifyInvariants(map, uid_index, positions, step);
        if (randRange(rng, 0, 1) == 0) {
          std::vector<Position> redo_changed;
          requireStep(!history.redo(&map, &cat.store, nullptr, &redo_changed).empty(), step, "redo failed");
          uid_index.onTilesMutated(map, redo_changed);
          assertStateMatches(map, pre_undo, step, "Undo -> Redo Item::hasSameState mismatch");
        }
      } else if (history.canRedo()) {
        std::vector<Position> changed;
        requireStep(!history.redo(&map, &cat.store, nullptr, &changed).empty(), step, "redo failed");
        uid_index.onTilesMutated(map, changed);
      }
    } else {
      const OtbmVersion ver = kAllOtbmVersions[otbm_idx++ % kAllOtbmVersions.size()];
      verifyOtbmRoundTrip(map, cat.store, tmp_dir, positions, positions[4], ver, step);
    }

    verifyInvariants(map, uid_index, positions, step);
  }

  for (const OtbmVersion ver : kAllOtbmVersions) {
    verifyOtbmRoundTrip(map, cat.store, tmp_dir, positions, positions[4], ver, kFuzzSteps + 1);
  }

  const auto final_snap = captureState(map, positions);
  int undone = 0;
  for (; undone < 15 && history.canUndo(); ++undone) {
    std::vector<Position> changed;
    requireStep(!history.undo(&map, &cat.store, nullptr, &changed).empty(), kFuzzSteps + 2, "Final undo failed");
    uid_index.onTilesMutated(map, changed);
    verifyInvariants(map, uid_index, positions, kFuzzSteps + 2);
  }
  for (int i = 0; i < undone; ++i) {
    std::vector<Position> changed;
    requireStep(!history.redo(&map, &cat.store, nullptr, &changed).empty(), kFuzzSteps + 3, "Final redo failed");
    uid_index.onTilesMutated(map, changed);
    verifyInvariants(map, uid_index, positions, kFuzzSteps + 3);
  }
  assertStateMatches(map, final_snap, kFuzzSteps + 3, "Final multi-step Undo -> Redo mismatch");
}

} // namespace

int main() {
  try {
    const auto t0 = std::chrono::steady_clock::now();
    TestHarness::ScopedTempDir tmp("tme-property-fuzz-tests");
    FuzzCatalog catalog;
    runSeededFuzzCorpus(catalog, tmp.path);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
    std::cout << "PropertyFuzzTests PASSED (" << kFuzzSteps
              << " steps, seed=0x50524F50, " << ms << " ms)\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }
}
