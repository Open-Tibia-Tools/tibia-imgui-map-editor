#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/ClientDataService.h"
#include "Services/Tooltips/MapCardCache.h"
#include "Services/Tooltips/MapCardRegistry.h"
#include "Services/ViewSettings.h"
#include "Tests/TestEntry.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Core::Tooltips;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Tooltips;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

void populateCatalog(ClientDataService &cd, std::string_view statue_name = "hero statue") {
  ItemType grass;
  grass.server_id = grass.client_id = 106;
  grass.group = ItemGroup::Ground;
  grass.name = "grass";

  ItemType statue;
  statue.server_id = statue.client_id = 2027;
  statue.name = std::string(statue_name);

  cd.setItems({grass, statue});
}

void addAidStatue(ChunkedMap &map, const ClientDataService &cd,
                  const Position &pos, uint16_t aid) {
  auto *tile = map.getOrCreateTile(pos);
  auto g = std::make_unique<Item>(106);
  g->setType(cd.getItemTypeByServerId(106));
  tile->setGround(std::move(g));
  auto it = std::make_unique<Item>(2027);
  it->setType(cd.getItemTypeByServerId(2027));
  it->setActionId(aid);
  tile->addItem(std::move(it));
}

// Spy provider for isolated epoch & margin tracking.
class SpyProvider final : public IMapCardProvider {
public:
  SpyProvider(std::string_view id, uint32_t mask, MapCardZoomTier tier,
              bool chunk_local = false)
      : id_(id), mask_(mask), tier_(tier), chunk_local_(chunk_local) {}

  [[nodiscard]] std::string_view id() const noexcept override { return id_; }
  [[nodiscard]] MapCardZoomTier minZoomTier() const noexcept override {
    return tier_;
  }
  [[nodiscard]] uint32_t invalidationMask() const noexcept override {
    return mask_;
  }
  [[nodiscard]] bool isEnabled(const ChunkedMap &, const ViewSettings &,
                               const MapCardRuntimeFlags &) const noexcept override {
    return enabled_;
  }
  [[nodiscard]] bool isChunkLocal() const noexcept override {
    return chunk_local_;
  }
  void collect(const MapCardCollectContext &ctx) const override {
    ++collect_calls_;
    if (ctx.region.contains(anchor_)) {
      TooltipCardData card;
      card.title = std::string(id_);
      card.accent = accent_;
      card.leftFields.push_back(TooltipField{.label = "Ping", .value = "ok"});
      ctx.out_cards.push_back(MapCardEntry{
          .anchor = anchor_,
          .provider_id = id_,
          .min_tier = tier_,
          .sort_priority = 60,
          .card = std::move(card),
      });
    }
  }
  void collectChunk(const Chunk &, const MapCardCollectContext &) const override {
    ++chunk_calls_;
  }

  mutable size_t collect_calls_ = 0;
  mutable size_t chunk_calls_ = 0;
  bool enabled_ = true;
  Position anchor_{10, 10, 7};
  TooltipCardAccent accent_ = TooltipCardAccent::Item;

private:
  std::string id_;
  uint32_t mask_;
  MapCardZoomTier tier_;
  bool chunk_local_;
};

// Dedicated modular extensibility proof: custom provider bound to custom toggle.
struct CustomToggleState {
  bool show_debug_markers = false;
};

class CustomDebugCardProvider final : public IMapCardProvider {
public:
  explicit CustomDebugCardProvider(const CustomToggleState &toggle)
      : toggle_(toggle) {}

