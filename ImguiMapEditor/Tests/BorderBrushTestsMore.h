#pragma once

#include "AlignedBrushTestFixtures.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushPickTypes.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Core/BrushId.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Map/MapBorderizeService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Selection/SelectionActions.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include "UI/Helpers/BrushTooltipCollector.h"
#include "UI/Helpers/PaletteGridModel.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace BorderBrushTestUtil {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Tests::AlignedFixtures;
using Mode = Services::Autoborder::PlacementMode;

inline bool tileHasServerId(const Tile *tile, uint16_t sid) {
  if (!tile) {
    return false;
  }
  for (const auto &item : tile->getItems()) {
    if (item && item->getServerId() == sid) {
      return true;
    }
  }
  return false;
}

struct FullBorderIds {
  uint16_t n = 0;
  uint16_t e = 0;
  uint16_t s = 0;
  uint16_t w = 0;
  uint16_t cnw = 0;
  uint16_t cne = 0;
  uint16_t csw = 0;
  uint16_t cse = 0;
  uint16_t dnw = 0;
  uint16_t dne = 0;
  uint16_t dsw = 0;
  uint16_t dse = 0;
};

inline BorderBlock makeFullBorderBlock(uint32_t id, const FullBorderIds &ids) {
  BorderBlock blk;
  blk.setTemplateId(id);
  blk.addItem(EdgeType::N, ids.n, 10);
  blk.addItem(EdgeType::E, ids.e, 10);
  blk.addItem(EdgeType::S, ids.s, 10);
  blk.addItem(EdgeType::W, ids.w, 10);
  blk.addItem(EdgeType::CNW, ids.cnw, 10);
  blk.addItem(EdgeType::CNE, ids.cne, 10);
  blk.addItem(EdgeType::CSW, ids.csw, 10);
  blk.addItem(EdgeType::CSE, ids.cse, 10);
  blk.addItem(EdgeType::DNW, ids.dnw, 10);
  blk.addItem(EdgeType::DNE, ids.dne, 10);
  blk.addItem(EdgeType::DSW, ids.dsw, 10);
  blk.addItem(EdgeType::DSE, ids.dse, 10);
  return blk;
}

inline void registerDefsForIds(std::vector<ItemDefinition> &defs,
                               const FullBorderIds &ids) {
  for (uint16_t id : {ids.n, ids.e, ids.s, ids.w, ids.cnw, ids.cne, ids.csw,
                      ids.cse, ids.dnw, ids.dne, ids.dsw, ids.dse}) {
    if (id != 0) {
      defs.push_back(makeDef(id, ItemGroup::None, true, 1));
    }
  }
}

struct BorderTestEnv {
  static constexpr uint16_t kGrass = 4526;
  static constexpr uint16_t kDirt = 4527;
  static constexpr uint16_t kCarpetCenter = 6100;
  static constexpr uint16_t kWallBase = 1000;
  static constexpr FullBorderIds kGrassBorder{
      5001, 5002, 5003, 5004, 5005, 5006, 5007, 5008, 5009, 5010, 5011, 5012};
  static constexpr FullBorderIds kForeignBorder{
      5101, 5102, 5103, 5104, 5105, 5106, 5107, 5108, 5109, 5110, 5111, 5112};

  Services::ClientDataService cd;
  BrushSystem bs;
  GroundBrush *grass = nullptr;
  GroundBrush *dirt = nullptr;
  CarpetBrush *carpet = nullptr;
  CarpetBrush *tinyCarpet = nullptr;
  WallBrush *wall = nullptr;
  BorderBrush *border1 = nullptr;
  BorderBrush *border99 = nullptr;

