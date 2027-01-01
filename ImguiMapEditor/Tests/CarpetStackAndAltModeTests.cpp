#include "AlignedBrushTestFixtures.h"
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Tests/TestEntry.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Tests::AlignedFixtures;
using Mode = Services::Autoborder::PlacementMode;

struct StackTestEnv {
  Services::ClientDataService cd;
  BrushRegistry reg;
  CarpetBrush *red = nullptr;
  CarpetBrush *blue = nullptr;
  CarpetBrush *green = nullptr;
  CarpetBrush *bigTableVert = nullptr;

  StackTestEnv() {
    std::vector<ItemDefinition> defs = {
        makeDef(100, ItemGroup::Ground), makeDef(9500),
    };
    for (uint16_t id = 4394; id <= 4402; ++id) defs.push_back(makeDef(id));
    for (uint16_t id = 5569; id <= 5586; ++id)
      defs.push_back(makeDef(id, ItemGroup::None, true, 1));
    for (uint16_t id = 1608; id <= 1613; ++id)
      defs.push_back(makeDef(id, ItemGroup::None, true, 2));
    for (uint16_t id = 1000; id <= 1006; ++id)
      defs.push_back(makeDefFlags(
          id, ItemGroup::None,
          ItemFlag::AlwaysOnBottom | ItemFlag::Unpassable |
              ItemFlag::BlockMissiles,
          2));
    cd.getMutableItemDefinitionStore().setItems(std::move(defs));
    reg.setClientDataService(&cd);

    auto r = make1098CarpetBrush(reg, "red carpet", 4394);
    red = r.get(); reg.addBrush(std::move(r));
    auto b = make1098CarpetBrush(reg, "blue carpet", 5569);
    blue = b.get(); reg.addBrush(std::move(b));
    auto g = make1098CarpetBrush(reg, "green carpet", 5578);
    green = g.get(); reg.addBrush(std::move(g));

    auto vt = std::make_unique<CarpetBrush>("big brown table, vertical", 1611, reg);
    vt->addAlignedItem(EdgeType::CSE, 1608, 10);
    vt->addAlignedItem(EdgeType::CSW, 1609, 10);
    vt->addAlignedItem(EdgeType::E, 1610, 10);
    vt->addAlignedItem(EdgeType::W, 1611, 10);
    vt->addAlignedItem(EdgeType::CNE, 1612, 10);
    vt->addAlignedItem(EdgeType::CNW, 1613, 10);
    vt->addAlignedItem(EdgeType::Center, 1611, 10);
    bigTableVert = vt.get(); reg.addBrush(std::move(vt));
  }
};

std::map<Position, uint16_t> expectedRed3x3(int32_t ox, int32_t oy) {
  return {{{ox, oy, 7}, 4394},       {{ox + 1, oy, 7}, 4395},
          {{ox + 2, oy, 7}, 4396},   {{ox, oy + 1, 7}, 4397},
          {{ox + 1, oy + 1, 7}, 4398}, {{ox + 2, oy + 1, 7}, 4399},
          {{ox, oy + 2, 7}, 4400},   {{ox + 1, oy + 2, 7}, 4401},
          {{ox + 2, oy + 2, 7}, 4402}};
}

void requireMapIds(const ChunkedMap &map,
                   const std::map<Position, uint16_t> &expected,
                   std::optional<Position> skipPos, const char *msg) {
  for (const auto &[pos, expId] : expected) {
    if (skipPos && pos == *skipPos) continue;
    require(tileItemIds(map.getTile(pos)) == std::vector<uint16_t>{expId}, msg);
  }
}

void initCtrl(BrushController &ctrl, ChunkedMap &map,
              History::HistoryManager &hist, StackTestEnv &env,
              Services::BrushSettingsService &settings, IBrush *brush) {
  ctrl.initialize(&map, &hist, &env.cd);
  ctrl.setBrushRegistry(&env.reg);
  ctrl.setBrushSettingsService(&settings);
  ::TestHarness::setTestBrush(ctrl, brush);
}

