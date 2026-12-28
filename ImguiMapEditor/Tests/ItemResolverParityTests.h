#pragma once

#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/ItemType.h"
#include "IO/Flags/CanonicalFlags.h"
#include "IO/ItemXmlReader.h"
#include "IO/Loader/SourceFragments.h"
#include "IO/OtbReader.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include "IO/Readers/DatReaderFactory.h"
#include "Services/ClientDataService.h"
#include "Services/ItemDefinitionResolver.h"
#include "Tests/ItemResolverPrecedenceFixtures.h"
#include "Tests/TestTempDir.h"
#include "Tests/XmlClientDataFixture.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace ItemResolverParityTests {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using ItemResolverPrecedenceTests::applyXmlAndNormalize;
using ItemResolverPrecedenceTests::makeDat;
using ItemResolverPrecedenceTests::makeServer;
using ItemResolverPrecedenceTests::requireCheck;
using ItemResolverPrecedenceTests::resolveSingleOtbDat;

inline IO::ProtobufAppearance makePbObj(uint32_t id,
                                        IO::ProtobufAppearanceFlags flags,
                                        std::optional<IO::ProtobufSpriteAnimation> anim = std::nullopt) {
  IO::ProtobufAppearance app;
  app.id = id;
  IO::ProtobufFrameGroup fg;
  fg.fixedFrameGroup = IO::PbFixedFrameGroup::ObjectInitial;
  IO::ProtobufSpriteInfo si;
  si.spriteIds = {1u, 2u};
  si.animation = std::move(anim);
  fg.spriteInfo = std::move(si);
  app.frameGroups.push_back(std::move(fg));
  app.flags = std::move(flags);
  return app;
}

inline void testP012TfsOtbIsolatesAllGameplayFlagsFromDat() {
  auto otb = makeServer(1000u, 2000u, ItemGroup::None, ItemFlag::None);
  otb.top_order = 0;

  auto dat = makeDat(2000u);
  dat.sprite_ids = {42u, 43u};
  dat.width = 2;
  dat.height = 2;
  dat.offset_x = -8;
  dat.offset_y = 6;
  dat.elevation = 8;
  dat.dont_hide = true;
  dat.is_translucent = true;
  dat.is_lying_object = true;
  dat.no_move_animation = true;
  dat.top_effect = true;
  dat.lens_help = 1112;

  // Every gameplay/wire DAT flag set true: NONE may leak into TfsOtb
  dat.is_stackable = true;
  dat.is_ground_border = true;
  dat.is_on_bottom = true;
  dat.is_on_top = true;
  dat.has_charges = true;
  dat.is_unpassable = true;
  dat.blocks_missiles = true;
  dat.blocks_pathfinder = true;
  dat.is_pickupable = true;
  dat.is_useable = true;
  dat.usable = true;
  dat.is_writable = true;
  dat.writable_once = true;
  dat.max_text_length = 256;
  dat.is_hangable = true;
  dat.is_horizontal = true;
  dat.is_vertical = true;
  dat.is_rotatable = true;
  dat.has_elevation = true;
  dat.ignore_look = true;
  dat.full_ground = true;
  dat.force_use = true;
  dat.floor_change = true;
  dat.decays = true;

  auto resolved = resolveSingleOtbDat(otb, dat);
  requireCheck(resolved.size() == 1u, "P0-12: expected 1 item");
  const auto &item = resolved[0];

  requireCheck(!item.isStackable() && !item.isOnBottom() && !item.isOnTop() &&
                   item.alwaysOnTopOrder() == 0,
               "P0-12: DAT stackable/top-order flags must never leak into TfsOtb");
  requireCheck(!item.hasFlag(ItemFlag::ClientCharges) && !item.isBlocking() &&
                   !item.blocksProjectile() && !item.hasFlag(ItemFlag::BlockPathfinder) &&
                   !item.isPickupable() && !item.hasFlag(ItemFlag::Useable),
               "P0-12: DAT gameplay collision/charges/pickup flags must never leak into TfsOtb");
  requireCheck(!item.canReadText() && !item.canWriteText() && !item.isWriteOnce() &&
                   item.maxTextLen == 0 && !item.isHangable() && !item.hookEast() &&
                   !item.hookSouth() && !item.hasFlag(ItemFlag::Rotatable),
               "P0-12: DAT text/hang/hook/rotate flags must never leak into TfsOtb");
  requireCheck(!item.hasElevation() && !item.hasFlag(ItemFlag::IgnoreLook) &&
                   !item.hasFlag(ItemFlag::FullTile) && !item.hasFlag(ItemFlag::ForceUse) &&
                   !item.floor_change && !item.hasFlag(ItemFlag::FloorChange) && !item.decays(),
               "P0-12: DAT HasElevation/IgnoreLook/FullTile/ForceUse/FloorChange/Decays must never leak into TfsOtb");

  // Visual-only DAT properties MUST still apply
  requireCheck(item.sprite_ids == std::vector<uint32_t>({42u, 43u}) &&
                   item.width == 2 && item.height == 2 &&
                   item.draw_offset_x == -8 && item.draw_offset_y == 6 &&
                   item.elevation == 8,
               "P0-12: DAT visuals (sprites/dims/offset/pixel elevation) must apply in TfsOtb");
  requireCheck(item.isDontHide() && item.hasFlag(ItemFlag::Translucent) &&
                   item.isLyingObject() && item.hasFlag(ItemFlag::NoMoveAnimation) &&
                   item.hasFlag(ItemFlag::TopEffect) && item.hasFlag(ItemFlag::LensHelp),
               "P0-12: visual-only DAT flags must apply in TfsOtb");
}

