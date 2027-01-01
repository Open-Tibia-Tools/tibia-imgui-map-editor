#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/ConfigTomlAccess.h"
#include "Services/Preview/PreviewOcclusionCollector.h"
#include "Services/TechnicalItemRegistry.h"
#include <algorithm>
#include <cstdint>
#include <toml++/toml.hpp>
#include <vector>

namespace {

inline bool hasOccluderAt(
    const MapEditor::Services::Preview::PreviewOcclusionScratch &scratch,
    const MapEditor::Domain::Position &pos) {
  return std::ranges::any_of(scratch.occluders, [&pos](const auto &occ) {
    return occ.worldPos == pos;
  });
}

inline MapEditor::Domain::ItemDefinition makeItemDef(
    uint32_t serverId, uint32_t clientId, MapEditor::Domain::ItemGroup group,
    MapEditor::Domain::ItemFlag flags, uint8_t width, uint8_t height,
    std::vector<uint32_t> sprites, int16_t offsetX = 0, int16_t offsetY = 0,
    uint16_t elevation = 0) {
  MapEditor::Domain::ItemDefinition def;
  def.server_id = serverId;
  def.client_id = clientId;
  def.group = group;
  def.flags = flags;
  def.width = width;
  def.height = height;
  def.draw_offset_x = offsetX;
  def.draw_offset_y = offsetY;
  def.elevation = elevation;
  def.sprite_ids = std::move(sprites);
  return def;
}

inline void placeTypedItem(MapEditor::Domain::ChunkedMap &map,
                           const MapEditor::Services::ClientDataService &cd,
                           const MapEditor::Domain::Position &pos,
                           uint32_t serverId, bool asGround) {
  auto *tile = map.getOrCreateTile(pos);
  auto item = std::make_unique<MapEditor::Domain::Item>(serverId, 0);
  if (const auto *type = cd.getItemTypeByServerId(serverId)) {
    item->setType(type);
    item->setClientId(type->client_id);
  }
  if (asGround) {
    tile->setGround(std::move(item));
  } else {
    tile->addItemDirect(std::move(item));
  }
}

inline void testMountain919SeOcclusionOnLavaCutout() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Preview;

  ClientDataService cd;
  std::vector<ItemDefinition> defs;
  defs.push_back(makeItemDef(598, 21477, ItemGroup::Ground,
                             ItemFlag::Unpassable | ItemFlag::FullTile, 1, 1,
                             {225378}));
  defs.push_back(makeItemDef(919, 1128, ItemGroup::Ground,
                             ItemFlag::Unpassable | ItemFlag::BlockMissiles,
                             2, 2, {0, 0, 0, 10079}));
  defs.push_back(makeItemDef(873, 1081, ItemGroup::None,
                             ItemFlag::AlwaysOnBottom | ItemFlag::Unpassable,
                             1, 2, {10583, 4227}));
  defs.push_back(makeItemDef(874, 1082, ItemGroup::None,
                             ItemFlag::AlwaysOnBottom | ItemFlag::Unpassable,
                             2, 1, {10579, 10429}));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  for (int32_t y = 0; y < 12; ++y) {
    for (int32_t x = 0; x < 12; ++x) {
      placeTypedItem(map, cd, {x, y, 7}, 919, true);
    }
  }

  // Feathered 2x2 lava patch anchored at (5, 5) with NW cliff rim preview tiles.
  const Position anchor{5, 5, 7};
  std::vector<PreviewTileData> tiles;
  auto addTile = [&](int dx, int dy, uint32_t groundId, uint32_t borderId = 0) {
    PreviewTileData t(dx, dy, 0);
    t.addItem(groundId);
    if (borderId != 0) t.addItem(borderId);
    tiles.push_back(std::move(t));
  };
  addTile(0, 0, 598);
  addTile(1, 0, 598);
  addTile(0, 1, 598);
  addTile(1, 1, 598);
  addTile(-1, 0, 919, 873);
  addTile(0, -1, 919, 874);

  PreviewOcclusionScratch scratch;
  collectPreviewSeOccluders(tiles, anchor, &map, &cd, scratch);

