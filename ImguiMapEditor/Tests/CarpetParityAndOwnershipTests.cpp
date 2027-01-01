#include "AlignedBrushTestFixtures.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Core/BrushBase.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionActions.h"
#include "Services/TilesetService.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Tests::AlignedFixtures;
using Mode = Services::Autoborder::PlacementMode;

class ClientSpriteStubBrush final : public BrushBase {
public:
  ClientSpriteStubBrush(std::string name, uint32_t spriteId)
      : BrushBase(std::move(name), spriteId, false), spriteId_(spriteId) {}
  BrushType getType() const override { return BrushType::Flag; }
  uint16_t getPreviewItemId() const override { return static_cast<uint16_t>(spriteId_); }
  BrushPreviewDescriptor getPreviewDescriptor() const override {
    return {.kind = BrushPreviewKind::ClientSprite, .numericId = spriteId_};
  }
  bool draw(ChunkedMap &, Tile *, const DrawContext &) override { return false; }
  bool undraw(ChunkedMap &, Tile *) override { return false; }
private:
  uint32_t spriteId_ = 0;
};

struct TinyCollisionEnv {
  static constexpr uint16_t kGrass = 4526, kWater = 4608, kShared = 4644,
                            kTinyCenter = 4645, kRedCenter = 4700, kRawProp = 5555;
  Services::ClientDataService cd;
  BrushSystem bs;
  GroundBrush *grass = nullptr, *water = nullptr;
  CarpetBrush *seaTiny = nullptr, *redCarpet = nullptr;
  RawBrush *rawRed = nullptr, *rawBorder = nullptr, *rawProp = nullptr;

  TinyCollisionEnv() {
    cd.getMutableItemDefinitionStore().setItems({
        makeDef(kGrass, ItemGroup::Ground), makeDef(kWater, ItemGroup::Ground),
        makeDef(kShared, ItemGroup::None, true, 1),
        makeDef(kTinyCenter, ItemGroup::None, true, 1), makeDef(kRedCenter), makeDef(kRawProp)});
    auto &reg = bs.getRegistry(); reg.setClientDataService(&cd);
    auto g = std::make_unique<GroundBrush>("grass", kGrass, reg);
    g->addGroundItem(kGrass, 10); g->setZOrder(20); grass = g.get(); reg.addBrush(std::move(g));
    BorderBlock blk; blk.addItem(EdgeType::W, kShared, 10);
    auto w = std::make_unique<GroundBrush>("water", kWater, reg);
    w->addGroundItem(kWater, 10); w->setZOrder(50);
    w->addBorderRule({.block = blk, .outer = true, .targetName = "all"});
    water = w.get(); reg.addBrush(std::move(w));
    auto tiny = std::make_unique<CarpetBrush>("sea (tiny)", 0, reg);
    tiny->addAlignedItem(EdgeType::W, kShared, 10); tiny->addAlignedItem(EdgeType::Center, kTinyCenter, 10);
    seaTiny = tiny.get(); reg.addBrush(std::move(tiny));
    auto red = std::make_unique<CarpetBrush>("red carpet", 0, reg);
    red->addAlignedItem(EdgeType::Center, kRedCenter, 10);
    redCarpet = red.get(); reg.addBrush(std::move(red));
    auto mkRaw = [&](uint16_t id) {
      auto *r = dynamic_cast<RawBrush *>(reg.getOrCreateRAWBrush(id));
      r->setCachedType(cd.getItemTypeByServerId(id)); return r;
    };
    rawRed = mkRaw(kRedCenter); rawBorder = mkRaw(kShared); rawProp = mkRaw(kRawProp);
  }
};

