#pragma once

namespace {
void requireGroundBorderMissingAlignDefaultsOuter(const fs::path &tempDir) {
  const fs::path brushPath = tempDir / "ground_missing_align.xml";
  writeTextFile(
      brushPath,
      R"xml(<brushes>
  <brush name="missing-align-low" type="ground" lookid="61010" z-order="1">
    <item id="61010" />
  </brush>
  <brush name="missing-align-high" type="ground" lookid="61011" z-order="2">
    <item id="61011" />
    <border to="missing-align-low">
      <borderitem edge="n" id="61012" />
    </border>
  </brush>
</brushes>)xml");

  MapEditor::Brushes::BrushRegistry localRegistry;
  MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
  require(reader.loadFile(brushPath), "missing-align ground brush XML failed");

  auto *lowBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("missing-align-low"));
  auto *highBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("missing-align-high"));
  require(lowBrush != nullptr && highBrush != nullptr,
          "missing-align ground brushes did not load");

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position north{8, 7, 7};
  const MapEditor::Domain::Position center{8, 8, 7};

  MapEditor::Brushes::DrawContext ctx;
  ctx.brushRegistry = &localRegistry;
  ctx.ownerBrushId = localRegistry.getBrushId(highBrush);
  highBrush->draw(map, map.getOrCreateTile(north), ctx);

  ctx.ownerBrushId = localRegistry.getBrushId(lowBrush);
  lowBrush->draw(map, map.getOrCreateTile(center), ctx);

  const auto *centerTile = map.getTile(center);
  require(centerTile != nullptr && tileContainsItemId(*centerTile, 61012),
          "missing align on ground border did not default to outer");
}

void requireGroundBorderZOrderMatchesRme(const fs::path &tempDir) {
  const fs::path brushPath = tempDir / "ground_z_order.xml";
  writeTextFile(
      brushPath,
      R"xml(<brushes>
  <brush name="z-low" type="ground" lookid="62010" z-order="1">
    <item id="62010" />
    <border align="inner" to="z-high">
      <borderitem edge="n" id="62012" />
    </border>
    <border align="outer" to="z-high">
      <borderitem edge="n" id="62013" />
    </border>
  </brush>
  <brush name="z-high" type="ground" lookid="62011" z-order="2">
    <item id="62011" />
    <border align="inner" to="z-low">
      <borderitem edge="n" id="62014" />
    </border>
    <border align="outer" to="z-low">
      <borderitem edge="n" id="62015" />
    </border>
  </brush>
</brushes>)xml");

  MapEditor::Brushes::BrushRegistry localRegistry;
  MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
  require(reader.loadFile(brushPath), "z-order ground brush XML failed");

  auto *lowBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("z-low"));
  auto *highBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("z-high"));
  require(lowBrush != nullptr && highBrush != nullptr,
          "z-order ground brushes did not load");

  auto paint = [&](MapEditor::Domain::ChunkedMap &map,
                   MapEditor::Brushes::GroundBrush &brush,
                   const MapEditor::Domain::Position &pos) {
    MapEditor::Brushes::DrawContext ctx;
    ctx.brushRegistry = &localRegistry;
    ctx.ownerBrushId = localRegistry.getBrushId(&brush);
    brush.draw(map, map.getOrCreateTile(pos), ctx);
  };

  {
    MapEditor::Domain::ChunkedMap map;
    map.createNew(16, 16, 1098);
    const MapEditor::Domain::Position north{8, 7, 7};
    const MapEditor::Domain::Position center{8, 8, 7};
    paint(map, *highBrush, north);
    paint(map, *lowBrush, center);

    const auto *centerTile = map.getTile(center);
    require(centerTile != nullptr && tileContainsItemId(*centerTile, 62012),
            "low-center/high-neighbor should prefer low inner border");
    require(!tileContainsItemId(*centerTile, 62015),
            "low-center/high-neighbor used high outer before low inner");
  }

  {
    MapEditor::Domain::ChunkedMap map;
    map.createNew(16, 16, 1098);
    const MapEditor::Domain::Position north{8, 7, 7};
    const MapEditor::Domain::Position center{8, 8, 7};
    paint(map, *lowBrush, north);
    paint(map, *highBrush, center);

    const auto *centerTile = map.getTile(center);
    require(centerTile != nullptr && tileContainsItemId(*centerTile, 62014),
            "high-center/low-neighbor should use high inner border");
    require(!tileContainsItemId(*centerTile, 62013),
            "high-center/low-neighbor used low outer before high inner");
  }
}

