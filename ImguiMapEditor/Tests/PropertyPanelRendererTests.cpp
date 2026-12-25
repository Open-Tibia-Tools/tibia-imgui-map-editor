#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/Map/EntityPropertyService.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/Properties/ItemPropertiesDialog.h"
#include "UI/Widgets/Properties/PropertyPanelRenderer.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services::Map;
using namespace MapEditor::UI::Properties;

static_assert(std::is_same_v<IO::OtbmVersion, Domain::OtbmVersion>,
              "IO::OtbmVersion and Domain::OtbmVersion must alias one enum");
static_assert(toRawOtbmVersion(OtbmVersion::V1) == 0u);
static_assert(toRawOtbmVersion(OtbmVersion::V4) == 3u);
static_assert(toRawOtbmVersion(OtbmVersion::V5) == 4u);
static_assert(otbmSupportsTier(toRawOtbmVersion(OtbmVersion::V4)));
static_assert(!otbmSupportsTier(toRawOtbmVersion(OtbmVersion::V1)));
static_assert(!otbmSupportsTier(toRawOtbmVersion(OtbmVersion::V3)));
static_assert(!otbmSupportsTier(toRawOtbmVersion(OtbmVersion::V5)));
static_assert(otbmOmitsPodiumOutfit(toRawOtbmVersion(OtbmVersion::V5)));
static_assert(!otbmOmitsPodiumOutfit(toRawOtbmVersion(OtbmVersion::V4)));

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

UI::ItemPropertiesDialog::OpenArgs
makeDialogArgs(ChunkedMap &map, History::HistoryManager &history,
               const Position &pos, uint64_t id) {
  const Item *it = EntityPropertyService::findItem(&map, pos, id);
  require(it != nullptr, "Expected live item when opening ItemPropertiesDialog");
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
      .initial_values = EntityPropertyService::readItemProperties(*it),
      .on_apply =
          [&map, &history, pos, id](const ItemPropertyEdit &edit) {
            return EntityPropertyService::applyItemProperties(map, &history,
                                                              pos, id, edit);
          },
      .is_target_alive =
          [&map, pos, id]() {
            return EntityPropertyService::isItemAlive(&map, pos, id);
          },
  };
}