void testFiveArgPreviewAndMultiVariantDeterminism() {
  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(100, ItemGroup::Ground), makeDef(8001), makeDef(8002),
      makeDef(8003), makeDef(8011), makeDef(8012), makeDef(8013)});
  BrushRegistry reg; reg.setClientDataService(&cd);
  auto cPtr = std::make_unique<CarpetBrush>("multi_carpet", 0, reg);
  for (uint16_t id : {uint16_t{8001}, uint16_t{8002}, uint16_t{8003}}) {
    cPtr->addAlignedItem(EdgeType::Center, id, 10);
    cPtr->addAlignedItem(EdgeType::CSW, static_cast<uint16_t>(id + 10), 10);
  }
  auto *carpet = cPtr.get(); reg.addBrush(std::move(cPtr));

  Services::BrushSettingsService settings;
  settings.setStandardSize(0); settings.setAutoBorder(true); settings.setCarpetStackMode(false);
  Services::Autoborder::AutoborderEngine engine;
  std::vector<uint16_t> seen;
  for (int trial = 0; trial < 12; ++trial) {
    ChunkedMap map; map.createNew(32, 32, 1098);
    const Position nw{9, 9, 7}, n{10, 9, 7}, cur{10, 10, 7};
    for (Position p : {nw, n, cur})
      map.getOrCreateTile(p)->emplaceGround(100, cd.getItemTypeByServerId(100));
    map.getTile(nw)->addItemDirect(makeTyped(cd, 8001, reg.getBrushId(carpet)));
    map.getTile(n)->addItemDirect(makeTyped(cd, 8001, reg.getBrushId(carpet)));
    Services::Preview::AutoborderBrushPreviewProvider prev(carpet, &settings, &map, &reg, &cd);
    for (int r = 0; r <= trial; ++r) prev.rerollSeed();
    const auto seedOpt = prev.getCurrentSeed();
    require(seedOpt.has_value() && *seedOpt != 0u, "rerollSeed must be non-zero");
    prev.updateCursorPosition(cur);
    const auto pred = captureAbsPreview(prev, cur);
    require(pred.contains(cur) && pred.contains(n), "5-arg preview coverage mismatch");
    applyPlanned(engine, map, reg, &cd, &settings, carpet, Mode::Draw, {cur}, 0, *seedOpt);
    requirePreviewEqLive(map, pred, "5-arg carpet preview==commit mismatch");
    seen.push_back(getFirstItemId(map, cur));
  }
  std::sort(seen.begin(), seen.end());
  seen.erase(std::unique(seen.begin(), seen.end()), seen.end());
  require(seen.size() >= 2, "rerollSeed must produce distinct carpet variants");
}

void testEmptyCarpetAndFourDiagonalFallback(const std::filesystem::path &d1098) {
  BrushRegistry reg;
  auto addC = [&](const char *n) {
    auto p = std::make_unique<CarpetBrush>(n, 0, reg);
    auto *raw = p.get(); reg.addBrush(std::move(p)); return raw;
  };
  auto *emptyC = addC("empty_carpet"), *zeroC = addC("zero_carpet"),
       *realC = addC("real_carpet"), *diag = addC("diag_no_center");
  zeroC->addAlignedItem(EdgeType::Center, 8100, 0);
  realC->addAlignedItem(EdgeType::Center, 8101, 10);

  ChunkedMap map; map.createNew(32, 32, 1098);
  History::HistoryManager hist; Services::Autoborder::AutoborderEngine engine;
  for (CarpetBrush *bad : {emptyC, zeroC}) {
    const Position vp{5, 5, 7}, ep{6, 6, 7};
    DrawContext ctx{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(bad)};
    Tile scratch(vp);
    Services::Autoborder::PlacementIntent intent;
    intent.brush = bad; intent.mode = Mode::Draw; intent.positions = {vp}; intent.context = ctx;
    Services::Autoborder::AutoborderScratch abScratch;
    Services::Autoborder::TileDiffList emptyDiffs;
    engine.planInto(map, intent, abScratch, emptyDiffs, false);
    const auto res = Services::Autoborder::applyPlannedIntentWithHistory(
        engine, map, hist, intent, abScratch);
    require(!bad->placeCenterTile(scratch, ctx) && emptyDiffs.empty() &&
                res == Services::Autoborder::PlannedMutationResult::NoChange &&
                !hist.canUndo() && map.getTile(vp) == nullptr,
            "empty/zero-chance carpet must leave no void shell or undo");
    auto *et = map.getOrCreateTile(ep);
    et->addItemDirect(makeOwned(reg, *realC, 8101)); bad->draw(map, et, ctx);
    require(tileItemIds(et) == std::vector<uint16_t>{8101}, "empty draw must not wipe carpet");
    map.removeTile(ep);
  }
  diag->addAlignedItem(EdgeType::DNW, 8151, 10); diag->addAlignedItem(EdgeType::DNE, 8152, 10);
  diag->addAlignedItem(EdgeType::DSE, 8153, 10); diag->addAlignedItem(EdgeType::DSW, 8154, 10);
  require(diag->placeCenterTile(*map.getOrCreateTile({10, 10, 7}),
                                {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(diag)}) &&
              diag->getPreviewItemId() == 8151, "4-diagonal fallback failed");
  for (const auto &[mx, my, edge, id] : std::array<std::tuple<int, int, EdgeType, uint16_t>, 4>{{
           {-1, -1, EdgeType::DSE, 8153}, {1, -1, EdgeType::DSW, 8154},
           {-1, 1, EdgeType::DNE, 8152}, {1, 1, EdgeType::DNW, 8151}}}) {
    ChunkedMap m; m.createNew(32, 32, 1098);
    for (int dy = -1; dy <= 1; ++dy)
      for (int dx = -1; dx <= 1; ++dx)
        if (dx != mx || dy != my)
          m.getOrCreateTile({10 + dx, 10 + dy, 7})->addItemDirect(makeOwned(reg, *diag, 8151));
    const auto plan = diag->planTile(m, {10, 10, 7});
    require(plan.size() == 1 && plan[0].alignment == edge && plan[0].itemId == id, "4-diag align");
  }
  require(std::filesystem::exists(d1098 / "materials.xml"), "1098 materials missing");
  BrushRegistry r1098; Services::TilesetService ts(r1098);
  require(ts.loadMaterials(d1098).ok, "1098 load failed");
  auto *ice = dynamic_cast<CarpetBrush *>(r1098.getBrush("ice floe"));
  require(ice != nullptr, "1098 ice floe missing");
  for (EdgeType de : {EdgeType::DNW, EdgeType::DNE, EdgeType::DSE, EdgeType::DSW})
    require(!ice->getItemsForEdge(de).empty(), "ice floe diagonal bucket missing");
}