void requireGroundFriendEnemySemanticsMatchRme(const fs::path &tempDir) {
  const fs::path brushPath = tempDir / "ground_friend_enemy.xml";
  writeTextFile(
      brushPath,
      R"xml(<brushes>
  <brush name="friend-owner" type="ground" lookid="63010" z-order="1">
    <item id="63010" />
    <friend name="friend-target" />
  </brush>
  <brush name="friend-target" type="ground" lookid="63011" z-order="2">
    <item id="63011" />
    <border align="inner" to="friend-owner">
      <borderitem edge="n" id="63012" />
    </border>
  </brush>
  <brush name="enemy-owner" type="ground" lookid="63020" z-order="1">
    <item id="63020" />
    <enemy name="blocked-target" />
  </brush>
  <brush name="friendly-target" type="ground" lookid="63021" z-order="2">
    <item id="63021" />
    <border align="inner" to="enemy-owner">
      <borderitem edge="n" id="63022" />
    </border>
  </brush>
  <brush name="blocked-target" type="ground" lookid="63023" z-order="2">
    <item id="63023" />
    <border align="inner" to="enemy-owner">
      <borderitem edge="n" id="63024" />
    </border>
  </brush>
  <brush name="enemy-all-owner" type="ground" lookid="63030" z-order="1">
    <item id="63030" />
    <enemy name="all" />
  </brush>
  <brush name="enemy-all-target" type="ground" lookid="63031" z-order="2">
    <item id="63031" />
    <border align="inner" to="enemy-all-owner">
      <borderitem edge="n" id="63032" />
    </border>
  </brush>
  <brush name="clear-owner" type="ground" lookid="63040" z-order="1">
    <item id="63040" />
    <friend name="all" />
    <clear_friends />
  </brush>
  <brush name="clear-target" type="ground" lookid="63041" z-order="2">
    <item id="63041" />
    <border align="inner" to="clear-owner">
      <borderitem edge="n" id="63042" />
    </border>
  </brush>
</brushes>)xml");

  MapEditor::Brushes::BrushRegistry localRegistry;
  MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
  require(reader.loadFile(brushPath), "friend/enemy ground brush XML failed");

  auto getGround = [&](std::string_view name) -> MapEditor::Brushes::GroundBrush * {
    auto *brush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush(std::string(name)));
    require(brush != nullptr,
            std::string(name).append(" ground brush did not load"));
    return brush;
  };

  auto setOptionalBorder = [](MapEditor::Brushes::GroundBrush &brush,
                              uint16_t itemId) {
    MapEditor::Brushes::BorderBlock optionalBorder;
    optionalBorder.addItem(EdgeType::N, itemId, 1);
    brush.setOptionalBorder(std::move(optionalBorder), false);
  };

  setOptionalBorder(*getGround("friend-owner"), 63110);
  setOptionalBorder(*getGround("enemy-owner"), 63120);
  setOptionalBorder(*getGround("enemy-all-owner"), 63130);
  setOptionalBorder(*getGround("clear-owner"), 63140);

  auto paint = [&](MapEditor::Domain::ChunkedMap &map,
                   MapEditor::Brushes::GroundBrush &brush,
                   const MapEditor::Domain::Position &pos) {
    MapEditor::Brushes::DrawContext ctx;
    ctx.brushRegistry = &localRegistry;
    ctx.ownerBrushId = localRegistry.getBrushId(&brush);
    brush.draw(map, map.getOrCreateTile(pos), ctx);
  };

  auto requireScenario = [&](std::string_view ownerName,
                             std::string_view targetName,
                             uint16_t borderItemId, bool shouldHaveBorder,
                             std::string_view label) {
    MapEditor::Domain::ChunkedMap map;
    map.createNew(16, 16, 1098);
    const MapEditor::Domain::Position north{8, 7, 7};
    const MapEditor::Domain::Position center{8, 8, 7};
    paint(map, *getGround(ownerName), north);
    paint(map, *getGround(targetName), center);

    const auto *centerTile = map.getTile(center);
    const bool hasBorder =
        centerTile && tileContainsItemId(*centerTile, borderItemId);
    require(hasBorder == shouldHaveBorder, label);
  };

  requireScenario("friend-owner", "friend-target", 63012, false,
                  "named friend should suppress normal border");
  requireScenario("enemy-owner", "friendly-target", 63022, false,
                  "named enemy should make unlisted targets friendly");
  requireScenario("enemy-owner", "blocked-target", 63024, true,
                  "named enemy target should still receive normal border");
  requireScenario("enemy-all-owner", "enemy-all-target", 63032, true,
                  "enemy all should make every target non-friendly");
  requireScenario("clear-owner", "clear-target", 63042, true,
                  "clear_friends should remove previous friend all");
}