  [[nodiscard]] std::string_view id() const noexcept override {
    return "test.custom_debug";
  }
  [[nodiscard]] MapCardZoomTier minZoomTier() const noexcept override {
    return MapCardZoomTier::Item;
  }
  [[nodiscard]] uint32_t invalidationMask() const noexcept override {
    return static_cast<uint32_t>(MapCardInvalidation::ChunkTiles);
  }
  [[nodiscard]] bool isEnabled(const ChunkedMap &, const ViewSettings &,
                               const MapCardRuntimeFlags &) const noexcept override {
    return toggle_.show_debug_markers;
  }
  void collect(const MapCardCollectContext &ctx) const override {
    ++runs_;
    const Position pos{10, 10, 7};
    if (!ctx.region.contains(pos)) {
      return;
    }
    TooltipCardData card;
    card.title = "Custom Debug";
    card.accent = TooltipCardAccent::Zone;
    card.leftFields.push_back(TooltipField{
        .label = "Run",
        .value = std::to_string(runs_),
        .tone = TooltipFieldTone::Accent,
    });
    ctx.out_cards.push_back(MapCardEntry{
        .anchor = pos,
        .provider_id = id(),
        .min_tier = minZoomTier(),
        .sort_priority = 99,
        .card = std::move(card),
    });
  }

  mutable size_t runs_ = 0;

private:
  const CustomToggleState &toggle_;
};

