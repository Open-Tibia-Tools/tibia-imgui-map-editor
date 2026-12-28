#pragma once

#include "Domain/ItemType.h"
#include "IO/ItemXmlReader.h"
#include "IO/Loader/SourceFragments.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include "IO/Readers/DatReaderBase.h"
#include "Services/ItemDefinitionResolver.h"
#include "Tests/TestTempDir.h"
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ItemResolverPrecedenceTests {

inline void requireCheck(bool condition, std::string_view msg) {
  if (!condition) {
    throw std::runtime_error(std::string(msg));
  }
}

inline MapEditor::IO::ServerItemFragment
makeServer(uint32_t serverId, uint32_t clientId,
           MapEditor::Domain::ItemGroup group = MapEditor::Domain::ItemGroup::None,
           MapEditor::Domain::ItemFlag flags = MapEditor::Domain::ItemFlag::None) {
  MapEditor::IO::ServerItemFragment frag;
  frag.server_id = serverId;
  frag.client_id = clientId;
  frag.group = group;
  frag.flags = flags;
  return frag;
}

inline MapEditor::IO::DatItemFragment makeDat(uint32_t clientId) {
  MapEditor::IO::DatItemFragment frag;
  frag.id = clientId;
  return frag;
}

inline std::vector<MapEditor::Domain::ItemType>
resolveSingleOtbDat(const MapEditor::IO::ServerItemFragment &otb,
                    const MapEditor::IO::DatItemFragment &dat) {
  MapEditor::IO::DatResult datResult;
  datResult.items.push_back(dat);
  return MapEditor::Services::ItemDefinitionResolver::resolve(
      MapEditor::Domain::ItemDataSource::OTB,
      std::vector<MapEditor::IO::ServerItemFragment>{otb}, datResult);
}

inline std::vector<MapEditor::Domain::ItemType>
resolveSingleDat(const MapEditor::IO::DatItemFragment &dat) {
  MapEditor::IO::DatResult datResult;
  datResult.items.push_back(dat);
  return MapEditor::Services::ItemDefinitionResolver::resolve(
      MapEditor::Domain::ItemDataSource::DAT, {}, datResult);
}

inline void applyXmlAndNormalize(std::vector<MapEditor::Domain::ItemType> &items,
                                 size_t idx,
                                 const MapEditor::IO::XmlItemFragment &xml) {
  MapEditor::Services::ItemDefinitionResolver::mergeXmlOverride(items[idx], xml);
  MapEditor::Services::ItemDefinitionResolver::normalizeResolvedItemTypes(items);
}

inline void testOtbGroundDatNonGround() {
  using namespace MapEditor::Domain;
  auto otb = makeServer(100, 200, ItemGroup::Ground);
  auto dat = makeDat(200);
  dat.is_ground = false; // non-ground in DAT

  auto resolved = resolveSingleOtbDat(otb, dat);
  requireCheck(resolved.size() == 1, "Expected 1 resolved item");
  requireCheck(resolved[0].isGround(),
               "OTB ground + DAT non-ground should resolve as ground in DatOtb");
}

inline void testDatGroundOtbNonGround() {
  using namespace MapEditor::Domain;
  auto otb = makeServer(100, 200, ItemGroup::None); // non-ground in OTB
  auto dat = makeDat(200);
  dat.is_ground = true; // ground in DAT

  auto resolved = resolveSingleOtbDat(otb, dat);
  requireCheck(resolved.size() == 1, "Expected 1 resolved item");
  requireCheck(
      !resolved[0].isGround(),
      "DAT ground + OTB non-ground should resolve as non-ground in DatOtb due to server precedence");
}

inline void testDatGroundInDatOnly() {
  auto dat = makeDat(200);
  dat.is_ground = true; // ground in DAT

  auto resolved = resolveSingleDat(dat);
  requireCheck(resolved.size() == 1, "Expected 1 resolved item");
  requireCheck(resolved[0].isGround(),
               "DAT ground should resolve as ground in DatOnly");
}

inline void testXmlExplicitGroupOverride() {
  using namespace MapEditor::Domain;
  auto otb = makeServer(100, 200, ItemGroup::Ground);
  auto dat = makeDat(200);
  dat.is_ground = true;

  auto resolved = resolveSingleOtbDat(otb, dat);
  requireCheck(resolved[0].isGround(), "Initial state check failed");

  MapEditor::IO::XmlItemFragment xml;
  xml.server_id = 100;
  xml.group = ItemGroup::Container; // Override to container

  applyXmlAndNormalize(resolved, 0, xml);

  requireCheck(resolved[0].isContainer(),
               "XML explicit group override should change final group");
  requireCheck(!resolved[0].isGround(),
               "XML override should reset ground type");
}

inline void testDatMovementFlagsDoNotOverrideOtb() {
  using namespace MapEditor::Domain;
  auto otb = makeServer(100, 200, ItemGroup::None, ItemFlag::Moveable);
  auto dat = makeDat(200);
  dat.is_unmoveable = true; // unmoveable in DAT

  auto resolved = resolveSingleOtbDat(otb, dat);
  requireCheck(resolved.size() == 1, "Expected 1 resolved item");
  requireCheck(
      resolved[0].isMoveable(),
      "DAT movement flags should not override OTB moveability in DatOtb");
}

inline void testDatAttributesFillVisuals() {
  using namespace MapEditor::Domain;
  auto otb = makeServer(100, 200);
  auto dat = makeDat(200);
  dat.has_light = true;
  dat.light_level = 7;
  dat.light_color = 120;
  dat.has_elevation = true;
  dat.elevation = 4;
  dat.width = 2;
  dat.height = 2;

  auto resolved = resolveSingleOtbDat(otb, dat);
  requireCheck(resolved.size() == 1, "Expected 1 resolved item");
  requireCheck(resolved[0].light_level == 7,
               "Light level should be resolved from DAT");
  requireCheck(resolved[0].light_color == 120,
               "Light color should be resolved from DAT");
  requireCheck(!resolved[0].hasElevation(),
               "OTB without FLAG_HAS_HEIGHT must not inherit HasElevation from DAT");
  requireCheck(resolved[0].elevation == 4,
               "Visual pixel elevation should be resolved from DAT");
  requireCheck(resolved[0].width == 2 && resolved[0].height == 2,
               "Visual dimensions should be filled from DAT");

  // When OTB sets FLAG_HAS_HEIGHT, both hasElevation() and elevationPixels() hold.
  auto otbElev = makeServer(101, 200, ItemGroup::None, ItemFlag::HasElevation);
  auto resolvedElev = resolveSingleOtbDat(otbElev, dat);
  requireCheck(resolvedElev[0].hasElevation() && resolvedElev[0].elevationPixels() == 4,
               "OTB FLAG_HAS_HEIGHT with DAT elevation must yield hasElevation and elevationPixels==4");
}

inline void testXmlOverridesApplyOnce() {
  using namespace MapEditor::Domain;
  auto resolved = resolveSingleOtbDat(makeServer(100, 200), makeDat(200));

  MapEditor::IO::XmlItemFragment xml;
  xml.server_id = 100;
  xml.name = "XML Override Name";
  xml.weapon_type = WeaponType::Sword;
  xml.slot_position = SlotPosition::Armor;
  xml.rotateTo = 3000;
  xml.charges = 5;

  applyXmlAndNormalize(resolved, 0, xml);

  requireCheck(resolved[0].name == "XML Override Name",
               "XML name override failed");
  requireCheck(resolved[0].weapon_type == WeaponType::Sword,
               "XML weapon type override failed");
  requireCheck(resolved[0].slot_position == SlotPosition::Armor,
               "XML slot position override failed");
  requireCheck(resolved[0].rotateTo == 3000, "XML rotateTo override failed");
  requireCheck(!resolved[0].isRotatable(),
               "P1-05: XML rotateTo alone must not force ItemFlag::Rotatable");
  resolved[0].flags = resolved[0].flags | ItemFlag::Rotatable;
  requireCheck(resolved[0].isRotatable(),
               "Item with binary Rotatable flag and XML rotateTo must be rotatable");
  requireCheck(resolved[0].charges == 5, "XML charges override failed");
}

inline void testServerMetadataSurvivesResolver() {
  auto otb = makeServer(120, 220);
  otb.volume = 8;
  otb.weight = 12.5f;
  otb.attack = 13;
  otb.defense = 14;
  otb.armor = 15;
  otb.charges = 16;
  otb.rotateTo = 221;

  auto resolved = resolveSingleOtbDat(otb, makeDat(220));
  requireCheck(resolved.size() == 1, "Expected 1 resolved item");
  requireCheck(resolved[0].volume == 8, "Server volume should survive resolver");
  requireCheck(resolved[0].weight == 12.5f,
               "Server weight should survive resolver");
  requireCheck(resolved[0].attack == 13, "Server attack should survive resolver");
  requireCheck(resolved[0].defense == 14,
               "Server defense should survive resolver");
  requireCheck(resolved[0].armor == 15, "Server armor should survive resolver");
  requireCheck(resolved[0].charges == 16,
               "Server charges should survive resolver");
  requireCheck(resolved[0].rotateTo == 221,
               "Server rotate target should survive resolver");
}

inline void testXmlFlagClearOverrides() {
  using namespace MapEditor::Domain;
  auto otb = makeServer(130, 230, ItemGroup::None,
                        ItemFlag::Unpassable | ItemFlag::Pickupable |
                            ItemFlag::AlwaysOnBottom | ItemFlag::CanReadText |
                            ItemFlag::CanWriteText | ItemFlag::Rotatable |
                            ItemFlag::ClientCharges);
  otb.maxTextLen = 64;
  otb.rotateTo = 231;
  otb.charges = 3;

  auto resolved = resolveSingleOtbDat(otb, makeDat(230));

  MapEditor::IO::XmlItemFragment xml;
  xml.server_id = 130;
  xml.is_unpassable = false;
  xml.is_pickupable = false;
  xml.is_alwaysontop = false;
  xml.can_read_text = false;
  xml.can_write_text = false;
  xml.maxTextLen = 0;
  xml.rotateTo = 0;
  xml.charges = 0;

  applyXmlAndNormalize(resolved, 0, xml);

  requireCheck(!resolved[0].hasFlag(ItemFlag::Unpassable),
               "XML should clear unpassable");
  requireCheck(!resolved[0].hasFlag(ItemFlag::Pickupable),
               "XML should clear pickupable");
  requireCheck(!resolved[0].hasFlag(ItemFlag::AlwaysOnBottom),
               "XML should clear always-on-bottom");
  requireCheck(!resolved[0].canReadText(), "XML should clear readable");
  requireCheck(!resolved[0].canWriteText(), "XML should clear writeable");
  requireCheck(!resolved[0].isRotatable(),
               "XML rotateTo=0 should clear rotatable");
  requireCheck(resolved[0].charges == 0,
               "XML charges=0 should clear resolved charges");
  requireCheck(resolved[0].hasFlag(ItemFlag::ClientCharges),
               "XML charges=0 should stay decoupled from OTB ClientCharges flag");
}

inline void testXmlClientIdRemapUsesNewDatVisuals() {
  using namespace MapEditor::Domain;
  const auto server = makeServer(140, 240);

  auto oldDat = makeDat(240);
  oldDat.dont_hide = true;
  oldDat.is_horizontal = true; // gameplay flag: must not leak in TfsOtb mode
  oldDat.sprite_ids = {1001};

  auto newDat = makeDat(241);
  newDat.width = 2;
  newDat.height = 2;
  newDat.is_translucent = true;
  newDat.is_vertical = true; // gameplay flag: must not leak in TfsOtb mode
  newDat.sprite_ids = {2001, 2002, 2003, 2004};

  auto initial = resolveSingleOtbDat(server, oldDat);
  requireCheck(initial[0].isDontHide() && !initial[0].hookEast(),
               "Initial DAT visual DontHide should apply without leaking HookEast in TfsOtb");

  MapEditor::IO::XmlItemFragment xml;
  xml.server_id = 140;
  xml.client_id = 241;

  auto remappedServer = server;
  remappedServer.client_id = xml.client_id.value();
  auto remapped = resolveSingleOtbDat(remappedServer, newDat);
  applyXmlAndNormalize(remapped, 0, xml);

  requireCheck(remapped[0].client_id == 241, "XML client id override failed");
  requireCheck(remapped[0].width == 2 && remapped[0].height == 2,
               "XML client id remap should use new DAT dimensions");
  requireCheck(remapped[0].sprite_ids.size() == 4 &&
                   remapped[0].sprite_ids[0] == 2001,
               "XML client id remap should use new DAT sprites");
  requireCheck(!remapped[0].isDontHide(),
               "Old DAT visual flag should not survive client id remap");
  requireCheck(remapped[0].hasFlag(ItemFlag::Translucent) && !remapped[0].hookSouth(),
               "New DAT visual flag should apply without leaking gameplay HookSouth in TfsOtb");
}

inline void testLockedDoorAnnotationBacksHelper() {
  using namespace MapEditor::Domain;
  auto resolved =
      resolveSingleOtbDat(makeServer(150, 250, ItemGroup::Door), makeDat(250));
  requireCheck(!resolved[0].isLocked(),
               "Door should not be locked before XML annotation");

  MapEditor::IO::XmlItemFragment xml;
  xml.server_id = 150;
  xml.editor_suffix = " (Locked)";

  applyXmlAndNormalize(resolved, 0, xml);
  requireCheck(resolved[0].isLocked(),
               "Locked door XML annotation should back isLocked");
}

inline void testHookFlagsFromOtb() {
  using namespace MapEditor::Domain;
  auto otbWall = makeServer(500, 600, ItemGroup::None,
                            ItemFlag::HookSouth | ItemFlag::HookEast);
  auto resolved = resolveSingleOtbDat(otbWall, makeDat(600));
  requireCheck(resolved.size() == 1, "Expected 1 resolved item");
  requireCheck(resolved[0].hookSouth(),
               "HookSouth flag from OTB should survive resolver");
  requireCheck(resolved[0].hookEast(),
               "HookEast flag from OTB should survive resolver");
}

inline void testHookFlagsFromDat() {
  auto dat = makeDat(600);
  dat.is_vertical = true;
  dat.is_horizontal = true;

  auto datOnly = resolveSingleDat(dat);
  requireCheck(datOnly.size() == 1, "Expected 1 resolved item");
  requireCheck(datOnly[0].hookSouth(),
               "HookSouth flag from DAT (is_vertical) should be set in DatOnly");
  requireCheck(datOnly[0].hookEast(),
               "HookEast flag from DAT (is_horizontal) should be set in DatOnly");

  auto otbDat = resolveSingleOtbDat(makeServer(500, 600), dat);
  requireCheck(!otbDat[0].hookSouth() && !otbDat[0].hookEast(),
               "DAT hook flags must NOT leak into TfsOtb items");
}

inline void testHangableFlagFromDat() {
  auto dat = makeDat(800);
  dat.is_hangable = true;

  auto datOnly = resolveSingleDat(dat);
  requireCheck(datOnly.size() == 1 && datOnly[0].isHangable(),
               "IsHangable flag from DAT should be set in DatOnly");

  auto otbDat = resolveSingleOtbDat(makeServer(700, 800), dat);
  requireCheck(!otbDat[0].isHangable(),
               "DAT IsHangable flag must NOT leak into TfsOtb items");
}

inline void testWriteableGroupSurvivesResolver() {
  using namespace MapEditor::Domain;
  auto resolved = resolveSingleOtbDat(
      makeServer(900, 901, ItemGroup::Writeable), makeDat(901));
  requireCheck(resolved.size() == 1, "Expected 1 resolved item");
  requireCheck(resolved[0].isWriteable(),
               "OTB writeable group should remain writeable");
}

inline void testDatWritableSetsTextFlags() {
  auto dat = makeDat(911);
  dat.is_writable = true;
  dat.max_text_length = 128;

  auto datOnly = resolveSingleDat(dat);
  requireCheck(datOnly.size() == 1, "Expected 1 resolved item");
  requireCheck(datOnly[0].canReadText(),
               "DAT writable item should be readable in DatOnly");
  requireCheck(datOnly[0].canWriteText(),
               "DAT writable item should be writeable in DatOnly");
  requireCheck(datOnly[0].isWriteable(),
               "DAT writable item should pass isWriteable in DatOnly");
  requireCheck(datOnly[0].maxTextLen == 128,
               "DAT writable max text length should be preserved in DatOnly");

  auto otbDat = resolveSingleOtbDat(makeServer(910, 911), dat);
  requireCheck(!otbDat[0].canReadText() && !otbDat[0].canWriteText() &&
                   otbDat[0].maxTextLen == 0,
               "DAT writable flags must NOT leak into TfsOtb items");
}

inline void testCorpseAndClothSlotResolution() {
  using namespace MapEditor::Domain;
  using namespace MapEditor::IO;

  // 1) Protobuf corpse / playerCorpse -> DatItemFragment::is_corpse -> ItemFlag::Corpse
  auto makePbObj = [](uint32_t id, ProtobufAppearanceFlags flags) {
    ProtobufAppearance app;
    app.id = id;
    ProtobufFrameGroup fg;
    fg.fixedFrameGroup = PbFixedFrameGroup::ObjectInitial;
    ProtobufSpriteInfo si;
    si.spriteIds = {1u};
    fg.spriteInfo = std::move(si);
    app.frameGroups.push_back(std::move(fg));
    app.flags = std::move(flags);
    return app;
  };
  ProtobufAppearancesDocument doc;
  { ProtobufAppearanceFlags f; f.corpse = true; doc.objects.push_back(makePbObj(200u, f)); }
  { ProtobufAppearanceFlags f; f.playerCorpse = true; doc.objects.push_back(makePbObj(201u, f)); }
  { ProtobufAppearanceFlags f; f.clothes = ProtobufClothes{.slot = 4u}; doc.objects.push_back(makePbObj(202u, f)); }
  { ProtobufAppearanceFlags f; f.clothes = ProtobufClothes{.slot = 0u}; doc.objects.push_back(makePbObj(203u, f)); }
  { ProtobufAppearanceFlags f; doc.objects.push_back(makePbObj(204u, f)); }

  const auto conv = ProtobufToDatConverter::convert(doc);
  requireCheck(conv.success && conv.items.size() == 5u, "Protobuf corpse/cloth conversion failed");
  const auto pbResolved = MapEditor::Services::ItemDefinitionResolver::resolve(
      ItemDataSource::Protobuf, {}, conv);
  requireCheck(pbResolved[0].isCorpse(), "Protobuf corpse must set ItemFlag::Corpse");
  requireCheck(pbResolved[1].isCorpse(), "Protobuf playerCorpse must set ItemFlag::Corpse");
  requireCheck(!pbResolved[2].isCorpse() && pbResolved[2].slot_position == SlotPosition::Armor,
               "Protobuf clothes slot 4 must map to SlotPosition::Armor");
  requireCheck(pbResolved[3].slot_position == SlotPosition::TwoHand,
               "Protobuf clothes slot 0 must map to SlotPosition::TwoHand");
  requireCheck(pbResolved[4].slot_position == SlotPosition::None,
               "Non-cloth Protobuf item must keep SlotPosition::None");

  // 2) XML corpseType (non-empty & != "none") and multi-slotType bitwise OR
  TestHarness::ScopedTempDir tmp("tme_corpse_slot_xml");
  const auto xmlPath = tmp.path / "items.xml";
  {
    std::ofstream out(xmlPath, std::ios::binary | std::ios::trunc);
    out << "<items>"
        << "  <item id=\"300\" name=\"dead rat\"><attribute key=\"corpseType\" value=\"blood\" /></item>"
        << "  <item id=\"301\" name=\"not corpse\"><attribute key=\"corpseType\" value=\"NONE\" /></item>"
        << "  <item id=\"302\" name=\"multi slot\">"
        << "    <attribute key=\"slotType\" value=\"hand\" />"
        << "    <attribute key=\"slotType\" value=\"two-handed\" />"
        << "  </item>"
        << "</items>";
  }
  const auto xmlRes = ItemXmlReader::load(xmlPath);
  requireCheck(xmlRes.success && xmlRes.items.size() == 3u, "XML corpseType/slotType parse failed");
  requireCheck(xmlRes.items[0].is_corpse == std::optional<bool>(true),
               "XML corpseType=blood must set is_corpse=true");
  requireCheck(!xmlRes.items[1].is_corpse.has_value(),
               "XML corpseType=NONE must not set is_corpse");
  requireCheck(xmlRes.items[2].slot_position ==
                   std::optional<SlotPosition>(SlotPosition::Hand | SlotPosition::TwoHand),
               "XML multiple slotType attributes must bitwise OR");

  auto res300 = resolveSingleOtbDat(makeServer(300u, 300u), makeDat(300u));
  applyXmlAndNormalize(res300, 0, xmlRes.items[0]);
  requireCheck(res300[0].isCorpse(), "Resolved XML corpse item must have isCorpse()");
}

inline void runAll() {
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
  testCorpseAndClothSlotResolution();
}

} // namespace ItemResolverPrecedenceTests
