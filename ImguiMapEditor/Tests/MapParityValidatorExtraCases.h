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
#include "Services/Map/MapFormatChangeAnalyzer.h"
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

inline bool hasFormatImpactCode(
    const std::vector<MapEditor::Services::FormatChangeImpact> &impacts,
    std::string_view code) {
  return std::any_of(impacts.begin(), impacts.end(),
                     [code](const auto &imp) { return imp.code == code; });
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
        issue.severity == ParitySeverity::Warning &&
        issue.position == pos_unsafe) {
      saw_unsafe_wp = true;
    }
  }
  requireExtra(saw_oversized_wp,
               "Canary waypoint >= 8192 bytes must emit OversizedString Error with waypoint position");
  requireExtra(saw_unsafe_wp,
               "Canary waypoint with 0xFE byte must emit UnsafeStringBytes Warning with waypoint position");
  requireExtra(validator.getTileWorstSeverity(pos_long) == ParitySeverity::Error,
               "Oversized waypoint must populate overlay marker at waypoint position");
  requireExtra(
      validator.getTileWorstSeverity(pos_unsafe) == ParitySeverity::Warning,
      "Unsafe-bytes waypoint must populate warning overlay marker at waypoint position");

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
  requireExtra(rep_a.fixable_count == 2u &&
                   validator.getCachedMapInstanceId() == map_a.getInstanceId(),
               "Map A must report 2 fixable errors");

  // Calling fixAllSafe(map_b, ...) when cached_map_instance_id_ == map_a must auto-rescan
  HistoryManager hist_b;
  const ParityFixResult res_b =
      validator.fixAllSafe(map_b, store, epoch, &tfs_cv, &hist_b);
  requireExtra(!res_b.anyChanged() && !hist_b.canUndo() &&
                   validator.getCachedMapInstanceId() == map_b.getInstanceId() &&
                   map_b.getHouse(10) != nullptr,
               "fixAllSafe on clean map_b must rescan and leave map_b untouched");

  // Calling fixAllSafe(map_c, ...) on an unscanned map fixes map_c undoably
  ChunkedMap map_c = makeValidTfsMap();
  auto prof_c = map_c.getFormatProfile();
  prof_c.compress_gzip = true;
  map_c.setFormatProfile(prof_c);
  map_c.addHouse(makeHouse(77, "EmptyC"));

  HistoryManager hist_c;
  const ParityFixResult res_c =
      validator.fixAllSafe(map_c, store, epoch, &tfs_cv, &hist_c);
  requireExtra(res_c.anyChanged() && res_c.houses_removed == 1u &&
                   res_c.map_properties_changed && !map_c.isCompressed() &&
                   map_c.getHouse(77) == nullptr && hist_c.canUndo() &&
                   validator.getCachedMapInstanceId() == map_c.getInstanceId(),
               "fixAllSafe on unscanned map_c must auto-rescan and fix map_c issues");
  requireExtra(!hist_c.undo(&map_c, store).empty() && map_c.isCompressed() &&
                   map_c.getHouse(77) != nullptr,
               "Undo must restore map_c after guarded fixAllSafe");
  requireExtra(!hist_c.redo(&map_c, store).empty() && !map_c.isCompressed() &&
                   map_c.getHouse(77) == nullptr,
               "Redo must reapply guarded fixAllSafe on map_c");
}

