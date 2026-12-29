#pragma once

namespace {

void testZoneToolsUndoRedoAndOverlays(const ItemDefinitionStore &store) {
  auto tools = ZoneToolRegistry::createDefault();
  const Position p1{5, 5, 7};
  const Position p2{6, 5, 7};

  // Canary draw/undraw + undo/redo + named cluster overlay
  {
    ChunkedMap map;
    map.createNew(32, 32, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    map.setZoneStore(std::make_unique<CanaryZoneStore>());
    map.addZone(1, "Arena");
    addGrassTile(map, store, p1);
    HistoryManager hist;

    auto *tool = tools.find(ZoneSystems::kCanary);
    require(tool != nullptr, "Missing Canary tool");
    tool->setActiveZoneId(1);
    hist.beginOperation("Canary draw", ActionType::Draw);
    require(tool->draw(map, p1, &hist), "Canary draw failed");
    hist.endOperation(&map);
    require(map.getCanaryZoneStore()->hasZoneId(p1, 1), "Canary zone missing");

    std::vector<ZoneOverlayPrimitive> prims;
    map.getZoneStore()->collectOverlayPrimitives(0, 0, 20, 20, 7, prims);
    bool found_label = false;
    for (const auto &pr : prims) {
      if (const auto *lbl = std::get_if<ZoneClusterLabelPrimitive>(&pr)) {
        if (lbl->text.find("Arena") != std::string::npos) {
          found_label = true;
        }
      }
    }
    require(found_label, "Canary overlay must emit named cluster label");

    require(!hist.undo(&map).empty() && !map.getCanaryZoneStore()->hasDataAt(p1),
            "Canary undo failed");
    require(!hist.redo(&map).empty() &&
                map.getCanaryZoneStore()->hasZoneId(p1, 1),
            "Canary redo failed");
    hist.beginOperation("Canary undraw", ActionType::Delete);
    require(tool->undraw(map, p1, &hist) &&
                !map.getCanaryZoneStore()->hasDataAt(p1),
            "Canary undraw failed");
    hist.endOperation(&map);
  }

  // TFS draw/undraw + zoneId==0 clear + pastel cluster label "zone id: 1/2"
  {
    ChunkedMap map;
    map.createNew(32, 32, 1098, static_cast<uint32_t>(OtbmVersion::V2), 3, 57);
    map.setZoneStore(std::make_unique<TfsZoneStore>());
    addGrassTile(map, store, p1);
    addGrassTile(map, store, p2);
    HistoryManager hist;

    auto *tool = tools.find(ZoneSystems::kTfs);
    require(tool != nullptr, "Missing TFS tool");
    tool->setActiveZoneId(1);
    hist.beginOperation("TFS draw 1", ActionType::Draw);
    require(tool->draw(map, p1, &hist), "TFS draw 1 failed");
    hist.endOperation(&map);
    tool->setActiveZoneId(2);
    hist.beginOperation("TFS draw 2", ActionType::Draw);
    require(tool->draw(map, p1, &hist), "TFS draw 2 failed");
    hist.endOperation(&map);
    require(map.getTfsZoneStore()->getZoneIds(p1) ==
                (std::vector<uint16_t>{1, 2}),
            "TFS IDs mismatch");

    std::vector<ZoneOverlayPrimitive> prims;
    map.getZoneStore()->collectOverlayPrimitives(0, 0, 20, 20, 7, prims);
    bool found_cluster = false;
    for (const auto &pr : prims) {
      if (const auto *lbl = std::get_if<ZoneClusterLabelPrimitive>(&pr)) {
        if (lbl->text == "zone id: 1/2") {
          found_cluster = true;
        }
      }
    }
    require(found_cluster, "TFS overlay must emit 'zone id: 1/2' cluster label");

    tool->setActiveZoneId(0);
    hist.beginOperation("TFS clear", ActionType::Delete);
    require(tool->draw(map, p1, &hist) && !map.getTfsZoneStore()->hasDataAt(p1),
            "TFS zoneId=0 draw must clear all TFS zones");
    hist.endOperation(&map);
    require(!hist.undo(&map).empty() &&
                map.getTfsZoneStore()->getZoneIds(p1) ==
                    (std::vector<uint16_t>{1, 2}),
            "Undo TFS clear failed");
  }
}

void testThirdRectZoneSystemProof(const fs::path &root,
                                  const ItemDefinitionStore &store) {
  auto codecs = ZoneCodecRegistry::createDefault();
  codecs.registerCodec(std::make_unique<MockRectZoneCodec>());

  const fs::path dir = root / "mock_rect_proof";
  fs::create_directories(dir);
  const Position p_min{10, 10, 7};
  const Position p_max{14, 14, 7};

  ChunkedMap map;
  map.createNew(64, 64, 1098, static_cast<uint32_t>(OtbmVersion::V3), 3, 57);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = OtbmVersion::V3,
      .spawn_mode = SpawnStorageMode::Unified,
      .zone_system_id = std::string(kRectSystemId)});
  auto rect_store = std::make_unique<MockRectZoneStore>();
  auto *rs = rect_store.get();
  map.setZoneStore(std::move(rect_store));
  addGrassTile(map, store, p_min);