void testLosslessLongTextAndWriteableReadableParity() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(32, 32, 1098, toRawOtbmVersion(OtbmVersion::V3), 1, 1);
  History::HistoryManager history;

  ItemType plainType{};
  plainType.server_id = 2148;
  plainType.group = ItemGroup::None;

  ItemType writeableType{};
  writeableType.server_id = 1950;
  writeableType.group = ItemGroup::Writeable;
  writeableType.flags = ItemFlag::CanWriteText | ItemFlag::CanReadText;

  ItemType readableOnlyType{};
  readableOnlyType.server_id = 1431;
  readableOnlyType.group = ItemGroup::None;
  readableOnlyType.flags = ItemFlag::CanReadText;

  ItemDefinitionStore store;
  store.setItems({plainType, writeableType, readableOnlyType});

  const Position pos{4, 4, 7};
  auto *tile = map.getOrCreateTile(pos);

  auto plain = std::make_unique<Item>(2148);
  plain->setType(store.getItemTypeByServerId(2148));
  tile->addItemDirect(std::move(plain));

  auto book = std::make_unique<Item>(1950);
  book->setType(store.getItemTypeByServerId(1950));
  tile->addItemDirect(std::move(book));

  auto sign = std::make_unique<Item>(1431);
  sign->setType(store.getItemTypeByServerId(1431));
  tile->addItemDirect(std::move(sign));

  auto legacyTextPlain = std::make_unique<Item>(2148);
  legacyTextPlain->setType(store.getItemTypeByServerId(2148));
  legacyTextPlain->setText("Preexisting OTBM text");
  tile->addItemDirect(std::move(legacyTextPlain));

  PropertyPanelRenderer panel;

  // 1) Plain item without text: not writable, text edit ignored without alloc.
  panel.setContext({.item = tile->getItem(0),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::NormalItem &&
              !panel.getItemCapabilities().is_writable,
          "Plain item without text must not expose writeable panel");
  auto plainEdit = panel.getItemEditValues();
  plainEdit.text = "Should be ignored";
  panel.setItemEditValues(plainEdit);
  TestHarness::runImGuiFrame([&] { panel.render(); });
  require(!panel.consumeApplied() && tile->getItem(0)->getText().empty() &&
              !tile->getItem(0)->hasExtendedAttributes() && !history.canUndo(),
          "Plain item text edit must be ignored without allocating ExtendedAttributes");

  // 2) Writeable book: >255B AND >4096B text round-trips losslessly + undo/redo.
  const std::string hugeText =
      std::string(300, 'A') + "\n" + std::string(4200, 'B') + "\nEnd";
  require(hugeText.size() > 4096u,
          "Test payload must exceed both 255B and legacy 4096B char buffers");

  panel.setContext({.item = tile->getItem(1),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Writeable &&
              panel.getItemCapabilities().is_writable,
          "Writeable book must select PanelType::Writeable");
  auto bookEdit = panel.getItemEditValues();
  bookEdit.text = hugeText;
  panel.setItemEditValues(bookEdit);
  require(panel.getItemEditValues().text == hugeText,
          "PropertyPanelRenderer must hold >4096B std::string without truncation");
  TestHarness::runImGuiFrame([&] { panel.render(); });
  require(panel.consumeApplied() && tile->getItem(1)->getText() == hugeText,
          "PropertyPanelRenderer must persist full >4096B text via EntityPropertyService");
  require(!panel.applyPendingChanges() && !panel.consumeApplied(),
          "Re-applying unchanged >4096B text must be a no-op");

  require(!history.undo(&map, &store).empty() &&
              map.getTile(pos)->getItem(1)->getText().empty(),
          "Undo PropertyPanelRenderer >4096B text edit failed");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getItem(1)->getText() == hugeText,
          "Redo PropertyPanelRenderer >4096B text edit failed");

  // 3) Readable-only sign (CanReadText without CanWriteText) works identically.
  panel.setContext({.item = map.getTile(pos)->getItem(2),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Writeable &&
              panel.getItemCapabilities().is_writable,
          "Readable-only sign must select PanelType::Writeable");
  auto signEdit = panel.getItemEditValues();
  signEdit.text = std::string(320, 'S');
  panel.setItemEditValues(signEdit);
  require(panel.applyPendingChanges() &&
              map.getTile(pos)->getItem(2)->getText() == signEdit.text,
          "Readable-only sign edit must persist via EntityPropertyService");

  // 4) Non-writeable item with preexisting text: parity across panel, dialog, service.
  const Item *preexisting = map.getTile(pos)->getItem(3);
  panel.setContext(
      {.item = preexisting, .tile_pos = pos, .map = &map, .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Writeable &&
              panel.getItemCapabilities().is_writable,
          "Non-writeable item with existing text must expose Writeable panel");

  UI::ItemPropertiesDialog dlg;
  dlg.open(makeDialogArgs(map, history, pos, preexisting->getInstanceId()));
  require(dlg.isWritableField(),
          "ItemPropertiesDialog must enable Text field when item has existing text");
  TestHarness::runImGuiFrame([&] { dlg.render(); });

  auto clearEdit = panel.getItemEditValues();
  clearEdit.text.clear();
  panel.setItemEditValues(clearEdit);
  require(panel.applyPendingChanges() &&
              map.getTile(pos)->getItem(3)->getText().empty() &&
              panel.getCurrentPanelType() == PanelType::NormalItem,
          "Clearing preexisting text must persist and downgrade panel to NormalItem");
  require(!history.undo(&map, &store).empty() &&
              map.getTile(pos)->getItem(3)->getText() == "Preexisting OTBM text",
          "Undo clearing preexisting text failed");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getItem(3)->getText().empty(),
          "Redo clearing preexisting text failed");
}

void testChargesAndOtbmTierGatingParity() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(32, 32, 1340, toRawOtbmVersion(OtbmVersion::V3), 3, 60);
  History::HistoryManager history;

  ItemType swordType{};
  swordType.server_id = 2376;
  swordType.group = ItemGroup::Weapon;

  ItemType runeType{};
  runeType.server_id = 2268;
  runeType.flags = ItemFlag::ClientCharges;

  ItemType extraChargeType{};
  extraChargeType.server_id = 2173;
  extraChargeType.extra_chargeable = true;

  ItemDefinitionStore store;
  store.setItems({swordType, runeType, extraChargeType});

  const Position pos{6, 6, 7};
  auto *tile = map.getOrCreateTile(pos);

  auto sword = std::make_unique<Item>(2376);
  sword->setType(store.getItemTypeByServerId(2376));
  tile->addItemDirect(std::move(sword));

  auto rune = std::make_unique<Item>(2268);
  rune->setType(store.getItemTypeByServerId(2268));
  tile->addItemDirect(std::move(rune));

  auto amulet = std::make_unique<Item>(2173);
  amulet->setType(store.getItemTypeByServerId(2173));
  tile->addItemDirect(std::move(amulet));

  PropertyPanelRenderer panel;
  UI::ItemPropertiesDialog dlg;

  // 1) OTBM v3: Tier disabled, Charges disabled on plain sword, enabled on rune/amulet.
  panel.setContext({.item = tile->getItem(0),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(!panel.getItemCapabilities().has_charges &&
              !panel.getItemCapabilities().supports_tier,
          "Plain sword on OTBM v3 must gate out both Charges and Tier");
  dlg.open(makeDialogArgs(map, history, pos, tile->getItem(0)->getInstanceId()));
  require(!dlg.hasChargesField() && !dlg.supportsTierField(),
          "ItemPropertiesDialog must match Charges/Tier gating on OTBM v3");

  auto ignoredEdit = panel.getItemEditValues();
  ignoredEdit.charges = 50;
  ignoredEdit.tier = 4;
  panel.setItemEditValues(ignoredEdit);
  require(!panel.applyPendingChanges() && tile->getItem(0)->getCharges() == 0 &&
              tile->getItem(0)->getTier() == 0 && !history.canUndo(),
          "Non-chargeable sword on OTBM v3 must reject Charges and Tier edits");

  // Chargeable rune supports uint16_t charges (>255) on OTBM v3, still rejects Tier.
  panel.setContext({.item = tile->getItem(1),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getItemCapabilities().has_charges &&
              !panel.getItemCapabilities().supports_tier,
          "Rune on OTBM v3 must enable Charges and disable Tier");
  auto runeEdit = panel.getItemEditValues();
  runeEdit.charges = 1200;
  runeEdit.tier = 5;
  panel.setItemEditValues(runeEdit);
  TestHarness::runImGuiFrame([&] { panel.render(); });
  require(panel.consumeApplied() && tile->getItem(1)->getCharges() == 1200 &&
              tile->getItem(1)->getTier() == 0,
          "Rune edit must persist uint16_t charges (>255) and ignore Tier on OTBM v3");
  require(!history.undo(&map, &store).empty() &&
              map.getTile(pos)->getItem(1)->getCharges() == 0,
          "Undo rune charges edit failed");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getItem(1)->getCharges() == 1200,
          "Redo rune charges edit failed");

  // Extra-chargeable amulet also enables Charges.
  const auto amuletCaps = EntityPropertyService::resolveItemCapabilities(
      *map.getTile(pos)->getItem(2), map.getVersion().otbm_version);
  require(amuletCaps.has_charges,
          "extra_chargeable item must enable Charges capability");

  // 2) Switch map to OTBM v4: Tier enabled in panel, dialog, and service.
  auto v4 = map.getVersion();
  v4.otbm_version = toRawOtbmVersion(OtbmVersion::V4);
  map.setVersion(v4);

  const Item *liveSword = map.getTile(pos)->getItem(0);
  panel.setContext(
      {.item = liveSword, .tile_pos = pos, .map = &map, .history = &history});
  require(panel.getItemCapabilities().supports_tier &&
              !panel.getItemCapabilities().has_charges,
          "OTBM v4 sword must enable Tier while keeping Charges gated off");
  dlg.open(makeDialogArgs(map, history, pos, liveSword->getInstanceId()));
  require(dlg.supportsTierField() && !dlg.hasChargesField(),
          "ItemPropertiesDialog must enable Tier on OTBM v4");
  TestHarness::runImGuiFrame([&] { dlg.render(); });

  auto v4Edit = panel.getItemEditValues();
  v4Edit.tier = 7;
  panel.setItemEditValues(v4Edit);
  TestHarness::runImGuiFrame([&] { panel.render(); });
  require(panel.consumeApplied() && map.getTile(pos)->getItem(0)->getTier() == 7,
          "OTBM v4 Tier edit must persist via PropertyPanelRenderer");
  require(!history.undo(&map, &store).empty() &&
              map.getTile(pos)->getItem(0)->getTier() == 0,
          "Undo OTBM v4 Tier edit failed");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getItem(0)->getTier() == 7,
          "Redo OTBM v4 Tier edit failed");

  // 3) Switch map to OTBM v5: Tier disabled again (OTBM v5 omits Tier).
  auto v5 = map.getVersion();
  v5.otbm_version = toRawOtbmVersion(OtbmVersion::V5);
  map.setVersion(v5);

  const Item *v5Sword = map.getTile(pos)->getItem(0);
  panel.setContext(
      {.item = v5Sword, .tile_pos = pos, .map = &map, .history = &history});
  require(!panel.getItemCapabilities().supports_tier,
          "OTBM v5 must disable Tier capability");
  dlg.open(makeDialogArgs(map, history, pos, v5Sword->getInstanceId()));
  require(!dlg.supportsTierField(),
          "ItemPropertiesDialog must disable Tier field on OTBM v5");

  auto v5TierEdit = panel.getItemEditValues();
  v5TierEdit.tier = 10;
  panel.setItemEditValues(v5TierEdit);
  require(!panel.applyPendingChanges() &&
              map.getTile(pos)->getItem(0)->getTier() == 7,
          "OTBM v5 must reject Tier mutations without altering existing value");
}

void testPodiumPropertyRouting() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V5), 3, 60);
  History::HistoryManager history;

  ItemType podiumType{};
  podiumType.server_id = 35973;
  podiumType.item_type = ItemTypeEnum::Podium;

  ItemDefinitionStore store;
  store.setItems({podiumType});

  const Position pos{8, 8, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto podium = std::make_unique<Item>(35973);
  podium->setType(store.getItemTypeByServerId(35973));
  tile->addItemDirect(std::move(podium));

  PropertyPanelRenderer panel;

  // Editing only action_id does not materialize podium_* attrs;
  // editing podium clamps values and supports full undo/redo (also renders on V5).
  panel.setContext({.item = tile->getItem(0),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Podium,
          "Podium item must select PanelType::Podium");
  TestHarness::runImGuiFrame([&] { panel.render(); });

  auto aidOnly = panel.getItemEditValues();
  require(!aidOnly.podium.has_value(),
          "Unedited fresh podium DTO must keep podium == std::nullopt");
  aidOnly.action_id = 3001;
  panel.setItemEditValues(aidOnly);
  require(panel.applyPendingChanges() &&
              tile->getItem(0)->getActionId() == 3001 &&
              !tile->getItem(0)->hasPodiumOutfit(),
          "Editing podium action_id alone must not allocate podium_* generic attrs");

  auto podEdit = panel.getItemEditValues();
  podEdit.podium = PodiumPropertyEdit{
      .direction = 99,
      .show_outfit = true,
      .show_mount = false,
      .show_platform = true,
      .look_type = 128,
      .look_head = 500,
      .look_body = -5,
      .look_legs = 77,
      .look_feet = 12,
      .look_addon = 9,
      .look_mount = 368,
      .mount_head = 200,
  };
  panel.setItemEditValues(podEdit);
  require(panel.applyPendingChanges() && tile->getItem(0)->hasPodiumOutfit(),
          "Podium edit must persist via EntityPropertyService");
  const auto persistedPod =
      EntityPropertyService::readPodiumProperties(*tile->getItem(0));
  require(persistedPod.direction == 3 && persistedPod.look_type == 128 &&
              persistedPod.look_head == 132 && persistedPod.look_body == 0 &&
              persistedPod.look_addon == 3 && persistedPod.mount_head == 132 &&
              !persistedPod.show_mount && persistedPod.show_outfit &&
              persistedPod.show_platform,
          "Podium edit must clamp direction/colors/addon via EntityPropertyService");
  require(!panel.applyPendingChanges(),
          "Unchanged podium re-apply must be a no-op");
  require(!history.undo(&map, &store).empty() &&
              !map.getTile(pos)->getItem(0)->hasPodiumOutfit(),
          "Undo podium edit must restore pre-outfit state");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getItem(0)->hasPodiumOutfit(),
          "Redo podium edit must restore podium outfit");
}