void testIsEffectiveStackModeAndDefaultOnStacking(StackTestEnv &env) {
  Services::BrushSettingsService probe;
  require(probe.getCarpetStackMode(), "carpetStackMode must default to true");
  require(!CarpetBrush::isEffectiveStackMode({.modifiers = 0, .brushSettings = nullptr}) &&
              CarpetBrush::isEffectiveStackMode({.modifiers = Modifiers::Alt, .brushSettings = nullptr}) &&
              CarpetBrush::isEffectiveStackMode({.modifiers = 0, .brushSettings = &probe}) &&
              !CarpetBrush::isEffectiveStackMode({.modifiers = Modifiers::Alt, .brushSettings = &probe}),
          "isEffectiveStackMode Alt inversion mismatch for null/ON");
  probe.setCarpetStackMode(false);
  require(!CarpetBrush::isEffectiveStackMode({.modifiers = 0, .brushSettings = &probe}) &&
              CarpetBrush::isEffectiveStackMode({.modifiers = Modifiers::Alt, .brushSettings = &probe}),
          "isEffectiveStackMode Alt inversion mismatch for OFF");

  ChunkedMap map = makeGroundMap(&env.cd, 100);
  Services::BrushSettingsService settings;
  settings.setAutoBorder(true);
  Services::Autoborder::AutoborderEngine engine;
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               make3x3Positions(0, 0));
  requireMapIds(map, expectedRed3x3(0, 0), std::nullopt, "Stroke 1 3x3 mismatch");

  settings.setStandardSize(1);
  Services::Preview::AutoborderBrushPreviewProvider prev(
      env.red, &settings, &map, &env.reg, &env.cd);
  prev.updateCursorPosition({3, 3, 7});
  const auto pred = captureAbsPreview(prev, {3, 3, 7});
  require(pred.size() == 9u &&
              pred.at({2, 2, 7}) == std::vector<uint32_t>{100u, 4402u, 4394u},
          "Stack 3x3 preview must stack CSE over CNW on overlap");
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               make3x3Positions(2, 2));
  requirePreviewEqLive(map, pred, "Stack 3x3 preview must match commit");
  require(tileItemIds(map.getTile({2, 2, 7})) == std::vector<uint16_t>{4402, 4394},
          "Overlap must hold [CNW 4402, CSE 4394]");
  requireMapIds(map, expectedRed3x3(0, 0), Position{2, 2, 7}, "Stroke 1 untouched");
  requireMapIds(map, expectedRed3x3(2, 2), Position{2, 2, 7}, "Stroke 2 independent");

  settings.setStandardSize(0);
  const Position pOrd{12, 12, 7}, pTog{15, 12, 7};
  auto chair = makeTyped(env.cd, 9500); chair->setActionId(4242);
  map.getTile(pOrd)->addItem(std::move(chair));
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.green, Mode::Draw, {pOrd});
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.blue, Mode::Draw, {pOrd});
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.bigTableVert, Mode::Draw, {pOrd});
  require(tileItemIds(map.getTile(pOrd)) == std::vector<uint16_t>{5582, 5573, 1611, 9500} &&
              map.getTile(pOrd)->getItem(3)->getActionId() == 4242,
          "Stacked carpets must preserve [green, blue, order-2 table, furniture]");

  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.green, Mode::Draw, {pTog});
  settings.setCarpetStackMode(false);
  Services::Preview::AutoborderBrushPreviewProvider togPrev(
      env.blue, &settings, &map, &env.reg, &env.cd);
  togPrev.updateCursorPosition(pTog);
  require(captureAbsPreview(togPrev, pTog).at(pTog) == std::vector<uint32_t>{100u, 5573u},
          "carpetStackMode=false preview must replace");
  settings.setCarpetStackMode(true);
  require(captureAbsPreview(togPrev, pTog).at(pTog) == std::vector<uint32_t>{100u, 5582u, 5573u},
          "Toggling carpetStackMode=true must invalidate preview and stack");
}