  BorderTestEnv() {
    std::vector<ItemDefinition> defs{
        makeDef(kGrass, ItemGroup::Ground),
        makeDef(kDirt, ItemGroup::Ground),
        makeDef(kCarpetCenter, ItemGroup::None, true, 2),
    };
    for (uint16_t w = 0; w < 7; ++w) {
      defs.push_back(makeDefFlags(static_cast<uint16_t>(kWallBase + w),
                                  ItemGroup::None, ItemFlag::Unpassable));
    }
    registerDefsForIds(defs, kGrassBorder);
    registerDefsForIds(defs, kForeignBorder);
    cd.getMutableItemDefinitionStore().setItems(std::move(defs));

    auto &reg = bs.getRegistry();
    reg.setClientDataService(&cd);

    const BorderBlock grassBlk = makeFullBorderBlock(1, kGrassBorder);
    const BorderBlock foreignBlk = makeFullBorderBlock(99, kForeignBorder);
    reg.registerBorderTemplate(1, grassBlk);
    reg.registerBorderTemplate(99, foreignBlk);

    border1 = reg.getBorderBrush(1);
    border99 = reg.getBorderBrush(99);
    require(border1 != nullptr && border99 != nullptr,
            "registerBorderTemplate must auto-create BorderBrush instances");

    auto g = std::make_unique<GroundBrush>("grass", kGrass, reg);
    g->addGroundItem(kGrass, 10);
    g->setZOrder(50);
    g->addBorderRule({.block = grassBlk, .outer = true, .targetName = "all"});
    grass = g.get();
    reg.addBrush(std::move(g));

    auto d = std::make_unique<GroundBrush>("dirt", kDirt, reg);
    d->addGroundItem(kDirt, 10);
    d->setZOrder(10);
    dirt = d.get();
    reg.addBrush(std::move(d));

    auto c = std::make_unique<CarpetBrush>("red carpet", kCarpetCenter, reg);
    c->addAlignedItem(EdgeType::Center, kCarpetCenter, 10);
    carpet = c.get();
    reg.addBrush(std::move(c));

    // Colliding (tiny) carpet sharing a borders.xml server ID (kGrassBorder.e)
    auto tc = std::make_unique<CarpetBrush>("grass (tiny)", kGrassBorder.e, reg);
    tc->addAlignedItem(EdgeType::E, kGrassBorder.e, 10);
    tinyCarpet = tc.get();
    reg.addBrush(std::move(tc));

    auto wb = std::make_unique<WallBrush>("stone wall", kWallBase, reg);
    registerBasicWall(*wb, kWallBase);
    wall = wb.get();
    reg.addBrush(std::move(wb));
  }
};

inline void applyPlannedWithHistory(
    Services::Autoborder::AutoborderEngine &engine, ChunkedMap &map,
    Domain::History::HistoryManager &history, const BrushRegistry &reg,
    const Services::ClientDataService &cd,
    const Services::BrushSettingsService &settings, const IBrush *brush,
    Mode mode, std::vector<Position> positions, std::string_view label,
    uint32_t modifiers = 0u,
    Domain::History::ActionType actionType = Domain::History::ActionType::Draw,
    std::optional<Position> anchorPos = std::nullopt, uint32_t seed = 0u) {
  Services::Autoborder::PlacementIntent intent;
  intent.brush = brush;
  intent.mode = mode;
  intent.positions = std::move(positions);
  intent.anchorPos = anchorPos;
  intent.seed = seed;
  intent.context.brushSettings = &settings;
  intent.context.brushRegistry = &reg;
  intent.context.clientData = &cd;
  intent.context.modifiers = modifiers;
  Services::Autoborder::AutoborderScratch scratch;
  history.beginOperation(std::string(label), actionType);
  const auto res = Services::Autoborder::applyPlannedIntentWithHistory(
      engine, map, history, intent, scratch);
  history.endOperation(&map);
  require(res == Services::Autoborder::PlannedMutationResult::Applied,
          std::string(label) + " must apply");
}

inline void applyPlannedWithHistory(
    Services::Autoborder::AutoborderEngine &engine, ChunkedMap &map,
    Domain::History::HistoryManager &history, BorderTestEnv &env,
    const IBrush *brush, Mode mode, std::vector<Position> positions,
    std::string_view label, uint32_t modifiers = 0u,
    Domain::History::ActionType actionType = Domain::History::ActionType::Draw,
    std::optional<Position> anchorPos = std::nullopt, uint32_t seed = 0u) {
  applyPlannedWithHistory(engine, map, history, env.bs.getRegistry(), env.cd,
                          env.bs.getSettingsService(), brush, mode,
                          std::move(positions), label, modifiers, actionType,
                          anchorPos, seed);
}

