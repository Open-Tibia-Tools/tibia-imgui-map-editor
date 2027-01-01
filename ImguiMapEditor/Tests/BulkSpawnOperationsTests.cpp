#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Selection/SelectionBucket.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/SpawnXmlReader.h"
#include "IO/SpawnXmlWriter.h"
#include "Presentation/Dialogs/BulkSpawnDialogController.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Selection/BulkSpawnOperations.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/BulkSpawnValueDialog.h"
#include "UI/Map/MapContextMenu.h"
#include "Tests/TestEntry.h"
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::Selection;
using namespace MapEditor::Services::Selection;
namespace BulkOps = MapEditor::Services::Selection::BulkSpawnOperations;
using MapEditor::Presentation::BulkSpawnDialogController;
using MapEditor::Presentation::BulkSpawnRequestStatus;
namespace Props = MapEditor::Services::Properties;
using MapEditor::UI::BulkSpawnValueDialog;
using MapEditor::UI::MapContextMenu;

void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

[[nodiscard]] bool isAsciiSafe(std::string_view text) noexcept {
  for (unsigned char c : text) {
    if (c >= 0x80u) {
      return false;
    }
  }
  return true;
}

class MockSessionViews final : public Core::IMapDocumentView,
                               public Core::ISessionHistoryView {
public:
  explicit MockSessionViews(ChunkedMap &map) : map_(map) {}

  ChunkedMap *getMap() override { return &map_; }
  const ChunkedMap *getMap() const override { return &map_; }
  const Services::ClientDataService *getClientData() const override { return nullptr; }
  const Services::ViewSettings *getViewSettings() const noexcept override {
    return nullptr;
  }
  Brushes::BrushSystem *getBrushSystem() const noexcept override {
    return nullptr;
  }

  void setModified(bool modified) override { modified_ = modified; }
  uint64_t getMapMutationEpoch() const noexcept override { return epoch_; }
  void notifyTilesMutatedRange(const Position *data, size_t count) override {
    const std::span<const Position> positions(data, count);
    ++notify_calls_;
    ++epoch_;
    last_mutated_.assign(positions.begin(), positions.end());
  }

  SelectionService &getSelectionService() override { return selection_; }
  const SelectionService &getSelectionService() const override {
    return selection_;
  }
  void clearSelection() override { selection_.clear(); }
  void deleteSelection() override {}

  bool canUndo() const override { return history_.canUndo(); }
  bool canRedo() const override { return history_.canRedo(); }
  std::string undo() override {
    return history_.undo(&map_, nullptr, &selection_);
  }
  std::string redo() override {
    return history_.redo(&map_, nullptr, &selection_);
  }
  History::HistoryManager &getHistoryManager() override { return history_; }

  size_t notifyCalls() const noexcept { return notify_calls_; }
  const std::vector<Position> &lastMutated() const noexcept {
    return last_mutated_;
  }

private:
  ChunkedMap &map_;
  SelectionService selection_;
  History::HistoryManager history_;
  bool modified_ = false;
  uint64_t epoch_ = 1;
  size_t notify_calls_ = 0;
  std::vector<Position> last_mutated_;
};

void setGround(ChunkedMap &map, const Position &pos, uint32_t sid = 100u) {
  map.getOrCreateTile(pos)->emplaceGround(sid, nullptr, 1, false);
}

void testSelectionBucketCreatureTracking() {
  SelectionBucket bucket;
  require(!bucket.hasCreatures() && !bucket.hasSpawns(),
          "empty bucket must report no creatures or spawns");

  const Position p1{10, 10, 7};
  const Position p2{11, 10, 7};
  const SelectionEntry c1{EntityId{p1, EntityType::Creature, 0}, 0};
  const SelectionEntry c2{EntityId{p2, EntityType::Creature, 0}, 0};
  const SelectionEntry s1{EntityId{p1, EntityType::Spawn, 0}, 0};

  require(bucket.add(c1) && bucket.hasCreatures(), "add creature");
  require(!bucket.add(c1), "duplicate creature add must be no-op");
  require(bucket.add(c2) && bucket.add(s1), "add second creature + spawn");

  size_t tiles = 0;
  size_t creature_tiles = 0;
  bucket.forEachPositionState(
      [&](const Position &, const SelectionBucket::TileSelectionState &st) {
        ++tiles;
        if (st.creature) ++creature_tiles;
      });
  require(tiles == 2u && creature_tiles == 2u, "forEachPositionState mismatch");

  require(bucket.remove(c1.id) && bucket.hasCreatures(), "remove 1 of 2");
  bucket.removeAllAt(p2);
  require(!bucket.hasCreatures() && bucket.hasSpawns(),
          "removeAllAt must decrement creature_count_ without losing spawns");

  SelectionService sel;
  sel.addEntity(c1);
  require(sel.hasSelectedCreatures(), "SelectionService hasSelectedCreatures");
  const auto snap = sel.createSnapshot();
  sel.clear();
  require(!sel.hasSelectedCreatures(), "clear() must reset creature_count_");
  sel.restoreSnapshot(snap);
  require(sel.hasSelectedCreatures(), "restoreSnapshot must restore count");
}