void testOwnerBrushIdTinyCollisionAndRawFallthrough(TinyCollisionEnv &env) {
  auto &reg = env.bs.getRegistry();
  const BrushId wId = reg.getBrushId(env.water), tId = reg.getBrushId(env.seaTiny),
                rId = reg.getBrushId(env.redCarpet);
  require(reg.getBrushForItem(TinyCollisionEnv::kShared) == env.water,
          "GroundBrush must outrank colliding (tiny) CarpetBrush");

  auto ownedB = makeTyped(env.cd, TinyCollisionEnv::kShared, wId);
  auto ownedT = makeTyped(env.cd, TinyCollisionEnv::kShared, tId);
  auto unownedB = makeTyped(env.cd, TinyCollisionEnv::kShared, InvalidBrushId);
  auto rawB = makeTyped(env.cd, TinyCollisionEnv::kShared, reg.getBrushId(env.rawBorder));
  auto rawC = makeTyped(env.cd, TinyCollisionEnv::kRedCenter, reg.getBrushId(env.rawRed));
  require(!env.seaTiny->ownsItem(ownedB.get()) && Helpers::isItemGroundBorder(ownedB.get(), reg) &&
              !Helpers::isItemAnyCarpet(ownedB.get(), reg, env.seaTiny) &&
              !Helpers::resolveAlignedBrushForItem(ownedB.get(), reg, BrushType::Carpet),
          "GroundBrush-owned border must not be claimed by Carpet");
  require(env.seaTiny->ownsItem(ownedT.get()) && !Helpers::isItemGroundBorder(ownedT.get(), reg) &&
              Helpers::isItemAnyCarpet(ownedT.get(), reg) &&
              Helpers::resolveAlignedBrushForItem(ownedT.get(), reg, BrushType::Carpet) == env.seaTiny,
          "CarpetBrush-owned (tiny) item must not be treated as ground border");
  require(Helpers::isItemGroundBorder(unownedB.get(), reg) &&
              !Helpers::isItemAnyCarpet(unownedB.get(), reg, env.redCarpet) &&
              Helpers::isItemAnyCarpet(unownedB.get(), reg, env.seaTiny) &&
              !Helpers::resolveAlignedBrushForItem(unownedB.get(), reg, BrushType::Carpet),
          "Unowned colliding border must remain ground border");
  require(!Helpers::resolveNonRawOwner(rawB.get(), reg) && !Helpers::resolveNonRawOwner(rawC.get(), reg) &&
              Helpers::isItemGroundBorder(rawB.get(), reg) && !Helpers::isItemGroundBorder(rawC.get(), reg) &&
              !Helpers::resolveAlignedBrushForItem(rawB.get(), reg, BrushType::Carpet) &&
              Helpers::resolveAlignedBrushForItem(rawC.get(), reg, BrushType::Carpet) == env.redCarpet,
          "RawBrush owner must fall through in resolveNonRawOwner & isItemGroundBorder");

  ChunkedMap map = makeGroundMap(&env.cd, TinyCollisionEnv::kGrass);
  const Position pB{10, 10, 7}, pT{12, 10, 7}, pE{14, 10, 7};
  map.getTile(pB)->addItemDirect(makeTyped(env.cd, TinyCollisionEnv::kShared, wId));
  auto &settings = env.bs.getSettingsService();
  require(settings.getCarpetBrushEraseLike(), "carpetBrushEraseLike defaults true");
  settings.setCarpetStackMode(false); settings.setCarpetBrushEraseLike(false);
  DrawContext rCtx{.brushSettings = &settings, .clientData = &env.cd,
                   .brushRegistry = &reg, .ownerBrushId = rId};
  env.redCarpet->draw(map, map.getTile(pB), rCtx);
  require(tileItemIds(map.getTile(pB)) ==
              std::vector<uint16_t>{TinyCollisionEnv::kShared, TinyCollisionEnv::kRedCenter},
          "Carpet draw must preserve water-owned colliding border");
  env.redCarpet->undraw(map, map.getTile(pB), rCtx);
  Services::Selection::SelectionActions::borderizeTiles(
      map, env.bs, std::array<Position, 1>{pB}, nullptr,
      {.expand_neighbors = false,
       .align_structures = true,
       .borderize_ground = false});
  require(tileItemIds(map.getTile(pB)) == std::vector<uint16_t>{TinyCollisionEnv::kShared} &&
              map.getTile(pB)->getItem(0)->getOwnerBrushId() == wId,
          "Carpet undraw & SelectionActions must preserve water-owned border");

  map.getTile(pT)->addItemDirect(makeTyped(env.cd, TinyCollisionEnv::kShared, tId));
  EraserBrush eraser; settings.setEraserLeaveUniqueItems(true);
  DrawContext eCtx{.brushSettings = &settings, .clientData = &env.cd, .brushRegistry = &reg};
  eraser.draw(map, map.getTile(pB), eCtx); eraser.draw(map, map.getTile(pT), eCtx);
  require(tileItemIds(map.getTile(pB)) == std::vector<uint16_t>{TinyCollisionEnv::kShared} &&
              tileItemIds(map.getTile(pT)).empty(),
          "EraserBrush must protect Ground border and erase Carpet-owned (tiny)");
  map.getTile(pT)->addItemDirect(makeTyped(env.cd, TinyCollisionEnv::kShared, tId));
  env.water->eraseFromTile(*map.getTile(pT));
  Services::Autoborder::AutoborderEngine engine;
  applyPlanned(engine, map, reg, &env.cd, &settings, env.grass, Mode::Draw, {pT});
  require(tileItemIds(map.getTile(pT)) == std::vector<uint16_t>{TinyCollisionEnv::kShared},
          "GroundBrush erase & rebuild must preserve Carpet-owned (tiny)");

  auto *tE = map.getTile(pE);
  tE->addItemDirect(makeTyped(env.cd, TinyCollisionEnv::kShared, wId));
  tE->addItemDirect(makeTyped(env.cd, TinyCollisionEnv::kTinyCenter, tId));
  tE->addItemDirect(makeTyped(env.cd, TinyCollisionEnv::kRedCenter, rId));
  settings.setCarpetBrushEraseLike(true);
  applyPlanned(engine, map, reg, &env.cd, &settings, env.redCarpet, Mode::Erase, {pE});
  require(tileItemIds(tE) == std::vector<uint16_t>{TinyCollisionEnv::kShared, TinyCollisionEnv::kTinyCenter},
          "carpetBrushEraseLike=ON must erase matching carpet only");
  tE->addItemDirect(makeTyped(env.cd, TinyCollisionEnv::kRedCenter, rId));
  settings.setCarpetBrushEraseLike(false);
  applyPlanned(engine, map, reg, &env.cd, &settings, env.redCarpet, Mode::Erase, {pE});
  require(tileItemIds(tE) == std::vector<uint16_t>{TinyCollisionEnv::kShared},
          "carpetBrushEraseLike=OFF must erase any carpet while preserving border");
}