  // HistoryManager undo/redo via polymorphic IZoneDelta
  HistoryManager hist;
  hist.beginOperation("Add Rect Zone", ActionType::Draw);
  hist.recordZonePositionBefore(&map, p_min);
  rs->addRect(RectZone{77, p_min, p_max});
  hist.endOperation(&map);
  require(rs->hasDataAt(Position{12, 12, 7}), "MockRectZoneStore contains failed");
  require(!hist.undo(&map).empty() && rs->empty(), "MockRect undo failed");
  require(!hist.redo(&map).empty() && rs->rects().size() == 1,
          "MockRect redo failed");

  // Save + auto-detect + round-trip via custom codec & sidecar
  const fs::path map_path = dir / "arena.otbm";
  MapSavingService saver(nullptr, &codecs);
  require(saver.save(map_path, map).success, "MockRect save failed");
  require(fs::exists(dir / "arena-rectzones.txt"),
          "MockRect sidecar was not written");
  const auto hdr = OtbmReader::readHeader(map_path);
  std::vector<std::string> warnings;
  const auto probed =
      MapFormatDetector::detect(
          FormatDetectionInput{.otbm_path = map_path, .header = hdr}, codecs)
          .toProfile();
  require(probed.zone_system_id == kRectSystemId,
          "MapFormatDetector failed to auto-detect MockRect system");

  auto loaded_store = codecs.createEmptyStore(kRectSystemId);
  const auto *codec = codecs.find(kRectSystemId);
  require(codec && codec->readSidecar(dir, "arena", map, *loaded_store, warnings),
          "MockRect sidecar read failed");
  require(loaded_store->hasDataAt(Position{12, 12, 7}),
          "MockRect sidecar round-trip lost rect");

  // RectRegionOverlayPrimitive output
  std::vector<ZoneOverlayPrimitive> prims;
  loaded_store->collectOverlayPrimitives(0, 0, 20, 20, 7, prims);
  require(prims.size() == 1 &&
              std::holds_alternative<RectRegionOverlayPrimitive>(prims[0]),
          "MockRect overlay must emit RectRegionOverlayPrimitive");

  // Clipboard copy/cut/paste + cross-system safe ignore (MockRect -> Canary)
  Services::Selection::SelectionService sel;
  CopyBuffer buf;
  Services::ClipboardService clip(buf);
  sel.selectTile(&map, p_min);
  require(clip.copy(&map, sel) == 1, "MockRect copy failed");

  ChunkedMap canary_map;
  canary_map.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
  canary_map.setZoneStore(std::make_unique<CanaryZoneStore>());
  Services::ClipboardService::PasteOptions opts;
  opts.zone_payload = buf.getZonePayload();
  require(Services::ClipboardService::commitTiles(
              buf.getTiles(), &canary_map, nullptr, nullptr,
              Position{20, 20, 7}, opts) == 1,
          "Cross-system paste into Canary failed");
  require(canary_map.getCanaryZoneStore()->empty(),
          "Cross-system paste must safely ignore MockRect payload in Canary store");

  require(clip.cut(&map, sel, &hist) == 1 && rs->empty(),
          "MockRect cut failed");
  require(!hist.undo(&map).empty() && rs->rects().size() == 1,
          "MockRect cut undo failed");
}

void testConditionalRealMapsSmoke() {
  fs::path testy_dir = "C:/Users/karol/OneDrive/Desktop/Testy";
#ifdef _WIN32
  char *raw = nullptr;
  size_t len = 0;
  if (_dupenv_s(&raw, &len, "TME_TESTY_DIR") == 0 && raw != nullptr) {
    if (*raw != '\0') testy_dir = raw;
    std::free(raw);
  }
#else
  if (const char *env_dir = std::getenv("TME_TESTY_DIR")) {
    if (*env_dir != '\0') testy_dir = env_dir;
  }
#endif
  if (!fs::exists(testy_dir)) {
    std::cout << "[MapFormatAndZonesTests] Skipping Testy smoke (dir absent)\n";
    return;
  }
  const auto codecs = ZoneCodecRegistry::createDefault();

  const fs::path otbm5 = testy_dir / "tibia-client-15.25.0a00a0" / "world.otbm";
  if (fs::exists(otbm5)) {
    const auto hdr = OtbmReader::readHeader(otbm5);
    require(hdr.success, "Testy 15.25 readHeader failed");
    const auto profile =
        MapFormatDetector::detect(
            FormatDetectionInput{.otbm_path = otbm5, .header = hdr}, codecs)
            .toProfile();
    require(profile.otbm_version == OtbmVersion::V5 &&
                profile.usesSplitSpawns() &&
                profile.zone_system_id == ZoneSystems::kCanary,
            "Testy 15.25 probe must detect V5 + Split + canary");
  }

  const fs::path classic = testy_dir / "860test" / "test.otbm";
  if (fs::exists(classic)) {
    const auto hdr = OtbmReader::readHeader(classic);
    require(hdr.success, "Testy 860test readHeader failed");
    const auto profile =
        MapFormatDetector::detect(
            FormatDetectionInput{.otbm_path = classic, .header = hdr}, codecs)
            .toProfile();
    require(!profile.usesSplitSpawns() && profile.zone_system_id.empty(),
            "Testy 860test probe must detect Unified + none");
  }
}

} // namespace
