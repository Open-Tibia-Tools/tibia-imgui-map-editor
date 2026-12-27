#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "IO/Flags/CanonicalFlags.h"
#include "IO/ItemXmlReader.h"
#include "IO/Loader/SourceFragments.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include "IO/Readers/DatReaderBase.h"
#include "IO/SrvReader.h"
#include "Services/ClientDataService.h"
#include "Services/ItemDefinitionResolver.h"
#include "Tests/ItemResolverPrecedenceFixtures.h"
#include "Tests/TestTempDir.h"
#include "Tests/XmlClientDataFixture.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;

void require(bool condition, std::string_view msg) {
  ItemResolverPrecedenceTests::requireCheck(condition, msg);
}

void testBorderAndWallHelpersUseResolvedFields() {
  ItemType borderType;
  borderType.flags = ItemFlag::AlwaysOnBottom;
  borderType.always_on_top_order = 1;
  require(borderType.isBorder(),
          "Top-order 1 always-on-bottom item should be treated as border");

  ItemType wallType;
  wallType.flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles;
  wallType.always_on_top_order = 2;
  require(wallType.isWall(), "Blocking top-order item should be treated as wall");

  ItemType moveableBlockingType;
  moveableBlockingType.flags =
      ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::Moveable;
  moveableBlockingType.always_on_top_order = 2;
  require(!moveableBlockingType.isWall(),
          "Moveable blocking item should not be treated as wall");

  ItemType blockingOrder1Type;
  blockingOrder1Type.flags =
      ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom;
  blockingOrder1Type.always_on_top_order = 1;
  require(!blockingOrder1Type.isWall(),
          "Blocking top-order 1 item should not be treated as wall");

  ItemType blockingOrder3Type;
  blockingOrder3Type.flags =
      ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::OnTop;
  blockingOrder3Type.always_on_top_order = 3;
  require(!blockingOrder3Type.isWall(),
          "Blocking top-order 3 item should not be treated as wall");
}

void testProtobufAndDatOnlyStackOrders() {
  for (const ItemDataSource source :
       {ItemDataSource::Protobuf, ItemDataSource::DAT}) {
    IO::DatResult dat_result;

    // 4793: dirt/earth border (clip / GROUND_BORDER -> order 1)
    IO::DatItemFragment borderDat;
    borderDat.id = 4793;
    borderDat.is_ground_border = true;
    borderDat.is_on_bottom = true;
    borderDat.is_unmoveable = true;
    dat_result.items.push_back(borderDat);

    // 4464: mountain (bottom / ON_BOTTOM -> order 2)
    IO::DatItemFragment mountainDat;
    mountainDat.id = 4464;
    mountainDat.is_ground_border = false;
    mountainDat.is_on_bottom = true;
    mountainDat.is_unpassable = true;
    mountainDat.blocks_missiles = true;
    mountainDat.is_unmoveable = true;
    dat_result.items.push_back(mountainDat);

    // 244: overhanging archway (top / ON_TOP -> order 3)
    IO::DatItemFragment topDat;
    topDat.id = 244;
    topDat.is_on_top = true;
    topDat.is_unmoveable = true;
    dat_result.items.push_back(topDat);

    auto resolved = ItemDefinitionResolver::resolve(source, {}, dat_result);
    require(resolved.size() == 3, "Expected 3 resolved DAT/Protobuf items");

    const auto &border = resolved[0];
    require(border.isOnBottom() && !border.isOnTop(),
            "clip/GROUND_BORDER must be AlwaysOnBottom only");
    require(border.alwaysOnTopOrder() == 1,
            "clip/GROUND_BORDER must resolve to topOrder 1");
    require(border.isBorder() && !border.isWall(),
            "clip/GROUND_BORDER must be border and not wall");

    const auto &mountain = resolved[1];
    require(mountain.isOnBottom() && !mountain.isOnTop(),
            "bottom/ON_BOTTOM must be AlwaysOnBottom only");
    require(mountain.alwaysOnTopOrder() == 2,
            "bottom/ON_BOTTOM must resolve to topOrder 2");
    require(!mountain.isBorder() && mountain.isWall(),
            "blocking bottom/ON_BOTTOM must be wall and not border");

    const auto &top = resolved[2];
    require(top.isOnTop() && !top.isOnBottom(),
            "top/ON_TOP must be OnTop only (disjoint from AlwaysOnBottom)");
    require(top.alwaysOnTopOrder() == 3, "top/ON_TOP must resolve to topOrder 3");
    require(!top.isBorder() && !top.isWall(),
            "top/ON_TOP must be neither border nor wall");

    // Placing 4793 onto a tile already holding 4464 must sort [4793, 4464]
    Domain::Tile tile(Domain::Position(10, 10, 7));
    auto mountainItem = std::make_unique<Domain::Item>(4464);
    mountainItem->setType(&mountain);
    auto borderItem = std::make_unique<Domain::Item>(4793);
    borderItem->setType(&border);
    tile.addItem(std::move(mountainItem));
    tile.addItem(std::move(borderItem));
    require(tile.getItemCount() == 2 && tile.getItem(0)->getServerId() == 4793 &&
                tile.getItem(1)->getServerId() == 4464,
            "Border 4793 (order 1) must sort before mountain 4464 (order 2) on Tile::addItem");
  }
}