inline void testAlreadyGzipCanaryToTfsAnalyzerWarning() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;

  ClientVersion canary_cv(3, 1525, "15.25", 4);
  canary_cv.setDataSource(ItemDataSource::Protobuf);
  canary_cv.setOtbMajor(4);

  ClientVersion tfs_cv(1, 1098, "10.98", 57);
  tfs_cv.setDataSource(ItemDataSource::OTB);
  tfs_cv.setOtbMajor(3);

  ChunkedMap map;
  map.createNew(32, 32, 1525);
  MapFormatProfile cur_gzip_canary = resolveDefaultMapFormatProfile(canary_cv);
  cur_gzip_canary.compress_gzip = true;
  map.setFormatProfile(cur_gzip_canary);

  MapFormatProfile proposed_tfs_gzip = resolveDefaultMapFormatProfile(tfs_cv);
  proposed_tfs_gzip.compress_gzip = true;

  const FormatChangeAnalysis a_kept = MapParityValidator::analyzeFormatChange(
      map, static_cast<const ItemDefinitionStore *>(nullptr), cur_gzip_canary,
      proposed_tfs_gzip, &tfs_cv);
  requireExtra(!a_kept.gzip_changed &&
                   hasFormatImpactCode(a_kept.lossy_on_save,
                                       "gzip_unsupported_tfs"),
               "Converting already-GZIP Canary map to GZIP TFS must emit gzip_unsupported_tfs");

  MapFormatProfile proposed_tfs_plain = resolveDefaultMapFormatProfile(tfs_cv);
  proposed_tfs_plain.compress_gzip = false;
  const FormatChangeAnalysis a_plain = MapParityValidator::analyzeFormatChange(
      map, static_cast<const ItemDefinitionStore *>(nullptr), cur_gzip_canary,
      proposed_tfs_plain, &tfs_cv);
  requireExtra(a_plain.gzip_changed &&
                   hasFormatImpactCode(a_plain.auto_adapted, "gzip_toggle") &&
                   !hasFormatImpactCode(a_plain.lossy_on_save,
                                        "gzip_unsupported_tfs"),
               "Disabling GZIP when switching Canary -> TFS must emit gzip_toggle only");
}

inline void testAbaInstanceIdAndOverlayRebuildSkip() {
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
  requireExtra(r1.error_count == 1u &&
                   validator.getCachedMapInstanceId() == id_a &&
                   validator.getOverlayRebuildCount() == 1u,
               "First scan must populate instance ID cache and rebuild overlays once");

  // Unchanged rescan must skip rebuildOverlayIndices()
  const ParityScanReport &r2 = validator.scan(*map_a, &catalog, 1u, &tfs_cv);
  requireExtra(r2.stats.chunks_rescanned == 0u && r2.stats.chunks_purged == 0u &&
                   validator.getOverlayRebuildCount() == 1u,
               "Unchanged cache-hit scan must skip rebuildOverlayIndices()");

  // Destroying map_a and constructing map_b at the EXACT same address must invalidate cache
  map_a->~ChunkedMap();
  ChunkedMap *map_b = new (raw_storage) ChunkedMap();
  map_b->createNew(64, 64, 1098);
  map_b->setFormatProfile(resolveDefaultMapFormatProfile(tfs_cv));
  Tile *tb = map_b->getOrCreateTile({2, 2, 7});
  tb->emplaceGround(100, catalog.getItemTypeByServerId(100));

  const uint64_t id_b = map_b->getInstanceId();
  requireExtra(id_b != id_a && validator.getCachedMapInstanceId() == id_a &&
                   validator.getCachedMapInstanceId() != id_b,
               "Placement-reused ChunkedMap must receive a distinct instance ID");

  const ParityScanReport &rb = validator.scan(*map_b, &catalog, 1u, &tfs_cv);
  requireExtra(rb.error_count == 0u && rb.stats.chunks_rescanned == 1u &&
                   validator.getCachedMapInstanceId() == id_b &&
                   validator.getOverlayRebuildCount() == 2u,
               "ABA address reuse must force a full rescan and overlay rebuild");

  map_b->~ChunkedMap();
}

inline void testHouseTileGroundSlotAndAttributeMapKeyConstraints() {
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
  prof.use_attribute_map = true;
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

  // AttributeMap custom key constraints: oversized key (>= 8192B) + raw 0xFD key
  Tile *t_attr = map.getOrCreateTile({6, 4, 7});
  t_attr->emplaceGround(100, catalog.getItemTypeByServerId(100));
  auto item = std::make_unique<Item>(201);
  item->setGenericAttribute(std::string(8192u, 'k'), int64_t{1});
  std::string raw_key = "bad_key_";
  raw_key.push_back(static_cast<char>(0xFD));
  item->setGenericAttribute(raw_key, int64_t{2});
  t_attr->addItemDirect(std::move(item));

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
                         ParitySeverity::Warning) == 1u,
      "AttributeMap keys must be checked by inspectStringConstraints (8192B & 0xFD)");

  // Auto-fix removes dropped ground-slot items on house tiles + Undo/Redo works
  const EffectiveFormatRules rules =
      resolveFormatRules(map.getFormatProfile(), &canary_cv, 4u, 4u);
  HistoryManager hist;
  const ParityFixResult fix =
      validator.fixAllSafe(map, &catalog, rules, rep.issues, &hist);
  requireExtra(fix.items_modified == 2u && !map.getTile({4, 4, 7})->hasGround() &&
                   !map.getTile({5, 4, 7})->hasGround(),
               "fixAllSafe must remove server-dropped ground-slot items on HOUSETILE");
  requireExtra(!hist.undo(&map, &catalog).empty() &&
                   map.getTile({4, 4, 7})->hasGround() &&
                   map.getTile({5, 4, 7})->hasGround(),
               "Undo must restore removed house ground-slot items");
  requireExtra(!hist.redo(&map, &catalog).empty() &&
                   !map.getTile({4, 4, 7})->hasGround() &&
                   !map.getTile({5, 4, 7})->hasGround(),
               "Redo must re-remove house ground-slot items");
}

