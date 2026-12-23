#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

namespace {

inline void requireAutoborderGroundParity() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  auto makeBrush = [](BrushRegistry &reg, std::string name, uint16_t gid, int z) {
    auto b = std::make_unique<GroundBrush>(std::move(name), gid, reg);
    b->setZOrder(z);
    b->addGroundItem(gid, 10);
    auto *raw = b.get();
    reg.addBrush(std::move(b));
    return raw;
  };
  auto addRule = [](BrushRegistry &reg, GroundBrush *b, uint32_t tplId, bool outer,
                    std::initializer_list<std::pair<EdgeType, uint32_t>> edges,
                    std::string target = {}) {
    BorderBlock blk;
    blk.setTemplateId(tplId);
    for (const auto &[e, id] : edges) blk.addItem(e, id, 1);
    reg.registerBorderTemplate(tplId, blk);
    b->addBorderRule({.block = blk, .outer = outer, .targetName = std::move(target)});
  };

  // 1. Exact outer border z-order ascending stacking before non-border prop
  //    and inner border rule precedence over neighbor outer border rule.
  {
    BrushRegistry reg;
    auto *baseB = makeBrush(reg, "gp_base", 1000, 10);
    auto *midB = makeBrush(reg, "gp_mid", 1001, 20);
    auto *highB = makeBrush(reg, "gp_high", 1002, 30);
    auto *innerB = makeBrush(reg, "gp_inner", 1100, 5);
    addRule(reg, midB, 970, true, {{EdgeType::N, 2001}, {EdgeType::W, 2004}, {EdgeType::DNW, 2005}});
    addRule(reg, highB, 971, true, {{EdgeType::N, 3001}, {EdgeType::S, 3002}, {EdgeType::E, 3003}, {EdgeType::DSE, 3005}});
    addRule(reg, innerB, 972, false, {{EdgeType::N, 4101}}, "gp_high");

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    auto ctx = [&](const GroundBrush *b) {
      return DrawContext{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(b)};
    };
    auto *center = map.getOrCreateTile({5, 5, 7});
    baseB->draw(map, center, ctx(baseB));
    center->addItem(std::make_unique<Item>(9999));
    midB->draw(map, map.getOrCreateTile({5, 4, 7}), ctx(midB));
    midB->draw(map, map.getOrCreateTile({4, 5, 7}), ctx(midB));
    highB->draw(map, map.getOrCreateTile({5, 6, 7}), ctx(highB));
    highB->draw(map, map.getOrCreateTile({6, 5, 7}), ctx(highB));
    require(tileItemIds(map.getTile({5, 5, 7})) == std::vector<uint32_t>{1000, 2005, 3005, 9999},
            "outer borders must stack ascending by zOrder (2005 < 3005) before prop 9999");

    innerB->draw(map, map.getOrCreateTile({12, 12, 7}), ctx(innerB));
    highB->draw(map, map.getOrCreateTile({12, 11, 7}), ctx(highB));
    require(tileItemIds(map.getTile({12, 12, 7})) == std::vector<uint32_t>{1100, 4101},
            "inner border rule (4101) must override neighbor outer rule (3001)");
  }

  // 2. pendingOverlayBorder inserts at top of border prefix (above 5050, below prop 9988).
  {
    Services::ClientDataService clientData;
    auto def = [](uint32_t sid, ItemGroup grp, uint16_t base = 0) {
      ItemType t; t.server_id = sid; t.client_id = sid; t.group = grp; t.border_base_ground_id = base;
      return t;
    };
    clientData.getMutableItemDefinitionStore().setItems({
        def(5100, ItemGroup::Ground), def(5101, ItemGroup::Ground, 5100),
        def(5102, ItemGroup::Ground), def(5103, ItemGroup::Ground),
        def(5050, ItemGroup::None), def(5299, ItemGroup::None), def(9988, ItemGroup::None),
    });
    BrushRegistry reg;
    reg.setClientDataService(&clientData);
    auto *gBase = makeBrush(reg, "ov_base", 5100, 10);
    auto *gLow = makeBrush(reg, "ov_low", 5102, 15);
    auto *gGe = makeBrush(reg, "ov_ge", 5103, 20);
    addRule(reg, gLow, 981, true, {{EdgeType::S, 5050}});

    BorderBlock geBlk;
    geBlk.setTemplateId(982);
    geBlk.setGroundEquivalent(5100);
    geBlk.addItem(EdgeType::N, 5101, 1);
    SpecificCaseBlock sc; sc.addMatchItem(5101); sc.addReplaceAction(5101, 5299);
    geBlk.addSpecificCase(sc);
    reg.registerBorderTemplate(982, geBlk);
    gGe->addBorderRule({.block = geBlk, .outer = true});

    ChunkedMap map; map.createNew(32, 32, 1098);
    auto ctx = [&](const GroundBrush *b) {
      return DrawContext{.clientData = &clientData, .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(b)};
    };
    auto *t = map.getOrCreateTile({20, 20, 7});
    gBase->draw(map, t, ctx(gBase));
    auto prop = std::make_unique<Item>(9988);
    prop->setType(clientData.getItemTypeByServerId(9988));
    t->addItem(std::move(prop));
    gLow->draw(map, map.getOrCreateTile({20, 21, 7}), ctx(gLow));
    gGe->draw(map, map.getOrCreateTile({20, 19, 7}), ctx(gGe));
    require(tileItemIds(map.getTile({20, 20, 7})) == std::vector<uint32_t>{5100, 5050, 5299, 9988},
            "pendingOverlayBorder (5299) must sit above border (5050) and below prop (9988)");
  }
}

} // namespace
