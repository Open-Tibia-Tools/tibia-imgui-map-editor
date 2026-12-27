#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/ItemXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Protobuf/AppearancesCodec.h"
#include "IO/Protobuf/ProtobufToDatConverter.h"
#include "IO/SpawnXmlReader.h"
#include "IO/SpawnXmlWriter.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/ItemDefinitionResolver.h"
#include "Services/Map/MapParityTypes.h"
#include "Services/Map/MapSavingService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Panels/MapPropertiesPanel.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace ServerParityMatrixExtra {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Services;
using namespace MapEditor::UI;

inline void requireCheck(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

inline void writeFileStr(const fs::path &p, const std::string &content) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  requireCheck(out.is_open(), "Failed to write file: " + Utils::fromUtf8Path(p));
  out << content;
}

inline std::string readFileStr(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
}

inline Tile *putGroundTile(ChunkedMap &map, const ItemDefinitionStore &store,
                           Position pos, uint32_t gid = 100u) {
  Tile *t = map.getOrCreateTile(pos);
  t->emplaceGround(gid, store.getItemTypeByServerId(gid));
  return t;
}

// 5) Deleted-tile bound <monsters> cleanup (UnifiedTfsSpawnCodec Polish Fix 1C)
inline void testDeletedTileBoundMonstersCleanup(
    const fs::path &root, const ItemDefinitionStore &store) {
  const fs::path in_xml = root / "deleted_tile_monsters_in.xml";
  writeFileStr(
      in_xml,
      R"xml(<?xml version="1.0" encoding="UTF-8"?>
<spawns>
  <spawn centerx="100" centery="100" centerz="7" radius="10">
    <monsters x="2" y="0" spawntime="60">
      <monster name="DeletedTileOrc" chance="100"/>
    </monsters>
    <monsters x="4" y="0" spawntime="60">
      <monster name="DeletedCreatureOrc" chance="100"/>
    </monsters>
    <monsters x="6" y="0" spawntime="60">
      <monster name="UnboundTileOrc" chance="100"/>
    </monsters>
    <monsters x="8" y="0" spawntime="60">
      <monster name="LiveBoundOrc" chance="100"/>
    </monsters>
  </spawn>
</spawns>)xml");

  ChunkedMap map;
  map.createNew(256, 256, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  putGroundTile(map, store, {100, 100, 7});
  putGroundTile(map, store, {102, 100, 7}); // will be deleted completely
  putGroundTile(map, store, {104, 100, 7}); // creature will be removed
  // (106, 100, 7) intentionally absent -> group remains unbound
  putGroundTile(map, store, {108, 100, 7}); // stays live

  const auto r = SpawnXmlReader::read(in_xml, map, SpawnKindFilter::All);
  requireCheck(r.success && r.monster_groups_loaded == 4,
               "Expected 4 <monsters> groups loaded");

  requireCheck(map.removeTile({102, 100, 7}) != nullptr,
               "removeTile(102,100,7) failed");
  map.getTile({104, 100, 7})->removeCreature();

  const fs::path out_xml = root / "deleted_tile_monsters_out.xml";
  SpawnWriteOptions wopts;
  wopts.filter = SpawnKindFilter::All;
  wopts.rules = resolveFormatRules(map.getFormatProfile());
  const auto w = SpawnXmlWriter::write(out_xml, map, wopts);
  requireCheck(w.success, "UnifiedTfsSpawnCodec write failed: " + w.error);

  const std::string xml = readFileStr(out_xml);
  requireCheck(xml.find("DeletedTileOrc") == std::string::npos,
               "Deleting a tile must NOT leave a stale bound <monsters> block");
  requireCheck(xml.find("DeletedCreatureOrc") == std::string::npos,
               "Removing a creature must NOT leave a stale bound <monsters> block");
  requireCheck(xml.find("UnboundTileOrc") != std::string::npos &&
                   xml.find("LiveBoundOrc") != std::string::npos,
               "Unbound and live bound <monsters> blocks must be preserved");
}

// 6) Bidirectional Cross-Family Save Converted Copy (TFS <-> Canary)
//    with remap_fluid_subtypes + fresh sidecars + source untouched
inline void testCrossFamilyConvertedCopyBidirectional(
    const fs::path &root, const ItemDefinitionStore &tfs_store,
    const ItemDefinitionStore &canary_store) {
  const auto codecs = ZoneCodecRegistry::createDefault();
  ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems(tfs_store.getItemTypes());
  MapSavingService saver(&cd, nullptr, &codecs);

  ClientVersion cvCanary(1u, 1525u, "15.25", 4u);
  cvCanary.setDataSource(ItemDataSource::Protobuf);
  cvCanary.setOtbMajor(4u);

  ClientVersion cvTfs(2u, 1098u, "10.98", 57u);
  cvTfs.setDataSource(ItemDataSource::OTB);
  cvTfs.setOtbMajor(3u);

  // 6A) Canary -> TFS (ToServer + remap_fluid_subtypes + fresh TFS sidecars)
  ChunkedMap canary_src;
  canary_src.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4,
                       "CanarySrc");
  canary_src.setFormatProfile(resolveDefaultMapFormatProfile(cvCanary));
  canary_src.setHouseFile("canary_orig-house.xml");
  canary_src.setMonsterFile("canary_orig-monster.xml");
  canary_src.setNpcFile("canary_orig-npc.xml");
  canary_src.setZoneFile("canary_orig-zones.xml");

  auto h = std::make_unique<House>(7);
  h->name = "Canary Villa";
  h->addTile({10, 10, 7});
  canary_src.addHouse(std::move(h));

  Tile *ct = putGroundTile(canary_src, canary_store, {10, 10, 7}, 3100u);
  ct->setHouseId(7);
  auto cvial = std::make_unique<Item>(2874, SequentialFluids::kBlood); // 5 -> TFS 2
  cvial->setType(canary_store.getItemTypeByServerId(2874));
  ct->addItemDirect(std::move(cvial));
  auto cwine = std::make_unique<Item>(2874, SequentialFluids::kWine); // 2 -> TFS 15
  cwine->setType(canary_store.getItemTypeByServerId(2874));
  ct->addItemDirect(std::move(cwine));
  ct->setSpawn(std::make_unique<Spawn>(Position{10, 10, 7}, 2, SpawnKind::Monster));
  ct->setCreature(std::make_unique<Creature>("Orc", 5, 0, false));

  const fs::path tfs_out = root / "conv_to_tfs.otbm";
  const auto res_to_tfs = saver.saveConvertedCopy(
      tfs_out, canary_src,
      ConvertedCopyOptions{
          .target_profile = resolveDefaultMapFormatProfile(cvTfs),
          .target_items_major = 3u,
          .target_items_minor = 57u,
          .client_version = &cvTfs,
          .conversion_mode = MapSavingService::resolveConversionMode(
              ServerFamily::Canary, ServerFamily::Tfs),
          .remap_fluid_subtypes = true,
      });
  requireCheck(res_to_tfs.success && res_to_tfs.items_converted >= 3u &&
                   res_to_tfs.items_skipped == 0u,
               "Canary -> TFS saveConvertedCopy failed: " + res_to_tfs.error);
  requireCheck(fs::exists(root / "conv_to_tfs-house.xml") &&
                   fs::exists(root / "conv_to_tfs-spawn.xml") &&
                   !fs::exists(root / "conv_to_tfs-npc.xml") &&
                   !fs::exists(root / "conv_to_tfs-zones.xml") &&
                   !fs::exists(root / "canary_orig-house.xml"),
               "Canary -> TFS converted copy sidecars leaked or missing");
  requireCheck(canary_src.getTile({10, 10, 7})->getItem(0)->getSubtype() ==
                   SequentialFluids::kBlood,
               "Canary -> TFS converted copy mutated source map");

  const auto rd_tfs = OtbmReader::read(tfs_out, &tfs_store);
  requireCheck(rd_tfs.success && rd_tfs.map != nullptr,
               "Reloading converted TFS map failed");
  const Tile *lt = rd_tfs.map->getTile({10, 10, 7});
  requireCheck(lt && lt->getGround()->getServerId() == 100u &&
                   lt->getItemCount() == 2u &&
                   lt->getItem(0)->getServerId() == 2006u &&
                   lt->getItem(0)->getSubtype() == LIQUID_BLOOD &&
                   lt->getItem(1)->getSubtype() == LIQUID_WINE,
               "Canary -> TFS IDs and fluid remapping (Blood 5->2, Wine 2->15) mismatch");

  // 6B) TFS -> Canary (ToClient + remap_fluid_subtypes + fresh Canary sidecars)
  const fs::path canary_out = root / "conv_back_canary.otbm";
  const auto res_to_canary = saver.saveConvertedCopy(
      canary_out, *rd_tfs.map,
      ConvertedCopyOptions{
          .target_profile = resolveDefaultMapFormatProfile(cvCanary),
          .target_items_major = 4u,
          .target_items_minor = 4u,
          .client_version = &cvCanary,
          .conversion_mode = MapSavingService::resolveConversionMode(
              ServerFamily::Tfs, ServerFamily::Canary),
          .remap_fluid_subtypes = true,
      });
  requireCheck(res_to_canary.success && res_to_canary.items_converted >= 3u &&
                   fs::exists(root / "conv_back_canary-zones.xml"),
               "TFS -> Canary saveConvertedCopy failed: " + res_to_canary.error);
  const auto rd_can = OtbmReader::read(canary_out, &canary_store);
  requireCheck(rd_can.success && rd_can.map != nullptr,
               "Reloading converted Canary map failed");
  const Tile *lc = rd_can.map->getTile({10, 10, 7});
  requireCheck(lc && lc->getGround()->getServerId() == 3100u &&
                   lc->getItemCount() == 2u &&
                   lc->getItem(0)->getServerId() == 2874u &&
                   lc->getItem(0)->getSubtype() == SequentialFluids::kBlood &&
                   lc->getItem(1)->getSubtype() == SequentialFluids::kWine,
               "TFS -> Canary IDs and fluid remapping (Blood 2->5, Wine 15->2) mismatch");
}