void testSmartEyedropperOnPaintedHouseTiles(TinyCollisionEnv &env) {
  auto &reg = env.bs.getRegistry();
  ChunkedMap map; map.createNew(32, 32, 1098);
  History::HistoryManager hist; BrushController ctrl;
  ctrl.initialize(&map, &hist, &env.cd); ctrl.setBrushRegistry(&reg);
  reg.registerExternalBrush(ctrl.getHouseBrush());
  reg.registerExternalBrush(ctrl.getPZBrush());
  const BrushId houseBid = reg.getBrushId(ctrl.getHouseBrush());
  const BrushId pzBid = reg.getBrushId(ctrl.getPZBrush());

  auto mkHouse = [&](Position p, bool ground) {
    auto *t = map.getOrCreateTile(p);
    t->setHouseId(42); t->setHouseBrushId(houseBid);
    if (ground) t->setGround(makeTyped(env.cd, TinyCollisionEnv::kGrass, reg.getBrushId(env.grass)));
    return t;
  };
  auto *tGround = mkHouse({5, 5, 7}, true), *tRawFloor = mkHouse({6, 5, 7}, true),
       *tZone = mkHouse({7, 5, 7}, true), *tBare = mkHouse({8, 5, 7}, false);
  tRawFloor->addItem(makeTyped(env.cd, TinyCollisionEnv::kRawProp, reg.getBrushId(env.rawProp)));
  tZone->addFlag(TileFlag::ProtectionZone); tZone->setZoneBrushId(TileFlag::ProtectionZone, pzBid);

  const auto pG = ctrl.resolveBrushFromTile(*tGround, BrushPickMode::Smart);
  const auto pRaw = ctrl.resolveBrushFromTile(*tRawFloor, BrushPickMode::Smart);
  const auto pZ = ctrl.resolveBrushFromTile(*tZone, BrushPickMode::Smart);
  const auto pH = ctrl.resolveBrushFromTile(*tBare, BrushPickMode::House);
  require(pG && pG->brush == env.grass, "House floor Smart pick must pick GroundBrush");
  require(pRaw && pRaw->mode == BrushPickMode::Raw && pRaw->rawItemId == TinyCollisionEnv::kRawProp,
          "RAW item on painted house floor must be picked over ground");
  require(pZ && pZ->brush == ctrl.getPZBrush() && pZ->brush->getType() == BrushType::Flag,
          "Zone flag priority must be preserved on painted house tiles");
  tGround->addItem(makeTyped(env.cd, TinyCollisionEnv::kRedCenter, reg.getBrushId(env.redCarpet)));
  const auto pC = ctrl.resolveBrushFromTile(*tGround, BrushPickMode::Smart);
  require(pC && pC->brush == env.redCarpet, "Carpet on house tile must pick CarpetBrush");
  require(!ctrl.resolveBrushFromTile(*tBare, BrushPickMode::Smart).has_value() &&
              pH && pH->mode == BrushPickMode::House && pH->houseId == 42u,
          "Bare house tile must never Smart-pick HouseBrush while explicit House mode works");

  auto mkCol = [&](Position p, BrushId gOwner, BrushId bOwner) {
    auto *t = map.getOrCreateTile(p);
    t->setGround(makeTyped(env.cd, TinyCollisionEnv::kGrass, gOwner));
    t->addItem(makeTyped(env.cd, TinyCollisionEnv::kShared, bOwner)); return t;
  };
  for (const Tile *bt : {mkCol({10, 5, 7}, reg.getBrushId(env.grass), reg.getBrushId(env.water)),
                         mkCol({11, 5, 7}, InvalidBrushId, InvalidBrushId)}) {
    const auto s1 = ctrl.resolveBrushFromTile(*bt, BrushPickMode::Smart);
    const auto s2 = ctrl.resolveBrushFromTile(*bt, BrushPickMode::Smart, bt->getItem(0));
    require(s1 && s1->brush && s1->brush->getType() == BrushType::Ground &&
                s2 && s2->brush && s2->brush->getType() == BrushType::Ground,
            "Smart pick on Ground-owned/unowned border must pick GroundBrush");
  }
  const Tile *tTiny = mkCol({12, 5, 7}, reg.getBrushId(env.grass), reg.getBrushId(env.seaTiny));
  const auto st1 = ctrl.resolveBrushFromTile(*tTiny, BrushPickMode::Smart);
  const auto st2 = ctrl.resolveBrushFromTile(*tTiny, BrushPickMode::Smart, tTiny->getItem(0));
  require(st1 && st1->brush == env.seaTiny && st2 && st2->brush == env.seaTiny,
          "Smart pick on Carpet-owned (tiny) item must pick sea (tiny)");
}

