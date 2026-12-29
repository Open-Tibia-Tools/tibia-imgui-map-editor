#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Map/ContainerCleanupUtils.h"
#include "Services/Map/MapCleanupService.h"
#include "Services/Map/MapParityValidator.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace MapParityValidatorExtraCases {

inline void requireExtra(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline size_t countExtraRule(
    const MapEditor::Services::ParityScanReport &report,
    MapEditor::Services::ParityRuleId rule,
    std::optional<MapEditor::Services::ParitySeverity> sev = std::nullopt) {
  size_t count = 0;
  for (const auto &issue : report.issues) {
    if (issue.rule == rule && (!sev.has_value() || issue.severity == *sev)) {
      ++count;
    }
  }
  return count;
}

inline void testWaypointStringConstraints() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;

  ClientVersion canary_cv(3, 1525, "15.25", 4);
  canary_cv.setDataSource(ItemDataSource::Protobuf);
  canary_cv.setOtbMajor(4);

  ClientVersion tfs_cv(1, 1098, "10.98", 57);
  tfs_cv.setDataSource(ItemDataSource::OTB);
  tfs_cv.setOtbMajor(3);

  ChunkedMap map;
  map.createNew(64, 64, 1525);
  map.setFormatProfile(resolveDefaultMapFormatProfile(canary_cv));
  auto ver = map.getVersion();
  ver.items_major_version = 4;
  ver.items_minor_version = 4;
  map.setVersion(ver);

  const Position pos_ok{10, 10, 7};
  const Position pos_long{12, 12, 7};
  const Position pos_unsafe{14, 14, 7};
  map.addWaypoint("SafeWaypoint", pos_ok);
  map.addWaypoint(std::string(8200u, 'w'), pos_long);
  std::string bad_bytes = "wp_";
  bad_bytes.push_back(static_cast<char>(0xFE));
  map.addWaypoint(bad_bytes, pos_unsafe);

  MapParityValidator validator;
  const ParityScanReport &rep = validator.scan(map, nullptr, 0u, &canary_cv);

  bool saw_oversized_wp = false;
  bool saw_unsafe_wp = false;
  for (const auto &issue : rep.issues) {
    if (issue.rule == ParityRuleId::OversizedString &&
        issue.severity == ParitySeverity::Error &&
        issue.position == pos_long) {
      saw_oversized_wp = true;
    }
    if (issue.rule == ParityRuleId::UnsafeStringBytes &&
        issue.severity == ParitySeverity::Error &&
        issue.position == pos_unsafe) {
      saw_unsafe_wp = true;
    }
  }
  requireExtra(saw_oversized_wp,
               "Canary waypoint >= 8192 bytes must emit OversizedString Error with waypoint position");
  requireExtra(saw_unsafe_wp,
               "Canary waypoint with 0xFE byte must emit UnsafeStringBytes Warning with waypoint position");

  // Control: TFS allows 8200-byte / 0xFE waypoint names (wire limit is 65535)
  ChunkedMap tfs_map;
  tfs_map.createNew(64, 64, 1098);
  tfs_map.setFormatProfile(resolveDefaultMapFormatProfile(tfs_cv));
  auto tver = tfs_map.getVersion();
  tver.items_major_version = 3;
  tver.items_minor_version = 57;
  tfs_map.setVersion(tver);
  tfs_map.addWaypoint(std::string(8200u, 'w'), pos_long);
  tfs_map.addWaypoint(bad_bytes, pos_unsafe);
  const ParityScanReport &tfs_rep =
      validator.scan(tfs_map, nullptr, 0u, &tfs_cv);
  requireExtra(tfs_rep.error_count == 0u && tfs_rep.warning_count == 0u,
               "TFS must not trigger Canary 8192/0xFD limits on waypoint names");
}