void testRegionMarginAndGranularInvalidation() {
  ClientDataService cd;
  populateCatalog(cd);
  ChunkedMap map;
  map.createNew(256, 256, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .zone_system_id = std::string(ZoneSystems::kCanary),
  });
  map.setZoneStore(std::make_unique<CanaryZoneStore>());

  addAidStatue(map, cd, Position{10, 10, 7}, 111); // chunk (0,0,7)
  addAidStatue(map, cd, Position{40, 10, 7}, 222); // chunk (1,0,7)
  addAidStatue(map, cd, Position{10, 10, 6}, 333); // floor 6

  auto *tile_spy = new SpyProvider("spy.tiles",
                                   static_cast<uint32_t>(MapCardInvalidation::ChunkTiles),
                                   MapCardZoomTier::Item, true);
  auto *house_spy = new SpyProvider("spy.houses",
                                    static_cast<uint32_t>(MapCardInvalidation::Houses),
                                    MapCardZoomTier::Macro);
  auto *zone_spy = new SpyProvider("spy.zones",
                                   static_cast<uint32_t>(MapCardInvalidation::Zones),
                                   MapCardZoomTier::Macro);
  auto *town_spy = new SpyProvider("spy.towns",
                                   static_cast<uint32_t>(MapCardInvalidation::Towns),
                                   MapCardZoomTier::Macro);
  auto *wp_spy = new SpyProvider("spy.wp",
                                 static_cast<uint32_t>(MapCardInvalidation::Waypoints),
                                 MapCardZoomTier::Macro);

  MapCardRegistry registry = MapCardRegistry::createDefaults();
  registry.registerProvider(std::unique_ptr<IMapCardProvider>(tile_spy));
  registry.registerProvider(std::unique_ptr<IMapCardProvider>(house_spy));
  registry.registerProvider(std::unique_ptr<IMapCardProvider>(zone_spy));
  registry.registerProvider(std::unique_ptr<IMapCardProvider>(town_spy));
  registry.registerProvider(std::unique_ptr<IMapCardProvider>(wp_spy));

  MapCardCache cache;
  ViewSettings vs;
  vs.show_tooltips = true;
  vs.show_houses = true;
  vs.show_zones = true;
  vs.show_towns = true;
  vs.show_waypoints = true;
  MapCardRuntimeFlags flags;
  const MapCardRegion vp{.floor = 7, .min_x = 10, .min_y = 10, .max_x = 45, .max_y = 20};

  // Initial fill
  auto span = cache.ensureRegion(registry, map, &cd, vs, flags, vp,
                                 MapCardZoomTier::ContainerGrid);
  for (const auto &e : span) {
    require(e.anchor.z == 7, "Upper floor z=6 tile must not leak into z=7 cache");
  }
  const size_t init_chunks = cache.getChunkRebuildCount();
  const size_t init_provs = cache.getProviderRebuildCount();
  // 2 chunk-local providers (default TileAttribute + tile_spy) * 2 chunks = 4.
  require(init_chunks == 4u, "Expected 4 chunk-provider builds initially (2 providers * 2 chunks)");
  require(tile_spy->chunk_calls_ == 2u, "Chunk-local spy must visit 2 chunks");

  // Pan within 8-tile margin -> zero rebuilds
  const MapCardRegion vp_small_pan{.floor = 7, .min_x = 4, .min_y = 4, .max_x = 50, .max_y = 26};
  (void)cache.ensureRegion(registry, map, &cd, vs, flags, vp_small_pan,
                           MapCardZoomTier::ContainerGrid);
  require(cache.getChunkRebuildCount() == init_chunks &&
              cache.getProviderRebuildCount() == init_provs,
          "Panning within 8-tile margin must reuse cached region");

  // Dynamic highlight change -> zero rebuilds
  flags.active_house_id = 42u;
  flags.active_zone_id = 7u;
  (void)cache.ensureRegion(registry, map, &cd, vs, flags, vp,
                           MapCardZoomTier::ContainerGrid);
  require(cache.getChunkRebuildCount() == init_chunks &&
              cache.getProviderRebuildCount() == init_provs,
          "Active house/zone highlight change must not rebuild cache");

  // Pan outside margin -> triggers rebuild
  const MapCardRegion vp_far{.floor = 7, .min_x = 0, .min_y = 0, .max_x = 60, .max_y = 30};
  (void)cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                           MapCardZoomTier::ContainerGrid);
  require(cache.getProviderRebuildCount() > init_provs,
          "Panning outside 8-tile margin must rebuild region providers");

  // Snapshot counts before isolated epoch mutations
  const size_t before_house = house_spy->collect_calls_;
  const size_t before_zone = zone_spy->collect_calls_;
  const size_t before_town = town_spy->collect_calls_;
  const size_t before_wp = wp_spy->collect_calls_;
  const size_t before_tile_chunks = tile_spy->chunk_calls_;

  // 1. House mutation invalidates Houses only
  auto h = std::make_unique<House>(1);
  h->name = "Test House";
  h->addTile(Position{10, 10, 7});
  map.addHouse(std::move(h));
  require(map.getHouse(1) != nullptr, "addHouse failed");
  (void)cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                           MapCardZoomTier::ContainerGrid);
  require(house_spy->collect_calls_ == before_house + 1u &&
              zone_spy->collect_calls_ == before_zone &&
              town_spy->collect_calls_ == before_town &&
              wp_spy->collect_calls_ == before_wp &&
              tile_spy->chunk_calls_ == before_tile_chunks,
          "House mutation must invalidate Houses epoch only");

  // 2. Zone mutation (Canary) invalidates Zones only
  map.getCanaryZoneStore()->addZone(3, "Boss");
  map.getCanaryZoneStore()->addZoneId(Position{10, 10, 7}, 3);
  (void)cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                           MapCardZoomTier::ContainerGrid);
  require(zone_spy->collect_calls_ == before_zone + 1u &&
              house_spy->collect_calls_ == before_house + 1u &&
              town_spy->collect_calls_ == before_town &&
              wp_spy->collect_calls_ == before_wp &&
              tile_spy->chunk_calls_ == before_tile_chunks,
          "Zone mutation must invalidate Zones epoch only");

  // 3. Town mutation invalidates Towns only
  map.addTown(1, "NewTown", Position{12, 12, 7});
  (void)cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                           MapCardZoomTier::ContainerGrid);
  require(town_spy->collect_calls_ == before_town + 1u &&
              house_spy->collect_calls_ == before_house + 1u &&
              zone_spy->collect_calls_ == before_zone + 1u &&
              wp_spy->collect_calls_ == before_wp &&
              tile_spy->chunk_calls_ == before_tile_chunks,
          "Town mutation must invalidate Towns epoch only");

  // 4. Waypoint mutation invalidates Waypoints only
  require(map.upsertWaypoint("NorthGate", Position{14, 14, 7}),
          "upsertWaypoint failed");
  (void)cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                           MapCardZoomTier::ContainerGrid);
  require(wp_spy->collect_calls_ == before_wp + 1u &&
              house_spy->collect_calls_ == before_house + 1u &&
              zone_spy->collect_calls_ == before_zone + 1u &&
              town_spy->collect_calls_ == before_town + 1u &&
              tile_spy->chunk_calls_ == before_tile_chunks,
          "Waypoint mutation must invalidate Waypoints epoch only");

  // 5. Single-tile edit + undo/redo rebuilds ONLY chunk (0,0,7), leaving chunk (1,0,7) warm
  History::HistoryManager history;
  const Position edited{10, 10, 7};
  history.beginOperation("Edit AID");
  history.recordTileBefore(edited, map.getTile(edited));
  {
    auto updated = map.getTile(edited)->clone();
    updated->getItems()[0]->setActionId(999);
    map.setTile(edited, std::move(updated));
  }
  history.endOperation(&map);

  const size_t chunks_before_tile_edit = tile_spy->chunk_calls_;
  span = cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                            MapCardZoomTier::ContainerGrid);
  require(tile_spy->chunk_calls_ == chunks_before_tile_edit + 1u,
          "Single-tile edit must rebuild ONLY the mutated chunk");
  bool saw_999 = false;
  for (const auto &e : span) {
    if (e.anchor == edited && e.card.headerItemId == 2027u) {
      for (const auto &f : e.card.leftFields) {
        if (f.label == "Action ID" && f.value == "999") {
          saw_999 = true;
        }
      }
    }
  }
  require(saw_999, "Cache must reflect updated AID 999 after tile edit");

  require(history.canUndo(), "Expected undo entry after Edit AID");
  (void)history.undo(&map, &cd.getItemDefinitionStore());
  span = cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                            MapCardZoomTier::ContainerGrid);
  bool saw_111 = false;
  for (const auto &e : span) {
    if (e.anchor == edited && e.card.headerItemId == 2027u) {
      for (const auto &f : e.card.leftFields) {
        if (f.label == "Action ID" && f.value == "111") {
          saw_111 = true;
        }
      }
    }
  }
  require(saw_111, "Undo must restore cached AID 111");

  require(history.canRedo(), "Expected redo entry after undo");
  (void)history.redo(&map, &cd.getItemDefinitionStore());
  span = cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                            MapCardZoomTier::ContainerGrid);
  bool saw_999_redo = false;
  for (const auto &e : span) {
    if (e.anchor == edited && e.card.headerItemId == 2027u) {
      for (const auto &f : e.card.leftFields) {
        if (f.label == "Action ID" && f.value == "999") {
          saw_999_redo = true;
        }
      }
    }
  }
  require(saw_999_redo, "Redo must re-apply cached AID 999");

  // 6. Direct metadata edits via getMutableHouse / getMutableTown and
  // HistoryManager house undo/redo must invalidate MapCardCache immediately.
  {
    auto *ht = map.getOrCreateTile(Position{10, 10, 7});
    ht->setHouseId(1);
    const size_t house_calls_before_mut = house_spy->collect_calls_;
    const size_t town_calls_before_mut = town_spy->collect_calls_;
    if (House *mh = map.getMutableHouse(1)) {
      mh->name = "Renamed Villa";
      mh->rent = 42000;
    }
    span = cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                              MapCardZoomTier::ContainerGrid);
    require(house_spy->collect_calls_ == house_calls_before_mut + 1u &&
                town_spy->collect_calls_ == town_calls_before_mut,
            "getMutableHouse must invalidate Houses epoch only");
    bool saw_renamed_house = false;
    for (const auto &e : span) {
      if (e.card.headerRightPill == "#1" && e.card.title == "Renamed Villa") {
        saw_renamed_house = true;
      }
    }
    require(saw_renamed_house,
            "House card must reflect updated name after getMutableHouse");

    if (ChunkedMap::Town *mt = map.getMutableTown(1)) {
      mt->name = "RenamedTown";
      mt->temple_position = Position{16, 12, 7};
    }
    span = cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                              MapCardZoomTier::ContainerGrid);
    require(town_spy->collect_calls_ == town_calls_before_mut + 1u,
            "getMutableTown must invalidate Towns epoch");
    bool saw_renamed_town = false;
    for (const auto &e : span) {
      if (e.anchor == Position{16, 12, 7} && e.card.title == "RenamedTown") {
        saw_renamed_town = true;
      }
    }
    require(saw_renamed_town,
            "TownTemple card must reflect updated name and temple after getMutableTown");

    history.beginOperation("Edit House Metadata");
    history.recordHouseBefore(&map, 1);
    if (House *mh = map.getMutableHouse(1)) {
      mh->name = "Undoable Manor";
    }
    history.endOperation(&map);
    span = cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                              MapCardZoomTier::ContainerGrid);
    bool saw_manor = false;
    for (const auto &e : span) {
      if (e.card.headerRightPill == "#1" && e.card.title == "Undoable Manor") {
        saw_manor = true;
      }
    }
    require(saw_manor, "House card must show 'Undoable Manor' after edit");

    (void)history.undo(&map, &cd.getItemDefinitionStore());
    span = cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                              MapCardZoomTier::ContainerGrid);
    bool saw_restored_villa = false;
    for (const auto &e : span) {
      if (e.card.headerRightPill == "#1" && e.card.title == "Renamed Villa") {
        saw_restored_villa = true;
      }
    }
    require(saw_restored_villa,
            "House undo via HistoryManager must invalidate cache and restore 'Renamed Villa'");

    (void)history.redo(&map, &cd.getItemDefinitionStore());
    span = cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                              MapCardZoomTier::ContainerGrid);
    bool saw_redo_manor = false;
    for (const auto &e : span) {
      if (e.card.headerRightPill == "#1" && e.card.title == "Undoable Manor") {
        saw_redo_manor = true;
      }
    }
    require(saw_redo_manor,
            "House redo via HistoryManager must invalidate cache and restore 'Undoable Manor'");
  }

  // 7. ClientCatalog epoch change refreshes item titles (clear cached raw
  // ItemType* first, matching client-reload synchronization so no stale pointer
  // is dereferenced after setItems replaces storage).
  {
    auto synced = map.getTile(edited)->clone();
    if (auto *g = synced->getGround()) {
      g->setType(nullptr);
    }
    synced->getItems()[0]->setType(nullptr);
    map.setTile(edited, std::move(synced));
  }
  ItemType grass;
  grass.server_id = grass.client_id = 106;
  grass.group = ItemGroup::Ground;
  grass.name = "grass";
  ItemType renamed_statue;
  renamed_statue.server_id = renamed_statue.client_id = 2027;
  renamed_statue.name = "renamed hero statue";
  cd.setItems({grass, renamed_statue});
  span = cache.ensureRegion(registry, map, &cd, vs, flags, vp_far,
                            MapCardZoomTier::ContainerGrid);
  bool saw_renamed = false;
  for (const auto &e : span) {
    if (e.anchor == edited && e.card.title == "renamed hero statue") {
      saw_renamed = true;
    }
  }
  require(saw_renamed, "ClientCatalog epoch change must refresh item card names");
}