inline void testP130DatLightPrecedenceAndOtbFallback() {
  // 1) DAT light wins over OTB light while preserving OTB light in otb_light_*
  auto otb1 = makeServer(1100u, 2100u);
  otb1.light_level = 5;
  otb1.light_color = 200;
  auto dat1 = makeDat(2100u);
  dat1.has_light = true;
  dat1.light_level = 7;
  dat1.light_color = 215;

  // 2) DAT has no light -> fallback to OTB light
  auto otb2 = makeServer(1101u, 2101u);
  otb2.light_level = 4;
  otb2.light_color = 180;
  auto dat2 = makeDat(2101u);
  dat2.has_light = false;

  // 3) No DAT fragment at all -> fallback to OTB light
  auto otb3 = makeServer(1102u, 9999u);
  otb3.light_level = 3;
  otb3.light_color = 150;

  IO::DatResult datRes;
  datRes.items = {dat1, dat2};
  const auto res = ItemDefinitionResolver::resolve(
      ItemDefPrecedence::TfsOtb, {otb1, otb2, otb3}, datRes);
  requireCheck(res.size() == 3u, "P1-30: expected 3 items");
  requireCheck(res[0].light_level == 7 && res[0].light_color == 215 &&
                   res[0].otb_light_level == 5 && res[0].otb_light_color == 200,
               "P1-30: DAT visual light must win over OTB light while preserving otb_light_*");
  requireCheck(res[1].light_level == 4 && res[1].light_color == 180 &&
                   res[1].otb_light_level == 4 && res[1].otb_light_color == 180,
               "P1-30: OTB light must serve as fallback when DAT has no light");
  requireCheck(res[2].light_level == 3 && res[2].light_color == 150 &&
                   res[2].otb_light_level == 3 && res[2].otb_light_color == 150,
               "P1-30: OTB light must serve as fallback when DAT fragment is missing");
}

