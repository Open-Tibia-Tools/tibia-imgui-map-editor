#include "Services/ItemDefinitionResolver.h"
#include "Domain/ItemType.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "IO/ItemXmlReader.h"
#include "IO/Loader/SourceFragments.h"
#include "IO/Readers/DatReaderBase.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <stdexcept>

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;

namespace {
void require(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}
} // namespace

void testOtbGroundDatNonGround() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 100;
  otb.client_id = 200;
  otb.group = ItemGroup::Ground;
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 200;
  dat.is_ground = false; // non-ground in DAT
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(resolved[0].isGround(), "OTB ground + DAT non-ground should resolve as ground in DatOtb");
}

void testDatGroundOtbNonGround() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 100;
  otb.client_id = 200;
  otb.group = ItemGroup::None; // non-ground in OTB
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 200;
  dat.is_ground = true; // ground in DAT
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(!resolved[0].isGround(), "DAT ground + OTB non-ground should resolve as non-ground in DatOtb due to server precedence");
}

void testDatGroundInDatOnly() {
  std::vector<IO::ServerItemFragment> server_items; // Empty for DatOnly

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 200;
  dat.is_ground = true; // ground in DAT
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::DAT, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(resolved[0].isGround(), "DAT ground should resolve as ground in DatOnly");
}

void testXmlExplicitGroupOverride() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 100;
  otb.client_id = 200;
  otb.group = ItemGroup::Ground;
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 200;
  dat.is_ground = true;
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved[0].isGround(), "Initial state check failed");

  IO::XmlItemFragment xml;
  xml.server_id = 100;
  xml.group = ItemGroup::Container; // Override to container
  
  ItemDefinitionResolver::mergeXmlOverride(resolved[0], xml);
  ItemDefinitionResolver::normalizeResolvedItemTypes(resolved);

  require(resolved[0].isContainer(), "XML explicit group override should change final group");
  require(!resolved[0].isGround(), "XML override should reset ground type");
}

void testDatMovementFlagsDoNotOverrideOtb() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 100;
  otb.client_id = 200;
  otb.flags = ItemFlag::Moveable; // moveable in OTB
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 200;
  dat.is_unmoveable = true; // unmoveable in DAT
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(resolved[0].isMoveable(), "DAT movement flags should not override OTB moveability in DatOtb");
}

void testDatAttributesFillVisuals() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 100;
  otb.client_id = 200;
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 200;
  dat.has_light = true;
  dat.light_level = 7;
  dat.light_color = 120;
  dat.has_elevation = true;
  dat.elevation = 4;
  dat.width = 2;
  dat.height = 2;
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(resolved[0].light_level == 7, "Light level should be resolved from DAT");
  require(resolved[0].light_color == 120, "Light color should be resolved from DAT");
  require(resolved[0].hasElevation(), "Elevation flag should be set");
  require(resolved[0].elevation == 4, "Elevation value should be resolved from DAT");
  require(resolved[0].width == 2 && resolved[0].height == 2, "Visual dimensions should be filled from DAT");
}

void testXmlOverridesApplyOnce() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 100;
  otb.client_id = 200;
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 200;
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);

  IO::XmlItemFragment xml;
  xml.server_id = 100;
  xml.name = "XML Override Name";
  xml.weapon_type = WeaponType::Sword;
  xml.slot_position = SlotPosition::Armor;
  xml.rotateTo = 3000;
  xml.charges = 5;

  ItemDefinitionResolver::mergeXmlOverride(resolved[0], xml);
  ItemDefinitionResolver::normalizeResolvedItemTypes(resolved);

  require(resolved[0].name == "XML Override Name", "XML name override failed");
  require(resolved[0].weapon_type == WeaponType::Sword, "XML weapon type override failed");
  require(resolved[0].slot_position == SlotPosition::Armor, "XML slot position override failed");
  require(resolved[0].rotateTo == 3000, "XML rotateTo override failed");
  require(resolved[0].isRotatable(), "XML rotation target should make item rotatable");
  require(resolved[0].charges == 5, "XML charges override failed");
}

