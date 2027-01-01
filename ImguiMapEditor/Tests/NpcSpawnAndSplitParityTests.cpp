#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Core/Config.h"
#include "Core/TileIndicatorTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/SpawnQueries.h"
#include "Domain/Tile.h"
#include "IO/Spawns/SplitCanarySpawnCodec.h"
#include "IO/Spawns/UnifiedTfsSpawnCodec.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Rendering/Passes/SpawnTintPass.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/MapParityFixer.h"
#include "Services/Map/MapParityValidator.h"
#include "Services/Map/MixedSpawnExtractor.h"
#include "Services/Map/SpawnValidatorService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyValidator.h"
#include "Services/ViewSettings.h"
#include "UI/Helpers/BuiltinToolDescriptors.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

Domain::ChunkedMap makeMap(Domain::ServerFamily family) {
  Domain::ChunkedMap map;
  map.createNew(256, 256, family == Domain::ServerFamily::Canary ? 1530 : 1098);
  map.setFormatProfile(Domain::resolveDefaultProfileForFamily(family));
  return map;
}

void putGround(Domain::ChunkedMap &map, Domain::Position pos,
               const Domain::ItemType *ground) {
  auto *tile = map.getOrCreateTile(pos);
  tile->emplaceGround(static_cast<uint16_t>(ground->server_id), ground);
}

void testNpcSpawnBrushAndVisibility(const Domain::ItemType *ground) {
  Domain::ChunkedMap canaryMap = makeMap(Domain::ServerFamily::Canary);
  Domain::ChunkedMap tfsMap = makeMap(Domain::ServerFamily::Tfs);
  Domain::History::HistoryManager history;
  Brushes::BrushRegistry registry;
  Brushes::BrushController ctrl;
  ctrl.setBrushRegistry(&registry);
  ctrl.initialize(&canaryMap, &history, nullptr);

  require(ctrl.mapUsesSplitSpawns(), "Canary map must use split spawns");
  require(UI::isBuiltinToolVisible(&ctrl, UI::BuiltinToolKind::NpcSpawn),
          "Place NPC Spawn tool must be visible on split Canary maps");
  require(Core::isGpuTileIndicator(Core::TileIndicatorType::NpcSpawn),
          "NpcSpawn must be a GPU tile indicator");

  auto *monBrush = ctrl.getSpawnBrush();
  auto *npcBrush = ctrl.getNpcSpawnBrush();
  require(monBrush != nullptr && npcBrush != nullptr && monBrush != npcBrush,
          "SpawnBrush and NpcSpawnBrush must be distinct instances");
  require(monBrush->getTargetKind() == Domain::SpawnKind::Monster &&
              npcBrush->getTargetKind() == Domain::SpawnKind::Npc,
          "Target kinds mismatch on SpawnBrush / NpcSpawnBrush");

  const Domain::Position p1{10, 10, 7};
  const Domain::Position p2{20, 10, 7};
  putGround(canaryMap, p1, ground);
  putGround(canaryMap, p2, ground);

  // NPC-only spawn on p1
  Brushes::DrawContext ctx;
  require(npcBrush->canDraw(canaryMap, p1), "NpcSpawnBrush canDraw failed");
  npcBrush->drawWithRadius(canaryMap, canaryMap.getTile(p1), ctx, 4);
  const auto *s1 = canaryMap.getTile(p1)->getSpawn();
  require(s1 != nullptr && s1->isNpcOnly() && s1->npc_radius == 4 &&
              s1->radius == 0,
          "NpcSpawnBrush must create NPC-only spawn with npc_radius=4, radius=0");

  // Merge Monster spawn onto same center tile -> dual-kind
  monBrush->drawWithRadius(canaryMap, canaryMap.getTile(p1), ctx, 2);
  s1 = canaryMap.getTile(p1)->getSpawn();
  require(s1 != nullptr && s1->isDualKind() && s1->radius == 2 &&
              s1->npc_radius == 4,
          "Drawing Monster spawn over NPC spawn must merge cleanly into dual-kind");

  // Undraw NPC spawn strips ONLY NPC kind, preserving Monster spawn
  npcBrush->undraw(canaryMap, canaryMap.getTile(p1));
  s1 = canaryMap.getTile(p1)->getSpawn();
  require(s1 != nullptr && s1->isMonsterOnly() && s1->radius == 2 &&
              s1->npc_radius == 0,
          "Undrawing NpcSpawnBrush must strip only NPC kind");

  // Monster-only spawn on p2, then undraw completely
  monBrush->drawWithRadius(canaryMap, canaryMap.getTile(p2), ctx, 2);
  require(canaryMap.getTile(p2)->getSpawn()->isMonsterOnly(),
          "SpawnBrush on split map must create Monster-only spawn");
  monBrush->undraw(canaryMap, canaryMap.getTile(p2));
  require(canaryMap.getTile(p2)->getSpawn() == nullptr,
          "Undrawing sole Monster spawn must remove spawn");

  // Select NpcSpawnBrush, then switch controller to TFS unified map -> auto-switch
  TestHarness::setTestBrush(ctrl, npcBrush);
  require(ctrl.getSelectedBrush() == npcBrush, "Precondition: NpcSpawnBrush selected");
  putGround(tfsMap, p1, ground);
  ctrl.initialize(&tfsMap, &history, nullptr);
  require(!ctrl.mapUsesSplitSpawns(), "TFS map must use unified spawns");
  require(!UI::isBuiltinToolVisible(&ctrl, UI::BuiltinToolKind::NpcSpawn),
          "Place NPC Spawn tool must be HIDDEN on TFS unified maps");
  require(!npcBrush->canDraw(tfsMap, p1),
          "NpcSpawnBrush must reject drawing on unified TFS maps");
  require(ctrl.getSelectedBrush() == monBrush,
          "Switching to TFS map must auto-switch active NpcSpawnBrush to SpawnBrush");
}

