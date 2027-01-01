#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushDragShapes.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Brushes/Types/TownTempleBrush.h"
#include "Brushes/Types/WaypointBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Domain/ItemFactory.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/RawBrushPreviewProvider.h"
#include "Tests/TestBrushModeHelper.h"
#include <memory>
#include <stdexcept>

namespace BrushCoreOwnershipTests {

inline void requireCheck(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline void testRawOwnershipDoodadAndItemFactory() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;

  ClientDataService cd;
  auto mkDef = [](uint16_t sid, ItemGroup grp, uint16_t charges = 0) {
    ItemDefinition d;
    d.server_id = sid;
    d.client_id = sid;
    d.group = grp;
    d.charges = charges;
    return d;
  };
  cd.getMutableItemDefinitionStore().setItems({
      mkDef(100, ItemGroup::Ground),
      mkDef(101, ItemGroup::Ground),
      mkDef(500, ItemGroup::None),
      mkDef(600, ItemGroup::None, 5),
      mkDef(700, ItemGroup::None),
  });

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto gbPtr = std::make_unique<GroundBrush>("own_grass", 100, reg);
  gbPtr->addGroundItem(100, 10);
  auto *gb = gbPtr.get();
  reg.addBrush(std::move(gbPtr));

  auto dbPtr = std::make_unique<DoodadBrush>("own_doodad", 500, reg, false);
  {
    DoodadAlternative alt;
    alt.addSingleItem({.itemId = 500, .chance = 10});
    dbPtr->addAlternative(std::move(alt));
  }
  auto *db = dbPtr.get();
  reg.addBrush(std::move(dbPtr));

  // B5: ItemFactory typed ItemInitParams (charges vs subtype vs explicit 0 charges)
  auto chargedItem = ItemFactory::create(600, cd.getItemTypeByServerId(600),
                                         {.charges = uint16_t{12}});
  auto zeroCharged = ItemFactory::create(600, cd.getItemTypeByServerId(600),
                                         {.charges = uint16_t{0}});
  auto plainItem = ItemFactory::create(700, cd.getItemTypeByServerId(700),
                                       {.subtype = uint16_t{9}});
  requireCheck(chargedItem && chargedItem->getCharges() == 12,
               "ItemFactory explicit charges on chargeable item must set charges");
  requireCheck(zeroCharged && zeroCharged->getCharges() == 0,
               "ItemFactory explicit 0 charges must be preserved on chargeable item");
  requireCheck(plainItem && plainItem->getCount() == 1,
               "ItemFactory subtype on plain non-subtype item must not mutate count");

  // RawBrush::draw sets ownerBrushId = InvalidBrushId; TileSnapshot undo+redo preserves it.
  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager hist;
  BrushSettingsService settings;
  settings.setStandardSize(0);
  BrushController ctrl;
  ctrl.initialize(&map, &hist, &cd);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);

  const Position pos{4, 4, 7};
  auto *rawGround = reg.getOrCreateRAWBrush(100);
  auto *rawObj = reg.getOrCreateRAWBrush(500);
  ::TestHarness::setTestBrush(ctrl, rawGround);
  requireCheck(ctrl.applyBrush(pos), "RawBrush ground placement must succeed");
  const Tile *t = map.getTile(pos);
  requireCheck(t && t->hasGround() &&
                   t->getGroundBrushId() == InvalidBrushId &&
                   t->getGround()->getOwnerBrushId() == InvalidBrushId,
               "RawBrush ground must leave ground_brush_id and ownerBrushId as InvalidBrushId");

  ::TestHarness::setTestBrush(ctrl, gb);
  requireCheck(ctrl.applyBrush(pos), "GroundBrush overwrite must succeed");
  requireCheck(t->getGroundBrushId() == reg.getBrushId(gb),
               "GroundBrush overwrite must stamp ground_brush_id");
  requireCheck(!hist.undo(&map).empty(), "Undo GroundBrush overwrite failed");
  requireCheck(map.getTile(pos)->getGroundBrushId() == InvalidBrushId,
               "TileSnapshot undo must restore RAW ground_brush_id == InvalidBrushId");
  requireCheck(!hist.redo(&map).empty(), "Redo GroundBrush overwrite failed");
  requireCheck(map.getTile(pos)->getGroundBrushId() == reg.getBrushId(gb),
               "TileSnapshot redo must restore GroundBrush ground_brush_id");
  requireCheck(!hist.undo(&map).empty(), "Second undo for subsequent checks failed");