void testStackModeFreehandShiftAndSmartAutoFeatherDrag(StackTestEnv &env) {
  ChunkedMap map = makeGroundMap(&env.cd, 100);
  History::HistoryManager hist;
  Services::BrushSettingsService settings;
  settings.setStandardSize(0); settings.setAutoBorder(true);
  settings.setBrushShape(Services::BrushShape::Square);
  BrushController ctrl;
  initCtrl(ctrl, map, hist, env, settings, env.bigTableVert);

  auto checkTable2x4 = [&](int32_t ox, const char *msg) {
    for (const auto &[pos, id] : std::array<std::pair<Position, uint16_t>, 8>{{
             {{ox, 0, 7}, 1608}, {{ox + 1, 0, 7}, 1609}, {{ox, 1, 7}, 1610},
             {{ox + 1, 1, 7}, 1611}, {{ox, 2, 7}, 1610}, {{ox + 1, 2, 7}, 1611},
             {{ox, 3, 7}, 1612}, {{ox + 1, 3, 7}, 1613}}}) {
      require(tileItemIds(map.getTile(pos)) == std::vector<uint16_t>{id}, msg);
    }
  };
  for (int32_t ox : {0, 2}) {
    ctrl.beginStroke(0, false);
    for (const Position &p : std::array<Position, 8>{{
             {ox, 0, 7}, {ox, 1, 7}, {ox, 2, 7}, {ox, 3, 7},
             {ox + 1, 3, 7}, {ox + 1, 2, 7}, {ox + 1, 1, 7}, {ox + 1, 0, 7}}})
      ctrl.continueStroke(p);
    require(ctrl.endStroke(), "2x4 big brown table drag must commit");
  }
  checkTable2x4(0, "Stroke 1 untouched"); checkTable2x4(2, "Stroke 2 independent");
  require(!hist.undo(&map, &env.cd.getItemDefinitionStore()).empty() &&
              tileItemIds(map.getTile({2, 0, 7})).empty() &&
              !hist.redo(&map, &env.cd.getItemDefinitionStore()).empty(),
          "Undo/redo touching 2x4 stack drag failed");
  checkTable2x4(2, "Redo must restore Stroke 2");

  Services::Autoborder::AutoborderEngine engine;
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               make3x3Positions(10, 10));
  ::TestHarness::setTestBrush(ctrl, env.red);
  ctrl.beginStroke(0, false);
  for (Position p : {Position{12, 12, 7}, Position{13, 12, 7},
                     Position{13, 13, 7}, Position{12, 13, 7}})
    ctrl.continueStroke(p);
  require(ctrl.endStroke() &&
              tileItemIds(map.getTile({12, 12, 7})) == std::vector<uint16_t>{4402, 4394} &&
              tileItemIds(map.getTile({11, 12, 7})) == std::vector<uint16_t>{4401} &&
              !hist.undo(&map, &env.cd.getItemDefinitionStore()).empty() &&
              tileItemIds(map.getTile({12, 12, 7})) == std::vector<uint16_t>{4402},
          "Freehand stack drag + undo failed");

  ctrl.beginStroke(Modifiers::Shift, false);
  ctrl.continueStroke({12, 12, 7}); ctrl.continueStroke({14, 14, 7});
  require(ctrl.endStroke(false) &&
              tileItemIds(map.getTile({12, 12, 7})) == std::vector<uint16_t>{4402, 4394},
          "Shift-drag stack overlap failed");
  requireMapIds(map, expectedRed3x3(10, 10), Position{12, 12, 7}, "Shift-drag base intact");
  require(!hist.undo(&map, &env.cd.getItemDefinitionStore()).empty(), "Reset");

  // SmartAutoFeather drag preserves stackScope
  settings.setExactBrushSize(true); settings.setBrushSizeAxes(3, 3);
  settings.updateExperimentalAutoborder([](auto &exp) {
    exp.setEdgeFeatheringEnabled(true); exp.edge_feathering_strength = 0.25f;
  });
  ctrl.beginStroke(0, false);
  ctrl.continueStroke({13, 13, 7}); ctrl.continueStroke({14, 13, 7});
  require(ctrl.endStroke(), "SmartAutoFeather stack drag must commit");
  requireMapIds(map, expectedRed3x3(10, 10), Position{12, 12, 7},
                "SmartAutoFeather stack drag must leave base exterior untouched");
  if (const auto *ov = map.getTile({12, 12, 7}); ov && ov->getItemCount() > 1)
    require(ov->getItem(0)->getServerId() == 4402, "Base CNW preserved underneath");
  require(map.getTile({13, 13, 7})->getItemCount() == 1 &&
              !hist.undo(&map, &env.cd.getItemDefinitionStore()).empty() &&
              tileItemIds(map.getTile({13, 13, 7})).empty(),
          "SmartAutoFeather stack drag paint + undo failed");
}

