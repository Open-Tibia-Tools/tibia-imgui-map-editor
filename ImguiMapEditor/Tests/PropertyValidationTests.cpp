#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/PropertyValidator.h"
#include "Tests/PropertiesServiceTestFixture.h"
#include "Tests/TestEntry.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services::Properties;
using PropertiesServiceTestSupport::PropertyServiceCatalog;
using PropertiesServiceTestSupport::require;

static_assert(kMaxOtbmTextLength == 0xFFFEu,
              "kMaxOtbmTextLength must match OTBM u16 string payload ceiling");
static_assert(kMaxItemTier == 255u,
              "kMaxItemTier must match OTBM uint8_t tier ceiling");

void testUniquenessIndexAndExcludedInstances(const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  const Position p1{10, 10, 7}, p2{20, 20, 7};

  Tile *t1 = map.getOrCreateTile(p1);
  t1->setGround(cat.makeItem(100));
  auto d1 = cat.makeItem(800);
  d1->setUniqueId(1500);
  t1->addItem(std::move(d1));

  Tile *t2 = map.getOrCreateTile(p2);
  t2->setGround(cat.makeItem(100));
  auto bp = cat.makeItem(301);
  auto ncoin = cat.makeItem(200);
  ncoin->setUniqueId(2000);
  bp->addContainerItem(std::move(ncoin));
  t2->addItem(std::move(bp));
  auto d2 = cat.makeItem(800);
  d2->setUniqueId(999);
  t2->addItem(std::move(d2));

  PropertyUniquenessIndex uid_index;
  require(!uid_index.isBuilt(), "index starts unbuilt");
  uid_index.ensureBuilt(map);
  require(uid_index.isBuilt() &&
              uid_index.findConflict(1500, Position{}, 0u) == p1 &&
              uid_index.findConflict(2000, Position{}, 0u) == p2 &&
              !uid_index.findConflict(999, Position{}, 0u).has_value(),
          "tracks 1500 and nested 2000 while ignoring UID < 1000");

  const Item *live_d1 = t1->getItem(0);
  const Item *live_d2 = t2->getItem(1);
  const Item *live_ncoin = t2->getItem(0)->getContainerItems()[0].get();
  require(!uid_index.findConflict(1500, p1, live_d1->getInstanceId()).has_value(),
          "no self-conflict");
  require(uid_index.findConflict(1500, p2, live_d2->getInstanceId()) == p1,
          "direct UID conflict");
  require(uid_index.findConflict(2000, p1, live_d1->getInstanceId()) == p2,
          "nested container UID conflict");

  const std::array<uint64_t, 1> excl{live_ncoin->getInstanceId()};
  require(!uid_index.findConflict(2000, p1, live_d1->getInstanceId(), excl)
               .has_value(),
          "excluded_instance_ids must suppress excluded holder UID conflict");
  require(uid_index.findConflict(1500, p2, live_d2->getInstanceId(), excl) == p1,
          "excluded_instance_ids must still report non-excluded UID conflicts");

  t1->getItem(0)->setUniqueId(0);
  uid_index.onTileMutated(map, p1);
  require(!uid_index.findConflict(1500, p2, live_d2->getInstanceId()).has_value(),
          "incremental clear");
  t1->getItem(0)->setUniqueId(1500);
  uid_index.onTileMutated(map, p1);
  require(uid_index.findConflict(1500, p2, live_d2->getInstanceId()) == p1,
          "incremental re-index");
}

