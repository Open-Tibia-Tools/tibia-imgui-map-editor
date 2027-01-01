#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/ContainerSessionActions.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/PropertyValidator.h"
#include "Tests/PropertiesServiceTestFixture.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;
using PropertiesServiceTestSupport::MockDocumentSession;
using PropertiesServiceTestSupport::PropertyServiceCatalog;
using PropertiesServiceTestSupport::require;

void testContainerSessionStackAndAtomicCommit(
    const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());
  MockDocumentSession doc(map, &client);

  const Position pos{12, 12, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(cat.makeItem(100));

  // Root Backpack(vol=4) -> [Bag0(vol=2) -> [Sword], Bag1(vol=2) -> [Coin]]
  auto root_bp = cat.makeItem(301);
  auto bag0 = cat.makeItem(302);
  bag0->addContainerItem(cat.makeItem(700));
  auto bag1 = cat.makeItem(302);
  bag1->addContainerItem(cat.makeItem(200));
  root_bp->addContainerItem(std::move(bag0));
  root_bp->addContainerItem(std::move(bag1));
  tile->addItem(std::move(root_bp));

  const Item *live_root = tile->getItem(0);
  const uint64_t root_id = live_root->getInstanceId();
  const uint64_t bag0_id = live_root->getContainerItems()[0]->getInstanceId();
  const uint64_t sword_id =
      live_root->getContainerItems()[0]->getContainerItems()[0]->getInstanceId();
  const uint64_t bag1_id = live_root->getContainerItems()[1]->getInstanceId();
  const uint64_t coin_id =
      live_root->getContainerItems()[1]->getContainerItems()[0]->getInstanceId();

  // Rollback (Cancel) leaves map & history untouched
  {
    ContainerEditSession cancelled;
    require(cancelled.open(map, pos, root_id) &&
                cancelled.addItem({}, 200, &cat.store) &&
                cancelled.hasChanges(map),
            "working copy edit");
    cancelled.close();
    require(live_root->getContainerItems().size() == 2u &&
                !doc.getHistoryManager().canUndo() &&
                doc.notifyCalls() == 0u,
            "rollback must not touch map or history");
  }

  // Full FE-5 stack + cross-container move + cycle reject + copy/paste + atomic commit
  ContainerEditSession s;
  require(s.open(map, pos, root_id) &&
              s.openNestedContainer({0}, &cat.store) &&
              s.openNestedContainer({1}, &cat.store) &&
              s.selectActiveItem({0, 0}),
          "open nested backpack stack");
  require(!s.moveItem({}, 0, {0}, 0, &cat.store), "reject self-cycle move");

  // Move Bag0({0}) into Bag1({1}) at slot 0: Bag1 -> {0}, Bag0 -> {0,0}, Sword -> {0,0,0}, Coin -> {0,1}
  require(s.moveItem({}, 0, {1}, 0, &cat.store), "cross-container move");
  require(s.getActiveItemPath() == ContainerPath({0, 0, 0}) &&
              s.getItemAt({0, 0, 0}) != nullptr &&
              s.getItemAt({0, 0, 0})->getInstanceId() == sword_id &&
              s.getItemAt({0, 0}) != nullptr &&
              s.getItemAt({0, 0})->getInstanceId() == bag0_id &&
              s.getItemAt({0}) != nullptr &&
              s.getItemAt({0})->getInstanceId() == bag1_id &&
              s.getItemAt({0, 1}) != nullptr &&
              s.getItemAt({0, 1})->getInstanceId() == coin_id &&
              s.getOpenContainers() ==
                  std::vector<ContainerPath>({{}, {0}, {0, 0}}),
          "cross-container path remap & parent-first stack invariant");
  require(!s.moveItem({}, 0, {0, 0}, 0, &cat.store),
          "reject ancestor->descendant cycle");
  require(!s.addItem({0}, 200, &cat.store),
          "reject add past destination volume");

  require(s.copyContents({0}) == 2u && s.pasteContents({}, &cat.store) == 2u &&
              s.getItemAt({1}) != nullptr &&
              s.getItemAt({1})->getInstanceId() == 0u &&
              s.getItemAt({2}) != nullptr &&
              s.getItemAt({2})->getInstanceId() == 0u,
          "copy/paste up to volume with original_instance_id == 0");

  const auto sword_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *s.getActiveItem(), tile, &cat.store, map);
  require(s.applyEditToItem({0, 0, 0}, sword_caps, {.action_id = 500}),
          "edit nested active item");
  require(s.closeNestedContainer({0}) &&
              s.getOpenContainers() == std::vector<ContainerPath>{{}} &&
              s.getActiveItemPath() == ContainerPath{0},
          "closeNestedContainer closes descendants & updates active path");

  // Atomic commit: 1 undo entry, surviving original_instance_ids preserved, pasted stamped fresh
  require(PropertyApplier::applyContainerSessionCommit(doc, doc, s).applied &&
              doc.getHistoryManager().canUndo() &&
              doc.notifyCalls() == 1u,
          "atomic commit pushes 1 undo entry");
  const Item *c_root = tile->getItem(0);
  const Item *c_bag1 = c_root->getContainerItems()[0].get();
  const Item *c_bag0 = c_bag1->getContainerItems()[0].get();
  const Item *c_sword = c_bag0->getContainerItems()[0].get();
  const Item *c_coin = c_bag1->getContainerItems()[1].get();
  const Item *p_a = c_root->getContainerItems()[1].get();
  const Item *p_b = c_root->getContainerItems()[2].get();
  require(c_root->getInstanceId() == root_id &&
              c_bag1->getInstanceId() == bag1_id &&
              c_bag0->getInstanceId() == bag0_id &&
              c_sword->getInstanceId() == sword_id &&
              c_sword->getActionId() == 500u &&
              c_coin->getInstanceId() == coin_id,
          "surviving/moved items preserve original_instance_id");
  require(p_a->getInstanceId() != 0u && p_b->getInstanceId() != 0u &&
              p_a->getInstanceId() != bag0_id &&
              p_b->getInstanceId() != coin_id &&
              p_a->getInstanceId() != p_b->getInstanceId(),
          "pasted items receive fresh unique ABA tokens");

  // Single undo restores pre-session tree; recursive direct item edit + dockable immediate ops
  require(!doc.undo().empty() && !doc.getHistoryManager().canUndo() &&
              tile->getItem(0)->getContainerItems().size() == 2u &&
              tile->getItem(0)->getContainerItems()[0]->getContainerItems()[0]
                      ->getActionId() == 0u,
          "1-step undo restores full container tree");
  const Item *restored_sword =
      tile->getItem(0)->getContainerItems()[0]->getContainerItems()[0].get();
  const PropertyTarget nested_tgt{PropertyTargetKind::Item, pos,
                                  restored_sword->getInstanceId(), {}};
  require(PropertyApplier::applyItemEdit(
              doc, doc,
              PropertyPlanner::planItemEdit(map, nested_tgt, sword_caps,
                                            {.action_id = 777}))
                  .applied &&
              restored_sword->getActionId() == 777u,
          "recursive PropertyApplier::applyItemEdit on nested child");
  const uint64_t restored_bag0_id =
      tile->getItem(0)->getContainerItems()[0]->getInstanceId();
  require(PropertyApplier::addContainerItem(doc, doc, pos, root_id, 200).applied &&
              PropertyApplier::moveContainerItem(doc, doc, pos, root_id, 2,
                                                 root_id, 0)
                  .applied &&
              tile->getItem(0)->getContainerItems()[0]->getServerId() == 200u &&
              !PropertyApplier::moveContainerItem(doc, doc, pos, root_id, 1,
                                                  restored_bag0_id, 0)
                   .applied &&
              PropertyApplier::removeContainerItem(doc, doc, pos, root_id, 0)
                  .applied &&
              tile->getItem(0)->getContainerItems().size() == 2u,
          "dockable immediate container add/move/cycle-reject/remove");
}