void testSplitIsolationAndTwoSlotTile(const Domain::ItemType *ground) {
  Domain::ChunkedMap map = makeMap(Domain::ServerFamily::Canary);
  Domain::History::HistoryManager history;

  const Domain::Position monCenter{10, 10, 7};
  const Domain::Position npcCenter{12, 10, 7};
  const Domain::Position sharedPos{11, 10, 7};
  putGround(map, monCenter, ground);
  putGround(map, npcCenter, ground);
  putGround(map, sharedPos, ground);

  // P0-07: Monster spawn has smaller (y,x) and covers sharedPos, NPC spawn at (12,10)
  map.getTile(monCenter)->setSpawn(
      std::make_unique<Domain::Spawn>(monCenter, 5, Domain::SpawnKind::Monster, 0));
  map.getTile(npcCenter)->setSpawn(
      std::make_unique<Domain::Spawn>(npcCenter, 0, Domain::SpawnKind::Npc, 2));

  // P0-09: Coexist Monster + NPC on sharedPos, plus duplicate NPC alternative
  history.beginOperation("Place Dual Creatures", Domain::History::ActionType::Draw,
                         nullptr);
  history.recordTileBefore(sharedPos, map.getTile(sharedPos));
  auto mon = std::make_unique<Domain::Creature>("Rat", 60, 2, false);
  mon->weight = 0u; // P1-04: invalid total_explicit_weight == 0
  auto npc = std::make_unique<Domain::Creature>("Klaus", 60, 2, true);
  npc->alternatives.push_back(Domain::CreatureAlternative{
      .name = "Captain", .weight = std::nullopt, .spawn_time = 60, .direction = 2});
  map.getTile(sharedPos)->setMonster(std::move(mon));
  map.getTile(sharedPos)->setNpc(std::move(npc));
  history.endOperation(&map, nullptr);

  require(map.getTile(sharedPos)->getCreatureCount() == 2 &&
              map.getTile(sharedPos)->hasMonster() &&
              map.getTile(sharedPos)->hasNpc(),
          "2-slot Tile must hold both Monster and NPC simultaneously");

  // History undo/redo round-trip for both slots
  require(!history.undo(&map, nullptr).empty(), "Undo dual creatures failed");
  require(map.getTile(sharedPos)->getCreatureCount() == 0,
          "Undo must clear both Monster and NPC slots");
  require(!history.redo(&map, nullptr).empty(), "Redo dual creatures failed");
  require(map.getTile(sharedPos)->hasMonster() &&
              map.getTile(sharedPos)->hasNpc() &&
              map.getTile(sharedPos)->getMonster()->name == "Rat" &&
              map.getTile(sharedPos)->getNpc()->name == "Klaus" &&
              map.getTile(sharedPos)->getNpc()->alternatives.size() == 1,
          "Redo must restore both Monster and NPC slots + alternatives");

  // P1-04: SpawnValidatorService flags weight == 0 on split map
  const auto issues = Services::SpawnValidatorService::scanMap(map, nullptr);
  bool foundInvalidWeight = false;
  for (const auto &iss : issues) {
    if (iss.type == Services::SpawnIssueType::InvalidWeight &&
        iss.pos == sharedPos) {
      foundInvalidWeight = true;
    }
  }
  require(foundInvalidWeight,
          "P1-04: SpawnValidatorService must flag weight==0 as InvalidWeight");

  // P0-07 + P0-09 + P1-04: SplitCanarySpawnCodec round-trip
  const auto tmpDir = std::filesystem::temp_directory_path();
  const auto monXml = tmpDir / "tme_phaseA_monster.xml";
  const auto npcXml = tmpDir / "tme_phaseA_npc.xml";

  IO::SplitCanarySpawnCodec splitCodec;
  IO::SpawnWriteOptions wMon;
  wMon.filter = IO::SpawnKindFilter::MonstersOnly;
  const auto resMon = splitCodec.write(monXml, map, wMon);
  require(resMon.success && resMon.spawns_written == 1 &&
              resMon.creatures_written == 1 && !resMon.warnings.empty(),
          "Split monster write must isolate Rat, clamp weight=0 with warning");

  IO::SpawnWriteOptions wNpc;
  wNpc.filter = IO::SpawnKindFilter::NpcsOnly;
  const auto resNpc = splitCodec.write(npcXml, map, wNpc);
  require(resNpc.success && resNpc.spawns_written == 1 &&
              resNpc.creatures_written == 2,
          "Split NPC write must keep Klaus+alternative in NPC spawn (no stealing)");

  Domain::ChunkedMap reloaded = makeMap(Domain::ServerFamily::Canary);
  putGround(reloaded, monCenter, ground);
  putGround(reloaded, npcCenter, ground);
  putGround(reloaded, sharedPos, ground);
  IO::SpawnReadOptions rMon;
  rMon.filter = IO::SpawnKindFilter::MonstersOnly;
  IO::SpawnReadOptions rNpc;
  rNpc.filter = IO::SpawnKindFilter::NpcsOnly;
  require(splitCodec.read(monXml, reloaded, rMon).success, "Reload monster XML failed");
  require(splitCodec.read(npcXml, reloaded, rNpc).success, "Reload npc XML failed");

  std::error_code ec;
  std::filesystem::remove(monXml, ec);
  std::filesystem::remove(npcXml, ec);

  require(reloaded.getTile(monCenter)->getSpawn()->isMonsterOnly() &&
              reloaded.getTile(npcCenter)->getSpawn()->isNpcOnly(),
          "P0-07: Monster and NPC spawn centers must remain strictly isolated");
  const auto *rt = reloaded.getTile(sharedPos);
  require(rt->hasMonster() && rt->getMonster()->name == "Rat" &&
              rt->getMonster()->weight == std::optional<uint32_t>{1u},
          "P1-04: Rat weight==0 must be clamped to 1 on write");
  require(rt->hasNpc() && rt->getNpc()->name == "Klaus" &&
              rt->getNpc()->alternatives.size() == 1,
          "P0-09: Klaus + NPC alternative must survive split round-trip");

  // CreatureBrush placing NPC inside Monster-only spawn must auto-create NPC spawn
  Services::BrushSettingsService bSettings;
  bSettings.setAutoCreateSpawn(true);
  Brushes::CreatureBrush npcCreatureBrush("Guide", Domain::Outfit{}, true);
  npcCreatureBrush.setSettingsService(&bSettings);
  const Domain::Position insideMonOnly{8, 10, 7};
  putGround(reloaded, insideMonOnly, ground);
  Brushes::DrawContext cCtx;
  npcCreatureBrush.draw(reloaded, reloaded.getTile(insideMonOnly), cCtx);
  require(reloaded.getTile(insideMonOnly)->hasNpc() &&
              reloaded.getTile(insideMonOnly)->getSpawn() != nullptr &&
              reloaded.getTile(insideMonOnly)->getSpawn()->isNpcOnly(),
          "CreatureBrush must auto-create NPC spawn instead of relying on Monster-only spawn");
}