  // Untouched SE 919 tiles at (px+1, py+1) must occlude the lava cutout.
  require(hasOccluderAt(scratch, {7, 6, 7}), "SE 919 at (7,6) must occlude (6,5)");
  require(hasOccluderAt(scratch, {6, 7, 7}), "SE 919 at (6,7) must occlude (5,6)");
  require(hasOccluderAt(scratch, {7, 7, 7}), "SE 919 at (7,7) must occlude (6,6)");
  require(hasOccluderAt(scratch, {7, 5, 7}), "SE 919 at (7,5) must occlude (6,4) rim");
  // Earlier NW 919 tiles must never be collected.
  require(!hasOccluderAt(scratch, {4, 4, 7}), "NW 919 at (4,4) must not occlude");
  require(!hasOccluderAt(scratch, {3, 4, 7}), "NW 919 at (3,4) must not occlude");
  require(!hasOccluderAt(scratch, {4, 3, 7}), "NW 919 at (4,3) must not occlude");
  // Preview tiles themselves must never be duplicated in occluders.
  require(!hasOccluderAt(scratch, {5, 5, 7}), "Preview tile (5,5) must not duplicate");
  require(!hasOccluderAt(scratch, {6, 6, 7}), "Preview tile (6,6) must not duplicate");
  require(!hasOccluderAt(scratch, {4, 5, 7}), "Preview tile (4,5) must not duplicate");
  require(!hasOccluderAt(scratch, {5, 4, 7}), "Preview tile (5,4) must not duplicate");

  const auto *mtn919 = cd.getItemTypeByServerId(919);
  const auto *lava598 = cd.getItemTypeByServerId(598);
  require(mtn919 && itemOverlapsCoveredCells(*mtn919, {7, 7, 7}, 0, scratch),
          "919 at (7,7) must overlap covered lava cell (6,6)");
  require(lava598 && !itemOverlapsCoveredCells(*lava598, {7, 7, 7}, 0, scratch),
          "1x1 zero-offset lava at (7,7) must not overlap (6,6)");
}

inline void testSameDiagonalOrdering() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Preview;

  ClientDataService cd;
  std::vector<ItemDefinition> defs;
  defs.push_back(makeItemDef(873, 1081, ItemGroup::None,
                             ItemFlag::AlwaysOnBottom, 1, 2, {10583, 4227}));
  defs.push_back(makeItemDef(874, 1082, ItemGroup::None,
                             ItemFlag::AlwaysOnBottom, 2, 1, {10579, 10429}));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  placeTypedItem(map, cd, {6, 4, 7}, 874, false); // diag=10, x=6 > 5 -> AFTER
  placeTypedItem(map, cd, {4, 6, 7}, 873, false); // diag=10, x=4 < 5 -> BEFORE

  std::vector<PreviewTileData> tiles;
  PreviewTileData p(0, 0, 0);
  p.addItem(873); // 1x2 at (5,5) covers (5,4)
  tiles.push_back(std::move(p));

  PreviewOcclusionScratch scratch;
  collectPreviewSeOccluders(tiles, {5, 5, 7}, &map, &cd, scratch);
  require(hasOccluderAt(scratch, {6, 4, 7}),
          "Same-diagonal neighbor (6,4) with x=6 > 5 must occlude (5,4)");
  require(!hasOccluderAt(scratch, {4, 6, 7}),
          "Same-diagonal neighbor (4,6) with x=4 < 5 must not occlude (5,5)");
}

inline void testDrawOffsetAndElevationOcclusion() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Preview;

  ClientDataService cd;
  std::vector<ItemDefinition> defs;
  defs.push_back(makeItemDef(100, 100, ItemGroup::Ground, ItemFlag::FullTile, 1, 1, {1}));
  defs.push_back(makeItemDef(200, 200, ItemGroup::None, ItemFlag::None, 1, 1, {2}, 8, 8));
  defs.push_back(makeItemDef(201, 201, ItemGroup::None, ItemFlag::HasElevation, 1, 1, {3}, 0, 0, 8));
  defs.push_back(makeItemDef(202, 202, ItemGroup::None, ItemFlag::None, 1, 1, {4}));
  defs.push_back(makeItemDef(203, 203, ItemGroup::None, ItemFlag::OnTop, 1, 1, {5}));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  std::vector<PreviewTileData> tiles;
  PreviewTileData p(0, 0, 0);
  p.addItem(100);
  tiles.push_back(std::move(p));
  PreviewOcclusionScratch scratch;

  // draw_offset = (8, 8) on 1x1 item at (6, 6) reaches (5, 5).
  ChunkedMap offsetMap;
  offsetMap.createNew(32, 32, 1098);
  placeTypedItem(offsetMap, cd, {6, 6, 7}, 200, false);
  collectPreviewSeOccluders(tiles, {5, 5, 7}, &offsetMap, &cd, scratch);
  require(hasOccluderAt(scratch, {6, 6, 7}),
          "1x1 draw_offset=(8,8) at (6,6) must occlude (5,5)");

  // Parcel (elev=8) + Common 1x1 item at (6, 6) reaches (5, 5).
  ChunkedMap elevMap;
  elevMap.createNew(32, 32, 1098);
  placeTypedItem(elevMap, cd, {6, 6, 7}, 201, false);
  placeTypedItem(elevMap, cd, {6, 6, 7}, 202, false);
  collectPreviewSeOccluders(tiles, {5, 5, 7}, &elevMap, &cd, scratch);
  require(hasOccluderAt(scratch, {6, 6, 7}),
          "Elevated 1x1 common item at (6,6) must occlude (5,5)");

  // Parcel (elev=8) + OnTop 1x1 item at (6, 6): OnTop ignores elevation.
  ChunkedMap onTopMap;
  onTopMap.createNew(32, 32, 1098);
  placeTypedItem(onTopMap, cd, {6, 6, 7}, 201, false);
  placeTypedItem(onTopMap, cd, {6, 6, 7}, 203, false);
  collectPreviewSeOccluders(tiles, {5, 5, 7}, &onTopMap, &cd, scratch);
  require(!hasOccluderAt(scratch, {6, 6, 7}),
          "OnTop 1x1 item must ignore parcel elevation and not occlude (5,5)");
}