void testAutoExpandDfsAndNestedRotate(const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());
  MockDocumentSession doc(map, &client);

  const Position cpos{14, 14, 7};
  Tile *ctile = map.getOrCreateTile(cpos);
  ctile->setGround(cat.makeItem(100));
  auto root_bp = cat.makeItem(301);
  auto bag_a = cat.makeItem(302);
  auto bag_a_inner = cat.makeItem(302);
  bag_a_inner->addContainerItem(cat.makeItem(900)); // rotatable chair deeply nested
  bag_a->addContainerItem(std::move(bag_a_inner));
  auto bag_b = cat.makeItem(302);
  root_bp->addContainerItem(std::move(bag_a));
  root_bp->addContainerItem(std::move(bag_b));
  ctile->addItem(std::move(root_bp));

  const uint64_t bp_id = ctile->getItem(0)->getInstanceId();
  ContainerEditSession sess;
  require(sess.open(map, cpos, bp_id, &cat.store),
          "open nested container session");
  const std::vector<ContainerPath> expected_dfs = {{}, {0}, {0, 0}, {1}};
  require(sess.getOpenContainers() == expected_dfs,
          "ContainerEditSession::open must auto-expand ALL nested containers in DFS pre-order");
  require(sess.closeNestedContainer({0}) &&
              sess.getOpenContainers() == std::vector<ContainerPath>({{}, {1}}),
          "manual close of auto-expanded parent must also close its descendants");
  require(sess.openNestedContainer({0}, &cat.store) &&
              sess.getOpenContainers() ==
                  std::vector<ContainerPath>({{}, {1}, {0}}),
          "re-opening closed nested container must work cleanly");

  // Rotate deeply nested chair {0, 0, 0} -> 901 inside container session & commit/undo
  const auto chair_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *sess.getItemAt({0, 0, 0}), ctile, &cat.store, map);
  ItemPropertyEdit nested_rot =
      PropertyPlanner::readItemProperties(*sess.getItemAt({0, 0, 0}));
  nested_rot.server_id = 901u;
  require(sess.applyEditToItem({0, 0, 0}, chair_caps, nested_rot, map.getWidth(),
                               map.getHeight(), &cat.store) &&
              sess.getItemAt({0, 0, 0})->getServerId() == 901u,
          "ContainerEditSession must apply Rotate-to edit to nested child");
  require(PropertyApplier::applyContainerSessionCommit(doc, doc, sess).applied &&
              ctile->getItem(0)->getContainerItems()[0]->getContainerItems()[0]
                      ->getContainerItems()[0]->getServerId() == 901u,
          "atomic container commit must persist rotated nested item");
  require(!doc.undo().empty() &&
              ctile->getItem(0)->getContainerItems()[0]->getContainerItems()[0]
                      ->getContainerItems()[0]->getServerId() == 900u,
          "single undo must revert rotated nested container item");
}

