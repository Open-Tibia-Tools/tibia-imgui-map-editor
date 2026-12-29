#pragma once

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Brushes/Xml/BrushXmlReader.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewService.h"
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace GroundFixesTestHelpers {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;

inline void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline void writeFile(const fs::path &path, const std::string &text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  require(out.good(), "failed to write temp test file");
  out << text;
}

inline int tileItemIndex(const Tile *tile, uint16_t id) {
  if (!tile) {
    return -1;
  }
  for (size_t i = 0; i < tile->getItemCount(); ++i) {
    if (const auto *it = tile->getItem(i); it && it->getServerId() == id) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

inline bool tileHasItem(const Tile *tile, uint16_t id) {
  return tileItemIndex(tile, id) >= 0;
}

inline BorderBlock makeUniformBlock(uint16_t baseId, uint16_t group = 0,
                                    bool isOpt = false) {
  BorderBlock b;
  b.setGroup(group);
  b.setOptional(isOpt);
  for (int e = 1; e <= 12; ++e) {
    b.addItem(static_cast<EdgeType>(e), static_cast<uint32_t>(baseId + e), 1);
  }
  return b;
}

inline GroundBrush *addSimpleGround(BrushRegistry &reg, const std::string &name,
                                    uint16_t groundId, int zOrder) {
  auto gb = std::make_unique<GroundBrush>(name, groundId, reg);
  gb->setZOrder(zOrder);
  gb->addGroundItem(groundId, 10);
  auto *ptr = gb.get();
  reg.addBrush(std::move(gb));
  return ptr;
}

inline void drawGround(ChunkedMap &map, BrushRegistry &reg, GroundBrush *b,
                       Position p, const ClientDataService *cd = nullptr) {
  DrawContext ctx{.clientData = cd,
                  .brushRegistry = &reg,
                  .ownerBrushId = reg.getBrushId(b)};
  b->draw(map, map.getOrCreateTile(p), ctx);
}

// 3. Shared #2 + XML parser fixes (SpecificCase, unknown/id=0, optional, randomize, lookId)
inline void testXmlParserAndSpecificCaseFixes(const fs::path &tempDir) {
  const fs::path xmlPath = tempDir / "ground_xml_fixes.xml";
  writeFile(xmlPath, R"xml(<brushes>
  <brush name="fwd" type="border" />
  <brush name="fwd" type="ground" server_lookid="888" z-order="20" randomize="false" solo_optional="true">
    <item id="889" chance="10" /><item id="890" chance="10" />
    <border align="OUTER" to="NONE" id="11" /><optional id="12" ground_equivalent="889" />
  </brush>
  <brush name="inline_opt" type="ground" server_lookid="891" z-order="30">
    <item id="891" chance="10" /><optional><borderitem edge="n" item="9201" /></optional>
  </brush>
  <brush name="other" type="ground" server_lookid="892" z-order="5"><item id="892" /></brush>
  <brush name="fallback" type="ground" server_lookid="893" z-order="5"><item id="893" /></brush>
  <brush name="rule_test" type="ground" server_lookid="894" z-order="40">
    <item id="894" />
    <border align="outer" to="other" id="0" />
    <border align="outer" to="fallback" id="999" />
    <border align="outer" to="all" id="11" />
  </brush>
</brushes>)xml");

  BrushRegistry reg;
  reg.registerBorderTemplate(11, makeUniformBlock(1100));
  reg.registerBorderTemplate(11, makeUniformBlock(9900));
  require(reg.getBorderTemplate(11)->getPrimaryItem(EdgeType::N) == 1101,
          "duplicate border template id must keep existing template");
  reg.registerBorderTemplate(12, makeUniformBlock(1200));

  MapEditor::Brushes::Xml::BrushXmlReader reader({&reg});
  require(reader.loadFile(xmlPath), "ground_xml_fixes.xml failed to load");
  auto *fwd = dynamic_cast<GroundBrush *>(reg.getBrush("fwd"));
  require(fwd && fwd->getLookId() == 888 && !fwd->isReRandomizable() &&
              fwd->usesSoloOptionalBorder(),
          "forward-decl lookId, randomize=false, and root solo_optional failed");
  require(fwd->getOptionalBorder().has_value() &&
              fwd->getOptionalBorder()->getPrimaryItem(EdgeType::N) == 1201 &&
              fwd->getOptionalBorder()->getGroundEquivalent() == 889 &&
              reg.isOptionalBorderItem(1201) && reg.isOptionalBorderItem(9201),
          "optional id+ground_equivalent and inline optional registration failed");

  ChunkedMap mVoid;
  mVoid.createNew(16, 16, 1098);
  drawGround(mVoid, reg, fwd, {5, 5, 7});
  require(tileHasItem(mVoid.getTile({5, 6, 7}), 1101),
          "case-insensitive align=OUTER to=NONE must emit void border");

  auto *rt = dynamic_cast<GroundBrush *>(reg.getBrush("rule_test"));
  auto *other = dynamic_cast<GroundBrush *>(reg.getBrush("other"));
  auto *fb = dynamic_cast<GroundBrush *>(reg.getBrush("fallback"));
  ChunkedMap mRules;
  mRules.createNew(16, 16, 1098);
  drawGround(mRules, reg, rt, {5, 5, 7});
  drawGround(mRules, reg, other, {5, 6, 7});
  drawGround(mRules, reg, fb, {6, 5, 7});
  require(!tileHasItem(mRules.getTile({5, 6, 7}), 1101) &&
              tileHasItem(mRules.getTile({6, 5, 7}), 1104),
          "id=0 must suppress 'other' while unknown id=999 must not shadow to=all");

  // SpecificCase XML: match_item preserves match_group, distinct slots, multi-replace, delete_borders
  BrushRegistry scReg;
  scReg.registerBorderTemplate(20, makeUniformBlock(2000, 5));
  scReg.registerBorderTemplate(22, makeUniformBlock(2200, 0));
  const fs::path scPath = tempDir / "specific_cases.xml";
  writeFile(scPath, R"xml(<brushes>
  <brush name="n1" type="ground" z-order="20"><item id="301" /><border align="outer" id="20" /></brush>
  <brush name="n3" type="ground" z-order="30"><item id="303" />
    <border align="outer" id="22">
      <specific>
        <conditions><match_group group="5" edge="n" /><match_item id="2204" /></conditions>
        <actions><replace_item id="2204" with="9501" /><replace_item id="2001" with="9502" /></actions>
      </specific>
    </border>
  </brush>
  <brush name="del_center" type="ground" z-order="1"><item id="304" />
    <border align="inner" to="n3" id="22">
      <specific>
        <conditions><match_group group="5" edge="n" /><match_group group="5" edge="n" /><match_item id="2204" /></conditions>
        <actions><delete_borders /></actions>
      </specific>
    </border>
  </brush>
  <brush name="center" type="ground" z-order="1"><item id="300" /></brush>
</brushes>)xml");
  MapEditor::Brushes::Xml::BrushXmlReader scReader({&scReg});
  require(scReader.loadFile(scPath), "specific_cases.xml failed to load");
  auto *n1 = dynamic_cast<GroundBrush *>(scReg.getBrush("n1"));
  auto *n3 = dynamic_cast<GroundBrush *>(scReg.getBrush("n3"));
  auto *ctr = dynamic_cast<GroundBrush *>(scReg.getBrush("center"));
  auto *delCtr = dynamic_cast<GroundBrush *>(scReg.getBrush("del_center"));

  ChunkedMap scMap;
  scMap.createNew(24, 24, 1098);
  drawGround(scMap, scReg, ctr, {5, 5, 7});
  drawGround(scMap, scReg, n1, {5, 4, 7});
  drawGround(scMap, scReg, n3, {4, 5, 7});
  require(tileHasItem(scMap.getTile({5, 5, 7}), 9501) &&
              tileHasItem(scMap.getTile({5, 5, 7}), 9502),
          "match_item must keep match_group and multi-replace must replace both targets");

  drawGround(scMap, scReg, delCtr, {12, 5, 7});
  drawGround(scMap, scReg, n1, {12, 4, 7});
  drawGround(scMap, scReg, n3, {11, 5, 7});
  require(tileHasItem(scMap.getTile({12, 5, 7}), 2001),
          "single group-5 item must NOT satisfy two distinct match_group slots");

  BorderBlock delBlk = *scReg.getBorderTemplate(22);
  SpecificCaseBlock delSc;
  delSc.addMatchGroup(5, EdgeType::N);
  delSc.addMatchItem(2204);
  delSc.setDeleteAll(true);
  delBlk.addSpecificCase(delSc);
  auto *del2 = addSimpleGround(scReg, "del2", 305, 1);
  del2->addBorderRule({.block = delBlk, .outer = false, .targetName = "n3"});
  drawGround(scMap, scReg, del2, {18, 5, 7});
  drawGround(scMap, scReg, n1, {18, 4, 7});
  drawGround(scMap, scReg, n3, {17, 5, 7});
  require(!tileHasItem(scMap.getTile({18, 5, 7}), 2001) &&
              !tileHasItem(scMap.getTile({18, 5, 7}), 2204),
          "delete_borders must delete both match_item and match_group borders");
}

// 7. Wave 2C/3A Fixes: AutoBorder-OFF Alt-replace void cleanup & OptionalBorder 1A blocking-doodad guard
inline void testWave2CAuditFixes() {
  // (a) AutoBorder-OFF Alt-replace over void tiles must leave ZERO orphan empty tiles
  {
    BrushSystem sys;
    auto &reg = sys.getRegistry();
    auto *gA = addSimpleGround(reg, "alt_a", 100, 10);
    auto *gB = addSimpleGround(reg, "alt_b", 200, 10);
    sys.getSettingsService().setAutoBorder(false);
    sys.getSettingsService().setBrushSizeAxes(3, 3);

    ChunkedMap map;
    map.createNew(24, 24, 1098);
    Domain::History::HistoryManager hist;
    auto &ctrl = sys.getController();
    ctrl.initialize(&map, &hist, nullptr);
    drawGround(map, reg, gA, {10, 10, 7});
    require(map.getTile({11, 10, 7}) == nullptr, "precondition: neighbor must be void");

    ::TestHarness::setTestBrush(ctrl, gB);
    ctrl.applyBrush({10, 10, 7}, Modifiers::Alt);
    require(map.getTile({10, 10, 7}) &&
                map.getTile({10, 10, 7})->getGround()->getServerId() == 200,
            "AutoBorder-OFF Alt-replace must replace anchor ground gA -> gB");
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) continue;
        require(map.getTile({10 + dx, 10 + dy, 7}) == nullptr,
                "AutoBorder-OFF Alt-replace over void must not leave orphan empty tiles");
      }
    }

    // Drag stroke with AutoBorder OFF + Alt across void tiles must also leave zero orphans
    drawGround(map, reg, gA, {15, 10, 7});
    ctrl.beginStroke(Modifiers::Alt, false);
    ctrl.continueStroke({15, 10, 7});
    ctrl.continueStroke({16, 10, 7});
    ctrl.endStroke();
    require(map.getTile({15, 10, 7})->getGround()->getServerId() == 200,
            "AutoBorder-OFF Alt-replace drag must replace starting ground");
    require(map.getTile({16, 10, 7}) == nullptr && map.getTile({17, 10, 7}) == nullptr,
            "AutoBorder-OFF Alt-replace drag over void must leave zero orphan empty tiles");
  }

  // (b) Fix 1A: OptionalBorderBrush protects blocking doodads (bushes/trees) unless Alt-forced
  {
    ClientDataService clientData;
    auto makeDef = [](uint32_t id, ItemGroup grp, ItemFlag flags) {
      ItemType t;
      t.server_id = id;
      t.group = grp;
      t.flags = flags;
      t.name = "item_" + std::to_string(id);
      return t;
    };
    std::vector<ItemType> defs;
    defs.push_back(makeDef(100, ItemGroup::Ground, ItemFlag::None));
    defs.push_back(makeDef(101, ItemGroup::Ground, ItemFlag::None));
    for (uint32_t id = 4469; id <= 4480; ++id) {
      defs.push_back(makeDef(id, ItemGroup::None, ItemFlag::Unpassable));
    }
    defs.push_back(makeDef(2767, ItemGroup::None, ItemFlag::Unpassable)); // blocking bush
    defs.push_back(makeDef(6216, ItemGroup::None, ItemFlag::None));       // non-blocking tuft
    clientData.getMutableItemDefinitionStore().setItems(std::move(defs));

    BrushSystem sys;
    auto &reg = sys.getRegistry();
    reg.setClientDataService(&clientData);
    reg.registerBorderTemplate(29, makeUniformBlock(4468, 0, true));
    auto *grass = addSimpleGround(reg, "opt_guard_grass", 100, 10);
    auto *mtn = addSimpleGround(reg, "opt_guard_mtn", 101, 50);
    mtn->setOptionalBorder(*reg.getBorderTemplate(29), false);

    ChunkedMap map;
    map.createNew(20, 20, 1098);
    const Position openPos{4, 5, 7};
    const Position bushPos{5, 5, 7};
    const Position tuftPos{9, 5, 7};
    drawGround(map, reg, mtn, {5, 4, 7}, &clientData);
    drawGround(map, reg, grass, openPos, &clientData);
    drawGround(map, reg, grass, bushPos, &clientData);
    drawGround(map, reg, mtn, {9, 4, 7}, &clientData);
    drawGround(map, reg, grass, tuftPos, &clientData);

    auto *openTile = map.getTile(openPos);
    auto *bushTile = map.getTile(bushPos);
    auto *tuftTile = map.getTile(tuftPos);
    bushTile->addItem(reg.createItem(2767));
    tuftTile->addItem(reg.createItem(6216));

    Domain::History::HistoryManager hist;
    Services::Preview::PreviewService preview;
    auto &ctrl = sys.getController();
    ctrl.initialize(&map, &hist, &clientData);
    ctrl.setPreviewService(&preview);
    sys.getSettingsService().setBrushSizeAxes(1, 1);
    ::TestHarness::setTestBrush(ctrl, ctrl.getOptionalBorderBrush());

    const auto *opt = ctrl.getOptionalBorderBrush();
    require(opt != nullptr, "OptionalBorderBrush must exist");
    require(!opt->canDraw(map, bushPos) && !opt->canDraw(map, bushPos, false),
            "OptionalBorderBrush::canDraw must reject blocking bush when !forcePlace");

    preview.updateCursor(bushPos);
    preview.updateModifiers(0);
    preview.prepare();
    const auto blockedPreview = preview.getPreviewTiles();
    bool sawInvalid = false;
    for (const auto &pt : blockedPreview) {
      if (pt.relativePosition == Position{0, 0, 0} && pt.is_invalid) {
        sawInvalid = true;
      }
    }
    require(sawInvalid,
            "AutoborderBrushPreviewProvider must mark blocking bush tile is_invalid=true");

    require(!ctrl.applyBrush(bushPos) && !bushTile->hasOptionalBorder() &&
                !tileHasItem(bushTile, 4469),
            "plain OptionalBorderBrush click must skip blocking bush tile");

    // Shift (without Alt) must STILL block on bush tile in preview, click, and Shift-drag
    preview.updateCursor(bushPos);
    preview.updateModifiers(Modifiers::Shift);
    preview.prepare();
    bool sawShiftInvalid = false;
    for (const auto &pt : preview.getPreviewTiles()) {
      if (pt.relativePosition == Position{0, 0, 0} && pt.is_invalid) {
        sawShiftInvalid = true;
      }
    }
    require(sawShiftInvalid,
            "OptionalBorder preview with Shift (without Alt) must keep bush tile is_invalid=true");
    require(!ctrl.applyBrush(bushPos, Modifiers::Shift) &&
                !bushTile->hasOptionalBorder() && !tileHasItem(bushTile, 4469),
            "OptionalBorder click with Shift (without Alt) must still skip blocking bush tile");
    ctrl.beginStroke(Modifiers::Shift, false);
    ctrl.continueStroke(openPos);
    ctrl.continueStroke(bushPos);
    ctrl.endStroke();
    require(!bushTile->hasOptionalBorder() && !tileHasItem(bushTile, 4469),
            "Shift-drag OptionalBorder stroke must still skip blocking bush tile");
    require(openTile->hasOptionalBorder(),
            "Shift-drag OptionalBorder stroke must still paint adjacent unblocked tile");

    // Holding Alt (forcePlace=true) overrides blocking guard in both preview and commit
    require(opt->canDraw(map, bushPos, true),
            "OptionalBorderBrush::canDraw(forcePlace=true) must allow bush override");
    preview.updateModifiers(Modifiers::Alt);
    preview.prepare();
    const auto forcedPreview = preview.getPreviewTiles();
    require(!forcedPreview.empty(), "Alt-forced OptionalBorder preview must not be empty");
    for (const auto &pt : forcedPreview) {
      require(!pt.is_invalid,
              "AutoborderBrushPreviewProvider with Modifiers::Alt must clear is_invalid");
    }
    require(ctrl.applyBrush(bushPos, Modifiers::Alt) &&
                bushTile->hasOptionalBorder() && tileHasItem(bushTile, 4469),
            "Alt-forced OptionalBorderBrush click must place rock border 4469");

    // Non-blocking grass tuft must remain allowed on plain click (no Alt needed)
    require(opt->canDraw(map, tuftPos, false),
            "OptionalBorderBrush must allow tile with non-blocking grass tuft");
    preview.updateCursor(tuftPos);
    preview.updateModifiers(0);
    preview.prepare();
    for (const auto &pt : preview.getPreviewTiles()) {
      require(!pt.is_invalid,
              "non-blocking grass tuft preview must not be marked invalid");
    }
    require(ctrl.applyBrush(tuftPos) && tuftTile->hasOptionalBorder() &&
                tileHasItem(tuftTile, 4469),
            "plain OptionalBorderBrush click must succeed on non-blocking tuft tile");

    // ClientDataService == nullptr fallback must stay safe (no crash, allows optional border)
    BrushSystem sysNull;
    auto &regNull = sysNull.getRegistry();
    regNull.registerBorderTemplate(29, makeUniformBlock(4468, 0, true));
    auto *grassNull = addSimpleGround(regNull, "opt_null_grass", 100, 10);
    auto *mtnNull = addSimpleGround(regNull, "opt_null_mtn", 101, 50);
    mtnNull->setOptionalBorder(*regNull.getBorderTemplate(29), false);

    ChunkedMap mapNull;
    mapNull.createNew(12, 12, 1098);
    const Position nullPos{5, 5, 7};
    drawGround(mapNull, regNull, mtnNull, {5, 4, 7}, nullptr);
    drawGround(mapNull, regNull, grassNull, nullPos, nullptr);
    auto *nullTile = mapNull.getTile(nullPos);
    nullTile->addItem(regNull.createItem(2767));

    Domain::History::HistoryManager histNull;
    Services::Preview::PreviewService previewNull;
    auto &ctrlNull = sysNull.getController();
    ctrlNull.initialize(&mapNull, &histNull, nullptr);
    ctrlNull.setPreviewService(&previewNull);
    sysNull.getSettingsService().setBrushSizeAxes(1, 1);
    ::TestHarness::setTestBrush(ctrlNull, ctrlNull.getOptionalBorderBrush());

    const auto *optNull = ctrlNull.getOptionalBorderBrush();
    require(optNull && optNull->canDraw(mapNull, nullPos, false),
            "OptionalBorderBrush::canDraw with null ClientDataService must fall back safely");
    previewNull.updateCursor(nullPos);
    previewNull.updateModifiers(0);
    previewNull.prepare();
    const auto nullPreview = previewNull.getPreviewTiles();
    require(!nullPreview.empty(),
            "OptionalBorder preview with null ClientDataService must still produce tiles");
    for (const auto &pt : nullPreview) {
      require(!pt.is_invalid,
              "OptionalBorder preview with null ClientDataService must not falsely flag invalid");
    }
    require(ctrlNull.applyBrush(nullPos) && nullTile->hasOptionalBorder() &&
                tileHasItem(nullTile, 4469),
            "OptionalBorderBrush click with null ClientDataService must safely place rock 4469");
  }
}

} // namespace GroundFixesTestHelpers