  // DoodadBrush::ownsItem ignores RawBrush owner stamp while rejecting foreign non-raw owner.
  Item rawOwned(500);
  rawOwned.setOwnerBrushId(reg.getBrushId(rawObj));
  requireCheck(db->ownsItem(&rawOwned),
               "DoodadBrush::ownsItem must ignore RawBrush owner and match by server ID");
  Item foreignOwned(500);
  foreignOwned.setOwnerBrushId(reg.getBrushId(gb));
  requireCheck(!db->ownsItem(&foreignOwned),
               "DoodadBrush::ownsItem must reject items owned by a different non-raw brush");

  // Smart pick with preferredItem on RAW object sitting on ground picks RAW.
  auto *rawPlain = reg.getOrCreateRAWBrush(700);
  ::TestHarness::setTestBrush(ctrl, rawPlain);
  requireCheck(ctrl.applyBrush(pos), "RawBrush plain object placement failed");
  const Item *topPlain = map.getTile(pos)->getItem(0);
  const auto smartPicked =
      ctrl.resolveBrushFromTile(*map.getTile(pos), BrushPickMode::Smart, topPlain);
  requireCheck(smartPicked.has_value() && smartPicked->rawItemId == 700u,
               "Smart pick with preferredItem on RAW object must pick RAW item 700");

  // selectRawBrush rejects out-of-range IDs (0 and > 0xFFFF).
  Tile badTile({9, 9, 7});
  badTile.addItemDirect(std::make_unique<Item>(0));
  requireCheck(!ctrl.resolveBrushFromTile(badTile, BrushPickMode::Raw).has_value(),
               "selectRawBrush must reject server_id == 0");
  Tile bigTile({9, 10, 7});
  bigTile.addItemDirect(std::make_unique<Item>(70000));
  requireCheck(!ctrl.resolveBrushFromTile(bigTile, BrushPickMode::Raw).has_value(),
               "selectRawBrush must reject server_id > 0xFFFF");

  // RawBrushPreviewProvider replacement ground emits Pass 0 erase mask.
  Preview::RawBrushPreviewProvider rawPrev(101u, 1u, &settings, &map, &reg, &cd);
  rawPrev.updateCursorPosition(pos);
  rawPrev.prepare();
  const auto &prevTiles = rawPrev.getTiles();
  requireCheck(prevTiles.size() == 1 && prevTiles[0].is_erase_preview,
               "RawBrushPreviewProvider over existing ground must emit Pass 0 erase mask");

  // Single-placement brushes report canSmear() == false; Circle drag metrics report square diameter.
  DoorBrush door("door", 0, DoorType::Normal, reg);
  SpawnBrush spawn;
  WaypointBrush wp;
  TownTempleBrush tt;
  requireCheck(!door.canSmear() && !spawn.canSmear() && !wp.canSmear() &&
                   !tt.canSmear(),
               "Door/Spawn/Waypoint/TownTemple brushes must report canSmear() == false");
  const auto circleMetrics = computeGeometricDragMetrics(
      *gb, BrushShape::Circle, Position{5, 5, 7}, Position{10, 7, 7});
  requireCheck(circleMetrics.width == 6 && circleMetrics.height == 6,
               "Circle geometric drag metrics must report square diameter (6x6)");
}