void testDefaultOnAltMergeReplaceSingleClickAndAutoBorderOff(StackTestEnv &env) {
  Services::Autoborder::AutoborderEngine engine;
  Services::BrushSettingsService settings;
  require(settings.getCarpetStackMode(), "Default carpetStackMode must be ON");

  ChunkedMap map = makeGroundMap(&env.cd, 100);
  settings.setStandardSize(1); settings.setAutoBorder(true);
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               make3x3Positions(0, 0));
  Services::Preview::AutoborderBrushPreviewProvider prev(
      env.red, &settings, &map, &env.reg, &env.cd);
  prev.updateCursorPosition({3, 1, 7}); prev.updateModifiers(Modifiers::Alt);
  const auto predMerge = captureAbsPreview(prev, {3, 1, 7});
  require(predMerge.at({2, 0, 7}) == std::vector<uint32_t>{100u, 4395u} &&
              predMerge.at({2, 1, 7}) == std::vector<uint32_t>{100u, 4398u} &&
              predMerge.at({2, 2, 7}) == std::vector<uint32_t>{100u, 4401u},
          "Default-ON Alt merge preview mismatch");
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               make3x3Positions(2, 0), Modifiers::Alt);
  requirePreviewEqLive(map, predMerge, "Default-ON Alt merge preview==commit");

  ChunkedMap dMap = makeGroundMap(&env.cd, 100);
  History::HistoryManager hist;
  settings.setStandardSize(0); settings.setBrushShape(Services::BrushShape::Square);
  applyPlanned(engine, dMap, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               make3x3Positions(0, 0));
  BrushController ctrl;
  initCtrl(ctrl, dMap, hist, env, settings, env.red);

  ctrl.beginStroke(Modifiers::Alt, false);
  for (Position p : {Position{3, 0, 7}, Position{3, 1, 7},
                     Position{3, 2, 7}, Position{2, 2, 7}})
    ctrl.continueStroke(p);
  require(ctrl.endStroke() &&
              tileItemIds(dMap.getTile({2, 1, 7})) == std::vector<uint16_t>{4398} &&
              !hist.undo(&dMap, &env.cd.getItemDefinitionStore()).empty() &&
              tileItemIds(dMap.getTile({2, 2, 7})) == std::vector<uint16_t>{4402},
          "Default-ON Alt freehand drag + undo failed");

  ctrl.beginStroke(Modifiers::Shift | Modifiers::Alt, false);
  ctrl.continueStroke({2, 2, 7}); ctrl.continueStroke({4, 4, 7});
  require(ctrl.endStroke(false) &&
              tileItemIds(dMap.getTile({2, 2, 7})) == std::vector<uint16_t>{4398} &&
              !hist.undo(&dMap, &env.cd.getItemDefinitionStore()).empty(),
          "Default-ON Shift+Alt merge failed");

  Services::Preview::AutoborderBrushPreviewProvider bluePrev(
      env.blue, &settings, &dMap, &env.reg, &env.cd);
  bluePrev.updateCursorPosition({2, 2, 7}); bluePrev.updateModifiers(Modifiers::Alt);
  const auto predBlue = captureAbsPreview(bluePrev, {2, 2, 7});
  ::TestHarness::setTestBrush(ctrl, env.blue);
  require(ctrl.applyBrush({2, 2, 7}, Modifiers::Alt), "applyBrush(pos, Alt) failed");
  requirePreviewEqLive(dMap, predBlue, "Default-ON Alt blue replace preview==commit");
  require(tileItemIds(dMap.getTile({2, 2, 7})) == std::vector<uint16_t>{5573} &&
              tileItemIds(dMap.getTile({1, 2, 7})) == std::vector<uint16_t>{4402} &&
              !hist.undo(&dMap, &env.cd.getItemDefinitionStore()).empty() &&
              tileItemIds(dMap.getTile({2, 2, 7})) == std::vector<uint16_t>{4402},
          "Default-ON applyBrush(Alt) replace + undo failed");

  settings.setAutoBorder(false);
  Services::Preview::AutoborderBrushPreviewProvider directPrev(
      env.blue, &settings, &dMap, &env.reg, &env.cd);
  directPrev.updateCursorPosition({2, 2, 7}); directPrev.updateModifiers(Modifiers::Alt);
  const auto predDirect = captureAbsPreview(directPrev, {2, 2, 7});
  require(predDirect.size() == 1u &&
              predDirect.at({2, 2, 7}) == std::vector<uint32_t>{100u, 5573u} &&
              ctrl.applyBrush({2, 2, 7}, Modifiers::Alt),
          "AutoBorder=OFF + Alt (base ON) draw + preview failed");
  requirePreviewEqLive(dMap, predDirect, "AutoBorder=OFF + Alt (base ON) parity");
  require(tileItemIds(dMap.getTile({1, 2, 7})) == std::vector<uint16_t>{4401},
          "AutoBorder=OFF + Alt must not rebuild neighbors");
}