inline void testP016P118P125P205ProtobufParity() {
  IO::ProtobufAppearancesDocument doc;

  // 100: P0-16 tradeAsObjectId -> wareId + P1-18 height{elevation=0} -> HasElevation with 0 px
  {
    IO::ProtobufAppearanceFlags f;
    f.market = IO::ProtobufMarketData{.tradeAsObjectId = 3079u, .name = "boots of haste"};
    f.height = IO::ProtobufHeight{.elevation = 0u};
    doc.objects.push_back(makePbObj(100u, f));
  }
  // 101: P1-25 wrapkit + dualWielding + proficiency + clothes.slot=11 (StoreInbox)
  {
    IO::ProtobufAppearanceFlags f;
    f.decoItemKit = true;
    f.dualWielding = true;
    f.proficiency = IO::ProtobufProficiency{.proficiencyId = 42u};
    f.clothes = IO::ProtobufClothes{.slot = 11u};
    doc.objects.push_back(makePbObj(101u, f));
  }
  // 102: P1-25 clothes.slot=12 (Purse)
  {
    IO::ProtobufAppearanceFlags f;
    f.clothes = IO::ProtobufClothes{.slot = 12u};
    doc.objects.push_back(makePbObj(102u, f));
  }
  // 103: P2-05 tie-breaks: container > bank + top > bottom (no clip)
  {
    IO::ProtobufAppearanceFlags f;
    f.container = true;
    f.bank = IO::ProtobufBank{.waypoints = 100u};
    f.top = true;
    f.bottom = true;
    IO::ProtobufSpriteAnimation anim;
    anim.loopType = IO::PbAnimationLoopType::Counted;
    anim.loopCount = 0u; // must be distinct from Infinite (0)
    anim.defaultStartPhase = 200u; // must not be clamped to 127
    anim.spritePhases = {{100u, 100u}, {100u, 100u}};
    doc.objects.push_back(makePbObj(103u, f, anim));
  }
  // 104: P2-05 tie-breaks: clip > top > bottom + Infinite loop + randomStartPhase -> 255
  {
    IO::ProtobufAppearanceFlags f;
    f.clip = true;
    f.top = true;
    f.bottom = true;
    f.liquidcontainer = true;
    f.liquidpool = true;
    IO::ProtobufSpriteAnimation anim;
    anim.loopType = IO::PbAnimationLoopType::Infinite;
    anim.loopCount = 9u; // Infinite must ignore stale loopCount
    anim.randomStartPhase = true;
    anim.defaultStartPhase = 3u;
    anim.spritePhases = {{100u, 100u}, {100u, 100u}};
    doc.objects.push_back(makePbObj(104u, f, anim));
  }

  // 105: P2-05 tie-breaks: bank > liquidcontainer > liquidpool + bottom only
  {
    IO::ProtobufAppearanceFlags f;
    f.bank = IO::ProtobufBank{.waypoints = 130u};
    f.liquidcontainer = true;
    f.liquidpool = true;
    f.bottom = true;
    doc.objects.push_back(makePbObj(105u, f));
  }

  const auto conv = IO::ProtobufToDatConverter::convert(doc);
  requireCheck(conv.success && conv.items.size() == 6u, "Protobuf conversion failed");
  requireCheck(conv.items[3].is_container && !conv.items[3].is_ground &&
                   !conv.items[3].is_fluid_container && !conv.items[3].is_fluid &&
                   conv.items[3].ground_speed == 100u && conv.items[3].is_on_top &&
                   !conv.items[3].is_ground_border && !conv.items[3].is_on_bottom,
               "ProtobufToDatConverter must enforce container > bank and top > bottom");
  requireCheck(!conv.items[4].is_container && !conv.items[4].is_ground &&
                   conv.items[4].is_fluid_container && !conv.items[4].is_fluid &&
                   conv.items[4].is_ground_border && conv.items[4].is_on_bottom &&
                   !conv.items[4].is_on_top,
               "ProtobufToDatConverter must enforce liquidcontainer > liquidpool and clip > top > bottom");
  requireCheck(!conv.items[5].is_container && conv.items[5].is_ground &&
                   !conv.items[5].is_fluid_container && !conv.items[5].is_fluid &&
                   conv.items[5].ground_speed == 130u &&
                   !conv.items[5].is_ground_border && !conv.items[5].is_on_top &&
                   conv.items[5].is_on_bottom,
               "ProtobufToDatConverter must enforce bank > liquidcontainer > liquidpool and bottom");
  requireCheck(conv.items[3].loop_count == 1 && conv.items[3].start_frame == 200u,
               "P2-05: Counted(loopCount=0) must be >= 1 and defaultStartPhase must not clamp to 127");
  requireCheck(conv.items[4].loop_count == 0 && conv.items[4].start_frame == 255u,
               "P2-05: Infinite must yield loop_count==0 and randomStartPhase must yield 255");

  const auto res = ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {}, conv);
  requireCheck(res[0].wareId == 3079u, "P0-16: Protobuf trade_as must populate wareId");
  requireCheck(res[0].hasElevation() && res[0].elevation == 0u && res[0].elevationPixels() == 0u,
               "P1-18: height{elevation=0} must set HasElevation with 0 elevationPixels");
  requireCheck(res[1].isWrapKit() && res[1].isDualWielding() &&
                   res[1].proficiency_id == 42u &&
                   res[1].slot_position == SlotPosition::StoreInbox,
               "P1-25: wrapkit, dual_wielding, proficiency_id, and StoreInbox slot mismatch");
  requireCheck(res[2].slot_position == SlotPosition::Purse,
               "P1-25: clothes.slot 12 must map to SlotPosition::Purse");
  requireCheck(res[3].group == ItemGroup::Container && res[3].isContainer() &&
                   res[3].speed == 100u &&
                   res[3].alwaysOnTopOrder() == 3 && res[3].isOnTop() && !res[3].isOnBottom(),
               "P2-05: container > bank (with bank speed preserved) and top (3) > bottom (2) mismatch");
  requireCheck(res[4].group == ItemGroup::Fluid &&
                   res[4].alwaysOnTopOrder() == 1 && res[4].isOnBottom() && !res[4].isOnTop(),
               "P2-05: liquidcontainer > liquidpool and clip (1) > top (3) tie-breaks mismatch");
  requireCheck(res[5].group == ItemGroup::Ground && res[5].speed == 130u &&
                   res[5].alwaysOnTopOrder() == 2 && res[5].isOnBottom() && !res[5].isOnTop(),
               "P2-05: bank > liquidcontainer > liquidpool and bottom (2) mismatch");

  // Also verify P1-18 OTB FLAG_HAS_HEIGHT preserved with 0 px DAT elevation
  auto otbZeroElev = makeServer(1200u, 2200u, ItemGroup::None, ItemFlag::HasElevation);
  auto datZeroElev = makeDat(2200u);
  datZeroElev.elevation = 0;
  auto otbRes = resolveSingleOtbDat(otbZeroElev, datZeroElev);
  requireCheck(otbRes[0].hasElevation() && otbRes[0].elevationPixels() == 0u,
               "P1-18: OTB FLAG_HAS_HEIGHT must survive independently of 0 px DAT elevation");
}