void testPropertyValidatorRules(const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  const Position p1{10, 10, 7}, p2{20, 20, 7}, p_block{15, 15, 7},
      p_walk{16, 15, 7};

  auto house = std::make_unique<House>(1);
  house->addTile(p1);
  house->addTile(p2);
  map.addHouse(std::move(house));

  Tile *t1 = map.getOrCreateTile(p1);
  t1->setHouseId(1);
  t1->setGround(cat.makeItem(100));
  auto d1 = cat.makeItem(800);
  d1->setDoorId(7);
  d1->setUniqueId(1500);
  t1->addItem(std::move(d1));

  Tile *t2 = map.getOrCreateTile(p2);
  t2->setHouseId(1);
  t2->setGround(cat.makeItem(100));
  auto d2 = cat.makeItem(800);
  d2->setUniqueId(999);
  t2->addItem(std::move(d2));

  Tile *tb = map.getOrCreateTile(p_block);
  tb->setGround(cat.makeItem(100));
  tb->addItem(cat.makeItem(102));
  map.getOrCreateTile(p_walk)->setGround(cat.makeItem(100));

  PropertyUniquenessIndex uid_index;
  uid_index.rebuild(map);

  // AID/UID/Tier bounds + kMaxItemTier (255) boundary & clamp
  const Item *live_d2 = t2->getItem(0);
  const auto d2_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *live_d2, t2, &cat.store, map);
  require(PropertyValidator::validateItemEdit(
              map, t2, *live_d2, d2_caps,
              {.action_id = 50, .unique_id = 500, .tier = 300})
                  .issues.size() == 3u,
          "AID/UID/Tier bounds errors");

  auto sword = cat.makeItem(700);
  const auto sw_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *sword, t2, &cat.store, map);
  require(!PropertyValidator::validateItemEdit(
               map, t2, *sword, sw_caps,
               {.tier = static_cast<int32_t>(kMaxItemTier)})
               .hasErrors() &&
              PropertyValidator::validateItemEdit(
                  map, t2, *sword, sw_caps,
                  {.tier = static_cast<int32_t>(kMaxItemTier) + 1})
                  .hasErrors(),
          "tier validation accepts kMaxItemTier (255) and rejects 256");
  const auto tier_plan = PropertyPlanner::planItemEditForItem(
      *sword, sw_caps, {.tier = static_cast<int32_t>(kMaxItemTier) + 50});
  require(tier_plan.update_tier &&
              tier_plan.tier == static_cast<uint8_t>(kMaxItemTier),
          "Item tier plan clamps cleanly to kMaxItemTier (255)");

  // DuplicateUniqueId + DuplicateDoorId warnings with conflict_pos
  const auto dups = PropertyValidator::validateItemEdit(
      map, t2, *live_d2, d2_caps, {.unique_id = 1500, .door_id = 7},
      {.warn_duplicate_door_id = true, .uniqueness_index = &uid_index});
  require(!dups.hasErrors() && dups.issues.size() == 2u &&
              dups.issues[0].warning_kind ==
                  PropertyValidationIssue::WarningKind::DuplicateUniqueId &&
              dups.issues[0].conflict_pos == p1 &&
              dups.issues[1].warning_kind ==
                  PropertyValidationIssue::WarningKind::DuplicateDoorId &&
              dups.issues[1].conflict_pos == p1,
          "DuplicateUniqueId + DuplicateDoorId warnings with conflict_pos");
  require(!PropertyValidator::validateItemEdit(map, t2, *live_d2, d2_caps,
                                               {.door_id = 0})
               .hasConfirmations(),
          "door_id == 0 must not trigger DuplicateDoorId");

  // Teleport OOB, blocking, void, walkable
  auto tele = cat.makeItem(500);
  const auto tele_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *tele, t1, &cat.store, map);
  require(PropertyValidator::validateItemEdit(
              map, t1, *tele, tele_caps, {.teleport_dest = Position{99, 10, 7}})
              .hasErrors(),
          "teleport OOB error");
  const auto tb_res = PropertyValidator::validateItemEdit(
      map, t1, *tele, tele_caps, {.teleport_dest = p_block});
  require(!tb_res.hasErrors() && tb_res.hasConfirmations() &&
              tb_res.issues[0].warning_kind ==
                  PropertyValidationIssue::WarningKind::InvalidTeleportDest &&
              tb_res.issues[0].confirm_label == "Save Anyway" &&
              tb_res.issues[0].cancel_label == "Change Destination",
          "blocking teleport warning labels");
  require(PropertyValidator::validateItemEdit(
              map, t1, *tele, tele_caps, {.teleport_dest = Position{40, 40, 7}})
                  .hasConfirmations() &&
              !PropertyValidator::validateItemEdit(map, t1, *tele, tele_caps,
                                                   {.teleport_dest = p_walk})
                   .hasConfirmations(),
          "void vs walkable teleport");

  // Text kMaxOtbmTextLength = 0xFFFEu exact boundary & maxTextLen warning
  auto book = cat.makeItem(400);
  const auto book_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *book, t1, &cat.store, map);
  require(!PropertyValidator::validateItemEdit(
               map, t1, *book, book_caps,
               {.text = std::string(kMaxOtbmTextLength, 'a')})
               .hasErrors() &&
              PropertyValidator::validateItemEdit(
                  map, t1, *book, book_caps,
                  {.text = std::string(kMaxOtbmTextLength + 1u, 'a')})
                  .hasErrors() &&
              PropertyValidator::validateItemEdit(map, t1, *book, book_caps,
                                                  {.text = "12345678901"})
                      .issues[0]
                      .warning_kind ==
                  PropertyValidationIssue::WarningKind::TextExceedsMaxLen,
          "book length boundary (kMaxOtbmTextLength=0xFFFE) & maxTextLen warning");

  // Podium, Creature, Spawn bounds
  auto pod = cat.makeItem(600);
  const auto pod_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *pod, t1, &cat.store, map);
  PodiumData bad_pod{.direction = 4, .look_head = 133, .look_addon = 4};
  PodiumData max_pod{.direction = 3,
                     .look_type = 65535,
                     .look_head = 132,
                     .look_addon = 3,
                     .look_mount = 65535};
  require(PropertyValidator::validateItemEdit(map, t1, *pod, pod_caps,
                                              {.podium = bad_pod})
                  .issues.size() == 3u &&
              !PropertyValidator::validateItemEdit(map, t1, *pod, pod_caps,
                                                   {.podium = max_pod})
                   .hasErrors(),
          "podium validation bounds (direction 0..3, colors 0..132, addon 0..3)");
  require(PropertyValidator::validateCreatureEdit(
              {.spawn_time = 0, .direction = 4})
                  .issues.size() == 2u &&
              PropertyValidator::validateSpawnEdit(
                  {.radius = 0, .npc_radius = 50}, 30)
                  .issues.size() == 2u,
          "creature & spawn validation bounds");
}

} // namespace

TME_TEST_MAIN(PropertyValidationTests) {
  try {
    PropertyServiceCatalog catalog;
    testUniquenessIndexAndExcludedInstances(catalog);
    testPropertyValidatorRules(catalog);
    std::cout << "PropertyValidationTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PropertyValidationTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