inline void testPpmBorderModeAndSmartEyedropperUntouched() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  ChunkedMap map;
  map.createNew(32, 32, 1098);

  Domain::History::HistoryManager history;
  BrushController controller;
  controller.setBrushRegistry(&reg);
  controller.initialize(&map, &history, &env.cd);

  // Tile A: grass ground + explicit BorderBrush(1) item.
  const Position posA{5, 5, 7};
  Tile *tileA = map.getOrCreateTile(posA);
  tileA->emplaceGround(BorderTestEnv::kGrass,
                       env.cd.getItemTypeByServerId(BorderTestEnv::kGrass));
  tileA->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kGrassBorder.cnw, reg.getBrushId(env.border1)));

  const auto smartSel =
      controller.resolveBrushFromTile(*tileA, BrushPickMode::Smart);
  require(smartSel.has_value() && smartSel->brush == env.grass,
          "Smart Eyedropper must ignore BorderBrush and resolve GroundBrush grass");

  const auto ppmBorderSel =
      controller.resolveBrushFromTile(*tileA, BrushPickMode::Border);
  require(ppmBorderSel.has_value() && ppmBorderSel->brush == env.border1 &&
              ppmBorderSel->mode == BrushPickMode::Border,
          "PPM Select Borderbrush must resolve explicit BorderBrush owner");

  // Tile B: dirt ground + Ground-generated border item (5002 -> template 1).
  const Position posB{6, 5, 7};
  Tile *tileB = map.getOrCreateTile(posB);
  tileB->emplaceGround(BorderTestEnv::kDirt,
                       env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
  tileB->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kGrassBorder.e, reg.getBrushId(env.grass)));

  const auto ppmFromGroundBorder =
      controller.resolveBrushFromTile(*tileB, BrushPickMode::Border);
  require(ppmFromGroundBorder.has_value() &&
              ppmFromGroundBorder->brush == env.border1,
          "PPM Select Borderbrush must also resolve GroundBrush-placed borders via template ID");

  const auto smartFromGroundBorder =
      controller.resolveBrushFromTile(*tileB, BrushPickMode::Smart);
  require(smartFromGroundBorder.has_value() &&
              smartFromGroundBorder->brush == env.grass &&
              smartFromGroundBorder->brush->getType() == BrushType::Ground,
          "Smart Eyedropper on Ground-owned border must keep existing GroundBrush resolution");

  // Tile C: dirt ground + unowned legacy OTBM border item (5002 -> template 1).
  const Position posC{7, 5, 7};
  Tile *tileC = map.getOrCreateTile(posC);
  tileC->emplaceGround(BorderTestEnv::kDirt,
                       env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
  tileC->addItemDirect(makeTyped(env.cd, BorderTestEnv::kGrassBorder.e));

  const auto ppmFromUnownedBorder =
      controller.resolveBrushFromTile(*tileC, BrushPickMode::Border);
  require(ppmFromUnownedBorder.has_value() &&
              ppmFromUnownedBorder->brush == env.border1,
          "PPM Select Borderbrush must resolve unowned OTBM borders via template ID");

  const auto smartFromUnownedBorder =
      controller.resolveBrushFromTile(*tileC, BrushPickMode::Smart);
  require(smartFromUnownedBorder.has_value() &&
              smartFromUnownedBorder->brush == env.grass &&
              smartFromUnownedBorder->brush->getType() == BrushType::Ground,
          "Smart Eyedropper on unowned grass border must keep existing GroundBrush resolution");

  // Tile D: dirt ground + BorderBrush(99) (not used by any GroundBrush).
  const Position posD{8, 5, 7};
  Tile *tileD = map.getOrCreateTile(posD);
  tileD->emplaceGround(BorderTestEnv::kDirt,
                       env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
  tileD->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kForeignBorder.cnw, reg.getBrushId(env.border99)));

  const auto ppmStandaloneBorder =
      controller.resolveBrushFromTile(*tileD, BrushPickMode::Border);
  require(ppmStandaloneBorder.has_value() &&
              ppmStandaloneBorder->brush == env.border99,
          "PPM Select Borderbrush must resolve standalone BorderBrush(99)");

  const auto smartStandaloneBorder =
      controller.resolveBrushFromTile(*tileD, BrushPickMode::Smart);
  require(smartStandaloneBorder.has_value() &&
              smartStandaloneBorder->brush == env.dirt,
          "Smart Eyedropper must ignore standalone BorderBrush(99) and resolve dirt ground");

  // Tile E: dirt ground + explicitly CarpetBrush-owned colliding (tiny) item.
  // PPM Select Borderbrush must NOT hijack explicit CarpetBrush ownership.
  const Position posE{9, 5, 7};
  Tile *tileE = map.getOrCreateTile(posE);
  tileE->emplaceGround(BorderTestEnv::kDirt,
                       env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
  tileE->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kGrassBorder.e, reg.getBrushId(env.tinyCarpet)));

  const auto ppmOnTinyCarpet =
      controller.resolveBrushFromTile(*tileE, BrushPickMode::Border);
  require(!ppmOnTinyCarpet.has_value(),
          "PPM Select Borderbrush must not mis-resolve explicitly CarpetBrush-owned (tiny) items");

  std::cout << "[PASS] PPM Select Borderbrush & untouched Smart Eyedropper\n";
}