void testUnderPropsDirtyMarkingAndAutoBorderOffDrag() {
  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems({
      makeDef(100, ItemGroup::Ground), makeDef(200, ItemGroup::None, true, 1),
      makeDef(8300), makeDef(8501), makeDef(8502), makeDef(8503), makeDef(8511),
  });
  BrushRegistry reg; reg.setClientDataService(&cd);
  auto cPtr = std::make_unique<CarpetBrush>("props_carpet", 0, reg);
  cPtr->addAlignedItem(EdgeType::Center, 8501, 10); cPtr->addAlignedItem(EdgeType::CSW, 8511, 10);
  auto *carpet = cPtr.get(); reg.addBrush(std::move(cPtr));
  auto mPtr = std::make_unique<CarpetBrush>("multi_drag", 0, reg);
  for (uint16_t id : {uint16_t{8501}, uint16_t{8502}, uint16_t{8503}})
    mPtr->addAlignedItem(EdgeType::Center, id, 10);
  auto *multi = mPtr.get(); reg.addBrush(std::move(mPtr));

  Services::BrushSettingsService settings;
  settings.setStandardSize(0); settings.setCarpetStackMode(false);
  ChunkedMap map = makeGroundMap(&cd, 100);
  auto addProp = [&](Position p) {
    auto *t = map.getTile(p); t->addItem(makeTyped(cd, 200));
    auto prop = makeTyped(cd, 8300); prop->setActionId(1234); prop->setText("chair");
    t->addItem(std::move(prop)); return t;
  };
  auto *tNull = addProp({4, 4, 7}), *tProp = addProp({8, 4, 7});
  carpet->draw(map, tNull, {.brushSettings = nullptr, .clientData = &cd,
                            .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(carpet)});
  DrawContext pCtx{.brushSettings = &settings, .clientData = &cd,
                   .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(carpet)};
  carpet->draw(map, tProp, pCtx); carpet->draw(map, map.getTile({7, 4, 7}), pCtx);
  carpet->draw(map, map.getTile({8, 5, 7}), pCtx);
  require(tileItemIds(tNull) == std::vector<uint16_t>{200, 8501, 8300} &&
              tNull->getItem(2)->getActionId() == 1234 &&
              tileItemIds(tProp) == std::vector<uint16_t>{200, 8511, 8300} &&
              tProp->getItem(2)->getText() == "chair",
          "Unconditional under-props placement & realignment failed");

  ChunkedMap dMap; dMap.createNew(32, 32, 1098);
  const Position pD{5, 5, 7};
  for (Position p : {pD, Position{4, 5, 7}, Position{5, 6, 7}})
    dMap.getOrCreateTile(p)->addItemDirect(makeTyped(cd, 8501, reg.getBrushId(carpet)));
  Chunk *chunk = getMutableChunk(dMap, pD);
  chunk->setDirty(false); const uint32_t v0 = chunk->getContentVersion();
  carpet->rebuildTile(dMap, pD);
  require(tileItemIds(dMap.getTile(pD)) == std::vector<uint16_t>{8511} &&
              chunk->isDirty() && chunk->getContentVersion() > v0,
          "Alignment change must dirty chunk");
  chunk->setDirty(false); const uint32_t v1 = chunk->getContentVersion();
  carpet->rebuildTile(dMap, pD);
  require(!chunk->isDirty() && chunk->getContentVersion() == v1, "No-op must not dirty chunk");

  dMap.getOrCreateTile({10, 10, 7})->addItemDirect(makeTyped(cd, 8501, InvalidBrushId));
  Services::Autoborder::AutoborderEngine engine;
  Services::Autoborder::PlacementIntent pi;
  pi.brush = carpet; pi.mode = Mode::Draw; pi.positions = {{11, 10, 7}};
  pi.context = {.clientData = &cd, .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(carpet)};
  Services::Autoborder::AutoborderScratch abScratch;
  Services::Autoborder::TileDiffList diffs;
  engine.planInto(dMap, pi, abScratch, diffs, false);
  require(diffs.size() == 1 && diffs[0].position == Position{11, 10, 7},
          "Unchanged OTBM carpet neighbor must emit 0 phantom diffs");

  settings.setAutoBorder(false);
  auto runDrag = [&]() {
    ChunkedMap m; m.createNew(32, 32, 1098);
    History::HistoryManager hist; Services::Preview::PreviewService pSvc; BrushController ctrl;
    ctrl.initialize(&m, &hist, &cd); ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings); ctrl.setPreviewService(&pSvc); ::TestHarness::setTestBrush(ctrl, multi);
    auto prov = std::make_unique<Services::Preview::AutoborderBrushPreviewProvider>(
        multi, &settings, &m, &reg, &cd);
    for (int i = 0; i < 3; ++i) prov->rerollSeed();
    pSvc.setProvider(std::move(prov));
    ctrl.beginStroke(0, false);
    ctrl.continueStroke({4, 4, 7}); ctrl.continueStroke({5, 4, 7}); ctrl.continueStroke({6, 4, 7});
    require(ctrl.endStroke(), "AutoBorder=OFF drag must commit");
    return std::vector<uint16_t>{getFirstItemId(m, {4, 4, 7}), getFirstItemId(m, {5, 4, 7}),
                                 getFirstItemId(m, {6, 4, 7})};
  };
  require(runDrag() == runDrag(), "AutoBorder=OFF drag must be deterministic");
  ChunkedMap eMap; eMap.createNew(32, 32, 1098);
  History::HistoryManager eHist; BrushController eCtrl;
  eCtrl.initialize(&eMap, &eHist, &cd); eCtrl.setBrushRegistry(&reg);
  eCtrl.setBrushSettingsService(&settings); ::TestHarness::setTestBrush(eCtrl, carpet);
  eCtrl.beginStroke(0, true); eCtrl.continueStroke({20, 20, 7});
  require(!eCtrl.endStroke() && !eHist.canUndo(), "No-op erase pushed undo");
  const Position vp{21, 21, 7};
  eMap.getOrCreateTile(vp)->addItemDirect(makeTyped(cd, 8501, reg.getBrushId(carpet)));
  eCtrl.beginStroke(0, true); eCtrl.continueStroke(vp);
  require(eCtrl.endStroke() && !eMap.getTile(vp) && !eHist.undo(&eMap).empty() &&
              tileItemIds(eMap.getTile(vp)) == std::vector<uint16_t>{8501},
          "AutoBorder=OFF void erase prune/undo failed");
}

