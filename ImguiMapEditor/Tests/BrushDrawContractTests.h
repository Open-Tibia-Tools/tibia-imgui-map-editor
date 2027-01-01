#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/TownTempleBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace BrushDrawContractTests {

inline void requireCheck(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline void testRemainingEightBrushBoolDrawUndraw() {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  MapEditor::Services::ClientDataService cd;
  std::vector<ItemType> items;
  auto addType = [&](uint16_t sid, ItemGroup grp,
                     ItemFlag flags = ItemFlag::None) {
    ItemType t{};
    t.server_id = sid;
    t.client_id = sid;
    t.group = grp;
    t.flags = flags;
    items.push_back(std::move(t));
  };
  addType(100, ItemGroup::Ground);
  addType(105, ItemGroup::Ground);
  addType(1000, ItemGroup::None);
  addType(1100, ItemGroup::None);
  addType(1200, ItemGroup::None);
  addType(1300, ItemGroup::None);
  addType(1400, ItemGroup::None);
  addType(1550, ItemGroup::None, ItemFlag::AlwaysOnBottom);
  addType(1551, ItemGroup::None, ItemFlag::AlwaysOnBottom);
  addType(1552, ItemGroup::None, ItemFlag::AlwaysOnBottom);
  addType(1553, ItemGroup::None, ItemFlag::AlwaysOnBottom);
  cd.setItems(std::move(items));

  BrushRegistry reg;
  reg.setClientDataService(&cd);

  auto baseGroundPtr = std::make_unique<GroundBrush>("rem_ground", 100, reg);
  baseGroundPtr->addGroundItem(100, 10);
  auto *baseGround = baseGroundPtr.get();
  reg.addBrush(std::move(baseGroundPtr));

  auto optGroundPtr = std::make_unique<GroundBrush>("rem_opt_ground", 105, reg);
  optGroundPtr->addGroundItem(105, 10);
  BorderBlock optBlock;
  optBlock.setOptional(true);
  optBlock.addItem(EdgeType::N, 1550, 10);
  optBlock.addItem(EdgeType::E, 1551, 10);
  optBlock.addItem(EdgeType::S, 1552, 10);
  optBlock.addItem(EdgeType::W, 1553, 10);
  optGroundPtr->setOptionalBorder(optBlock, false);
  auto *optGround = optGroundPtr.get();
  reg.addBrush(std::move(optGroundPtr));

  auto wallPtr = std::make_unique<WallBrush>("rem_wall", 1000, reg);
  wallPtr->addWallItem(WallAlign::Pole, 1000, 10);
  wallPtr->addWallItem(WallAlign::Horizontal, 1000, 10);
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));

  auto wallDecoPtr =
      std::make_unique<WallDecorationBrush>("rem_wall_deco", 1100, reg);
  wallDecoPtr->addWallItem(WallAlign::Pole, 1100, 10);
  wallDecoPtr->addWallItem(WallAlign::Horizontal, 1100, 10);
  auto *wallDeco = wallDecoPtr.get();
  reg.addBrush(std::move(wallDecoPtr));

  auto tablePtr = std::make_unique<TableBrush>("rem_table", 1200, reg);
  tablePtr->addAlignedItem(TableAlign::Alone, 1200, 10);
  auto *table = tablePtr.get();
  reg.addBrush(std::move(tablePtr));

  auto carpetPtr = std::make_unique<CarpetBrush>("rem_carpet", 1300, reg);
  carpetPtr->addAlignedItem(EdgeType::Center, 1300, 10);
  auto *carpet = carpetPtr.get();
  reg.addBrush(std::move(carpetPtr));

  OptionalBorderBrush optBorder;
  optBorder.setBrushRegistry(&reg);
  reg.registerExternalBrush(&optBorder);

  HouseExitBrush houseExit;
  houseExit.setHouseId(42u);
  reg.registerExternalBrush(&houseExit);

  MapEditor::Services::BrushSettingsService settings;
  SpawnBrush spawn;
  spawn.setSettingsService(&settings);
  reg.registerExternalBrush(&spawn);

  TownTempleBrush townTemple;
  townTemple.setTownId(1u, "Thais");

  EraserBrush eraser;
  eraser.setBrushRegistry(&reg);
  eraser.setSettingsService(&settings);

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  map.addHouse(std::make_unique<House>(42u));
  map.addTown(1u, "Thais", {2, 2, 7});

  DrawContext ctx{};
  ctx.clientData = &cd;
  ctx.brushRegistry = &reg;
  ctx.brushSettings = &settings;

  auto *tile = map.getOrCreateTile({6, 6, 7});
  requireCheck(baseGround->draw(map, tile, ctx), "Base ground draw failed");

  // 1) TableBrush draw / undraw
  ctx.ownerBrushId = reg.getBrushId(table);
  requireCheck(table->draw(map, tile, ctx), "TableBrush::draw must return true");
  requireCheck(table->undraw(map, tile), "TableBrush::undraw must return true");
  requireCheck(!table->undraw(map, tile),
               "TableBrush::undraw repeat must return false");

  // 2) CarpetBrush draw / undraw
  ctx.ownerBrushId = reg.getBrushId(carpet);
  requireCheck(carpet->draw(map, tile, ctx),
               "CarpetBrush::draw must return true");
  requireCheck(carpet->undraw(map, tile),
               "CarpetBrush::undraw must return true");
  requireCheck(!carpet->undraw(map, tile),
               "CarpetBrush::undraw repeat must return false");

  // 3) WallDecorationBrush draw (requires base wall) / undraw
  ctx.ownerBrushId = reg.getBrushId(wallDeco);
  requireCheck(!wallDeco->draw(map, tile, ctx),
               "WallDecorationBrush::draw without base wall must return false");
  ctx.ownerBrushId = reg.getBrushId(wall);
  requireCheck(wall->draw(map, tile, ctx), "Base WallBrush::draw failed");
  ctx.ownerBrushId = reg.getBrushId(wallDeco);
  requireCheck(wallDeco->draw(map, tile, ctx) && tile->getItemCount() == 2,
               "WallDecorationBrush::draw over base wall must return true");
  requireCheck(wallDeco->undraw(map, tile) && tile->getItemCount() == 1,
               "WallDecorationBrush::undraw must remove deco and keep wall");
  requireCheck(!wallDeco->undraw(map, tile),
               "WallDecorationBrush::undraw repeat must return false");
  requireCheck(wall->undraw(map, tile), "Base wall cleanup failed");

  // 4) OptionalBorderBrush draw (requires optional neighbor) / undraw
  auto *isolated = map.getOrCreateTile({12, 12, 7});
  requireCheck(baseGround->draw(map, isolated, ctx), "Isolated ground draw failed");
  ctx.ownerBrushId = reg.getBrushId(&optBorder);
  requireCheck(!optBorder.draw(map, isolated, ctx),
               "OptionalBorderBrush::draw without optional neighbor must return false");

  auto *optNeighbor = map.getOrCreateTile({5, 6, 7});
  ctx.ownerBrushId = reg.getBrushId(optGround);
  requireCheck(optGround->draw(map, optNeighbor, ctx),
               "Optional neighbor ground draw failed");
  ctx.ownerBrushId = reg.getBrushId(&optBorder);
  requireCheck(optBorder.draw(map, tile, ctx) && tile->hasOptionalBorder(),
               "OptionalBorderBrush::draw adjacent to optional ground must return true");
  requireCheck(!optBorder.draw(map, tile, ctx),
               "OptionalBorderBrush::draw repeat must return false");
  requireCheck(optBorder.undraw(map, tile, ctx) && !tile->hasOptionalBorder(),
               "OptionalBorderBrush::undraw must return true");
  requireCheck(!optBorder.undraw(map, tile, ctx),
               "OptionalBorderBrush::undraw repeat must return false");

  // 5) HouseExitBrush draw / undraw
  ctx.ownerBrushId = reg.getBrushId(&houseExit);
  requireCheck(houseExit.draw(map, tile, ctx) &&
                   map.getHouse(42u)->entry_position == tile->getPosition(),
               "HouseExitBrush::draw must return true");
  requireCheck(!houseExit.draw(map, tile, ctx),
               "HouseExitBrush::draw repeat at same tile must return false");
  requireCheck(houseExit.undraw(map, tile) && !tile->hasHouseExit(42u),
               "HouseExitBrush::undraw must return true");
  requireCheck(!houseExit.undraw(map, tile),
               "HouseExitBrush::undraw repeat must return false");

  // 6) SpawnBrush draw / undraw
  ctx.ownerBrushId = reg.getBrushId(&spawn);
  requireCheck(spawn.draw(map, tile, ctx) && tile->hasSpawn(),
               "SpawnBrush::draw must return true");
  requireCheck(!spawn.draw(map, tile, ctx),
               "SpawnBrush::draw repeat while spawn exists must return false");
  requireCheck(spawn.undraw(map, tile) && !tile->hasSpawn(),
               "SpawnBrush::undraw must return true");
  requireCheck(!spawn.undraw(map, tile),
               "SpawnBrush::undraw repeat must return false");

  // 7) TownTempleBrush draw / undraw
  requireCheck(townTemple.draw(map, tile, ctx) &&
                   map.getTown(1u)->temple_position == tile->getPosition(),
               "TownTempleBrush::draw must return true on temple move");
  requireCheck(!townTemple.draw(map, tile, ctx),
               "TownTempleBrush::draw repeat at same tile must return false");
  requireCheck(!townTemple.undraw(map, tile),
               "TownTempleBrush::undraw must return false");

  // 8) EraserBrush draw (items only) / undraw (super-erase ground)
  auto prop = std::make_unique<Item>(1400);
  prop->setType(cd.getItemTypeByServerId(1400));
  tile->addItemDirect(std::move(prop));
  requireCheck(eraser.draw(map, tile, ctx) && tile->getItemCount() == 0 &&
                   tile->hasGround(),
               "EraserBrush::draw must remove stacked items and keep ground");
  requireCheck(!eraser.draw(map, tile, ctx),
               "EraserBrush::draw repeat on ground-only tile must return false");
  requireCheck(eraser.undraw(map, tile, ctx) && !tile->hasGround(),
               "EraserBrush::undraw must remove plain ground");
  requireCheck(!eraser.undraw(map, tile, ctx),
               "EraserBrush::undraw repeat on empty tile must return false");
}

} // namespace BrushDrawContractTests