void testServerMetadataSurvivesResolver() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 120;
  otb.client_id = 220;
  otb.volume = 8;
  otb.weight = 12.5f;
  otb.attack = 13;
  otb.defense = 14;
  otb.armor = 15;
  otb.charges = 16;
  otb.rotateTo = 221;
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 220;
  dat_result.items.push_back(dat);

  auto resolved =
      ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(resolved[0].volume == 8, "Server volume should survive resolver");
  require(resolved[0].weight == 12.5f, "Server weight should survive resolver");
  require(resolved[0].attack == 13, "Server attack should survive resolver");
  require(resolved[0].defense == 14, "Server defense should survive resolver");
  require(resolved[0].armor == 15, "Server armor should survive resolver");
  require(resolved[0].charges == 16, "Server charges should survive resolver");
  require(resolved[0].rotateTo == 221, "Server rotate target should survive resolver");
}

void testXmlFlagClearOverrides() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 130;
  otb.client_id = 230;
  otb.flags = ItemFlag::Unpassable | ItemFlag::Pickupable |
              ItemFlag::AlwaysOnBottom | ItemFlag::CanReadText |
              ItemFlag::CanWriteText | ItemFlag::Rotatable |
              ItemFlag::ClientCharges;
  otb.maxTextLen = 64;
  otb.rotateTo = 231;
  otb.charges = 3;
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 230;
  dat_result.items.push_back(dat);

  auto resolved =
      ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);

  IO::XmlItemFragment xml;
  xml.server_id = 130;
  xml.is_unpassable = false;
  xml.is_pickupable = false;
  xml.is_alwaysontop = false;
  xml.can_read_text = false;
  xml.can_write_text = false;
  xml.maxTextLen = 0;
  xml.rotateTo = 0;
  xml.charges = 0;

  ItemDefinitionResolver::mergeXmlOverride(resolved[0], xml);
  ItemDefinitionResolver::normalizeResolvedItemTypes(resolved);

  require(!resolved[0].hasFlag(ItemFlag::Unpassable), "XML should clear unpassable");
  require(!resolved[0].hasFlag(ItemFlag::Pickupable), "XML should clear pickupable");
  require(!resolved[0].hasFlag(ItemFlag::AlwaysOnBottom), "XML should clear always-on-bottom");
  require(!resolved[0].canReadText(), "XML should clear readable");
  require(!resolved[0].canWriteText(), "XML should clear writeable");
  require(!resolved[0].isRotatable(), "XML rotateTo=0 should clear rotatable");
  require(!resolved[0].hasFlag(ItemFlag::ClientCharges), "XML charges=0 should clear charges flag");
}

void testXmlClientIdRemapUsesNewDatVisuals() {
  IO::ServerItemFragment server;
  server.server_id = 140;
  server.client_id = 240;

  IO::DatItemFragment oldDat;
  oldDat.id = 240;
  oldDat.is_horizontal = true;
  oldDat.sprite_ids = {1001};

  IO::DatItemFragment newDat;
  newDat.id = 241;
  newDat.width = 2;
  newDat.height = 2;
  newDat.is_vertical = true;
  newDat.sprite_ids = {2001, 2002, 2003, 2004};

  IO::DatResult initialDat;
  initialDat.items.push_back(oldDat);

  auto initial = ItemDefinitionResolver::resolve(
      ItemDataSource::OTB, std::vector<IO::ServerItemFragment>{server}, initialDat);
  require(initial[0].hookEast(), "Initial DAT hook east setup failed");

  IO::XmlItemFragment xml;
  xml.server_id = 140;
  xml.client_id = 241;

  auto remappedServer = server;
  remappedServer.client_id = xml.client_id.value();
  IO::DatResult remappedDat;
  remappedDat.items.push_back(newDat);
  auto remapped = ItemDefinitionResolver::resolve(
      ItemDataSource::OTB, std::vector<IO::ServerItemFragment>{remappedServer},
      remappedDat);
  ItemDefinitionResolver::mergeXmlOverride(remapped[0], xml);
  ItemDefinitionResolver::normalizeResolvedItemTypes(remapped);

  require(remapped[0].client_id == 241, "XML client id override failed");
  require(remapped[0].width == 2 && remapped[0].height == 2,
          "XML client id remap should use new DAT dimensions");
  require(remapped[0].sprite_ids.size() == 4 && remapped[0].sprite_ids[0] == 2001,
          "XML client id remap should use new DAT sprites");
  require(!remapped[0].hookEast(), "Old DAT hook flag should not survive client id remap");
  require(remapped[0].hookSouth(), "New DAT hook flag should apply after client id remap");
}

