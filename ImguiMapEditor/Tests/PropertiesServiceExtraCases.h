#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"
#include "IO/Zones/IZoneCodec.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/MapPropertyService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Tests/PropertiesServiceTestFixture.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace PropertiesServiceExtraCases {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::IO;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;
using PropertiesServiceTestSupport::MockDocumentSession;
using PropertiesServiceTestSupport::PropertyServiceCatalog;
using PropertiesServiceTestSupport::require;

class CustomTestZoneStore final : public IZoneStore {
public:
  std::string_view systemId() const noexcept override { return "custom-test"; }
  std::unique_ptr<IZoneStore> clone() const override {
    return std::make_unique<CustomTestZoneStore>();
  }
  void clear() override {}
  bool empty() const noexcept override { return true; }
  bool hasDataAt(const Position &) const noexcept override { return false; }
  std::unique_ptr<IZoneClipboardPayload>
  extractClipboardPayload(std::span<const Position>,
                          const Position &) const override {
    return nullptr;
  }
  bool applyClipboardPayload(const IZoneClipboardPayload &, const Position &,
                             bool) override {
    return false;
  }
  void clearPositions(std::span<const Position>) override {}
  void beginHistoryRecording() override {}
  void recordPositionsBefore(std::span<const Position>) override {}
  void recordMetadataBefore() override {}
  std::unique_ptr<IZoneDelta> finishHistoryRecording() override {
    return nullptr;
  }
  void cancelHistoryRecording() override {}
  void collectOverlayPrimitives(int32_t, int32_t, int32_t, int32_t, int16_t,
                                std::vector<ZoneOverlayPrimitive> &)
      const override {}
};

class CustomTestZoneCodec final : public IZoneCodec {
public:
  std::string_view systemId() const noexcept override { return "custom-test"; }
  std::string_view displayName() const noexcept override { return "Custom Test"; }
  int priority() const noexcept override { return 10; }
  std::unique_ptr<IZoneStore> createEmptyStore() const override {
    return std::make_unique<CustomTestZoneStore>();
  }
  ProbeConfidence probe(const ZoneProbeContext &, std::string *) const override {
    return ProbeConfidence::None;
  }
};

