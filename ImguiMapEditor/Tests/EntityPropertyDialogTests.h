#pragma once

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Map/EntityPropertyService.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/Properties/CreaturePropertiesDialog.h"
#include "UI/Dialogs/Properties/ItemPropertiesDialog.h"
#include "UI/Dialogs/Properties/SpawnPropertiesDialog.h"
#include "UI/Widgets/Properties/PropertyPanelRenderer.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace EntityPropertyDialogTests {

inline void requireCheck(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

inline void testCreatureAndSpawnPropertiesDialogs() {
  using namespace MapEditor;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services::Map;

  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = 4, .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
  History::HistoryManager history;

  // 1) CreaturePropertiesDialog: real valid-value edit, cancel, no-op, undo/redo, ABA close.
  const Position cPos{4, 4, 7};
  auto *cTile = map.getOrCreateTile(cPos);
  cTile->setCreature(std::make_unique<Creature>("Rat", 60, 2, false));

  UI::CreaturePropertiesDialog cDlg;
  int cSavedCount = 0;
  auto openCreatureDlg = [&](uint64_t id) {
    const Creature *c = cTile->getCreature();
    cDlg.open(UI::CreaturePropertiesDialog::OpenArgs{
        .creature_name = c->name,
        .position = cPos,
        .initial_spawn_time = c->spawn_time,
        .initial_direction = c->direction,
        .on_apply =
            [&map, &history, cPos, id](const CreaturePropertyEdit &edit) {
              return EntityPropertyService::applyCreatureProperties(
                  map, &history, cPos, id, edit);
            },
        .is_target_alive =
            [&map, cPos, id]() {
              return EntityPropertyService::isCreatureAlive(&map, cPos, id);
            },
        .on_saved = [&]() { ++cSavedCount; },
    });
  };

  openCreatureDlg(cTile->getCreature()->getInstanceId());
  requireCheck(cDlg.isOpen(), "CreaturePropertiesDialog must be open");
  TestHarness::runImGuiFrame([&] { cDlg.render(); });
  requireCheck(cDlg.isOpen(), "Live CreaturePropertiesDialog must remain open");

  // Cancel discards edits without mutating target.
  cDlg.setEditValues({.spawn_time = 180, .direction = 0});
  cDlg.close();
  requireCheck(!cDlg.isOpen() && cSavedCount == 0 &&
                   cTile->getCreature()->spawn_time == 60 &&
                   cTile->getCreature()->direction == 2,
               "close() must discard edits without mutating creature");

  // Real valid-value edit via setEditValues() -> onSave().
  openCreatureDlg(cTile->getCreature()->getInstanceId());
  cDlg.setEditValues({.spawn_time = 90, .direction = 3});
  const auto cVals = cDlg.getEditValues();
  requireCheck(
      cVals.spawn_time == 90 && cVals.direction == 3,
      "getEditValues must reflect setEditValues on CreaturePropertiesDialog");
  requireCheck(cDlg.onSave(), "Valid-value onSave() must return true");
  requireCheck(cTile->getCreature()->spawn_time == 90 &&
                   cTile->getCreature()->direction == 3,
               "onSave() must persist edited spawn_time and direction");
  requireCheck(!cDlg.onSave(), "Unchanged second onSave() must return false");

  requireCheck(!history.undo(&map, nullptr).empty() &&
                   cTile->getCreature()->spawn_time == 60 &&
                   cTile->getCreature()->direction == 2,
               "Undo creature dialog save failed");
  requireCheck(!history.redo(&map, nullptr).empty() &&
                   cTile->getCreature()->spawn_time == 90 &&
                   cTile->getCreature()->direction == 3,
               "Redo creature dialog save failed");

  // ABA replace while open -> onSave fails and closes, render auto-closes.
  openCreatureDlg(cTile->getCreature()->getInstanceId());
  cDlg.setEditValues({.spawn_time = 200, .direction = 1});
  cTile->removeCreature();
  cTile->setCreature(std::make_unique<Creature>("Rat", 60, 2, false));
  requireCheck(!cDlg.onSave() && !cDlg.isOpen() &&
                   cTile->getCreature()->spawn_time == 60,
               "onSave() after ABA creature replacement must fail and close cleanly");

  openCreatureDlg(cTile->getCreature()->getInstanceId());
  cTile->removeCreature();
  cTile->setCreature(std::make_unique<Creature>("Rat", 60, 2, false));
  TestHarness::runImGuiFrame([&] { cDlg.render(); });
  requireCheck(!cDlg.isOpen(),
               "render() after ABA creature replacement must auto-close");

  // 2) SpawnPropertiesDialog: real valid-value edit + split npc_radius + ABA close.
  const Position sPos{8, 8, 7};
  auto *sTile = map.getOrCreateTile(sPos);
  sTile->setSpawn(std::make_unique<Spawn>(
      sPos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));

  UI::SpawnPropertiesDialog sDlg;
  auto openSpawnDlg = [&](uint64_t id) {
    const Spawn *s = sTile->getSpawn();
    sDlg.open(UI::SpawnPropertiesDialog::OpenArgs{
        .position = sPos,
        .initial_radius = s->radius,
        .initial_npc_radius = s->npc_radius,
        .show_npc_radius = map.getFormatProfile().usesSplitSpawns(),
        .on_apply =
            [&map, &history, sPos, id](const SpawnPropertyEdit &edit) {
              return EntityPropertyService::applySpawnProperties(
                  map, &history, sPos, id, edit);
            },
        .is_target_alive =
            [&map, sPos, id]() {
              return EntityPropertyService::isSpawnAlive(&map, sPos, id);
            },
    });
  };

  openSpawnDlg(sTile->getSpawn()->getInstanceId());
  requireCheck(sDlg.showsNpcRadius(),
               "Split-spawn map must show NPC Radius in SpawnPropertiesDialog");
  sDlg.setEditValues({.radius = 7, .npc_radius = 5});
  const auto sVals = sDlg.getEditValues();
  requireCheck(sVals.radius == 7 && sVals.npc_radius == std::optional<int32_t>(5),
               "getEditValues must reflect setEditValues on SpawnPropertiesDialog");
  requireCheck(sDlg.onSave() && sTile->getSpawn()->radius == 7 &&
                   sTile->getSpawn()->npc_radius == 5,
               "SpawnPropertiesDialog valid-value onSave() must persist radii");
  requireCheck(!sDlg.onSave(),
               "Unchanged SpawnPropertiesDialog onSave() must be no-op");
  requireCheck(!history.undo(&map, nullptr).empty() &&
                   sTile->getSpawn()->radius == 3 &&
                   sTile->getSpawn()->npc_radius == 2,
               "Undo spawn dialog save failed");
  requireCheck(!history.redo(&map, nullptr).empty() &&
                   sTile->getSpawn()->radius == 7 &&
                   sTile->getSpawn()->npc_radius == 5,
               "Redo spawn dialog save failed");

  openSpawnDlg(sTile->getSpawn()->getInstanceId());
  sTile->removeSpawn();
  sTile->setSpawn(std::make_unique<Spawn>(
      sPos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
  TestHarness::runImGuiFrame([&] { sDlg.render(); });
  requireCheck(!sDlg.isOpen(),
               "SpawnPropertiesDialog::render() must auto-close after ABA spawn replacement");
}

inline MapEditor::UI::ItemPropertiesDialog::OpenArgs makeBagDialogOpenArgs(
    MapEditor::Domain::ChunkedMap &map,
    MapEditor::Domain::History::HistoryManager &history,
    const MapEditor::Domain::Position &pos, uint64_t id, int &savedCount) {
  using namespace MapEditor;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services::Map;

  const Item *it = EntityPropertyService::findItem(&map, pos, id);
  requireCheck(it != nullptr,
               "Expected live item when opening ItemPropertiesDialog");
  ItemPropertyEdit init{};
  init.action_id = it->getActionId();
  init.unique_id = it->getUniqueId();
  init.count = it->getCount();
  init.charges = it->getCharges();
  init.tier = it->getTier();
  init.depot_id = it->getDepotId();
  init.fluid_type = it->getSubtype();
  init.text = it->getText();
  if (const auto *tp = it->getTeleportDestination()) {
    init.teleport_dest = *tp;
  }
  init.door_id = it->getDoorId();

  const ItemType *type = it->getType();
  const auto caps = EntityPropertyService::resolveItemCapabilities(
      *it, map.getVersion().otbm_version);
  return UI::ItemPropertiesDialog::OpenArgs{
      .server_id = static_cast<uint16_t>(it->getServerId()),
      .container_volume = type ? type->volume : uint16_t{0},
      .is_stackable = caps.is_stackable,
      .is_fluid = caps.is_fluid,
      .is_depot = caps.is_depot,
      .is_door = caps.is_door,
      .is_teleport = caps.is_teleport,
      .is_writable = caps.is_writable,
      .has_charges = caps.has_charges,
      .supports_tier = caps.supports_tier,
      .initial_values = std::move(init),
      .on_apply =
          [&map, &history, pos, id](const ItemPropertyEdit &edit) {
            return EntityPropertyService::applyItemProperties(
                map, &history, pos, id, edit);
          },
      .on_remove_container_item =
          [&map, &history, pos, id](size_t idx) {
            return EntityPropertyService::removeContainerItem(
                map, &history, pos, id, idx);
          },
      .read_container_slots =
          [&map, pos,
           id](std::vector<UI::ItemPropertiesDialog::ContainerSlotView> &out) {
            const Item *cur = EntityPropertyService::findItem(&map, pos, id);
            if (!cur) {
              return;
            }
            for (const auto &child : cur->getContainerItems()) {
              if (child) {
                out.push_back({static_cast<uint16_t>(child->getServerId()),
                               child->getType(), child->getSubtype()});
              }
            }
          },
      .is_target_alive =
          [&map, pos, id]() {
            return EntityPropertyService::isItemAlive(&map, pos, id);
          },
      .on_saved = [&savedCount]() { ++savedCount; },
  };
}

inline void testItemPropertiesDialogLifecycleAndContainerRemoval() {
  using namespace MapEditor;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services::Map;

  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  map.setFormatProfile(MapFormatProfile{
      .otbm_version = 4, .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
  History::HistoryManager history;

  ItemType bagType{};
  bagType.server_id = 1988;
  bagType.group = ItemGroup::Container;
  bagType.volume = 20;

  ItemDefinitionStore store;
  store.setItems({bagType});

  const Position pos{9, 9, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto bag = std::make_unique<Item>(1988);
  bag->setType(store.getItemTypeByServerId(1988));
  bag->setActionId(100);
  bag->addContainerItem(std::make_unique<Item>(2148));
  bag->addContainerItem(std::make_unique<Item>(2160));
  tile->addItemDirect(std::move(bag));

  UI::ItemPropertiesDialog dlg;
  int savedCount = 0;
  auto openItemDlg = [&](uint64_t id) {
    dlg.open(makeBagDialogOpenArgs(map, history, pos, id, savedCount));
  };

  // Live render and cancel path.
  openItemDlg(tile->getItem(0)->getInstanceId());
  requireCheck(dlg.isOpen(), "ItemPropertiesDialog must be open");
  TestHarness::runImGuiFrame([&] { dlg.render(); });
  requireCheck(dlg.isOpen(), "Live ItemPropertiesDialog must remain open");
  auto draft = dlg.getEditValues();
  draft.action_id = 7777;
  dlg.setEditValues(draft);
  dlg.close();
  requireCheck(!dlg.isOpen() && savedCount == 0 &&
                   tile->getItem(0)->getActionId() == 100,
               "Closing ItemPropertiesDialog must discard edits");

  // Bag action_id edit + undo/redo.
  openItemDlg(tile->getItem(0)->getInstanceId());
  auto validBag = dlg.getEditValues();
  validBag.action_id = 5500;
  dlg.setEditValues(validBag);
  requireCheck(dlg.onSave() && tile->getItem(0)->getActionId() == 5500,
               "ItemPropertiesDialog onSave() must persist bag action_id");
  requireCheck(!dlg.onSave(),
               "Unchanged ItemPropertiesDialog onSave() must be no-op");
  requireCheck(!history.undo(&map, &store).empty() &&
                   tile->getItem(0)->getActionId() == 100,
               "Undo ItemPropertiesDialog bag edit failed");
  requireCheck(!history.redo(&map, &store).empty() &&
                   tile->getItem(0)->getActionId() == 5500,
               "Redo ItemPropertiesDialog bag edit failed");

  // Container item removal through dialog + undo/redo.
  openItemDlg(tile->getItem(0)->getInstanceId());
  requireCheck(
      dlg.removeContainerItemAt(0) &&
          tile->getItem(0)->getContainerItems().size() == 1 &&
          tile->getItem(0)->getContainerItems()[0]->getServerId() == 2160,
      "ItemPropertiesDialog::removeContainerItemAt(0) must remove first child");
  requireCheck(!history.undo(&map, &store).empty() &&
                   tile->getItem(0)->getContainerItems().size() == 2,
               "Undo container removal through dialog failed");
  requireCheck(!history.redo(&map, &store).empty() &&
                   tile->getItem(0)->getContainerItems().size() == 1,
               "Redo container removal through dialog failed");

  // ABA staleness: delete + recreate container with identical server ID.
  openItemDlg(tile->getItem(0)->getInstanceId());
  tile->clearItems();
  auto replacement = std::make_unique<Item>(1988);
  replacement->setType(store.getItemTypeByServerId(1988));
  replacement->addContainerItem(std::make_unique<Item>(2148));
  tile->addItemDirect(std::move(replacement));

  auto staleEdit = dlg.getEditValues();
  staleEdit.action_id = 8888;
  dlg.setEditValues(staleEdit);
  requireCheck(
      !dlg.onSave() && !dlg.isOpen() && tile->getItem(0)->getActionId() == 0,
      "ItemPropertiesDialog onSave() must fail and close after ABA item replacement");

  openItemDlg(tile->getItem(0)->getInstanceId());
  tile->clearItems();
  auto replacement2 = std::make_unique<Item>(1988);
  replacement2->setType(store.getItemTypeByServerId(1988));
  replacement2->addContainerItem(std::make_unique<Item>(2148));
  tile->addItemDirect(std::move(replacement2));
  requireCheck(
      !dlg.removeContainerItemAt(0) && !dlg.isOpen() &&
          tile->getItem(0)->getContainerItems().size() == 1,
      "ItemPropertiesDialog removeContainerItemAt() must fail and close after ABA replacement");

  openItemDlg(tile->getItem(0)->getInstanceId());
  tile->clearItems();
  TestHarness::runImGuiFrame([&] { dlg.render(); });
  requireCheck(
      !dlg.isOpen(),
      "ItemPropertiesDialog::render() must auto-close when target item is removed");
}

inline void testUnifiedSpawnPropertiesUiHidesNpcRadiusAndShrinks() {
  using namespace MapEditor;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services::Map;
  using namespace MapEditor::UI::Properties;

  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  requireCheck(!map.getFormatProfile().usesSplitSpawns(),
               "Default 10.98 test map must use Unified spawn mode");

  // 1) SpawnPropertiesDialog on unified <spawns> (radius=5, npc_radius=5).
  {
    History::HistoryManager history;
    const Position pos{5, 5, 7};
    auto *tile = map.getOrCreateTile(pos);
    tile->setSpawn(std::make_unique<Spawn>(
        pos, 5, SpawnKind::Monster | SpawnKind::Npc, 5));
    const uint64_t spawnId = tile->getSpawn()->getInstanceId();

    UI::SpawnPropertiesDialog dlg;
    const Spawn *s = tile->getSpawn();
    dlg.open(UI::SpawnPropertiesDialog::OpenArgs{
        .position = pos,
        .initial_radius = s->radius,
        .initial_npc_radius = s->npc_radius,
        .show_npc_radius = map.getFormatProfile().usesSplitSpawns(),
        .has_monsters = s->hasMonsters(),
        .has_npcs = s->hasNpcs(),
        .on_apply =
            [&map, &history, pos, spawnId](const SpawnPropertyEdit &edit) {
              return EntityPropertyService::applySpawnProperties(
                  map, &history, pos, spawnId, edit);
            },
        .is_target_alive =
            [&map, pos, spawnId]() {
              return EntityPropertyService::isSpawnAlive(&map, pos, spawnId);
            },
    });

    requireCheck(!dlg.showsNpcRadius() &&
                     !dlg.getEditValues().npc_radius.has_value() &&
                     dlg.getEditValues().radius == 5,
                 "Unified SpawnPropertiesDialog must hide NPC Radius even when npc_radius > 0");
    TestHarness::runImGuiFrame([&] { dlg.render(); });
    requireCheck(dlg.isOpen(),
                 "Unified SpawnPropertiesDialog must render cleanly and stay open");

    // Clicking OK unchanged at radius 5 is a no-op with zero undo entry.
    requireCheck(!dlg.onSave() && !history.canUndo() &&
                     tile->getSpawn()->radius == 5 &&
                     tile->getSpawn()->npc_radius == 5,
                 "Unchanged unified SpawnPropertiesDialog onSave() must be no-op");

    // Shrinking Radius 5 -> 3 normalizes npc_radius to 0, with full undo/redo.
    dlg.setEditValues({.radius = 3, .npc_radius = 5});
    requireCheck(!dlg.getEditValues().npc_radius.has_value() &&
                     dlg.getEditValues().radius == 3,
                 "Unified SpawnPropertiesDialog must keep npc_radius nullopt");
    requireCheck(dlg.onSave() && tile->getSpawn()->radius == 3 &&
                     tile->getSpawn()->npc_radius == 0,
                 "Unified SpawnPropertiesDialog shrink 5->3 must set radius=3, npc_radius=0");
    requireCheck(!dlg.onSave(),
                 "Second unchanged SpawnPropertiesDialog onSave() must be no-op");
    requireCheck(!history.undo(&map, nullptr).empty() &&
                     tile->getSpawn()->radius == 5 &&
                     tile->getSpawn()->npc_radius == 5,
                 "Undo unified SpawnPropertiesDialog shrink must restore (5, 5)");
    requireCheck(!history.redo(&map, nullptr).empty() &&
                     tile->getSpawn()->radius == 3 &&
                     tile->getSpawn()->npc_radius == 0,
                 "Redo unified SpawnPropertiesDialog shrink must re-apply (3, 0)");
  }

  // 2) PropertyPanelRenderer on unified <spawns> (radius=5, npc_radius=5).
  {
    History::HistoryManager history;
    const Position pos{6, 6, 7};
    auto *tile = map.getOrCreateTile(pos);
    tile->setSpawn(std::make_unique<Spawn>(
        pos, 5, SpawnKind::Monster | SpawnKind::Npc, 5));

    PropertyPanelRenderer panel;
    panel.setContext({.spawn = tile->getSpawn(),
                      .tile_pos = pos,
                      .map = &map,
                      .history = &history});
    requireCheck(panel.getCurrentPanelType() == PanelType::Spawn &&
                     !panel.showsNpcRadius() &&
                     !panel.getSpawnEditValues().npc_radius.has_value() &&
                     panel.getSpawnEditValues().radius == 5,
                 "Unified PropertyPanelRenderer must hide NPC Radius even when npc_radius > 0");
    TestHarness::runImGuiFrame([&] { panel.render(); });
    requireCheck(!panel.consumeApplied() && !history.canUndo(),
                 "Initial unified PropertyPanelRenderer render must not mutate or push undo");

    // Unchanged apply at radius 5 is a no-op with zero undo push.
    panel.setSpawnEditValues({.radius = 5, .npc_radius = 5});
    requireCheck(!panel.getSpawnEditValues().npc_radius.has_value(),
                 "Unified PropertyPanelRenderer must keep npc_radius nullopt");
    requireCheck(!panel.applyPendingChanges() && !history.canUndo() &&
                     tile->getSpawn()->radius == 5 &&
                     tile->getSpawn()->npc_radius == 5,
                 "Unchanged unified PropertyPanelRenderer apply must be no-op");

    // Shrinking Radius 5 -> 3 normalizes npc_radius to 0, with full undo/redo.
    panel.setSpawnEditValues({.radius = 3});
    TestHarness::runImGuiFrame([&] { panel.render(); });
    requireCheck(panel.consumeApplied() && tile->getSpawn()->radius == 3 &&
                     tile->getSpawn()->npc_radius == 0,
                 "Unified PropertyPanelRenderer shrink 5->3 must set radius=3, npc_radius=0");
    requireCheck(!history.undo(&map, nullptr).empty() &&
                     tile->getSpawn()->radius == 5 &&
                     tile->getSpawn()->npc_radius == 5,
                 "Undo unified PropertyPanelRenderer shrink must restore (5, 5)");
    requireCheck(!history.redo(&map, nullptr).empty() &&
                     tile->getSpawn()->radius == 3 &&
                     tile->getSpawn()->npc_radius == 0,
                 "Redo unified PropertyPanelRenderer shrink must re-apply (3, 0)");
  }
}

inline void runAll() {
  testCreatureAndSpawnPropertiesDialogs();
  testUnifiedSpawnPropertiesUiHidesNpcRadiusAndShrinks();
  testItemPropertiesDialogLifecycleAndContainerRemoval();
}

} // namespace EntityPropertyDialogTests