// A1: BrushRegistry strict namespace separation (creature vs doodad vs monster vs NPC),
//     upsertCreatureBrush outfit updates, and non-recycling monotonic BrushId across clear().
inline void testBrushRegistryTypedNamespacesAndMonotonicIds() {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  BrushRegistry reg;
  auto doodadPtr = std::make_unique<DoodadBrush>("Dragon", 500, reg, false);
  auto *doodad = doodadPtr.get();
  reg.addBrush(std::move(doodadPtr));

  Outfit monOutfit{};
  monOutfit.lookType = 34;
  auto *mon = reg.upsertCreatureBrush("Dragon", monOutfit, false);

  Outfit npcOutfit{};
  npcOutfit.lookType = 128;
  auto *npc = reg.upsertCreatureBrush("Dragon", npcOutfit, true);

  Outfit onlyMonOutfit{};
  onlyMonOutfit.lookType = 21;
  auto *onlyMon = reg.upsertCreatureBrush("OnlyRat", onlyMonOutfit, false);

  requireCheck(mon && npc && onlyMon, "upsertCreatureBrush must create creature brushes");
  requireCheck(reg.getBrush("Dragon") == doodad,
               "getBrush('Dragon') must resolve DoodadBrush only");
  requireCheck(reg.getBrush("OnlyRat") == nullptr,
               "getBrush() must never fall back to creature brushes");
  requireCheck(reg.getBrushForCreature("Dragon", false) == mon &&
                   reg.getBrushForCreature("Dragon", true) == npc,
               "getBrushForCreature must stay strictly separated by kind");
  requireCheck(reg.getBrushForCreature("OnlyRat", true) == nullptr &&
                   reg.getBrushForCreatureAny("OnlyRat") == onlyMon,
               "Strict kind lookup must return null on mismatch while getBrushForCreatureAny finds it");

  // Upsert updates outfit in-place without duplicating brush or affecting sibling kind.
  Outfit updatedNpc{};
  updatedNpc.lookType = 132;
  auto *npcAgain = reg.upsertCreatureBrush("Dragon", updatedNpc, true);
  requireCheck(npcAgain == npc, "upsertCreatureBrush must update existing brush in-place");
  auto *npcTyped = dynamic_cast<CreatureBrush *>(npcAgain);
  auto *monTyped = dynamic_cast<CreatureBrush *>(mon);
  requireCheck(npcTyped && npcTyped->getOutfit().lookType == 132 &&
                   monTyped && monTyped->getOutfit().lookType == 34,
               "upsertCreatureBrush must update target kind outfit only");

  // Non-recycling monotonic BrushId across clear().
  const BrushId maxIdBeforeClear = reg.getBrushId(onlyMon);
  requireCheck(maxIdBeforeClear != InvalidBrushId, "Pre-clear BrushId must be valid");
  reg.clear();
  auto postClearPtr = std::make_unique<GroundBrush>("after_clear", 100, reg);
  auto *postClear = postClearPtr.get();
  reg.addBrush(std::move(postClearPtr));
  const BrushId idAfterClear = reg.getBrushId(postClear);
  requireCheck(idAfterClear > maxIdBeforeClear,
               "BrushRegistry::clear() must never recycle BrushId values");

  // Scoped stack-allocated brushes must unregister their item bindings on destruction.
  {
    DoodadBrush tempDoodad("temp_doodad", 9101, reg, false);
    DoodadAlternative tempAlt;
    tempAlt.addSingleItem({.itemId = 9101, .chance = 10});
    tempDoodad.addAlternative(std::move(tempAlt));
    GroundBrush tempGround("temp_ground", 9102, reg);
    tempGround.addGroundItem(9102, 10);
    requireCheck(!reg.getRegisteredBrushesForItem(9101).empty() &&
                     !reg.getRegisteredBrushesForItem(9102).empty(),
                 "Scoped brushes must register item bindings while alive");
  }
  requireCheck(reg.getRegisteredBrushesForItem(9101).empty() &&
                   reg.getRegisteredBrushesForItem(9102).empty(),
               "Destroying scoped brushes must remove their BrushRegistry item bindings");

  // Lifecycle event cardinality: empty border template, overwrite, detach, and teardown.
  {
    int destroyedCount = 0;
    int clearedCount = 0;
    int registryDestroyedCount = 0;
    BrushController ctrl;
    auto resetCounts = [&]() {
      destroyedCount = 0;
      clearedCount = 0;
      registryDestroyedCount = 0;
    };
    auto attachListener = [&](BrushRegistry &target) {
      (void)target.addLifecycleListener({
          .onBeforeBrushDestroyed =
              [&](const IBrush *) { ++destroyedCount; },
          .onRegistryCleared = [&]() { ++clearedCount; },
          .onBeforeRegistryDestroyed = [&]() { ++registryDestroyedCount; },
      });
    };

    {
      BrushRegistry lifeReg;
      attachListener(lifeReg);

      lifeReg.registerBorderTemplate(999, BorderBlock{});
      requireCheck(lifeReg.getBorderBrush(999) == nullptr &&
                       destroyedCount == 0,
                   "Empty border template must not emit onBeforeBrushDestroyed");

      auto first = std::make_unique<GroundBrush>("dup_life", 9201, lifeReg);
      first->addGroundItem(9201, 10);
      lifeReg.addBrush(std::move(first));
      auto second = std::make_unique<GroundBrush>("dup_life", 9202, lifeReg);
      second->addGroundItem(9202, 10);
      lifeReg.addBrush(std::move(second));
      requireCheck(destroyedCount == 1,
                   "Overwriting a named GroundBrush must emit onBeforeBrushDestroyed exactly once");

      resetCounts();
      ctrl.setBrushRegistry(&lifeReg);
      ctrl.setBrushRegistry(nullptr);
      requireCheck(destroyedCount == 21,
                   "Detaching BrushController must emit onBeforeBrushDestroyed once per builtin (21)");

      resetCounts();
      {
        GroundBrush tempUnbound("temp_unbound", 9203, lifeReg);
        tempUnbound.addGroundItem(9203, 10);
        lifeReg.unregisterItemBinding(9203, &tempUnbound);
      }
      requireCheck(destroyedCount == 0,
                   "Destroying an unowned brush after its sole binding is removed must not emit onBeforeBrushDestroyed");

      // Secondary (non-primary) binding removal prunes unowned brush when no bindings remain,
      // while primaryGround (retaining its binding) remains tracked and emits once on destruction.
      resetCounts();
      {
        GroundBrush primaryGround("primary_9205", 9205, lifeReg);
        primaryGround.addGroundItem(9205, 10);
        {
          DoodadBrush secondaryDoodad("secondary_9205", 9205, lifeReg, false);
          DoodadAlternative secAlt;
          secAlt.addSingleItem({.itemId = 9205, .chance = 10});
          secondaryDoodad.addAlternative(std::move(secAlt));
          lifeReg.unregisterItemBinding(9205, &secondaryDoodad);
        }
        requireCheck(destroyedCount == 0,
                     "Unowned secondary brush must not emit onBeforeBrushDestroyed after last binding removal");

        // Multi-binding retention: removing one binding leaves brush tracked until destroyed.
        GroundBrush multiBound("multi_9206", 9206, lifeReg);
        multiBound.addGroundItem(9206, 10);
        multiBound.addGroundItem(9207, 10);
        lifeReg.unregisterItemBinding(9206, &multiBound);
      }
      requireCheck(destroyedCount == 2,
                   "primaryGround and multiBound must each emit onBeforeBrushDestroyed once on destruction");

      resetCounts();
      uint64_t mutEpochBefore = 0;
      uint64_t namedEpochBefore = 0;
      {
        GroundBrush tempExt("temp_ext", 9204, lifeReg);
        lifeReg.registerExternalBrush(&tempExt);
        mutEpochBefore = lifeReg.getMutationEpoch();
        namedEpochBefore = lifeReg.getNamedBrushEpoch();
      }
      requireCheck(destroyedCount == 1 &&
                       lifeReg.getMutationEpoch() > mutEpochBefore &&
                       lifeReg.getNamedBrushEpoch() > namedEpochBefore,
                   "Destroying a registered external brush must emit onBeforeBrushDestroyed once and bump mutation/named epochs");

      // Exception-unwind cleanup in unregisterExternalBrush() must still untrack & bump epochs.
      resetCounts();
      {
        const auto throwListenerId = lifeReg.addLifecycleListener({
            .onBeforeBrushDestroyed =
                [](const IBrush *) {
                  throw std::runtime_error("simulated listener throw");
                },
        });
        GroundBrush throwExt("throw_ext", 9208, lifeReg);
        lifeReg.registerExternalBrush(&throwExt);
        const uint64_t throwMutBefore = lifeReg.getMutationEpoch();
        const uint64_t throwNamedBefore = lifeReg.getNamedBrushEpoch();
        bool caught = false;
        try {
          lifeReg.unregisterExternalBrush(&throwExt);
        } catch (const std::runtime_error &) {
          caught = true;
        }
        lifeReg.removeLifecycleListener(throwListenerId);
        requireCheck(caught && lifeReg.getBrushId(&throwExt) == InvalidBrushId &&
                         lifeReg.getMutationEpoch() > throwMutBefore &&
                         lifeReg.getNamedBrushEpoch() > throwNamedBefore,
                     "Throwing listener in unregisterExternalBrush must still clean up brush and bump epochs");
      }
      requireCheck(destroyedCount == 1,
                   "Destroying throwExt after failed-listener unregister must not emit a second event");

      // Re-entrant onBrushDestroying() / unregisterExternalBrush() must not double-notify.
      resetCounts();
      {
        GroundBrush *reentPtr = nullptr;
        const auto reentrantListenerId = lifeReg.addLifecycleListener({
            .onBeforeBrushDestroyed =
                [&](const IBrush *) {
                  if (reentPtr) {
                    lifeReg.onBrushDestroying(reentPtr);
                    lifeReg.unregisterExternalBrush(reentPtr);
                  }
                },
        });
        {
          GroundBrush reentExt("reent_ext", 9209, lifeReg);
          reentPtr = &reentExt;
          lifeReg.registerExternalBrush(&reentExt);
        }
        lifeReg.removeLifecycleListener(reentrantListenerId);
      }
      requireCheck(destroyedCount == 1,
                   "Re-entrant onBrushDestroying/unregisterExternalBrush must emit onBeforeBrushDestroyed exactly once");

      resetCounts();
      ctrl.setBrushRegistry(&lifeReg);
    }
    requireCheck(clearedCount == 1 && registryDestroyedCount == 1 &&
                     destroyedCount == 0,
                 "Destroying BrushRegistry must emit cleared/destroyed once each and zero re-entrant brush-destroyed events");
  }
}