void testSummarizeSelectedSpawnsAndCreatures() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  SelectionService sel;

  const Position p_hi{20, 15, 7};
  const Position p_lo{10, 12, 7};
  const Position p_unsel{15, 12, 7};
  const Position p_npc{8, 10, 7};

  // Insert in reverse (z, y, x) order to verify deterministic ordering.
  setGround(map, p_hi);
  map.getTile(p_hi)->setSpawn(std::make_unique<Spawn>(p_hi, 5));
  auto demon = std::make_unique<Creature>("Demon", 120, 2, false);
  demon->alternatives.push_back(CreatureAlternative{"Hellhound", 50, 90, 2});
  demon->alternatives.push_back(CreatureAlternative{"Juggernaut", 25, 180, 1});
  map.getTile(p_hi)->setCreature(std::move(demon));

  setGround(map, p_lo);
  map.getTile(p_lo)->setSpawn(std::make_unique<Spawn>(p_lo, 3));
  map.getTile(p_lo)->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));

  setGround(map, p_unsel);
  map.getTile(p_unsel)->setSpawn(std::make_unique<Spawn>(p_unsel, 9));
  map.getTile(p_unsel)->setCreature(std::make_unique<Creature>("Hydra", 300, 2, false));

  setGround(map, p_npc);
  map.getTile(p_npc)->setCreature(std::make_unique<Creature>("The Oracle", 30, 2, true));

  sel.addEntity(SelectionEntry::forSpawn(p_hi));
  sel.addEntity(SelectionEntry::forCreature(p_hi));
  sel.addEntity(SelectionEntry::forSpawn(p_lo));
  sel.addEntity(SelectionEntry::forCreature(p_lo));
  sel.addEntity(SelectionEntry::forCreature(p_npc));
  sel.addEntity(SelectionEntry::forGround(p_unsel, 100u)); // ground only -> spawn/monster ignored

  require(BulkOps::hasSelectedSpawn(map, sel) &&
              BulkOps::hasSelectedMonster(map, sel),
          "expected both selected spawn and selected monster");

  const auto summary = BulkOps::summarizeSelectedSpawnsAndCreatures(map, sel);
  require(summary.spawn_count == 2u && !summary.common_spawn_size.has_value() &&
              summary.initial_spawn_size == 3 &&
              summary.monster_count == 2u &&
              !summary.common_monster_spawntime.has_value() &&
              summary.initial_monster_spawntime == 60 &&
              summary.alternative_monster_count == 2u,
          "deterministic (z,y,x) summary mismatch");

  // NPC-only selection must report hasSelectedMonster == false.
  sel.clear();
  sel.addEntity(SelectionEntry::forCreature(p_npc));
  require(!BulkOps::hasSelectedMonster(map, sel) &&
              !BulkOps::hasSelectedSpawn(map, sel),
          "NPC-only selection must not qualify for monster timer or spawn size");
}