// 7) P2-04: ItemType::isContainer() for depots, rewardchests, and containers
inline void testP204ItemTypeIsContainer(const fs::path &root) {
  const fs::path xml_path = root / "p204_containers.xml";
  writeFileStr(
      xml_path,
      R"xml(<items>
  <item id="2589" name="depot chest"><attribute key="type" value="depot"/></item>
  <item id="21584" name="reward chest"><attribute key="type" value="rewardchest"/></item>
  <item id="1987" name="bag"><attribute key="type" value="container"/></item>
  <item id="2590" name="plain locker"><attribute key="type" value="depot"/></item>
</items>)xml");
  const auto xml_res = ItemXmlReader::load(xml_path);
  requireCheck(xml_res.success && xml_res.items.size() == 4u,
               "P2-04 fixture XML failed to load");

  ServerItemFragment otb_depot{};
  otb_depot.server_id = 2589u;
  otb_depot.client_id = 3502u;
  otb_depot.group = ItemGroup::Container;
  ServerItemFragment otb_reward{};
  otb_reward.server_id = 21584u;
  otb_reward.client_id = 19250u;
  otb_reward.group = ItemGroup::None;
  ServerItemFragment otb_bag{};
  otb_bag.server_id = 1987u;
  otb_bag.client_id = 2853u;
  otb_bag.group = ItemGroup::None;

  auto resolved = ItemDefinitionResolver::resolve(
      ItemDataSource::OTB, {otb_depot, otb_reward, otb_bag}, {});
  for (size_t i = 0; i < 3u; ++i) {
    ItemDefinitionResolver::mergeXmlOverride(resolved[i], xml_res.items[i]);
  }
  ItemDefinitionResolver::normalizeResolvedItemTypes(resolved);
  requireCheck(resolved[0].isDepot() && resolved[0].isContainer(),
               "P2-04: OTB Container depot must satisfy isDepot() && isContainer()");
  requireCheck(resolved[1].isContainer() && resolved[1].group == ItemGroup::Container,
               "P2-04: XML type='rewardchest' must satisfy isContainer()");
  requireCheck(resolved[2].isContainer() && resolved[2].group == ItemGroup::Container,
               "P2-04: XML type='container' must satisfy isContainer()");

  ProtobufAppearancesDocument doc;
  ProtobufAppearance app;
  app.id = 2590u;
  ProtobufFrameGroup fg;
  fg.fixedFrameGroup = PbFixedFrameGroup::ObjectInitial;
  fg.spriteInfo = ProtobufSpriteInfo{.spriteIds = {1u}};
  app.frameGroups.push_back(std::move(fg));
  ProtobufAppearanceFlags pf;
  pf.container = true;
  app.flags = pf;
  doc.objects.push_back(std::move(app));
  const auto pb_dat = ProtobufToDatConverter::convert(doc);
  auto pb_res = ItemDefinitionResolver::resolve(ItemDataSource::Protobuf, {}, pb_dat);
  ItemDefinitionResolver::mergeXmlOverride(pb_res[0], xml_res.items[3]);
  ItemDefinitionResolver::normalizeResolvedItemTypes(pb_res);
  requireCheck(pb_res.size() == 1u && pb_res[0].isDepot() && pb_res[0].isContainer(),
               "P2-04: Protobuf container depot must satisfy isDepot() && isContainer()");
}