inline void testSmartEyedropperTinyCarpetSafetyOnBorderBrush() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  Domain::History::HistoryManager history;
  BrushController controller;
  controller.setBrushRegistry(&reg);
  controller.initialize(&map, &history, &env.cd);

  // 1) BorderBrush(1)-owned kGrassBorder.e collides with env.tinyCarpet -> Smart resolves grass.
  Tile *dirtTile = map.getOrCreateTile({5, 5, 7});
  dirtTile->emplaceGround(BorderTestEnv::kDirt,
                          env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
  dirtTile->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kGrassBorder.e, reg.getBrushId(env.border1)));
  const auto smartDirt =
      controller.resolveBrushFromTile(*dirtTile, BrushPickMode::Smart);
  require(smartDirt.has_value() && smartDirt->brush == env.grass &&
              smartDirt->brush != env.tinyCarpet,
          "Smart Eyedropper on BorderBrush(1)-owned colliding item must resolve grass, not tinyCarpet");

  Tile *voidTile = map.getOrCreateTile({6, 5, 7});
  voidTile->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kGrassBorder.e, reg.getBrushId(env.border1)));
  const auto smartVoid =
      controller.resolveBrushFromTile(*voidTile, BrushPickMode::Smart);
  require(smartVoid.has_value() && smartVoid->brush == env.grass &&
              smartVoid->brush != env.tinyCarpet,
          "Smart Eyedropper on void BorderBrush(1)-owned colliding item must resolve grass, not tinyCarpet");

  // 2) Standalone BorderBrush(99) colliding with a (tiny) carpet -> resolves ground / RAW, NEVER carpet.
  auto standaloneTinyPtr = std::make_unique<CarpetBrush>(
      "foreign (tiny)", BorderTestEnv::kForeignBorder.e, reg);
  standaloneTinyPtr->addAlignedItem(EdgeType::E, BorderTestEnv::kForeignBorder.e, 10);
  CarpetBrush *standaloneTiny = standaloneTinyPtr.get();
  reg.addBrush(std::move(standaloneTinyPtr));

  Tile *standaloneOnDirt = map.getOrCreateTile({7, 5, 7});
  standaloneOnDirt->emplaceGround(
      BorderTestEnv::kDirt, env.cd.getItemTypeByServerId(BorderTestEnv::kDirt));
  standaloneOnDirt->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kForeignBorder.e, reg.getBrushId(env.border99)));
  const auto smartStandaloneDirt =
      controller.resolveBrushFromTile(*standaloneOnDirt, BrushPickMode::Smart);
  require(smartStandaloneDirt.has_value() && smartStandaloneDirt->brush == env.dirt &&
              smartStandaloneDirt->brush != standaloneTiny,
          "Smart Eyedropper on standalone BorderBrush colliding with tiny carpet must resolve ground, not carpet");

  Tile *standaloneOnVoid = map.getOrCreateTile({8, 5, 7});
  standaloneOnVoid->addItemDirect(makeTyped(
      env.cd, BorderTestEnv::kForeignBorder.e, reg.getBrushId(env.border99)));
  const auto smartStandaloneVoid =
      controller.resolveBrushFromTile(*standaloneOnVoid, BrushPickMode::Smart);
  require(smartStandaloneVoid.has_value() &&
              smartStandaloneVoid->mode == BrushPickMode::Raw &&
              smartStandaloneVoid->rawItemId == BorderTestEnv::kForeignBorder.e &&
              smartStandaloneVoid->brush != standaloneTiny,
          "Smart Eyedropper on void standalone BorderBrush colliding with tiny carpet must fall back to RAW, not carpet");

  // 3) Even when a (tiny) carpet is registered BEFORE the GroundBrush in item_bindings_all_.
  Services::ClientDataService localCd;
  localCd.getMutableItemDefinitionStore().setItems({
      makeDef(4600, ItemGroup::Ground),
      makeDef(5312, ItemGroup::None, true, 1),
  });
  BrushRegistry localReg;
  localReg.setClientDataService(&localCd);
  BorderBlock blk89;
  blk89.setTemplateId(89);
  blk89.addItem(EdgeType::E, 5312, 10);
  localReg.registerBorderTemplate(89, blk89);
  BorderBrush *border89 = localReg.getBorderBrush(89);

  auto earlyCarpetPtr = std::make_unique<CarpetBrush>("early (tiny)", 5312, localReg);
  earlyCarpetPtr->addAlignedItem(EdgeType::E, 5312, 10);
  CarpetBrush *earlyCarpet = earlyCarpetPtr.get();
  localReg.addBrush(std::move(earlyCarpetPtr));

  auto lateGroundPtr = std::make_unique<GroundBrush>("late grass", 4600, localReg);
  lateGroundPtr->addGroundItem(4600, 10);
  lateGroundPtr->addBorderRule({.block = blk89, .outer = true, .targetName = "all"});
  GroundBrush *lateGround = lateGroundPtr.get();
  localReg.addBrush(std::move(lateGroundPtr));

  BrushController localCtrl;
  localCtrl.setBrushRegistry(&localReg);
  localCtrl.initialize(&map, &history, &localCd);
  Tile *earlyOrderTile = map.getOrCreateTile({9, 5, 7});
  earlyOrderTile->addItemDirect(
      makeTyped(localCd, 5312, localReg.getBrushId(border89)));
  const auto smartEarlyOrder =
      localCtrl.resolveBrushFromTile(*earlyOrderTile, BrushPickMode::Smart);
  require(smartEarlyOrder.has_value() && smartEarlyOrder->brush == lateGround &&
              smartEarlyOrder->brush != earlyCarpet,
          "Smart Eyedropper must skip earlier-registered tiny carpet on BorderBrush-owned item");

  std::cout << "[PASS] Smart Eyedropper (tiny) carpet safety on BorderBrush-owned items\n";
}