void testApplyBulkSpawnSizeUnifiedAndUndoRedo() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  History::HistoryManager history;
  SelectionService sel;

  const Position p1{10, 10, 7};
  const Position p2{14, 10, 7};
  const Position p3{18, 10, 7};
  setGround(map, p1);
  setGround(map, p2);
  setGround(map, p3);

  // Unified XML load via SpawnXmlReader::makeSpawn sets npc_radius == radius.
  auto xmlSpawn = IO::SpawnXmlReader::makeSpawn(
      p1, 5, SpawnKind::Monster | SpawnKind::Npc);
  require(xmlSpawn.radius == 5 && xmlSpawn.npc_radius == 5, "makeSpawn trap");
  map.getTile(p1)->setSpawn(std::make_unique<Spawn>(xmlSpawn));
  map.getTile(p2)->setSpawn(std::make_unique<Spawn>(p2, 2));
  map.getTile(p3)->setSpawn(std::make_unique<Spawn>(p3, 8)); // unselected

  sel.addEntity(SelectionEntry::forSpawn(p1));
  sel.addEntity(SelectionEntry::forSpawn(p2));

  // Applying size 2: p2 skipped, p1 shrinks 5 -> 2 and clears stale npc_radius.
  const auto res = BulkOps::applyBulkSpawnSize(
      map, sel, &history, 2, kDefaultMaxSpawnSize, BulkSpawnSizeTarget::Both,
      &sel);
  require(res.updated_count == 1u && res.applied_value == 2 &&
              res.mutated_positions.size() == 1u &&
              res.mutated_positions[0] == p1 &&
              map.getTile(p1)->getSpawn()->radius == 2 &&
              map.getTile(p1)->getSpawn()->npc_radius == 0 &&
              map.getTile(p3)->getSpawn()->radius == 8 &&
              history.canUndo(),
          "unified shrink must update p1 only and clear stale npc_radius=0");

  // Verify SpawnXmlWriter emits radius="2" (proves std::max(radius, npc_radius) == 2).
  {
    TestHarness::ScopedTempDir tmp("ws4_bulk_spawn_xml");
    const auto out_path = tmp.path / "unified-spawn.xml";
    IO::SpawnWriteOptions opts;
    opts.filter = IO::SpawnKindFilter::All;
    opts.omit_empty_spawns = false;
    require(IO::SpawnXmlWriter::write(out_path, map, opts).success,
            "SpawnXmlWriter must succeed");
    std::ifstream ifs(out_path);
    const std::string xml((std::istreambuf_iterator<char>(ifs)),
                          std::istreambuf_iterator<char>());
    require(xml.find("centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"2\"") !=
                std::string::npos,
            "SpawnXmlWriter must emit shrunk unified radius=\"2\"");
  }

  // No-op repeat pushes zero additional history entries.
  const auto noop = BulkOps::applyBulkSpawnSize(
      map, sel, &history, 2, kDefaultMaxSpawnSize, BulkSpawnSizeTarget::Both,
      &sel);
  require(noop.updated_count == 0u && noop.mutated_positions.empty() &&
              !history.undo(&map, nullptr, &sel).empty() && !history.canUndo() &&
              !history.redo(&map, nullptr, &sel).empty(),
          "no-op bulk spawn size must not push history");

  // Clamping: 0 -> 1, 999 with max_radius=10 -> 10.
  const auto min_res = BulkOps::applyBulkSpawnSize(
      map, sel, &history, 0, 10, BulkSpawnSizeTarget::Both, &sel);
  require(min_res.updated_count == 2u && min_res.applied_value == 1 &&
              map.getTile(p1)->getSpawn()->radius == 1,
          "size 0 must clamp to 1");
  const auto max_res = BulkOps::applyBulkSpawnSize(
      map, sel, &history, 999, 10, BulkSpawnSizeTarget::Both, &sel);
  require(max_res.updated_count == 2u && max_res.applied_value == 10 &&
              map.getTile(p1)->getSpawn()->radius == 10 &&
              map.getTile(p1)->getSpawn()->npc_radius == 0,
          "size 999 with max_radius=10 must clamp to 10");

  // Undo/Redo round-trip restores original XML-loaded unified spawn + selection.
  require(!history.undo(&map, nullptr, &sel).empty(), "undo #1");
  require(!history.undo(&map, nullptr, &sel).empty(), "undo #2");
  require(!history.undo(&map, nullptr, &sel).empty(), "undo #3");
  require(map.getTile(p1)->getSpawn()->radius == 5 &&
              map.getTile(p1)->getSpawn()->npc_radius == 5 &&
              sel.isSpawnSelected(p1) && sel.isSpawnSelected(p2),
          "undo must restore original radius=5, npc_radius=5, and selection");
  require(!history.redo(&map, nullptr, &sel).empty() &&
              map.getTile(p1)->getSpawn()->radius == 2 &&
              map.getTile(p1)->getSpawn()->npc_radius == 0,
          "redo must reapply unified shrink");
}