void testUnifiedTfsAlternativesRoundTrip(const Domain::ItemType *ground) {
  Domain::ChunkedMap map = makeMap(Domain::ServerFamily::Tfs);
  const Domain::Position center{30, 30, 7};
  putGround(map, center, ground);
  map.getTile(center)->setSpawn(
      std::make_unique<Domain::Spawn>(center, 3, Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, 0));

  auto mon = std::make_unique<Domain::Creature>("Orc", 60, 2, false);
  mon->alternatives.push_back(Domain::CreatureAlternative{
      .name = "Troll", .weight = std::nullopt, .spawn_time = 90, .direction = 1});
  map.getTile(center)->setMonster(std::move(mon));
  map.getTile(center)->setNpc(std::make_unique<Domain::Creature>("Sam", 60, 2, true));

  const auto tmpXml = std::filesystem::temp_directory_path() / "tme_phaseA_tfs.xml";
  IO::UnifiedTfsSpawnCodec tfsCodec;
  const auto wRes = tfsCodec.write(tmpXml, map, {});
  require(wRes.success && wRes.creatures_written == 3,
          "P0-09: UnifiedTfsSpawnCodec must emit Monster + alternative + NPC (3 entries)");

  Domain::ChunkedMap reloaded = makeMap(Domain::ServerFamily::Tfs);
  putGround(reloaded, center, ground);
  const auto rRes = tfsCodec.read(tmpXml, reloaded, {});
  std::error_code ec;
  std::filesystem::remove(tmpXml, ec);
  require(rRes.success, "Reload unified TFS spawn XML failed");
  const auto *t = reloaded.getTile(center);
  require(t->hasMonster() && t->getMonster()->name == "Orc" &&
              t->getMonster()->alternatives.size() == 1 &&
              t->getMonster()->alternatives[0].name == "Troll" &&
              t->hasNpc() && t->getNpc()->name == "Sam",
          "P0-09: Unified TFS round-trip must preserve Monster+alternative+NPC");
}