inline void testPropertyApplierErasesShadowedGenericOverflow(
    const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  MapFormatProfile canary_prof{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .use_attribute_map = true,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .fluid_mapping = FluidMapping::Canary,
  };
  map.setFormatProfile(canary_prof);

  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());
  MockDocumentSession doc(map, &cd);

  const Position pos{12, 12, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(cat.makeItem(100));

  // Simulate AttributeMap (128) overflow values preserved in generic_attributes
  // alongside narrow truncated typed fields on a weapon (tier-eligible).
  auto sword = cat.makeItem(700);
  sword->setActionId(static_cast<uint16_t>(70000)); // 4464
  sword->setUniqueId(static_cast<uint16_t>(70001)); // 4465
  sword->setTier(static_cast<uint8_t>(300));        // 44
  sword->setGenericAttribute("aid", int64_t{70000});
  sword->setGenericAttribute("uid", int64_t{70001});
  sword->setGenericAttribute("tier", int64_t{300});
  sword->setGenericAttribute("charges", int64_t{70002});
  sword->setGenericAttribute("custom_tag", std::string("keep-me"));
  tile->addItem(std::move(sword));

  const Item *live = tile->getItem(0);
  const PropertyTarget tgt{PropertyTargetKind::Item, pos, live->getInstanceId(), {}};
  const auto caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *live, tile, &cat.store, map);
  require(caps.supports_tier, "Canary AttributeMap sword must support tier");

  // Edit typed fields -> must erase shadowed generic "aid"/"uid"/"charges"/"tier"
  const auto plan = PropertyPlanner::planItemEdit(
      map, tgt, caps,
      {.action_id = 0, .unique_id = 1500, .tier = 3});
  require(plan.has_changes &&
              PropertyApplier::applyItemEdit(doc, doc, plan).applied,
          "Typed edit on overflowed AttributeMap item must apply cleanly");

  require(live->getActionId() == 0u && live->getUniqueId() == 1500u &&
              live->getTier() == 3u &&
              !live->hasGenericAttribute("aid") &&
              !live->hasGenericAttribute("uid") &&
              !live->hasGenericAttribute("charges") &&
              !live->hasGenericAttribute("tier") &&
              live->hasGenericAttribute("custom_tag"),
          "PropertyApplier must erase shadowed generic aid/uid/charges/tier while keeping custom_tag");

  // Undo restores original overflowed generic attributes; Redo clears them again
  require(!doc.undo().empty() &&
              tile->getItem(0)->hasGenericAttribute("aid") &&
              tile->getItem(0)->hasGenericAttribute("uid") &&
              tile->getItem(0)->hasGenericAttribute("tier") &&
              tile->getItem(0)->hasGenericAttribute("charges"),
          "Undo must restore shadowed generic overflow attributes");
  require(!doc.redo().empty() &&
              !tile->getItem(0)->hasGenericAttribute("aid") &&
              !tile->getItem(0)->hasGenericAttribute("uid") &&
              !tile->getItem(0)->hasGenericAttribute("tier") &&
              !tile->getItem(0)->hasGenericAttribute("charges") &&
              tile->getItem(0)->getUniqueId() == 1500u &&
              tile->getItem(0)->getTier() == 3u,
          "Redo must reapply typed edit and keep shadowed generic keys erased");

  // Editing an unrelated field (text) on an item carrying overflowed aid=70000
  // (narrowed action_id=4464) & uid=70001 (unique_id=4465) MUST preserve the
  // untouched overflowed generic attributes, while explicitly changing action_id
  // erases ONLY "aid" (and Undo restores 70000).
  const Position book_pos{13, 12, 7};
  Tile *book_tile = map.getOrCreateTile(book_pos);
  book_tile->setGround(cat.makeItem(100));
  auto book = cat.makeItem(400);
  book->setActionId(static_cast<uint16_t>(70000)); // 4464
  book->setUniqueId(static_cast<uint16_t>(70001)); // 4465
  book->setGenericAttribute("aid", int64_t{70000});
  book->setGenericAttribute("uid", int64_t{70001});
  book->setGenericAttribute("custom_tag", std::string("keep-book"));
  book_tile->addItem(std::move(book));

  const Item *live_book = book_tile->getItem(0);
  const PropertyTarget book_tgt{
      PropertyTargetKind::Item, book_pos, live_book->getInstanceId(), {}};
  const auto book_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *live_book, book_tile, &cat.store, map);
  require(book_caps.shows_text_section, "Book item must expose text section");

  auto getGenericInt = [](const Item &it, std::string_view k) -> int64_t {
    const auto *attr = it.getGenericAttribute(k);
    if (!attr) return -1;
    const auto *iv = std::get_if<int64_t>(attr);
    return iv ? *iv : -1;
  };

  // Unchanged read-back must be a true no-op and preserve overflowed aid/uid.
  const auto book_noop = PropertyPlanner::planItemEdit(
      map, book_tgt, book_caps, PropertyPlanner::readItemProperties(*live_book));
  require(!book_noop.has_changes,
          "Unmodified edit on overflowed AttributeMap item must be a no-op");

  // Edit ONLY text -> must preserve overflowed generic "aid"=70000 & "uid"=70001.
  auto text_only_edit = PropertyPlanner::readItemProperties(*live_book);
  text_only_edit.text = "Note";
  const auto text_plan =
      PropertyPlanner::planItemEdit(map, book_tgt, book_caps, text_only_edit);
  require(text_plan.has_changes &&
              PropertyApplier::applyItemEdit(doc, doc, text_plan).applied,
          "Text-only edit on overflowed item must apply cleanly");
  live_book = book_tile->getItem(0);
  require(live_book->getText() == "Note" && live_book->getActionId() == 4464u &&
              live_book->getUniqueId() == 4465u &&
              getGenericInt(*live_book, "aid") == 70000 &&
              getGenericInt(*live_book, "uid") == 70001 &&
              live_book->hasGenericAttribute("custom_tag"),
          "Editing unrelated text must preserve overflowed generic aid=70000 and uid=70001");

  // Explicitly change action_id -> 0: erases "aid" only, keeps "uid"=70001.
  auto clear_aid_edit = PropertyPlanner::readItemProperties(*live_book);
  clear_aid_edit.action_id = 0;
  const auto clear_aid_plan =
      PropertyPlanner::planItemEdit(map, book_tgt, book_caps, clear_aid_edit);
  require(clear_aid_plan.has_changes &&
              PropertyApplier::applyItemEdit(doc, doc, clear_aid_plan).applied,
          "Explicit action_id=0 edit must apply cleanly");
  live_book = book_tile->getItem(0);
  require(live_book->getActionId() == 0u &&
              !live_book->hasGenericAttribute("aid") &&
              getGenericInt(*live_book, "uid") == 70001 &&
              live_book->getText() == "Note",
          "Explicit action_id edit must erase generic aid while preserving untouched uid=70001");

  // Undo restores action_id=4464 and generic aid=70000; Redo clears aid again.
  require(!doc.undo().empty() &&
              book_tile->getItem(0)->getActionId() == 4464u &&
              getGenericInt(*book_tile->getItem(0), "aid") == 70000 &&
              getGenericInt(*book_tile->getItem(0), "uid") == 70001 &&
              book_tile->getItem(0)->getText() == "Note",
          "Undo of action_id edit must restore overflowed generic aid=70000");
  require(!doc.redo().empty() &&
              book_tile->getItem(0)->getActionId() == 0u &&
              !book_tile->getItem(0)->hasGenericAttribute("aid") &&
              getGenericInt(*book_tile->getItem(0), "uid") == 70001,
          "Redo of action_id edit must re-erase generic aid while preserving uid=70001");
}