inline void testTooltipOptionsAndSettingsPersistence() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();

  // 1) Tooltip card for BorderBrush (single GroundBrush user)
  UI::TooltipCollectContext ctx;
  ctx.brushRegistry = &reg;
  ctx.clientData = &env.cd;
  const Core::Tooltips::TooltipCardData card =
      UI::buildTooltipCardForBrush(*env.border1, ctx);
  require(card.title == "1", "Border tooltip title must be border ID");
  require(card.accent == Core::Tooltips::TooltipCardAccent::Border,
          "Border tooltip accent must be TooltipCardAccent::Border");
  require(card.subtitle.starts_with("Border"),
          "Border tooltip subtitle must start with 'Border'");
  require(!card.spatialGrids.empty() &&
              card.spatialGrids.front().title == "Border Layout",
          "Border tooltip spatial grid must be titled 'Border Layout'");
  const auto usedByIt = std::find_if(
      card.leftFields.begin(), card.leftFields.end(),
      [](const Core::Tooltips::TooltipField &f) { return f.label == "Used by"; });
  require(usedByIt != card.leftFields.end() && usedByIt->value == "grass",
          "Border tooltip must include 'Used by: grass' left field");

  // 1b) Tooltip "Used by" truncation when > 4 GroundBrushes reference border 1
  const BorderBlock grassBlk =
      makeFullBorderBlock(1, BorderTestEnv::kGrassBorder);
  for (const char *extraName :
       {"alpha grass", "beta grass", "gamma grass", "delta grass", "zeta grass"}) {
    auto extra = std::make_unique<GroundBrush>(extraName, BorderTestEnv::kGrass, reg);
    extra->addGroundItem(BorderTestEnv::kGrass, 10);
    extra->addBorderRule({.block = grassBlk, .outer = true, .targetName = "all"});
    reg.addBrush(std::move(extra));
  }
  const Core::Tooltips::TooltipCardData truncCard =
      UI::buildTooltipCardForBrush(*env.border1, ctx);
  const auto truncIt = std::find_if(
      truncCard.leftFields.begin(), truncCard.leftFields.end(),
      [](const Core::Tooltips::TooltipField &f) { return f.label == "Used by"; });
  require(truncIt != truncCard.leftFields.end() &&
              truncIt->value == "alpha grass, beta grass, +4 more",
          "Border tooltip 'Used by' must sort case-insensitively and cap to 36-char budget with ', +N more'");

  // 2) PaletteDogEarCategory & label
  require(UI::classifyBrushDogEarCategory(BrushType::Border) ==
              UI::PaletteDogEarCategory::Border,
          "BorderBrush dog-ear category mismatch");
  require(std::string(UI::brushCategoryLabel(BrushType::Border)) == "Border",
          "BorderBrush category label mismatch");

  // 3) BrushToolOptionsModel visibility
  require(UI::BrushToolOptionsModel::hasBorderInvertControl(env.border1),
          "BorderBrush must expose Invert border edges");
  require(!UI::BrushToolOptionsModel::hasBorderInvertControl(env.grass),
          "GroundBrush must not expose Invert border edges");
  require(!UI::BrushToolOptionsModel::hasBorderInvertControl(env.carpet),
          "CarpetBrush must not expose Invert border edges");
  require(UI::BrushToolOptionsModel::hasBorderGroundMergeControl(env.border1) &&
              UI::BrushToolOptionsModel::hasBorderGroundMergeControl(env.grass) &&
              !UI::BrushToolOptionsModel::hasBorderGroundMergeControl(env.carpet),
          "Ground merge toggle must show on BorderBrush and GroundBrush only");
  require(UI::BrushToolOptionsModel::hasStructureProtectionControls(env.border1),
          "BorderBrush must expose structure protection controls");

  // 4) Settings persistence defaults & round-trip
  Services::BrushSettingsService svc;
  require(!svc.getBorderBrushInvertEdges(),
          "border_brush_invert_edges must default to false");
  require(svc.getBorderBrushMergeWithGround(),
          "border_brush_merge_with_ground must default to true (Variant B)");

  const auto tmpCfg =
      std::filesystem::temp_directory_path() / "tme_border_brush_cfg_test.toml";
  struct Guard {
    const std::filesystem::path &p;
    ~Guard() {
      std::error_code ec;
      std::filesystem::remove(p, ec);
    }
  } guard{tmpCfg};
  std::error_code ec;
  std::filesystem::remove(tmpCfg, ec);

  svc.setBorderBrushInvertEdges(true);
  svc.setBorderBrushMergeWithGround(false);
  {
    Services::ConfigService writer;
    writer.setConfigPath(tmpCfg);
    svc.saveToConfig(writer);
  }
  Services::BrushSettingsService reloaded;
  {
    Services::ConfigService reader;
    reader.setConfigPath(tmpCfg);
    require(reader.load(), "Temp config must load");
    reloaded.loadFromConfig(reader);
  }
  require(reloaded.getBorderBrushInvertEdges() &&
              !reloaded.getBorderBrushMergeWithGround(),
          "BorderBrush settings must round-trip through ConfigService");

  std::cout << "[PASS] BorderBrush tooltip, tool options & settings persistence\n";
}

