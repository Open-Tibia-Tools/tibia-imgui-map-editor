#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "IO/Flags/CanonicalFlags.h"
#include "IO/ItemXmlReader.h"
#include "IO/Loader/SourceFragments.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include "IO/Readers/DatReaderBase.h"
#include "IO/SecReader.h"
#include "IO/SrvReader.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/Map/MapSavingService.h"
#include "Tests/TestTempDir.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::IO;
using namespace MapEditor::Services;

// BE-5: Permanent compile-time memory layout locks
static_assert(sizeof(ItemData) <= 12,
              "ItemData must stay <= 12 bytes to keep Item compact");
#if UINTPTR_MAX > 0xFFFFFFFFu
static_assert(sizeof(Item) <= 48,
              "Domain::Item must stay <= 48 bytes on 64-bit targets");
#endif

// BE-4: Distinct float vs double variant lock
static_assert(
    std::is_same_v<ExtendedAttributes::AttributeValue,
                   std::variant<std::string, int64_t, float, double, bool>>,
    "ExtendedAttributes::AttributeValue must distinguish float and double");

// Fluid table & OTBM version capability locks
static_assert(std::is_same_v<IO::OtbmVersion, Domain::OtbmVersion>,
              "IO::OtbmVersion and Domain::OtbmVersion must alias one enum");
static_assert(kValidFluidTypes.size() == 22u,
              "kValidFluidTypes must contain all 22 canonical Redux fluids");
static_assert(otbmSupportsNativeTier(toRawOtbmVersion(OtbmVersion::V1)));
static_assert(otbmSupportsNativeTier(toRawOtbmVersion(OtbmVersion::V2)));
static_assert(otbmSupportsNativeTier(toRawOtbmVersion(OtbmVersion::V3)));
static_assert(otbmSupportsNativeTier(toRawOtbmVersion(OtbmVersion::V4)));
static_assert(!otbmSupportsNativeTier(toRawOtbmVersion(OtbmVersion::V5)));
static_assert(!otbmSupportsAttributeMap(toRawOtbmVersion(OtbmVersion::V1)));
static_assert(!otbmSupportsAttributeMap(toRawOtbmVersion(OtbmVersion::V3)));
static_assert(otbmSupportsAttributeMap(toRawOtbmVersion(OtbmVersion::V4)));
static_assert(!otbmSupportsAttributeMap(toRawOtbmVersion(OtbmVersion::V5)));
static_assert(!otbmSupportsClassificationTiers(3u, 59u));
static_assert(otbmSupportsClassificationTiers(3u, 60u));
static_assert(otbmSupportsClassificationTiers(4u, 0u));
static_assert(otbmOmitsPodiumOutfit(toRawOtbmVersion(OtbmVersion::V5)));
static_assert(!otbmOmitsPodiumOutfit(toRawOtbmVersion(OtbmVersion::V4)));

void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

std::vector<uint8_t> readFileBytes(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  require(in.is_open(), "Failed to open file for byte inspection");
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in),
                              std::istreambuf_iterator<char>());
}

bool containsSubseq(const std::vector<uint8_t> &haystack,
                    const std::vector<uint8_t> &needle) {
  return std::search(haystack.begin(), haystack.end(), needle.begin(),
                     needle.end()) != haystack.end();
}

ItemDefinitionStore makeBasicStore() {
  ItemDefinitionStore store;
  ItemType ground;
  ground.server_id = 100;
  ground.group = ItemGroup::Ground;
  ground.name = "grass";

  ItemType item;
  item.server_id = 200;
  item.name = "magic torch";

  ItemType podium;
  podium.server_id = 35973;
  podium.item_type = ItemTypeEnum::Podium;
  podium.name = "podium of renown";

  store.setItems({ground, item, podium});
  return store;
}