inline void testMapPropertyServiceAtomicFluidRemapAndZoneFactory() {
  ItemDefinitionStore store;
  ItemType g{}, vial{}, splash{}, bag{};
  g.server_id = g.client_id = 100;
  g.group = ItemGroup::Ground;
  vial.server_id = vial.client_id = 2006;
  vial.group = ItemGroup::Fluid;
  splash.server_id = splash.client_id = 2016;
  splash.group = ItemGroup::Splash;
  bag.server_id = bag.client_id = 1988;
  bag.group = ItemGroup::Container;
  bag.item_type = ItemTypeEnum::Container;
  store.setItems({g, vial, splash, bag});

  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems(store.getItemTypes());

  ChunkedMap map;
  map.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  map.setDescriptions({"Initial TFS map"});
  MockDocumentSession doc(map, &cd);

  const Position p1{10, 10, 7};
  const Position p2{12, 10, 7};
  Tile *t1 = map.getOrCreateTile(p1);
  t1->emplaceGround(100, store.getItemTypeByServerId(100));
  t1->addItemDirect(std::make_unique<Item>(2006, LIQUID_BLOOD));
  t1->addItemDirect(std::make_unique<Item>(2016, LIQUID_WATER));

  Tile *t2 = map.getOrCreateTile(p2);
  t2->emplaceGround(100, store.getItemTypeByServerId(100));
  auto bp = std::make_unique<Item>(1988);
  bp->addContainerItem(std::make_unique<Item>(2006, LIQUID_SLIME));
  t2->addItemDirect(std::move(bp));

  ZoneCodecRegistry codecs = ZoneCodecRegistry::createDefault();
  codecs.registerCodec(std::make_unique<CustomTestZoneCodec>());

  MapPropertyEdit edit = MapPropertyService::readMapProperties(map);
  edit.description = "Remapped fluid map";
  edit.fluid_mapping = FluidMapping::Canary;
  edit.zone_system_id = "custom-test";
  const MapPropertyPlan plan = MapPropertyService::planMapProperties(map, edit);
  require(plan.supported && plan.has_changes, "Expected valid map property plan");

  const MapPropertyApplyOptions opts{
      .fluid_remap = FluidRemapRequest{
          .catalog = nullptr, // Session overload resolves from document.getClientData()
          .from = FluidMapping::Tfs,
          .to = FluidMapping::Canary,
      },
      .zone_codecs = &codecs,
  };
  const MapPropertyApplyResult res =
      MapPropertyService::applyMapProperties(doc, doc, plan, opts);

  // Must commit BOTH map properties and fluid remap in ONE single HistoryEntry!
  require(res.properties_applied && res.fluid_items_remapped == 2u &&
              res.affected_positions.size() == 2u &&
              doc.getHistoryManager().entryCount() == 1u &&
              doc.isModified() && doc.notifyCalls() == 1u,
          "Atomic MapPropertyService apply must push exactly 1 HistoryEntry and notify mutated tiles");
  require(map.getDescriptions()[0] == "Remapped fluid map" &&
              map.getFormatProfile().fluid_mapping == FluidMapping::Canary &&
              map.getZoneStore() != nullptr &&
              map.getZoneStore()->systemId() == "custom-test",
          "Atomic apply must update map properties and construct custom zone store via factory");
  require(map.getTile(p1)->getItem(0)->getSubtype() == SequentialFluids::kBlood &&
              map.getTile(p1)->getItem(1)->getSubtype() == SequentialFluids::kWater &&
              map.getTile(p2)->getItem(0)->getContainerItems()[0]->getSubtype() ==
                  SequentialFluids::kSlime,
          "Atomic apply must remap fluid subtypes across tiles and nested containers");

  // ONE single Undo reverts BOTH map properties AND fluid subtypes!
  require(!doc.undo().empty() && !doc.getHistoryManager().canUndo(),
          "Single Undo must revert combined property + fluid remap operation");
  require(map.getDescriptions()[0] == "Initial TFS map" &&
              map.getFormatProfile().fluid_mapping == FluidMapping::Tfs &&
              map.getTile(p1)->getItem(0)->getSubtype() == LIQUID_BLOOD &&
              map.getTile(p2)->getItem(0)->getContainerItems()[0]->getSubtype() ==
                  LIQUID_SLIME,
          "Single Undo must restore both previous map properties and original TFS fluid subtypes");

  // ONE single Redo reapplies BOTH map properties AND fluid subtypes!
  require(!doc.redo().empty() && !doc.getHistoryManager().canRedo(),
          "Single Redo must reapply combined property + fluid remap operation");
  require(map.getDescriptions()[0] == "Remapped fluid map" &&
              map.getFormatProfile().fluid_mapping == FluidMapping::Canary &&
              map.getTile(p1)->getItem(0)->getSubtype() == SequentialFluids::kBlood &&
              map.getTile(p2)->getItem(0)->getContainerItems()[0]->getSubtype() ==
                  SequentialFluids::kSlime,
          "Single Redo must reapply both map properties and Canary fluid subtypes");
}