inline void testOverlayOnlyFloorsAndScratchReuse() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Preview;

  ClientDataService cd;
  std::vector<ItemDefinition> defs;
  defs.push_back(makeItemDef(100, 100, ItemGroup::Ground, ItemFlag::FullTile, 1, 1, {1}));
  defs.push_back(makeItemDef(919, 1128, ItemGroup::Ground, ItemFlag::Unpassable,
                             2, 2, {0, 0, 0, 10079}));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  placeTypedItem(map, cd, {6, 6, 6}, 919, true);
  placeTypedItem(map, cd, {6, 6, 8}, 919, true);

  PreviewOcclusionScratch scratch;
  std::vector<PreviewTileData> overlayTiles;
  PreviewTileData ov(0, 0, 0);
  ov.zone_color = 0x8000FF00u;
  ov.has_spawn = true;
  ov.spawn_radius = 2;
  ov.preview_flags = TileFlag::ProtectionZone;
  ov.is_floor_below_punch = true;
  overlayTiles.push_back(std::move(ov));
  collectPreviewSeOccluders(overlayTiles, {5, 5, 7}, &map, &cd, scratch);
  require(scratch.occluders.empty() && !scratch.hasCoveredCells(),
          "Overlay-only preview must not collect SE occluders");

  // Multi-floor isolation: 919 on z=6 and z=8 must not occlude z=7.
  std::vector<PreviewTileData> spriteTiles;
  PreviewTileData sp(0, 0, 0);
  sp.addItem(100);
  spriteTiles.push_back(std::move(sp));
  collectPreviewSeOccluders(spriteTiles, {5, 5, 7}, &map, &cd, scratch);
  require(scratch.occluders.empty(),
          "919 on adjacent floors (z=6, z=8) must not occlude floor z=7");

  // Scratch reuse clears prior occluders cleanly.
  placeTypedItem(map, cd, {6, 6, 7}, 919, true);
  collectPreviewSeOccluders(spriteTiles, {5, 5, 7}, &map, &cd, scratch);
  require(hasOccluderAt(scratch, {6, 6, 7}), "Expected (6,6,7) occluder");
  collectPreviewSeOccluders(overlayTiles, {5, 5, 7}, &map, &cd, scratch);
  require(scratch.occluders.empty(),
          "Reusing scratch for overlay preview must clear prior occluders");
}

