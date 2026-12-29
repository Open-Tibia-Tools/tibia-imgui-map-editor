#pragma once

namespace {
void requireGroundTerrainPlacementUsesGroundEquivalent(const fs::path &tempDir) {
  const fs::path brushPath = tempDir / "ground_terrain_equivalent.xml";
  writeTextFile(
      brushPath,
      R"xml(<brushes>
  <brush name="terrain-equivalent-owner" type="ground" lookid="64700" z-order="10">
    <item id="64710" />
    <border align="inner" ground_equivalent="64700">
      <borderitem edge="n" id="64710" />
    </border>
  </brush>
  <brush name="terrain-template-equivalent-owner" type="ground" lookid="64700" z-order="10">
    <item id="64720" />
    <border align="inner" id="6471" ground_equivalent="64700" />
  </brush>
</brushes>)xml");

  MapEditor::Brushes::BrushRegistry localRegistry;
  MapEditor::Brushes::BorderBlock templateBlock;
  templateBlock.addItem(EdgeType::N, 64720, 1);
  localRegistry.registerBorderTemplate(6471, std::move(templateBlock));

  MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
  require(reader.loadFile(brushPath),
          "terrain-equivalent ground brush XML failed");

  auto *ownerBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("terrain-equivalent-owner"));
  auto *templateOwnerBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("terrain-template-equivalent-owner"));
  require(ownerBrush != nullptr,
          "terrain-equivalent ground brush did not load");
  require(templateOwnerBrush != nullptr,
          "terrain template-equivalent ground brush did not load");

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position center{8, 8, 7};
  const MapEditor::Domain::Position east{9, 8, 7};

  MapEditor::Brushes::DrawContext ctx;
  ctx.brushRegistry = &localRegistry;
  ctx.ownerBrushId = localRegistry.getBrushId(ownerBrush);
  ownerBrush->draw(map, map.getOrCreateTile(center), ctx);

  const auto *centerTile = map.getTile(center);
  require(centerTile != nullptr && centerTile->hasGround(),
          "terrain-equivalent draw did not place ground");
  require(centerTile->getGround()->getServerId() == 64700,
          "terrain-equivalent draw did not convert border item to base ground");
  require(!tileContainsItemId(*centerTile, 64710),
          "terrain-equivalent draw left the border item on the tile");

  ctx.ownerBrushId = localRegistry.getBrushId(templateOwnerBrush);
  templateOwnerBrush->draw(map, map.getOrCreateTile(east), ctx);

  const auto *eastTile = map.getTile(east);
  require(eastTile != nullptr && eastTile->hasGround(),
          "terrain template-equivalent draw did not place ground");
  require(eastTile->getGround()->getServerId() == 64700,
          "terrain template-equivalent draw did not convert border item to base ground");
  require(!tileContainsItemId(*eastTile, 64720),
          "terrain template-equivalent draw left the border item on the tile");
}

