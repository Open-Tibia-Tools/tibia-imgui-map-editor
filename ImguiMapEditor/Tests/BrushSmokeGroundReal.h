#pragma once

namespace {
void requireRealDataGroundSpecificCaseStack(
    MapEditor::Brushes::BrushRegistry &registry) {
  auto *grassBrush = findGroundBrush(registry, "grass");
  auto *snowBrush = findGroundBrush(registry, "snow");
  auto *seaBrush = findGroundBrush(registry, "sea");
  require(grassBrush != nullptr && snowBrush != nullptr && seaBrush != nullptr,
          "real-data ground specific-case fixture brushes are missing");

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position north{8, 7, 7};
  const MapEditor::Domain::Position center{8, 8, 7};
  const MapEditor::Domain::Position east{9, 8, 7};

  paintGround(map, registry, *snowBrush, north);
  paintGround(map, registry, *seaBrush, east);
  paintGround(map, registry, *grassBrush, center);

  const auto *centerTile = map.getTile(center);
  require(centerTile != nullptr && tileContainsItemId(*centerTile, 6656),
          "real-data snow/sea specific case did not place replacement item");
  require(!tileContainsItemId(*centerTile, 4645),
          "real-data snow/sea specific case left the replaced sea border");
  require(!tileContainsItemId(*centerTile, 4737),
          "real-data snow/sea specific case left the matched snow border");
}

void requireRealDataSandSpecificCaseReplaceItem(
    MapEditor::Brushes::BrushRegistry &registry) {
  auto *sandBrush = findGroundBrush(registry, "sand");
  auto *seaBrush = findGroundBrush(registry, "sea");
  auto *grassBrush = findGroundBrush(registry, "grass");
  require(sandBrush != nullptr && seaBrush != nullptr && grassBrush != nullptr,
          "real-data sand specific-case fixture brushes are missing");

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position center{8, 8, 7};
  const MapEditor::Domain::Position east{9, 8, 7};
  const MapEditor::Domain::Position south{8, 9, 7};

  paintGround(map, registry, *grassBrush, east);
  paintGround(map, registry, *seaBrush, south);
  paintGround(map, registry, *sandBrush, center);

  const auto *centerTile = map.getTile(center);
  require(centerTile != nullptr && tileContainsItemId(*centerTile, 4661),
          "real-data sand specific case did not place replacement item");
  require(!tileContainsItemId(*centerTile, 4634),
          "real-data sand specific case left the replaced shoreline item");
  require(!tileContainsItemId(*centerTile, 4543),
          "real-data sand specific case did not delete the matched grass border " 
          "(match_border adds all template items to match set; without keep_border "
          "they are deleted per RME semantics)");
}

void requireRealDataFrozenMudSpecificCaseMatchGroup(
    MapEditor::Brushes::BrushRegistry &registry) {
  auto *frozenMudBrush = findGroundBrush(registry, "frozen mud");
  auto *seaBrush = findGroundBrush(registry, "sea");
  auto *grassBrush = findGroundBrush(registry, "grass");
  require(frozenMudBrush != nullptr && seaBrush != nullptr &&
              grassBrush != nullptr,
          "real-data frozen mud specific-case fixture brushes are missing");

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position center{8, 8, 7};
  const MapEditor::Domain::Position east{9, 8, 7};
  const MapEditor::Domain::Position south{8, 9, 7};

  paintGround(map, registry, *seaBrush, east);
  paintGround(map, registry, *grassBrush, south);
  paintGround(map, registry, *frozenMudBrush, center);

  const auto *centerTile = map.getTile(center);
  require(centerTile != nullptr && tileContainsItemId(*centerTile, 6664),
          "real-data frozen mud match_group case did not replace sea border");
  require(tileContainsItemId(*centerTile, 4544),
          "real-data frozen mud match_group case lost the matched group border");
  require(!tileContainsItemId(*centerTile, 6640),
          "real-data frozen mud match_group case left the replaced sea border");
}

void requireRealDataGroundOuterZilch(
    MapEditor::Brushes::BrushRegistry &registry) {
  auto *alternateGrassBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      registry.getBrush("grass (alternate border)"));
  require(alternateGrassBrush != nullptr,
          "real-data outer-zilch fixture brush is missing");

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position north{8, 7, 7};
  const MapEditor::Domain::Position center{8, 8, 7};