inline void testMapPropertyService() {
  ChunkedMap otbm_map;
  otbm_map.createNew(256, 256, 1340);
  otbm_map.setDescriptions({"Primary desc", "Saved with RME", "Extra line"});
  otbm_map.setHouseFile("old-house.xml");
  require(otbm_map.getFilename().empty() &&
              MapPropertyService::isSupported(otbm_map),
          "unsaved new OTBM map must be supported");

  MockDocumentSession doc(otbm_map);
  const auto cur = MapPropertyService::readMapProperties(otbm_map);
  const auto noop = MapPropertyService::planMapProperties(otbm_map, cur);
  require(noop.supported && !noop.has_changes &&
              !MapPropertyService::applyMapProperties(doc, doc, noop) &&
              !doc.isModified() && doc.getHistoryManager().entryCount() == 0u,
          "no-op map properties skips dirty & history");

  MapPropertyEdit next = cur;
  next.description = "Updated primary";
  next.house_file = "world-house.xml";
  next.waypoint_file = "world-waypoints.xml";
  const auto plan = MapPropertyService::planMapProperties(otbm_map, next);
  require(MapPropertyService::applyMapProperties(doc, doc, plan) &&
              doc.isModified() && doc.getHistoryManager().entryCount() == 1u &&
              otbm_map.getDescriptions() ==
                  std::vector<std::string>(
                      {"Updated primary", "Saved with RME", "Extra line"}) &&
              otbm_map.getHouseFile() == "world-house.xml",
          "applyMapProperties preserves descriptions_[1..N] & marks modified");
  require(!doc.undo().empty() && otbm_map.getDescriptions()[0] == "Primary desc" &&
              !doc.redo().empty() &&
              otbm_map.getDescriptions()[0] == "Updated primary",
          "MapPropertiesDelta undo/redo");

  ChunkedMap fmt_map;
  fmt_map.createNew(256, 256, 1098);
  MockDocumentSession fmt_doc(fmt_map);
  Tile *attr_tile = fmt_map.getOrCreateTile({4, 4, 7});
  auto attr_item = std::make_unique<Item>(2376);
  attr_item->setGenericAttribute("custom_tag", std::string("keep-me"));
  attr_item->addOpaqueAttribute(OpaqueTileAttribute{0x66u, {1u, 2u, 3u}});
  attr_tile->addItemDirect(std::move(attr_item));

  MapPropertyEdit fmt_edit = MapPropertyService::readMapProperties(fmt_map);
  fmt_edit.server_family = ServerFamily::Canary;
  fmt_edit.otbm_version = OtbmVersion::V6;
  fmt_edit.compress_gzip = true;
  fmt_edit.use_attribute_map = true;
  fmt_edit.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  fmt_edit.zone_system_id = std::string(ZoneSystems::kCanary);
  fmt_edit.fluid_mapping = FluidMapping::Canary;
  fmt_edit.items_major = 4u;
  fmt_edit.items_minor = 4u;

  const auto fmt_plan = MapPropertyService::planMapProperties(fmt_map, fmt_edit);
  require(fmt_plan.supported && fmt_plan.has_changes &&
              MapPropertyService::applyMapProperties(fmt_doc, fmt_doc, fmt_plan),
          "3-axis MapPropertyService edit must apply cleanly");

  const auto meta = MapPropertyService::readMapMetadata(fmt_map);
  const auto reread = MapPropertyService::readMapProperties(fmt_map);
  require(fmt_map.isCompressed() && meta.server_family == ServerFamily::Canary &&
              meta.otbm_version == OtbmVersion::V6 && meta.compress_gzip &&
              meta.use_attribute_map && meta.spawn_mode == SpawnStorageMode::SplitMonsterNpc &&
              meta.spawn_codec_id == SpawnCodecs::kCanarySplit &&
              meta.zone_system_id == ZoneSystems::kCanary &&
              meta.fluid_mapping == FluidMapping::Canary &&
              meta.items_major == 4u && meta.items_minor == 4u &&
              reread.compress_gzip && reread.use_attribute_map &&
              reread.server_family == ServerFamily::Canary,
          "readMapMetadata/readMapProperties must expose all 3-axis format fields");

  MapPropertyEdit toggle_back = reread;
  toggle_back.server_family = ServerFamily::Tfs;
  toggle_back.use_attribute_map = false;
  require(MapPropertyService::applyMapProperties(
              fmt_doc, fmt_doc, MapPropertyService::planMapProperties(fmt_map, toggle_back)) &&
              attr_tile->getItem(0)->hasGenericAttribute("custom_tag") &&
              attr_tile->getItem(0)->hasOpaqueAttributes(),
          "format edits must never wipe generic_attributes or opaque_attributes in memory");

  require(!fmt_doc.undo().empty() &&
              fmt_map.getFormatProfile().server_family == ServerFamily::Canary &&
              fmt_map.getFormatProfile().use_attribute_map &&
              !fmt_doc.undo().empty() && !fmt_map.isCompressed() &&
              fmt_map.getFormatProfile().server_family == ServerFamily::Tfs &&
              !fmt_map.getFormatProfile().use_attribute_map &&
              !fmt_doc.redo().empty() && fmt_map.isCompressed() &&
              fmt_map.getFormatProfile().server_family == ServerFamily::Canary &&
              fmt_map.getFormatProfile().otbm_version == OtbmVersion::V6 &&
              fmt_map.getVersion().items_major_version == 4u,
          "3-axis MapPropertyService changes must round-trip Undo/Redo atomically");

  ChunkedMap sec_map;
  sec_map.createNew(64, 64, 760);
  auto profile = sec_map.getFormatProfile();
  profile.container_format = MapContainerFormat::Sec;
  sec_map.setFormatProfile(profile);
  require(!MapPropertyService::isSupported(sec_map) &&
              !MapPropertyService::planMapProperties(sec_map, next).supported,
          "SEC map rejected cleanly");
}

inline void runAll(const PropertyServiceCatalog &catalog) {
  testMapPropertyService();
  testPropertyApplierErasesShadowedGenericOverflow(catalog);
  testMapPropertyServiceAtomicFluidRemapAndZoneFactory();
}

} // namespace PropertiesServiceExtraCases