void testOtbDatDisjointTopOrder3AndLegacyFallback() {
  std::vector<IO::ServerItemFragment> server_items;

  // 914: OTB 0x2B=3 + bit13 (AlwaysOnBottom) + DAT ON_TOP -> disjoint OnTop
  IO::ServerItemFragment otbTop3;
  otbTop3.server_id = 914;
  otbTop3.client_id = 1123;
  otbTop3.flags = ItemFlag::AlwaysOnBottom;
  otbTop3.top_order = 3;
  server_items.push_back(otbTop3);

  // 915: OTB 0x2B=3 without DAT match -> still normalizes to disjoint OnTop
  IO::ServerItemFragment otbTop3NoDat;
  otbTop3NoDat.server_id = 915;
  otbTop3NoDat.client_id = 9999;
  otbTop3NoDat.flags = ItemFlag::AlwaysOnBottom;
  otbTop3NoDat.top_order = 3;
  server_items.push_back(otbTop3NoDat);

  // 916: Legacy OTB (e.g. 7.40) missing 0x2B (top_order=0) + DAT ON_BOTTOM -> order 2
  IO::ServerItemFragment otbLegacyBottom;
  otbLegacyBottom.server_id = 916;
  otbLegacyBottom.client_id = 1124;
  otbLegacyBottom.flags =
      ItemFlag::AlwaysOnBottom | ItemFlag::Unpassable | ItemFlag::BlockMissiles;
  otbLegacyBottom.top_order = 0;
  server_items.push_back(otbLegacyBottom);

  IO::DatResult dat_result;
  IO::DatItemFragment datTop3;
  datTop3.id = 1123;
  datTop3.is_on_top = true;
  dat_result.items.push_back(datTop3);

  IO::DatItemFragment datBottom;
  datBottom.id = 1124;
  datBottom.is_ground_border = false;
  datBottom.is_on_bottom = true;
  datBottom.is_unpassable = true;
  datBottom.blocks_missiles = true;
  datBottom.is_unmoveable = true;
  dat_result.items.push_back(datBottom);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB,
                                                  server_items, dat_result);
  require(resolved.size() == 3, "Expected 3 resolved OTB+DAT items");

  require(resolved[0].isOnTop() && !resolved[0].isOnBottom() &&
              resolved[0].alwaysOnTopOrder() == 3,
          "OTB+DAT 0x2B=3 must resolve to disjoint (OnTop, !AlwaysOnBottom, order=3)");
  require(resolved[1].isOnTop() && !resolved[1].isOnBottom() &&
              resolved[1].alwaysOnTopOrder() == 3,
          "OTB-only 0x2B=3 must normalize to disjoint (OnTop, !AlwaysOnBottom, order=3)");
  require(resolved[2].isOnBottom() && !resolved[2].isOnTop() &&
              resolved[2].alwaysOnTopOrder() == 2 && !resolved[2].isBorder() &&
              resolved[2].isWall(),
          "Legacy OTB missing 0x2B with DAT ON_BOTTOM must resolve to order 2 wall");
}