void testItemDurationPodiumAndTransparentLookup() {
  Item item(200);
  require(!item.hasExtendedAttributes() && !item.isComplex() &&
              !item.hasSpecialAttributes() && item.getDuration() == 0u,
          "Fresh item must not allocate ExtendedAttributes");

  // 32-bit Duration > 65535
  constexpr uint32_t kBigDuration = 123456789u;
  item.setDuration(kBigDuration);
  require(item.getDuration() == kBigDuration && item.hasExtendedAttributes() &&
              item.isComplex() && item.hasSpecialAttributes(),
          "32-bit Duration must populate ExtendedAttributes and mark item complex/special");

  auto cloned = item.clone();
  require(cloned->getDuration() == kBigDuration && item.hasSameState(cloned.get()),
          "Duration must survive clone() and match hasSameState()");
  cloned->setDuration(kBigDuration + 1u);
  require(!item.hasSameState(cloned.get()),
          "Different durations must compare unequal in hasSameState()");

  item.setDuration(0u);
  require(item.getDuration() == 0u && !item.hasExtendedAttributes() &&
              !item.isComplex() && !item.hasSpecialAttributes(),
          "Setting duration to 0 must release empty ExtendedAttributes");

  // Typed PodiumData
  PodiumData pod{
      .direction = 3,
      .show_platform = false,
      .show_outfit = true,
      .show_mount = true,
      .look_type = 136,
      .look_head = 11,
      .look_body = 22,
      .look_legs = 33,
      .look_feet = 44,
      .look_addon = 2,
      .look_mount = 368,
      .mount_head = 55,
      .mount_body = 66,
      .mount_legs = 77,
      .mount_feet = 88,
  };
  item.setPodiumData(pod);
  require(item.hasPodiumOutfit() && item.getPodiumData() != nullptr &&
              *item.getPodiumData() == pod && item.isComplex() &&
              item.hasSpecialAttributes() && item.getGenericAttributes().empty(),
          "Typed PodiumData must not pollute generic_attributes");

  auto clonedPod = item.clone();
  require(clonedPod->hasPodiumOutfit() &&
              *clonedPod->getPodiumData() == pod &&
              item.hasSameState(clonedPod.get()),
          "PodiumData must survive clone() and match hasSameState()");
  PodiumData modifiedPod = pod;
  modifiedPod.look_addon = 3;
  clonedPod->setPodiumData(modifiedPod);
  require(!item.hasSameState(clonedPod.get()),
          "Different PodiumData must compare unequal in hasSameState()");

  item.clearPodiumData();
  require(!item.hasPodiumOutfit() && item.getPodiumData() == nullptr &&
              !item.hasExtendedAttributes() && !item.isComplex(),
          "clearPodiumData() must release empty ExtendedAttributes");

  // BE-5: Transparent string_view heterogeneous lookup
  const std::string backing = "[alpha_key]";
  const std::string_view slice(backing.data() + 1, backing.size() - 2);
  item.setGenericAttribute(slice, int64_t{42});
  require(item.hasGenericAttribute(slice),
          "Transparent hasGenericAttribute(string_view) failed");
  const auto *val = item.getGenericAttribute(slice);
  require(val != nullptr && std::holds_alternative<int64_t>(*val) &&
              std::get<int64_t>(*val) == 42,
          "Transparent getGenericAttribute(string_view) failed");
  // Update-in-place via string_view
  item.setGenericAttribute(slice, std::string("updated"));
  const auto *val2 = item.getGenericAttribute("alpha_key");
  require(val2 != nullptr && std::holds_alternative<std::string>(*val2) &&
              std::get<std::string>(*val2) == "updated",
          "Transparent update-in-place failed");
  item.eraseGenericAttribute(slice);
  require(!item.hasGenericAttribute(slice) && !item.hasExtendedAttributes(),
          "Transparent eraseGenericAttribute(string_view) must remove and release empty ExtendedAttributes");
}