void testLockedDoorAnnotationBacksHelper() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment door;
  door.server_id = 150;
  door.client_id = 250;
  door.group = ItemGroup::Door;
  server_items.push_back(door);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 250;
  dat_result.items.push_back(dat);

  auto resolved =
      ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(!resolved[0].isLocked(), "Door should not be locked before XML annotation");

  IO::XmlItemFragment xml;
  xml.server_id = 150;
  xml.editor_suffix = " (Locked)";

  ItemDefinitionResolver::mergeXmlOverride(resolved[0], xml);
  ItemDefinitionResolver::normalizeResolvedItemTypes(resolved);
  require(resolved[0].isLocked(), "Locked door XML annotation should back isLocked");
}

void testHookFlagsFromOtb() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb_wall;
  otb_wall.server_id = 500;
  otb_wall.client_id = 600;
  otb_wall.flags = ItemFlag::HookSouth | ItemFlag::HookEast;
  server_items.push_back(otb_wall);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 600;
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(resolved[0].hookSouth(), "HookSouth flag from OTB should survive resolver");
  require(resolved[0].hookEast(), "HookEast flag from OTB should survive resolver");
}

void testHookFlagsFromDat() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 500;
  otb.client_id = 600;
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 600;
  dat.is_vertical = true;
  dat.is_horizontal = true;
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(resolved[0].hookSouth(), "HookSouth flag from DAT (is_vertical) should be set");
  require(resolved[0].hookEast(), "HookEast flag from DAT (is_horizontal) should be set");
}

void testHangableFlagFromDat() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 700;
  otb.client_id = 800;
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 800;
  dat.is_hangable = true;
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(resolved[0].isHangable(), "IsHangable flag from DAT should be set");
}

void testWriteableGroupSurvivesResolver() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 900;
  otb.client_id = 901;
  otb.group = ItemGroup::Writeable;
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 901;
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(resolved[0].isWriteable(), "OTB writeable group should remain writeable");
}

void testDatWritableSetsTextFlags() {
  std::vector<IO::ServerItemFragment> server_items;
  IO::ServerItemFragment otb;
  otb.server_id = 910;
  otb.client_id = 911;
  server_items.push_back(otb);

  IO::DatResult dat_result;
  IO::DatItemFragment dat;
  dat.id = 911;
  dat.is_writable = true;
  dat.max_text_length = 128;
  dat_result.items.push_back(dat);

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 1, "Expected 1 resolved item");
  require(resolved[0].canReadText(), "DAT writable item should be readable");
  require(resolved[0].canWriteText(), "DAT writable item should be writeable");
  require(resolved[0].isWriteable(), "DAT writable item should pass isWriteable");
  require(resolved[0].maxTextLen == 128, "DAT writable max text length should be preserved");
}