  MapEditor::Brushes::DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(alternateGrassBrush);
  alternateGrassBrush->draw(map, map.getOrCreateTile(north), ctx);

  const auto *centerTile = map.getTile(center);
  require(centerTile != nullptr && !centerTile->hasGround(),
          "real-data outer-zilch did not materialize a groundless tile");
  require(tileContainsItemId(*centerTile, 7653),
          "real-data outer-zilch did not place border id 120 north item");
}

void requireGroundMultiTileBatchedPlacement(const fs::path &tempDir) {
  const fs::path brushPath = tempDir / "ground_batch_multitile.xml";
  writeTextFile(
      brushPath,
      R"xml(<brushes>
  <brush name="batch-grass" type="ground" lookid="64050" z-order="10">
    <item id="64050" />
    <border align="inner" to="batch-dirt">
      <borderitem edge="n" id="64051" />
      <borderitem edge="e" id="64052" />
      <borderitem edge="s" id="64053" />
      <borderitem edge="w" id="64054" />
    </border>
    <border align="inner" to="none" id="1" />
  </brush>
  <brush name="batch-dirt" type="ground" lookid="64060" z-order="5">
    <item id="64060" />
  </brush>
</brushes>)xml");

  MapEditor::Brushes::BrushRegistry localRegistry;
  MapEditor::Brushes::BorderBlock zilchBlock;
  zilchBlock.addItem(EdgeType::N, 64071, 1);
  zilchBlock.addItem(EdgeType::E, 64072, 1);
  zilchBlock.addItem(EdgeType::S, 64073, 1);
  zilchBlock.addItem(EdgeType::W, 64074, 1);
  localRegistry.registerBorderTemplate(1, std::move(zilchBlock));

  MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
  require(reader.loadFile(brushPath), "batch multitile ground brush XML failed");

  auto *grassBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("batch-grass"));
  auto *dirtBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("batch-dirt"));
  require(grassBrush != nullptr && dirtBrush != nullptr,
          "batch multitile ground brushes did not load");

  auto paint = [&](MapEditor::Domain::ChunkedMap &map,
                   MapEditor::Brushes::GroundBrush &brush,
                   const MapEditor::Domain::Position &pos) {
    MapEditor::Brushes::DrawContext ctx;
    ctx.brushRegistry = &localRegistry;
    ctx.ownerBrushId = localRegistry.getBrushId(&brush);
    brush.draw(map, map.getOrCreateTile(pos), ctx);
  };

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position grass1{8, 8, 7};
  const MapEditor::Domain::Position grass2{9, 8, 7};
  const MapEditor::Domain::Position grass3{8, 9, 7};
  const MapEditor::Domain::Position dirt1{10, 8, 7};

  paint(map, *grassBrush, grass1);
  paint(map, *grassBrush, grass2);
  paint(map, *grassBrush, grass3);
  paint(map, *dirtBrush, dirt1);

  const auto *grassEastTile = map.getTile(grass2);
  require(grassEastTile != nullptr,
          "batch multitile grass tile missing at 9,8");

  require(tileContainsItemId(*grassEastTile, 64052),
          "batch multitile: grass at 9,8 should have inner border to dirt at east");

  const auto *grassCornerTile = map.getTile(grass1);
  require(grassCornerTile != nullptr,
          "batch multitile grass corner tile missing at 8,8");

  const bool hasZilchBorder =
      tileContainsItemId(*grassCornerTile, 64071) ||
      tileContainsItemId(*grassCornerTile, 64074);
  require(hasZilchBorder,
          "batch multitile: grass corner should have zilch border against empty");
}