void testXmlAlwaysOnTopAndTopOrderOverrides() {
  namespace fs = std::filesystem;
  const fs::path tmpXml =
      fs::temp_directory_path() / "tme_resolver_toporder_test.xml";
  {
    std::ofstream out(tmpXml, std::ios::binary | std::ios::trunc);
    out << "<items>"
        << "  <item id=\"20200\" name=\"canopy bed\">"
        << "    <attribute key=\"alwaysOnTop\" value=\"false\" />"
        << "    <attribute key=\"topOrder\" value=\"0\" />"
        << "  </item>"
        << "  <item id=\"20201\" name=\"cleared without topOrder\">"
        << "    <attribute key=\"alwaysOnTop\" value=\"false\" />"
        << "  </item>"
        << "  <item id=\"20202\" name=\"promoted to top3\">"
        << "    <attribute key=\"alwaysOnTop\" value=\"true\" />"
        << "    <attribute key=\"topOrder\" value=\"3\" />"
        << "  </item>"
        << "</items>";
  }
  const auto xmlRes = IO::ItemXmlReader::load(tmpXml);
  std::error_code ec;
  fs::remove(tmpXml, ec);
  require(xmlRes.success && xmlRes.items.size() == 3,
          "XML topOrder test file failed to parse");
  require(xmlRes.items[0].is_alwaysontop == std::optional<bool>(false) &&
              xmlRes.items[0].top_order == std::optional<int8_t>(0),
          "ItemXmlReader must parse alwaysOnTop=false and topOrder=0");
  require(xmlRes.items[2].top_order == std::optional<int8_t>(3),
          "ItemXmlReader must parse topOrder=3");

  IO::DatResult dat_result;
  IO::DatItemFragment d0; d0.id = 20200; d0.is_on_top = true;
  IO::DatItemFragment d1; d1.id = 20201; d1.is_on_bottom = true;
  IO::DatItemFragment d2; d2.id = 20202;
  dat_result.items = {d0, d1, d2};

  auto resolved =
      ItemDefinitionResolver::resolve(ItemDataSource::DAT, {}, dat_result);
  for (size_t i = 0; i < 3; ++i) {
    ItemDefinitionResolver::mergeXmlOverride(resolved[i], xmlRes.items[i]);
  }
  ItemDefinitionResolver::normalizeResolvedItemTypes(resolved);

  require(!resolved[0].isOnBottom() && !resolved[0].isOnTop() &&
              resolved[0].alwaysOnTopOrder() == 0,
          "XML alwaysOnTop=false + topOrder=0 must clear both flags and reset order to 0");
  require(!resolved[1].isOnBottom() && !resolved[1].isOnTop() &&
              resolved[1].alwaysOnTopOrder() == 0,
          "XML alwaysOnTop=false alone must clear both flags and reset order to 0");
  require(resolved[2].isOnTop() && !resolved[2].isOnBottom() &&
              resolved[2].alwaysOnTopOrder() == 3,
          "XML alwaysOnTop=true + topOrder=3 must resolve to disjoint (OnTop, !AlwaysOnBottom, order=3)");
}

void testXmlAlwaysOnTopWithoutTopOrderNormalizesToOrder2() {
  namespace fs = std::filesystem;
  const fs::path tmpXml =
      fs::temp_directory_path() / "tme_resolver_toporder_default2.xml";
  {
    std::ofstream out(tmpXml, std::ios::binary | std::ios::trunc);
    out << "<items>"
        << "<item id=\"20300\" name=\"xml bottom\"><attribute key=\"alwaysOnTop\" value=\"true\" /></item>"
        << "<item id=\"20301\" name=\"demoted\"><attribute key=\"alwaysOnTop\" value=\"true\" />"
        << "<attribute key=\"topOrder\" value=\"1\" /></item>"
        << "</items>";
  }
  const auto xmlRes = IO::ItemXmlReader::load(tmpXml);
  std::error_code ec;
  fs::remove(tmpXml, ec);
  require(xmlRes.success && xmlRes.items.size() == 2 &&
              xmlRes.items[0].is_alwaysontop == std::optional<bool>(true) &&
              !xmlRes.items[0].top_order.has_value(),
          "XML alwaysOnTop without topOrder fixture failed to parse");

  IO::DatResult dat_result;
  IO::DatItemFragment dBorder; dBorder.id = 4793; dBorder.is_ground_border = true; dBorder.is_on_bottom = true;
  IO::DatItemFragment dPlain;  dPlain.id = 20300;
  IO::DatItemFragment dWasTop; dWasTop.id = 20301; dWasTop.is_on_top = true;
  dat_result.items = {dBorder, dPlain, dWasTop};

  auto resolved =
      ItemDefinitionResolver::resolve(ItemDataSource::DAT, {}, dat_result);
  ItemDefinitionResolver::mergeXmlOverride(resolved[1], xmlRes.items[0]);
  ItemDefinitionResolver::mergeXmlOverride(resolved[2], xmlRes.items[1]);
  require(resolved[2].isOnBottom() && !resolved[2].isOnTop() &&
              resolved[2].alwaysOnTopOrder() == 1,
          "mergeXmlOverride must keep AlwaysOnBottom and OnTop disjoint immediately");
  ItemDefinitionResolver::normalizeResolvedItemTypes(resolved);
  require(resolved[1].isOnBottom() && !resolved[1].isOnTop() &&
              resolved[1].alwaysOnTopOrder() == 2,
          "XML alwaysOnTop=true without topOrder must normalize AlwaysOnBottom order 0 -> 2");

  // Normalized order-2 item must sort AFTER order-1 ground border 4793 on Tile.
  Domain::Tile tile(Domain::Position(10, 10, 7));
  auto xmlItem = std::make_unique<Domain::Item>(20300);
  xmlItem->setType(&resolved[1]);
  auto borderItem = std::make_unique<Domain::Item>(4793);
  borderItem->setType(&resolved[0]);
  tile.addItem(std::move(xmlItem));
  tile.addItem(std::move(borderItem));
  require(tile.getItemCount() == 2 && tile.getItem(0)->getServerId() == 4793 &&
              tile.getItem(1)->getServerId() == 20300,
          "XML alwaysOnTop=true (order 2) must sort after order-1 ground border 4793");

  // Legacy OTB AlwaysOnBottom with top_order=0 and no DAT match also normalizes to order 2.
  IO::ServerItemFragment legacyOtb;
  legacyOtb.server_id = 20302;
  legacyOtb.client_id = 9998;
  legacyOtb.flags = ItemFlag::AlwaysOnBottom;
  legacyOtb.top_order = 0;
  auto otbResolved = ItemDefinitionResolver::resolve(
      ItemDataSource::OTB, std::vector<IO::ServerItemFragment>{legacyOtb}, {});
  require(otbResolved.size() == 1 && otbResolved[0].isOnBottom() &&
              !otbResolved[0].isOnTop() && otbResolved[0].alwaysOnTopOrder() == 2,
          "Legacy OTB AlwaysOnBottom without top_order or DAT match must normalize to order 2");
}