inline void testFixAllSafeMismatchedCachedMapGuard() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Domain::History;
  using namespace MapEditor::Services;

  ClientDataService cd;
  {
    ItemType g;
    g.server_id = 100;
    g.client_id = 100;
    g.group = ItemGroup::Ground;
    cd.getItemTypes().push_back(std::move(g));

    ItemType dep;
    dep.server_id = 204;
    dep.client_id = 204;
    dep.group = ItemGroup::Deprecated;
    cd.getItemTypes().push_back(std::move(dep));
    cd.rebuildItemIndexes();
  }
  const auto *store = &cd.getItemDefinitionStore();
  const uint64_t epoch = cd.getCatalogEpoch();

  ClientVersion tfs_cv(1, 1098, "10.98", 57);
  tfs_cv.setDataSource(ItemDataSource::OTB);
  tfs_cv.setOtbMajor(3);

  auto makeValidTfsMap = [&]() {
    ChunkedMap m;
    m.createNew(32, 32, 1098);
    m.setFormatProfile(resolveDefaultMapFormatProfile(tfs_cv));
    auto v = m.getVersion();
    v.items_major_version = 3;
    v.items_minor_version = 57;
    m.setVersion(v);
    return m;
  };

  auto makeHouse = [](uint32_t id, std::string name) {
    auto h = std::make_unique<House>(id);
    h->name = std::move(name);
    h->town_id = 1;
    h->entry_position = Position{1, 1, 7};
    return h;
  };

  // Map A has a 0-tile house #10 and deprecated item at (2,2,7)
  ChunkedMap map_a = makeValidTfsMap();
  map_a.addHouse(makeHouse(10, "EmptyA"));
  Tile *ta = map_a.getOrCreateTile({2, 2, 7});
  ta->emplaceGround(100, cd.getItemTypeByServerId(100));
  ta->addItemDirect(std::make_unique<Item>(204));

  // Map B is clean and has a live house #10 with a valid tile
  ChunkedMap map_b = makeValidTfsMap();
  map_b.addHouse(makeHouse(10, "LiveB"));
  Tile *tb = map_b.getOrCreateTile({2, 2, 7});
  tb->emplaceGround(100, cd.getItemTypeByServerId(100));
  tb->setHouseId(10);

  MapParityValidator validator;
  const ParityScanReport &rep_a = validator.scan(map_a, store, epoch, &tfs_cv);
  requireExtra(rep_a.fixable_count == 2u && rep_a.stats.chunks_rescanned == 1u,
               "Map A must report 2 fixable errors");

  // Scanning clean map_b after map_a invalidates cache and fixAllSafe leaves map_b untouched
  const ParityScanReport &rep_b = validator.scan(map_b, store, epoch, &tfs_cv);
  const auto &vb = map_b.getVersion();
  const EffectiveFormatRules rules_b = resolveFormatRules(
      map_b.getFormatProfile(), &tfs_cv, vb.items_major_version,
      vb.items_minor_version);
  HistoryManager hist_b;
  const ParityFixResult res_b =
      validator.fixAllSafe(map_b, store, rules_b, rep_b.issues, &hist_b);
  requireExtra(rep_b.stats.chunks_rescanned == 1u &&
                   rep_b.stats.chunks_reused == 0u && !res_b.anyChanged() &&
                   !hist_b.canUndo() && map_b.getHouse(10) != nullptr,
               "fixAllSafe on clean map_b must rescan and leave map_b untouched");

  // Scanning and calling live fixAllSafe on map_c fixes map_c undoably
  ChunkedMap map_c = makeValidTfsMap();
  auto prof_c = map_c.getFormatProfile();
  prof_c.compress_gzip = true;
  map_c.setFormatProfile(prof_c);
  map_c.addHouse(makeHouse(77, "EmptyC"));

  const ParityScanReport &rep_c = validator.scan(map_c, store, epoch, &tfs_cv);
  const auto &vc = map_c.getVersion();
  const EffectiveFormatRules rules_c = resolveFormatRules(
      map_c.getFormatProfile(), &tfs_cv, vc.items_major_version,
      vc.items_minor_version);
  HistoryManager hist_c;
  const ParityFixResult res_c =
      validator.fixAllSafe(map_c, store, rules_c, rep_c.issues, &hist_c);
  requireExtra(res_c.anyChanged() && res_c.houses_removed == 1u &&
                   res_c.map_properties_changed && !map_c.isCompressed() &&
                   map_c.getHouse(77) == nullptr && hist_c.canUndo(),
               "fixAllSafe on map_c must fix map_c issues undoably");
  requireExtra(!hist_c.undo(&map_c, store).empty() && map_c.isCompressed() &&
                   map_c.getHouse(77) != nullptr,
               "Undo must restore map_c after fixAllSafe");
  requireExtra(!hist_c.redo(&map_c, store).empty() && !map_c.isCompressed() &&
                   map_c.getHouse(77) == nullptr,
               "Redo must reapply fixAllSafe on map_c");
}