inline void testCollectorBoundsAndEdgeCases() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Preview;

  // 1. Zero-initialized generation mutators must recover to gen=1 without hanging.
  {
    PreviewOcclusionScratch direct;
    direct.covered_gen_ = 0;
    direct.preview_gen_ = 0;
    direct.visited_gen_ = 0;
    direct.upsertCoveredCell(10, 10, 7, 20, 10);
    direct.upsertCoveredCell(10, 10, 7, 18, 9);
    direct.upsertCoveredCell(10, 10, 7, 22, 11);
    const auto *slot = direct.findCoveredSlot(10, 10, 7);
    require(direct.covered_gen_ == 1 && slot && slot->minDiag == 18 && slot->minX == 9,
            "upsertCoveredCell must recover gen=0 to 1 and retain minimum (minDiag, minX)");
    direct.markPreviewTile(12, 12, 7);
    require(direct.preview_gen_ == 1 && direct.isPreviewTile(12, 12, 7),
            "markPreviewTile must recover gen=0 to 1 and record tile");
    require(direct.markVisitedIfNew(13, 13, 7) && direct.visited_gen_ == 1 &&
                !direct.markVisitedIfNew(13, 13, 7),
            "markVisitedIfNew must recover gen=0 to 1 and deduplicate");
  }

  ClientDataService cd;
  std::vector<ItemDefinition> defs;
  defs.push_back(makeItemDef(100, 100, ItemGroup::Ground, ItemFlag::FullTile, 1, 1, {1}));
  defs.push_back(makeItemDef(300, 300, ItemGroup::None, ItemFlag::None, 3, 3, {9, 9, 9, 9, 9, 9, 9, 9, 9}));
  defs.push_back(makeItemDef(919, 1128, ItemGroup::Ground, ItemFlag::Unpassable,
                             2, 2, {0, 0, 0, 10079}));
  // Invalid/unrenderable elevated item must not advance elevation.
  defs.push_back(makeItemDef(400, 0, ItemGroup::None, ItemFlag::HasElevation, 1, 1, {}, 0, 0, 8));
  defs.push_back(makeItemDef(401, 401, ItemGroup::None, ItemFlag::None, 1, 1, {7}));
  defs.push_back(makeItemDef(402, 402, ItemGroup::None, ItemFlag::HasElevation, 1, 1, {8}, 0, 0, 8));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  placeTypedItem(map, cd, {7, 7, 7}, 300, false); // 3x3 reaches (5,5) at reach=2
  placeTypedItem(map, cd, {8, 8, 7}, 300, false); // reach=3 clamped to 2 -> misses (5,5)
  placeTypedItem(map, cd, {6, 6, 7}, 919, true);
  placeTypedItem(map, cd, {20, 20, 7}, 400, false);
  placeTypedItem(map, cd, {20, 20, 7}, 401, false);

  // 2. kMaxOccluderReach=2 collects 3x3 at (7,7); empty overlay preview tile suppresses (6,6).
  PreviewOcclusionScratch scratch;
  std::vector<PreviewTileData> tiles;
  PreviewTileData sp(0, 0, 0);
  sp.addItem(100);
  tiles.push_back(std::move(sp));
  PreviewTileData emptyOverlay(1, 1, 0);
  emptyOverlay.zone_color = 0x8000FF00u;
  tiles.push_back(std::move(emptyOverlay));
  collectPreviewSeOccluders(tiles, {5, 5, 7}, &map, &cd, scratch);
  require(hasOccluderAt(scratch, {7, 7, 7}), "3x3 at (7,7) must occlude (5,5)");
  require(!hasOccluderAt(scratch, {8, 8, 7}), "3x3 at (8,8) exceeds kMaxOccluderReach=2");
  require(!hasOccluderAt(scratch, {6, 6, 7}),
          "Empty overlay preview tile at (6,6) must suppress untouched occluder");

  // 3. Invalid elevated item must not advance elevation for following 1x1 item.
  std::vector<PreviewTileData> invTiles;
  PreviewTileData invP(0, 0, 0);
  invP.addItem(100);
  invTiles.push_back(std::move(invP));
  collectPreviewSeOccluders(invTiles, {19, 19, 7}, &map, &cd, scratch);
  require(!hasOccluderAt(scratch, {20, 20, 7}),
          "Invalid elevated item must not push 1x1 item over (19,19)");

  // 3b. Technical elevated item must neither occlude nor advance elevation.
  ChunkedMap techMap;
  techMap.createNew(32, 32, 1098);
  placeTypedItem(techMap, cd, {20, 20, 7}, 402, false);
  placeTypedItem(techMap, cd, {20, 20, 7}, 401, false);
  TechnicalItemRegistry techReg;
  {
    ConfigService techCfg;
    setConfigArray(techCfg, "technical_items.invisible_walls.server_ids",
                   toml::array{402});
    setConfigArray(techCfg, "technical_items.invisible_walls.client_ids",
                   toml::array{});
    techReg.loadFromConfig(techCfg);
  }
  collectPreviewSeOccluders(invTiles, {19, 19, 7}, &techMap, &cd, scratch, &techReg);
  require(!hasOccluderAt(scratch, {20, 20, 7}),
          "Technical elevated item must not occlude or push 1x1 item over (19,19)");

  // 4. Creature-bearing preview tile covers NW neighbor (maxRx=1, maxRy=1).
  ChunkedMap creatureMap;
  creatureMap.createNew(32, 32, 1098);
  placeTypedItem(creatureMap, cd, {6, 5, 7}, 919, true); // covers (5,4)
  std::vector<PreviewTileData> creatureTiles;
  PreviewTileData cr(0, 0, 0);
  cr.creature_name = "Rat";
  creatureTiles.push_back(std::move(cr));
  collectPreviewSeOccluders(creatureTiles, {5, 5, 7}, &creatureMap, &cd, scratch);
  require(hasOccluderAt(scratch, {6, 5, 7}),
          "919 at (6,5) must occlude creature preview overhang at (5,4)");

  // 5. Bailout when sprite-bearing preview tiles exceed kMaxOccluderPreviewTiles.
  std::vector<PreviewTileData> huge;
  huge.reserve(kMaxOccluderPreviewTiles + 1);
  for (size_t i = 0; i <= kMaxOccluderPreviewTiles; ++i) {
    PreviewTileData t(static_cast<int>(i % 40), static_cast<int>(i / 40), 0);
    t.addItem(100);
    huge.push_back(std::move(t));
  }
  collectPreviewSeOccluders(huge, {5, 5, 7}, &map, &cd, scratch);
  require(scratch.occluders.empty() && !scratch.hasCoveredCells(),
          "Preview exceeding kMaxOccluderPreviewTiles must bail out");
}