void testTileHookDetection() {
  ItemType wallType;
  wallType.server_id = 500;
  wallType.client_id = 600;
  wallType.flags = ItemFlag::HookSouth | ItemFlag::HookEast;

  require(wallType.hookSouth(), "wallType.hookSouth() should return true");
  require(wallType.hookEast(), "wallType.hookEast() should return true");

  Domain::Tile tile(Domain::Position(10, 10, 7));
  auto wallItem = std::make_unique<Domain::Item>(500);
  wallItem->setType(&wallType);
  tile.addItem(std::move(wallItem));

  require(tile.hasHookSouth(), "Tile should detect hook south from wall item");
  require(tile.hasHookEast(), "Tile should detect hook east from wall item");
}

void testContainerGroupDoesNotClobberExplicitItemTypes() {
  using ItemResolverPrecedenceTests::applyXmlAndNormalize;
  using ItemResolverPrecedenceTests::makeDat;
  using ItemResolverPrecedenceTests::makeServer;
  using ItemResolverPrecedenceTests::resolveSingleOtbDat;

  constexpr std::array<std::pair<ItemTypeEnum, const char *>, 6> cases{{
      {ItemTypeEnum::Depot, "Depot"},
      {ItemTypeEnum::Mailbox, "Mailbox"},
      {ItemTypeEnum::TrashHolder, "TrashHolder"},
      {ItemTypeEnum::Bed, "Bed"},
      {ItemTypeEnum::Rune, "Rune"},
      {ItemTypeEnum::Podium, "Podium"},
  }};

  for (uint32_t i = 0; i < cases.size(); ++i) {
    const uint32_t sid = 2500u + i;
    const uint32_t cid = 3500u + i;
    auto resolved = resolveSingleOtbDat(
        makeServer(sid, cid, ItemGroup::Container), makeDat(cid));
    require(resolved[0].isContainer(),
            "Pre-XML OTB Container should initially resolve as Container");

    IO::XmlItemFragment xml;
    xml.server_id = sid;
    xml.item_type = cases[i].first;
    applyXmlAndNormalize(resolved, 0, xml);

    require(resolved[0].item_type == cases[i].first && resolved[0].isContainer(),
            std::string("OTB Container group must retain container capability while preserving XML ") + cases[i].second);
  }

  auto plainContainer = resolveSingleOtbDat(
      makeServer(2599u, 3599u, ItemGroup::Container), makeDat(3599u));
  ItemDefinitionResolver::normalizeResolvedItemTypes(plainContainer);
  require(plainContainer[0].isContainer() && !plainContainer[0].isDepot(),
          "Unoverridden OTB Container must still resolve as Container");
}

void testClientChargesDecoupledFromDefaultActionAndXmlCharges() {
  using ItemResolverPrecedenceTests::applyXmlAndNormalize;
  using ItemResolverPrecedenceTests::makeDat;
  using ItemResolverPrecedenceTests::makeServer;
  using ItemResolverPrecedenceTests::resolveSingleDat;
  using ItemResolverPrecedenceTests::resolveSingleOtbDat;

  auto datAction = makeDat(4100u);
  datAction.has_default_action = true;
  datAction.default_action = 2u;
  datAction.has_charges = false;
  auto resolvedAction = resolveSingleDat(datAction);
  require(!resolvedAction[0].hasFlag(ItemFlag::ClientCharges),
          "DAT default_action must NOT set ItemFlag::ClientCharges");

  auto datCharged = makeDat(4101u);
  datCharged.has_charges = true;
  auto resolvedCharged = resolveSingleDat(datCharged);
  require(resolvedCharged[0].hasFlag(ItemFlag::ClientCharges),
          "DAT has_charges must still set ItemFlag::ClientCharges");

  auto resolvedXml = resolveSingleOtbDat(makeServer(4102u, 4102u), makeDat(4102u));
  IO::XmlItemFragment xml;
  xml.server_id = 4102u;
  xml.charges = 5u;
  applyXmlAndNormalize(resolvedXml, 0, xml);
  require(resolvedXml[0].charges == 5u,
          "XML charges must populate ItemType::charges");
  require(!resolvedXml[0].hasFlag(ItemFlag::ClientCharges),
          "XML charges > 0 must NOT force ItemFlag::ClientCharges");
}