void requireGroundInlineOptionalBorderXml(const fs::path &tempDir) {
  const fs::path brushPath = tempDir / "ground_inline_optional.xml";
  writeTextFile(
      brushPath,
      R"xml(<brushes>
  <brush name="inline-optional-owner" type="ground" lookid="64010" z-order="1">
    <item id="64010" />
    <friend name="inline-optional-target" />
    <optional ground_equivalent="64010">
      <borderitem edge="n" id="64012" />
    </optional>
  </brush>
  <brush name="inline-optional-target" type="ground" lookid="64011" z-order="2">
    <item id="64011" />
    <border align="inner" to="inline-optional-owner">
      <borderitem edge="n" id="64013" />
    </border>
  </brush>
</brushes>)xml");

  MapEditor::Brushes::BrushRegistry localRegistry;
  MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
  require(reader.loadFile(brushPath), "inline optional ground brush XML failed");

  auto *ownerBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("inline-optional-owner"));
  auto *targetBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("inline-optional-target"));
  require(ownerBrush != nullptr && targetBrush != nullptr,
          "inline optional ground brushes did not load");

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position north{8, 7, 7};
  const MapEditor::Domain::Position center{8, 8, 7};

  auto paint = [&](MapEditor::Brushes::GroundBrush &brush,
                   const MapEditor::Domain::Position &pos) {
    MapEditor::Brushes::DrawContext ctx;
    ctx.brushRegistry = &localRegistry;
    ctx.ownerBrushId = localRegistry.getBrushId(&brush);
    brush.draw(map, map.getOrCreateTile(pos), ctx);
  };

  paint(*ownerBrush, north);
  paint(*targetBrush, center);

  auto *centerTile = map.getTile(center);
  require(centerTile != nullptr, "inline optional target tile missing");
  centerTile->setOptionalBorder(true);
  targetBrush->rebuildTile(map, center);

  require(tileContainsItemId(*centerTile, 64012),
          "inline optional ground_equivalent border item was not placed");
  require(!tileContainsItemId(*centerTile, 64013),
          "friendly inline optional border should suppress normal border");
}