void testPickupableEnforcementAndLegacyPreservation(
    const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());
  MockDocumentSession doc(map, &client);

  const Position ppos{30, 30, 7};
  Tile *ptile = map.getOrCreateTile(ppos);
  ptile->setGround(cat.makeItem(100));
  auto bp = cat.makeItem(301); // Backpack (vol=4, pickupable)
  // Legacy map loaded from disk containing a non-pickupable rock (102)
  bp->addContainerItem(cat.makeItem(102));
  bp->addContainerItem(cat.makeItem(200)); // pickupable gold coin
  ptile->addItem(std::move(bp));
  const uint64_t p_bp_id = ptile->getItem(0)->getInstanceId();

  // Direct PropertyApplier::addContainerItem rejects non-pickupable items cleanly
  const size_t n_before = doc.notifyCalls();
  const auto bad_direct =
      PropertyApplier::addContainerItem(doc, doc, ppos, p_bp_id, 102u);
  require(!bad_direct.applied && bad_direct.rejected_not_pickupable &&
              !bad_direct.target_missing &&
              !doc.getHistoryManager().canUndo() &&
              doc.notifyCalls() == n_before &&
              ptile->getItem(0)->getContainerItems().size() == 2u,
          "PropertyApplier::addContainerItem must reject non-pickupable item");

  // Direct PropertyApplier::addContainerItem allows pickupable item + Undo
  const auto good_direct =
      PropertyApplier::addContainerItem(doc, doc, ppos, p_bp_id, 200u);
  require(good_direct.applied && !good_direct.rejected_not_pickupable &&
              ptile->getItem(0)->getContainerItems().size() == 3u &&
              !doc.undo().empty() &&
              ptile->getItem(0)->getContainerItems().size() == 2u,
          "PropertyApplier::addContainerItem must allow pickupable item with Undo");

  // ContainerEditSession: rejects non-pickupable addItem & pasteContents while
  // allowing edits, reorders, and deletion of pre-existing legacy items
  ContainerEditSession psess;
  require(psess.open(map, ppos, p_bp_id, &cat.store),
          "ContainerEditSession must open container with legacy non-pickupable child");
  require(!psess.addItem({}, 102u, &cat.store) &&
              !psess.addItem({}, 500u, &cat.store) &&
              !psess.addItem({}, 100u, &cat.store) &&
              psess.getWorkingRoot()->getContainerItems().size() == 2u,
          "ContainerEditSession::addItem must reject non-pickupable items");

  const auto rock_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *psess.getItemAt({0}), ptile, &cat.store, map);
  require(psess.applyEditToItem({0}, rock_caps, {.action_id = 4444},
                                map.getWidth(), map.getHeight(), &cat.store) &&
              psess.moveItem({}, 0, {}, 1, &cat.store) &&
              psess.getItemAt({1})->getServerId() == 102u &&
              psess.getItemAt({1})->getActionId() == 4444u,
          "legacy non-pickupable item in container must edit & reorder cleanly");

  require(psess.copyContents({}) == 2u, "copyContents copies existing children");
  size_t rejected_cnt = 0u;
  require(psess.pasteContents({}, &cat.store, &rejected_cnt) == 1u &&
              rejected_cnt == 1u &&
              psess.getWorkingRoot()->getContainerItems().size() == 3u &&
              psess.getItemAt({2})->getServerId() == 200u,
          "pasteContents must paste pickupable items and reject non-pickupable items");

  require(psess.addItem({}, 302u, &cat.store) &&
              psess.getWorkingRoot()->getContainerItems().size() == 4u &&
              psess.removeItem({}, 1) &&
              psess.getWorkingRoot()->getContainerItems().size() == 3u,
          "pickupable addItem and legacy non-pickupable removeItem must succeed");
  require(PropertyApplier::applyContainerSessionCommit(doc, doc, psess).applied &&
              ptile->getItem(0)->getContainerItems().size() == 3u &&
              !doc.undo().empty() &&
              ptile->getItem(0)->getContainerItems().size() == 2u &&
              ptile->getItem(0)->getContainerItems()[0]->getServerId() == 102u,
          "atomic commit & 1-step Undo must preserve legacy container round-trip");
}