void testRuneParsedFromXmlAndSrv() {
  TestHarness::ScopedTempDir tmp("tme_rune_parse");

  const auto xmlPath = tmp.path / "items.xml";
  {
    std::ofstream out(xmlPath, std::ios::binary | std::ios::trunc);
    out << "<items>"
        << "  <item id=\"2268\" name=\"sudden death rune\">"
        << "    <attribute key=\"type\" value=\"rune\" />"
        << "    <attribute key=\"charges\" value=\"3\" />"
        << "  </item>"
        << "</items>";
  }
  const auto xmlRes = IO::ItemXmlReader::load(xmlPath);
  require(xmlRes.success && xmlRes.items.size() == 1 &&
              xmlRes.items[0].item_type == std::optional<ItemTypeEnum>(ItemTypeEnum::Rune),
          "ItemXmlReader must map type=\"rune\" to ItemTypeEnum::Rune");

  auto xmlResolved = ItemResolverPrecedenceTests::resolveSingleOtbDat(
      ItemResolverPrecedenceTests::makeServer(2268u, 3155u),
      ItemResolverPrecedenceTests::makeDat(3155u));
  ItemResolverPrecedenceTests::applyXmlAndNormalize(xmlResolved, 0, xmlRes.items[0]);
  require(xmlResolved[0].isRune() && xmlResolved[0].charges == 3u &&
              !xmlResolved[0].hasFlag(ItemFlag::ClientCharges),
          "XML rune should resolve isRune() with charges decoupled from ClientCharges");

  const auto srvPath = tmp.path / "items.srv";
  {
    std::ofstream out(srvPath, std::ios::binary | std::ios::trunc);
    out << "TypeID = 2268\n"
        << "Name = \"a sudden death rune\"\n"
        << "Flags = {Rune, Take}\n";
  }
  const auto srvRes = IO::SrvReader::read(srvPath);
  require(srvRes.success && srvRes.items.size() == 1 &&
              srvRes.items[0].item_type == ItemTypeEnum::Rune,
          "SrvReader must map Rune flag to ItemTypeEnum::Rune");
  auto srvResolved =
      ItemDefinitionResolver::resolve(ItemDataSource::SRV, srvRes.items, {});
  require(srvResolved.size() == 1 && srvResolved[0].isRune() &&
              srvResolved[0].hasFlag(ItemFlag::ClientCharges) &&
              srvResolved[0].isPickupable(),
          "SRV rune must resolve isRune() while preserving ClientCharges and Pickupable");
}