void requireGroundOuterZilchMaterializesEmptyTile(const fs::path &tempDir) {
  const fs::path brushPath = tempDir / "ground_outer_zilch.xml";
  writeTextFile(
      brushPath,
      R"xml(<brushes>
  <brush name="outer-zilch-owner" type="ground" lookid="64500" z-order="10">
    <item id="64500" />
    <border align="outer" to="none" id="6451" />
  </brush>
</brushes>)xml");

  MapEditor::Brushes::BrushRegistry localRegistry;
  MapEditor::Brushes::BorderBlock borderBlock;
  borderBlock.addItem(EdgeType::N, 64510, 1);
  localRegistry.registerBorderTemplate(6451, std::move(borderBlock));

  MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
  require(reader.loadFile(brushPath),
          "outer-zilch ground brush XML failed");

  auto *ownerBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("outer-zilch-owner"));
  require(ownerBrush != nullptr, "outer-zilch ground brush did not load");

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position north{8, 7, 7};
  const MapEditor::Domain::Position center{8, 8, 7};

  MapEditor::Brushes::DrawContext ctx;
  ctx.brushRegistry = &localRegistry;
  ctx.ownerBrushId = localRegistry.getBrushId(ownerBrush);
  ownerBrush->draw(map, map.getOrCreateTile(north), ctx);

  const auto *centerTile = map.getTile(center);
  require(centerTile != nullptr && !centerTile->hasGround(),
          "outer-zilch border did not materialize an empty target tile");
  require(tileContainsItemId(*centerTile, 64510),
          "outer-zilch border item was not placed on the empty target tile");
}

void requireGroundClearBordersMatchesRme(const fs::path &tempDir) {
  auto registerTemplate = [](MapEditor::Brushes::BrushRegistry &registry,
                             uint32_t templateId, uint16_t itemId,
                             EdgeType edge) {
    MapEditor::Brushes::BorderBlock block;
    block.addItem(edge, itemId, 1);
    registry.registerBorderTemplate(templateId, std::move(block));
  };

  const fs::path brushPath = tempDir / "ground_clear_borders.xml";
  writeTextFile(
      brushPath,
      R"xml(<brushes>
  <brush name="clear-border-owner" type="ground" lookid="64600" z-order="10">
    <item id="64600" />
    <border align="inner" to="clear-border-north" id="6461" />
    <clear_borders />
    <border align="inner" to="clear-border-east" id="6462" />
  </brush>
  <brush name="clear-border-north" type="ground" lookid="64601" z-order="1">
    <item id="64601" />
  </brush>
  <brush name="clear-border-east" type="ground" lookid="64602" z-order="1">
    <item id="64602" />
  </brush>
</brushes>)xml");

  MapEditor::Brushes::BrushRegistry localRegistry;
  registerTemplate(localRegistry, 6461, 64610, EdgeType::N);
  registerTemplate(localRegistry, 6462, 64620, EdgeType::E);
  MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
  require(reader.loadFile(brushPath), "clear_borders ground brush XML failed");

  auto *ownerBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("clear-border-owner"));
  auto *northBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("clear-border-north"));
  auto *eastBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("clear-border-east"));
  require(ownerBrush != nullptr && northBrush != nullptr && eastBrush != nullptr,
          "clear_borders ground brushes did not load");
  require(localRegistry.getBrushForItem(64610) != ownerBrush,
          "clear_borders left cleared border item bound to owner brush");

  auto paint = [](MapEditor::Domain::ChunkedMap &map,
                  MapEditor::Brushes::BrushRegistry &registry,
                  MapEditor::Brushes::GroundBrush &brush,
                  const MapEditor::Domain::Position &pos) {
    MapEditor::Brushes::DrawContext ctx;
    ctx.brushRegistry = &registry;
    ctx.ownerBrushId = registry.getBrushId(&brush);
    brush.draw(map, map.getOrCreateTile(pos), ctx);
  };

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position north{8, 7, 7};
  const MapEditor::Domain::Position center{8, 8, 7};
  const MapEditor::Domain::Position east{9, 8, 7};

  paint(map, localRegistry, *northBrush, north);
  paint(map, localRegistry, *eastBrush, east);
  paint(map, localRegistry, *ownerBrush, center);

  const auto *centerTile = map.getTile(center);
  require(centerTile != nullptr && !tileContainsItemId(*centerTile, 64610),
          "clear_borders did not remove the earlier border rule");
  require(tileContainsItemId(*centerTile, 64620),
          "clear_borders prevented later border rules from applying");
}

} // namespace