inline void testStraightRunEraserAndDirectDrawProtection() {
  BorderTestEnv env;
  auto &reg = env.bs.getRegistry();
  auto &settings = env.bs.getSettingsService();
  settings.setStandardSize(0);
  settings.setAutoBorder(true);

  // 1) Straight-run refinement + EraserResolver rebuild on BorderBrush
  {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    Services::Autoborder::AutoborderEngine engine;
    Domain::History::HistoryManager history;

    // L-shaped run: (10,10)-(11,10)-(12,10)-(13,10) plus northern leg (13,9)
    // Middle tiles (11,10) & (12,10) have W|E mask and east endpoint has N -> refined to N!
    const std::vector<Position> run{
        {10, 10, 7}, {11, 10, 7}, {12, 10, 7}, {13, 10, 7}, {13, 9, 7}};
    applyPlannedWithHistory(engine, map, history, env, env.border1, Mode::Draw,
                            run, "Straight run");

    require(tileHasServerId(map.getTile({11, 10, 7}), BorderTestEnv::kGrassBorder.n) &&
                tileHasServerId(map.getTile({12, 10, 7}), BorderTestEnv::kGrassBorder.n),
            "BorderBrush straight run must refine horizontal middle tiles to EdgeType::N");

    // Erase the northern leg (13,9) using EraserBrush through EraserResolver:
    // straight-run expansion + BorderBrush rebuild must update (11,10) from N back to fallback seed S.
    EraserBrush eraser;
    applyPlannedWithHistory(engine, map, history, env, &eraser, Mode::Draw,
                            {{13, 9, 7}}, "Erase leg", 0u,
                            Domain::History::ActionType::Other);

    require(map.getTile({13, 9, 7})->getItemCount() == 0,
            "Eraser must remove border item on erased tile");
    require(!tileHasServerId(map.getTile({11, 10, 7}), BorderTestEnv::kGrassBorder.n) &&
                tileHasServerId(map.getTile({11, 10, 7}), BorderTestEnv::kGrassBorder.s),
            "EraserResolver must expand border straight runs and rebuild (11,10) to default seed S");
  }

  // 2) Direct-draw (autoBorder == false): Invert border edges + protectWalls preview/commit parity
  {
    ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
    const Position wallPos{10, 10, 7};
    const Position openPos{9, 10, 7};
    map.getTile(wallPos)->addItemDirect(
        makeTyped(env.cd, BorderTestEnv::kWallBase, reg.getBrushId(env.wall)));

    settings.setAutoBorder(false);
    settings.setProtectWalls(true);
    settings.setBorderBrushInvertEdges(true);
    settings.setExactBrushSize(true);
    settings.setBrushSizeAxes(3, 1); // spans (8,10), (9,10), (10,10) when centered at (9,10)

    Services::Preview::AutoborderBrushPreviewProvider preview(
        env.border1, &settings, &map, &reg, &env.cd);
    preview.updateCursorPosition(openPos);
    const auto predicted = captureAbsPreview(preview, openPos);
    require(!predicted.contains(wallPos),
            "Direct-draw preview with protectWalls must skip wall tile");
    require(predicted.contains(openPos),
            "Direct-draw preview must still cover open tile");

    Domain::History::HistoryManager history;
    BrushController controller;
    controller.setBrushRegistry(&reg);
    controller.setBrushSettingsService(&settings);
    controller.initialize(&map, &history, &env.cd);
    ::TestHarness::setTestBrush(controller, env.border1);
    controller.beginStroke(0u, false);
    controller.continueStroke(openPos);
    controller.endStroke();

    require(map.getTile(wallPos)->getItemCount() == 1 &&
                map.getTile(wallPos)->getItem(0)->getServerId() ==
                    BorderTestEnv::kWallBase,
            "Direct-draw commit with protectWalls must NOT place BorderBrush on wall tile");
    require(tileHasServerId(map.getTile(openPos), BorderTestEnv::kGrassBorder.n),
            "Direct-draw commit with Invert border edges ON must place inverted seed (N)");
    requirePreviewEqLive(
        map, predicted,
        "Direct-draw preview and commit must match 1:1 under protectWalls + invert");
  }

  std::cout << "[PASS] BorderBrush straight-run, EraserResolver & direct-draw protection parity\n";
}

