#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapLoadingService.h"
#include "Application/MapTabManager.h"
#include "Application/SessionLifecycleManager.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/OutfitXmlParser.h"
#include "IO/SpawnXmlWriter.h"
#include "IO/XmlUtils.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuShaderLoader.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Resources/ShaderMetadata.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Utils/SpriteEmitter.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/CreaturePreviewProvider.h"
#include "Services/Preview/RawBrushPreviewProvider.h"
#include "Services/Preview/ZoneBrushPreviewProvider.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/TestTempDir.h"
#include "Utils/AsciiStringUtils.h"
#include "Tests/TestEntry.h"
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <pugixml.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void writeTextFile(const fs::path &path, const std::string &content) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  require(out.is_open(), "Failed to create test file");
  out << content;
}

void testMultiTabLoadSidecarCreatureStamping() {
  TestHarness::ScopedTempDir tmp("tme_multitab_sidecars");

  const fs::path creaturesXml = tmp.path / "creatures.xml";
  writeTextFile(creaturesXml,
                R"(<?xml version="1.0"?>
<creatures>
  <creature name="Dragon" type="monster" looktype="34" lookhead="1" lookbody="2" looklegs="3" lookfeet="4"/>
  <creature name="Armenius" type="monster" looktype="151"/>
  <creature name="Armenius" type="npc" looktype="128"/>
</creatures>)");

  Services::ClientDataService clientData;
  Domain::ItemDefinition groundDef{};
  groundDef.server_id = 100;
  groundDef.client_id = 100;
  groundDef.group = Domain::ItemGroup::Ground;
  clientData.getMutableItemDefinitionStore().setItems({groundDef});
  require(clientData.loadCreatureData(creaturesXml),
          "Failed loading test creatures.xml");

  Domain::ChunkedMap srcMap;
  srcMap.createNew(32, 32, 1098);
  srcMap.setSpawnFile("tab2-spawn.xml");
  const Domain::Position pDragon{10, 10, 7};
  const Domain::Position pNpc{11, 10, 7};
  const Domain::Position pUnknown{12, 10, 7};
  for (const auto &p : {pDragon, pNpc, pUnknown}) {
    srcMap.getOrCreateTile(p)->emplaceGround(
        100, clientData.getItemTypeByServerId(100));
  }
  srcMap.getTile(pDragon)->setSpawn(
      std::make_unique<Domain::Spawn>(pDragon, 4));
  srcMap.getTile(pDragon)->setCreature(
      std::make_unique<Domain::Creature>("Dragon", 60, 2, false));
  srcMap.getTile(pNpc)->setCreature(
      std::make_unique<Domain::Creature>("Armenius", 60, 1, true));
  srcMap.getTile(pUnknown)->setCreature(
      std::make_unique<Domain::Creature>("MysteryBeast", 60, 3, false));

  const fs::path otbmPath = tmp.path / "tab2.otbm";
  const auto wOtbm = IO::OtbmWriter::write(otbmPath, srcMap);
  require(wOtbm.success, "Failed writing synthetic tab2.otbm: " + wOtbm.error);
  require(IO::SpawnXmlWriter::write(
              tmp.path / "tab2-spawn.xml", srcMap,
              IO::SpawnWriteOptions{
                  .filter = IO::SpawnKindFilter::All,
                  .rules = Domain::resolveFormatRules(
                      srcMap.getFormatProfile(), nullptr,
                      srcMap.getVersion().items_major_version,
                      srcMap.getVersion().items_minor_version)})
              .success,
          "Failed writing synthetic tab2-spawn.xml");

  Services::ClientVersionRegistry versionReg;
  Services::ViewSettings viewSettings;
  Brushes::BrushRegistry brushReg;
  Services::TilesetService tilesetSvc(brushReg);
  AppLogic::MapLoadingService loader(versionReg, brushReg, tilesetSvc);

  auto loadUnified = [&](const fs::path &p) -> AppLogic::MapLoadingResult {
    auto plan = loader.prepareOtbmPlan(p, 0u, &clientData, false);
    if (!plan.ok) {
      AppLogic::MapLoadingResult err;
      err.error = std::move(plan.error);
      return err;
    }
    Core::ScopedOwner owner;
    AppLogic::MapLoadingResult result;
    bool finished = false;
    AppLogic::OperationCoordinator coord;
    require(loader.startOtbmLoad(
                coord, owner.token(), nullptr, std::move(plan), &clientData,
                [&](AppLogic::MapLoadingResult r) {
                  result = std::move(r);
                  finished = true;
                }),
            "startOtbmLoad failed");
    for (int i = 0; i < 3000 && coord.isRunning(); ++i) {
      coord.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(finished && !coord.isRunning(), "Unified OTBM load timed out");
    return result;
  };

  const auto loaded = loadUnified(otbmPath);
  require(loaded.success && loaded.map != nullptr,
          "Unified OTBM load failed: " + loaded.error);

  const auto *cDragon = loaded.map->getTile(pDragon)->getCreature();
  const auto *cNpc = loaded.map->getTile(pNpc)->getCreature();
  const auto *cUnknown = loaded.map->getTile(pUnknown)->getCreature();
  require(cDragon && !cDragon->is_npc && cDragon->outfit.lookType == 34 &&
              cDragon->outfit.lookHead == 1,
          "loadMapWithExistingClientData must stamp Dragon outfit from ClientDataService");
  require(cNpc && cNpc->is_npc && cNpc->outfit.lookType == 128,
          "loadMapWithExistingClientData must stamp kind-strict NPC Armenius outfit (128, not 151)");
  require(cUnknown && !cUnknown->is_npc && cUnknown->name == "MysteryBeast",
          "loadMapWithExistingClientData lost MysteryBeast creature");
  const auto *synthesized = clientData.getCreatureType("MysteryBeast", false);
  require(synthesized != nullptr && !synthesized->is_npc,
          "loadMapWithExistingClientData must synthesize missing MysteryBeast into ClientDataService");
  require(clientData.getCreatureType("MysteryBeast", true) == nullptr,
          "Strict kind lookup getCreatureType(name, true) must not return synthesized monster");
}

void testHybridSpawnAndNpcSidecarLoading() {
  TestHarness::ScopedTempDir tmp("tme_hybrid_spawn_npc");

  Services::ClientDataService clientData;
  Domain::ItemDefinition groundDef{};
  groundDef.server_id = 100;
  groundDef.client_id = 100;
  groundDef.group = Domain::ItemGroup::Ground;
  clientData.getMutableItemDefinitionStore().setItems({groundDef});

  Services::ClientVersionRegistry versionReg;
  Services::ViewSettings viewSettings;
  Brushes::BrushRegistry brushReg;
  Services::TilesetService tilesetSvc(brushReg);
  AppLogic::MapLoadingService loader(versionReg, brushReg, tilesetSvc);

  auto writeBaseMap = [&](const fs::path &otbmPath, const std::string &spawnFile,
                          const std::string &npcFile) {
    Domain::ChunkedMap m;
    m.createNew(32, 32, 1098);
    Domain::MapFormatProfile splitProfile;
    splitProfile.server_family = Domain::ServerFamily::Canary;
    splitProfile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
    m.setFormatProfile(splitProfile);
    m.setSpawnFile(spawnFile);
    m.setNpcFile(npcFile);
    for (int32_t x = 10; x <= 12; ++x) {
      m.getOrCreateTile({x, 10, 7})
          ->emplaceGround(100, clientData.getItemTypeByServerId(100));
    }
    const auto wr = IO::OtbmWriter::write(otbmPath, m);
    require(wr.success, "Failed writing hybrid test OTBM: " + wr.error);
  };

  // Case 1: Non-empty -npc.xml is authoritative for NPCs; -spawn.xml loads
  // MonstersOnly and legacy <npc> entries in -spawn.xml are ignored.
  const fs::path hybridOtbm = tmp.path / "hybrid.otbm";
  writeBaseMap(hybridOtbm, "hybrid-spawn.xml", "hybrid-npc.xml");
  writeTextFile(
      tmp.path / "hybrid-spawn.xml",
      R"(<?xml version="1.0"?>
<spawns>
  <spawn centerx="10" centery="10" centerz="7" radius="3">
    <monster name="Dragon" x="0" y="0" z="7" spawntime="60"/>
    <npc name="LegacyNpc" x="1" y="0" z="7" spawntime="60"/>
  </spawn>
</spawns>)");
  writeTextFile(
      tmp.path / "hybrid-npc.xml",
      R"(<?xml version="1.0"?>
<npcs>
  <npc centerx="12" centery="10" centerz="7" radius="2">
    <npc name="AuthoritativeNpc" x="0" y="0" z="7" spawntime="60"/>
  </npc>
</npcs>)");

  auto loadUnified = [&](const fs::path &p) -> AppLogic::MapLoadingResult {
    auto plan = loader.prepareOtbmPlan(p, 0u, &clientData, false);
    if (!plan.ok) {
      AppLogic::MapLoadingResult err;
      err.error = std::move(plan.error);
      return err;
    }
    Core::ScopedOwner owner;
    AppLogic::MapLoadingResult result;
    bool finished = false;
    AppLogic::OperationCoordinator coord;
    require(loader.startOtbmLoad(
                coord, owner.token(), nullptr, std::move(plan), &clientData,
                [&](AppLogic::MapLoadingResult r) {
                  result = std::move(r);
                  finished = true;
                }),
            "startOtbmLoad failed");
    for (int i = 0; i < 3000 && coord.isRunning(); ++i) {
      coord.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(finished && !coord.isRunning(), "Unified OTBM load timed out");
    return result;
  };

  const auto resAuth = loadUnified(hybridOtbm);
  require(resAuth.success && resAuth.map != nullptr,
          "Hybrid load with authoritative -npc.xml failed: " + resAuth.error);
  const auto *dragon = resAuth.map->getTile({10, 10, 7})->getCreature();
  const auto *legacyNpc = resAuth.map->getTile({11, 10, 7})->getCreature();
  const auto *authNpc = resAuth.map->getTile({12, 10, 7})->getCreature();
  require(dragon != nullptr && !dragon->is_npc && dragon->name == "Dragon",
          "Hybrid load must load monsters from -spawn.xml");
  require(authNpc != nullptr && authNpc->is_npc &&
              authNpc->name == "AuthoritativeNpc",
          "Hybrid load must load NPCs from authoritative -npc.xml");
  require(legacyNpc == nullptr,
          "Hybrid load with non-empty -npc.xml must ignore legacy <npc> entries in -spawn.xml");

  // Case 2: Empty -npc.xml stub preserves NPCs embedded in -spawn.xml.
  const fs::path fallbackOtbm = tmp.path / "fallback.otbm";
  writeBaseMap(fallbackOtbm, "fallback-spawn.xml", "fallback-npc.xml");
  writeTextFile(
      tmp.path / "fallback-spawn.xml",
      R"(<?xml version="1.0"?>
<spawns>
  <spawn centerx="10" centery="10" centerz="7" radius="3">
    <monster name="Dragon" x="0" y="0" z="7" spawntime="60"/>
    <npc name="EmbeddedNpc" x="1" y="0" z="7" spawntime="60"/>
  </spawn>
</spawns>)");
  writeTextFile(tmp.path / "fallback-npc.xml",
                R"(<?xml version="1.0"?><npcs/>)");

  const auto resFallback = loadUnified(fallbackOtbm);
  require(resFallback.success && resFallback.map != nullptr,
          "Hybrid load with empty -npc.xml stub failed: " + resFallback.error);
  const auto *fbDragon = resFallback.map->getTile({10, 10, 7})->getCreature();
  const auto *fbNpc = resFallback.map->getTile({11, 10, 7})->getCreature();
  require(fbDragon != nullptr && !fbDragon->is_npc &&
              fbDragon->name == "Dragon",
          "Fallback hybrid load must load monsters from -spawn.xml");
  require(fbNpc != nullptr && fbNpc->is_npc && fbNpc->name == "EmbeddedNpc",
          "Hybrid load with empty -npc.xml stub must preserve NPCs embedded in -spawn.xml");
}

void testShaderLoaderResolveShaderPaths() {
  const auto &light_meta =
      Rendering::getShaderMetadata(Rendering::ShaderId::LightOverlay);
  require(light_meta.id == Rendering::ShaderId::LightOverlay &&
              light_meta.name == "light_overlay" &&
              light_meta.vertex.name == "light_overlay.vert" &&
              light_meta.fragment.name == "light_overlay.frag" &&
              light_meta.fragment.num_samplers == 1u,
          "ShaderMetadata must define light_overlay metadata");

  const auto &sprite_meta =
      Rendering::getShaderMetadata(Rendering::ShaderId::SpriteBatch);
  require(sprite_meta.id == Rendering::ShaderId::SpriteBatch &&
              sprite_meta.name == "sprite_batch" &&
              sprite_meta.vertex.name == "sprite_batch.vert" &&
              sprite_meta.fragment.name == "sprite_batch.frag" &&
              sprite_meta.fragment.num_samplers == 1u,
          "ShaderMetadata must define sprite_batch metadata");

  const auto bundled = Services::StoragePaths{}.findBundledShadersDir();
  require(!bundled.empty(),
          "StoragePaths::findBundledShadersDir() must locate shaders directory");
  const auto compiled_root =
      Rendering::GpuShaderLoader::resolveCompiledShadersRoot(bundled);
  require(!compiled_root.empty() && fs::is_directory(compiled_root),
          "GpuShaderLoader::resolveCompiledShadersRoot must locate compiled shaders");

  for (const std::string_view shader_name :
       {"light_overlay", "sprite_batch"}) {
    for (const auto &[subdir, ext] :
         std::array<std::pair<std::string_view, std::string_view>, 3>{{
             {"spv", "spv"},
             {"dxil", "dxil"},
             {"msl", "msl"},
         }}) {
      for (const std::string_view stage : {"vert", "frag"}) {
        const fs::path shader_file =
            compiled_root / subdir /
            (std::string(shader_name) + "." + std::string(stage) + "." +
             std::string(ext));
        require(fs::is_regular_file(shader_file) && fs::file_size(shader_file) > 0u,
                "Missing compiled shader artifact: " + shader_file.string());
      }
    }
  }
}

void testPreviewProviderParityAndRevisions() {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;

  BrushRegistry reg;
  auto gbPtr = std::make_unique<GroundBrush>("fb_grass", 100, reg);
  gbPtr->addGroundItem(100, 10);
  auto *gb = gbPtr.get();
  reg.addBrush(std::move(gbPtr));

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  BrushSettingsService settings;
  settings.setStandardSize(0);
  settings.setDrawOnFloorBelow(true);
  Preview::AutoborderBrushPreviewProvider fbPrev(gb, &settings, &map, &reg,
                                                 nullptr);
  fbPrev.updateCursorPosition(Position{5, 5, Config::Map::MAX_FLOOR});
  fbPrev.prepare();
  require(fbPrev.getTiles().empty(),
          "draw_on_floor_below at z == MAX_FLOOR (15) must produce empty preview");

  settings.setDrawOnFloorBelow(false);
  settings.setAutoCreateSpawn(true);
  MapFormatProfile splitProfile;
  splitProfile.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  map.setFormatProfile(splitProfile);

  ItemDefinition groundDef{};
  groundDef.server_id = 100;
  groundDef.client_id = 100;
  groundDef.group = ItemGroup::Ground;

  const Position openPos{8, 8, 7};
  const Position occupiedSpawnPos{20, 8, 7};
  map.getOrCreateTile(openPos)->emplaceGround(100, &groundDef);
  auto *occTile = map.getOrCreateTile(occupiedSpawnPos);
  occTile->emplaceGround(100, &groundDef);
  occTile->setSpawn(
      std::make_unique<Spawn>(occupiedSpawnPos, 2, SpawnKind::Npc, 2));

  CreatureBrush monBrush("Rat", Outfit{}, false);
  Preview::CreaturePreviewProvider monPrev("Rat", &settings, 2, &monBrush,
                                           &map);
  const uint64_t rev0 = monPrev.getContentRevision();
  require(rev0 != 0u,
          "CreaturePreviewProvider getContentRevision must be non-zero");

  monPrev.updateCursorPosition(openPos);
  monPrev.prepare();
  const auto &openTiles = monPrev.getTiles();
  const uint64_t rev1 = monPrev.getContentRevision();
  require(rev1 > rev0 && openTiles.size() == 1 && openTiles[0].has_spawn &&
              !openTiles[0].creature_is_npc,
          "CreaturePreviewProvider on spawn-free tile must preview auto-spawn and bump revision");

  // On a Split map, an NPC-only spawn does NOT cover a Monster: auto-spawn previews
  // adding Monster spawn at occupiedSpawnPos (orange NPC spawn stays distinct).
  monPrev.updateCursorPosition(occupiedSpawnPos);
  monPrev.prepare();
  const auto &occTiles = monPrev.getTiles();
  const uint64_t rev2 = monPrev.getContentRevision();
  require(rev2 > rev1 && occTiles.size() == 1 && occTiles[0].has_spawn &&
              !occTiles[0].spawn_is_npc,
          "Split-map Monster preview on NPC-only spawn tile must preview Monster auto-spawn");

  // Hovering an NPC brush on that same NPC-only spawn tile is already covered -> no auto-spawn.
  CreatureBrush npcBrush("Sam", Outfit{}, true);
  Preview::CreaturePreviewProvider npcPrev("Sam", &settings, 2, &npcBrush,
                                           &map);
  npcPrev.updateCursorPosition(occupiedSpawnPos);
  npcPrev.prepare();
  require(npcPrev.getTiles().size() == 1 && !npcPrev.getTiles()[0].has_spawn,
          "NPC preview on tile already covered by NPC spawn must not auto-spawn");

  npcPrev.updateCursorPosition(openPos);
  npcPrev.prepare();
  require(npcPrev.getTiles().size() == 1 && npcPrev.getTiles()[0].creature_is_npc &&
              npcPrev.getTiles()[0].has_spawn && npcPrev.getTiles()[0].spawn_is_npc,
          "CreaturePreviewProvider must set creature_is_npc & spawn_is_npc=true for split-map NPC auto-spawn");

  ZoneBrush zoneBrush;
  zoneBrush.setZoneId(1, "Z1");
  Preview::ZoneBrushPreviewProvider zonePrev(
      0x8000FF00u, &settings, false, Core::TileIndicatorType::None, &zoneBrush,
      &map);
  const uint64_t zRev0 = zonePrev.getContentRevision();
  require(zRev0 != 0u,
          "ZoneBrushPreviewProvider getContentRevision must be non-zero");
  zonePrev.updateCursorPosition(openPos);
  zonePrev.prepare();
  (void)zonePrev.getTiles();
  const uint64_t zRev1 = zonePrev.getContentRevision();
  require(zRev1 > zRev0,
          "ZoneBrushPreviewProvider must bump getContentRevision() on cursor/content update");

  // Value-copied fallbackTraits works offline with null clientData without storing pointers.
  ItemDefinition cachedGround{};
  cachedGround.server_id = 101;
  cachedGround.client_id = 101;
  cachedGround.group = ItemGroup::Ground;
  const auto traits =
      Preview::RawBrushPreviewProvider::PlacedItemTraits::fromItemType(
          cachedGround);
  Preview::RawBrushPreviewProvider rawPrev(101u, 1u, &settings, &map, &reg,
                                           nullptr, traits);
  rawPrev.updateCursorPosition(openPos);
  rawPrev.prepare();
  const auto &rawTiles = rawPrev.getTiles();
  require(rawTiles.size() == 1 && rawTiles[0].is_erase_preview &&
              !rawTiles[0].items.empty() && rawTiles[0].items[0].itemId == 101u,
          "RawBrushPreviewProvider with null clientData must use value-copied fallbackTraits for ground simulation");
}

void testMapTabManagerBackgroundCloseGuard() {
  AppLogic::MapTabManager tabs;
  AppLogic::SessionLifecycleManager lifecycle;
  Rendering::RenderingManager renderingManager;
  int tabChangedCount = 0;
  tabs.setTabChangedCallback([&](int, int) { ++tabChangedCount; });
  auto openTestTab = [&tabs]() {
    auto map = std::make_unique<Domain::ChunkedMap>();
    map->createNew(16, 16, 1098);
    tabs.openMap(std::move(map));
  };
  openTestTab();
  openTestTab();
  openTestTab();
  require(tabs.getActiveTabIndex() == 2, "Third tab must be active");

  const int beforeExtract = tabChangedCount;
  auto extracted = tabs.extractSession(0);
  require(extracted != nullptr && tabChangedCount == beforeExtract &&
              tabs.getActiveTabIndex() == 1,
          "Closing background tab via extractSession() must not fire on_tab_changed_");

  const int beforeDeferredClose = tabChangedCount;
  lifecycle.requestCloseTab(0);
  require(lifecycle.extractDeferredSessions(tabs) &&
              tabChangedCount == beforeDeferredClose &&
              tabs.getActiveTabIndex() == 0 &&
              lifecycle.hasPendingDestruction(),
          "Closing background tab via SessionLifecycleManager must not fire on_tab_changed_");
  lifecycle.destroyPendingSessions(renderingManager);
  require(!lifecycle.hasPendingDestruction() && tabs.getTabCount() == 1,
          "destroyPendingSessions must finalize background tab teardown");
}

void testAsciiStringUtils() {
  using namespace MapEditor::Utils;

  require(toLowerAsciiChar('A') == 'a' && toLowerAsciiChar('Z') == 'z' &&
              toLowerAsciiChar('m') == 'm' && toLowerAsciiChar('7') == '7',
          "toLowerAsciiChar ASCII conversion mismatch");
  const char highByte = static_cast<char>(0xC3u);
  require(toLowerAsciiChar(highByte) == highByte,
          "toLowerAsciiChar must not alter non-ASCII bytes");

  require(isAsciiSpace(' ') && isAsciiSpace('\t') && isAsciiSpace('\r') &&
              isAsciiSpace('\n') && !isAsciiSpace('x'),
          "isAsciiSpace mismatch");
  require(toLowerAscii("HeLLo_123!") == "hello_123!",
          "toLowerAscii mismatch");
  require(trimAsciiWhitespace(" \t\r\nDragon Lord \n ") == "Dragon Lord",
          "trimAsciiWhitespace mismatch");
  require(trimAsciiWhitespace("   \t\n  ").empty(),
          "trimAsciiWhitespace of whitespace-only string must be empty");

  require(equalsIgnoreCaseAscii("Stone Wall", "STONE wall") &&
              !equalsIgnoreCaseAscii("Stone Wall", "Stone Walls"),
          "equalsIgnoreCaseAscii mismatch");
  require(compareIgnoreCaseAscii("apple", "BANANA") < 0 &&
              compareIgnoreCaseAscii("Zebra", "alpha") > 0 &&
              compareIgnoreCaseAscii("Grass", "grass") == 0,
          "compareIgnoreCaseAscii mismatch");
  require(containsInsensitive("Ancient Stone Wall", "stone") &&
              containsInsensitive("abc", "") &&
              !containsInsensitive("abc", "abcd"),
          "containsInsensitive mismatch");
  require(startsWithInsensitive("Tileset_Main", "tileset") &&
              !startsWithInsensitive("Ti", "tileset"),
          "startsWithInsensitive mismatch");
  require(endsWithInsensitive("FOO.XML", ".xml") &&
              !endsWithInsensitive("a", ".xml"),
          "endsWithInsensitive mismatch");

  std::array<char, 8> buf{};
  const auto lowered = toLowerAsciiInto("AbCd123", buf);
  require(lowered.has_value() && *lowered == "abcd123",
          "toLowerAsciiInto exact-fit failed");
  require(!toLowerAsciiInto("TooLongString", buf).has_value(),
          "toLowerAsciiInto must reject overflow cleanly");
}

void testOutfitXmlParserAndXmlUtils() {
  using namespace MapEditor::IO;

  pugi::xml_document doc;
  require(doc.load_string(R"(
    <creatures>
      <creature name="Knight" looktype="131" lookhead="78" lookbody="82" looklegs="114" lookfeet="95" lookaddon="3" lookmount="368"/>
      <creature name="ChildLook">
        <look type="128" head="10" body="20" legs="30" feet="40" addon="2" mount="400" mounthead="1" mountbody="2" mountlegs="3" mountfeet="4"/>
      </creature>
      <creature name="ItemDisguise">
        <look typeex="2160"/>
      </creature>
      <creature name="BadBounds" looktype="-5" lookhead="70000" lookbody="15"/>
    </creatures>)"),
          "Failed to parse synthetic outfit XML");

  const auto root = doc.child("creatures");
  auto it = root.children("creature").begin();

  std::vector<std::string> warnings;
  const auto o1 = parseOutfitXml(*it++, {.context_name = "Knight"}, &warnings);
  require(warnings.empty() && o1.lookType == 131 && o1.lookHead == 78 &&
              o1.lookBody == 82 && o1.lookLegs == 114 && o1.lookFeet == 95 &&
              o1.lookAddons == 3 && o1.lookMount == 368,
          "parseOutfitXml top-level attributes + lookaddon alias mismatch");

  const auto childNode = *it++;
  const auto o2 =
      parseOutfitXml(childNode, {.context_name = "ChildLook"}, &warnings);
  require(warnings.empty() && o2.lookType == 128 && o2.lookHead == 10 &&
              o2.lookAddons == 2 && o2.lookMount == 400 &&
              o2.lookMountHead == 1 && o2.lookMountFeet == 4,
          "parseOutfitXml child <look> node mismatch");
  const auto o2Skipped = parseOutfitXml(
      childNode, {.context_name = "ChildLook", .parse_child_look_node = false});
  require(o2Skipped.lookType == 0,
          "parse_child_look_node=false must ignore child <look>");

  const auto o3 =
      parseOutfitXml(*it++, {.context_name = "ItemDisguise"}, &warnings);
  require(warnings.empty() && o3.lookType == 0 && o3.lookItem == 2160,
          "parseOutfitXml <look typeex=...> mismatch");

  const auto o4 =
      parseOutfitXml(*it++, {.context_name = "BadBounds"}, &warnings);
  require(warnings.size() == 2 && o4.lookType == 0 && o4.lookHead == 0 &&
              o4.lookBody == 15,
          "parseOutfitXml must emit warnings and clamp/zero out-of-range attributes");

  TestHarness::ScopedTempDir tmp("tme_xmlutils");
  const fs::path multiPath = tmp.path / "monsters_root.xml";
  writeTextFile(multiPath, "<monsters><monster name=\"Rat\"/></monsters>");
  pugi::xml_document multiDoc;
  std::string err;
  const auto matched = XmlUtils::loadXmlDocument(
      multiPath, {"creatures", "monsters", "npcs"}, multiDoc, err);
  require(matched && std::string_view(matched.name()) == "monsters" &&
              err.empty(),
          "XmlUtils::loadXmlDocument must match secondary root candidate");

  const auto missed = XmlUtils::loadXmlDocument(
      multiPath, {"tileset", "materials"}, multiDoc, err);
  require(!missed && !err.empty(),
          "XmlUtils::loadXmlDocument must fail with descriptive error when root does not match");

  writeTextFile(tmp.path / "b.XML", "<a/>");
  writeTextFile(tmp.path / "a.xml", "<a/>");
  writeTextFile(tmp.path / "ignore.txt", "hello");
  writeTextFile(tmp.path / "sub" / "nested.Xml", "<a/>");

  const auto flatFiles = XmlUtils::collectXmlFiles(tmp.path, false);
  require(flatFiles.size() == 3 && flatFiles[0].filename() == "a.xml" &&
              flatFiles[1].filename() == "b.XML" &&
              flatFiles[2].filename() == "monsters_root.xml",
          "XmlUtils::collectXmlFiles(recursive=false) must match .xml case-insensitively and sort deterministically");

  const auto recFiles = XmlUtils::collectXmlFiles(tmp.path, true);
  require(recFiles.size() == 4,
          "XmlUtils::collectXmlFiles(recursive=true) must include nested .Xml file");
  require(XmlUtils::collectXmlFiles(tmp.path / "nonexistent", true).empty(),
          "XmlUtils::collectXmlFiles on missing directory must return empty without throwing");
}

void testCreatureRendererAndGeometryKindStrictParity() {
  TestHarness::ScopedTempDir tmp("tme_creature_kind_strict_headless");
  const fs::path creaturesXml = tmp.path / "creatures.xml";
  writeTextFile(creaturesXml,
                R"(<?xml version="1.0"?>
<creatures>
  <creature name="Armenius" type="monster" looktype="151"/>
  <creature name="Armenius" type="npc" looktype="128"/>
  <creature name="OnlyMonster" type="monster" looktype="151"/>
</creatures>)");

  Services::ClientDataService clientData;
  require(clientData.loadCreatureData(creaturesXml),
          "Failed loading kind-strict headless creatures.xml");

  IO::ClientItem monOutfit;
  monOutfit.id = 151;
  monOutfit.sprite_ids = {1510u};

  IO::ClientItem npcOutfit;
  npcOutfit.id = 128;
  npcOutfit.pattern_z = 2;
  npcOutfit.has_offset = true;
  npcOutfit.offset_x = 8;
  npcOutfit.offset_y = 8;
  npcOutfit.sprite_ids = {1280u, 1281u};

  IO::ClientItem mountOutfit;
  mountOutfit.id = 370;
  mountOutfit.has_offset = true;
  mountOutfit.offset_x = 8;
  mountOutfit.offset_y = 8;
  mountOutfit.sprite_ids = {3700u};

  clientData.registerOutfitData(monOutfit);
  clientData.registerOutfitData(npcOutfit);
  clientData.registerOutfitData(mountOutfit);

  // 1. Headless CreatureRenderer::queue resolves kind-strict Monster vs NPC outfits.
  Services::SpriteManager spriteMgr(std::shared_ptr<IO::ISpriteSource>{}, true);
  Rendering::SpriteBatch batch;
  Rendering::SpriteEmitter emitter(batch);
  Rendering::CreatureRenderer renderer(emitter, spriteMgr, &clientData, nullptr);
  const Rendering::AnimationTicks ticks{};
  const Rendering::TileColor white(1.0f, 1.0f, 1.0f);

  Domain::Creature monCreature("Armenius", 60, 2, false);
  Domain::Creature npcCreature("Armenius", 60, 2, true);
  std::vector<uint32_t> monMissing;
  std::vector<uint32_t> npcMissing;
  renderer.queue(&monCreature, 0.0f, 0.0f, 32.0f, 1, 1, 7, ticks, white, 1.0f,
                 2, false, 0.0f, monMissing);
  renderer.queue(&npcCreature, 0.0f, 0.0f, 32.0f, 2, 1, 7, ticks, white, 1.0f,
                 2, false, 0.0f, npcMissing);
  require(monMissing.size() == 1u && monMissing[0] == 1510u,
          "CreatureRenderer::queue must resolve Monster 'Armenius' (is_npc=false) to sprite 1510");
  require(npcMissing.size() == 1u && npcMissing[0] == 1280u,
          "CreatureRenderer::queue must resolve NPC 'Armenius' (is_npc=true) to sprite 1280");

  // 2. SpriteGeometry::computeCreaturePartRects matches kind-strict lookup & mount (+8,+8) parity.
  const Rendering::SpriteDimensionsResolver defaultDims{};
  Rendering::CreaturePartGeometryParams params{};
  params.origin_x = 64.0f;
  params.origin_y = 64.0f;
  params.show_animations = false;

  std::vector<Rendering::SpritePartRect> parts;
  require(Rendering::computeCreaturePartRects(monCreature, params, &clientData,
                                              defaultDims, parts) &&
              parts.size() == 1u && parts[0].spriteId == 1510u,
          "SpriteGeometry must resolve Monster 'Armenius' to sprite 1510");
  require(Rendering::computeCreaturePartRects(npcCreature, params, &clientData,
                                              defaultDims, parts) &&
              parts.size() == 1u && parts[0].spriteId == 1280u,
          "SpriteGeometry must resolve NPC 'Armenius' to sprite 1280");

  Domain::Creature mismatchedNpc("OnlyMonster", 60, 2, true);
  require(Rendering::computeCreaturePartRects(mismatchedNpc, params,
                                              &clientData, defaultDims, parts) &&
              parts.size() == 1u && parts[0].spriteId == 1280u,
          "SpriteGeometry must fall back to default outfit 128 (not Monster-only 151) when is_npc=true");

  Domain::Creature mountedCreature("Mounted", 60, 2, false);
  mountedCreature.outfit.lookType = 128;
  mountedCreature.outfit.lookMount = 370;
  require(Rendering::computeCreaturePartRects(mountedCreature, params,
                                              &clientData, defaultDims, parts) &&
              parts.size() == 2u,
          "SpriteGeometry mounted creature must emit mount + rider parts");
  require(parts[0].spriteId == 3700u && parts[0].left == 48.0f &&
              parts[0].top == 48.0f && parts[1].spriteId == 1281u &&
              parts[1].left == 56.0f && parts[1].top == 56.0f,
          "SpriteGeometry mounted outfit must match OTClient (+8,+8) rider offset parity");
}

} // namespace

TME_TEST_MAIN(SidecarAndInfraRegressionTests) {
  try {
    testMultiTabLoadSidecarCreatureStamping();
    testHybridSpawnAndNpcSidecarLoading();
    testShaderLoaderResolveShaderPaths();
    testPreviewProviderParityAndRevisions();
    testMapTabManagerBackgroundCloseGuard();
    testAsciiStringUtils();
    testOutfitXmlParserAndXmlUtils();
    testCreatureRendererAndGeometryKindStrictParity();
    std::cout << "SidecarAndInfraRegressionTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SidecarAndInfraRegressionTests FAILED: " << ex.what()
              << "\n";
    return 1;
  }
}