void testApplyBulkSpawnSizeOtbm5SplitSpawns() {
  ChunkedMap map;
  map.createNew(64, 64, 1525);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = OtbmVersion::V5, .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
  History::HistoryManager history;
  SelectionService sel;

  const Position p_mon{10, 10, 7};
  const Position p_npc{14, 10, 7};
  const Position p_shared{18, 10, 7};
  setGround(map, p_mon);
  setGround(map, p_npc);
  setGround(map, p_shared);

  map.getTile(p_mon)->setSpawn(
      std::make_unique<Spawn>(p_mon, 4, SpawnKind::Monster, 0));
  map.getTile(p_npc)->setSpawn(
      std::make_unique<Spawn>(p_npc, 4, SpawnKind::Npc, 4));
  map.getTile(p_shared)->setSpawn(std::make_unique<Spawn>(
      p_shared, 2, SpawnKind::Monster | SpawnKind::Npc, 5));

  sel.addEntity(SelectionEntry::forSpawn(p_mon));
  sel.addEntity(SelectionEntry::forSpawn(p_npc));
  sel.addEntity(SelectionEntry::forSpawn(p_shared));

  const auto summary = BulkOps::summarizeSelectedSpawnsAndCreatures(map, sel);
  require(summary.spawn_count == 3u && summary.monster_spawn_count == 2u &&
              summary.npc_spawn_count == 2u && summary.has_split_npc_radii &&
              !summary.common_spawn_size.has_value() &&
              summary.initial_monster_spawn_size == 4 &&
              summary.initial_npc_spawn_size == 4,
          "split-spawn summary mismatch");

  // MonsterOnly -> updates Monster-only + Shared monster radius, skips NPC-only.
  const auto mon_res = BulkOps::applyBulkSpawnSize(
      map, sel, &history, 7, 30, BulkSpawnSizeTarget::MonsterOnly, &sel);
  require(mon_res.updated_count == 2u &&
              map.getTile(p_mon)->getSpawn()->radius == 7 &&
              map.getTile(p_mon)->getSpawn()->npc_radius == 0 &&
              map.getTile(p_npc)->getSpawn()->radius == 4 &&
              map.getTile(p_shared)->getSpawn()->radius == 7 &&
              map.getTile(p_shared)->getSpawn()->npc_radius == 5,
          "MonsterOnly update mismatch");

  // NpcOnly (shrink to 2) -> shrinks NPC-only (keeps radius=0, sets npc_radius=2) and Shared npc_radius only.
  const auto npc_res = BulkOps::applyBulkSpawnSize(
      map, sel, &history, 2, 30, BulkSpawnSizeTarget::NpcOnly, &sel);
  require(npc_res.updated_count == 2u &&
              map.getTile(p_mon)->getSpawn()->radius == 7 &&
              map.getTile(p_npc)->getSpawn()->radius == 0 &&
              map.getTile(p_npc)->getSpawn()->npc_radius == 2 &&
              map.getTile(p_shared)->getSpawn()->radius == 7 &&
              map.getTile(p_shared)->getSpawn()->npc_radius == 2,
          "NpcOnly shrink mismatch");

  // Both -> syncs all 3 while keeping Monster-only npc_radius==0 and NPC-only radius==0.
  const auto both_res = BulkOps::applyBulkSpawnSize(
      map, sel, &history, 6, 30, BulkSpawnSizeTarget::Both, &sel);
  require(both_res.updated_count == 3u &&
              map.getTile(p_mon)->getSpawn()->radius == 6 &&
              map.getTile(p_mon)->getSpawn()->npc_radius == 0 &&
              map.getTile(p_npc)->getSpawn()->radius == 0 &&
              map.getTile(p_npc)->getSpawn()->npc_radius == 6 &&
              map.getTile(p_shared)->getSpawn()->radius == 6 &&
              map.getTile(p_shared)->getSpawn()->npc_radius == 6,
          "Both update mismatch");

  for (int i = 0; i < 3; ++i) {
    require(!history.undo(&map, nullptr, &sel).empty(), "undo split step");
  }
  require(map.getTile(p_mon)->getSpawn()->radius == 4 &&
              map.getTile(p_npc)->getSpawn()->radius == 4 &&
              map.getTile(p_npc)->getSpawn()->npc_radius == 4 &&
              map.getTile(p_shared)->getSpawn()->radius == 2 &&
              map.getTile(p_shared)->getSpawn()->npc_radius == 5,
          "undo must restore exact split-spawn radii");

  // Regression: mixed OTBM5 split spawns with implicit zero radius preserve the
  // untouched kind's effective radius and skip no-op updates.
  {
    ChunkedMap mixed_map;
    mixed_map.createNew(64, 64, 1525);
    mixed_map.setFormatProfile(MapFormatProfile{
        .otbm_version = OtbmVersion::V5, .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
    History::HistoryManager mixed_hist;
    SelectionService mixed_sel;
    const Position p_mix{12, 12, 7}, p_npc_at_4{16, 12, 7}, p_sym{24, 12, 7};
    setGround(mixed_map, p_mix);
    setGround(mixed_map, p_npc_at_4);
    setGround(mixed_map, p_sym);
    mixed_map.getTile(p_mix)->setSpawn(std::make_unique<Spawn>(
        p_mix, 5, SpawnKind::Monster | SpawnKind::Npc, 0));
    mixed_map.getTile(p_mix)->setCreature(
        std::make_unique<Creature>("Demon", 60, 2, false));
    mixed_map.getTile(p_npc_at_4)->setCreature(
        std::make_unique<Creature>("Sam", 60, 2, true));
    mixed_map.getTile(p_sym)->setSpawn(std::make_unique<Spawn>(
        p_sym, 0, SpawnKind::Monster | SpawnKind::Npc, 5));
    mixed_sel.addEntity(SelectionEntry::forSpawn(p_mix));
    auto applySize = [&](int32_t sz, BulkSpawnSizeTarget tgt) {
      return BulkOps::applyBulkSpawnSize(mixed_map, mixed_sel, &mixed_hist, sz,
                                         30, tgt, &mixed_sel);
    };
    require(applySize(5, BulkSpawnSizeTarget::NpcOnly).updated_count == 0u &&
                applySize(5, BulkSpawnSizeTarget::MonsterOnly).updated_count == 0u &&
                applySize(5, BulkSpawnSizeTarget::Both).updated_count == 0u &&
                !mixed_hist.canUndo(),
            "mixed npc_radius==0 spawn at existing effective radius must be no-op");

    const auto shrink_mon = applySize(2, BulkSpawnSizeTarget::MonsterOnly);
    const Spawn *after_mon = mixed_map.getTile(p_mix)->getSpawn();
    require(shrink_mon.updated_count == 1u && after_mon->radius == 2 &&
                after_mon->npc_radius == 5 &&
                after_mon->effectiveRadius(false) == 2 &&
                after_mon->effectiveRadius(true) == 5,
            "MonsterOnly shrink on npc_radius==0 mixed spawn must preserve NPC radius 5");
    TestHarness::ScopedTempDir tmp("ws4_mixed_split_xml");
    const auto mon_xml = tmp.path / "world-monster.xml";
    const auto npc_xml = tmp.path / "world-npc.xml";
    const auto mix_rules = Domain::resolveFormatRules(mixed_map.getFormatProfile());
    require(IO::SpawnXmlWriter::write(mon_xml, mixed_map, {IO::SpawnKindFilter::MonstersOnly, mix_rules}).success &&
                IO::SpawnXmlWriter::write(npc_xml, mixed_map, {IO::SpawnKindFilter::NpcsOnly, mix_rules}).success,
            "mixed split SpawnXmlWriter must succeed");
    auto readAll = [](const std::filesystem::path &p) {
      std::ifstream ifs(p);
      return std::string((std::istreambuf_iterator<char>(ifs)), {});
    };
    const std::string mon_text = readAll(mon_xml), npc_text = readAll(npc_xml);
    require(mon_text.find("centerx=\"12\" centery=\"12\" centerz=\"7\" radius=\"2\"") != std::string::npos &&
                npc_text.find("centerx=\"12\" centery=\"12\" centerz=\"7\" radius=\"5\"") != std::string::npos &&
                npc_text.find("name=\"Sam\"") != std::string::npos,
            "SpawnXmlWriter must emit preserved NPC radius=\"5\" and Sam alongside Monster radius=\"2\"");
    require(!mixed_hist.undo(&mixed_map, nullptr, &mixed_sel).empty() &&
                mixed_map.getTile(p_mix)->getSpawn()->radius == 5 &&
                mixed_map.getTile(p_mix)->getSpawn()->npc_radius == 0,
            "undo must restore original (5, 0) mixed split spawn");
    mixed_sel.clear();
    mixed_sel.addEntity(SelectionEntry::forSpawn(p_sym));
    const auto shrink_npc = applySize(2, BulkSpawnSizeTarget::NpcOnly);
    const Spawn *after_sym = mixed_map.getTile(p_sym)->getSpawn();
    require(shrink_npc.updated_count == 1u && after_sym->radius == 5 &&
                after_sym->npc_radius == 2 &&
                after_sym->effectiveRadius(false) == 5 &&
                after_sym->effectiveRadius(true) == 2,
            "NpcOnly shrink on radius==0 mixed spawn must preserve Monster radius 5");
  }
}

void testPropertyApplierUnifiedShrinkA3() {
  ChunkedMap unified;
  unified.createNew(32, 32, 1098);
  History::HistoryManager history;
  const Position p{6, 6, 7};
  setGround(unified, p);
  unified.getTile(p)->setSpawn(std::make_unique<Spawn>(
      IO::SpawnXmlReader::makeSpawn(p, 5, SpawnKind::Monster | SpawnKind::Npc)));
  const uint64_t id = unified.getTile(p)->getSpawn()->getInstanceId();
  const auto plan = Props::PropertyPlanner::planSpawnEdit(
      unified, {Props::PropertyTargetKind::Spawn, p, id}, {.radius = 2});
  const auto edit = Props::PropertyApplier::applySpawnEdit(unified, &history, nullptr, plan);
  require(edit.applied && !edit.target_missing &&
              unified.getTile(p)->getSpawn()->radius == 2 &&
              unified.getTile(p)->getSpawn()->npc_radius == 0,
          "A3: unified applySpawnEdit shrink must clear stale npc_radius");
  require(!history.undo(&unified, nullptr).empty() && unified.getTile(p)->getSpawn()->radius == 5 &&
              unified.getTile(p)->getSpawn()->npc_radius == 5, "A3 undo mismatch");
  require(!history.redo(&unified, nullptr).empty() && unified.getTile(p)->getSpawn()->radius == 2 &&
              unified.getTile(p)->getSpawn()->npc_radius == 0, "A3 redo mismatch");
}

void testApplyBulkMonsterSpawnTimerAndAlternatives() {
  ChunkedMap map;
  map.createNew(64, 64, 1525);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = OtbmVersion::V5, .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
  History::HistoryManager history;
  SelectionService sel;

  const Position p_m1{10, 10, 7};
  const Position p_m2{12, 10, 7};
  const Position p_npc{14, 10, 7};
  const Position p_unsel{16, 10, 7};
  for (const Position &p : {p_m1, p_m2, p_npc, p_unsel}) {
    setGround(map, p);
  }

  auto m1 = std::make_unique<Creature>("Demon", 60, 2, false);
  m1->alternatives.push_back(CreatureAlternative{"Behemoth", 30, 90, 2});
  map.getTile(p_m1)->setCreature(std::move(m1));
  map.getTile(p_m2)->setCreature(std::make_unique<Creature>("Dragon", 180, 2, false));
  map.getTile(p_npc)->setCreature(std::make_unique<Creature>("Sam", 45, 2, true));
  map.getTile(p_unsel)->setCreature(std::make_unique<Creature>("Orc", 50, 2, false));

  sel.addEntity(SelectionEntry::forCreature(p_m1));
  sel.addEntity(SelectionEntry::forCreature(p_m2));
  sel.addEntity(SelectionEntry::forCreature(p_npc));

  // Default REDUX-WX parity: include_alternatives == false.
  const auto r1 = BulkOps::applyBulkMonsterSpawnTimer(map, sel, &history, 180, false, &sel);
  require(r1.updated_count == 1u && r1.applied_value == 180 &&
              r1.mutated_positions.size() == 1u && r1.mutated_positions[0] == p_m1 &&
              map.getTile(p_m1)->getCreature()->spawn_time == 180 &&
              map.getTile(p_m1)->getCreature()->alternatives[0].spawn_time == 90 &&
              map.getTile(p_npc)->getCreature()->spawn_time == 45 &&
              map.getTile(p_unsel)->getCreature()->spawn_time == 50,
          "default bulk timer must preserve alternatives, NPC, and unselected");

  // No-op repeat pushes zero history entries.
  const auto noop = BulkOps::applyBulkMonsterSpawnTimer(map, sel, &history, 180, false, &sel);
  require(noop.updated_count == 0u &&
              !history.undo(&map, nullptr, &sel).empty() && !history.canUndo() &&
              !history.redo(&map, nullptr, &sel).empty(),
          "no-op bulk timer must not push history");

  // include_alternatives=true updates alternative even when primary matches.
  const auto r_alt = BulkOps::applyBulkMonsterSpawnTimer(map, sel, &history, 180, true, &sel);
  require(r_alt.updated_count == 1u &&
              map.getTile(p_m1)->getCreature()->alternatives[0].spawn_time == 180 &&
              !history.undo(&map, nullptr, &sel).empty() &&
              map.getTile(p_m1)->getCreature()->alternatives[0].spawn_time == 90 &&
              history.canUndo() &&
              !history.redo(&map, nullptr, &sel).empty() &&
              map.getTile(p_m1)->getCreature()->alternatives[0].spawn_time == 180,
          "include_alternatives=true must update differing alternative timers");

  // Clamping: 0 -> 10 (P1-10 global MIN_SPAWN_TIME), 999999 -> 86400.
  const auto r_low = BulkOps::applyBulkMonsterSpawnTimer(map, sel, &history, 0, true, &sel);
  require(r_low.updated_count == 2u && r_low.applied_value == 10 &&
              map.getTile(p_m1)->getCreature()->spawn_time == 10 &&
              map.getTile(p_m1)->getCreature()->alternatives[0].spawn_time == 10,
          "timer 0 must clamp to 10");

  const auto r_high = BulkOps::applyBulkMonsterSpawnTimer(map, sel, &history, 999999, false, &sel);
  require(r_high.updated_count == 2u && r_high.applied_value == 86400 &&
              map.getTile(p_m1)->getCreature()->spawn_time == 86400 &&
              map.getTile(p_m1)->getCreature()->alternatives[0].spawn_time == 10 &&
              map.getTile(p_npc)->getCreature()->spawn_time == 45,
          "timer 999999 must clamp to 86400 and leave NPC untouched");

  for (int i = 0; i < 4; ++i) {
    require(!history.undo(&map, nullptr, &sel).empty(), "undo timer step");
  }
  require(map.getTile(p_m1)->getCreature()->spawn_time == 60 &&
              map.getTile(p_m1)->getCreature()->alternatives[0].spawn_time == 90 &&
              map.getTile(p_m2)->getCreature()->spawn_time == 180,
          "undo must restore original primary and alternative timers");
  require(!history.redo(&map, nullptr, &sel).empty() &&
              map.getTile(p_m1)->getCreature()->spawn_time == 180 &&
              map.getTile(p_m1)->getCreature()->alternatives[0].spawn_time == 90,
          "redo must reapply first timer edit");
}

void testBulkSpawnDialogAndControllerLifecycle() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(64, 64, 1525);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = OtbmVersion::V5, .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
  MockSessionViews session(map);

  const Position p1{10, 10, 7};
  const Position p2{12, 10, 7};
  setGround(map, p1);
  setGround(map, p2);
  map.getTile(p1)->setSpawn(
      std::make_unique<Spawn>(p1, 2, SpawnKind::Monster | SpawnKind::Npc, 5));
  map.getTile(p2)->setSpawn(
      std::make_unique<Spawn>(p2, 4, SpawnKind::Monster, 0));
  auto m1 = std::make_unique<Creature>("Dragon", 60, 2, false);
  m1->alternatives.push_back(CreatureAlternative{"Dragon Lord", 40, 120, 2});
  map.getTile(p1)->setCreature(std::move(m1));
  map.getTile(p2)->setCreature(std::make_unique<Creature>("Demon", 90, 2, false));

  BulkSpawnValueDialog dialog;
  BulkSpawnDialogController controller;
  constexpr uint64_t kSessionA = 101u;
  constexpr uint64_t kSessionB = 202u;

  auto pumpFrame = [&](uint64_t active_id) {
    TestHarness::runImGuiFrame([&] {
      controller.processFrame({.dialog = &dialog, .document = &session,
                               .history = &session, .active_session_id = active_id,
                               .show_notifications = false});
    });
  };
  auto pumpPopupReady = [&](uint64_t active_id) {
    for (int i = 0; i < 3; ++i) pumpFrame(active_id);
  };
  auto pressKeyAndPump = [&](ImGuiKey key, uint64_t active_id) {
    ImGui::GetIO().AddKeyEvent(key, true);
    pumpFrame(active_id);
    ImGui::GetIO().AddKeyEvent(key, false);
  };
  auto typeBulkValue = [&](const char *digits, uint64_t active_id) {
    ImGuiWindow *win = PropertiesUiTestSupport::findWindowContaining(
        dialog.getOptions().title);
    require(win != nullptr && win->WasActive,
            "BulkSpawnValueDialog window must be open");
    PropertiesUiTestSupport::setInputTextValue(
        win, win->GetID("##BulkSpawnValue"), digits, [&]() { pumpFrame(active_id); });
  };
  auto requestSize = [&](int32_t max_radius = 12) {
    return controller.requestChangeSpawnSize({
        .dialog = &dialog, .map = &map, .selection = &session.getSelectionService(),
        .session_id = kSessionA, .max_spawn_radius = max_radius, .show_notifications = false});
  };
  auto requestTimer = [&]() {
    return controller.requestChangeSpawnTimer({
        .dialog = &dialog, .map = &map, .selection = &session.getSelectionService(),
        .session_id = kSessionA, .show_notifications = false});
  };

  // Empty selection -> NothingSelected, dialog stays closed.
  require(requestSize() == BulkSpawnRequestStatus::NothingSelected &&
              !dialog.isOpen() && !controller.hasPending(),
          "empty selection must not open modal");

  session.getSelectionService().addEntity(SelectionEntry::forSpawn(p1));
  session.getSelectionService().addEntity(SelectionEntry::forSpawn(p2));
  session.getSelectionService().addEntity(SelectionEntry::forCreature(p1));
  session.getSelectionService().addEntity(SelectionEntry::forCreature(p2));

  // 1. Change Spawn Size: ASCII-safe labels, target switching, clamping, confirm.
  require(requestSize(12) == BulkSpawnRequestStatus::OpenedDialog &&
              dialog.isOpen() && controller.hasPending(),
          "Change Spawn Size must open modal");
  require(isAsciiSafe(dialog.getOptions().title) &&
              isAsciiSafe(dialog.getOptions().summary) &&
              isAsciiSafe(dialog.getOptions().field_label) &&
              isAsciiSafe(dialog.getOptions().input_tooltip),
          "all dialog labels must be ASCII-safe");
  require(dialog.getOptions().values_differ && dialog.getValue() == 2,
          "mixed split spawns must report values_differ=true and initial=2");

  dialog.setSizeTarget(BulkSpawnSizeTarget::NpcOnly);
  require(dialog.getSizeTarget() == BulkSpawnSizeTarget::NpcOnly &&
              !dialog.getOptions().npc_values_differ && dialog.getValue() == 5,
          "NpcOnly target must select single NPC radius=5 without mixed flag");
  pumpPopupReady(kSessionA);
  typeBulkValue("99", kSessionA);
  require(dialog.isOpen() && controller.hasPending() && dialog.getValue() == 12,
          "InputInt must clamp to max_spawn_radius");
  typeBulkValue("3", kSessionA);
  require(dialog.isOpen() && controller.hasPending() && dialog.getValue() == 3,
          "InputInt updates value keeping dialog open");
  pressKeyAndPump(ImGuiKey_Enter, kSessionA);
  require(!dialog.isOpen() && !controller.hasPending() &&
              map.getTile(p1)->getSpawn()->radius == 2 &&
              map.getTile(p1)->getSpawn()->npc_radius == 3 &&
              map.getTile(p2)->getSpawn()->radius == 4 &&
              session.notifyCalls() == 1u &&
              session.lastMutated().size() == 1u &&
              session.lastMutated()[0] == p1,
          "confirming NpcOnly=3 must update p1 npc_radius and notify");

  // 2. Cancel path leaves monsters untouched.
  require(requestTimer() == BulkSpawnRequestStatus::OpenedDialog &&
              !dialog.includeAlternatives() && dialog.getOptions().values_differ,
          "Change Spawn Timer must default include_alternatives=false");
  pumpPopupReady(kSessionA);
  typeBulkValue("300", kSessionA);
  pressKeyAndPump(ImGuiKey_Escape, kSessionA);
  require(!dialog.isOpen() && !controller.hasPending() &&
              map.getTile(p1)->getCreature()->spawn_time == 60 &&
              map.getTile(p2)->getCreature()->spawn_time == 90 &&
              session.notifyCalls() == 1u,
          "cancelling dialog must leave map untouched");

  // 3. SessionID mismatch guard prevents cross-tab mutation on confirm.
  require(requestTimer() == BulkSpawnRequestStatus::OpenedDialog,
          "re-open timer dialog for SessionID mismatch");
  pumpPopupReady(kSessionA);
  typeBulkValue("240", kSessionA);
  if (ImGuiWindow *win = PropertiesUiTestSupport::findWindowContaining(
          dialog.getOptions().title)) {
    PropertiesUiTestSupport::activateItem(
        win, win->GetID("Also update weighted alternatives (1)"),
        [&]() { pumpFrame(kSessionA); });
  }
  require(dialog.getValue() == 240 && dialog.includeAlternatives(),
          "checkbox toggles includeAlternatives");
  pressKeyAndPump(ImGuiKey_Enter, kSessionB);
  require(!dialog.isOpen() && !controller.hasPending() &&
              map.getTile(p1)->getCreature()->spawn_time == 60 &&
              map.getTile(p1)->getCreature()->alternatives[0].spawn_time == 120 &&
              session.notifyCalls() == 1u,
          "SessionID mismatch must never mutate the active map");

  // 4. cancelIfSession ignores unrelated sessions and cancels owning session.
  require(requestTimer() == BulkSpawnRequestStatus::OpenedDialog,
          "open timer dialog for cancelIfSession");
  pumpFrame(kSessionA);
  controller.cancelIfSession(kSessionB, &dialog);
  require(dialog.isOpen() && controller.hasPending(), "unrelated cancel no-op");
  controller.cancelIfSession(kSessionA, &dialog);
  require(!dialog.isOpen() && !controller.hasPending(), "owning cancel resets");
  pumpFrame(kSessionA); // drain deferred popup close

  // 5. Template composite session overloads notify cleanly.
  const auto via_session = BulkOps::applyBulkMonsterSpawnTimer(session, 150, true);
  require(via_session.updated_count == 2u &&
              map.getTile(p1)->getCreature()->spawn_time == 150 &&
              map.getTile(p1)->getCreature()->alternatives[0].spawn_time == 150 &&
              map.getTile(p2)->getCreature()->spawn_time == 150 &&
              session.notifyCalls() == 2u &&
              session.lastMutated().size() == 2u,
          "session overload must mutate and call notifyTilesMutated");

  // 6. MapContextMenu smoke render with multi-tile selection.
  MapContextMenu ctx_menu;
  TestHarness::runImGuiFrame([&] {
    if (ImGui::Begin("TestCanvas")) {
      ctx_menu.show(p1);
      const auto act = ctx_menu.render(MapContextMenu::RenderContext{
          .document = &session, .history = &session});
      require(std::holds_alternative<std::monostate>(act),
              "Unclicked MapContextMenu must return monostate");
    }
    ImGui::End();
  });
  require(ctx_menu.isOpen(),
          "MapContextMenu must stay open during multi-tile render");
}

} // namespace

TME_TEST_MAIN(BulkSpawnOperationsTests) {
  try {
    testSelectionBucketCreatureTracking();
    testSummarizeSelectedSpawnsAndCreatures();
    testApplyBulkSpawnSizeUnifiedAndUndoRedo();
    testApplyBulkSpawnSizeOtbm5SplitSpawns();
    testPropertyApplierUnifiedShrinkA3();
    testApplyBulkMonsterSpawnTimerAndAlternatives();
    testBulkSpawnDialogAndControllerLifecycle();
    std::cout << "BulkSpawnOperationsTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "BulkSpawnOperationsTests FAILED: " << ex.what() << '\n';
    return 1;
  }
}