inline void testXmlParityP013P120ToP124P128P217() {
  TestHarness::ScopedTempDir tmp("tme_w2c_xml_parity");
  const auto xmlPath = tmp.path / "items.xml";
  {
    std::ofstream out(xmlPath, std::ios::binary | std::ios::trunc);
    out << "<items>\n"
        << "  <item id=\"100\" name=\"reward box\">\n"
        << "    <attribute key=\"moveable\" value=\"0\" />\n"
        << "    <attribute key=\"type\" value=\"rewardchest\" />\n"
        << "    <attribute key=\"allowpickupable\" value=\"1\" />\n"
        << "    <attribute key=\"allowdistread\" value=\"4\" />\n"
        << "  </item>\n"
        << "  <item id=\"101\" name=\"fur boots\">\n"
        << "    <attribute key=\"movable\" value=\"true\" />\n"
        << "    <attribute key=\"speed\" value=\"-12\" />\n"
        << "    <attribute key=\"transformDeEquipTo\" value=\"3091\" />\n"
        << "    <attribute key=\"blockpathfind\" value=\"1\" />\n"
        << "  </item>\n"
        << "  <item id=\"102\" name=\"xmas card\">\n"
        << "    <attribute key=\"writeable\" value=\"1\" />\n"
        << "    <attribute key=\"maxtextlen\" value=\"0\" />\n"
        << "    <attribute key=\"writeonceitemid\" value=\"6389\" />\n"
        << "  </item>\n"
        << "  <item id=\"103\" name=\"locked scroll\">\n"
        << "    <attribute key=\"writeable\" value=\"0\" />\n"
        << "  </item>\n"
        << "  <item id=\"104\" name=\"campfire\">\n"
        << "    <attribute key=\"field\" value=\"fire\" />\n"
        << "  </item>\n"
        << "  <item id=\"105\" name=\"parcel\">\n"
        << "    <attribute key=\"type\" value=\"container\" />\n"
        << "    <attribute key=\"wrapcontainer\" value=\"1\" />\n"
        << "    <attribute key=\"unwrapableto\" value=\"23398\" />\n"
        << "  </item>\n"
        << "  <item id=\"106\" name=\"dual claws\">\n"
        << "    <attribute key=\"weaponType\" value=\"fist\" />\n"
        << "    <attribute key=\"slotType\" value=\"dualwielding\" />\n"
        << "    <attribute key=\"wrapableto\" value=\"6115\" />\n"
        << "  </item>\n"
        << "  <item id=\"107\" name=\"tome\">\n"
        << "    <attribute key=\"weaponType\" value=\"spellbook\" />\n"
        << "    <attribute key=\"fluidcontainer\" value=\"1\" />\n"
        << "    <attribute key=\"fluidsource\" value=\"Water\" />\n"
        << "  </item>\n"
        << "  <item id=\"108\" name=\"throwing star\">\n"
        << "    <attribute key=\"weaponType\" value=\"missile\" />\n"
        << "    <attribute key=\"type\" value=\"carpet\" />\n"
        << "    <attribute key=\"allowdistread\" value=\"no\" />\n"
        << "  </item>\n"
        << "  <item id=\"109\" name=\"ladder\"><attribute key=\"type\" value=\"ladder\" /></item>\n"
        << "  <item id=\"110\" name=\"dummy\"><attribute key=\"type\" value=\"dummy\" /></item>\n"
        << "  <item id=\"111\" name=\"shield pot\"><attribute key=\"type\" value=\"magicshieldpotion\" /></item>\n"
        << "  <item fromid=\"510\" toid=\"500\" name=\"inverted noop\" />\n"
        << "</items>\n";
  }

  const auto xmlRes = IO::ItemXmlReader::load(xmlPath);
  requireCheck(xmlRes.success && xmlRes.items.size() == 12u,
               "XML parity fixture count mismatch (inverted range must be no-op)");
  requireCheck(xmlRes.warnings.size() == 1u,
               "P1-20/P2-17: only inverted fromid>toid should warn (negative speed must not warn)");

  // 100: moveable=0, rewardchest->Container, allowpickupable=1 (TFS OTB: surface-only, NOT Pickupable), allowdistread="4"->true
  auto otb100 = makeServer(100u, 100u, ItemGroup::None, ItemFlag::Moveable);
  auto r100 = resolveSingleOtbDat(otb100, makeDat(100u));
  applyXmlAndNormalize(r100, 0, xmlRes.items[0]);
  requireCheck(!r100[0].isMoveable() && r100[0].isContainer() &&
                   r100[0].isRewardChest() &&
                   r100[0].allowPickupable() && !r100[0].isPickupable() &&
                   r100[0].allowDistRead() &&
                   xmlRes.items[0].special_item_type == IO::XmlSpecialItemType::RewardChest,
               "P0-13/P2-03/P1-24/P2-17 checks failed on item 100");
  // P2-03: TFS OTB allowpickupable="0" leaves base OTB Pickupable intact;
  // Canary Protobuf (allow_pickupable_aliases_pickupable=true) aliases both 1 and 0 onto Pickupable.
  auto otb100Clear = makeServer(100u, 100u, ItemGroup::None, ItemFlag::Pickupable);
  auto r100Clear = resolveSingleOtbDat(otb100Clear, makeDat(100u));
  IO::XmlItemFragment clearPickupFrag;
  clearPickupFrag.server_id = 100u;
  clearPickupFrag.allow_pickupable = false;
  applyXmlAndNormalize(r100Clear, 0, clearPickupFrag);
  requireCheck(!r100Clear[0].allowPickupable() && r100Clear[0].isPickupable(),
               "P2-03: TFS OTB allowpickupable=0 must not clear OTB Pickupable");
  auto pb100 = ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {}, IO::DatResult{.items = {makeDat(100u)}});
  ItemDefinitionResolver::mergeXmlOverride(pb100[0], xmlRes.items[0], /*allow_pickupable_aliases_pickupable=*/true);
  requireCheck(pb100[0].allowPickupable() && pb100[0].isPickupable(),
               "P2-03: Canary Protobuf allowpickupable=1 must set Pickupable");
  ItemDefinitionResolver::mergeXmlOverride(pb100[0], clearPickupFrag, /*allow_pickupable_aliases_pickupable=*/true);
  requireCheck(!pb100[0].allowPickupable() && !pb100[0].isPickupable(),
               "P2-03: Canary Protobuf allowpickupable=0 must clear Pickupable");

  // 101: movable=true, speed=-12 -> speed_bonus=-12 (ground speed preserved), transformDeEquipTo, blockpathfind
  auto otb101 = makeServer(101u, 101u, ItemGroup::Ground);
  otb101.speed = 150;
  auto r101 = resolveSingleOtbDat(otb101, makeDat(101u));
  applyXmlAndNormalize(r101, 0, xmlRes.items[1]);
  requireCheck(r101[0].isMoveable() && r101[0].speed == 150u && r101[0].speed_bonus == -12 &&
                   r101[0].transform_de_equip_to == 3091u &&
                   r101[0].hasFlag(ItemFlag::BlockPathfinder),
               "P0-13/P1-20/P1-24/P1-28 checks failed on item 101");

  // 102: writeable=1 + maxtextlen=0 -> BOTH CanWriteText & CanReadText remain true
  auto r102 = resolveSingleOtbDat(makeServer(102u, 102u), makeDat(102u));
  applyXmlAndNormalize(r102, 0, xmlRes.items[2]);
  requireCheck(r102[0].canWriteText() && r102[0].canReadText() && r102[0].maxTextLen == 0u &&
                   r102[0].write_once_item_id == 6389u &&
                   xmlRes.items[2].write_once_item_id == std::optional<uint16_t>(6389u),
               "P1-22/P1-24: writeable=1 + maxtextlen=0 must keep CanReadText true and map write_once_item_id");

  // 103: writeable=0 clears BOTH CanWriteText & CanReadText even if OTB had maxTextLen=64
  auto otb103 = makeServer(103u, 103u, ItemGroup::Writeable, ItemFlag::CanReadText);
  otb103.maxTextLen = 64;
  auto r103 = resolveSingleOtbDat(otb103, makeDat(103u));
  applyXmlAndNormalize(r103, 0, xmlRes.items[3]);
  requireCheck(!r103[0].canWriteText() && !r103[0].canReadText(),
               "P1-22: writeable=0 must clear both CanWriteText and CanReadText");

  // 104: field="fire" -> MagicField group & type
  auto r104 = resolveSingleOtbDat(makeServer(104u, 104u), makeDat(104u));
  applyXmlAndNormalize(r104, 0, xmlRes.items[4]);
  requireCheck(r104[0].group == ItemGroup::MagicField && r104[0].isMagicField(),
               "P1-23: field attribute must set MagicField group and item_type");

  // 105: type="container" -> ItemGroup::Container + wrapcontainer + unwrapableto
  auto r105 = resolveSingleOtbDat(makeServer(105u, 105u), makeDat(105u));
  applyXmlAndNormalize(r105, 0, xmlRes.items[5]);
  requireCheck(r105[0].group == ItemGroup::Container && r105[0].isContainer() &&
                   r105[0].hasFlag(ItemFlag::Wrappable) && r105[0].hasFlag(ItemFlag::Unwrappable),
               "P1-24: type=container/wrapcontainer/unwrapableto failed");

  // 106..111: weaponType fist/spellbook/missile, slotType dualwielding, fluidcontainer, special types
  auto r106 = resolveSingleOtbDat(makeServer(106u, 106u), makeDat(106u));
  applyXmlAndNormalize(r106, 0, xmlRes.items[6]);
  requireCheck(r106[0].weapon_type == WeaponType::Fist &&
                   r106[0].hasSlotPosition(SlotPosition::TwoHand) &&
                   r106[0].isDualWielding() && r106[0].hasFlag(ItemFlag::Wrappable),
               "P1-24: fist/dualwielding/wrapableto failed");

  auto r107 = resolveSingleOtbDat(makeServer(107u, 107u), makeDat(107u));
  applyXmlAndNormalize(r107, 0, xmlRes.items[7]);
  requireCheck(r107[0].weapon_type == WeaponType::Shield && r107[0].isFluidContainer() &&
                   r107[0].hasFluidSource() && r107[0].fluid_source == "water" &&
                   xmlRes.items[7].fluid_source == std::optional<std::string>("water"),
               "P1-24: spellbook/fluidcontainer/fluidsource failed");

  auto r108 = resolveSingleOtbDat(makeServer(108u, 108u), makeDat(108u));
  applyXmlAndNormalize(r108, 0, xmlRes.items[8]);
  requireCheck(r108[0].weapon_type == WeaponType::Distance && !r108[0].allowDistRead() &&
                   r108[0].isCarpet() &&
                   xmlRes.items[8].special_item_type == IO::XmlSpecialItemType::Carpet,
               "P1-24/P2-17: missile/carpet/allowdistread=no failed");

  auto r109 = resolveSingleOtbDat(makeServer(109u, 109u), makeDat(109u));
  applyXmlAndNormalize(r109, 0, xmlRes.items[9]);
  auto r110 = resolveSingleOtbDat(makeServer(110u, 110u), makeDat(110u));
  applyXmlAndNormalize(r110, 0, xmlRes.items[10]);
  auto r111 = resolveSingleOtbDat(makeServer(111u, 111u), makeDat(111u));
  applyXmlAndNormalize(r111, 0, xmlRes.items[11]);
  requireCheck(r109[0].isLadder() && r110[0].isDummy() && r111[0].isMagicShieldPotion(),
               "ItemXmlOverrideApplier must map ladder/dummy/magicshieldpotion onto Domain::ItemType");
}