inline void testAnalyzerInvalidProposedOtbmVersionAndDeepCompaction() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;

  ClientVersion tfs_cv(1, 1098, "10.98", 57);
  tfs_cv.setDataSource(ItemDataSource::OTB);
  tfs_cv.setOtbMajor(3);

  ClientVersion canary_cv(3, 1525, "15.25", 4);
  canary_cv.setDataSource(ItemDataSource::Protobuf);
  canary_cv.setOtbMajor(4);

  // 1) TFS proposing invalid OTBM V1 must be caught (not validated against default V3)
  ChunkedMap tfs_map;
  tfs_map.createNew(32, 32, 1098);
  MapFormatProfile tfs_cur = resolveDefaultMapFormatProfile(tfs_cv);
  tfs_map.setFormatProfile(tfs_cur);
  auto tver = tfs_map.getVersion();
  tver.items_major_version = 3;
  tver.items_minor_version = 57;
  tfs_map.setVersion(tver);

  MapFormatProfile tfs_v1 = tfs_cur;
  tfs_v1.otbm_version = OtbmVersion::V1;
  const FormatChangeAnalysis a_tfs_v1 = MapFormatChangeAnalyzer::analyze(
      tfs_map, nullptr, tfs_cur, tfs_v1, &tfs_cv, nullptr, 3u, 57u);
  requireExtra(
      hasFormatImpactCode(a_tfs_v1.lossy_on_save, "invalid_header_version") &&
          !a_tfs_v1.header_items_upgraded,
      "MapFormatChangeAnalyzer must catch unsupported TFS OTBM V1");

  // 2) Canary strict (use_attribute_map = false) proposing OTBM V6 must be caught
  ChunkedMap canary_map;
  canary_map.createNew(32, 32, 1525);
  MapFormatProfile can_cur = resolveDefaultMapFormatProfile(canary_cv);
  canary_map.setFormatProfile(can_cur);
  auto cver = canary_map.getVersion();
  cver.items_major_version = 4;
  cver.items_minor_version = 4;
  canary_map.setVersion(cver);

  MapFormatProfile can_strict_v6 = can_cur;
  can_strict_v6.use_attribute_map = false;
  can_strict_v6.otbm_version = OtbmVersion::V6;
  const FormatChangeAnalysis a_strict_v6 = MapFormatChangeAnalyzer::analyze(
      canary_map, nullptr, can_cur, can_strict_v6, &canary_cv, nullptr, 4u, 4u);
  requireExtra(
      hasFormatImpactCode(a_strict_v6.lossy_on_save, "invalid_header_version"),
      "MapFormatChangeAnalyzer must catch unsupported Canary strict OTBM V6");

  // Control: Canary full (use_attribute_map = true) supports OTBM V6
  MapFormatProfile can_full_v6 = can_cur;
  can_full_v6.use_attribute_map = true;
  can_full_v6.otbm_version = OtbmVersion::V6;
  const FormatChangeAnalysis a_full_v6 = MapFormatChangeAnalyzer::analyze(
      canary_map, nullptr, can_cur, can_full_v6, &canary_cv, nullptr, 4u, 4u);
  requireExtra(
      !hasFormatImpactCode(a_full_v6.lossy_on_save, "invalid_header_version"),
      "Canary full AttributeMap must accept OTBM V6");

  // 3) Shared O(N) ContainerCleanupUtils compaction + depth parity (> 128, up to 256)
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
  testAlreadyGzipCanaryToTfsAnalyzerWarning();
  testAbaInstanceIdAndOverlayRebuildSkip();
  testHouseTileGroundSlotAndAttributeMapKeyConstraints();
  testAnalyzerInvalidProposedOtbmVersionAndDeepCompaction();
}

} // namespace MapParityValidatorExtraCases
