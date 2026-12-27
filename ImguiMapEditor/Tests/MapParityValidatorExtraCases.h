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
#include "Services/Map/MapParityValidator.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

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
  const ParityScanReport &rep_a = validator.scan(map_a, &cd, &tfs_cv);
  requireExtra(rep_a.fixable_count == 2u && validator.getCachedMap() == &map_a,
               "Map A must report 2 fixable errors");

  // Calling fixAllSafe(map_b, ...) when cached_map_ == &map_a must auto-rescan
  // map_b and NOT mutate map_b using map_a's stale report!
  HistoryManager hist_b;
  const ParityFixResult res_b =
      validator.fixAllSafe(map_b, &cd, &tfs_cv, &hist_b);
  requireExtra(!res_b.anyChanged() && !hist_b.canUndo() &&
                   validator.getCachedMap() == &map_b &&
                   map_b.getHouse(10) != nullptr,
               "fixAllSafe on clean map_b must rescan and leave map_b untouched");

  // Calling fixAllSafe(map_c, ...) on an unscanned map with its own fixable
  // issue must auto-rescan map_c and fix map_c's actual issues undoably!
  ChunkedMap map_c = makeValidTfsMap();
  auto prof_c = map_c.getFormatProfile();
  prof_c.compress_gzip = true;
  map_c.setFormatProfile(prof_c);
  map_c.addHouse(makeHouse(77, "EmptyC"));

  HistoryManager hist_c;
  const ParityFixResult res_c =
      validator.fixAllSafe(map_c, &cd, &tfs_cv, &hist_c);
  requireExtra(res_c.anyChanged() && res_c.houses_removed == 1u &&
                   res_c.map_properties_changed && !map_c.isCompressed() &&
                   map_c.getHouse(77) == nullptr && hist_c.canUndo() &&
                   validator.getCachedMap() == &map_c,
               "fixAllSafe on unscanned map_c must auto-rescan and fix map_c issues");
  requireExtra(!hist_c.undo(&map_c, &cd.getItemDefinitionStore()).empty() &&
                   map_c.isCompressed() && map_c.getHouse(77) != nullptr,
               "Undo must restore map_c after guarded fixAllSafe");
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

  // Proposed profile switches to TFS while compress_gzip remains true (gzip_changed == false)
  MapFormatProfile proposed_tfs_gzip = resolveDefaultMapFormatProfile(tfs_cv);
  proposed_tfs_gzip.compress_gzip = true;

  const FormatChangeAnalysis a_kept = MapParityValidator::analyzeFormatChange(
      map, static_cast<const ItemDefinitionStore *>(nullptr), cur_gzip_canary,
      proposed_tfs_gzip, &tfs_cv);
  requireExtra(!a_kept.gzip_changed &&
                   hasFormatImpactCode(a_kept.lossy_on_save,
                                       "gzip_unsupported_tfs"),
               "Converting already-GZIP Canary map to GZIP TFS must emit gzip_unsupported_tfs");

  // Proposed profile switches to TFS and disables GZIP -> emits gzip_toggle, NOT gzip_unsupported_tfs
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

inline void runAll() {
  testWaypointStringConstraints();
  testFixAllSafeMismatchedCachedMapGuard();
  testAlreadyGzipCanaryToTfsAnalyzerWarning();
}

} // namespace MapParityValidatorExtraCases
