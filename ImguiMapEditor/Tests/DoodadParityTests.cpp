#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoodadPlacementPlanner.h"
#include "Brushes/Types/DoodadRedoBorderPlanner.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Brushes/Xml/BrushXmlCommon.h"
#include "Brushes/Xml/DoodadXmlHelper.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/HotkeyRegistry.h"
#include "Domain/ItemFactory.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/DoodadBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include "Tests/TestEntry.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <vector>
#include <pugixml.hpp>
#include <stdexcept>
#include <string>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;

void require(bool condition, const std::string &msg) {
  if (!condition) throw std::runtime_error(msg);
}

void addType(std::vector<Domain::ItemType> &items, uint16_t id,
             Domain::ItemGroup group,
             Domain::ItemFlag flags = Domain::ItemFlag::None,
             uint8_t topOrder = 0) {
  Domain::ItemType t;
  t.server_id = t.client_id = id;
  t.group = group;
  t.flags = flags;
  t.always_on_top_order = topOrder;
  items.push_back(std::move(t));
}

std::unique_ptr<Domain::Item> makeItem(uint16_t id,
                                       const Services::ClientDataService &cd,
                                       BrushId owner = InvalidBrushId) {
  auto item = std::make_unique<Domain::Item>(id);
  item->setType(cd.getItemTypeByServerId(id));
  if (owner != InvalidBrushId) item->setOwnerBrushId(owner);
  return item;
}

DoodadBrush *makeSingleDoodad(BrushRegistry &reg, const std::string &name,
                              uint16_t itemId, bool draggable = false,
                              bool redo = false, bool onBlocking = true,
                              bool onDup = false) {
  auto ptr = std::make_unique<DoodadBrush>(name, itemId, reg, draggable);
  ptr->setRedoBorders(redo);
  ptr->setOnBlocking(onBlocking);
  ptr->setOnDuplicate(onDup);
  DoodadAlternative alt;
  alt.addSingleItem({.itemId = itemId, .chance = 10});
  ptr->addAlternative(std::move(alt));
  auto *raw = ptr.get();
  reg.addBrush(std::move(ptr));
  return raw;
}

bool tileHasItem(const Domain::Tile *tile, uint16_t id) {
  if (!tile) return false;
  if (tile->getGround() && tile->getGround()->getServerId() == id) return true;
  for (const auto &it : tile->getItems()) {
    if (it && it->getServerId() == id) return true;
  }
  return false;
}

void testRebuildUafRegressionAndGroundPrune() {
  Services::ClientDataService cd;
  std::vector<Domain::ItemType> items;
  addType(items, 100, Domain::ItemGroup::Ground);
  addType(items, 101, Domain::ItemGroup::Ground);
  addType(items, 150, Domain::ItemGroup::None);
  const auto kWallFlags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles;
  addType(items, 200, Domain::ItemGroup::None, kWallFlags, 2);
  addType(items, 250, Domain::ItemGroup::None, kWallFlags, 2);
  cd.setItems(std::move(items));

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto gA = std::make_unique<GroundBrush>("grass", 100, reg);
  gA->setZOrder(10);
  gA->addGroundItem(100, 10);
  BorderBlock outerToVoid;
  outerToVoid.addItem(EdgeType::E, 150, 1);
  gA->addBorderRule({.block = std::move(outerToVoid), .outer = true, .targetNone = true});
  auto *gAPtr = gA.get();
  reg.addBrush(std::move(gA));

  auto gB = std::make_unique<GroundBrush>("dirt", 101, reg);
  gB->setZOrder(5);
  gB->addGroundItem(101, 10);
  reg.addBrush(std::move(gB));

  auto wBrush = std::make_unique<WallBrush>("stone_wall", 200, reg);
  wBrush->addWallItem(WallAlign::Horizontal, 200, 10);
  auto *wPtr = wBrush.get();
  reg.addBrush(std::move(wBrush));

  auto deco = std::make_unique<WallDecorationBrush>("deco", 250, reg);
  deco->addWallItem(WallAlign::Vertical, 250, 10);
  auto *decoPtr = deco.get();
  reg.addBrush(std::move(deco));

  auto *dGround = makeSingleDoodad(reg, "d_ground", 101, false, true, true, false);

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  auto *tile = map.getOrCreateTile({10, 10, 7});
  tile->addItem(makeItem(150, cd, reg.getBrushId(gAPtr)));
  tile->addItem(makeItem(200, cd, reg.getBrushId(wPtr)));
  tile->addItem(makeItem(250, cd, reg.getBrushId(decoPtr)));

  Services::BrushSettingsService settings;
  settings.setStandardSize(0);
  settings.setAutoBorder(true);
  const uint32_t revBefore = map.getRevision();
  DrawContext ctx{.brushSettings = &settings, .clientData = &cd, .brushRegistry = &reg,
                  .ownerBrushId = reg.getBrushId(dGround)};
  dGround->applyPlacementPlan(
      map, {9, 10, 7}, dGround->buildPlacementPlan({9, 10, 7}, &settings, 0, &map, false, 1u), ctx);
  require(map.getRevision() > revBefore, "applyPlacementPlan must call map.markChanged()");

  const Domain::Position gp{12, 12, 7};
  auto *gTile = map.getOrCreateTile(gp);
  gTile->setGround(makeItem(101, cd, reg.getBrushId(dGround)));
  gTile->addFlag(Domain::TileFlag::NoPvp);
  const auto ePlan = dGround->buildErasePlan(gp, &settings, 0, &map, false, 1u, {});
  require(dGround->applyErasePlan(map, ePlan, {}, true), "ground doodad erase failed");
  require(map.getTile(gp) == nullptr, "empty tile after ground doodad erase must be pruned");
}