void testCtrlErasePreviewPrunedNeighborsAndResolverNoFallback() {
  Services::ClientDataService cd;
  std::vector<ItemDefinition> defs = {
      makeDef(100, ItemGroup::Ground), makeDef(128), makeDef(205, ItemGroup::None, true, 1)};
  for (uint16_t id = 8600; id <= 8608; ++id) defs.push_back(makeDef(id));
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));
  BrushRegistry reg; reg.setClientDataService(&cd);
  auto cPtr = makeFullCarpetBrush(reg, "sym_full_carpet", 8600);
  auto *carpet = cPtr.get(); reg.addBrush(std::move(cPtr));

  ChunkedMap map = makeGroundMap(&cd, 100);
  Services::BrushSettingsService settings;
  settings.setStandardSize(0); settings.setAutoBorder(true); settings.setCarpetStackMode(false);
  Services::Autoborder::AutoborderEngine engine;
  applyPlanned(engine, map, reg, &cd, &settings, carpet, Mode::Draw, make3x3Positions(9, 9));
  const Position topCenter{10, 9, 7};
  Services::Preview::AutoborderBrushPreviewProvider prev(carpet, &settings, &map, &reg, &cd);
  prev.updateCursorPosition(topCenter); prev.updateModifiers(Modifiers::Ctrl);
  prev.prepare();
  const auto *ptCur = findPreviewRel(prev.getTiles(), {0, 0, 0});
  const auto *ptBelow = findPreviewRel(prev.getTiles(), {0, 1, 0});
  require(ptCur && ptCur->is_erase_preview && ptCur->zone_color != 0u &&
              ptCur->items.size() == 1 && ptCur->items[0].itemId == 100u &&
              !findPreviewRel(prev.getTiles(), {-1, 0, 0}) &&
              !findPreviewRel(prev.getTiles(), {1, 0, 0}) &&
              ptBelow && ptBelow->items.size() == 2 && ptBelow->items[1].itemId == 8603u,
          "3x3 Ctrl-erase preview mismatch");
  applyPlanned(engine, map, reg, &cd, &settings, carpet, Mode::Erase, {topCenter});
  require(tileItemIds(map.getTile({9, 9, 7})) == std::vector<uint16_t>{8608} &&
              tileItemIds(map.getTile({11, 9, 7})) == std::vector<uint16_t>{8607} &&
              tileItemIds(map.getTile({10, 10, 7})) == std::vector<uint16_t>{8603},
          "3x3 Ctrl-erase commit mismatch");

  BorderBlock outerToVoid; outerToVoid.addItem(EdgeType::W, 205, 10);
  auto gbPtr = std::make_unique<GroundBrush>("void_border_ground", 100, reg);
  gbPtr->addGroundItem(100, 10);
  gbPtr->addBorderRule({.block = outerToVoid, .outer = true, .targetNone = true});
  auto *gb = gbPtr.get(); reg.addBrush(std::move(gbPtr));
  ChunkedMap pruneMap; pruneMap.createNew(32, 32, 1098);
  applyPlanned(engine, pruneMap, reg, &cd, &settings, gb, Mode::Draw, {{10, 10, 7}});
  Services::Preview::AutoborderBrushPreviewProvider prunePrev(gb, &settings, &pruneMap, &reg, &cd);
  prunePrev.updateCursorPosition({10, 10, 7}); prunePrev.updateModifiers(Modifiers::Ctrl);
  prunePrev.prepare();
  const auto *ptPruned = findPreviewRel(prunePrev.getTiles(), {1, 0, 0});
  require(ptPruned && ptPruned->is_erase_preview && ptPruned->zone_color == 0u &&
              ptPruned->items.empty(), "Ctrl-erase preview must emit pruned neighbor tile");

  Outfit outfit; outfit.lookType = 128;
  CreatureBrush creature("Orc", outfit, false);
  ClientSpriteStubBrush spriteBrush("CustomSprite", 128);
  const auto cPrev = UI::Utils::ResolveBrushPreview(&creature, &cd, nullptr);
  const auto sPrev = UI::Utils::ResolveBrushPreview(&spriteBrush, &cd, nullptr);
  require(!UI::Utils::ResolveBrushDisplayServerId(&creature, &cd).has_value() &&
              !UI::Utils::ResolveBrushDisplayServerId(&spriteBrush, &cd).has_value() &&
              !cPrev.isItem && !cPrev.resolvedServerId.has_value() && cPrev.fallbackLabel == "Orc" &&
              !sPrev.isItem && !sPrev.resolvedServerId.has_value() && sPrev.fallbackLabel == "CustomSprite",
          "Creature & ClientSprite must never fall back to server item #lookType");
}