void testUnifiedWeaponAmmoArmorRuneHelpers() {
  ItemType sword;
  sword.weapon_type = WeaponType::Sword;
  require(sword.isWeapon() && !sword.isAmmo() && !sword.isArmor(),
          "Sword must match isWeapon only");

  ItemType fist;
  fist.weapon_type = WeaponType::Fist;
  require(fist.isWeapon() && !fist.isAmmo() && !fist.isArmor(),
          "Fist weapon must match isWeapon only");

  ItemType otbWeapon;
  otbWeapon.group = ItemGroup::Weapon;
  require(otbWeapon.isWeapon() && !otbWeapon.isAmmo(),
          "OTB Weapon group must match isWeapon");

  // Bow: weaponType="distance" + ammoType="arrow" must stay Weapon, NOT Ammo.
  ItemType bow;
  bow.weapon_type = WeaponType::Distance;
  bow.slot_position = SlotPosition::TwoHand;
  bow.ammoType = "arrow";
  require(bow.isWeapon() && !bow.isAmmo() && !bow.isArmor(),
          "Bow with ammoType must be Weapon and NOT Ammo or Armor");

  // Arrow: weaponType="ammunition" + slotType="ammo" must be Ammo only.
  ItemType arrow;
  arrow.weapon_type = WeaponType::Ammo;
  arrow.slot_position = SlotPosition::Ammo;
  arrow.ammoType = "arrow";
  arrow.group = ItemGroup::Weapon; // Even if OTB group was Weapon, Ammo wins.
  require(arrow.isAmmo() && !arrow.isWeapon() && !arrow.isArmor(),
          "Arrow must be Ammo and NOT Weapon or Armor");

  ItemType otbAmmo;
  otbAmmo.group = ItemGroup::Ammunition;
  require(otbAmmo.isAmmo() && !otbAmmo.isWeapon() && !otbAmmo.isArmor(),
          "OTB Ammunition group must match isAmmo only");

  // Torch/trinket: slotType="ammo" without weaponType="ammunition" -> Armor, NOT Ammo.
  ItemType torch;
  torch.slot_position = SlotPosition::Ammo;
  torch.weapon_type = WeaponType::None;
  require(torch.isArmor() && !torch.isAmmo() && !torch.isWeapon(),
          "Torch in ammo slot without WeaponType::Ammo must be Armor and NOT Ammo");

  for (const SlotPosition slot : {SlotPosition::Head, SlotPosition::Necklace,
                                  SlotPosition::Armor, SlotPosition::Legs,
                                  SlotPosition::Feet, SlotPosition::Ring}) {
    ItemType eq;
    eq.slot_position = slot;
    require(eq.isArmor() && !eq.isWeapon() && !eq.isAmmo(),
            "Wearable armor slot must match isArmor");
  }

  ItemType groupArmor;
  groupArmor.group = ItemGroup::Armor;
  require(groupArmor.isArmor(), "ItemGroup::Armor must match isArmor");

  ItemType statArmor;
  statArmor.armor = 5;
  require(statArmor.isArmor(), "Positive armor stat must match isArmor");

  ItemType backpack;
  backpack.slot_position = SlotPosition::Backpack;
  require(!backpack.isArmor() && !backpack.isWeapon() && !backpack.isAmmo(),
          "Backpack slot alone must not match Armor/Weapon/Ammo");

  ItemType rune;
  rune.item_type = ItemTypeEnum::Rune;
  require(rune.isRune() && !rune.isWeapon() && !rune.isAmmo() && !rune.isArmor(),
          "Rune item_type must match isRune");
}