inline void testAbaInstanceIdSafety() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;

  ItemDefinitionStore catalog;
  ItemType g;
  g.server_id = g.client_id = 100;
  g.group = ItemGroup::Ground;
  ItemType dep;
  dep.server_id = dep.client_id = 204;
  dep.group = ItemGroup::Deprecated;
  catalog.setItems({g, dep});

  ClientVersion tfs_cv(1, 1098, "10.98", 57);
  tfs_cv.setDataSource(ItemDataSource::OTB);
  tfs_cv.setOtbMajor(3);

  MapParityValidator validator;

  // Reuse the EXACT same memory address via placement-new to prove ABA safety.
  alignas(ChunkedMap) std::byte raw_storage[sizeof(ChunkedMap)];
  ChunkedMap *map_a = new (raw_storage) ChunkedMap();
  map_a->createNew(64, 64, 1098);
  map_a->setFormatProfile(resolveDefaultMapFormatProfile(tfs_cv));
  Tile *ta = map_a->getOrCreateTile({2, 2, 7});
  ta->emplaceGround(100, catalog.getItemTypeByServerId(100));
  ta->addItemDirect(std::make_unique<Item>(204));

  const uint64_t id_a = map_a->getInstanceId();
  const ParityScanReport &r1 = validator.scan(*map_a, &catalog, 1u, &tfs_cv);
  requireExtra(r1.error_count == 1u && r1.stats.chunks_rescanned == 1u &&
                   r1.stats.chunks_reused == 0u,
               "First scan must populate chunk cache");

  // Unchanged rescan must hit cache
  const ParityScanReport &r2 = validator.scan(*map_a, &catalog, 1u, &tfs_cv);
  requireExtra(r2.stats.chunks_rescanned == 0u &&
                   r2.stats.chunks_reused == 1u && r2.stats.chunks_purged == 0u,
               "Unchanged cache-hit scan must reuse all cached chunks");

  // Destroying map_a and constructing map_b at the EXACT same address must invalidate cache
  map_a->~ChunkedMap();
  ChunkedMap *map_b = new (raw_storage) ChunkedMap();
  map_b->createNew(64, 64, 1098);
  map_b->setFormatProfile(resolveDefaultMapFormatProfile(tfs_cv));
  Tile *tb = map_b->getOrCreateTile({2, 2, 7});
  tb->emplaceGround(100, catalog.getItemTypeByServerId(100));

  const uint64_t id_b = map_b->getInstanceId();
  requireExtra(id_b != id_a,
               "Placement-reused ChunkedMap must receive a distinct instance ID");

  const ParityScanReport &rb = validator.scan(*map_b, &catalog, 1u, &tfs_cv);
  requireExtra(rb.error_count == 0u && rb.stats.chunks_rescanned == 1u &&
                   rb.stats.chunks_reused == 0u,
               "ABA address reuse must force a full rescan");

  const ParityScanReport &rb2 = validator.scan(*map_b, &catalog, 1u, &tfs_cv);
  requireExtra(rb2.error_count == 0u && rb2.stats.chunks_rescanned == 0u &&
                   rb2.stats.chunks_reused == 1u,
               "Subsequent scan on map_b must reuse refreshed cache");

  map_b->~ChunkedMap();
}