void testTfsZoneEpochAndChunkEviction() {
  ChunkedMap tfs_map;
  tfs_map.createNew(2048, 2048, 1098, toRawOtbmVersion(OtbmVersion::V2), 3, 57);
  tfs_map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Tfs,
      .otbm_version = OtbmVersion::V2,
      .zone_system_id = std::string(ZoneSystems::kTfs),
  });
  tfs_map.setZoneStore(std::make_unique<TfsZoneStore>());
  auto *tz = tfs_map.getTfsZoneStore();
  const uint64_t e0 = tz->getMutationEpoch();
  tz->addZoneId(Position{5, 5, 7}, 12);
  require(tz->getMutationEpoch() > e0, "TfsZoneStore addZoneId must bump epoch");
  const uint64_t e1 = tz->getMutationEpoch();
  tz->clear();
  require(tz->getMutationEpoch() > e1, "TfsZoneStore clear must bump epoch");

  // Exercise kMaxCachedChunks (512) eviction path cleanly.
  ClientDataService cd;
  populateCatalog(cd);
  for (int32_t cx = 0; cx < 24; ++cx) {
    for (int32_t cy = 0; cy < 22; ++cy) {
      addAidStatue(tfs_map, cd, Position{cx * 32 + 1, cy * 32 + 1, 7}, 1);
    }
  }
  const MapCardRegistry reg = MapCardRegistry::createDefaults();
  MapCardCache cache;
  ViewSettings vs;
  vs.show_tooltips = true;
  const MapCardRegion huge{.floor = 7, .min_x = 0, .min_y = 0, .max_x = 24 * 32, .max_y = 22 * 32};
  const auto span = cache.ensureRegion(reg, tfs_map, &cd, vs, {}, huge,
                                       MapCardZoomTier::Item);
  require(span.size() == 24u * 22u,
          "528-chunk sweep must return all cards without losing entries during eviction");
  const size_t rebuilds_after_frame1 = cache.getChunkRebuildCount();
  const auto span2 = cache.ensureRegion(reg, tfs_map, &cd, vs, {}, huge,
                                        MapCardZoomTier::Item);
  require(span2.size() == 24u * 22u &&
              cache.getChunkRebuildCount() == rebuilds_after_frame1,
          "528-chunk active sweep must stay warm on frame 2 with zero chunk rebuilds");
}