void testWallArchwayAndNonWallForcePlace() {
  Services::ClientDataService cd;
  std::vector<Domain::ItemType> items;
  addType(items, 1205, Domain::ItemGroup::None, Domain::ItemFlag::None, 3);
  addType(items, 1206, Domain::ItemGroup::None, Domain::ItemFlag::None, 3);
  addType(items, 7605, Domain::ItemGroup::None,
          Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles, 2);
  cd.setItems(std::move(items));

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto brickWall = std::make_unique<WallBrush>("brick_wall", 1205, reg);
  brickWall->addWallItem(WallAlign::Horizontal, 1205, 10);
  brickWall->addWallItem(WallAlign::EastEnd, 1206, 10);
  auto *wallPtr = brickWall.get();
  reg.addBrush(std::move(brickWall));

  auto *arch = makeSingleDoodad(reg, "brick wall arch", 1206, false, true, true, false);
  Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const Domain::Position pos{8, 8, 7};
  auto *tile = map.getOrCreateTile(pos);
  tile->addItem(makeItem(1205, cd, reg.getBrushId(wallPtr)));

  Services::BrushSettingsService settings;
  settings.setStandardSize(0);
  settings.setAutoBorder(false);
  DrawContext archCtx{.brushSettings = &settings, .clientData = &cd, .brushRegistry = &reg,
                      .ownerBrushId = reg.getBrushId(arch)};
  arch->applyPlacementPlan(map, pos, arch->buildPlacementPlan(pos, &settings, 0, &map, false, 1u), archCtx);
  require(!tileHasItem(tile, 1205) && tileHasItem(tile, 1206),
          "passable WallBrush archway must replace old wall from same WallBrush");

  auto *tent = makeSingleDoodad(reg, "striped tent", 7605, false, false, true, true);
  const Domain::Position tPos{10, 8, 7};
  auto *tTile = map.getOrCreateTile(tPos);
  tTile->addItem(makeItem(7605, cd));
  DrawContext tCtx{.forcePlace = true, .brushSettings = &settings, .clientData = &cd,
                   .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(tent)};
  tent->applyPlacementPlan(map, tPos, tent->buildPlacementPlan(tPos, &settings, 0, &map, true, 1u), tCtx);
  require(tTile->getItemCount() == 2,
          "forcePlace non-wall doodad must NOT delete existing identical non-wall item");
}