// A2: setBrushRegistry() DoorBrush UAF safety AND clearMaterials()/overwrite
//     push invalidation of selectedBrush_, townTempleReturnSelection_, and PreviewService.
inline void testBrushControllerPushInvalidationAndDoorUaf() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager hist;
  BrushSettingsService settings;
  Preview::PreviewService preview;
  Preview::BrushPreviewFactory factory;

  BrushRegistry reg1;
  auto gb1Ptr = std::make_unique<GroundBrush>("a2_grass", 100, reg1);
  gb1Ptr->addGroundItem(100, 10);
  auto *gb1 = gb1Ptr.get();
  reg1.addBrush(std::move(gb1Ptr));

  BrushController ctrl;
  ctrl.initialize(&map, &hist, nullptr);
  ctrl.setBrushRegistry(&reg1);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewService(&preview);
  ctrl.setPreviewFactory(&factory);
  AppLogic::CanvasModeCoordinator mode(ctrl);

  // 1) townTempleReturnSelection_ + PreviewService invalidation on clearMaterials().
  mode.activateBrush(gb1, Core::BrushActivationReason::UserPick);
  requireCheck(ctrl.getSelectedBrush() == gb1 && preview.hasPreview(),
               "Precondition: gb1 active with live preview");
  ctrl.getTownTempleBrush()->setTownId(1, "Thais");
  mode.activateBrush(ctrl.getTownTempleBrush(),
                     Core::BrushActivationReason::TownTemplePick);
  requireCheck(ctrl.isCurrentBrush(ctrl.getTownTempleBrush()),
               "Precondition: TownTempleBrush active with gb1 stashed for return");

  reg1.clearMaterials();
  requireCheck(!preview.hasPreview(),
               "clearMaterials() must synchronously clear PreviewService");
  // Cancelling TownTemple must NOT resurrect the destroyed gb1 pointer!
  (void)mode.cancelTownTempleMode();
  requireCheck(!ctrl.hasBrush() && ctrl.getSelectedBrush() == nullptr &&
                   !preview.hasPreview(),
               "clearMaterials() must invalidate townTempleReturnSelection_ without UAF");
  requireCheck(!mode.toggleSelectionTool() && ctrl.getSelectedBrush() == nullptr,
               "Space after clearMaterials() must not resurrect destroyed brush");

  // 2) setBrushRegistry() DoorBrush UAF: DoorBrush active with active stroke AND
  //    stashed in townTempleReturnSelection_ before swapping registry.
  ::TestHarness::setTestBrush(ctrl, ctrl.getNormalDoorBrush());
  requireCheck(ctrl.hasBrush() &&
                   ctrl.getCurrentBrush()->getType() == BrushType::Door,
               "Precondition: DoorBrush active");
  ctrl.beginStroke(0, false);
  ctrl.continueStroke({4, 4, 7});
  requireCheck(ctrl.isInStroke(), "Precondition: DoorBrush stroke active");

  BrushRegistry reg2;
  ctrl.setBrushRegistry(&reg2);
  requireCheck(!ctrl.isInStroke() && !ctrl.hasBrush() &&
                   ctrl.getSelectedBrush() == nullptr && !preview.hasPreview(),
               "setBrushRegistry() must cancel stroke and clear DoorBrush selection before recreating DoorBrushes");

  // DoorBrush stashed in townTempleReturnSelection_ before setBrushRegistry(nullptr)
  ::TestHarness::setTestBrush(ctrl, ctrl.getLockedDoorBrush());
  ctrl.getTownTempleBrush()->setTownId(2, "Carlin");
  mode.activateBrush(ctrl.getTownTempleBrush(),
                     Core::BrushActivationReason::TownTemplePick);
  ctrl.setBrushRegistry(nullptr);
  (void)mode.cancelTownTempleMode();
  requireCheck(!ctrl.hasBrush() && ctrl.getSelectedBrush() == nullptr &&
                   !preview.hasPreview(),
               "setBrushRegistry(nullptr) must clear DoorBrush townTempleReturnSelection_ safely");

  // 3) Overwriting an active brush by name in addBrush() invalidates selection + preview.
  ctrl.setBrushRegistry(&reg2);
  auto ov1Ptr = std::make_unique<GroundBrush>("dup_ground", 100, reg2);
  ov1Ptr->addGroundItem(100, 10);
  auto *ov1 = ov1Ptr.get();
  reg2.addBrush(std::move(ov1Ptr));
  mode.activateBrush(ov1, Core::BrushActivationReason::UserPick);
  requireCheck(ctrl.getSelectedBrush() == ov1 && preview.hasPreview(),
               "Precondition: ov1 active with preview");

  auto ov2Ptr = std::make_unique<GroundBrush>("dup_ground", 101, reg2);
  ov2Ptr->addGroundItem(101, 10);
  reg2.addBrush(std::move(ov2Ptr));
  requireCheck(!ctrl.hasBrush() && ctrl.getSelectedBrush() == nullptr &&
                   !preview.hasPreview(),
               "Overwriting active brush in BrushRegistry::addBrush() must synchronously invalidate BrushController & PreviewService");
}

inline void runAll() {
  testRawOwnershipDoodadAndItemFactory();
  testBrushRegistryTypedNamespacesAndMonotonicIds();
  testBrushControllerPushInvalidationAndDoorUaf();
}

} // namespace BrushCoreOwnershipTests