void testStackModeOffDefaultAndAltStack(StackTestEnv &env) {
  Services::Autoborder::AutoborderEngine engine;
  Services::BrushSettingsService settings;
  settings.setStandardSize(0); settings.setAutoBorder(true);
  settings.setCarpetStackMode(false);

  ChunkedMap map = makeGroundMap(&env.cd, 100);
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               make3x3Positions(0, 0));
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               {{3, 0, 7}, {3, 1, 7}, {3, 2, 7}});
  applyPlanned(engine, map, env.reg, &env.cd, &settings, env.blue, Mode::Draw,
               {{0, 0, 7}});
  require(tileItemIds(map.getTile({2, 1, 7})) == std::vector<uint16_t>{4398} &&
              tileItemIds(map.getTile({0, 0, 7})) == std::vector<uint16_t>{5573},
          "OFF plain merge/replace failed");

  ChunkedMap sMap = makeGroundMap(&env.cd, 100);
  applyPlanned(engine, sMap, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               make3x3Positions(0, 0));
  settings.setStandardSize(1);
  Services::Preview::AutoborderBrushPreviewProvider prev(
      env.red, &settings, &sMap, &env.reg, &env.cd);
  prev.updateCursorPosition({3, 3, 7}); prev.updateModifiers(Modifiers::Alt);
  const auto pred = captureAbsPreview(prev, {3, 3, 7});
  require(pred.size() == 9u &&
              pred.at({2, 2, 7}) == std::vector<uint32_t>{100u, 4402u, 4394u},
          "OFF Alt 3x3 preview mismatch");
  applyPlanned(engine, sMap, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               make3x3Positions(2, 2), Modifiers::Alt);
  requirePreviewEqLive(sMap, pred, "OFF Alt 3x3 preview==commit");
  requireMapIds(sMap, expectedRed3x3(0, 0), Position{2, 2, 7}, "OFF Alt base intact");

  ChunkedMap dMap = makeGroundMap(&env.cd, 100);
  History::HistoryManager hist;
  settings.setStandardSize(0); settings.setBrushShape(Services::BrushShape::Square);
  applyPlanned(engine, dMap, env.reg, &env.cd, &settings, env.red, Mode::Draw,
               make3x3Positions(0, 0));
  BrushController ctrl;
  initCtrl(ctrl, dMap, hist, env, settings, env.red);

  ctrl.beginStroke(Modifiers::Alt, false);
  for (Position p : {Position{2, 2, 7}, Position{3, 2, 7},
                     Position{3, 3, 7}, Position{2, 3, 7}})
    ctrl.continueStroke(p);
  require(ctrl.endStroke() &&
              tileItemIds(dMap.getTile({2, 2, 7})) == std::vector<uint16_t>{4402, 4394} &&
              !hist.undo(&dMap, &env.cd.getItemDefinitionStore()).empty() &&
              tileItemIds(dMap.getTile({2, 2, 7})) == std::vector<uint16_t>{4402},
          "OFF Alt freehand drag + undo failed");

  ctrl.beginStroke(Modifiers::Shift | Modifiers::Alt, false);
  ctrl.continueStroke({2, 2, 7}); ctrl.continueStroke({4, 4, 7});
  require(ctrl.endStroke(false) &&
              tileItemIds(dMap.getTile({2, 2, 7})) == std::vector<uint16_t>{4402, 4394} &&
              !hist.undo(&dMap, &env.cd.getItemDefinitionStore()).empty(),
          "OFF Shift+Alt stack failed");

  ::TestHarness::setTestBrush(ctrl, env.blue);
  require(ctrl.applyBrush({2, 2, 7}, Modifiers::Alt) &&
              tileItemIds(dMap.getTile({2, 2, 7})) == std::vector<uint16_t>{5573, 4402} &&
              !hist.undo(&dMap, &env.cd.getItemDefinitionStore()).empty() &&
              tileItemIds(dMap.getTile({2, 2, 7})) == std::vector<uint16_t>{4402},
          "OFF applyBrush(pos, Alt) stack + undo failed");

  settings.setAutoBorder(false);
  Services::Preview::AutoborderBrushPreviewProvider directPrev(
      env.blue, &settings, &dMap, &env.reg, &env.cd);
  directPrev.updateCursorPosition({2, 2, 7}); directPrev.updateModifiers(Modifiers::Alt);
  const auto predDirect = captureAbsPreview(directPrev, {2, 2, 7});
  require(predDirect.size() == 1u &&
              predDirect.at({2, 2, 7}) == std::vector<uint32_t>{100u, 5573u, 4402u} &&
              ctrl.applyBrush({2, 2, 7}, Modifiers::Alt),
          "AutoBorder=OFF + Alt (base OFF) draw + preview failed");
  requirePreviewEqLive(dMap, predDirect, "AutoBorder=OFF + Alt (base OFF) parity");
}