void testLargeRadiusAndProperties(const Domain::ItemType *ground) {
  Domain::ChunkedMap map = makeMap(Domain::ServerFamily::Canary);
  const Domain::Position bigCenter{150, 150, 7};
  const Domain::Position farMon{250, 150, 7}; // dist == 100
  const Domain::Position wideNpcCenter{10, 10, 6};
  const Domain::Position veryFarNpc{450, 10, 6}; // dist == 440

  putGround(map, bigCenter, ground);
  putGround(map, farMon, ground);
  putGround(map, wideNpcCenter, ground);
  putGround(map, veryFarNpc, ground);

  map.getTile(bigCenter)->setSpawn(
      std::make_unique<Domain::Spawn>(bigCenter, 100, Domain::SpawnKind::Monster, 0));
  map.getTile(farMon)->setMonster(
      std::make_unique<Domain::Creature>("Dragon", 60, 2, false));

  // XML ingress normalizes legacy radius="-1" to finite covering radius 440
  const auto normXml = std::filesystem::temp_directory_path() / "tme_norm_neg_npc.xml";
  {
    std::ofstream out(normXml, std::ios::binary | std::ios::trunc);
    out << "<npcs><npc centerx=\"10\" centery=\"10\" centerz=\"6\" radius=\"-1\">"
        << "<npc name=\"Oracle\" x=\"440\" y=\"0\" z=\"6\" spawntime=\"5\" direction=\"99\" />"
        << "<npc name=\"BadOffset\" x=\"-2147483648\" y=\"0\" z=\"6\" spawntime=\"60\" />"
        << "</npc></npcs>\n";
  }
  IO::SplitCanarySpawnCodec canaryCodec;
  const auto normRes = canaryCodec.read(normXml, map, {.filter = IO::SpawnKindFilter::NpcsOnly});
  std::error_code ec;
  std::filesystem::remove(normXml, ec);
  require(normRes.success, "Normalized radius=-1 NPC XML load failed");
  const auto *wideSpawn = map.getTile(wideNpcCenter)->getSpawn();
  require(wideSpawn && wideSpawn->isNpcOnly() && wideSpawn->npc_radius == 440,
          "radius=-1 on XML load must normalize to exact finite covering radius 440 (ignoring INT32_MIN invalid child)");
  const auto *oracle = map.getTile(veryFarNpc)->getNpc();
  require(oracle && oracle->spawn_time == Config::Spawn::MIN_SPAWN_TIME,
          "Oracle spawntime=5 must silently normalize to MIN_SPAWN_TIME (10s) on load");
  require(std::ranges::none_of(
              normRes.warnings,
              [](const std::string &w) {
                return w.find("spawntime 5s") != std::string::npos;
              }),
          "Normalizing spawntime 5s -> 10s must not emit a warning");
  // Regression for use-after-move in parseCreatureEntry: warning must include 'Oracle', not ''
  const bool hasNamedWarning = std::ranges::any_of(normRes.warnings, [](const std::string &w) {
    return w.find("'Oracle'") != std::string::npos && w.find("invalid direction") != std::string::npos;
  });
  require(hasNamedWarning, "Invalid direction warning must include creature name 'Oracle' (not empty string)");

  // SpawnQueries finds dist=100 & dist=440 finite spawns without artificial 30 cap
  require(Domain::hasCoveringSpawn(map, farMon, Config::Spawn::MAX_RADIUS, false),
          "SpawnQueries must cover dist=100 Monster spawn");
  require(!Domain::hasCoveringSpawn(map, farMon, Config::Spawn::MAX_RADIUS, true),
          "Monster-only radius=100 spawn must not cover NPC query");
  require(Domain::hasCoveringSpawn(map, veryFarNpc, Config::Spawn::MAX_RADIUS, true),
          "SpawnQueries must cover normalized finite NPC spawn at dist=440");

  // SpawnTintPass collects off-viewport large finite spawns and emits two separate entries on dual-kind spawn
  const Domain::Position dualCenter{40, 40, 7};
  putGround(map, dualCenter, ground);
  map.getTile(dualCenter)->setSpawn(std::make_unique<Domain::Spawn>(
      dualCenter, 2, Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, 6));
  putGround(map, {42, 40, 7}, ground);
  map.getTile({42, 40, 7})->setMonster(
      std::make_unique<Domain::Creature>("Wolf", 60, 2, false));
  putGround(map, {46, 40, 7}, ground);
  map.getTile({46, 40, 7})->setNpc(
      std::make_unique<Domain::Creature>("Guide", 60, 2, true));

  Rendering::OverlayCollector collector;
  Services::ViewSettings view;
  view.show_spawns = true;
  std::vector<Domain::Chunk *> buf;

  Rendering::SpawnTintPass::collectVisibleSpawns(
      map, 7, Rendering::VisibleBounds{245, 145, 255, 155}, collector, view, buf);
  bool foundBig = false;
  for (const auto &e : collector.spawn_radii) {
    if (e.center_x == 150 && e.center_y == 150 && !e.is_npc && e.radius == 100 &&
        e.creature_count == 1) {
      foundBig = true;
    }
  }
  require(foundBig, "SpawnTintPass must collect off-viewport radius=100 spawn");

  collector.clear();
  Rendering::SpawnTintPass::collectVisibleSpawns(
      map, 6, Rendering::VisibleBounds{445, 5, 455, 15}, collector, view, buf);
  bool foundWideNpc = false;
  for (const auto &e : collector.spawn_radii) {
    if (e.center_x == 10 && e.center_y == 10 && e.is_npc && e.radius >= 440) {
      foundWideNpc = true;
    }
  }
  require(foundWideNpc, "SpawnTintPass must collect off-viewport large finite NPC spawn");

  collector.clear();
  Rendering::SpawnTintPass::collectVisibleSpawns(
      map, 7, Rendering::VisibleBounds{38, 38, 48, 42}, collector, view, buf);
  bool foundDualMon = false;
  bool foundDualNpc = false;
  for (const auto &e : collector.spawn_radii) {
    if (e.center_x == 40 && e.center_y == 40) {
      if (!e.is_npc && e.radius == 2 && e.creature_count == 1) foundDualMon = true;
      if (e.is_npc && e.radius == 6 && e.creature_count == 1) foundDualNpc = true;
    }
  }
  require(foundDualMon && foundDualNpc,
          "SpawnTintPass on split map must emit separate Monster (r=2,c=1) & NPC (r=6,c=1) entries");

  // Properties: radius=100, radius=-1, and Creature weight round-trip with undo/redo
  namespace Props = Services::Properties;
  Domain::History::HistoryManager history;

  const auto *bigSpawn = map.getTile(bigCenter)->getSpawn();
  Props::PropertyTarget spTarget{Props::PropertyTargetKind::Spawn, bigCenter,
                                 bigSpawn->getInstanceId()};
  auto spEdit = Props::PropertyPlanner::readSpawnProperties(map, *bigSpawn);
  require(spEdit.radius == 100, "readSpawnProperties must preserve radius=100");
  // P1-08: Validator rejects radius <= 0 (-1 and 0) and planner clamps to MIN_RADIUS (1)
  spEdit.radius = -1;
  require(Props::PropertyValidator::validateSpawnEdit(spEdit).hasErrors(),
          "P1-08: validateSpawnEdit must reject radius=-1");
  auto spPlanNeg = Props::PropertyPlanner::planSpawnEdit(map, spTarget, spEdit);
  require(spPlanNeg.has_changes && spPlanNeg.radius == Config::Spawn::MIN_RADIUS,
          "P1-08: planSpawnEdit must clamp radius=-1 to MIN_RADIUS (1)");
  spEdit.radius = 0;
  require(Props::PropertyValidator::validateSpawnEdit(spEdit).hasErrors(),
          "P1-08: validateSpawnEdit must reject radius=0");
  auto spPlanZero = Props::PropertyPlanner::planSpawnEdit(map, spTarget, spEdit);
  require(spPlanZero.has_changes && spPlanZero.radius == Config::Spawn::MIN_RADIUS,
          "P1-08: planSpawnEdit must clamp radius=0 to MIN_RADIUS (1)");
  spEdit.radius = 80;
  auto spPlanFinite = Props::PropertyPlanner::planSpawnEdit(map, spTarget, spEdit);
  require(spPlanFinite.has_changes && spPlanFinite.radius == 80 &&
              Props::PropertyApplier::applySpawnEdit(map, &history, nullptr, spPlanFinite).applied &&
              map.getTile(bigCenter)->getSpawn()->radius == 80,
          "Finite radius=80 (>30) must apply cleanly");

  const auto *dragon = map.getTile(farMon)->getMonster();
  Props::PropertyTarget crTarget{Props::PropertyTargetKind::Creature, farMon,
                                 dragon->getInstanceId()};
  auto crEdit = Props::PropertyPlanner::readCreatureProperties(*dragon);
  crEdit.weight = 25u;
  auto crPlan = Props::PropertyPlanner::planCreatureEdit(map, crTarget, crEdit);
  require(crPlan.has_changes && crPlan.update_weight && crPlan.weight == 25u,
          "P1-04: planCreatureEdit must plan weight update");
  require(Props::PropertyApplier::applyCreatureEdit(map, &history, nullptr, crPlan).applied,
          "P1-04: applyCreatureEdit(weight=25) failed");
  require(map.getTile(farMon)->getMonster()->weight == std::optional<uint32_t>{25u},
          "P1-04: Creature weight must be 25 after apply");
  require(!history.undo(&map, nullptr).empty() &&
              !map.getTile(farMon)->getMonster()->weight.has_value(),
          "P1-04: Undo must clear creature weight");
}