void requireGroundSequentialVsBatchedParity(const fs::path &tempDir) {
  const fs::path brushPath = tempDir / "ground_parity.xml";
  writeTextFile(
      brushPath,
      R"xml(<brushes>
  <brush name="parity-grass" type="ground" lookid="65150" z-order="10">
    <item id="65150" />
    <border align="inner">
      <borderitem edge="n" id="65151" />
      <borderitem edge="e" id="65152" />
      <borderitem edge="s" id="65153" />
      <borderitem edge="w" id="65154" />
    </border>
  </brush>
  <brush name="parity-dirt" type="ground" lookid="65160" z-order="5">
    <item id="65160" />
    <border align="inner" to="parity-grass">
      <borderitem edge="n" id="65161" />
    </border>
  </brush>
</brushes>)xml");

  MapEditor::Brushes::BrushRegistry localRegistry;
  MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
  require(reader.loadFile(brushPath), "parity ground brush XML failed");

  auto *grassBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("parity-grass"));
  auto *dirtBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("parity-dirt"));
  require(grassBrush != nullptr && dirtBrush != nullptr,
          "parity ground brushes did not load");

  auto paintOne = [&](MapEditor::Domain::ChunkedMap &map,
                      MapEditor::Brushes::GroundBrush &brush,
                      const MapEditor::Domain::Position &pos) {
    MapEditor::Brushes::DrawContext ctx;
    ctx.brushRegistry = &localRegistry;
    ctx.ownerBrushId = localRegistry.getBrushId(&brush);
    brush.draw(map, map.getOrCreateTile(pos), ctx);
  };

  const std::array sequentialPositions{
      MapEditor::Domain::Position{8, 7, 7},
      MapEditor::Domain::Position{9, 7, 7},
      MapEditor::Domain::Position{8, 8, 7},
      MapEditor::Domain::Position{9, 8, 7},
  };

  MapEditor::Domain::ChunkedMap sequentialMap;
  sequentialMap.createNew(16, 16, 1098);
  for (const auto &pos : sequentialPositions) {
    paintOne(sequentialMap, *dirtBrush, pos);
  }

  MapEditor::Domain::ChunkedMap batchedMap;
  batchedMap.createNew(16, 16, 1098);

  auto paintBatched = [&](MapEditor::Domain::ChunkedMap &map,
                          MapEditor::Brushes::GroundBrush &brush,
                          std::span<const MapEditor::Domain::Position> positions) {
    MapEditor::Services::Autoborder::AutoborderEngine engine;
    MapEditor::Services::Autoborder::PlacementIntent intent;
    intent.brush = &brush;
    intent.mode = MapEditor::Services::Autoborder::PlacementMode::Draw;
    intent.context.brushRegistry = &localRegistry;
    intent.context.ownerBrushId = localRegistry.getBrushId(&brush);
    intent.context.variation = 0;
    intent.context.modifiers = 0;
    intent.positions.assign(positions.begin(), positions.end());
    MapEditor::Services::Autoborder::AutoborderScratch scratch;
    MapEditor::Services::Autoborder::TileDiffList diffs;
    engine.planInto(map, intent, scratch, diffs, false);
    require(!diffs.empty(), "batched parity plan produced no diffs");
    MapEditor::Services::Autoborder::applyTileDiffs(map, std::move(diffs));
  };

  paintBatched(batchedMap, *dirtBrush, sequentialPositions);

  for (int y = 5; y <= 10; ++y) {
    for (int x = 5; x <= 11; ++x) {
      const MapEditor::Domain::Position pos{x, y, 7};
      const auto *seqTile = sequentialMap.getTile(pos);
      const auto *batTile = batchedMap.getTile(pos);
      const bool seqHas = seqTile && seqTile->hasGround();
      const bool batHas = batTile && batTile->hasGround();
      require(seqHas == batHas,
              "sequential vs batched ground presence mismatch at " +
                  std::to_string(x) + "," + std::to_string(y));
      if (seqHas) {
        require(seqTile->getGround()->getServerId() ==
                    batTile->getGround()->getServerId(),
                "sequential vs batched ground item mismatch at " +
                    std::to_string(x) + "," + std::to_string(y));
      }
    }
  }
}

} // namespace