inline void testP007FluidDetectionAndP126DatOnlyClientIdRemap() {
  TestHarness::ScopedTempDir tmp("tme_w2c_fluid_and_remap");
  Domain::ClientVersion cv;
  std::filesystem::path otbPath;
  TestHarness::writeSyntheticClientDataFiles(
      tmp.path / "client",
      {{.server_id = 100u, .client_id = 100u, .group = 6u},
       {.server_id = 101u, .client_id = 101u, .group = 14u}},
      {{.minimap_color = 10u, .sprite_id = 1u},
       {.minimap_color = 77u, .sprite_id = 99u}},
      cv, otbPath);

  // P0-15 / P1-19: OtbReader + ClientDataService group 6 (Charges) & group 14 (Deprecated)
  ClientDataService otbCd;
  requireCheck(otbCd.load(tmp.path / "client", otbPath, cv, ItemDataSource::OTB, nullptr, true).success,
               "OTB load failed");
  const auto *itemCharges = otbCd.getItemTypeByServerId(100u);
  const auto *itemDeprecated = otbCd.getItemTypeByServerId(101u);
  requireCheck(itemCharges && itemCharges->group == ItemGroup::Charges && itemCharges->hasCharges(),
               "P1-19: OTB group 6 must resolve as ItemGroup::Charges with hasCharges()");
  requireCheck(itemDeprecated && itemDeprecated->isDeprecated(),
               "P0-15: OTB group 14 must resolve as ItemGroup::Deprecated");
  requireCheck(!otbCd.getDetectedFluidMapping().has_value(),
               "P0-07: fluid mapping must start unset before loading items.xml");

  // P0-07: TFS, Canary, and SRV fluid mapping detection from items.xml id 1..99
  const auto tfsXml = tmp.path / "tfs_items.xml";
  {
    std::ofstream out(tfsXml, std::ios::binary | std::ios::trunc);
    out << "<items>"
        << "<item id=\"1\" name=\"water\"/>"
        << "<item id=\"2\" name=\"blood\"/>"
        << "<item id=\"4\" name=\"slime\"/>"
        << "<item id=\"15\" name=\"wine\"/>"
        << "<item id=\"19\" name=\"mud\"/>"
        << "<item id=\"100\" name=\"rune\"/>"
        << "</items>";
  }
  requireCheck(otbCd.loadItemData(tfsXml), "TFS items.xml load failed");
  requireCheck(otbCd.getDetectedFluidMapping() == std::optional<FluidMapping>(FluidMapping::Tfs),
               "P0-07: TFS fluid XML must detect FluidMapping::Tfs");

  const auto canaryXml = tmp.path / "canary_items.xml";
  {
    std::ofstream out(canaryXml, std::ios::binary | std::ios::trunc);
    out << "<items>"
        << "<item id=\"1\" name=\"water\"/>"
        << "<item id=\"2\" name=\"wine\"/>"
        << "<item id=\"5\" name=\"blood\"/>"
        << "<item id=\"13\" name=\"rum\"/>"
        << "<item id=\"19\" name=\"candyfluid\"/>"
        << "<item id=\"20\" name=\"chocolate\"/>"
        << "<item id=\"100\" clientid=\"101\" name=\"remapped_dat\"/>"
        << "</items>";
  }
  // P1-07: OTB client refuses silent switch to FluidMapping::Canary, preserving FluidMapping::Tfs
  requireCheck(otbCd.loadItemData(canaryXml), "Canary items.xml load failed");
  requireCheck(otbCd.getDetectedFluidMapping() == std::optional<FluidMapping>(FluidMapping::Tfs),
               "P1-07: OTB client must refuse switching to FluidMapping::Canary");

  const auto srvXml = tmp.path / "srv_items.xml";
  {
    std::ofstream out(srvXml, std::ios::binary | std::ios::trunc);
    out << "<items>"
        << "<item id=\"1\" name=\"water\"/>"
        << "<item id=\"2\" name=\"wine\"/>"
        << "<item id=\"4\" name=\"mud\"/>"
        << "<item id=\"5\" name=\"blood\"/>"
        << "<item id=\"12\" name=\"lemonade\"/>"
        << "</items>";
  }
  requireCheck(otbCd.loadItemData(srvXml), "SRV items.xml load failed");
  requireCheck(otbCd.getDetectedFluidMapping() == std::optional<FluidMapping>(FluidMapping::Srv),
               "P0-07: SRV fluid XML must detect FluidMapping::Srv");
  otbCd.clear();
  requireCheck(!otbCd.getDetectedFluidMapping().has_value(),
               "P0-07: clear() must reset detected fluid mapping");

  // P1-26: DAT-only mode XML clientid remap re-applies visuals from new client_id
  ClientDataService datCd;
  requireCheck(datCd.load(tmp.path / "client", {}, cv, ItemDataSource::DAT, nullptr, true).success,
               "DAT-only load failed");
  const auto *beforeRemap = datCd.getItemTypeByServerId(100u);
  requireCheck(beforeRemap && beforeRemap->client_id == 100u &&
                   beforeRemap->minimap_color == 10u &&
                   beforeRemap->sprite_ids == std::vector<uint32_t>{1u},
               "P1-26: DAT-only initial visuals mismatch");
  requireCheck(datCd.loadItemData(canaryXml), "DAT-only items.xml load failed");
  const auto *afterRemap = datCd.getItemTypeByServerId(100u);
  requireCheck(afterRemap && afterRemap->client_id == 101u &&
                   afterRemap->minimap_color == 77u &&
                   afterRemap->sprite_ids == std::vector<uint32_t>{99u},
               "P1-26: XML clientid override in DAT mode must re-apply visuals from new client_id");

  // P1-26: Protobuf mode XML clientid remap re-applies visuals from new client_id
  const auto pbAssets = tmp.path / "pb_client" / "assets";
  std::filesystem::create_directories(pbAssets);
  {
    std::ofstream catOut(pbAssets / "catalog-content.json", std::ios::binary | std::ios::trunc);
    catOut << R"([{"type":"appearances","file":"appearances.dat"}])";
  }
  {
    auto encVarint = [](std::vector<uint8_t> &b, uint32_t v) {
      while (v >= 0x80u) {
        b.push_back(static_cast<uint8_t>((v & 0x7Fu) | 0x80u));
        v >>= 7u;
      }
      b.push_back(static_cast<uint8_t>(v));
    };
    auto tagVarint = [&](std::vector<uint8_t> &b, uint32_t field, uint32_t v) {
      encVarint(b, (field << 3u) | 0u);
      encVarint(b, v);
    };
    auto tagBytes = [&](std::vector<uint8_t> &b, uint32_t field, const std::vector<uint8_t> &sub) {
      encVarint(b, (field << 3u) | 2u);
      encVarint(b, static_cast<uint32_t>(sub.size()));
      b.insert(b.end(), sub.begin(), sub.end());
    };
    auto makeObjBytes = [&](uint32_t id, uint32_t spriteId, uint32_t mapColor, bool dontHide) {
      std::vector<uint8_t> si, fg, automap, flags, obj;
      tagVarint(si, 5u, spriteId);
      tagVarint(fg, 1u, 2u); // ObjectInitial
      tagBytes(fg, 3u, si);
      tagVarint(automap, 1u, mapColor);
      tagBytes(flags, 30u, automap);
      if (dontHide) tagVarint(flags, 24u, 1u);
      tagVarint(obj, 1u, id);
      tagBytes(obj, 2u, fg);
      tagBytes(obj, 3u, flags);
      return obj;
    };
    std::vector<uint8_t> root;
    tagBytes(root, 1u, makeObjBytes(100u, 1u, 10u, false));
    tagBytes(root, 1u, makeObjBytes(101u, 99u, 77u, true));
    std::ofstream appOut(pbAssets / "appearances.dat", std::ios::binary | std::ios::trunc);
    appOut.write(reinterpret_cast<const char *>(root.data()),
                 static_cast<std::streamsize>(root.size()));
  }
  Domain::ClientVersion pbCv;
  pbCv.setVersion(1525u);
  pbCv.setClientPath(tmp.path / "pb_client");
  ClientDataService pbCd;
  requireCheck(pbCd.load(tmp.path / "pb_client", {}, pbCv, ItemDataSource::Protobuf, nullptr, true).success,
               "Protobuf synthetic load failed");
  requireCheck(pbCd.loadItemData(canaryXml), "Protobuf items.xml load failed");
  const auto *pbRemapped = pbCd.getItemTypeByServerId(100u);
  requireCheck(pbRemapped && pbRemapped->client_id == 101u &&
                   pbRemapped->minimap_color == 77u &&
                   pbRemapped->sprite_ids == std::vector<uint32_t>{99u} &&
                   pbRemapped->isDontHide(),
               "P1-26: XML clientid override in Protobuf mode must re-apply visuals from new client_id");
  requireCheck(pbCd.getDetectedFluidMapping() == std::optional<FluidMapping>(FluidMapping::Canary),
               "P0-07: Protobuf ClientDataService must detect Canary fluid mapping from items.xml");

  // P1-01: Protobuf and DAT clients refuse items.xml when items.otb exists in sibling OR parent dir
  const auto guardedPack = tmp.path / "guarded_otb_pack";
  const auto guardedItemsDir = guardedPack / "items";
  std::filesystem::create_directories(guardedItemsDir);
  {
    std::ofstream otbDummy(guardedPack / "items.otb", std::ios::binary | std::ios::trunc);
    otbDummy << "OTBI";
    std::ofstream xmlDummy(guardedItemsDir / "items.xml", std::ios::binary | std::ios::trunc);
    xmlDummy << "<items><item id=\"100\" name=\"wrong\"/></items>";
  }
  requireCheck(!pbCd.loadItemData(guardedItemsDir / "items.xml"),
               "P1-01: Protobuf must refuse items.xml when parent directory contains items.otb");
  requireCheck(!datCd.loadItemData(guardedItemsDir / "items.xml"),
               "P1-01: DAT client must refuse items.xml when parent directory contains items.otb");
}

