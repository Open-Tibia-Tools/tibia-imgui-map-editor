#pragma once

/**
 * @file MapItemCollectorAndBrushScopeTests.h
 * @brief Unit tests for BrushCatalogHelpers, MapItemCollector single-pass
 *        (item_ids, brush_ids) resolution, and ReplaceController viewport/
 *        selection brush caching & epoch invalidation.
 */

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Helpers/BrushCatalogHelpers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Controllers/ReplaceController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "Services/Replace/MapItemCollector.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/TestTempDir.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace MapEditor::Tests::MapScopeBrushes {

namespace Detail {

inline void requireCheck(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

template <typename BrushT, typename... Args>
inline BrushT &addBrush(Brushes::BrushRegistry &reg, Args &&...args) {
  auto ptr = std::make_unique<BrushT>(std::forward<Args>(args)...);
  BrushT &ref = *ptr;
  reg.addBrush(std::move(ptr));
  return ref;
}

inline Domain::ItemType makeType(uint16_t id,
                                 Domain::ItemGroup group = Domain::ItemGroup::None) {
  Domain::ItemType t;
  t.server_id = id;
  t.client_id = id + 1000u;
  t.group = group;
  return t;
}

inline std::unique_ptr<Domain::Item> makeItem(const Domain::ItemDefinitionStore &store,
                                              uint16_t id) {
  auto item = std::make_unique<Domain::Item>(id, 1);
  if (const auto *t = store.getItemTypeByServerId(id)) {
    item->setType(t);
    item->setClientId(t->client_id);
  }
  return item;
}

} // namespace Detail

inline void testBrushCatalogHelpersPredicatesAndSorting() {
  using namespace Brushes;
  using namespace Brushes::Helpers;

  BrushRegistry reg;
  auto &grass = Detail::addBrush<GroundBrush>(reg, "grass", 100, reg);
  grass.addGroundItem(100, 10);
  auto &empty_stub = Detail::addBrush<GroundBrush>(reg, "empty stub", 0, reg);
  auto &wall = Detail::addBrush<WallBrush>(reg, "brick wall", 200, reg);
  wall.addWallItem(WallAlign::Horizontal, 200, 10);
  auto &carpet = Detail::addBrush<CarpetBrush>(reg, "red carpet", 300, reg);
  carpet.addAlignedItem(EdgeType::Center, 300, 10);
  auto &door = Detail::addBrush<DoorBrush>(reg, "Normal Door", 210, DoorType::Normal, reg);
  auto &empty_door = Detail::addBrush<DoorBrush>(reg, "Unused Door", 0, DoorType::HatchWindow, reg);
  auto &opt_border = Detail::addBrush<OptionalBorderBrush>(reg);
  auto &creature = Detail::addBrush<CreatureBrush>(reg, "Dragon", Domain::Outfit{}, false);
  auto *raw = reg.getOrCreateRAWBrush(100);

  BorderBlock b42;
  b42.addItem(EdgeType::N, 501, 10);
  reg.registerBorderTemplate(42, b42);
  BorderBlock b5;
  b5.addItem(EdgeType::N, 502, 10);
  reg.registerBorderTemplate(5, b5);
  const BorderBrush *border42 = reg.getBorderBrush(42);
  const BorderBrush *border5 = reg.getBorderBrush(5);

  Detail::requireCheck(isUsableCatalogBrush(&grass, false), "usable ground must pass");
  Detail::requireCheck(!isUsableCatalogBrush(&empty_stub, false), "empty stub must be rejected");
  Detail::requireCheck(!isUsableCatalogBrush(&opt_border, true), "OptionalBorder must be rejected");
  Detail::requireCheck(!isUsableCatalogBrush(&creature, true), "Creature must be rejected");
  Detail::requireCheck(!isUsableCatalogBrush(raw, true), "Raw must be rejected");
  Detail::requireCheck(!isUsableCatalogBrush(&door, false) && isUsableCatalogBrush(&door, true),
                       "DoorBrush must require include_doors=true");
  Detail::requireCheck(!isUsableCatalogBrush(&empty_door, true),
                       "DoorBrush with no preview/lookId must be rejected");

  std::vector<const IBrush *> list = {border42, &carpet, &wall, border5, &grass, &door};
  std::sort(list.begin(), list.end(), compareCatalogBrushesCanonical);
  Detail::requireCheck(list.size() == 6u && list[0] == &grass && list[1] == &wall &&
                           list[2] == &carpet && list[3] == border5 &&
                           list[4] == border42 && list[5] == &door,
                       "compareCatalogBrushesCanonical bucket & borderId sort order mismatch");
}

inline void testMapItemCollectorSinglePassScopeResolution() {
  using namespace Brushes;
  using namespace Domain;
  using namespace Domain::Replace;
  using namespace Services::Replace;
  using namespace Services::Selection;

  ItemDefinitionStore store;
  store.setItems({
      Detail::makeType(100, ItemGroup::Ground), // grass base
      Detail::makeType(101, ItemGroup::Ground), // phantom stone ground base (NOT placed!)
      Detail::makeType(364, ItemGroup::Ground), // groundEquivalent border
      Detail::makeType(500, ItemGroup::None),   // legacy unowned border (also bound to stone!)
      Detail::makeType(501, ItemGroup::None),   // (tiny) carpet colliding with borders.xml
      Detail::makeType(502, ItemGroup::None),   // explicit BorderBrush-owned border
      Detail::makeType(600, ItemGroup::None),   // legacy unowned wall
      Detail::makeType(700, ItemGroup::None),   // legacy unowned table
  });

  BrushRegistry reg;
  auto &grass = Detail::addBrush<GroundBrush>(reg, "grass", 100, reg);
  grass.addGroundItem(100, 10);

  // Border template #5 (contains 500 and colliding 501) and template #45 (contains groundEquivalent 364 & 502).
  BorderBlock b5;
  b5.setTemplateId(5);
  b5.addItem(EdgeType::N, 500, 10);
  b5.addItem(EdgeType::E, 501, 10);
  reg.registerBorderTemplate(5, b5);

  BorderBlock b45;
  b45.setTemplateId(45);
  b45.setGroundEquivalent(100);
  b45.addItem(EdgeType::N, 364, 10);
  b45.addItem(EdgeType::S, 502, 10);
  reg.registerBorderTemplate(45, b45);

  // Phantom stone ground brush registers border 500 via addBorderRule (NOT placed on map!).
  auto &phantom_stone = Detail::addBrush<GroundBrush>(reg, "phantom stone", 101, reg);
  phantom_stone.addGroundItem(101, 10);
  phantom_stone.addBorderRule(GroundBrush::BorderRule{.block = b5, .outer = true});

  // (tiny) CarpetBrush collides with borders.xml item 501.
  auto &tiny_carpet = Detail::addBrush<CarpetBrush>(reg, "tiny carpet", 501, reg);
  tiny_carpet.addAlignedItem(EdgeType::E, 501, 10);

  auto &wall = Detail::addBrush<WallBrush>(reg, "stone wall", 600, reg);
  wall.addWallItem(WallAlign::Horizontal, 600, 10);

  auto &table = Detail::addBrush<TableBrush>(reg, "oak table", 700, reg);
  table.addAlignedItem(TableAlign::Alone, 700, 10);

  const Core::BrushId grass_id = reg.getBrushId(&grass);
  const Core::BrushId stone_id = reg.getBrushId(&phantom_stone);
  const Core::BrushId border5_id = reg.getBrushId(reg.getBorderBrush(5));
  const Core::BrushId border45_id = reg.getBrushId(reg.getBorderBrush(45));
  const Core::BrushId carpet_id = reg.getBrushId(&tiny_carpet);
  const Core::BrushId wall_id = reg.getBrushId(&wall);
  const Core::BrushId table_id = reg.getBrushId(&table);

  ChunkedMap map;
  map.createNew(64, 64, 1098);

  // Tile (10,10,7): legacy unowned grass ground + legacy unowned border 500 + explicit (tiny) carpet 501.
  Tile *t0 = map.getOrCreateTile(Position{10, 10, 7});
  t0->setGround(Detail::makeItem(store, 100));
  t0->addItem(Detail::makeItem(store, 500)); // legacy OTBM unowned border!
  auto carpet_item = Detail::makeItem(store, 501);
  carpet_item->setOwnerBrushId(carpet_id);   // editor-placed (tiny) carpet!
  t0->addItem(std::move(carpet_item));

  // Tile (11,10,7): legacy unowned groundEquivalent border 364 + explicit BorderBrush 502 + legacy wall 600 + table 700.
  Tile *t1 = map.getOrCreateTile(Position{11, 10, 7});
  t1->setGround(Detail::makeItem(store, 364));
  auto explicit_border = Detail::makeItem(store, 502);
  explicit_border->setOwnerBrushId(border45_id);
  t1->addItem(std::move(explicit_border));
  t1->addItem(Detail::makeItem(store, 600));
  t1->addItem(Detail::makeItem(store, 700));

  const ViewportRegion vp{.floors = {{.z = 7, .bounds = {10, 10, 11, 10}}}};
  const auto vp_data = MapItemCollector::collectViewportScope(map, vp, &reg);

  const std::vector<uint16_t> expected_items{100, 364, 500, 501, 502, 600, 700};
  Detail::requireCheck(vp_data.item_ids == expected_items,
                       "MapItemCollector viewport item_ids mismatch");

  // Canonical bucket order: Ground (grass), Wall (stone wall), Table (oak table),
  // Carpet (tiny carpet), Borders (#5 then #45) — and ZERO phantom stone GroundBrush!
  const std::vector<Core::BrushId> expected_brushes{
      grass_id, wall_id, table_id, carpet_id, border5_id, border45_id};
  Detail::requireCheck(vp_data.brush_ids == expected_brushes,
                       "MapItemCollector viewport brush_ids mismatch or phantom GroundBrush leaked");
  Detail::requireCheck(std::ranges::find(vp_data.brush_ids, stone_id) ==
                           vp_data.brush_ids.end(),
                       "Phantom GroundBrush MUST NOT appear via shared border item");

  // Selection scope: select ONLY the (tiny) carpet item on (10,10,7) -> resolves ONLY tiny_carpet!
  SelectionService sel;
  sel.addEntity(Domain::Selection::SelectionEntry::forItem(Position{10, 10, 7}, 1u, 501u));
  const auto sel_entity = MapItemCollector::collectSelectionScope(
      map, sel, &reg, SelectionTargetMode::SelectedEntities);
  Detail::requireCheck(sel_entity.item_ids == std::vector<uint16_t>({501u}) &&
                           sel_entity.brush_ids == std::vector<Core::BrushId>({carpet_id}),
                       "SelectedEntities on (tiny) carpet must resolve ONLY tiny CarpetBrush");

  // SelectedTiles mode on (10,10,7) includes grass, carpet, and border5 (no phantom stone).
  const auto sel_tiles = MapItemCollector::collectSelectionScope(
      map, sel, &reg, SelectionTargetMode::SelectedTiles);
  Detail::requireCheck(
      sel_tiles.item_ids == std::vector<uint16_t>({100u, 500u, 501u}) &&
          sel_tiles.brush_ids ==
              std::vector<Core::BrushId>({grass_id, carpet_id, border5_id}),
      "SelectedTiles must resolve ground + stack brushes without phantom GroundBrush");

  // ReplaceController integration: caches viewport_brushes/selection_brushes and
  // invalidates on named brush epoch change and client unload.
  ::TestHarness::ScopedTempDir tmp("tme_replace_ctrl_brushes");
  Domain::History::HistoryManager history;
  Controllers::ReplaceController ctrl(
      [&](Controllers::SessionID sid) -> Controllers::ReplaceSessionBinding {
        if (sid != 1u) return {};
        return {.map = &map, .item_store = &store, .history = &history,
                .selection = &sel, .brush_registry = &reg, .catalog_epoch = 1u,
                .brush_epoch = reg.getNamedBrushEpoch(), .map_mutation_epoch = 1u,
                .build_viewport_region = [vp]() { return vp; }};
      },
      tmp.path / "rules.toml", tmp.path / "cache", false);

  ctrl.open(1u);
  const auto *st = ctrl.findSessionState(1u);
  Detail::requireCheck(st != nullptr && st->viewport_brushes == expected_brushes &&
                           st->selection_brushes == std::vector<Core::BrushId>({carpet_id}) &&
                           st->viewport_brush_epoch == reg.getNamedBrushEpoch() &&
                           st->selection_brush_epoch == reg.getNamedBrushEpoch(),
                       "ReplaceController::open must populate viewport_brushes and selection_brushes");

  // Lazy RAW brush lookup must NOT bump named_brush_epoch.
  const uint64_t epoch_before_raw = reg.getNamedBrushEpoch();
  (void)reg.getOrCreateRAWBrush(700);
  Detail::requireCheck(reg.getNamedBrushEpoch() == epoch_before_raw,
                       "RAW brush creation must not bump named_brush_epoch");

  // Adding a named DoodadBrush for item 700 bumps named_brush_epoch -> next processFrame refreshes.
  auto &doodad = Detail::addBrush<DoodadBrush>(reg, "table doodad", 700, reg, false);
  DoodadAlternative alt;
  alt.addSingleItem(SingleItem{.itemId = 700, .chance = 10});
  doodad.addAlternative(std::move(alt));
  const Core::BrushId doodad_id = reg.getBrushId(&doodad);
  Detail::requireCheck(reg.getNamedBrushEpoch() > epoch_before_raw,
                       "Adding named brush must bump named_brush_epoch");

  ctrl.processFrame();
  Detail::requireCheck(st->viewport_brush_epoch == reg.getNamedBrushEpoch() &&
                           std::ranges::find(st->viewport_brushes, doodad_id) !=
                               st->viewport_brushes.end(),
                       "ReplaceController::processFrame must refresh viewport_brushes on named_brush_epoch change");

  // Client unload must clear cached brush IDs & reset brush epochs.
  ctrl.onClientUnloaded();
  Detail::requireCheck(st->viewport_brushes.empty() && st->selection_brushes.empty() &&
                           st->viewport_brush_epoch == 0ULL &&
                           st->selection_brush_epoch == 0ULL,
                       "onClientUnloaded must clear viewport/selection brush caches and reset epochs");

  std::cout << "[PASS] BrushCatalogHelpers, MapItemCollector single-pass & ReplaceController brush scopes\n";
}

inline void runAll() {
  testBrushCatalogHelpersPredicatesAndSorting();
  testMapItemCollectorSinglePassScopeResolution();
}

} // namespace MapEditor::Tests::MapScopeBrushes