void testOtbmPodiumAndDurationV1ToV5(const fs::path &dir) {
  const ItemDefinitionStore store = makeBasicStore();
  const Position pos{12, 14, 7};
  constexpr uint32_t kDurationMs = 0x12345678u; // 305,419,896 ms (> 65535)
  const PodiumData expectedPod{
      .direction = 2,
      .show_platform = true,
      .show_outfit = false,
      .show_mount = true,
      .look_type = 128,
      .look_head = 10,
      .look_body = 20,
      .look_legs = 30,
      .look_feet = 40,
      .look_addon = 3,
      .look_mount = 901,
      .mount_head = 1,
      .mount_body = 2,
      .mount_legs = 3,
      .mount_feet = 4,
  };

  const std::array<OtbmVersion, 5> versions = {
      OtbmVersion::V1, OtbmVersion::V2, OtbmVersion::V3, OtbmVersion::V4,
      OtbmVersion::V5};

  for (const OtbmVersion ver : versions) {
    ChunkedMap map;
    map.createNew(64, 64, 1340, toRawOtbmVersion(ver), 3, 60);
    auto *tile = map.getOrCreateTile(pos);
    auto g = std::make_unique<Item>(100);
    g->setType(store.getItemTypeByServerId(100));
    tile->setGround(std::move(g));

    auto torch = std::make_unique<Item>(200);
    torch->setType(store.getItemTypeByServerId(200));
    torch->setDuration(kDurationMs);
    tile->addItem(std::move(torch));

    auto podItem = std::make_unique<Item>(35973);
    podItem->setType(store.getItemTypeByServerId(35973));
    podItem->setPodiumData(expectedPod);
    tile->addItem(std::move(podItem));

    const fs::path outPath =
        dir / ("podium_duration_v" + std::to_string(toRawOtbmVersion(ver)) + ".otbm");
    const auto wRes = OtbmWriter::write(outPath, map, ver, &store);
    require(wRes.success, "OTBM write failed for podium/duration: " + wRes.error);

    const auto rRes = OtbmReader::read(outPath, &store);
    require(rRes.success && rRes.map != nullptr,
            "OTBM read failed for podium/duration: " + rRes.error);
    const Tile *rt = rRes.map->getTile(pos);
    require(rt != nullptr && rt->getItemCount() == 2u,
            "Round-tripped tile missing items");

    const Item *rTorch = rt->getItem(0);
    const Item *rPod = rt->getItem(1);
    require(rPod->getGenericAttributes().empty(), "Podium round-trip must not leave generic_attributes");
    if (ver == OtbmVersion::V5) {
      require(rTorch->getDuration() == 0u && !rTorch->hasOpaqueAttributes() &&
                  wRes.diagnostics.omitted_incompatible_item_attrs > 0u,
              "P0-03: Canary V5 must omit Duration (16)");
      const PodiumData *p = rPod->getPodiumData();
      require(p && p->direction == expectedPod.direction && p->show_platform == expectedPod.show_platform &&
                  !p->show_outfit && p->show_mount && p->look_mount == expectedPod.look_mount &&
                  p->mount_head == expectedPod.mount_head,
              "P0-05: Canary V5 must round-trip PodiumData via AttributeMap (128)");
      auto strictProf = map.getFormatProfile();
      strictProf.use_attribute_map = false;
      map.setFormatProfile(strictProf);
      const fs::path sp = dir / "podium_duration_v5_strict.otbm";
      const auto sw = OtbmWriter::write(sp, map, OtbmVersion::V5, &store);
      const auto sr = OtbmReader::read(sp, &store);
      require(sw.success && sw.diagnostics.omitted_incompatible_item_attrs >= 2u && sr.success && sr.map &&
                  sr.map->getTile(pos)->getItem(0)->getDuration() == 0u &&
                  sr.map->getTile(pos)->getItem(1)->getPodiumData() == nullptr,
              "Canary strict V5 must omit both Duration and Podium");
    } else {
      require(rTorch->getDuration() == kDurationMs && !rTorch->hasOpaqueAttributes(),
              "TFS V1..V4 uint32_t Duration must round-trip natively without opaque_attributes");
      require(rPod->hasPodiumOutfit() && rPod->getPodiumData() && *rPod->getPodiumData() == expectedPod,
              "TFS V1..V4 must round-trip typed PodiumData identically via Attr 40");
    }
  }

  // TileSnapshot undo/redo round-trip for uint32_t duration + PodiumData
  ChunkedMap snapMap;
  snapMap.createNew(32, 32, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  HistoryManager hist;
  hist.beginOperation("Place podium & duration", ActionType::Properties);
  hist.recordTileBefore(pos, snapMap.getTile(pos));
  auto *t = snapMap.getOrCreateTile(pos);
  auto it = std::make_unique<Item>(35973);
  it->setType(store.getItemTypeByServerId(35973));
  it->setDuration(kDurationMs);
  it->setPodiumData(expectedPod);
  t->addItem(std::move(it));
  hist.endOperation(&snapMap);

  require(!hist.undo(&snapMap, &store).empty() && snapMap.getTile(pos) == nullptr,
          "TileSnapshot undo failed");
  require(!hist.redo(&snapMap, &store).empty(), "TileSnapshot redo failed");
  const Item *restored = snapMap.getTile(pos)->getItem(0);
  require(restored->getDuration() == kDurationMs &&
              restored->getPodiumData() != nullptr &&
              *restored->getPodiumData() == expectedPod,
          "TileSnapshot undo/redo lost uint32_t duration or typed PodiumData");
}

void testBe4Float32VsDouble64AndInvalidGenericAttrs(const fs::path &dir) {
  const ItemDefinitionStore store = makeBasicStore();
  const Position pos{8, 8, 7};

  const float exactF32 = 0.1f; // binary representation differs from double(0.1)
  const double exactF64 = 0.1;
  const uint32_t f32Bits = std::bit_cast<uint32_t>(exactF32);
  const uint64_t f64Bits = std::bit_cast<uint64_t>(exactF64);

  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V4,
      .use_attribute_map = true,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .spawn_codec_id = std::string(SpawnCodecs::kCanarySplit),
  });
  HistoryManager hist;
  hist.beginOperation("Float32 vs Double64", ActionType::Properties);
  hist.recordTileBefore(pos, map.getTile(pos));
  auto *t = map.getOrCreateTile(pos);
  auto g = std::make_unique<Item>(100);
  g->setType(store.getItemTypeByServerId(100));
  t->setGround(std::move(g));

  auto it = std::make_unique<Item>(200);
  it->setType(store.getItemTypeByServerId(200));
  it->setGenericAttribute("f32", exactF32);
  it->setGenericAttribute("f64", exactF64);
  it->setGenericAttribute("huge_i64", int64_t{1} << 40);
  t->addItem(std::move(it));
  hist.endOperation(&map);

  // 1) Verify TileSnapshot undo/redo preserves distinct float vs double bit-for-bit
  require(!hist.undo(&map, &store).empty(), "Float32/Double64 undo failed");
  require(!hist.redo(&map, &store).empty(), "Float32/Double64 redo failed");
  const Item *snapItem = map.getTile(pos)->getItem(0);
  const auto *snapF = snapItem->getGenericAttribute("f32");
  const auto *snapD = snapItem->getGenericAttribute("f64");
  require(snapF != nullptr && std::holds_alternative<float>(*snapF) &&
              std::bit_cast<uint32_t>(std::get<float>(*snapF)) == f32Bits,
          "TileSnapshot lost bit-exact float32 alternative");
  require(snapD != nullptr && std::holds_alternative<double>(*snapD) &&
              std::bit_cast<uint64_t>(std::get<double>(*snapD)) == f64Bits,
          "TileSnapshot lost bit-exact double64 alternative");

  // 2) Verify OTBM V4 wire types: Float=3 (4 bytes) vs Double=5 (8 bytes)
  const fs::path otbmPath = dir / "be4_float_double.otbm";
  const auto wRes = OtbmWriter::write(otbmPath, map, OtbmVersion::V4, &store);
  require(wRes.success, "OtbmWriter V4 failed: " + wRes.error);
  require(wRes.invalid_generic_attrs == 1u && !wRes.warnings.empty(),
          "OtbmWriteResult must report invalid_generic_attrs == 1 for out-of-INT32 int64");

  const auto bytes = readFileBytes(otbmPath);
  std::vector<uint8_t> expectedF32Seq = {'f', '3', '2', 3u};
  for (int i = 0; i < 4; ++i) {
    expectedF32Seq.push_back(static_cast<uint8_t>((f32Bits >> (i * 8)) & 0xFFu));
  }
  std::vector<uint8_t> expectedF64Seq = {'f', '6', '4', 5u};
  for (int i = 0; i < 8; ++i) {
    expectedF64Seq.push_back(static_cast<uint8_t>((f64Bits >> (i * 8)) & 0xFFu));
  }
  require(containsSubseq(bytes, expectedF32Seq),
          "OTBM V4 writer must emit WireAttrType::Float (3) with exact 4 bytes");
  require(containsSubseq(bytes, expectedF64Seq),
          "OTBM V4 writer must emit WireAttrType::Double (5) with exact 8 bytes");

  const auto rRes = OtbmReader::read(otbmPath, &store);
  require(rRes.success && rRes.map != nullptr, "OtbmReader V4 failed");
  const Item *loaded = rRes.map->getTile(pos)->getItem(0);
  const auto *readF = loaded->getGenericAttribute("f32");
  const auto *readD = loaded->getGenericAttribute("f64");
  require(readF != nullptr && std::holds_alternative<float>(*readF) &&
              std::bit_cast<uint32_t>(std::get<float>(*readF)) == f32Bits,
          "OtbmReader must restore AttrMapType::Float (3) as bit-exact float");
  require(readD != nullptr && std::holds_alternative<double>(*readD) &&
              std::bit_cast<uint64_t>(std::get<double>(*readD)) == f64Bits,
          "OtbmReader must restore AttrMapType::Double (5) as bit-exact double");

  // 3) Verify MapSavingService propagates invalid_generic_attrs
  MapSavingService saver(nullptr, nullptr);
  const fs::path svcPath = dir / "be4_service_save.otbm";
  const auto saveRes = saver.save(svcPath, map);
  require(saveRes.success && saveRes.invalid_generic_attrs == 1u &&
              !saveRes.warnings.empty(),
          "MapSavingService must propagate invalid_generic_attrs == 1");
}