void testEraseNonInversionAndAnyBrushTopmostPeel(StackTestEnv &env) {
  Services::Autoborder::AutoborderEngine engine;
  Services::BrushSettingsService settings;
  settings.setStandardSize(0); settings.setAutoBorder(true);
  settings.setCarpetBrushEraseLike(false);

  for (const bool baseStack : {true, false}) {
    settings.setCarpetStackMode(baseStack);
    ChunkedMap map = makeGroundMap(&env.cd, 100);
    History::HistoryManager hist;
    BrushController ctrl;
    initCtrl(ctrl, map, hist, env, settings, env.red);

    const Position pEng{4, 4, 7}, pUndraw{6, 4, 7}, pCtrl{8, 4, 7};
    for (Position p : {pEng, pUndraw, pCtrl}) {
      map.getTile(p)->addItemDirect(makeTyped(env.cd, 5582, env.reg.getBrushId(env.green)));
      map.getTile(p)->addItemDirect(makeTyped(env.cd, 5573, env.reg.getBrushId(env.blue)));
    }
    const std::vector<uint32_t> expPrev =
        baseStack ? std::vector<uint32_t>{100u, 5582u} : std::vector<uint32_t>{100u};
    const std::vector<uint16_t> expLive =
        baseStack ? std::vector<uint16_t>{5582} : std::vector<uint16_t>{};

    Services::Preview::AutoborderBrushPreviewProvider ePrev(
        env.red, &settings, &map, &env.reg, &env.cd);
    ePrev.updateCursorPosition(pEng);
    ePrev.updateModifiers(Modifiers::Ctrl | Modifiers::Alt);
    ePrev.prepare();
    const auto *pt = findPreviewRel(ePrev.getTiles(), {0, 0, 0});
    require(pt && pt->is_erase_preview &&
                captureAbsPreview(ePrev, pEng).at(pEng) == expPrev,
            "Ctrl|Alt preview must not invert stackMode");

    applyPlanned(engine, map, env.reg, &env.cd, &settings, env.red, Mode::Erase,
                 {pEng}, Modifiers::Ctrl | Modifiers::Alt);
    require(tileItemIds(map.getTile(pEng)) == expLive,
            "AutoborderEngine Ctrl|Alt erase must not invert stackMode");

    DrawContext altCtx{.modifiers = Modifiers::Alt, .brushSettings = &settings,
                       .clientData = &env.cd, .brushRegistry = &env.reg,
                       .ownerBrushId = env.reg.getBrushId(env.red)};
    env.red->undraw(map, map.getTile(pUndraw), altCtx);
    require(tileItemIds(map.getTile(pUndraw)) == expLive,
            "Direct CarpetBrush::undraw(Alt) must not invert stackMode");

    require(ctrl.eraseBrush(pCtrl, Modifiers::Ctrl | Modifiers::Alt) &&
                tileItemIds(map.getTile(pCtrl)) == expLive,
            "BrushController::eraseBrush(Ctrl|Alt) must not invert stackMode");
  }
}