inline void testHouseTileGroundSlotAndTextConstraints() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Domain::History;
  using namespace MapEditor::Services;

  ItemDefinitionStore catalog;
  ItemType g_ok;
  g_ok.server_id = g_ok.client_id = 100;
  g_ok.group = ItemGroup::Ground;
  ItemType g_movable;
  g_movable.server_id = g_movable.client_id = 105;
  g_movable.group = ItemGroup::Ground;
  g_movable.flags = ItemFlag::Moveable;
  ItemType g_bed;
  g_bed.server_id = g_bed.client_id = 106;
  g_bed.group = ItemGroup::Ground;
  g_bed.item_type = ItemTypeEnum::Bed;
  ItemType wall;
  wall.server_id = wall.client_id = 201;
  wall.flags = ItemFlag::Unpassable;
  catalog.setItems({g_ok, g_movable, g_bed, wall});

  ClientVersion canary_cv(3, 1525, "15.25", 4);
  canary_cv.setDataSource(ItemDataSource::Protobuf);
  canary_cv.setOtbMajor(4);

  ChunkedMap map;
  map.createNew(64, 64, 1525);
  MapFormatProfile prof = resolveDefaultMapFormatProfile(canary_cv);
  map.setFormatProfile(prof);
  auto ver = map.getVersion();
  ver.items_major_version = 4;
  ver.items_minor_version = 4;
  map.setVersion(ver);

  auto house = std::make_unique<House>(1);
  house->name = "GroundCheckHouse";
  map.addHouse(std::move(house));

  // Ground-slot movable item and ground-slot bed item on HOUSETILE
  Tile *t_mov = map.getOrCreateTile({4, 4, 7});
  t_mov->setHouseId(1);
  t_mov->emplaceGround(105, catalog.getItemTypeByServerId(105));

  Tile *t_bed = map.getOrCreateTile({5, 4, 7});
  t_bed->setHouseId(1);
  t_bed->emplaceGround(106, catalog.getItemTypeByServerId(106));

  // Item text string constraints: oversized text (>= 8192B) + raw 0xFD byte
  Tile *t_attr = map.getOrCreateTile({6, 4, 7});
  t_attr->emplaceGround(100, catalog.getItemTypeByServerId(100));
  auto item_long = std::make_unique<Item>(201);
  item_long->setText(std::string(8192u, 'k'));
  t_attr->addItemDirect(std::move(item_long));
  auto item_raw = std::make_unique<Item>(201);
  std::string raw_text = "bad_text_";
  raw_text.push_back(static_cast<char>(0xFD));
  item_raw->setText(raw_text);
  t_attr->addItemDirect(std::move(item_raw));

  MapParityValidator validator;
  const ParityScanReport &rep = validator.scan(map, &catalog, 1u, &canary_cv);
  requireExtra(
      countExtraRule(rep, ParityRuleId::HouseTileDroppedItem,
                     ParitySeverity::Warning) == 2u,
      "HOUSETILE ground-slot movable and bed items must emit HouseTileDroppedItem");
  requireExtra(
      countExtraRule(rep, ParityRuleId::OversizedString,
                     ParitySeverity::Error) == 1u &&
          countExtraRule(rep, ParityRuleId::UnsafeStringBytes,
                         ParitySeverity::Error) == 1u,
      "Item text must be checked by inspectStringConstraints (8192B & 0xFD)");

  // Auto-fix removes dropped ground-slot items on house tiles AND sanitizes strings + Undo/Redo works
  const EffectiveFormatRules rules =
      resolveFormatRules(map.getFormatProfile(), &canary_cv, 4u, 4u);
  HistoryManager hist;
  const ParityFixResult fix =
      validator.fixAllSafe(map, &catalog, rules, rep.issues, &hist);
  requireExtra(fix.items_modified == 4u && !map.getTile({4, 4, 7})->hasGround() &&
                   !map.getTile({5, 4, 7})->hasGround() &&
                   map.getTile({6, 4, 7})->getItem(0)->getText().size() == 8191u &&
                   map.getTile({6, 4, 7})->getItem(1)->getText() == "bad_text_",
               "fixAllSafe must remove server-dropped house items and sanitize invalid Canary strings");
  requireExtra(!hist.undo(&map, &catalog).empty() &&
                   map.getTile({4, 4, 7})->hasGround() &&
                   map.getTile({5, 4, 7})->hasGround() &&
                   map.getTile({6, 4, 7})->getItem(0)->getText().size() == 8192u,
               "Undo must restore removed house ground-slot items and original strings");
  requireExtra(!hist.redo(&map, &catalog).empty() &&
                   !map.getTile({4, 4, 7})->hasGround() &&
                   !map.getTile({5, 4, 7})->hasGround() &&
                   map.getTile({6, 4, 7})->getItem(0)->getText().size() == 8191u,
               "Redo must re-apply house cleanup and string sanitization");
}

inline void testDeepContainerCompaction() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;

  // Shared O(N) ContainerCleanupUtils compaction + depth parity (> 128, up to 256)
  static_assert(kMaxContainerDepth == 256u,
                "kMaxContainerDepth must match OtbmFastItemParser (256)");
  auto root_bag = std::make_unique<Item>(205);
  root_bag->addContainerItem(std::make_unique<Item>(201));
  root_bag->addContainerItem(std::make_unique<Item>(204));
  root_bag->addContainerItem(std::make_unique<Item>(202));
  root_bag->addContainerItem(std::make_unique<Item>(204));
  // Build nested chain of depth 160 (> old 128 cap) ending with deprecated item 204
  auto deep_branch = std::make_unique<Item>(205);
  Item *cursor = deep_branch.get();
  for (size_t d = 0; d < 160u; ++d) {
    auto next_bag = std::make_unique<Item>(205);
    Item *next_ptr = next_bag.get();
    cursor->addContainerItem(std::move(next_bag));
    cursor = next_ptr;
  }
  cursor->addContainerItem(std::make_unique<Item>(204));
  cursor->addContainerItem(std::make_unique<Item>(203));
  root_bag->addContainerItem(std::move(deep_branch));

  const size_t pruned = pruneContainerChildren(
      *root_bag, [](const Item &it) noexcept { return it.getServerId() == 204u; });
  requireExtra(pruned == 3u && root_bag->getContainerItems().size() == 3u &&
                   root_bag->getContainerItems()[0]->getServerId() == 201u &&
                   root_bag->getContainerItems()[1]->getServerId() == 202u &&
                   cursor->getContainerItems().size() == 1u &&
                   cursor->getContainerItems()[0]->getServerId() == 203u,
               "pruneContainerChildren must compact O(N) preserving order through depth > 128");
}

inline void runAll() {
  testWaypointStringConstraints();
  testFixAllSafeMismatchedCachedMapGuard();
  testAbaInstanceIdSafety();
  testHouseTileGroundSlotAndTextConstraints();
  testDeepContainerCompaction();
}

} // namespace MapParityValidatorExtraCases