void testTeleportDepotAndDoorRouting() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V5), 3, 60);
  map.addTown(1, "Thais", Position{10, 10, 7});
  History::HistoryManager history;

  ItemType teleportType{};
  teleportType.server_id = 1387;
  teleportType.item_type = ItemTypeEnum::Teleport;

  ItemType depotType{};
  depotType.server_id = 2589;
  depotType.item_type = ItemTypeEnum::Depot;

  ItemType doorType{};
  doorType.server_id = 1210;
  doorType.item_type = ItemTypeEnum::Door;

  ItemDefinitionStore store;
  store.setItems({teleportType, depotType, doorType});

  const Position pos{8, 8, 7};
  auto *tile = map.getOrCreateTile(pos);

  auto tp = std::make_unique<Item>(1387);
  tp->setType(store.getItemTypeByServerId(1387));
  tile->addItemDirect(std::move(tp));

  auto depot = std::make_unique<Item>(2589);
  depot->setType(store.getItemTypeByServerId(2589));
  tile->addItemDirect(std::move(depot));

  auto door = std::make_unique<Item>(1210);
  door->setType(store.getItemTypeByServerId(1210));
  tile->addItemDirect(std::move(door));

  PropertyPanelRenderer panel;

  // 1) Teleport: editing action_id on unset teleport does not create (0,0,0).
  panel.setContext({.item = tile->getItem(0),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Teleport,
          "Teleport item must select PanelType::Teleport");
  auto tpAid = panel.getItemEditValues();
  tpAid.action_id = 4001;
  panel.setItemEditValues(tpAid);
  require(panel.applyPendingChanges() &&
              tile->getItem(0)->getActionId() == 4001 &&
              tile->getItem(0)->getTeleportDestination() == nullptr,
          "Editing teleport action_id must not create a bogus (0,0,0) destination");
  auto tpDest = panel.getItemEditValues();
  tpDest.teleport_dest = Position{120, 240, 8};
  panel.setItemEditValues(tpDest);
  require(panel.applyPendingChanges() &&
              tile->getItem(0)->getTeleportDestination() != nullptr &&
              *tile->getItem(0)->getTeleportDestination() ==
                  Position{120, 240, 8},
          "Setting teleport destination via PropertyPanelRenderer failed");

  // 2) Depot with initial depot_id == 0 selects PanelType::Depot + edits.
  panel.setContext({.item = map.getTile(pos)->getItem(1),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Depot,
          "Fresh depot item with depot_id==0 must select PanelType::Depot");
  TestHarness::runImGuiFrame([&] { panel.render(); });
  auto depotEdit = panel.getItemEditValues();
  depotEdit.depot_id = 1;
  panel.setItemEditValues(depotEdit);
  require(panel.applyPendingChanges() &&
              map.getTile(pos)->getItem(1)->getDepotId() == 1,
          "Depot edit via PropertyPanelRenderer failed");

  // 3) Door clamps door_id to 255.
  panel.setContext({.item = map.getTile(pos)->getItem(2),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Door,
          "Door item must select PanelType::Door");
  auto doorEdit = panel.getItemEditValues();
  doorEdit.door_id = 999;
  panel.setItemEditValues(doorEdit);
  require(panel.applyPendingChanges() &&
              map.getTile(pos)->getItem(2)->getDoorId() == 255,
          "Door edit must clamp door_id to 255");
}

void testSpawnCreatureAbaAndExternalSync() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V5), 3, 60);
  History::HistoryManager history;

  ItemType doorType{};
  doorType.server_id = 1210;
  doorType.item_type = ItemTypeEnum::Door;

  ItemDefinitionStore store;
  store.setItems({doorType});

  const Position pos{9, 9, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto door = std::make_unique<Item>(1210);
  door->setType(store.getItemTypeByServerId(1210));
  door->setDoorId(12);
  tile->addItemDirect(std::move(door));

  tile->setSpawn(std::make_unique<Spawn>(
      pos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
  tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));

  PropertyPanelRenderer panel;

  // 1) Spawn + split npc_radius clamping + undo/redo.
  panel.setContext({.spawn = tile->getSpawn(),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Spawn,
          "Spawn context must select PanelType::Spawn");
  panel.setSpawnEditValues({.radius = 999, .npc_radius = 5});
  TestHarness::runImGuiFrame([&] { panel.render(); });
  require(panel.consumeApplied() &&
              map.getTile(pos)->getSpawn()->radius == Config::Spawn::MAX_RADIUS &&
              map.getTile(pos)->getSpawn()->npc_radius == 5,
          "Spawn edit must clamp radius and persist split npc_radius");
  require(!history.undo(&map, &store).empty() &&
              map.getTile(pos)->getSpawn()->radius == 3 &&
              map.getTile(pos)->getSpawn()->npc_radius == 2,
          "Undo spawn edit via PropertyPanelRenderer failed");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getSpawn()->radius == Config::Spawn::MAX_RADIUS &&
              map.getTile(pos)->getSpawn()->npc_radius == 5,
          "Redo spawn edit via PropertyPanelRenderer failed");

  // 2) Creature clamping + undo/redo + ABA protection.
  panel.setContext({.creature = map.getTile(pos)->getCreature(),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Creature,
          "Creature context must select PanelType::Creature");
  panel.setCreatureEditValues({.spawn_time = -5, .direction = 42});
  TestHarness::runImGuiFrame([&] { panel.render(); });
  require(panel.consumeApplied() &&
              map.getTile(pos)->getCreature()->spawn_time ==
                  Config::Spawn::MIN_SPAWN_TIME &&
              map.getTile(pos)->getCreature()->direction == 3,
          "Creature edit must clamp spawn_time and direction via EntityPropertyService");
  require(!history.undo(&map, &store).empty() &&
              map.getTile(pos)->getCreature()->spawn_time == 60 &&
              map.getTile(pos)->getCreature()->direction == 2,
          "Undo creature edit via PropertyPanelRenderer failed");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getCreature()->spawn_time ==
                  Config::Spawn::MIN_SPAWN_TIME &&
              map.getTile(pos)->getCreature()->direction == 3,
          "Redo creature edit via PropertyPanelRenderer failed");

  // Refresh context on live creature, then replace creature (ABA) before applying.
  panel.setContext({.creature = map.getTile(pos)->getCreature(),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  map.getTile(pos)->removeCreature();
  map.getTile(pos)->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  panel.setCreatureEditValues({.spawn_time = 240, .direction = 0});
  require(!panel.applyPendingChanges() &&
              panel.getCurrentPanelType() == PanelType::None &&
              map.getTile(pos)->getCreature()->spawn_time == 60,
          "ABA creature replacement must fail safely without mutating new creature");

  // 3) External map revision change refreshes panel values automatically.
  const Item *doorLive = map.getTile(pos)->getItem(0);
  panel.setContext(
      {.item = doorLive, .tile_pos = pos, .map = &map, .history = &history});
  require(panel.getItemEditValues().door_id == 12,
          "Initial door_id in panel must match live item");
  const auto extRes = EntityPropertyService::applyItemProperties(
      map, &history, pos, doorLive->getInstanceId(), {.door_id = 42});
  require(extRes.applied, "External EntityPropertyService edit must succeed");
  panel.setContext(
      {.item = doorLive, .tile_pos = pos, .map = &map, .history = &history});
  require(panel.getItemEditValues().door_id == 42,
          "PropertyPanelRenderer must reload edit state after external map change");
}

void testDualSpawnAndCreatureContextTargetsCreature() {
  TestHarness::ScopedHeadlessImGui imgui;

  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V5), 3, 60);
  History::HistoryManager history;

  ItemType plainType{};
  plainType.server_id = 2148;
  ItemDefinitionStore store;
  store.setItems({plainType});

  const Position pos{11, 11, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto item = std::make_unique<Item>(2148);
  item->setType(store.getItemTypeByServerId(2148));
  item->setActionId(101);
  tile->addItemDirect(std::move(item));
  tile->setSpawn(std::make_unique<Spawn>(pos, 5, SpawnKind::Monster, 0));
  tile->setCreature(std::make_unique<Creature>("Orc", 90, 1, false));

  PropertyPanelRenderer panel;

  // Dual context (spawn != nullptr && creature != nullptr && item == nullptr):
  // active target priority must consistently select Creature across panel type,
  // loaded values, rendering, and applyPendingChanges() without mutating Spawn.
  panel.setContext({.item = nullptr,
                    .spawn = tile->getSpawn(),
                    .creature = tile->getCreature(),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::Creature,
          "Dual spawn+creature context must select PanelType::Creature");
  const auto loadedCreature = panel.getCreatureEditValues();
  require(loadedCreature.spawn_time == 90 && loadedCreature.direction == 1,
          "Dual spawn+creature context must load creature values");
  require(panel.getSpawnEditValues().radius == Config::Spawn::MIN_RADIUS,
          "Dual spawn+creature context must not load spawn radius");

  panel.setCreatureEditValues({.spawn_time = 180, .direction = 3});
  TestHarness::runImGuiFrame([&] { panel.render(); });
  require(panel.consumeApplied(),
          "Dual spawn+creature context must apply creature edit cleanly");
  require(map.getTile(pos)->getCreature()->spawn_time == 180 &&
              map.getTile(pos)->getCreature()->direction == 3,
          "Dual spawn+creature context must mutate Creature properties");
  require(map.getTile(pos)->getSpawn()->radius == 5,
          "Dual spawn+creature context must NOT mutate Spawn radius");

  require(!history.undo(&map, &store).empty() &&
              map.getTile(pos)->getCreature()->spawn_time == 90 &&
              map.getTile(pos)->getCreature()->direction == 1 &&
              map.getTile(pos)->getSpawn()->radius == 5,
          "Undo dual spawn+creature creature edit failed");
  require(!history.redo(&map, &store).empty() &&
              map.getTile(pos)->getCreature()->spawn_time == 180 &&
              map.getTile(pos)->getCreature()->direction == 3 &&
              map.getTile(pos)->getSpawn()->radius == 5,
          "Redo dual spawn+creature creature edit failed");

  // All three non-null: item > creature > spawn priority holds end-to-end.
  panel.setContext({.item = map.getTile(pos)->getItem(0),
                    .spawn = map.getTile(pos)->getSpawn(),
                    .creature = map.getTile(pos)->getCreature(),
                    .tile_pos = pos,
                    .map = &map,
                    .history = &history});
  require(panel.getCurrentPanelType() == PanelType::NormalItem &&
              panel.getItemEditValues().action_id == 101,
          "Item+spawn+creature context must prioritize Item");
  auto itemEdit = panel.getItemEditValues();
  itemEdit.action_id = 202;
  panel.setItemEditValues(itemEdit);
  require(panel.applyPendingChanges() &&
              map.getTile(pos)->getItem(0)->getActionId() == 202 &&
              map.getTile(pos)->getCreature()->spawn_time == 180 &&
              map.getTile(pos)->getSpawn()->radius == 5,
          "Item+spawn+creature edit must mutate only Item");
}

} // namespace

int main() {
  try {
    testLosslessLongTextAndWriteableReadableParity();
    testChargesAndOtbmTierGatingParity();
    testPodiumPropertyRouting();
    testTeleportDepotAndDoorRouting();
    testSpawnCreatureAbaAndExternalSync();
    testDualSpawnAndCreatureContextTargetsCreature();
    std::cout << "PropertyPanelRendererTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PropertyPanelRendererTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