void testFullFootprintEraseVoidCenterUniqueAndOwnerProtection() {
  Services::ClientDataService cd;
  std::vector<Domain::ItemType> items;
  addType(items, 100, Domain::ItemGroup::Ground);
  addType(items, 150, Domain::ItemGroup::None);
  addType(items, 300, Domain::ItemGroup::None);
  cd.setItems(std::move(items));

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto gb = std::make_unique<GroundBrush>("grass", 100, reg);
  gb->setZOrder(10);
  gb->addGroundItem(100, 10);
  BorderBlock innerToVoid;
  innerToVoid.addItem(EdgeType::E, 150, 1);
  gb->addBorderRule({.block = std::move(innerToVoid), .outer = false, .targetNone = true});
  auto *gbPtr = gb.get();
  reg.addBrush(std::move(gb));

  auto *dPtr = makeSingleDoodad(reg, "tuft", 300, false, false, true, false);
  dPtr->setThicknessRatio(0, 0);
  auto *gdPtr = makeSingleDoodad(reg, "ground_doodad", 100, false, true, false, false);

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  Domain::History::HistoryManager history;
  Services::BrushSettingsService settings;
  settings.setExactBrushSize(true);
  settings.setBrushSizeAxes(5, 5);
  settings.setAutoBorder(true);
  require(settings.getDoodadBrushEraseLike(),
          "doodadBrushEraseLike must default to true");
  settings.setDoodadBrushEraseLike(false);
  settings.setEraserLeaveUniqueItems(true);

  BrushController ctrl;
  ctrl.initialize(&map, &history, &cd);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);

  for (int dy = -2; dy <= 2; ++dy) {
    for (int dx = -2; dx <= 2; ++dx) {
      if (dx == 0 && dy == 0) continue;
      map.getOrCreateTile({10 + dx, 10 + dy, 7})->addItem(makeItem(300, cd, reg.getBrushId(dPtr)));
    }
  }
  ::TestHarness::setTestBrush(ctrl, dPtr);
  require(ctrl.eraseBrush({10, 10, 7}, Modifiers::Ctrl),
          "eraseBrush on void center for DoodadLike must erase surrounding footprint");
  for (int dy = -2; dy <= 2; ++dy) {
    for (int dx = -2; dx <= 2; ++dx) {
      require(!tileHasItem(map.getTile({10 + dx, 10 + dy, 7}), 300),
              "full-footprint erase missed a tile in 5x5 brush");
    }
  }

  settings.setStandardSize(0);
  const Domain::Position uPos{20, 20, 7};
  auto uniqueGround = makeItem(100, cd, reg.getBrushId(gdPtr));
  uniqueGround->setActionId(1234);
  map.getOrCreateTile(uPos)->setGround(std::move(uniqueGround));
  require(!ctrl.eraseBrush(uPos, Modifiers::Ctrl) && map.getTile(uPos)->hasGround(),
          "ERASER_LEAVE_UNIQUE must protect ground tile with ActionID");

  const Domain::Position gPos{21, 20, 7};
  map.getOrCreateTile(gPos)->setGround(makeItem(100, cd, reg.getBrushId(gbPtr)));
  require(!ctrl.eraseBrush(gPos, Modifiers::Ctrl) && map.getTile(gPos)->hasGround(),
          "doodad_brush_erase_like=false must protect GroundBrush-owned item sharing ID");

  // Cross-brush erase of redo_borders doodad rebuilds neighboring ground border.
  const Domain::Position cbPos{25, 25, 7};
  const Domain::Position nbrPos{24, 25, 7};
  map.getOrCreateTile(nbrPos)->setGround(makeItem(100, cd, reg.getBrushId(gbPtr)));
  map.getOrCreateTile(cbPos)->setGround(makeItem(100, cd, reg.getBrushId(gdPtr)));
  require(ctrl.eraseBrush(cbPos, Modifiers::Ctrl) && map.getTile(cbPos) == nullptr &&
              tileHasItem(map.getTile(nbrPos), 150),
          "cross-brush erase must prune ground doodad and reborder neighbor tile");
}