void testDatAndProtobufMetadataPropagation() {
  using ItemResolverPrecedenceTests::makeDat;
  using ItemResolverPrecedenceTests::makeServer;
  using ItemResolverPrecedenceTests::resolveSingleOtbDat;

  // 1) DatReaderBase CanonicalFlags::PODIUM -> DatItemFragment::is_podium
  {
    struct CanonicalDatReader final : IO::DatReaderBase {
      std::pair<uint32_t, uint32_t> getVersionRange() const override { return {1098u, 1098u}; }
      const char *getName() const override { return "CanonicalTest"; }
    };

    TestHarness::ScopedTempDir tmp("tme_dat_podium");
    const auto datPath = tmp.path / "podium.dat";
    {
      std::vector<uint8_t> bytes;
      auto u8 = [&](uint8_t v) { bytes.push_back(v); };
      auto u16 = [&](uint16_t v) {
        u8(static_cast<uint8_t>(v & 0xFFu));
        u8(static_cast<uint8_t>((v >> 8u) & 0xFFu));
      };
      auto u32 = [&](uint32_t v) {
        for (int s = 0; s < 32; s += 8) u8(static_cast<uint8_t>((v >> s) & 0xFFu));
      };
      u32(0x12345678u);
      u16(100u); u16(0u); u16(0u); u16(0u);
      u8(IO::CanonicalFlags::PODIUM);
      u8(IO::CanonicalFlags::LAST);
      // Texture group: 1x1x1x1x1x1x1 + u16 sprite id 1
      for (int i = 0; i < 7; ++i) u8(1u);
      u16(1u);
      std::ofstream out(datPath, std::ios::binary | std::ios::trunc);
      out.write(reinterpret_cast<const char *>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    }
    CanonicalDatReader reader;
    const auto datRes = reader.read(datPath);
    require(datRes.success && datRes.items.size() == 1 && datRes.items[0].is_podium,
            "DatReaderBase must wire CanonicalFlags::PODIUM to DatItemFragment::is_podium");
  }

  // 2) ProtobufToDatConverter -> ItemDefinitionResolver::resolve propagation
  auto makePbObj = [](uint32_t id, IO::ProtobufAppearanceFlags flags) {
    IO::ProtobufAppearance app;
    app.id = id;
    IO::ProtobufFrameGroup fg;
    fg.fixedFrameGroup = IO::PbFixedFrameGroup::ObjectInitial;
    IO::ProtobufSpriteInfo si;
    si.spriteIds = {1u};
    fg.spriteInfo = std::move(si);
    app.frameGroups.push_back(std::move(fg));
    app.flags = std::move(flags);
    return app;
  };

  IO::ProtobufAppearancesDocument doc;
  { IO::ProtobufAppearanceFlags f; f.showOffSocket = true; doc.objects.push_back(makePbObj(100u, f)); }
  { IO::ProtobufAppearanceFlags f; f.ammo = true; doc.objects.push_back(makePbObj(101u, f)); }
  { IO::ProtobufAppearanceFlags f; f.weaponType = IO::PbWeaponType::Axe; doc.objects.push_back(makePbObj(102u, f)); }
  { IO::ProtobufAppearanceFlags f; f.weaponType = IO::PbWeaponType::Club; doc.objects.push_back(makePbObj(103u, f)); }
  { IO::ProtobufAppearanceFlags f; f.weaponType = IO::PbWeaponType::Fist; doc.objects.push_back(makePbObj(104u, f)); }
  { IO::ProtobufAppearanceFlags f; f.weaponType = IO::PbWeaponType::Bow; doc.objects.push_back(makePbObj(105u, f)); }
  { IO::ProtobufAppearanceFlags f; f.weaponType = IO::PbWeaponType::WandRod; doc.objects.push_back(makePbObj(106u, f)); }
  { IO::ProtobufAppearanceFlags f; f.weaponType = IO::PbWeaponType::NoWeapon; doc.objects.push_back(makePbObj(107u, f)); }
  { IO::ProtobufAppearanceFlags f; f.expire = true; doc.objects.push_back(makePbObj(108u, f)); }
  { IO::ProtobufAppearanceFlags f; f.wearout = true; doc.objects.push_back(makePbObj(109u, f)); }
  { IO::ProtobufAppearanceFlags f; f.clockexpire = true; doc.objects.push_back(makePbObj(110u, f)); }
  { IO::ProtobufAppearanceFlags f; f.expirestop = true; doc.objects.push_back(makePbObj(111u, f)); }
  {
    IO::ProtobufAppearanceFlags f;
    IO::ProtobufMarketData m; m.name = "mystery relic"; // category omitted -> must be 0
    f.market = m; doc.objects.push_back(makePbObj(112u, f));
  }
  {
    IO::ProtobufAppearanceFlags f;
    IO::ProtobufMarketData m; m.category = IO::PbItemCategory::Armors; m.name = "golden armor";
    f.market = m; doc.objects.push_back(makePbObj(113u, f));
  }

  const auto conv = IO::ProtobufToDatConverter::convert(doc);
  require(conv.success && conv.items.size() == 14u, "Protobuf conversion failed");
  require(conv.items[12].market_category == 0u && conv.items[12].market_name == "mystery relic" &&
              conv.items[13].market_category == 1u && conv.items[13].market_name == "golden armor",
          "Protobuf market_category missing-default=0 and explicit category/name mismatch");
  require(conv.items[0].is_podium && conv.items[1].is_ammo,
          "Protobuf showOffSocket/ammo flags mismatch");
  require(conv.items[2].weapon_type == std::optional<WeaponType>(WeaponType::Axe) &&
              conv.items[3].weapon_type == std::optional<WeaponType>(WeaponType::Club) &&
              conv.items[4].weapon_type == std::optional<WeaponType>(WeaponType::Fist) &&
              conv.items[5].weapon_type == std::optional<WeaponType>(WeaponType::Distance) &&
              conv.items[6].weapon_type == std::optional<WeaponType>(WeaponType::Wand) &&
              !conv.items[7].weapon_type.has_value(),
          "Protobuf PbWeaponType mapping mismatch");
  require(conv.items[8].decays && conv.items[9].decays &&
              conv.items[10].decays && conv.items[11].decays,
          "Protobuf expire/wearout/clockexpire/expirestop must set decays");

  const auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {}, conv);
  require(resolved[0].isPodium(), "Protobuf podium must resolve isPodium()");
  require(resolved[1].isAmmo() && !resolved[1].isWeapon() &&
              resolved[1].weapon_type == WeaponType::Ammo &&
              resolved[1].group == ItemGroup::Ammunition,
          "Protobuf ammo must resolve WeaponType::Ammo and ItemGroup::Ammunition");
  require(resolved[2].isWeapon() && resolved[2].weapon_type == WeaponType::Axe &&
              resolved[4].isWeapon() && resolved[4].weapon_type == WeaponType::Fist &&
              !resolved[7].isWeapon(),
          "Protobuf resolved weapon_type mismatch");
  require(resolved[8].decays() && resolved[9].decays() &&
              resolved[10].decays() && resolved[11].decays(),
          "Protobuf decay flags must resolve ItemFlag::Decays");
  require(resolved[12].market_category == 0u && resolved[12].market_name == "mystery relic" &&
              resolved[13].market_category == 1u && resolved[13].market_name == "golden armor",
          "ItemDefinitionResolver must plumb market_category and market_name onto ItemType");

  // 3) Precedence guards in applyDatFragment(): CanNotDecay & non-None item_type
  auto noDecayOtb = makeServer(500u, 500u, ItemGroup::None, ItemFlag::CanNotDecay);
  auto decayDat = makeDat(500u);
  decayDat.decays = true;
  auto noDecayRes = resolveSingleOtbDat(noDecayOtb, decayDat);
  require(!noDecayRes[0].decays(),
          "applyDatFragment must respect ItemFlag::CanNotDecay");

  auto depotSrv = makeServer(501u, 501u, ItemGroup::Container);
  depotSrv.item_type = ItemTypeEnum::Depot;
  auto podiumDat = makeDat(501u);
  podiumDat.is_podium = true;
  auto depotRes = resolveSingleOtbDat(depotSrv, podiumDat);
  require(depotRes[0].isDepot() && !depotRes[0].isPodium(),
          "applyDatFragment is_podium must not overwrite non-None item_type");
}