void testRebuildAroundGuardAndProtectWallsNoReroll(StackTestEnv &env) {
  Services::Autoborder::AutoborderEngine engine;
  Services::BrushSettingsService settings;
  settings.setStandardSize(0); settings.setAutoBorder(true);
  settings.setCarpetStackMode(true);

  ChunkedMap sMap = makeGroundMap(&env.cd, 100);
  auto *st = sMap.getTile({10, 10, 7});
  st->addItemDirect(makeTyped(env.cd, 4402, env.reg.getBrushId(env.red)));
  st->addItemDirect(makeTyped(env.cd, 4394, env.reg.getBrushId(env.red)));
  DrawContext stackCtx{.brushSettings = &settings, .clientData = &env.cd,
                       .brushRegistry = &env.reg,
                       .ownerBrushId = env.reg.getBrushId(env.red)};
  env.red->rebuildAround(sMap, {10, 10, 7}, &stackCtx);
  require(tileItemIds(st) == std::vector<uint16_t>{4402, 4394},
          "rebuildAround with stackMode=true must not collapse stacked carpets");

  BrushRegistry mReg; mReg.setClientDataService(&env.cd);
  auto wPtr = std::make_unique<WallBrush>("pw_wall", 1000, mReg);
  registerBasicWall(*wPtr, 1000);
  auto *pwWall = wPtr.get(); mReg.addBrush(std::move(wPtr));
  auto mPtr = std::make_unique<CarpetBrush>("multi_pw_carpet", 4398, mReg);
  mPtr->addAlignedItem(EdgeType::Center, 4398, 10);
  mPtr->addAlignedItem(EdgeType::Center, 4395, 10);
  mPtr->addAlignedItem(EdgeType::Center, 4397, 10);
  auto *multi = mPtr.get(); mReg.addBrush(std::move(mPtr));

  ChunkedMap map = makeGroundMap(&env.cd, 100);
  for (int32_t y = 4; y <= 10; ++y)
    map.getTile({8, y, 7})->addItemDirect(makeTyped(env.cd, 1002, mReg.getBrushId(pwWall)));
  settings.setProtectWalls(true);

  const Position p0{5, 6, 7}, p2{10, 6, 7};
  map.getTile(p0)->addItemDirect(makeTyped(env.cd, 4395, mReg.getBrushId(multi)));
  Services::Autoborder::PlacementIntent intent;
  intent.brush = multi; intent.mode = Mode::Draw; intent.positions = {p2};
  intent.stackScope = {p0, p2}; intent.anchorPos = p2;
  intent.skipStructureFilter = true; intent.seed = 999u;
  intent.context = {.protectWalls = true, .brushSettings = &settings,
                    .clientData = &env.cd, .brushRegistry = &mReg,
                    .ownerBrushId = mReg.getBrushId(multi)};
  Services::Autoborder::AutoborderScratch scratch;
  Services::Autoborder::TileDiffList diffs;
  engine.planInto(map, intent, scratch, diffs, false);
  require(diffs.size() == 1u && diffs[0].position == p2,
          "stackMode+protectWalls must not emit diff for untouched earlier tile p0");
  Services::Autoborder::applyTileDiffs(map, std::move(diffs));
  require(tileItemIds(map.getTile(p0)) == std::vector<uint16_t>{4395},
          "Untouched earlier stroke tile p0 must not reroll");

  settings.setStandardSize(1);
  History::HistoryManager hist; BrushController ctrl;
  ctrl.initialize(&map, &hist, &env.cd); ctrl.setBrushRegistry(&mReg);
  ctrl.setBrushSettingsService(&settings); ::TestHarness::setTestBrush(ctrl, multi);
  require(ctrl.applyBrush({7, 6, 7}) &&
              tileItemIds(map.getTile({8, 6, 7})) == std::vector<uint16_t>{1002},
          "protectWalls must block painting onto wall barrier tile");
}

} // namespace

TME_TEST_MAIN(CarpetStackAndAltModeTests) {
  try {
    StackTestEnv env;
    testIsEffectiveStackModeAndDefaultOnStacking(env);
    testStackModeFreehandShiftAndSmartAutoFeatherDrag(env);
    testDefaultOnAltMergeReplaceSingleClickAndAutoBorderOff(env);
    testStackModeOffDefaultAndAltStack(env);
    testEraseNonInversionAndAnyBrushTopmostPeel(env);
    testRebuildAroundGuardAndProtectWallsNoReroll(env);
    std::cout << "CarpetStackAndAltModeTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CarpetStackAndAltModeTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