inline void testP117Gen3DontHideAndP217StrictDatAbort() {
  TestHarness::ScopedTempDir tmp("tme_w2c_dat_flags");

  auto writeSimpleDat = [](const std::filesystem::path &path,
                           const std::vector<uint8_t> &rawFlags,
                           bool extendedSprites) {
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
    for (uint8_t f : rawFlags) u8(f);
    u8(IO::CanonicalFlags::LAST);
    for (int i = 0; i < 7; ++i) u8(1u);
    if (extendedSprites) {
      u32(1u);
    } else {
      u16(1u);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
  };

  // P1-17: Gen3 (7.55-7.72) raw byte 0x16 -> DONT_HIDE
  const auto gen3Path = tmp.path / "gen3_donthide.dat";
  writeSimpleDat(gen3Path, {0x16u}, /*extendedSprites=*/false);
  auto gen3Reader = IO::DatReaderFactory::createForGeneration(3, 772u);
  const auto gen3Res = gen3Reader->read(gen3Path, 0u, /*strict_unknown_flags=*/true);
  requireCheck(gen3Res.success && gen3Res.items.size() == 1u && gen3Res.items[0].dont_hide,
               "P1-17: FLAG_TABLE_GEN3 must map 0x16 to DONT_HIDE");

  // P2-17: strict unknown flag abort vs lenient fallback
  const auto unknownPath = tmp.path / "unknown_flag.dat";
  writeSimpleDat(unknownPath, {0x99u}, /*extendedSprites=*/true);
  auto lenientReader = IO::DatReaderFactory::createForGeneration(6, 1098u);
  requireCheck(lenientReader->read(unknownPath, 0u, false).success,
               "Lenient DAT read should tolerate unknown 0-byte flag");
  const auto strictRes = lenientReader->read(unknownPath, 0u, true);
  requireCheck(!strictRes.success && !strictRes.error.empty(),
               "P2-17: strict unknown DAT flag mode must abort with error");
  lenientReader->setStrictUnknownFlags(true);
  requireCheck(!lenientReader->read(unknownPath).success,
               "P2-17: setStrictUnknownFlags(true) must abort on unknown DAT flag");

  // P2-17: OtbFlags::Ammo bit position
  requireCheck(IO::OtbFlags::Ammo == (1u << 27u),
               "P2-17: OtbFlags::Ammo must equal 1u << 27");
}

inline void runAll() {
  testP012TfsOtbIsolatesAllGameplayFlagsFromDat();
  testP130DatLightPrecedenceAndOtbFallback();
  testP016P118P125P205ProtobufParity();
  testXmlParityP013P120ToP124P128P217();
  testP007FluidDetectionAndP126DatOnlyClientIdRemap();
  testP117Gen3DontHideAndP217StrictDatAbort();
}

} // namespace ItemResolverParityTests
