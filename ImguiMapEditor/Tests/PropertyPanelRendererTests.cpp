#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/Map/EntityPropertyService.h"
#include "Tests/PropertyPanelRendererEdgeCases.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Dialogs/Properties/ItemPropertiesDialog.h"
#include "UI/Widgets/Properties/PropertyPanelRenderer.h"
#include <cstdint>
#include <iostream>
#include <memory>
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

} // namespace

int main() {
  try {
    testLosslessLongTextAndWriteableReadableParity();
    testChargesAndOtbmTierGatingParity();
    PropertyPanelRendererEdgeCases::testPodiumPropertyRouting();
    PropertyPanelRendererEdgeCases::testTeleportDepotAndDoorRouting();
    PropertyPanelRendererEdgeCases::testSpawnCreatureAbaAndExternalSync();
    PropertyPanelRendererEdgeCases::
        testDualSpawnAndCreatureContextTargetsCreature();
    std::cout << "PropertyPanelRendererTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PropertyPanelRendererTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