void testPreviewDuplicateRevisionCtrlEraseAndBounds() {
  Services::ClientDataService cd;
  std::vector<Domain::ItemType> items;
  addType(items, 100, Domain::ItemGroup::Ground);
  addType(items, 300, Domain::ItemGroup::None);
  addType(items, 301, Domain::ItemGroup::None);
  cd.setItems(std::move(items));

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto *dPtr = makeSingleDoodad(reg, "dup_prev", 300, false, false, true, false);

  Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  Services::BrushSettingsService settings;
  settings.setStandardSize(0);
  Services::Preview::DoodadBrushPreviewProvider provider(*dPtr, &settings, &map);
  const Domain::Position pos{5, 5, 7};
  provider.updateCursorPosition(pos);
  provider.prepare();
  require(provider.getTiles().size() == 1 && !provider.getTiles()[0].is_invalid,
          "empty tile preview should be valid");
  const uint64_t rev0 = provider.getContentRevision();

  map.getOrCreateTile(pos)->addItem(makeItem(300, cd, reg.getBrushId(dPtr)));
  map.markChanged();
  provider.prepare();
  const auto &t1 = provider.getTiles();
  require(provider.getContentRevision() > rev0 && t1.size() == 1 && t1[0].is_invalid,
          "preview must track map revision and mark on_duplicate invalid");

  provider.updateModifiers(Modifiers::Alt);
  provider.prepare();
  require(!provider.getTiles()[0].is_invalid, "Alt must clear duplicate is_invalid");

  provider.updateModifiers(Modifiers::Ctrl);
  provider.prepare();
  const auto &eraseTiles = provider.getTiles();
  require(!eraseTiles.empty() && eraseTiles[0].is_invalid &&
              eraseTiles[0].zone_color != 0 && !eraseTiles[0].items.empty(),
          "Ctrl preview must highlight doomed doodad items");

  require(!isDoodadPositionInBounds({-1, 0, 7}, &map) &&
              !isDoodadPositionInBounds({16, 0, 7}, &map),
          "out-of-bounds X must be rejected");
  for (const auto &p : dPtr->buildErasePlan({0, 0, 0}, &settings, 0, &map, false, 1u, {}).positions) {
    require(isDoodadPositionInBounds(p, &map), "buildErasePlan emitted OOB position");
  }

  auto comp = std::make_unique<DoodadBrush>("comp_prev", 300, reg, false);
  comp->setOnBlocking(true);
  comp->setOnDuplicate(false);
  DoodadAlternative compAlt;
  CompositeItem ci;
  ci.chance = 10;
  ci.tiles.push_back({.dx = 0, .dy = 0, .dz = 0, .items = {{.itemId = 300, .chance = 10}}});
  ci.tiles.push_back({.dx = 1, .dy = 0, .dz = 0, .items = {{.itemId = 301, .chance = 10}}});
  compAlt.addComposite(std::move(ci));
  comp->addAlternative(std::move(compAlt));
  auto *compPtr = comp.get();
  reg.addBrush(std::move(comp));
  map.getOrCreateTile({8, 8, 7})->addItem(makeItem(300, cd, reg.getBrushId(compPtr)));
  Services::Preview::DoodadBrushPreviewProvider compPrev(*compPtr, &settings, &map);
  compPrev.updateCursorPosition({8, 8, 7});
  compPrev.prepare();
  const auto &compTiles = compPrev.getTiles();
  require(compTiles.size() == 2 && compTiles[0].is_invalid && compTiles[1].is_invalid,
          "composite preview must mark all sibling tiles invalid when one tile fails");
}