void testClientDataServiceCatalogEpoch() {
  TestHarness::ScopedTempDir tmp("tme_catalog_epoch");
  Domain::ClientVersion cv;
  std::filesystem::path otbPath;
  TestHarness::writeSyntheticClientDataFiles(
      tmp.path / "client",
      {{.server_id = 100u, .client_id = 100u, .group = 1u}},
      {{.minimap_color = 10u, .sprite_id = 1u}},
      cv, otbPath);

  ClientDataService cd;
  const uint64_t e0 = cd.getCatalogEpoch();
  require(e0 == 0u, "Fresh ClientDataService catalog epoch should start at 0");

  const auto loadRes = cd.load(tmp.path / "client", otbPath, cv,
                               ItemDataSource::OTB, nullptr, true);
  require(loadRes.success, "Synthetic ClientDataService::load failed: " + loadRes.error);
  const uint64_t e1 = cd.getCatalogEpoch();
  require(e1 > e0, "ClientDataService::load must increment catalog_epoch_");

  const auto itemsXml = tmp.path / "items.xml";
  {
    std::ofstream out(itemsXml, std::ios::binary | std::ios::trunc);
    out << "<items><item id=\"100\" name=\"grass\"/></items>";
  }
  require(cd.loadItemData(itemsXml), "ClientDataService::loadItemData failed");
  const uint64_t e2 = cd.getCatalogEpoch();
  require(e2 > e1, "ClientDataService::loadItemData must increment catalog_epoch_");

  const auto creaturesXml = tmp.path / "creatures.xml";
  {
    std::ofstream out(creaturesXml, std::ios::binary | std::ios::trunc);
    out << "<creatures><creature name=\"Rat\" type=\"monster\" looktype=\"21\"/></creatures>";
  }
  require(cd.loadCreatureData(creaturesXml), "ClientDataService::loadCreatureData failed");
  const uint64_t e3 = cd.getCatalogEpoch();
  require(e3 > e2, "ClientDataService::loadCreatureData must increment catalog_epoch_");

  require(cd.addMissingCreatureType("Dragon", false) != nullptr,
          "addMissingCreatureType(new) failed");
  const uint64_t e4 = cd.getCatalogEpoch();
  require(e4 > e3, "addMissingCreatureType must increment catalog_epoch_ on insert");

  require(cd.addMissingCreatureType("Dragon", false) != nullptr,
          "addMissingCreatureType(existing) failed");
  require(cd.getCatalogEpoch() == e4,
          "addMissingCreatureType for existing creature must not bump catalog_epoch_");

  cd.clear();
  const uint64_t e5 = cd.getCatalogEpoch();
  require(e5 > e4, "ClientDataService::clear must increment catalog_epoch_");
}

} // namespace

int main() {
  try {
    std::cout << "Running ItemDatabaseResolver tests...\n";
    ItemResolverPrecedenceTests::runAll();
    testBorderAndWallHelpersUseResolvedFields();
    testProtobufAndDatOnlyStackOrders();
    testOtbDatDisjointTopOrder3AndLegacyFallback();
    testXmlAlwaysOnTopAndTopOrderOverrides();
    testXmlAlwaysOnTopWithoutTopOrderNormalizesToOrder2();
    testTileHookDetection();
    testContainerGroupDoesNotClobberExplicitItemTypes();
    testClientChargesDecoupledFromDefaultActionAndXmlCharges();
    testRuneParsedFromXmlAndSrv();
    testUnifiedWeaponAmmoArmorRuneHelpers();
    testDatAndProtobufMetadataPropagation();
    testClientDataServiceCatalogEpoch();
    std::cout << "All ItemDatabaseResolver tests passed!\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "Test failed with error: " << ex.what() << "\n";
    return 1;
  }
}