void testSpawnValidatorAlternativesPzAndEmptyNpcRadius(const Domain::ItemType *ground) {
  // P2-05a: SpawnValidatorService detects & fixes creature.alternatives spawntime < 10
  {
    Domain::ChunkedMap map = makeMap(Domain::ServerFamily::Canary);
    const Domain::Position c{20, 20, 7};
    putGround(map, c, ground);
    map.getTile(c)->setSpawn(std::make_unique<Domain::Spawn>(c, 2, Domain::SpawnKind::Monster, 0));
    auto mon = std::make_unique<Domain::Creature>("Orc", 60, 2, false);
    mon->alternatives.push_back(Domain::CreatureAlternative{
        .name = "Orc Spearman", .weight = 1u, .spawn_time = 4, .direction = 0});
    map.getTile(c)->setMonster(std::move(mon));

    const auto issues = Services::SpawnValidatorService::scanMap(map, nullptr);
    bool foundAltTime = false;
    for (const auto &iss : issues) {
      if (iss.type == Services::SpawnIssueType::InvalidSpawntime && iss.spawntime == 4) {
        foundAltTime = true;
      }
    }
    require(foundAltTime, "P2-05: SpawnValidatorService must detect alternative spawntime < 10s");

    Domain::History::HistoryManager hist;
    const auto rules = Domain::resolveFormatRules(map.getFormatProfile());
    const int32_t min_time = std::max<int32_t>(Config::Spawn::MIN_SPAWN_TIME,
                                               rules.min_spawn_time_sec);
    require(Services::SpawnValidatorService::fixAllSpawntimeIssues(
                map, &hist, issues, min_time, Config::Spawn::MAX_SPAWN_TIME) == 1u &&
                map.getTile(c)->getMonster()->alternatives[0].spawn_time == 10,
            "P2-05: fixAllSpawntimeIssues must clamp alternative spawntime to 10s");

    // P2-05c: EmptySpawnRegion reports effective NPC radius (4), not raw Monster radius (0)
    const Domain::Position npcOnlyPos{40, 20, 7};
    putGround(map, npcOnlyPos, ground);
    map.getTile(npcOnlyPos)->setSpawn(
        std::make_unique<Domain::Spawn>(npcOnlyPos, 0, Domain::SpawnKind::Npc, 4));
    Services::MapParityValidator pval;
    const auto rep = pval.scan(map, nullptr, 1u, nullptr);
    bool foundNpcRadius4 = false;
    for (const auto &iss : rep.issues) {
      if (iss.rule == Services::ParityRuleId::EmptySpawnRegion &&
          iss.position == npcOnlyPos &&
          iss.message.find("with radius 4") != std::string::npos) {
        foundNpcRadius4 = true;
      }
    }
    require(foundNpcRadius4,
            "P2-05: EmptySpawnRegion must report effective radius=4 for NPC-only spawn (not radius=0)");
  }

  // Single-alternative fixAllSpawntimeIssues must not mutate primary or sibling alternatives
  {
    Domain::ChunkedMap iso = makeMap(Domain::ServerFamily::Canary);
    const Domain::Position c{25, 25, 7};
    putGround(iso, c, ground);
    iso.getTile(c)->setSpawn(
        std::make_unique<Domain::Spawn>(c, 2, Domain::SpawnKind::Monster, 0));
    auto mon = std::make_unique<Domain::Creature>("Orc", 5, 2, false);
    mon->alternatives.push_back(Domain::CreatureAlternative{
        .name = "Orc Spearman", .weight = 1u, .spawn_time = 4, .direction = 0});
    mon->alternatives.push_back(Domain::CreatureAlternative{
        .name = "Orc Warrior", .weight = 1u, .spawn_time = 3, .direction = 0});
    iso.getTile(c)->setMonster(std::move(mon));

    const auto issues = Services::SpawnValidatorService::scanMap(iso, nullptr);
    const Services::SpawnIssue *alt0Issue = nullptr;
    for (const auto &iss : issues) {
      if (iss.type == Services::SpawnIssueType::InvalidSpawntime &&
          iss.is_alternative && iss.alternative_index == 0u) {
        alt0Issue = &iss;
      }
    }
    require(alt0Issue != nullptr, "Expected InvalidSpawntime issue for alt #0");
    Domain::History::HistoryManager hist;
    require(Services::SpawnValidatorService::fixSpawntimeIssue(iso, &hist, *alt0Issue, 10),
            "Single-alternative fixSpawntimeIssue must succeed");
    const auto *after = iso.getTile(c)->getMonster();
    require(after->spawn_time == 5 &&
                after->alternatives[0].spawn_time == 10 &&
                after->alternatives[1].spawn_time == 3,
            "Fixing alt #0 must leave primary (5) and alt #1 (3) untouched");
    require(!hist.undo(&iso, nullptr).empty() &&
                iso.getTile(c)->getMonster()->alternatives[0].spawn_time == 4,
            "Undo must restore alt #0 spawntime to 4");
  }

  // MixedSpawnExtractor / MapParityFixer: saturated 3x3 around orphan NPC must not overcount issues_fixed
  {
    Domain::ChunkedMap crowded = makeMap(Domain::ServerFamily::Canary);
    const Domain::Position center{50, 50, 7};
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        const Domain::Position p{center.x + dx, center.y + dy, 7};
        putGround(crowded, p, ground);
        crowded.getTile(p)->setSpawn(
            std::make_unique<Domain::Spawn>(p, 2, Domain::SpawnKind::Monster, 0));
      }
    }
    crowded.getTile(center)->setNpc(
        std::make_unique<Domain::Creature>("TrappedNpc", 60, 2, true));

    const std::array<Domain::Position, 1> centers = {center};
    const auto plan = Services::MixedSpawnExtractor::planExtraction(crowded, centers);
    require(plan.empty() && plan.resolved_source_spawns == 0u &&
                plan.unplaced_orphan_npcs == 1u,
            "Saturated 3x3 neighborhood must report 1 unplaced orphan and 0 resolved spawns");

    Services::MapParityValidator pval;
    const auto rep = pval.scan(crowded, nullptr, 1u, nullptr);
    const auto rules = Domain::resolveFormatRules(crowded.getFormatProfile());
    const auto fix = Services::MapParityFixer::fixAllSafe(crowded, nullptr, rules, rep.issues);
    require(fix.issues_fixed == 0u,
            "MapParityFixer must not claim MixedMonsterNpcSpawn fixed when 3x3 neighborhood is full");
  }

  // P2-05b: Unified TFS spawn in PZ containing ONLY NPCs must NOT trigger UnwalkableZone
  {
    Domain::ChunkedMap tfs = makeMap(Domain::ServerFamily::Tfs);
    const Domain::Position c{15, 15, 7};
    putGround(tfs, c, ground);
    tfs.getTile(c)->addFlag(Domain::TileFlag::ProtectionZone);
    tfs.getTile(c)->setSpawn(std::make_unique<Domain::Spawn>(
        c, 1, Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, 0));
    tfs.getTile(c)->setNpc(std::make_unique<Domain::Creature>("Banker", 60, 2, true));

    const auto issues = Services::SpawnValidatorService::scanMap(tfs, nullptr);
    for (const auto &iss : issues) {
      require(iss.type != Services::SpawnIssueType::UnwalkableZone,
              "P2-05: Unified TFS PZ spawn containing only NPCs must not emit UnwalkableZone");
    }
  }
}

} // namespace

TME_TEST_MAIN(NpcSpawnAndSplitParityTests) {
  try {
    Domain::ItemType ground{};
    ground.server_id = 100;
    ground.group = Domain::ItemGroup::Ground;

    testNpcSpawnBrushAndVisibility(&ground);
    testSplitIsolationAndTwoSlotTile(&ground);
    testUnifiedTfsAlternativesRoundTrip(&ground);
    testLargeRadiusAndProperties(&ground);
    testSpawnValidatorAlternativesPzAndEmptyNpcRadius(&ground);

    std::cout << "NpcSpawnAndSplitParityTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "NpcSpawnAndSplitParityTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