void testMultiAltWeightedRandomizeScatterAndXml() {
  BrushRegistry reg;
  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  Domain::History::HistoryManager history;
  Services::BrushSettingsService settings;
  settings.setStandardSize(0);
  settings.setRandomizeDoodads(true);
  Services::Preview::BrushPreviewFactory factory;
  Services::Preview::PreviewService preview;

  auto multi = std::make_unique<DoodadBrush>("multi_var", 10, reg, true);
  multi->setOnBlocking(true);
  multi->setOnDuplicate(true);
  DoodadAlternative a0, a1;
  a0.addSingleItem({.itemId = 10, .chance = 10});
  a0.addSingleItem({.itemId = 11, .chance = 0});
  a1.addSingleItem({.itemId = 20, .chance = 10});
  a1.addSingleItem({.itemId = 21, .chance = 0});
  multi->addAlternative(std::move(a0));
  multi->addAlternative(std::move(a1));
  auto *mPtr = multi.get();
  reg.addBrush(std::move(multi));

  require(mPtr->getTotalVariants() == 4 &&
              mPtr->buildVariantLayout(2)[0].items[0].itemId == 11 &&
              mPtr->buildVariantLayout(3)[0].items[0].itemId == 21,
          "multi-alt must flatten and expose chance=0 items via Z/X");

  BrushController ctrl;
  ctrl.initialize(&map, &history, nullptr);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ctrl.setPreviewFactory(&factory);
  ctrl.setPreviewService(&preview);
  ::TestHarness::setTestBrush(ctrl, mPtr);

  for (int i = 0; i < 40; ++i) {
    require(ctrl.applyBrush({5 + (i % 10), 5 + (i / 10), 7}), "randomize stamp failed");
    const auto id = mPtr->buildVariantLayout(mPtr->getVariation())[0].items[0].itemId;
    require(id == 10 || id == 20, "weighted Randomize Doodads must never pick chance=0");
  }

  const auto seedBefore = preview.getCurrentSeed();
  const auto v0 = mPtr->getVariation();
  ctrl.cycleDoodadVariantInPlace(1);
  require(preview.getCurrentSeed() == seedBefore && mPtr->getVariation() == (v0 + 1u) % 4u, "Shift+X 1x1 must cycle variant without changing seed");
  ctrl.cycleBrushVariation(1); ctrl.cycleBrushVariation(-1);
  require(mPtr->getVariation() == (v0 + 1u) % 4u && preview.getCurrentSeed() == seedBefore, "1x1 Z/X must step and restore variant/seed");
  const auto defaultHk = Services::HotkeyRegistry::createDefaults();
  require(!defaultHk.findByAction("BRUSH_REFRESH_CURRENT"), "BRUSH_REFRESH_CURRENT must not exist in defaults");
  require(defaultHk.findByAction("BRUSH_VARIATION_NEXT") != nullptr, "BRUSH_VARIATION_NEXT must exist in defaults");

  auto *sPtr = makeSingleDoodad(reg, "scatter", 30, true, false, true, true);
  sPtr->setThicknessRatio(100, 100);
  settings.setUseCustomThickness(false);
  settings.setExactBrushSize(true);
  settings.setBrushSizeAxes(5, 5);
  require(DoodadPlacementPlanner::generateRawStamp(*sPtr, &settings, 0, 77u).size() == 25,
          "Fisher-Yates scatter at 100/100 must fill all 25 tiles");

  sPtr->setThicknessRatio(7, 100);
  settings.setBrushSizeAxes(10, 10);
  const auto r7 = DoodadPlacementPlanner::generateRawStamp(*sPtr, &settings, 0, 123u).size();
  require(r7 >= 7 && r7 <= 14, "7/100 on 100 tiles must not truncate objectRange to 6");

  const auto r150 = Brushes::Xml::parseThicknessRatio("150/100");
  const auto rNeg = Brushes::Xml::parseThicknessRatio("-5");
  const auto rFloat = Brushes::Xml::parseThicknessRatio("0.5");
  require(r150 && r150->ratio == 1.0f && !Brushes::Xml::parseThicknessRatio("50/0").has_value() &&
              rNeg && rNeg->ratio == 0.0f && rFloat && std::abs(rFloat->ratio - 0.5f) < 1e-4f,
          "parseThicknessRatio edge cases failed");

  Services::ClientDataService cd;
  std::vector<Domain::ItemType> item_defs;
  addType(item_defs, 2005, Domain::ItemGroup::Fluid);
  addType(item_defs, 2016, Domain::ItemGroup::Splash);
  cd.setItems(std::move(item_defs));

  pugi::xml_document doc;
  require(doc.load_string(
              "<brushes>"
              "  <brush name=\"vial_dup\" type=\"doodad\" draggable=\"true\">"
              "    <ITEM id=\"2005\" chance=\"10\"/>"
              "    <item id=\"2016\" subtype=\"0\" chance=\"10\"/>"
              "    <item id=\"2016\" count=\"5\" chance=\"10\"/>"
              "  </brush>"
              "  <brush name=\"vial_dup\" type=\"doodad\" draggable=\"false\">"
              "    <item id=\"2005\" chance=\"10\"/>"
              "  </brush>"
              "</brushes>"),
          "xml parse failed");
  for (const auto n : doc.child("brushes").children("brush")) {
    Brushes::Xml::parseDoodadBrush(n, n.attribute("name").as_string(), 2005, "t.xml", reg);
  }
  auto *v1 = dynamic_cast<DoodadBrush *>(reg.getBrush("vial_dup"));
  auto *v2 = dynamic_cast<DoodadBrush *>(reg.getBrush("vial_dup 2"));
  require(v1 && v2 && v1->isDraggable() && !v2->isDraggable(),
          "duplicate doodad must register separately as 'vial_dup 2'");
  const auto &items = v1->getAlternative(0)->getSingleItems();
  auto emptyFluid = Domain::ItemFactory::create(
      2005, cd.getItemTypeByServerId(2005), {.subtype = items[0].subtype});
  auto splash0 = Domain::ItemFactory::create(
      2016, cd.getItemTypeByServerId(2016), {.subtype = items[1].subtype});
  require(items.size() == 3 && !items[0].subtype.has_value() &&
              items[1].subtype == std::optional<uint16_t>(0) &&
              items[2].subtype == std::optional<uint16_t>(5) &&
              emptyFluid->getSubtype() == Domain::LIQUID_NONE && splash0->getSubtype() == 0,
          "subtype omitted->LIQUID_NONE, explicit 0 preserved, count=5 parsed");

  settings.setRandomizeDoodads(false);
  settings.setBrushSizeAxes(5, 5);
  sPtr->setThicknessRatio(100, 100);
  ::TestHarness::setTestBrush(ctrl, sPtr);
  ctrl.beginStroke(0, false);
  ctrl.continueStroke({10, 10, 7});
  ctrl.continueStroke({12, 10, 7});
  require(ctrl.endStroke() && history.canUndo(), "scatter drag stroke undo failed");
  history.undo(&map, nullptr);
  require(map.getTile({10, 10, 7}) == nullptr, "undo must restore empty tiles");
  history.redo(&map, nullptr);
  require(map.getTile({10, 10, 7}) != nullptr, "redo must restore stamped tiles");

  auto *redoDoodad = makeSingleDoodad(reg, "redo_ui", 30, false, true);
  require(UI::BrushToolOptionsModel::hasAutoBorderControl(redoDoodad),
          "Automated Bordering (A) must be visible for redo_borders doodads");

  settings.setUseCustomThickness(true);
  const auto tmpCfg = std::filesystem::temp_directory_path() / "tme_doodad_parity_cfg.toml";
  { Services::ConfigService cfg; cfg.setConfigPath(tmpCfg); settings.saveToConfig(cfg); }
  Services::BrushSettingsService reloaded;
  { Services::ConfigService cfg; cfg.setConfigPath(tmpCfg); (void)cfg.load(); reloaded.loadFromConfig(cfg); }
  std::error_code ec; std::filesystem::remove(tmpCfg, ec);
  require(!reloaded.getUseCustomThickness(), "use_custom_thickness must reset to false on loadFromConfig");
  const uint64_t mutationEpochBefore = reg.getMutationEpoch();
  reg.clear();
  require(reg.getMutationEpoch() == mutationEpochBefore + 1u, "BrushRegistry::clear() must bump mutation epoch");
  auto *fresh = makeSingleDoodad(reg, "fresh_after_clear", 30, true, false, true, true);
  ::TestHarness::setTestBrush(ctrl, fresh); ctrl.cycleBrushVariation(-1);
  require(fresh->getVariation() == 0u, "cleared registry must reset doodad seed history");
}

} // namespace

TME_TEST_MAIN(DoodadParityTests) {
  try {
    testRebuildUafRegressionAndGroundPrune();
    testWallArchwayAndNonWallForcePlace();
    testFullFootprintEraseVoidCenterUniqueAndOwnerProtection();
    testPreviewDuplicateRevisionCtrlEraseAndBounds();
    testMultiAltWeightedRandomizeScatterAndXml();
    std::cout << "DoodadParityTests passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "DoodadParityTests failed: " << e.what() << "\n";
    return 1;
  }
}