void testCustomProviderModularExtensibility() {
  ClientDataService cd;
  populateCatalog(cd);
  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  addAidStatue(map, cd, Position{10, 10, 7}, 77);

  CustomToggleState toggle{.show_debug_markers = false};
  auto *custom_raw = new CustomDebugCardProvider(toggle);
  MapCardRegistry registry;
  registry.registerProvider(std::unique_ptr<IMapCardProvider>(custom_raw));
  MapCardCache cache;
  ViewSettings vs;
  const MapCardRegion vp{.floor = 7, .min_x = 0, .min_y = 0, .max_x = 20, .max_y = 20};

  // Toggle OFF -> 0 cards
  require(cache.ensureRegion(registry, map, &cd, vs, {}, vp,
                             MapCardZoomTier::Item)
              .empty(),
          "Custom provider must be suppressed when custom toggle is OFF");
  require(custom_raw->runs_ == 0u, "Disabled custom provider must not collect");

  // Toggle ON at Macro zoom -> suppressed by minZoomTier() == Item
  toggle.show_debug_markers = true;
  require(cache.ensureRegion(registry, map, &cd, vs, {}, vp,
                             MapCardZoomTier::Macro)
              .empty(),
          "Custom provider must respect minZoomTier()==Item");

  // Toggle ON at Item zoom -> emitted
  auto span = cache.ensureRegion(registry, map, &cd, vs, {}, vp,
                                 MapCardZoomTier::Item);
  require(span.size() == 1u && span[0].card.title == "Custom Debug" &&
              custom_raw->runs_ == 1u,
          "Custom provider must emit card when toggle ON and zoom >= Item");

  // Tile edit -> ChunkTiles epoch invalidates and custom provider re-runs once
  {
    auto updated = map.getTile(Position{10, 10, 7})->clone();
    updated->getItems()[0]->setActionId(88);
    map.setTile(Position{10, 10, 7}, std::move(updated));
  }
  span = cache.ensureRegion(registry, map, &cd, vs, {}, vp,
                            MapCardZoomTier::Item);
  require(span.size() == 1u && custom_raw->runs_ == 2u,
          "Tile edit must re-run custom provider declaring ChunkTiles");
}