// 8) MapPropertiesPanel unlocks spawn_mode / zone_system_id when lock_workspace_intent && id_space_changed
inline void testMapFormatOptionsUnlockOnIdSpaceChanged() {
  using PropertiesUiTestSupport::clickScreenPos;
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 1200.0f));

  MapPropertiesPanel panel;
  Services::Properties::MapMetadataSummary meta;
  meta.map_name = "test";
  meta.client_version_name = "10.98";
  meta.map_width = 64;
  meta.map_height = 64;

  auto makeMismatchedCanaryEdit = []() {
    Services::Properties::MapPropertyEdit e{};
    e.server_family = ServerFamily::Canary;
    e.otbm_version = OtbmVersion::V5;
    e.items_major = 4u;
    e.items_minor = 4u;
    e.compress_gzip = true; // override so ResetFormat button is enabled
    e.use_attribute_map = true;
    e.spawn_mode = SpawnStorageMode::Unified;
    e.spawn_codec_id = std::string(SpawnCodecs::kTfsUnified);
    e.zone_system_id.clear();
    e.fluid_mapping = FluidMapping::Canary;
    return e;
  };

  auto runAndClickReset = [&](Services::Properties::MapPropertyEdit &edit,
                              bool id_space_changed) {
    FormatChangeAnalysis analysis{};
    analysis.id_space_changed = id_space_changed;
    const MapPropertiesPanel::RenderOptions opts{
        .lock_workspace_intent = true,
        .format_analysis = &analysis,
    };

    auto step = [&]() {
      TestHarness::runImGuiFrame([&]() {
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f));
        ImGui::SetNextWindowSize(ImVec2(900.0f, 1100.0f));
        ImGui::SetNextWindowFocus();
        ImGui::Begin("##UnlockMatrixPanel");
        (void)panel.render(edit, meta, opts);
        ImGui::End();
      });
    };

    step();
    ImGuiWindow *left = PropertiesUiTestSupport::findWindowContaining("MapPropsLeft");
    requireCheck(left != nullptr, "MapPropsLeft child window not found");
    const ImGuiID hdr_id = left->GetID("MapPropsFormatOpts");
    left->StateStorage.SetInt(hdr_id, 1);
    step();

    ImGuiContext &g = *ImGui::GetCurrentContext();
    const ImGuiID scope_id = ImHashStr("MapPropsFormatOptions", 0, left->ID);
    const ImGuiID reset_scope_id = ImHashStr("ResetFormat", 0, scope_id);
    const ImGuiID target_btn_id =
        ImHashStr(ICON_FA_ROTATE_LEFT, 0, reset_scope_id);

    bool clicked_reset = false;
    const float rx = left->WorkRect.Max.x - ImGui::GetFrameHeight() * 0.5f;
    for (float ry = left->WorkRect.Min.y + 120.0f;
         ry < left->WorkRect.Max.y - 10.0f; ry += 6.0f) {
      g.IO.AddMousePosEvent(rx, ry);
      step();
      if (g.HoveredId == target_btn_id) {
        clickScreenPos(step, rx, ry);
        clicked_reset = true;
        break;
      }
    }
    requireCheck(clicked_reset,
                 "Failed to locate and click ResetFormat button in MapPropertiesPanel");
  };

  // Case A: lock_workspace_intent=true, id_space_changed=false -> keeps spawn/zone LOCKED
  auto locked_edit = makeMismatchedCanaryEdit();
  runAndClickReset(locked_edit, false);
  requireCheck(!locked_edit.compress_gzip &&
                   locked_edit.spawn_mode == SpawnStorageMode::Unified &&
                   locked_edit.zone_system_id.empty(),
               "When id_space_changed==false, lock_workspace_intent must keep spawn_mode & zone_system_id locked");

  // Case B: lock_workspace_intent=true, id_space_changed=true -> UNLOCKS spawn/zone!
  auto unlocked_edit = makeMismatchedCanaryEdit();
  runAndClickReset(unlocked_edit, true);
  requireCheck(!unlocked_edit.compress_gzip &&
                   unlocked_edit.spawn_mode == SpawnStorageMode::SplitMonsterNpc &&
                   unlocked_edit.zone_system_id == ZoneSystems::kCanary,
               "When id_space_changed==true, MapPropertiesPanel must unlock spawn_mode & zone_system_id");
}

} // namespace ServerParityMatrixExtra