void testItemDefinitionMetadataAndResolver(const fs::path &dir) {
  // 1) DatReaderBase: WRITABLE vs WRITABLE_ONCE
  {
    struct TestDatReader final : DatReaderBase {
      std::pair<uint32_t, uint32_t> getVersionRange() const override {
        return {1098u, 1098u};
      }
      const char *getName() const override { return "TestDatReader"; }
    };

    const fs::path datPath = dir / "writable_split.dat";
    std::vector<uint8_t> bytes;
    auto u8 = [&](uint8_t v) { bytes.push_back(v); };
    auto u16 = [&](uint16_t v) {
      u8(static_cast<uint8_t>(v & 0xFFu));
      u8(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    };
    auto u32 = [&](uint32_t v) {
      for (int s = 0; s < 32; s += 8) u8(static_cast<uint8_t>((v >> s) & 0xFFu));
    };
    u32(0x11223344u);
    u16(101u); u16(0u); u16(0u); u16(0u); // items 100 and 101
    // Item 100: WRITABLE (max 256)
    u8(CanonicalFlags::WRITABLE); u16(256u); u8(CanonicalFlags::LAST);
    for (int i = 0; i < 7; ++i) u8(1u);
    u16(1u);
    // Item 101: WRITABLE_ONCE (max 140)
    u8(CanonicalFlags::WRITABLE_ONCE); u16(140u); u8(CanonicalFlags::LAST);
    for (int i = 0; i < 7; ++i) u8(1u);
    u16(2u);

    {
      std::ofstream out(datPath, std::ios::binary | std::ios::trunc);
      out.write(reinterpret_cast<const char *>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    }
    TestDatReader reader;
    const auto datRes = reader.read(datPath);
    require(datRes.success && datRes.items.size() == 2u, "DAT read failed");
    require(datRes.items[0].is_writable && !datRes.items[0].writable_once,
            "DAT WRITABLE must set is_writable only");
    require(!datRes.items[1].is_writable && datRes.items[1].writable_once,
            "DAT WRITABLE_ONCE must set writable_once only (not is_writable)");

    const auto resolved =
        ItemDefinitionResolver::resolve(ItemDataSource::DAT, {}, datRes);
    require(resolved[0].isReadable() && resolved[0].isWriteable() &&
                !resolved[0].isWriteOnce() && resolved[0].maxTextLen == 256u,
            "Resolved DAT WRITABLE mismatch");
    require(resolved[1].isReadable() && !resolved[1].isWriteable() &&
                resolved[1].isWriteOnce() && resolved[1].maxTextLen == 140u,
            "Resolved DAT WRITABLE_ONCE must be CanReadText|WriteOnce and NOT CanWriteText");
  }

  // 2) Protobuf: write vs writeOnce + upgradeClassification (field 48)
  {
    auto makePb = [](uint32_t id, ProtobufAppearanceFlags flags) {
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
    {
      ProtobufAppearanceFlags f;
      f.writeOnce = ProtobufWriteOnce{.maxTextLengthOnce = 96u};
      f.upgradeClassification =
          ProtobufUpgradeClassification{.upgradeClassification = 4u};
      doc.objects.push_back(makePb(100u, f));
    }
    const auto conv = ProtobufToDatConverter::convert(doc);
    require(conv.success && conv.items.size() == 1u, "Protobuf convert failed");
    require(!conv.items[0].is_writable && conv.items[0].writable_once &&
                conv.items[0].classification == 4u,
            "Protobuf writeOnce/upgradeClassification conversion mismatch");
    const auto resolved =
        ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {}, conv);
    require(resolved[0].isReadable() && !resolved[0].isWriteable() &&
                resolved[0].isWriteOnce() && resolved[0].maxTextLen == 96u &&
                resolved[0].classification == 4u,
            "Resolved Protobuf writeOnce/classification mismatch");
  }

  // 3) SRV: Write vs WriteOnce
  {
    const fs::path srvPath = dir / "write_split.srv";
    {
      std::ofstream out(srvPath, std::ios::binary | std::ios::trunc);
      out << "TypeID = 100\nName = \"book\"\nFlags = {Write}\n"
          << "TypeID = 101\nName = \"plaque\"\nFlags = {WriteOnce}\n";
    }
    const auto srvRes = SrvReader::read(srvPath);
    require(srvRes.success && srvRes.items.size() == 2u, "SRV read failed");
    const auto resolved =
        ItemDefinitionResolver::resolve(ItemDataSource::SRV, srvRes.items, {});
    require(resolved[0].isWriteable() && resolved[0].isReadable() &&
                !resolved[0].isWriteOnce(),
            "SRV Write flag mismatch");
    require(!resolved[1].isWriteable() && resolved[1].isReadable() &&
                resolved[1].isWriteOnce(),
            "SRV WriteOnce must set WriteOnce|CanReadText without CanWriteText");
  }

  // 4) OTB classification + XML writeable="0" override + readable="1" maxtextlen="0" + XML classification
  {
    ServerItemFragment otbBook;
    otbBook.server_id = 1950;
    otbBook.client_id = 2820;
    otbBook.group = ItemGroup::Writeable;
    otbBook.classification = 2;
    otbBook.volume = 20;

    ServerItemFragment otbSign;
    otbSign.server_id = 1431;
    otbSign.client_id = 2020;
    otbSign.group = ItemGroup::None;

    DatResult datRes;
    DatItemFragment d1; d1.id = 2820;
    DatItemFragment d2; d2.id = 2020;
    datRes.items = {d1, d2};

    auto resolved = ItemDefinitionResolver::resolve(
        ItemDataSource::OTB, {otbBook, otbSign}, datRes);
    require(resolved[0].isWriteable() && resolved[0].classification == 2u &&
                resolved[0].containerSize() == 20u,
            "OTB Writeable group must enable isWriteable() and preserve classification/containerSize");

    const fs::path xmlPath = dir / "props_meta.xml";
    {
      std::ofstream out(xmlPath, std::ios::binary | std::ios::trunc);
      out << "<items>"
          << "  <item id=\"1950\" name=\"locked tome\">"
          << "    <attribute key=\"writeable\" value=\"0\" />"
          << "    <attribute key=\"classification\" value=\"3\" />"
          << "  </item>"
          << "  <item id=\"1431\" name=\"engraved sign\">"
          << "    <attribute key=\"readable\" value=\"1\" />"
          << "    <attribute key=\"maxtextlen\" value=\"0\" />"
          << "  </item>"
          << "</items>";
    }
    const auto xmlRes = ItemXmlReader::load(xmlPath);
    require(xmlRes.success && xmlRes.items.size() == 2u, "XML read failed");
    ItemDefinitionResolver::mergeXmlOverride(resolved[0], xmlRes.items[0]);
    ItemDefinitionResolver::mergeXmlOverride(resolved[1], xmlRes.items[1]);
    ItemDefinitionResolver::normalizeResolvedItemTypes(resolved);

    require(!resolved[0].isWriteable() && resolved[0].classification == 3u,
            "XML writeable='0' must override OTB Writeable group and update classification");
    require(resolved[1].isReadable() && resolved[1].maxTextLen == 0u,
            "XML readable='1' with maxtextlen='0' must NOT clear CanReadText");
  }

  // 5) Canonical ItemDefinition::hasCharges() & containerSize()
  {
    ItemType plain;
    require(!plain.hasCharges() && plain.containerSize() == 0u,
            "Plain item must not have charges or container volume");

    ItemType clientCharged;
    clientCharged.flags = ItemFlag::ClientCharges;
    require(clientCharged.hasCharges(), "ClientCharges flag must satisfy hasCharges()");

    ItemType xmlCharged;
    xmlCharged.charges = 5;
    require(xmlCharged.hasCharges(), "charges > 0 must satisfy hasCharges()");

    ItemType extraCharged;
    extraCharged.extra_chargeable = true;
    require(extraCharged.hasCharges(), "extra_chargeable must satisfy hasCharges()");

    ItemType bag;
    bag.volume = 16;
    require(bag.containerSize() == 16u, "containerSize() must equal volume");
  }
}

void testFluidTableMapContainerFormatAndAppSettings(const fs::path &dir) {
  // 1) kValidFluidTypes: 22 unique non-zero fluids matching color_group & name lookup
  std::unordered_set<uint16_t> seenIds;
  for (const auto &entry : kValidFluidTypes) {
    require(entry.id != LIQUID_NONE, "kValidFluidTypes must exclude LIQUID_NONE");
    require(!entry.name.empty(), "Fluid entry must have non-empty name");
    require(seenIds.insert(entry.id).second, "Duplicate fluid ID in kValidFluidTypes");
    require(fluidIdToName(entry.id) == entry.name, "fluidIdToName mismatch");
    require(static_cast<uint8_t>(entry.color_group) ==
                serverFluidToSpritePattern(entry.id),
            "FluidColorGroup must align with serverFluidToSpritePattern()");
  }
  require(seenIds.size() == 22u, "Expected 22 unique fluid types");
  require(fluidIdToName(LIQUID_NONE) == "None", "LIQUID_NONE name mismatch");
  require(fluidIdToName(999u) == "Unknown", "Unknown fluid name mismatch");

  // 2) MapContainerFormat: Otbm default vs Sec set by SecReader
  ChunkedMap newMap;
  newMap.createNew(64, 64, 1098);
  require(newMap.getFormatProfile().container_format == MapContainerFormat::Otbm,
          "New map must default to MapContainerFormat::Otbm");

  const fs::path secDir = dir / "sec_map";
  fs::create_directories(secDir);
  {
    std::ofstream out(secDir / "0001-0001-07.sec", std::ios::binary | std::ios::trunc);
    out << "0-0: Content={100}\n";
  }
  const ItemDefinitionStore store = makeBasicStore();
  ChunkedMap secMap;
  const auto secRes = SecReader::read(secDir, secMap, &store);
  require(secRes.success, "SecReader::read failed: " + secRes.error);
  require(secMap.getFormatProfile().container_format == MapContainerFormat::Sec,
          "SecReader must mark MapFormatProfile::container_format as Sec");

  // 3) AppSettings Wave 0 persisted flags
  AppSettings settings;
  require(settings.doubleClickOpensProperties && settings.warnDuplicateDoorId &&
              settings.useLargeContainerIcons,
          "AppSettings properties defaults must all be true");

  ConfigService cfg;
  cfg.setConfigPath(dir / "props_settings.toml");
  settings.doubleClickOpensProperties = false;
  settings.warnDuplicateDoorId = false;
  settings.useLargeContainerIcons = false;
  settings.saveToConfig(cfg);
  require(cfg.save(), "ConfigService::save failed");

  ConfigService reloadedCfg;
  reloadedCfg.setConfigPath(dir / "props_settings.toml");
  require(reloadedCfg.load(), "ConfigService::load failed");
  AppSettings reloaded;
  reloaded.loadFromConfig(reloadedCfg);
  require(!reloaded.doubleClickOpensProperties && !reloaded.warnDuplicateDoorId &&
              !reloaded.useLargeContainerIcons,
          "AppSettings properties flags did not round-trip via ConfigService");
}

void testHistoryRevisionBumpAndMapPropertiesDelta() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  HistoryManager hist;
  const Position pos{4, 4, 7};

  // 1) HistoryEntry::applySnapshots() must bump map->getRevision() on undo/redo
  hist.beginOperation("Place ground", ActionType::Draw);
  hist.recordTileBefore(pos, map.getTile(pos));
  map.getOrCreateTile(pos)->setGround(std::make_unique<Item>(100));
  map.markChanged();
  hist.endOperation(&map);

  const uint32_t revBeforeUndo = map.getRevision();
  require(!hist.undo(&map).empty(), "Undo tile placement failed");
  const uint32_t revAfterUndo = map.getRevision();
  require(revAfterUndo > revBeforeUndo,
          "HistoryEntry::applySnapshots() must bump map->getRevision() on undo");

  require(!hist.redo(&map).empty(), "Redo tile placement failed");
  require(map.getRevision() > revAfterUndo,
          "HistoryEntry::applySnapshots() must bump map->getRevision() on redo");

  // 2) MapPropertiesDelta: no-op pushes nothing
  map.setDescriptions({"Initial line 1", "Initial line 2"});
  map.setHouseFile("old-house.xml");
  map.setSpawnFile("old-spawn.xml");
  map.setMonsterFile("old-monster.xml");
  map.setNpcFile("old-npc.xml");
  map.setZoneFile("old-zones.xml");
  map.setWaypointFile("old-waypoints.xml");

  const size_t entriesBeforeNoOp = hist.entryCount();
  hist.beginOperation("No-op map props", ActionType::Properties);
  hist.recordMapPropertiesBefore(&map);
  hist.endOperation(&map);
  require(hist.entryCount() == entriesBeforeNoOp,
          "Unchanged MapPropertiesDelta must not push history entry");

  // 3) MapPropertiesDelta: edit + undo + redo across all fields
  hist.beginOperation("Edit map properties", ActionType::Properties);
  hist.recordMapPropertiesBefore(&map);
  map.setDescriptions({"Updated primary", "Initial line 2"});
  map.setHouseFile("new-house.xml");
  map.setSpawnFile("new-spawn.xml");
  map.setMonsterFile("new-monster.xml");
  map.setNpcFile("new-npc.xml");
  map.setZoneFile("new-zones.xml");
  map.setWaypointFile("new-waypoints.xml");
  hist.endOperation(&map);

  require(hist.entryCount() == entriesBeforeNoOp + 1u,
          "MapPropertiesDelta edit must push history entry");

  require(!hist.undo(&map).empty(), "Undo MapPropertiesDelta failed");
  require(map.getDescriptions() ==
              std::vector<std::string>({"Initial line 1", "Initial line 2"}) &&
              map.getHouseFile() == "old-house.xml" &&
              map.getSpawnFile() == "old-spawn.xml" &&
              map.getMonsterFile() == "old-monster.xml" &&
              map.getNpcFile() == "old-npc.xml" &&
              map.getZoneFile() == "old-zones.xml" &&
              map.getWaypointFile() == "old-waypoints.xml",
          "Undo MapPropertiesDelta did not restore all map properties");

  require(!hist.redo(&map).empty(), "Redo MapPropertiesDelta failed");
  require(map.getDescriptions() ==
              std::vector<std::string>({"Updated primary", "Initial line 2"}) &&
              map.getHouseFile() == "new-house.xml" &&
              map.getSpawnFile() == "new-spawn.xml" &&
              map.getMonsterFile() == "new-monster.xml" &&
              map.getNpcFile() == "new-npc.xml" &&
              map.getZoneFile() == "new-zones.xml" &&
              map.getWaypointFile() == "new-waypoints.xml",
          "Redo MapPropertiesDelta did not re-apply all map properties");
}

} // namespace

int main() {
  try {
    TestHarness::ScopedTempDir tmp("tme-properties-domain-io-tests");
    testItemDurationPodiumAndTransparentLookup();
    testOtbmPodiumAndDurationV1ToV5(tmp.path);
    testBe4Float32VsDouble64AndInvalidGenericAttrs(tmp.path);
    testItemDefinitionMetadataAndResolver(tmp.path);
    testFluidTableMapContainerFormatAndAppSettings(tmp.path);
    testHistoryRevisionBumpAndMapPropertiesDelta();
    std::cout << "PropertiesDomainIoTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PropertiesDomainIoTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