void requireGroundSpecificCaseBorderActions(const fs::path &tempDir) {
  auto registerTemplate = [](MapEditor::Brushes::BrushRegistry &registry,
                             uint32_t templateId, uint16_t itemId,
                             EdgeType edge, uint16_t group = 0) {
    MapEditor::Brushes::BorderBlock block;
    block.setGroup(group);
    block.addItem(edge, itemId, 1);
    registry.registerBorderTemplate(templateId, std::move(block));
  };

  auto paint = [](MapEditor::Domain::ChunkedMap &map,
                  MapEditor::Brushes::BrushRegistry &registry,
                  MapEditor::Brushes::GroundBrush &brush,
                  const MapEditor::Domain::Position &pos) {
    MapEditor::Brushes::DrawContext ctx;
    ctx.brushRegistry = &registry;
    ctx.ownerBrushId = registry.getBrushId(&brush);
    brush.draw(map, map.getOrCreateTile(pos), ctx);
  };

  {
    const fs::path brushPath = tempDir / "ground_specific_replace.xml";
    writeTextFile(
        brushPath,
        R"xml(<brushes>
  <brush name="specific-replace-owner" type="ground" lookid="65000" z-order="10">
    <item id="65000" />
    <border align="inner" to="specific-replace-north" id="6501">
      <specific>
        <conditions>
          <match_border id="6501" edge="n" />
          <match_border id="6502" edge="e" />
        </conditions>
        <actions>
          <replace_border id="6502" edge="e" with="65099" />
        </actions>
      </specific>
    </border>
    <border align="inner" to="specific-replace-east" id="6502" />
  </brush>
  <brush name="specific-replace-north" type="ground" lookid="65001" z-order="1">
    <item id="65001" />
  </brush>
  <brush name="specific-replace-east" type="ground" lookid="65002" z-order="1">
    <item id="65002" />
  </brush>
</brushes>)xml");

    MapEditor::Brushes::BrushRegistry localRegistry;
    registerTemplate(localRegistry, 6501, 65010, EdgeType::N);
    registerTemplate(localRegistry, 6502, 65020, EdgeType::E);
    MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
    require(reader.loadFile(brushPath),
            "specific replace ground brush XML failed");

    auto *ownerBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-replace-owner"));
    auto *northBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-replace-north"));
    auto *eastBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-replace-east"));
    require(ownerBrush != nullptr && northBrush != nullptr && eastBrush != nullptr,
            "specific replace ground brushes did not load");

    MapEditor::Domain::ChunkedMap map;
    map.createNew(16, 16, 1098);
    const MapEditor::Domain::Position north{8, 7, 7};
    const MapEditor::Domain::Position center{8, 8, 7};
    const MapEditor::Domain::Position east{9, 8, 7};
    paint(map, localRegistry, *northBrush, north);
    paint(map, localRegistry, *eastBrush, east);
    paint(map, localRegistry, *ownerBrush, center);

    const auto *centerTile = map.getTile(center);
    require(centerTile != nullptr && tileContainsItemId(*centerTile, 65099),
            "specific replace_border did not place replacement item");
    require(!tileContainsItemId(*centerTile, 65020),
            "specific replace_border left the replaced border item");
    require(!tileContainsItemId(*centerTile, 65010),
            "specific replace_border did not delete the other matched border");
  }

  {
    const fs::path brushPath = tempDir / "ground_specific_delete.xml";
    writeTextFile(
        brushPath,
        R"xml(<brushes>
  <brush name="specific-delete-owner" type="ground" lookid="65100" z-order="10">
    <item id="65100" />
    <border align="inner" to="specific-delete-north" id="6511">
      <specific>
        <conditions>
          <match_border id="6511" edge="n" />
          <match_border id="6512" edge="e" />
        </conditions>
        <actions>
          <delete_borders />
        </actions>
      </specific>
    </border>
    <border align="inner" to="specific-delete-east" id="6512" />
  </brush>
  <brush name="specific-delete-north" type="ground" lookid="65101" z-order="1">
    <item id="65101" />
  </brush>
  <brush name="specific-delete-east" type="ground" lookid="65102" z-order="1">
    <item id="65102" />
  </brush>
</brushes>)xml");

    MapEditor::Brushes::BrushRegistry localRegistry;
    registerTemplate(localRegistry, 6511, 65110, EdgeType::N);
    registerTemplate(localRegistry, 6512, 65120, EdgeType::E);
    MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
    require(reader.loadFile(brushPath),
            "specific delete ground brush XML failed");

    auto *ownerBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-delete-owner"));
    auto *northBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-delete-north"));
    auto *eastBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-delete-east"));
    require(ownerBrush != nullptr && northBrush != nullptr && eastBrush != nullptr,
            "specific delete ground brushes did not load");

    MapEditor::Domain::ChunkedMap map;
    map.createNew(16, 16, 1098);
    const MapEditor::Domain::Position north{8, 7, 7};
    const MapEditor::Domain::Position center{8, 8, 7};
    const MapEditor::Domain::Position east{9, 8, 7};
    paint(map, localRegistry, *northBrush, north);
    paint(map, localRegistry, *eastBrush, east);
    paint(map, localRegistry, *ownerBrush, center);

    const auto *centerTile = map.getTile(center);
    require(centerTile != nullptr && !tileContainsItemId(*centerTile, 65110) &&
                !tileContainsItemId(*centerTile, 65120),
            "specific delete_borders did not remove matched borders");
  }

  {
    const fs::path brushPath = tempDir / "ground_specific_group.xml";
    writeTextFile(
        brushPath,
        R"xml(<brushes>
  <brush name="specific-group-owner" type="ground" lookid="65200" z-order="10">
    <item id="65200" />
    <border align="inner" to="specific-group-north" id="6521">
      <specific>
        <conditions>
          <match_group group="1" edge="n" />
          <match_border id="6522" edge="e" />
        </conditions>
        <actions>
          <replace_border id="6522" edge="e" with="65299" />
        </actions>
      </specific>
    </border>
    <border align="inner" to="specific-group-east" id="6522" />
  </brush>
  <brush name="specific-group-north" type="ground" lookid="65201" z-order="1">
    <item id="65201" />
  </brush>
  <brush name="specific-group-east" type="ground" lookid="65202" z-order="1">
    <item id="65202" />
  </brush>
</brushes>)xml");

    MapEditor::Brushes::BrushRegistry localRegistry;
    registerTemplate(localRegistry, 6521, 65210, EdgeType::N, 1);
    registerTemplate(localRegistry, 6522, 65220, EdgeType::E);
    MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
    require(reader.loadFile(brushPath),
            "specific group ground brush XML failed");

    auto *ownerBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-group-owner"));
    auto *northBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-group-north"));
    auto *eastBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-group-east"));
    require(ownerBrush != nullptr && northBrush != nullptr && eastBrush != nullptr,
            "specific group ground brushes did not load");

    MapEditor::Domain::ChunkedMap map;
    map.createNew(16, 16, 1098);
    const MapEditor::Domain::Position north{8, 7, 7};
    const MapEditor::Domain::Position center{8, 8, 7};
    const MapEditor::Domain::Position east{9, 8, 7};
    paint(map, localRegistry, *northBrush, north);
    paint(map, localRegistry, *eastBrush, east);
    paint(map, localRegistry, *ownerBrush, center);

    const auto *centerTile = map.getTile(center);
    require(centerTile != nullptr && tileContainsItemId(*centerTile, 65299),
            "specific match_group did not enable replacement action");
    require(tileContainsItemId(*centerTile, 65210),
            "specific match_group should keep the group-matched border");
    require(!tileContainsItemId(*centerTile, 65220),
            "specific match_group replacement left the replaced border item");
  }

  {
    const fs::path brushPath = tempDir / "ground_specific_replace_item.xml";
    writeTextFile(
        brushPath,
        R"xml(<brushes>
  <brush name="specific-replace-item-owner" type="ground" lookid="65300" z-order="10">
    <item id="65300" />
    <border align="inner" to="specific-replace-item-east" id="6531">
      <specific>
        <conditions>
          <match_border id="6531" edge="e" />
        </conditions>
        <actions>
          <replace_item id="65310" with="65399" />
        </actions>
      </specific>
    </border>
  </brush>
  <brush name="specific-replace-item-east" type="ground" lookid="65301" z-order="1">
    <item id="65301" />
  </brush>
</brushes>)xml");

    MapEditor::Brushes::BrushRegistry localRegistry;
    registerTemplate(localRegistry, 6531, 65310, EdgeType::E);
    MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
    require(reader.loadFile(brushPath),
            "specific replace_item ground brush XML failed");

    auto *ownerBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-replace-item-owner"));
    auto *eastBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-replace-item-east"));
    require(ownerBrush != nullptr && eastBrush != nullptr,
            "specific replace_item ground brushes did not load");

    MapEditor::Domain::ChunkedMap map;
    map.createNew(16, 16, 1098);
    const MapEditor::Domain::Position center{8, 8, 7};
    const MapEditor::Domain::Position east{9, 8, 7};
    paint(map, localRegistry, *eastBrush, east);
    paint(map, localRegistry, *ownerBrush, center);

    const auto *centerTile = map.getTile(center);
    require(centerTile != nullptr && tileContainsItemId(*centerTile, 65399),
            "specific replace_item did not place replacement item");
    require(!tileContainsItemId(*centerTile, 65310),
            "specific replace_item left the replaced item");
  }

  {
    const fs::path brushPath = tempDir / "ground_specific_keep_border.xml";
    writeTextFile(
        brushPath,
        R"xml(<brushes>
  <brush name="specific-keep-owner" type="ground" lookid="65400" z-order="10">
    <item id="65400" />
    <border align="inner" to="specific-keep-north" id="6541">
      <specific keep_border="true">
        <conditions>
          <match_border id="6541" edge="n" />
          <match_border id="6542" edge="e" />
        </conditions>
        <actions>
          <replace_border id="6542" edge="e" with="65499" />
        </actions>
      </specific>
    </border>
    <border align="inner" to="specific-keep-east" id="6542" />
  </brush>
  <brush name="specific-keep-north" type="ground" lookid="65401" z-order="1">
    <item id="65401" />
  </brush>
  <brush name="specific-keep-east" type="ground" lookid="65402" z-order="1">
    <item id="65402" />
  </brush>
</brushes>)xml");

    MapEditor::Brushes::BrushRegistry localRegistry;
    registerTemplate(localRegistry, 6541, 65410, EdgeType::N);
    registerTemplate(localRegistry, 6542, 65420, EdgeType::E);
    MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
    require(reader.loadFile(brushPath),
            "specific keep_border ground brush XML failed");

    auto *ownerBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-keep-owner"));
    auto *northBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-keep-north"));
    auto *eastBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
        localRegistry.getBrush("specific-keep-east"));
    require(ownerBrush != nullptr && northBrush != nullptr && eastBrush != nullptr,
            "specific keep_border ground brushes did not load");

    MapEditor::Domain::ChunkedMap map;
    map.createNew(16, 16, 1098);
    const MapEditor::Domain::Position north{8, 7, 7};
    const MapEditor::Domain::Position center{8, 8, 7};
    const MapEditor::Domain::Position east{9, 8, 7};
    paint(map, localRegistry, *northBrush, north);
    paint(map, localRegistry, *eastBrush, east);
    paint(map, localRegistry, *ownerBrush, center);

    const auto *centerTile = map.getTile(center);
    require(centerTile != nullptr && tileContainsItemId(*centerTile, 65499),
            "specific keep_border did not place replacement item");
    require(tileContainsItemId(*centerTile, 65410),
            "specific keep_border did not keep the other matched border");
    require(!tileContainsItemId(*centerTile, 65420),
            "specific keep_border left the replaced border item");
  }
}

} // namespace