void testBorderAndWallHelpersUseResolvedFields() {
  ItemType borderType;
  borderType.flags = ItemFlag::AlwaysOnBottom;
  borderType.always_on_top_order = 1;
  require(borderType.isBorder(), "Top-order 1 always-on-bottom item should be treated as border");

  ItemType wallType;
  wallType.flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles;
  wallType.always_on_top_order = 2;
  require(wallType.isWall(), "Blocking top-order item should be treated as wall");

  ItemType moveableBlockingType;
  moveableBlockingType.flags =
      ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::Moveable;
  moveableBlockingType.always_on_top_order = 2;
  require(!moveableBlockingType.isWall(), "Moveable blocking item should not be treated as wall");

  ItemType blockingOrder1Type;
  blockingOrder1Type.flags =
      ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::AlwaysOnBottom;
  blockingOrder1Type.always_on_top_order = 1;
  require(!blockingOrder1Type.isWall(), "Blocking top-order 1 item should not be treated as wall");

  ItemType blockingOrder3Type;
  blockingOrder3Type.flags =
      ItemFlag::Unpassable | ItemFlag::BlockMissiles | ItemFlag::OnTop;
  blockingOrder3Type.always_on_top_order = 3;
  require(!blockingOrder3Type.isWall(), "Blocking top-order 3 item should not be treated as wall");
}

void testProtobufAndDatOnlyStackOrders() {
  for (const ItemDataSource source : {ItemDataSource::Protobuf, ItemDataSource::DAT}) {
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
    require(border.isOnBottom() && !border.isOnTop(), "clip/GROUND_BORDER must be AlwaysOnBottom only");
    require(border.alwaysOnTopOrder() == 1, "clip/GROUND_BORDER must resolve to topOrder 1");
    require(border.isBorder() && !border.isWall(), "clip/GROUND_BORDER must be border and not wall");

    const auto &mountain = resolved[1];
    require(mountain.isOnBottom() && !mountain.isOnTop(), "bottom/ON_BOTTOM must be AlwaysOnBottom only");
    require(mountain.alwaysOnTopOrder() == 2, "bottom/ON_BOTTOM must resolve to topOrder 2");
    require(!mountain.isBorder() && mountain.isWall(), "blocking bottom/ON_BOTTOM must be wall and not border");

    const auto &top = resolved[2];
    require(top.isOnTop() && !top.isOnBottom(), "top/ON_TOP must be OnTop only (disjoint from AlwaysOnBottom)");
    require(top.alwaysOnTopOrder() == 3, "top/ON_TOP must resolve to topOrder 3");
    require(!top.isBorder() && !top.isWall(), "top/ON_TOP must be neither border nor wall");

    // Placing 4793 onto a tile already holding 4464 must sort [4793, 4464]
    Domain::Tile tile(Domain::Position(10, 10, 7));
    auto mountainItem = std::make_unique<Domain::Item>(4464);
    mountainItem->setType(&mountain);
    auto borderItem = std::make_unique<Domain::Item>(4793);
    borderItem->setType(&border);
    tile.addItem(std::move(mountainItem));
    tile.addItem(std::move(borderItem));
    require(tile.getItemCount() == 2 &&
                tile.getItem(0)->getServerId() == 4793 &&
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
  otbLegacyBottom.flags = ItemFlag::AlwaysOnBottom | ItemFlag::Unpassable | ItemFlag::BlockMissiles;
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

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::OTB, server_items, dat_result);
  require(resolved.size() == 3, "Expected 3 resolved OTB+DAT items");

  require(resolved[0].isOnTop() && !resolved[0].isOnBottom() && resolved[0].alwaysOnTopOrder() == 3,
          "OTB+DAT 0x2B=3 must resolve to disjoint (OnTop, !AlwaysOnBottom, order=3)");
  require(resolved[1].isOnTop() && !resolved[1].isOnBottom() && resolved[1].alwaysOnTopOrder() == 3,
          "OTB-only 0x2B=3 must normalize to disjoint (OnTop, !AlwaysOnBottom, order=3)");
  require(resolved[2].isOnBottom() && !resolved[2].isOnTop() &&
              resolved[2].alwaysOnTopOrder() == 2 && !resolved[2].isBorder() && resolved[2].isWall(),
          "Legacy OTB missing 0x2B with DAT ON_BOTTOM must resolve to order 2 wall");
}

void testXmlAlwaysOnTopAndTopOrderOverrides() {
  namespace fs = std::filesystem;
  const fs::path tmpXml = fs::temp_directory_path() / "tme_resolver_toporder_test.xml";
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
  require(xmlRes.success && xmlRes.items.size() == 3, "XML topOrder test file failed to parse");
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

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::DAT, {}, dat_result);
  for (size_t i = 0; i < 3; ++i) {
    ItemDefinitionResolver::mergeXmlOverride(resolved[i], xmlRes.items[i]);
  }
  ItemDefinitionResolver::normalizeResolvedItemTypes(resolved);

  require(!resolved[0].isOnBottom() && !resolved[0].isOnTop() && resolved[0].alwaysOnTopOrder() == 0,
          "XML alwaysOnTop=false + topOrder=0 must clear both flags and reset order to 0");
  require(!resolved[1].isOnBottom() && !resolved[1].isOnTop() && resolved[1].alwaysOnTopOrder() == 0,
          "XML alwaysOnTop=false alone must clear both flags and reset order to 0");
  require(resolved[2].isOnTop() && !resolved[2].isOnBottom() && resolved[2].alwaysOnTopOrder() == 3,
          "XML alwaysOnTop=true + topOrder=3 must resolve to disjoint (OnTop, !AlwaysOnBottom, order=3)");
}

