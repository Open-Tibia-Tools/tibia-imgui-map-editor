#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/ItemFactory.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace PropertiesServicePolishTests {

template <typename RequireFn, typename MockDocT>
void runAll(const MapEditor::Domain::ItemDefinitionStore &base_store,
            RequireFn &&require) {
  using namespace MapEditor;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Properties;

  // Build extended catalog including WriteOnce, 1-step self-rotate, and 4-step cycle
  ItemDefinitionStore store;
  std::vector<ItemType> items = base_store.getItemTypes();
  auto add = [&](uint16_t sid, uint16_t cid, const char *name, auto &&cfg) {
    ItemType t;
    t.server_id = sid;
    t.client_id = cid;
    t.name = name;
    cfg(t);
    items.push_back(std::move(t));
  };
  add(401, 401, "scroll", [](ItemType &t) {
    t.flags = ItemFlag::CanReadText | ItemFlag::WriteOnce;
    t.maxTextLen = 64;
  });
  add(910, 910, "self rot", [](ItemType &t) {
    t.flags = ItemFlag::Rotatable;
    t.rotateTo = 910;
  });
  add(34082, 34082, "soulcutter", [](ItemType &t) {
    t.weapon_type = WeaponType::Sword;
    t.classification = 4;
  });
  store.setItems(std::move(items));

  auto makeItem = [&](uint16_t sid) {
    return ItemFactory::create(sid, store.getItemTypeByServerId(sid));
  };

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(store.getItemTypes());
  MockDocT doc(map, &client);

  const Position pos{10, 10, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(makeItem(100));

  // 1. Rotate-to variants resolution (cycle 900 -> 901 -> 902 -> 900, self-cycle excluded)
  auto chair = makeItem(900);
  const auto chair_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *chair, tile, &store, map.getVersion());
  require(chair_caps.rotate_variants == std::vector<uint16_t>({900u, 901u, 902u}),
          "Polish: rotate_variants must collect full rotateTo cycle");
  const auto self_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *makeItem(910), tile, &store, map.getVersion());
  require(self_caps.rotate_variants.empty(),
          "Polish: 1-item self-rotate must not populate rotate_variants");
  const auto sword_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *makeItem(34082), tile, &store, map.getVersion());
  require(sword_caps.rotate_variants.empty(),
          "Polish: non-rotatable item must have empty rotate_variants");

  // 2. Rotate-to server_id commit + ItemType re-resolution + 1-step Undo (tile item)
  tile->addItem(std::move(chair));
  const uint64_t chair_id = tile->getItem(0)->getInstanceId();
  const PropertyTarget chair_tgt{PropertyTargetKind::Item, pos, chair_id, {}};
  ItemPropertyEdit rot_edit = PropertyPlanner::readItemProperties(*tile->getItem(0));
  require(rot_edit.server_id == 900u, "Polish: readItemProperties must capture server_id");

  // Unlisted server_id is ignored for safety
  rot_edit.server_id = 700u;
  require(!PropertyPlanner::planItemEdit(map, chair_tgt, chair_caps, rot_edit, &store).has_changes,
          "Polish: server_id outside rotate_variants must be ignored");

  rot_edit.server_id = 902u;
  const auto rot_plan =
      PropertyPlanner::planItemEdit(map, chair_tgt, chair_caps, rot_edit, &store);
  require(rot_plan.has_changes && rot_plan.update_server_id && rot_plan.server_id == 902u,
          "Polish: planItemEdit must plan valid rotate variant change");
  require(PropertyApplier::applyItemEdit(doc, doc, rot_plan).applied &&
              tile->getItem(0)->getServerId() == 902u &&
              tile->getItem(0)->getType() != nullptr &&
              tile->getItem(0)->getType()->name == "chair s",
          "Polish: applyItemEdit must update server_id and re-resolve ItemType");
  require(!doc.undo().empty() && tile->getItem(0)->getServerId() == 900u &&
              tile->getItem(0)->getType()->name == "chair n",
          "Polish: 1-step Undo must restore original server_id and ItemType");

  // 3. WriteOnce capability flag
  const auto scroll_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *makeItem(401), tile, &store, map.getVersion());
  require(scroll_caps.writable_once && !scroll_caps.can_write_text &&
              scroll_caps.can_read_text && scroll_caps.shows_text_section,
          "Polish: WriteOnce capability flag must resolve cleanly");

  // 4. Forge Classification + Tier diagnosis (OTBM v4 vs OTBM v5 on 15.25 Protobuf 4.4)
  const ChunkedMap::MapVersion v4_proto{toRawOtbmVersion(OtbmVersion::V4), 1525, 4, 4};
  const ChunkedMap::MapVersion v5_proto{toRawOtbmVersion(OtbmVersion::V5), 1525, 4, 4};
  auto soulcutter = makeItem(34082);
  const auto sc_v4 = PropertyCapabilityResolver::resolveItemCapabilities(
      *soulcutter, tile, &store, v4_proto);
  const auto sc_v5 = PropertyCapabilityResolver::resolveItemCapabilities(
      *soulcutter, tile, &store, v5_proto);
  require(sc_v4.classification == 4u && sc_v4.supports_tier && !sc_v4.tier_omitted_by_format,
          "Polish: soulcutter (34082) on OTBM v4 (4.4) must enable Forge Classification + Tier");
  require(sc_v5.classification == 4u && !sc_v5.supports_tier && sc_v5.tier_omitted_by_format,
          "Polish: soulcutter (34082) on OTBM v5 (4.4) must omit Tier with tier_omitted_by_format=true");

  // 5. ContainerEditSession auto-expand nested containers (DFS pre-order) + nested rotate commit/undo
  const Position cpos{14, 14, 7};
  Tile *ctile = map.getOrCreateTile(cpos);
  ctile->setGround(makeItem(100));
  auto root_bp = makeItem(301);
  auto bag_a = makeItem(302);
  auto bag_a_inner = makeItem(302);
  bag_a_inner->addContainerItem(makeItem(900)); // rotatable chair deeply nested
  bag_a->addContainerItem(std::move(bag_a_inner));
  auto bag_b = makeItem(302);
  root_bp->addContainerItem(std::move(bag_a));
  root_bp->addContainerItem(std::move(bag_b));
  ctile->addItem(std::move(root_bp));

  const uint64_t bp_id = ctile->getItem(0)->getInstanceId();
  ContainerEditSession sess;
  require(sess.open(map, cpos, bp_id, &store), "Polish: open nested container session");
  const std::vector<ContainerPath> expected_dfs = {{}, {0}, {0, 0}, {1}};
  require(sess.getOpenContainers() == expected_dfs,
          "Polish: ContainerEditSession::open must auto-expand ALL nested containers in DFS pre-order");
  require(sess.closeNestedContainer({0}) &&
              sess.getOpenContainers() == std::vector<ContainerPath>({{}, {1}}),
          "Polish: manual close of auto-expanded parent must also close its descendants");
  require(sess.openNestedContainer({0}, &store) &&
              sess.getOpenContainers() == std::vector<ContainerPath>({{}, {1}, {0}}),
          "Polish: re-opening closed nested container must work cleanly");

  // Rotate deeply nested chair {0, 0, 0} -> 901 inside container session & commit/undo
  ItemPropertyEdit nested_rot =
      PropertyPlanner::readItemProperties(*sess.getItemAt({0, 0, 0}));
  nested_rot.server_id = 901u;
  require(sess.applyEditToItem({0, 0, 0}, chair_caps, nested_rot, map.getWidth(),
                               map.getHeight(), &store) &&
              sess.getItemAt({0, 0, 0})->getServerId() == 901u,
          "Polish: ContainerEditSession must apply Rotate-to edit to nested child");
  require(PropertyApplier::applyContainerSessionCommit(doc, doc, sess).applied &&
              ctile->getItem(0)->getContainerItems()[0]->getContainerItems()[0]
                      ->getContainerItems()[0]->getServerId() == 901u,
          "Polish: atomic container commit must persist rotated nested item");
  require(!doc.undo().empty() &&
              ctile->getItem(0)->getContainerItems()[0]->getContainerItems()[0]
                      ->getContainerItems()[0]->getServerId() == 900u,
          "Polish: single undo must revert rotated nested container item");
}

} // namespace PropertiesServicePolishTests