inline void testSelectionAndMapBorderizeVariantAB() {
  for (bool mergeVariantB : {true, false}) {
    BorderTestEnv env;
    auto &reg = env.bs.getRegistry();
    auto &settings = env.bs.getSettingsService();
    settings.setBorderBrushMergeWithGround(mergeVariantB);

    // A) SelectionActions::borderizeTiles
    {
      ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
      map.getTile({11, 10, 7})->emplaceGround(
          BorderTestEnv::kGrass,
          env.cd.getItemTypeByServerId(BorderTestEnv::kGrass));
      map.getTile({10, 10, 7})->addItemDirect(makeTyped(
          env.cd, BorderTestEnv::kGrassBorder.n, reg.getBrushId(env.border1)));
      map.getTile({10, 10, 7})->addItemDirect(makeTyped(
          env.cd, BorderTestEnv::kForeignBorder.cnw,
          reg.getBrushId(env.border99)));

      const std::vector<Position> targets{{10, 10, 7}};
      Services::Selection::SelectionActions::borderizeTiles(
          map, env.bs, targets, nullptr,
          {.expand_neighbors = false,
           .align_structures = false,
           .borderize_ground = true});

      const Tile *t = map.getTile({10, 10, 7});
      if (mergeVariantB) {
        require(tileHasServerId(t, BorderTestEnv::kGrassBorder.dne) &&
                    tileHasServerId(t, BorderTestEnv::kForeignBorder.cnw),
                "SelectionActions::borderizeTiles must respect Variant B merge & preserve foreign BorderBrush");
      } else {
        require(tileHasServerId(t, BorderTestEnv::kGrassBorder.e) &&
                    !tileHasServerId(t, BorderTestEnv::kForeignBorder.cnw),
                "SelectionActions::borderizeTiles must respect Variant A overwrite");
      }
    }

    // B) MapBorderizeService::borderizeMap
    {
      ChunkedMap map = makeGroundMap(&env.cd, BorderTestEnv::kDirt);
      map.getTile({11, 10, 7})->emplaceGround(
          BorderTestEnv::kGrass,
          env.cd.getItemTypeByServerId(BorderTestEnv::kGrass));
      map.getTile({10, 10, 7})->addItemDirect(makeTyped(
          env.cd, BorderTestEnv::kGrassBorder.n, reg.getBrushId(env.border1)));
      map.getTile({10, 10, 7})->addItemDirect(makeTyped(
          env.cd, BorderTestEnv::kForeignBorder.cnw,
          reg.getBrushId(env.border99)));

      Domain::History::HistoryManager history;
      Services::MapBorderizeService::borderizeMap(map, history, reg, &env.cd,
                                                  &settings);

      const Tile *t = map.getTile({10, 10, 7});
      if (mergeVariantB) {
        require(tileHasServerId(t, BorderTestEnv::kGrassBorder.dne) &&
                    tileHasServerId(t, BorderTestEnv::kForeignBorder.cnw),
                "MapBorderizeService::borderizeMap must respect Variant B merge & preserve foreign BorderBrush");
      } else {
        require(tileHasServerId(t, BorderTestEnv::kGrassBorder.e) &&
                    !tileHasServerId(t, BorderTestEnv::kForeignBorder.cnw),
                "MapBorderizeService::borderizeMap must respect Variant A overwrite");
      }
    }
  }

  std::cout << "[PASS] SelectionActions & MapBorderizeService Variant A/B parity\n";
}

} // namespace BorderBrushTestUtil