void testZoomTierTransitionRebuildsCompactToFull() {
  ClientDataService cd;
  populateCatalog(cd);
  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  map.addTown(1, "LodCity", Position{10, 10, 7});
  auto h = std::make_unique<House>(1);
  h->name = "LodHouse";
  h->addTile(Position{12, 10, 7});
  map.addHouse(std::move(h));
  addAidStatue(map, cd, Position{12, 10, 7}, 321);
  map.getTile(Position{12, 10, 7})->setHouseId(1);
  const MapCardRegistry registry = MapCardRegistry::createDefaults();
  MapCardCache cache;
  ViewSettings vs;
  vs.show_tooltips = true;
  vs.show_towns = true;
  vs.show_houses = true;
  const MapCardRegion vp{.floor = 7, .min_x = 8, .min_y = 8, .max_x = 20, .max_y = 20};

  auto macro_span = cache.ensureRegion(registry, map, &cd, vs, {}, vp,
                                       MapCardZoomTier::Macro);
  require(macro_span.size() == 2u,
          "Macro tier must emit town and house cards");
  for (const auto &e : macro_span) {
    require(e.card.leftFields.empty(),
            "Macro tier cache entry must be compact header-only");
  }
  const size_t macro_rebuilds = cache.getProviderRebuildCount();

  auto item_span = cache.ensureRegion(registry, map, &cd, vs, {}, vp,
                                      MapCardZoomTier::Item);
  require(cache.getProviderRebuildCount() > macro_rebuilds &&
              item_span.size() == 3u,
          "Transitioning Macro -> Item must invalidate cache and emit full rows");
  for (const auto &e : item_span) {
    require(!e.card.leftFields.empty(),
            "Item tier must emit detail rows");
  }

  // Transitioning Item <-> ContainerGrid (including a small pan within the
  // 8-tile margin) must NOT rebuild non-chunk macro providers.
  const size_t item_provider_rebuilds = cache.getProviderRebuildCount();
  const size_t item_chunk_rebuilds = cache.getChunkRebuildCount();
  const MapCardRegion vp_shifted{.floor = 7, .min_x = 9, .min_y = 9, .max_x = 21, .max_y = 21};
  auto grid_span = cache.ensureRegion(registry, map, &cd, vs, {}, vp_shifted,
                                      MapCardZoomTier::ContainerGrid);
  require(grid_span.size() == 3u &&
              cache.getProviderRebuildCount() == item_provider_rebuilds &&
              cache.getChunkRebuildCount() == item_chunk_rebuilds + 1u,
          "Item -> ContainerGrid must rebuild only TileAttribute chunk cache and keep macro providers warm");
  auto back_to_item = cache.ensureRegion(registry, map, &cd, vs, {}, vp_shifted,
                                         MapCardZoomTier::Item);
  require(back_to_item.size() == 3u &&
              cache.getProviderRebuildCount() == item_provider_rebuilds &&
              cache.getChunkRebuildCount() == item_chunk_rebuilds + 2u,
          "ContainerGrid -> Item must keep macro providers warm");
}