void testSubtreeUidExclusionExternalDivergenceAndSessionActions(
    const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());

  const Position p_cont{10, 10, 7};
  const Position p_other{12, 12, 7};

  Tile *t_cont = map.getOrCreateTile(p_cont);
  t_cont->setGround(cat.makeItem(100));
  auto bp = cat.makeItem(301);
  auto child_a = cat.makeItem(700);
  child_a->setUniqueId(5000);
  auto child_b = cat.makeItem(700);
  child_b->setUniqueId(5001);
  auto child_tp = cat.makeItem(500);
  bp->addContainerItem(std::move(child_a));
  bp->addContainerItem(std::move(child_b));
  bp->addContainerItem(std::move(child_tp));
  t_cont->addItem(std::move(bp));

  Tile *t_other = map.getOrCreateTile(p_other);
  t_other->setGround(cat.makeItem(100));
  auto ext_item = cat.makeItem(700);
  ext_item->setUniqueId(6000);
  t_other->addItem(std::move(ext_item));

  Item *live_bp = t_cont->getItem(0);
  const uint64_t root_id = live_bp->getInstanceId();
  const uint64_t a_id = live_bp->getContainerItems()[0]->getInstanceId();
  const uint64_t b_id = live_bp->getContainerItems()[1]->getInstanceId();
  const uint64_t tp_id = live_bp->getContainerItems()[2]->getInstanceId();

  PropertyUniquenessIndex uid_index;
  uid_index.rebuild(map);

  // collectOriginalInstanceIds preserves removed child IDs & suppresses false self-subtree conflict
  ContainerEditSession session;
  require(session.open(map, p_cont, root_id, &cat.store), "open session");
  require(session.removeItem({}, 0), "remove original child_a");
  const std::span<const uint64_t> orig_ids =
      session.collectOriginalInstanceIds();
  require(orig_ids.size() == 4u &&
              std::ranges::find(orig_ids, root_id) != orig_ids.end() &&
              std::ranges::find(orig_ids, a_id) != orig_ids.end() &&
              std::ranges::find(orig_ids, b_id) != orig_ids.end() &&
              std::ranges::find(orig_ids, tp_id) != orig_ids.end(),
          "collectOriginalInstanceIds() must preserve removed original child IDs");

  require(uid_index.findConflict(5000, p_cont, b_id).has_value(),
          "baseline conflict expected without subtree exclusion");
  require(!uid_index.findConflict(5000, p_cont, b_id, orig_ids).has_value(),
          "excluded_instance_ids must suppress pre-commit container subtree UID conflict");
  require(uid_index.findConflict(6000, p_cont, b_id, orig_ids) == p_other,
          "external map UID conflict must still be reported");

  const Item *working_b = session.getItemAt({0});
  const auto b_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *working_b, t_cont, &cat.store, map);
  const ItemValidationOptions opts{
      .warn_duplicate_door_id = true,
      .uniqueness_index = &uid_index,
      .excluded_uid_instance_ids = orig_ids,
  };
  require(!PropertyValidator::validateItemEdit(map, t_cont, *working_b, b_caps,
                                               {.unique_id = 5000}, opts)
               .hasConfirmations(),
          "validateItemEdit must accept reused container-subtree UID with excluded_uid_instance_ids");
  require(PropertyValidator::validateItemEdit(map, t_cont, *working_b, b_caps,
                                              {.unique_id = 6000}, opts)
              .hasConfirmations(),
          "validateItemEdit must still warn on external map UID conflict");

  // ContainerSessionActions: openSessionForTarget (nested child), subtitle,
  // validateContainerTree (intra-container swap vs duplicate vs external), reload
  ContainerEditSession act_sess;
  PropertyTarget out_root_tgt{};
  ItemPropertyCapabilities out_root_caps{};
  const PropertyTarget nested_b =
      PropertyTargetResolver::resolveByInstanceId(map, p_cont, b_id);
  require(ContainerSessionActions::openSessionForTarget(
              act_sess, map, *t_cont, nested_b, &client, nullptr, out_root_tgt,
              out_root_caps) &&
              out_root_tgt.instance_id == root_id &&
              act_sess.getActiveItemPath() == ContainerPath{1u} &&
              ContainerSessionActions::formatItemSubtitle(act_sess, {1u}, &client) ==
                  "Inside: backpack (Slot 2)",
          "openSessionForTarget must root at outer container and focus nested child");

  const ContainerSessionActions::ContainerActionContext act_ctx{
      .map = &map,
      .client_data = &client,
      .validation_options = {.warn_duplicate_door_id = true,
                             .uniqueness_index = &uid_index},
      .show_notifications = false,
  };
  // Swap UIDs 5000 <-> 5001 inside working tree -> zero warnings
  require(act_sess.applyEditToItem({0u}, b_caps, {.unique_id = 5001},
                                   map.getWidth(), map.getHeight(), &cat.store) &&
              act_sess.applyEditToItem({1u}, b_caps, {.unique_id = 5000},
                                       map.getWidth(), map.getHeight(),
                                       &cat.store),
          "apply swapped UIDs inside working tree");
  const auto swap_val =
      ContainerSessionActions::validateContainerTree(act_sess, act_ctx);
  require(!swap_val.validation.hasErrors() &&
              !swap_val.validation.hasConfirmations(),
          "validateContainerTree must accept intra-container UID swap with zero false warnings");

  // Duplicate UID 5000 on both children -> warns DuplicateUniqueId
  require(act_sess.applyEditToItem({0u}, b_caps, {.unique_id = 5000},
                                   map.getWidth(), map.getHeight(), &cat.store),
          "apply duplicate UID inside working tree");
  const auto dup_val =
      ContainerSessionActions::validateContainerTree(act_sess, act_ctx);
  require(!dup_val.validation.hasErrors() &&
              dup_val.validation.hasConfirmations() &&
              dup_val.validation.issues[0].warning_kind ==
                  PropertyValidationIssue::WarningKind::DuplicateUniqueId,
          "validateContainerTree must detect genuine intra-container duplicate UID");

  // External UID 6000 -> warns with conflict_pos == p_other
  require(act_sess.applyEditToItem({0u}, b_caps, {.unique_id = 6000},
                                   map.getWidth(), map.getHeight(), &cat.store),
          "apply external colliding UID inside working tree");
  const auto ext_val =
      ContainerSessionActions::validateContainerTree(act_sess, act_ctx);
  require(ext_val.validation.hasConfirmations() &&
              ext_val.validation.issues[0].conflict_pos == p_other,
          "validateContainerTree must report external map UID conflict position");

  // External divergence detection, acknowledgment baseline, working-tree diff,
  // and narrow teleport patching
  ContainerEditSession div_sess;
  require(div_sess.open(map, p_cont, root_id, &cat.store) &&
              !div_sess.hasUnacknowledgedExternalDivergence(map) &&
              !div_sess.hasWorkingTreeChanges(),
          "freshly opened container session has no external divergence or working changes");

  const Position dest{15, 15, 7};
  require(div_sess.setItemTeleportDestination({2u}, dest) &&
              div_sess.hasWorkingTreeChanges() &&
              !div_sess.hasUnacknowledgedExternalDivergence(map) &&
              div_sess.getItemAt({2u})->getTeleportDestination() != nullptr &&
              *div_sess.getItemAt({2u})->getTeleportDestination() == dest &&
              div_sess.getItemAt({2u})->getActionId() == 0u,
          "setItemTeleportDestination must patch only teleport_dest and mark working tree changed");

  t_cont->addContainerItem(*live_bp, cat.makeItem(200));
  require(div_sess.hasUnacknowledgedExternalDivergence(map),
          "hasUnacknowledgedExternalDivergence must detect external child addition");

  // Acknowledging external state suppresses repeated divergence on unrelated
  // map edits, while a subsequent real container mutation re-triggers it.
  div_sess.acknowledgeExternalState(map);
  require(!div_sess.hasUnacknowledgedExternalDivergence(map) &&
              div_sess.hasWorkingTreeChanges(),
          "acknowledgeExternalState updates unacknowledged baseline while preserving working changes");
  t_other->addItem(cat.makeItem(200));
  require(!div_sess.hasUnacknowledgedExternalDivergence(map),
          "unrelated tile mutation must not trigger unacknowledged external divergence");
  live_bp->getMutableContainerItem(0)->setActionId(777);
  require(div_sess.hasUnacknowledgedExternalDivergence(map),
          "second external mutation on the container itself must re-trigger unacknowledged divergence");

  require(ContainerSessionActions::reloadSessionPreservingSelection(
              div_sess, map, out_root_tgt, &client) &&
              !div_sess.hasUnacknowledgedExternalDivergence(map),
          "reloadSessionPreservingSelection resets external divergence snapshots");

  live_bp->getMutableContainerItem(1)->setActionId(444);
  require(div_sess.hasUnacknowledgedExternalDivergence(map),
          "hasUnacknowledgedExternalDivergence must detect external child attribute edit");
  require(div_sess.open(map, p_cont, root_id, &cat.store) &&
              !div_sess.hasUnacknowledgedExternalDivergence(map),
          "re-opening resets snapshot after external edit");

  live_bp->removeContainerItem(live_bp->getContainerItems().size() - 1u);
  require(div_sess.hasUnacknowledgedExternalDivergence(map),
          "hasUnacknowledgedExternalDivergence must detect external child removal");

  // Empty container still satisfies isItemContainer() without allocating ExtendedAttributes
  auto empty_bag = cat.makeItem(302);
  auto plain_sword = cat.makeItem(700);
  require(!empty_bag->hasExtendedAttributes() &&
              ContainerEditSession::isItemContainer(*empty_bag, &cat.store) &&
              !empty_bag->hasExtendedAttributes() &&
              !ContainerEditSession::isItemContainer(*plain_sword, &cat.store),
          "isItemContainer must recognize empty containers via ItemType without allocating ExtendedAttributes");
}

} // namespace

TME_TEST_MAIN(ContainerSessionTests) {
  try {
    PropertyServiceCatalog catalog;
    testContainerSessionStackAndAtomicCommit(catalog);
    testAutoExpandDfsAndNestedRotate(catalog);
    testPickupableEnforcementAndLegacyPreservation(catalog);
    testSubtreeUidExclusionExternalDivergenceAndSessionActions(catalog);
    std::cout << "ContainerSessionTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ContainerSessionTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