void testBrushSettingsTomlPersistenceAndLegacyIgnore() {
  const auto uniq = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto tmpPath = std::filesystem::temp_directory_path() /
                       ("tme_carpet_parity_cfg_" + std::to_string(uniq) + ".toml");
  struct Cleanup {
    const std::filesystem::path &path;
    ~Cleanup() { std::error_code ec; std::filesystem::remove(path, ec); }
  } cleanup{tmpPath};

  Services::BrushSettingsService defaults;
  require(defaults.getDoodadBrushEraseLike() && defaults.getCarpetBrushEraseLike() &&
              defaults.getCarpetStackMode(), "Defaults mismatch");
  defaults.setDoodadBrushEraseLike(false); defaults.setCarpetBrushEraseLike(false);
  defaults.setCarpetStackMode(false);
  Services::ConfigService emptyCfg; defaults.loadFromConfig(emptyCfg);
  require(defaults.getDoodadBrushEraseLike() && defaults.getCarpetBrushEraseLike() &&
              defaults.getCarpetStackMode(), "Empty config must restore clean defaults");
  for (const bool v : {false, true}) {
    Services::BrushSettingsService saved, reloaded;
    saved.setDoodadBrushEraseLike(v); saved.setCarpetBrushEraseLike(v); saved.setCarpetStackMode(v);
    Services::ConfigService writer, reader;
    writer.setConfigPath(tmpPath); reader.setConfigPath(tmpPath);
    saved.saveToConfig(writer);
    require(writer.save() && reader.load(), "TOML save/load failed");
    for (const char *removed : {"brush.place_under_props", "brush.preserve_aligned_variants",
                                "brush.carpet_symmetric_align", "brush.symmetric_carpet",
                                "brush.table_axis_lock"})
      require(!reader.contains(removed), std::string("Removed key persisted: ") + removed);
    require(reader.contains("brush.doodad_erase_like") && reader.contains("brush.carpet_erase_like") &&
                reader.contains("brush.carpet_stack_mode"), "Active brush keys missing");
    reloaded.setCarpetStackMode(!v); reloaded.loadFromConfig(reader);
    require(reloaded.getDoodadBrushEraseLike() == v && reloaded.getCarpetBrushEraseLike() == v &&
                reloaded.getCarpetStackMode() == v, "TOML round-trip mismatch");
  }
  {
    std::ofstream out(tmpPath, std::ios::binary);
    out << "[brush]\ntable_axis_lock = true\nplace_under_props = false\n"
           "symmetric_carpet = false\ncarpet_stack_mode = false\ncarpet_erase_like = false\n";
  }
  Services::ConfigService legacyReader; legacyReader.setConfigPath(tmpPath);
  Services::BrushSettingsService legacyLoaded;
  require(legacyReader.load(), "Legacy TOML failed to parse");
  legacyLoaded.loadFromConfig(legacyReader);
  require(!legacyLoaded.getCarpetStackMode() && !legacyLoaded.getCarpetBrushEraseLike() &&
              legacyLoaded.getDoodadBrushEraseLike(),
          "Legacy TOML must ignore removed keys and load valid keys");
}

} // namespace

TME_TEST_MAIN(CarpetParityAndOwnershipTests) {
  try {
    const auto d1098 = std::filesystem::path(CARPET_PARITY_SOURCE_DIR).parent_path() / "data" / "1098";
    TinyCollisionEnv tinyEnv;
    testFiveArgPreviewAndMultiVariantDeterminism();
    testEmptyCarpetAndFourDiagonalFallback(d1098);
    testOwnerBrushIdTinyCollisionAndRawFallthrough(tinyEnv);
    testSmartEyedropperOnPaintedHouseTiles(tinyEnv);
    testUnderPropsDirtyMarkingAndAutoBorderOffDrag();
    testCtrlErasePreviewPrunedNeighborsAndResolverNoFallback();
    testBrushSettingsTomlPersistenceAndLegacyIgnore();
    std::cout << "CarpetParityAndOwnershipTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CarpetParityAndOwnershipTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