void testFilterSlotReassembleAndCustomSlots() {
  ClientDataService cd;
  ItemType grass;
  grass.server_id = grass.client_id = 106;
  grass.group = ItemGroup::Ground;
  grass.name = "grass";
  ItemType tp;
  tp.server_id = tp.client_id = 1949;
  tp.name = "magic forcefield";
  tp.group = ItemGroup::Teleport;
  tp.item_type = ItemTypeEnum::Teleport;
  ItemType statue;
  statue.server_id = statue.client_id = 2027;
  statue.name = "hero statue";
  cd.setItems({grass, tp, statue});

  ChunkedMap map;
  map.createNew(128, 128, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  auto *t_src = map.getOrCreateTile({10, 10, 7});
  auto g = std::make_unique<Item>(106);
  g->setType(cd.getItemTypeByServerId(106));
  t_src->setGround(std::move(g));
  auto tp_it = std::make_unique<Item>(1949);
  tp_it->setType(cd.getItemTypeByServerId(1949));
  tp_it->setTeleportDestination({80, 80, 7});
  t_src->addItem(std::move(tp_it));
  auto st_it = std::make_unique<Item>(2027);
  st_it->setType(cd.getItemTypeByServerId(2027));
  st_it->setActionId(123);
  t_src->addItem(std::move(st_it));

  class MultiSlotCustomProvider final : public IMapCardProvider {
  public:
    [[nodiscard]] std::string_view id() const noexcept override {
      return "test.slots_42_99";
    }
    [[nodiscard]] std::span<const MapCardSlotDescriptor>
    slotDescriptors() const noexcept override {
      static constexpr std::array<MapCardSlotDescriptor, 2> kSlots{{
          {42u, "custom42", "Custom 42", TooltipCardAccent::Zone},
          {99u, "custom99", "Custom 99", TooltipCardAccent::Default},
      }};
      return kSlots;
    }
    [[nodiscard]] MapCardZoomTier minZoomTier() const noexcept override {
      return MapCardZoomTier::Item;
    }
    [[nodiscard]] uint32_t invalidationMask() const noexcept override {
      return 0u;
    }
    [[nodiscard]] bool isEnabled(const ChunkedMap &, const ViewSettings &,
                                 const MapCardRuntimeFlags &) const noexcept override {
      return true;
    }
    void collect(const MapCardCollectContext &) const override {}
  };

  MapCardRegistry registry = MapCardRegistry::createDefaults();
  registry.registerProvider(std::make_unique<MultiSlotCustomProvider>());
  require(registry.getMaxRegisteredSlot() == 99u,
          "Custom provider registering slots 42 and 99 must bump max slot to 99");

  MapCardCache cache;
  ViewSettings vs;
  vs.show_tooltips = true;
  const MapCardRegion vp{.floor = 7, .min_x = 0, .min_y = 0, .max_x = 30, .max_y = 30};

  // Initial build emits teleport + statue
  auto span = cache.ensureRegion(registry, map, &cd, vs, {}, vp,
                                 MapCardZoomTier::Item);
  require(span.size() == 2u, "Expected teleport + statue card initially");
  const size_t chunks_before_toggle = cache.getChunkRebuildCount();
  const size_t assembles_before_toggle = cache.getAssembleCount();

  // Toggling slot 3 (Teleports) OFF must re-assemble with 0 chunk rebuilds
  vs.map_card_filters.setSlotEnabled(BuiltinMapCardSlots::kTeleports, false);
  span = cache.ensureRegion(registry, map, &cd, vs, {}, vp,
                            MapCardZoomTier::Item);
  require(span.size() == 1u && span[0].card.headerItemId == 2027u &&
              cache.getChunkRebuildCount() == chunks_before_toggle &&
              cache.getAssembleCount() == assembles_before_toggle + 1u,
          "Toggling slot 3 OFF must filter card with zero chunk rebuilds");

  // Toggle back ON -> still 0 chunk rebuilds
  vs.map_card_filters.setSlotEnabled(BuiltinMapCardSlots::kTeleports, true);
  span = cache.ensureRegion(registry, map, &cd, vs, {}, vp,
                            MapCardZoomTier::Item);
  require(span.size() == 2u &&
              cache.getChunkRebuildCount() == chunks_before_toggle,
          "Toggling slot 3 ON must restore teleport with zero chunk rebuilds");
}

} // namespace

TME_TEST_MAIN(MapCardCacheTests) try {
  testRegionMarginAndGranularInvalidation();
  testTfsZoneEpochAndChunkEviction();
  testCustomProviderModularExtensibility();
  testZoomTierTransitionRebuildsCompactToFull();
  testFilterSlotReassembleAndCustomSlots();
  std::cout << "MapCardCacheTests PASSED\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "MapCardCacheTests FAILED: " << e.what() << '\n';
  return 1;
}