inline void testMultiTileCreatureOcclusionReach() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Preview;

  ClientDataService cd;
  std::vector<ItemDefinition> defs;
  defs.push_back(makeItemDef(1551, 1551, ItemGroup::None, ItemFlag::None, 2, 2,
                             {101, 102, 103, 104}, 8, 8));
  defs.push_back(makeItemDef(950, 950, ItemGroup::None, ItemFlag::None, 3, 1,
                             {201, 202, 203}));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  MapEditor::IO::ClientItem demonOutfit{};
  demonOutfit.id = 590;
  demonOutfit.width = 2;
  demonOutfit.height = 2;
  demonOutfit.has_offset = true;
  demonOutfit.offset_x = 8;
  demonOutfit.offset_y = 8;
  demonOutfit.sprite_ids = {301, 302, 303, 304};
  cd.registerOutfitData(demonOutfit);

  // Tile (7,3,7) has diag = 10 == (5+5) with x = 7 > 5 (strictly after (5,5,7)).
  // Its 3x1 item reaches (5,3,7) only, which requires creature reachY >= 2.
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  placeTypedItem(map, cd, {7, 3, 7}, 950, false);

  PreviewOcclusionScratch scratch;
  {
    std::vector<PreviewTileData> tiles;
    PreviewTileData lookItemCr(0, 0, 0);
    lookItemCr.creature_name = "Shredderthrower";
    lookItemCr.creature_outfit = Outfit{.lookItem = 1551};
    tiles.push_back(std::move(lookItemCr));
    collectPreviewSeOccluders(tiles, {5, 5, 7}, &map, &cd, scratch);
    require(scratch.hasCoveredCell(3, 3, 7),
            "2x2+offset lookItem creature at (5,5,7) must cover (3,3,7)");
    require(hasOccluderAt(scratch, {7, 3, 7}),
            "3x1 SE occluder at (7,3,7) must occlude reach-2 lookItem creature at (5,3,7)");
  }

  {
    std::vector<PreviewTileData> tiles;
    PreviewTileData lookTypeCr(0, 0, 0);
    lookTypeCr.creature_name = "Demon Outcast";
    lookTypeCr.creature_outfit = Outfit{.lookType = 590};
    tiles.push_back(std::move(lookTypeCr));
    collectPreviewSeOccluders(tiles, {5, 5, 7}, &map, &cd, scratch);
    require(scratch.hasCoveredCell(3, 3, 7),
            "2x2+offset lookType creature at (5,5,7) must cover (3,3,7)");
    require(hasOccluderAt(scratch, {7, 3, 7}),
            "3x1 SE occluder at (7,3,7) must occlude reach-2 lookType creature at (5,3,7)");
  }
}

inline void runPreviewOcclusionTests() {
  testMountain919SeOcclusionOnLavaCutout();
  testSameDiagonalOrdering();
  testDrawOffsetAndElevationOcclusion();
  testOverlayOnlyFloorsAndScratchReuse();
  testCollectorBoundsAndEdgeCases();
  testMultiTileCreatureOcclusionReach();
}

} // namespace
