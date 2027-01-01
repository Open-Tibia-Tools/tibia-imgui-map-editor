#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Data/DoodadAlternative.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Outfit.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/Tileset.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Services/AppSettings.h"
#include "UI/Helpers/AllBrushesModel.h"
#include "UI/Windows/PaletteWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "UI/Windows/Palettes/AllBrushesPaletteView.h"

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace AllBrushesTestUtil {

using namespace MapEditor;
using namespace MapEditor::Brushes;

inline void requireCheck(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline void testAllBrushesCatalogXmlOnlyAndStubFiltering() {
  BrushRegistry reg;
  BrushController bc;
  bc.setBrushRegistry(&reg); // Registers Flag, Door, Spawn, House, Eraser, etc.

  const uint64_t epochAfterExt = reg.getNamedBrushEpoch();

  // Add one usable brush of each of the 7 XML brush types.
  auto ground = std::make_unique<GroundBrush>("grass", 4526, reg);
  ground->addGroundItem(4526, 100);
  IBrush *groundPtr = ground.get();
  reg.addBrush(std::move(ground));

  // Empty forward-declaration stub (e.g., "icy mountain") must be filtered out.
  auto stubGround = std::make_unique<GroundBrush>("icy mountain", 0, reg);
  IBrush *stubPtr = stubGround.get();
  reg.addBrush(std::move(stubGround));

  auto wall = std::make_unique<WallBrush>("stone wall", 1025, reg);
  wall->addWallItem(WallAlign::Horizontal, 1025, 10);
  IBrush *wallPtr = wall.get();
  reg.addBrush(std::move(wall));

  auto wallDeco = std::make_unique<WallDecorationBrush>("plant wall", 1050, reg);
  wallDeco->addWallItem(WallAlign::Horizontal, 1050, 10);
  IBrush *wallDecoPtr = wallDeco.get();
  reg.addBrush(std::move(wallDeco));

  auto doodad = std::make_unique<DoodadBrush>("pine tree", 2700, reg, false);
  DoodadAlternative alt;
  alt.addSingleItem(SingleItem{.itemId = 2700, .chance = 10});
  doodad->addAlternative(std::move(alt));
  IBrush *doodadPtr = doodad.get();
  reg.addBrush(std::move(doodad));

  auto table = std::make_unique<TableBrush>("wooden table", 1614, reg);
  table->addAlignedItem(TableAlign::Alone, 1614, 10);
  IBrush *tablePtr = table.get();
  reg.addBrush(std::move(table));

  auto carpet = std::make_unique<CarpetBrush>("red carpet", 1790, reg);
  carpet->addAlignedItem(EdgeType::Center, 1790, 10);
  IBrush *carpetPtr = carpet.get();
  reg.addBrush(std::move(carpet));

  BorderBlock borderBlk;
  borderBlk.setTemplateId(10);
  borderBlk.addItem(EdgeType::CNW, 4542, 10);
  reg.registerBorderTemplate(10, borderBlk);
  IBrush *border10Ptr = reg.getBorderBrush(10);

  BorderBlock border2Blk;
  border2Blk.setTemplateId(2);
  border2Blk.addItem(EdgeType::CNW, 4543, 10);
  reg.registerBorderTemplate(2, border2Blk);
  IBrush *border2Ptr = reg.getBorderBrush(2);

  BorderBlock border100Blk;
  border100Blk.setTemplateId(100);
  border100Blk.addItem(EdgeType::CNW, 4544, 10);
  reg.registerBorderTemplate(100, border100Blk);
  IBrush *border100Ptr = reg.getBorderBrush(100);

  Domain::Outfit dragonOutfit{};
  dragonOutfit.lookType = 34;
  auto creature = std::make_unique<CreatureBrush>("Dragon", dragonOutfit, false);
  IBrush *creaturePtr = creature.get();
  reg.addBrush(std::move(creature));

  const uint64_t epochBeforeRaw = reg.getNamedBrushEpoch();
  requireCheck(epochBeforeRaw > epochAfterExt,
               "addBrush must advance getNamedBrushEpoch()");

  // Lazy RAW & placeholder brushes must NOT advance getNamedBrushEpoch() or enter catalog.
  IBrush *rawPtr = reg.getOrCreateRAWBrush(4526);
  IBrush *placeholderPtr = reg.getOrCreatePlaceholderBrush("missing_brush");
  requireCheck(rawPtr != nullptr && placeholderPtr != nullptr,
               "Expected RAW and placeholder brushes");
  requireCheck(reg.getNamedBrushEpoch() == epochBeforeRaw,
               "getOrCreateRAWBrush/Placeholder must NOT bump getNamedBrushEpoch()");

  const UI::AllBrushesCatalog cat =
      UI::buildAllBrushesCatalog(&reg, nullptr, false);
  requireCheck(cat.buckets.size() == 8,
               "Expected all 8 XML brush buckets, got " +
                   std::to_string(cat.buckets.size()));
  requireCheck(cat.totalBrushes == 10 && cat.totalUnassigned == 10,
               "Expected exactly 10 usable XML brushes (7 standard + 3 borders; stub, raw, placeholder, technical excluded)");

  const std::array<std::pair<BrushType, IBrush *>, 7> expectedSingle{{
      {BrushType::Ground, groundPtr},
      {BrushType::Wall, wallPtr},
      {BrushType::WallDecoration, wallDecoPtr},
      {BrushType::Doodad, doodadPtr},
      {BrushType::Table, tablePtr},
      {BrushType::Carpet, carpetPtr},
      {BrushType::Creature, creaturePtr},
  }};

  size_t singleIdx = 0;
  for (size_t i = 0; i < cat.buckets.size(); ++i) {
    if (cat.buckets[i].type == BrushType::Border) {
      requireCheck(cat.buckets[i].displayName == "Borders",
                   "Border bucket must be named 'Borders'");
      const auto borderIds = cat.buckets[i].tileset->getBrushIds();
      requireCheck(borderIds.size() == 3 &&
                       borderIds[0] == reg.getBrushId(border2Ptr) &&
                       borderIds[1] == reg.getBrushId(border10Ptr) &&
                       borderIds[2] == reg.getBrushId(border100Ptr),
                   "Borders bucket must sort strictly numerically (2 < 10 < 100)");
      continue;
    }
    requireCheck(cat.buckets[i].type == expectedSingle[singleIdx].first,
                 "Unexpected bucket order at index " + std::to_string(i));
    if (cat.buckets[i].type == BrushType::Creature) {
      requireCheck(cat.buckets[i].displayName == "Creatures",
                   "Unified Creature bucket must be named 'Creatures'");
    }
    requireCheck(cat.buckets[i].tileset != nullptr &&
                     cat.buckets[i].tileset->size() == 1 &&
                     cat.buckets[i].tileset->getBrushIds()[0] ==
                         reg.getBrushId(expectedSingle[singleIdx].second),
                 "Bucket content mismatch at index " + std::to_string(i));
    ++singleIdx;
  }
  requireCheck(!UI::isUsableXmlBrush(stubPtr),
               "Empty ground stub must not be marked usable");
  requireCheck(!UI::isXmlCatalogBrushType(BrushType::Raw) &&
                   !UI::isXmlCatalogBrushType(BrushType::Flag) &&
                   !UI::isXmlCatalogBrushType(BrushType::Door) &&
                   !UI::isXmlCatalogBrushType(BrushType::Spawn) &&
                   !UI::isXmlCatalogBrushType(BrushType::House) &&
                   !UI::isXmlCatalogBrushType(BrushType::Eraser),
               "Technical/RAW brush types must be excluded from XML catalog");

  std::cout << "[PASS] AllBrushes catalog XML-only grouping & stub filtering\n";
}

inline void testAllBrushesShowUnassignedFilter() {
  BrushRegistry reg;

  auto gAssigned = std::make_unique<GroundBrush>("grass", 4526, reg);
  gAssigned->addGroundItem(4526, 100);
  IBrush *gAssignedPtr = gAssigned.get();
  reg.addBrush(std::move(gAssigned));

  auto gOrphan = std::make_unique<GroundBrush>("orphan grass", 4527, reg);
  gOrphan->addGroundItem(4527, 100);
  IBrush *gOrphanPtr = gOrphan.get();
  reg.addBrush(std::move(gOrphan));

  auto tAssigned = std::make_unique<TableBrush>("table A", 1614, reg);
  tAssigned->addAlignedItem(TableAlign::Alone, 1614, 10);
  IBrush *tAssignedPtr = tAssigned.get();
  reg.addBrush(std::move(tAssigned));

  std::unordered_set<const IBrush *> assigned{gAssignedPtr, tAssignedPtr};

  const auto allCat = UI::buildAllBrushesCatalog(&reg, &assigned, false);
  requireCheck(allCat.buckets.size() == 2 && allCat.totalBrushes == 3 &&
                   allCat.totalUnassigned == 1 &&
                   allCat.crossEntries.size() == 3,
               "Full catalog totals mismatch");

  const auto unassignedCat = UI::buildAllBrushesCatalog(&reg, &assigned, true);
  requireCheck(unassignedCat.buckets.size() == 2 &&
                   unassignedCat.totalBrushes == 3 &&
                   unassignedCat.totalUnassigned == 1,
               "Unassigned catalog totals mismatch");
  requireCheck(unassignedCat.buckets[0].type == BrushType::Ground &&
                   unassignedCat.buckets[0].tileset->size() == 1 &&
                   unassignedCat.buckets[0].tileset->getBrushIds()[0] ==
                       reg.getBrushId(gOrphanPtr) &&
                   unassignedCat.buckets[0].unassignedCount == 1,
               "Ground unassigned filter should keep only orphan grass");
  requireCheck(unassignedCat.buckets[1].type == BrushType::Table &&
                   unassignedCat.buckets[1].tileset->isEmpty() &&
                   unassignedCat.buckets[1].unassignedCount == 0,
               "Table unassigned filter should show 0 brushes when all are assigned");
  requireCheck(unassignedCat.crossEntries.size() == 1 &&
                   unassignedCat.crossEntries[0].brush == gOrphanPtr &&
                   unassignedCat.crossEntries[0].paletteName == "All brushes",
               "Unassigned crossEntries must include only unassigned brushes with human-readable paletteName");

  std::cout << "[PASS] AllBrushes 'Show unassigned' filter\n";
}

inline void testBrushRegistryClearMaterialsPreservesExternalBrushes() {
  BrushRegistry reg;
  BrushController bc;
  bc.setBrushRegistry(&reg);

  auto g = std::make_unique<GroundBrush>("grass", 4526, reg);
  g->addGroundItem(4526, 100);
  reg.addBrush(std::move(g));
  requireCheck(reg.getOrCreateRAWBrush(4526) != nullptr,
               "Expected RAW brush before clearMaterials");

  const uint64_t mutationEpochBefore = reg.getMutationEpoch();
  const uint64_t namedEpochBefore = reg.getNamedBrushEpoch();

  reg.clearMaterials();

  requireCheck(reg.getMutationEpoch() > mutationEpochBefore,
               "clearMaterials must advance mutation epoch");
  requireCheck(reg.getNamedBrushEpoch() > namedEpochBefore,
               "clearMaterials must advance named brush epoch");
  requireCheck(reg.getNamedBrushes().empty(),
               "clearMaterials must clear XML named brushes");
  requireCheck(reg.getBrush("grass") == nullptr,
               "clearMaterials must remove old named brush lookup");

  for (IBrush *ext : std::initializer_list<IBrush *>{
           bc.getPZBrush(), bc.getNoPvpBrush(), bc.getNoLogoutBrush(),
           bc.getPvpZoneBrush(), bc.getSpawnBrush(), bc.getEraserBrush(),
           bc.getOptionalBorderBrush(), bc.getHouseBrush(),
           bc.getHouseExitBrush(), bc.getWaypointBrush(),
           bc.getTownTempleBrush(), bc.getZoneBrush(),
           bc.getNormalDoorBrush(), bc.getLockedDoorBrush()}) {
    requireCheck(ext != nullptr, "External brush pointer null");
    const BrushId id = reg.getBrushId(ext);
    requireCheck(id != InvalidBrushId && reg.getBrushById(id) == ext,
                 "External brush lost its BrushRegistry ID after clearMaterials(): " +
                     ext->getName());
  }

  std::cout << "[PASS] BrushRegistry::clearMaterials preserves external brushes\n";
}

inline void testJumpToBrushXmlPriorityAndAllBrushesFallback() {
  BrushRegistry reg;
  BrushController bc;
  bc.setBrushRegistry(&reg);

  auto assignedGround = std::make_unique<GroundBrush>("grass", 4526, reg);
  assignedGround->addGroundItem(4526, 100);
  IBrush *assignedPtr = assignedGround.get();
  reg.addBrush(std::move(assignedGround));

  auto orphanWall = std::make_unique<WallBrush>("orphan wall", 1025, reg);
  orphanWall->addWallItem(WallAlign::Horizontal, 1025, 10);
  IBrush *orphanPtr = orphanWall.get();
  reg.addBrush(std::move(orphanWall));

  auto stubGround = std::make_unique<GroundBrush>("icy mountain", 0, reg);
  IBrush *stubPtr = stubGround.get();
  reg.addBrush(std::move(stubGround));

  BorderBlock bBlk;
  bBlk.setTemplateId(7);
  bBlk.addItem(EdgeType::CNW, 4555, 10);
  reg.registerBorderTemplate(7, bBlk);
  IBrush *border7Ptr = reg.getBorderBrush(7);
  requireCheck(border7Ptr != nullptr, "Expected BorderBrush 7");

  Domain::Tileset::TilesetRegistry tilesetReg;
  auto natureTs = std::make_unique<Domain::Tileset::Tileset>("Nature");
  natureTs->addBrushId(reg.getBrushId(assignedPtr));
  Domain::Tileset::Tileset *naturePtr = natureTs.get();
  tilesetReg.registerTileset(std::move(natureTs));

  Domain::Palette::PaletteRegistry paletteReg;
  auto terrainPal = std::make_unique<Domain::Palette::Palette>("Terrain");
  terrainPal->addTileset(naturePtr);
  paletteReg.registerPalette(std::move(terrainPal));

  Services::AppSettings settings;
  AppLogic::CanvasModeCoordinator mode(bc);
  UI::PaletteWindowManager pwm;
  pwm.setAppSettings(&settings);
  pwm.setModeCoordinator(&mode);
  pwm.initialize(nullptr, nullptr, &bc, tilesetReg, paletteReg, &settings, &reg);
  const uint32_t winId = pwm.createNewPaletteWindow("Terrain");

  // 1) Brush present in XML palette -> stays on Terrain, NOT All brushes.
  pwm.jumpToBrush("", "", assignedPtr);
  requireCheck(pwm.isPaletteWindowVisible("Terrain") &&
                   !pwm.isPaletteWindowVisible("hardcoded:all_brushes"),
               "XML-assigned brush must jump to XML palette, not All brushes");

  // 2) Orphan XML brush (not in any XML tileset) -> falls back to hardcoded:all_brushes.
  pwm.jumpToBrush("", "", orphanPtr);
  requireCheck(pwm.isPaletteWindowVisible("hardcoded:all_brushes"),
               "Orphan XML brush must fall back to hardcoded:all_brushes");
  requireCheck(bc.getCurrentBrush() == orphanPtr,
               "Fallback jump must keep orphan brush active");

  // 3) Jumping back to assigned XML brush switches back to Terrain.
  pwm.jumpToBrush("", "", assignedPtr);
  requireCheck(pwm.isPaletteWindowVisible("Terrain") &&
                   !pwm.isPaletteWindowVisible("hardcoded:all_brushes"),
               "Assigned XML brush must return to Terrain palette");

  // 4) Technical brush (FlagBrush) and empty stub must NOT fall back to hardcoded:all_brushes.
  pwm.jumpToBrush("", "", bc.getPZBrush());
  requireCheck(pwm.isPaletteWindowVisible("Terrain") &&
                   !pwm.isPaletteWindowVisible("hardcoded:all_brushes"),
               "Technical FlagBrush must not jump to hardcoded:all_brushes");
  pwm.jumpToBrush("", "", stubPtr);
  requireCheck(pwm.isPaletteWindowVisible("Terrain") &&
                   !pwm.isPaletteWindowVisible("hardcoded:all_brushes"),
               "Empty XML stub brush must not jump to hardcoded:all_brushes");

  // 5) Direct AllBrushesPaletteView::jumpToBrush:
  //    - fails cleanly on stub (early exit) AND on usable-but-unregistered brush (relax+restore)
  //    - keeps unassignedOnly when jumping to orphan, relaxes only on valid assigned hit
  UI::AllBrushesPaletteView view;
  std::unordered_set<const IBrush *> assignedSet{assignedPtr};
  UI::HardcodedPaletteContext ctx;
  ctx.brushRegistry = &reg;
  ctx.brushController = &bc;
  ctx.modeCoordinator = &mode;
  ctx.appSettings = &settings;
  ctx.assignedTilesetBrushes = &assignedSet;
  ctx.assignedTilesetBrushesVersion = 1;

  GroundBrush unregisteredGround("unregistered grass", 4528, reg);
  unregisteredGround.addGroundItem(4528, 100);

  requireCheck(!view.jumpToBrush(ctx, stubPtr),
               "jumpToBrush on stub must fail cleanly");
  requireCheck(!view.jumpToBrush(ctx, &unregisteredGround),
               "jumpToBrush on unregistered usable brush must fail cleanly");
  requireCheck(view.jumpToBrush(ctx, orphanPtr),
               "jumpToBrush to unassigned orphan wall must succeed");
  requireCheck(view.jumpToBrush(ctx, assignedPtr),
               "jumpToBrush to assigned ground brush must succeed");
  requireCheck(view.jumpToBrush(ctx, border7Ptr),
               "jumpToBrush to BorderBrush must succeed");

  // 6) PaletteWindow::jumpToBrush failure guard + unbindSession() + re-bind round-trip.
  pwm.jumpToBrush("", "", orphanPtr);
  requireCheck(pwm.isPaletteWindowVisible("hardcoded:all_brushes"),
               "Expected window on hardcoded:all_brushes");
  auto *activeWin = pwm.findWindowById(winId);
  requireCheck(activeWin != nullptr, "Expected active PaletteWindow");

  ::TestHarness::setTestBrush(bc, nullptr);
  activeWin->jumpToBrush("", stubPtr);
  requireCheck(bc.getCurrentBrush() == nullptr,
               "Failed PaletteWindow::jumpToBrush on stub must not mutate active brush");

  pwm.unbindSession();
  pwm.setAppSettings(&settings, {});
  ::TestHarness::setTestBrush(bc, nullptr);
  activeWin->jumpToBrush("", orphanPtr);
  requireCheck(bc.getCurrentBrush() == nullptr,
               "After unbindSession() and setter pushes, hardcodedCtx_.brushRegistry must stay cleared so jumpToBrush fails");

  activeWin->selectDynamicPalette("Terrain");
  pwm.jumpToBrush("", "", orphanPtr);
  requireCheck(!pwm.isPaletteWindowVisible("hardcoded:all_brushes"),
               "While unbound, executeJumpToBrush must not switch onto hardcoded:all_brushes");

  pwm.initialize(nullptr, nullptr, &bc, tilesetReg, paletteReg, &settings, nullptr);
  pwm.jumpToBrush("", "", orphanPtr);
  requireCheck(pwm.isPaletteWindowVisible("hardcoded:all_brushes") &&
                   bc.getCurrentBrush() == orphanPtr,
               "After re-binding via initialize(), fallback jump to hardcoded:all_brushes must work again");

  // 7) Unified Creatures bucket on TFS/8.00 vs split Monsters/NPCs on Canary,
  //    plus AllBrushesPaletteView cache invalidation on ctx.map switch.
  {
    BrushRegistry creatureReg;
    BrushController creatureBc;
    creatureBc.setBrushRegistry(&creatureReg);
    AppLogic::CanvasModeCoordinator creatureMode(creatureBc);

    Domain::Outfit outfit{};
    outfit.lookType = 128;
    IBrush *monsterBrush =
        creatureReg.upsertCreatureBrush("Demon", outfit, false);
    IBrush *npcBrush = creatureReg.upsertCreatureBrush("Sam", outfit, true);
    requireCheck(monsterBrush != nullptr && npcBrush != nullptr,
                 "Expected monster and NPC brushes");

    const auto unifiedCat =
        UI::buildAllBrushesCatalog(&creatureReg, nullptr, false, false);
    requireCheck(unifiedCat.buckets.size() == 1u &&
                     unifiedCat.buckets[0].type == BrushType::Creature &&
                     unifiedCat.buckets[0].displayName == "Creatures" &&
                     unifiedCat.buckets[0].tileset != nullptr &&
                     unifiedCat.buckets[0].tileset->containsBrushId(
                         creatureReg.getBrushId(monsterBrush)) &&
                     unifiedCat.buckets[0].tileset->containsBrushId(
                         creatureReg.getBrushId(npcBrush)),
                 "Unified mode must name single creature bucket 'Creatures' containing both monster and NPC");

    Domain::ChunkedMap tfsMap;
    Domain::MapFormatProfile tfsProfile;
    tfsProfile.server_family = Domain::ServerFamily::Tfs;
    tfsProfile.spawn_mode = Domain::SpawnStorageMode::Unified;
    tfsMap.setFormatProfile(tfsProfile);

    Domain::ChunkedMap canaryMap;
    Domain::MapFormatProfile canaryProfile;
    canaryProfile.server_family = Domain::ServerFamily::Canary;
    canaryProfile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
    canaryMap.setFormatProfile(canaryProfile);

    UI::AllBrushesPaletteView splitView;
    UI::HardcodedPaletteContext mapCtx;
    mapCtx.brushRegistry = &creatureReg;
    mapCtx.brushController = &creatureBc;
    mapCtx.modeCoordinator = &creatureMode;
    mapCtx.appSettings = &settings;

    mapCtx.map = &tfsMap;
    requireCheck(splitView.jumpToBrush(mapCtx, npcBrush) &&
                     splitView.selectedBucketName() == "Creatures",
                 "jumpToBrush on TFS/Unified map must land in 'Creatures'");

    mapCtx.map = &canaryMap;
    requireCheck(splitView.jumpToBrush(mapCtx, npcBrush) &&
                     splitView.selectedBucketName() == "NPCs",
                 "Switching ctx.map to Canary/Split must invalidate cache and land in 'NPCs'");

    mapCtx.map = &tfsMap;
    requireCheck(splitView.jumpToBrush(mapCtx, npcBrush) &&
                     splitView.selectedBucketName() == "Creatures",
                 "Switching ctx.map back to TFS/Unified must invalidate cache and land in 'Creatures'");
  }

  std::cout << "[PASS] PPM jumpToBrush XML priority & All brushes fallback\n";
}

} // namespace AllBrushesTestUtil