void testXmlAlwaysOnTopWithoutTopOrderNormalizesToOrder2() {
  namespace fs = std::filesystem;
  const fs::path tmpXml = fs::temp_directory_path() / "tme_resolver_toporder_default2.xml";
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

  auto resolved = ItemDefinitionResolver::resolve(ItemDataSource::DAT, {}, dat_result);
  ItemDefinitionResolver::mergeXmlOverride(resolved[1], xmlRes.items[0]);
  ItemDefinitionResolver::mergeXmlOverride(resolved[2], xmlRes.items[1]);
  require(resolved[2].isOnBottom() && !resolved[2].isOnTop() && resolved[2].alwaysOnTopOrder() == 1,
          "mergeXmlOverride must keep AlwaysOnBottom and OnTop disjoint immediately");
  ItemDefinitionResolver::normalizeResolvedItemTypes(resolved);
  require(resolved[1].isOnBottom() && !resolved[1].isOnTop() && resolved[1].alwaysOnTopOrder() == 2,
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

int main() {
  try {
    std::cout << "Running ItemDatabaseResolver tests...\n";
    testOtbGroundDatNonGround();
    testDatGroundOtbNonGround();
    testDatGroundInDatOnly();
    testXmlExplicitGroupOverride();
    testDatMovementFlagsDoNotOverrideOtb();
    testDatAttributesFillVisuals();
    testXmlOverridesApplyOnce();
    testServerMetadataSurvivesResolver();
    testXmlFlagClearOverrides();
    testXmlClientIdRemapUsesNewDatVisuals();
    testLockedDoorAnnotationBacksHelper();
    testHookFlagsFromOtb();
    testHookFlagsFromDat();
    testHangableFlagFromDat();
    testWriteableGroupSurvivesResolver();
    testDatWritableSetsTextFlags();
    testBorderAndWallHelpersUseResolvedFields();
    testProtobufAndDatOnlyStackOrders();
    testOtbDatDisjointTopOrder3AndLegacyFallback();
    testXmlAlwaysOnTopAndTopOrderOverrides();
    testXmlAlwaysOnTopWithoutTopOrderNormalizesToOrder2();
    testTileHookDetection();
    std::cout << "All ItemDatabaseResolver tests passed!\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "Test failed with error: " << ex.what() << "\n";
    return 1;
  }
}
