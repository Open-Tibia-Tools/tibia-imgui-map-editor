#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include "Tests/PaletteModalDrainTests.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/Theme.h"
#include "UI/DTOs/SelectedMapInfo.h"
#include "UI/Dialogs/EditTownDialog.h"
#include "UI/Dialogs/NewMapDialog.h"
#include "UI/Dialogs/Startup/SelectedMapPanel.h"
#include "UI/Panels/NewMapPanel.h"
#include "UI/Panels/Zones/CanaryZonePanelView.h"
#include "UI/Panels/Zones/ZonePanelRegistry.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/MapFormatOptionsWidget.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::UI;
using namespace MapEditor::UI::Properties;
using PropertiesUiTestSupport::clickScreenPos;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::sendKey;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

bool isPureAscii(std::string_view s) noexcept {
  for (unsigned char ch : s) {
    if (ch > 0x7Fu) {
      return false;
    }
  }
  return true;
}

void testMapFormatOptionsWidgetLogicAndRender() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));

  ClientVersion tfs1098(1, 1098, "10.98", 57);
  tfs1098.setDataSource(ItemDataSource::OTB);
  tfs1098.setOtbMajor(3);
  tfs1098.setMapVersionsSupported({2u});

  ClientVersion canary1530(2, 1530, "15.30", 4);
  canary1530.setDataSource(ItemDataSource::Protobuf);
  canary1530.setOtbMajor(4);
  canary1530.setMapVersionsSupported({2u, 4u});

  ClientVersion srv770(3, 770, "7.7-srv", 0);
  srv770.setDataSource(ItemDataSource::SRV);
  srv770.setMapVersionsSupported({0u});

  // 1. Exact 1-line summary bar formatting (ASCII-safe 3-family labels)
  const MapFormatDefaults tfs_def =
      MapFormatOptionsWidget::resolveDefaultsForClient(tfs1098);
  const std::string tfs_line = MapFormatOptionsWidget::formatSummaryLine(
      tfs_def.profile, tfs1098.getVersion(), tfs_def.items_major,
      tfs_def.items_minor);
  require(tfs_line ==
              "TFS (10.98) | OTBM v3 | Items 3.57 | Unified Spawns | No Zones | Uncompressed",
          "TFS 10.98 summary line mismatch: " + tfs_line);
  require(isPureAscii(tfs_line), "TFS summary line must be ASCII-safe");

  const MapFormatDefaults canary_def =
      MapFormatOptionsWidget::resolveDefaultsForClient(canary1530);
  const std::string canary_line = MapFormatOptionsWidget::formatSummaryLine(
      canary_def.profile, canary1530.getVersion(), canary_def.items_major,
      canary_def.items_minor);
  require(canary_line ==
              "Canary (15.30) | OTBM v5 | Items 4.4 | Split Spawns | Canary Zones | AttrMap 128 | Uncompressed",
          "Canary 15.30 summary line mismatch: " + canary_line);
  require(isPureAscii(canary_line), "Canary summary line must be ASCII-safe");

  const MapFormatDefaults crystal_def = MapFormatOptionsWidget::resolveDefaults(
      ServerFamily::Crystal, &canary1530);
  const std::string crystal_line = MapFormatOptionsWidget::formatSummaryLine(
      crystal_def.profile, 1530u, crystal_def.items_major, crystal_def.items_minor);
  require(crystal_line ==
              "Crystal (15.30) | OTBM v5 | Items 4.4 | Split Spawns | Canary Zones | Strict 9-Attr | GZIP",
          "Crystal-family summary line mismatch: " + crystal_line);

  // 2. Override detection & ADR-05 workspace lock behavior
  const MapFormatOptionsContext canary_ctx{.client_version = &canary1530};
  require(!MapFormatOptionsWidget::hasCustomOverrides(
              canary_def.profile, canary_def.items_major,
              canary_def.items_minor, canary_ctx),
          "Fresh Canary defaults must report hasCustomOverrides()==false");

  MapFormatProfile overridden = canary_def.profile;
  overridden.source = FormatDetectionSource::ExplicitUser;
  require(!MapFormatOptionsWidget::hasCustomOverrides(
              overridden, canary_def.items_major, canary_def.items_minor,
              canary_ctx),
          "Changing FormatDetectionSource alone must not count as override");

  overridden.compress_gzip = true;
  overridden.use_attribute_map = false;
  uint32_t major = 0u;
  uint32_t minor = 0u;
  require(MapFormatOptionsWidget::hasCustomOverrides(overridden, major, minor,
                                                     canary_ctx),
          "Modified GZIP/AttrMap/items must trigger hasCustomOverrides()");

  // ADR-05: lock_workspace_intent locks ONLY spawn_mode & zone_system_id
  MapFormatOptionsContext locked_ctx = canary_ctx;
  locked_ctx.lock_workspace_intent = true;
  overridden.spawn_mode = SpawnStorageMode::Unified;
  overridden.spawn_codec_id = std::string(SpawnCodecs::kTfsUnified);
  overridden.zone_system_id = std::string(ZoneSystems::kTfs);
  require(MapFormatOptionsWidget::resetToDefaults(overridden, major, minor,
                                                  locked_ctx),
          "resetToDefaults must report change");
  require(!overridden.compress_gzip && overridden.use_attribute_map &&
              major == 4u && minor == 4u &&
              overridden.spawn_mode == SpawnStorageMode::Unified &&
              overridden.zone_system_id == ZoneSystems::kTfs,
          "resetToDefaults must reset unlocked fields and preserve workspace-locked spawn/zone");
  require(!MapFormatOptionsWidget::hasCustomOverrides(overridden, major, minor,
                                                      locked_ctx),
          "Workspace-locked spawn/zone differences must not flag custom override");

  // Detected fluid mapping from items.xml respected on matching family
  const MapFormatDefaults detected_tfs =
      MapFormatOptionsWidget::resolveDefaultsForClient(tfs1098,
                                                       FluidMapping::Srv);
  require(detected_tfs.profile.fluid_mapping == FluidMapping::Srv,
          "resolveDefaultsForClient must honor detected_fluid");

  // 3. Headless ImGui render across warning paths + clicking Reset icon button
  MapFormatOptionsWidget widget;
  const auto zone_reg = ZonePanelRegistry::createDefault();

  MapFormatProfile tfs_warn = tfs_def.profile;
  tfs_warn.otbm_version = OtbmVersion::V1;
  tfs_warn.compress_gzip = true;
  tfs_warn.zone_system_id = std::string(ZoneSystems::kCanary);
  uint32_t tfs_maj = 2u, tfs_min = 0u;
  ImVec2 reset_btn_center{};
  bool reset_modified = false;
  auto stepTfs = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(460.0f, 540.0f), ImGuiCond_Always);
      ImGui::Begin("##FormatOptsTfsTest");
      const ImVec2 win_min = ImGui::GetCursorScreenPos();
      const float fh = ImGui::GetFrameHeight();
      reset_btn_center = ImVec2(win_min.x + ImGui::GetContentRegionAvail().x - fh * 0.5f,
                                win_min.y + fh * 0.5f);
      reset_modified |= widget.render(
          tfs_warn, tfs_maj, tfs_min,
          {.client_version = &tfs1098, .zone_registry = &zone_reg, .id_scope = "TfsWarnTest"});
      ImGui::End();
    });
  };
  stepTfs();
  clickScreenPos(stepTfs, reset_btn_center.x, reset_btn_center.y);
  require(reset_modified && tfs_warn.otbm_version == OtbmVersion::V3 &&
              !tfs_warn.compress_gzip && tfs_warn.zone_system_id.empty() &&
              tfs_maj == 3u && tfs_min == 57u,
          "Clicking Reset square icon button must restore TFS 10.98 defaults");

  MapFormatProfile canary_warn = canary_def.profile;
  canary_warn.otbm_version = OtbmVersion::V6;
  canary_warn.use_attribute_map = false;
  canary_warn.compress_gzip = true;
  uint32_t c_maj = 0u, c_min = 0u;
  MapFormatDefaults srv_def = MapFormatOptionsWidget::resolveDefaultsForClient(srv770);
  runImGuiFrame([&]() {
    ImGui::SetNextWindowSize(ImVec2(460.0f, 540.0f), ImGuiCond_Always);
    ImGui::Begin("##FormatOptsCanaryTest");
    (void)widget.render(canary_warn, c_maj, c_min,
                        {.client_version = &canary1530, .zone_registry = &zone_reg,
                         .id_scope = "CanaryWarnTest"});
    (void)widget.render(srv_def.profile, srv_def.items_major, srv_def.items_minor,
                        {.client_version = &srv770, .id_scope = "SrvTest"});
    ImGui::End();
  });
}

void testNewMapPanelAndDialogFlow() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));

  ClientVersionRegistry reg;
  ClientVersion tfs(1, 1098, "10.98", 57);
  tfs.setDataSource(ItemDataSource::OTB);
  tfs.setOtbMajor(3);
  tfs.setMapVersionsSupported({2u});
  ClientVersion canary(2, 1530, "15.30", 4);
  canary.setDataSource(ItemDataSource::Protobuf);
  canary.setOtbMajor(4);
  canary.setMapVersionsSupported({2u, 4u});
  require(reg.addClient(tfs) && reg.addClient(canary), "addClient failed");

  // Workspace lock preserves spawn/zones while allowing compress_gzip/use_attribute_map
  NewMapPanel::State locked_state;
  locked_state.lock_format_to_workspace = true;
  locked_state.format_profile.spawn_mode = SpawnStorageMode::Unified;
  locked_state.format_profile.spawn_codec_id =
      std::string(SpawnCodecs::kTfsUnified);
  locked_state.format_profile.zone_system_id = std::string(ZoneSystems::kTfs);
  NewMapPanel::applyClientVersion(locked_state, canary);
  require(locked_state.format_profile.server_family == ServerFamily::Canary &&
              locked_state.format_profile.use_attribute_map &&
              locked_state.format_profile.spawn_mode ==
                  SpawnStorageMode::Unified &&
              locked_state.format_profile.zone_system_id == ZoneSystems::kTfs,
          "Locked workspace NewMapPanel must preserve spawn/zone while updating family/attrmap");

  // Headless NewMapDialog smoke + 4-family Server Family / Zones / Compression defaults
  NewMapDialog dlg;
  dlg.initialize(&reg);
  bool confirmed = false;
  NewMapPanel::State confirmed_state{};
  dlg.setOnConfirm([&](const NewMapPanel::State &st) {
    confirmed = true;
    confirmed_state = st;
  });
  dlg.show();

  NewMapPanel::applyClientVersion(dlg.getStateMutable(), tfs);
  require(dlg.getState().format_profile.server_family == ServerFamily::Tfs &&
              dlg.getState().format_profile.zone_system_id.empty() &&
              !dlg.getState().format_profile.compress_gzip &&
              !dlg.getState().format_profile.use_attribute_map,
          "TFS default in NewMapPanel must have Zones=None, GZIP=OFF, AttrMap=OFF");

  NewMapPanel::applyClientVersion(dlg.getStateMutable(), canary);
  require(dlg.getState().format_profile.server_family == ServerFamily::Canary &&
              dlg.getState().format_profile.zone_system_id == ZoneSystems::kCanary &&
              !dlg.getState().format_profile.compress_gzip &&
              dlg.getState().format_profile.use_attribute_map,
          "Canary default in NewMapPanel must have Zones=Canary, GZIP=OFF, AttrMap=ON");

  NewMapPanel::applyServerFamily(dlg.getStateMutable(), ServerFamily::Crystal, &canary);
  require(dlg.getState().format_profile.server_family == ServerFamily::Crystal &&
              dlg.getState().format_profile.zone_system_id == ZoneSystems::kCanary &&
              dlg.getState().format_profile.compress_gzip &&
              !dlg.getState().format_profile.use_attribute_map &&
              dlg.getState().items_major == 4u && dlg.getState().items_minor == 4u,
          "Crystal default in NewMapPanel must have Zones=Canary, GZIP=ON, AttrMap=OFF, items 4.4");

  NewMapPanel::applyServerFamily(dlg.getStateMutable(), ServerFamily::Srv, &tfs);
  require(dlg.getState().format_profile.server_family == ServerFamily::Srv &&
              dlg.getState().format_profile.zone_system_id.empty() &&
              !dlg.getState().format_profile.compress_gzip,
          "SRV default in NewMapPanel must have Zones=None, GZIP=OFF");

  NewMapPanel::applyServerFamily(dlg.getStateMutable(), ServerFamily::Crystal, &canary);

  bool modal_open = false;
  runImGuiFrame([&]() {
    dlg.render();
    modal_open = ImGui::IsPopupOpen("New Map##EditorModal");
  });
  require(dlg.isVisible() && modal_open,
          "NewMapDialog must open modal popup cleanly");

  // Pressing Esc closes NewMapDialog without invoking onConfirm
  sendKey(ImGuiKey_Escape, true);
  runImGuiFrame([&]() { dlg.render(); });
  sendKey(ImGuiKey_Escape, false);
  require(!dlg.isVisible() && !confirmed,
          "Esc must dismiss NewMapDialog without firing onConfirm");
  (void)confirmed_state;
}

void testSelectedMapInfoAndPanel() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));

  // OTBM V6 displayOtbmVersion()
  SelectedMapInfo v6{};
  v6.valid = true;
  v6.name = "crystal_v6";
  v6.otbm_version = toRawOtbmVersion(OtbmVersion::V6);
  v6.items_major_version = 4u;
  v6.items_minor_version = 4u;
  v6.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  require(v6.displayOtbmVersion() == 6u,
          "SelectedMapInfo::displayOtbmVersion() must return 6 for V6 (raw=5)");

  SelectedMapInfo gz_v5{};
  gz_v5.valid = true;
  gz_v5.name = "world";
  gz_v5.otbm_version = toRawOtbmVersion(OtbmVersion::V5);
  gz_v5.is_compressed = true;
  gz_v5.monster_file = "world-monster.xml";
  gz_v5.npc_file = "world-npc.xml";
  gz_v5.zone_file = "world-zones.xml";

  SelectedMapInfo tfs_map{};
  tfs_map.valid = true;
  tfs_map.name = "tfs_world";
  tfs_map.otbm_version = toRawOtbmVersion(OtbmVersion::V3);
  tfs_map.items_major_version = 3u;
  tfs_map.items_minor_version = 57u;
  tfs_map.spawn_mode = SpawnStorageMode::Unified;

  SelectedMapInfo sec{};
  sec.valid = true;
  sec.is_sec = true;
  sec.name = "..\\legacy\\sec";

  SelectedMapPanel panel;
  for (const SelectedMapInfo &info : {gz_v5, v6, tfs_map, sec, SelectedMapInfo{}}) {
    panel.setMapInfo(info);
    runImGuiFrame([&]() {
      ImGui::SetNextWindowSize(ImVec2(320.0f, 520.0f), ImGuiCond_Always);
      ImGui::Begin("##SelectedMapPanelSmoke");
      panel.render();
      ImGui::End();
    });
  }
}

void testFluidMappingAndPodiumSectionParity() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  {
    ItemType vial{};
    vial.server_id = 2006;
    vial.client_id = 2006;
    vial.name = "vial";
    vial.group = ItemGroup::Fluid;
    fx.addItemTypeIfMissing(std::move(vial));

    ItemType pod{};
    pod.server_id = 35973;
    pod.client_id = 35973;
    pod.name = "podium of renown";
    pod.item_type = ItemTypeEnum::Podium;
    fx.addItemTypeIfMissing(std::move(pod));

    ItemType tantugly{};
    tantugly.server_id = 35105;
    tantugly.client_id = 35105;
    tantugly.name = "tantugly statue";
    fx.addItemTypeIfMissing(std::move(tantugly));
    fx.cd.rebuildItemIndexes();
  }

  // P0-07: inputFluidType renders cleanly under TFS, Canary, and SRV dialects
  for (FluidMapping mapping :
       {FluidMapping::Tfs, FluidMapping::Canary, FluidMapping::Srv}) {
    uint16_t fluid = (mapping == FluidMapping::Canary) ? 19u : 2u;
    runImGuiFrame([&]() {
      ImGui::SetNextWindowSize(ImVec2(320.0f, 200.0f), ImGuiCond_Always);
      ImGui::Begin("##FluidDialectRender");
      (void)inputFluidType("##Fluid", fluid, true, mapping);
      ImGui::End();
    });
  }

  // P0-05: Podium capabilities & default direction across Canary (attr 128),
  // Canary strict (Crystal), and TFS 10.98
  ChunkedMap canary_map;
  canary_map.createNew(32, 32, 1530, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  canary_map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .use_attribute_map = true,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .fluid_mapping = FluidMapping::Canary});

  ChunkedMap crystal_map;
  crystal_map.createNew(32, 32, 1530, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  crystal_map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Crystal,
      .otbm_version = OtbmVersion::V5,
      .compress_gzip = true,
      .use_attribute_map = false,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .fluid_mapping = FluidMapping::Canary});

  ChunkedMap tfs_map;
  tfs_map.createNew(32, 32, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  tfs_map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Tfs,
      .otbm_version = OtbmVersion::V3,
      .fluid_mapping = FluidMapping::Tfs});

  auto pod_item = fx.makeItem(35973);
  const auto canary_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *pod_item, nullptr, &fx.cd.getItemDefinitionStore(), canary_map);
  const auto crystal_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *pod_item, nullptr, &fx.cd.getItemDefinitionStore(), crystal_map);
  const auto tfs_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *pod_item, nullptr, &fx.cd.getItemDefinitionStore(), tfs_map);

  require(canary_caps.is_podium && canary_caps.podium_supports_look_type_ex &&
              canary_caps.default_podium_direction == 2u &&
              canary_caps.fluid_mapping == FluidMapping::Canary,
          "Canary attr-128 podium caps mismatch");
  require(!crystal_caps.is_podium && crystal_caps.podium_omitted_by_format &&
              !crystal_caps.podium_omitted_reason.empty(),
          "Crystal strict podium caps must expose podium_omitted_reason");
  require(tfs_caps.is_podium && !tfs_caps.podium_supports_look_type_ex &&
              tfs_caps.default_podium_direction == 0u &&
              tfs_caps.fluid_mapping == FluidMapping::Tfs,
          "TFS 10.98 podium caps mismatch");

  const PodiumData canary_default_pod =
      defaultPodiumForCapabilities(canary_caps);
  const PodiumData tfs_default_pod = defaultPodiumForCapabilities(tfs_caps);
  require(canary_default_pod.direction == 2u && canary_default_pod.show_platform,
          "Canary default podium must face South (2) with show_platform=true");
  require(tfs_default_pod.direction == 0u && tfs_default_pod.show_platform,
          "TFS default podium must face North (0) with show_platform=true");

  // Full + compact render with Tantugly look_type_ex = 35105 and omitted reason
  ItemPropertyEdit canary_edit = PropertyPlanner::readItemProperties(*pod_item);
  canary_edit.podium = canary_default_pod;
  canary_edit.podium->look_type_ex = 35105u;

  ItemPropertyEdit crystal_edit = PropertyPlanner::readItemProperties(*pod_item);
  float canary_full_h = 0.0f;
  float tfs_full_h = 0.0f;
  float crystal_full_h = 0.0f;
  ItemPropertyEdit tfs_edit = PropertyPlanner::readItemProperties(*pod_item);

  runImGuiFrame([&]() {
    ImGui::SetNextWindowSize(ImVec2(440.0f, 520.0f), ImGuiCond_Always);
    ImGui::Begin("##PodiumCanaryFull");
    const float y0 = ImGui::GetCursorPosY();
    (void)renderItemPropertySections(
        *pod_item, canary_edit, canary_caps, PropertyCommitMode::Buffered,
        {.map = &canary_map,
         .client_data = &fx.cd,
         .show_header = false,
         .compact_layout = false,
         .id_scope = "PodCanaryFull"});
    canary_full_h = ImGui::GetCursorPosY() - y0;
    ImGui::End();

    ImGui::SetNextWindowSize(ImVec2(440.0f, 520.0f), ImGuiCond_Always);
    ImGui::Begin("##PodiumTfsFull");
    const float y1 = ImGui::GetCursorPosY();
    (void)renderItemPropertySections(
        *pod_item, tfs_edit, tfs_caps, PropertyCommitMode::Buffered,
        {.map = &tfs_map,
         .client_data = &fx.cd,
         .show_header = false,
         .compact_layout = false,
         .id_scope = "PodTfsFull"});
    tfs_full_h = ImGui::GetCursorPosY() - y1;
    ImGui::End();

    ImGui::SetNextWindowSize(ImVec2(440.0f, 520.0f), ImGuiCond_Always);
    ImGui::Begin("##PodiumCrystalOmitted");
    const float y2 = ImGui::GetCursorPosY();
    (void)renderItemPropertySections(
        *pod_item, crystal_edit, crystal_caps, PropertyCommitMode::Buffered,
        {.map = &crystal_map,
         .client_data = &fx.cd,
         .show_header = false,
         .compact_layout = false,
         .id_scope = "PodCrystalOmitted"});
    crystal_full_h = ImGui::GetCursorPosY() - y2;
    ImGui::End();
  });

  require(canary_full_h > tfs_full_h + 16.0f,
          "Canary podium must render additional Item LookTypeEx controls vs TFS");
  require(crystal_full_h > 40.0f,
          "Crystal strict podium must render podium_omitted_reason section");

  // Compact mode with Canary LookTypeEx + Show Platform
  runImGuiFrame([&]() {
    ImGui::SetNextWindowSize(ImVec2(320.0f, 400.0f), ImGuiCond_Always);
    ImGui::Begin("##PodiumCanaryCompact");
    (void)renderItemPropertySections(
        *pod_item, canary_edit, canary_caps,
        PropertyCommitMode::CommitOnDeactivate,
        {.map = &canary_map,
         .client_data = &fx.cd,
         .show_header = false,
         .compact_layout = true,
         .id_scope = "PodCanaryCompact"});
    ImGui::End();
  });
}

void testEditTownDialogUint32Ids() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));

  // P2-10: Full uint32_t Town ID parsing without int16/uint16/int32 overflow
  require(EditTownDialog::parseTownId("1") == 1u, "parseTownId(1)");
  require(EditTownDialog::parseTownId("65535") == 65535u, "parseTownId(65535)");
  require(EditTownDialog::parseTownId("65536") == 65536u, "parseTownId(65536)");
  require(EditTownDialog::parseTownId("100000") == 100000u,
          "parseTownId(100000)");
  require(EditTownDialog::parseTownId("2147483648") == 2147483648u,
          "parseTownId(> INT32_MAX)");
  require(EditTownDialog::parseTownId("  4294967295  ") ==
              std::numeric_limits<uint32_t>::max(),
          "parseTownId(UINT32_MAX)");
  require(!EditTownDialog::parseTownId("").has_value() &&
              !EditTownDialog::parseTownId("0").has_value() &&
              !EditTownDialog::parseTownId("-1").has_value() &&
              !EditTownDialog::parseTownId("+5").has_value() &&
              !EditTownDialog::parseTownId("4294967296").has_value() &&
              !EditTownDialog::parseTownId("99999999999").has_value() &&
              !EditTownDialog::parseTownId("123abc").has_value(),
          "parseTownId must reject empty, zero, signed, overflow, and non-numeric");

  ChunkedMap map;
  map.createNew(256, 256, 1530, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  constexpr uint32_t kLargeId = 3000000000u;
  map.addTown(kLargeId, "MegaCity", Position{100, 100, 7});

  HistoryManager history;
  EditTownDialog dlg;
  dlg.openEdit(map, kLargeId);
  require(dlg.getEditId() == kLargeId,
          "openEdit must preserve full uint32_t Town ID > INT32_MAX");

  // openCreate suggests kLargeId + 1 without clamping to 65535
  EditTownDialog create_dlg;
  create_dlg.openCreate(map);
  require(create_dlg.getEditId() == kLargeId + 1u,
          "openCreate must preserve full uint32_t next Town ID");

  // UINT32_MAX edge case must never suggest 0
  map.addTown(std::numeric_limits<uint32_t>::max(), "MaxCity",
              Position{120, 120, 7});
  create_dlg.openCreate(map);
  require(create_dlg.getEditId() >= 1u &&
              map.getTown(create_dlg.getEditId()) == nullptr,
          "openCreate after UINT32_MAX town must find a valid free ID >= 1");

  // Render EditTownDialog with 3000000000u: focus settles on frame 2, then
  // type new name and confirm via Enter preserving exact uint32_t ID.
  bool town_modal_open = false;
  runImGuiFrame([&]() {
    (void)dlg.render(&map, &history, nullptr, {});
    town_modal_open = ImGui::IsPopupOpen("Edit Town###EditTownDialog");
  });
  require(dlg.isOpen() && town_modal_open,
          "EditTownDialog must open for large uint32_t town");
  runImGuiFrame([&]() { (void)dlg.render(&map, &history, nullptr, {}); });
  ImGui::GetIO().AddInputCharactersUTF8("MegaCityRenamed");
  runImGuiFrame([&]() { (void)dlg.render(&map, &history, nullptr, {}); });
  EditTownResult res{};
  sendKey(ImGuiKey_Enter, true);
  runImGuiFrame([&]() { res = dlg.render(&map, &history, nullptr, {}); });
  sendKey(ImGuiKey_Enter, false);
  require(res.saved && res.townId == kLargeId && map.getTown(kLargeId) != nullptr &&
              map.getTown(kLargeId)->id == kLargeId &&
              map.getTown(kLargeId)->name == "MegaCityRenamed",
          "Saving large uint32_t town must preserve exact 3000000000u ID");
  require(!history.undo(&map).empty() &&
              map.getTown(kLargeId)->name == "MegaCity",
          "Undoing large uint32_t town edit must restore original name");
  require(!history.redo(&map).empty() &&
              map.getTown(kLargeId)->id == kLargeId &&
              map.getTown(kLargeId)->name == "MegaCityRenamed",
          "Redoing large uint32_t town edit must restore renamed name and exact ID");

  // Also test creating a new town with large uint32_t ID > INT32_MAX
  ChunkedMap create_map;
  create_map.createNew(256, 256, 1530, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  create_map.addTown(kLargeId, "BaseCity", Position{50, 50, 7});
  EditTownDialog create_modal;
  create_modal.openCreate(create_map);
  require(create_modal.getEditId() == kLargeId + 1u,
          "openCreate must initialize next ID to 3000000001u");
  runImGuiFrame([&]() { (void)create_modal.render(&create_map, &history, nullptr, {}); });
  runImGuiFrame([&]() { (void)create_modal.render(&create_map, &history, nullptr, {}); });
  ImGui::GetIO().AddInputCharactersUTF8("NewMegaCity");
  runImGuiFrame([&]() { (void)create_modal.render(&create_map, &history, nullptr, {}); });
  EditTownResult create_res{};
  sendKey(ImGuiKey_Enter, true);
  runImGuiFrame([&]() { create_res = create_modal.render(&create_map, &history, nullptr, {}); });
  sendKey(ImGuiKey_Enter, false);
  require(create_res.saved && create_res.townId == kLargeId + 1u &&
              create_map.getTown(kLargeId + 1u) != nullptr &&
              create_map.getTown(kLargeId + 1u)->name == "NewMegaCity",
          "Creating town with uint32_t ID 3000000001u must persist exact ID");
}

void testCanaryZonePanelRejectsDefaultName() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));

  ChunkedMap map;
  map.createNew(64, 64, 1530, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
  map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .zone_system_id = std::string(ZoneSystems::kCanary)});
  map.setZoneStore(std::make_unique<CanaryZoneStore>());

  HistoryManager history;
  ZonePanelContext ctx{.map = &map, .history = &history};
  CanaryZonePanelView view;
  uint16_t active_zone_id = 0u;

  for (const char *forbidden : {"default", "Default", "  DEFAULT  "}) {
    PaletteModalDrainTestAccess::openCanaryAddModal(view);
    bool zone_modal_open = false;
    runImGuiFrame([&]() {
      view.renderModals(ctx, active_zone_id);
      zone_modal_open = ImGui::IsPopupOpen("Add Zone###CanaryZoneModal");
    });
    require(zone_modal_open, "Add Zone modal must open");
    runImGuiFrame([&]() { view.renderModals(ctx, active_zone_id); });
    ImGui::GetIO().AddInputCharactersUTF8(forbidden);
    runImGuiFrame([&]() { view.renderModals(ctx, active_zone_id); });
    sendKey(ImGuiKey_Enter, true);
    runImGuiFrame([&]() {
      view.renderModals(ctx, active_zone_id);
      zone_modal_open = ImGui::IsPopupOpen("Add Zone###CanaryZoneModal");
    });
    sendKey(ImGuiKey_Enter, false);

    require(zone_modal_open && map.getCanaryZoneStore()->getZones().empty(),
            std::string("P1-12: CanaryZonePanelModals must reject '") +
                forbidden + "' and keep modal open");

    sendKey(ImGuiKey_Escape, true);
    runImGuiFrame([&]() { view.renderModals(ctx, active_zone_id); });
    sendKey(ImGuiKey_Escape, false);
  }

  // Valid name succeeds cleanly
  PaletteModalDrainTestAccess::openCanaryAddModal(view);
  runImGuiFrame([&]() { view.renderModals(ctx, active_zone_id); });
  runImGuiFrame([&]() { view.renderModals(ctx, active_zone_id); });
  ImGui::GetIO().AddInputCharactersUTF8("BossRoom");
  runImGuiFrame([&]() { view.renderModals(ctx, active_zone_id); });
  bool still_open = true;
  sendKey(ImGuiKey_Enter, true);
  runImGuiFrame([&]() {
    view.renderModals(ctx, active_zone_id);
    still_open = ImGui::IsPopupOpen("Add Zone###CanaryZoneModal");
  });
  sendKey(ImGuiKey_Enter, false);
  require(!still_open &&
              map.getCanaryZoneStore()->findZoneIdByName("BossRoom") != 0u,
          "Valid Canary zone name must create zone and close modal");
}

void testUiUtilsPatternAClusterHelpers() {
  ScopedHeadlessImGui imgui(ImVec2(800.0f, 400.0f));
  float w_min = 0.0f;
  float w_wide = 0.0f;
  float w_hidden_id = 0.0f;
  float cursor_after_align = 0.0f;
  float win_content_right = 0.0f;
  bool accent_disabled_clicked = true;
  bool neutral_disabled_clicked = true;
  bool dismiss_disabled_clicked = true;

  runImGuiFrame([&]() {
    ImGui::SetNextWindowSize(ImVec2(520.0f, 180.0f), ImGuiCond_Always);
    ImGui::Begin("##UiUtilsPatternATest");
    w_min = UI::Utils::computeClusterButtonWidth({"OK", "Cancel"}, 96.0f, 16.0f);
    w_wide = UI::Utils::computeClusterButtonWidth(
        {"Save Converted Copy...", "Cancel"}, 96.0f, 16.0f);
    w_hidden_id = UI::Utils::computeClusterButtonWidth(
        {"OK##very_long_hidden_suffix_ignored", "Cancel"}, 96.0f, 16.0f);
    win_content_right =
        ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    UI::Utils::alignRightCluster(3u, w_min);
    cursor_after_align = ImGui::GetCursorPosX();
    const ImVec2 sz(w_min, ImGui::GetFrameHeight());
    accent_disabled_clicked =
        UI::Utils::renderAccentButton("Save", SemanticColors::INFO, sz, true);
    ImGui::SameLine();
    neutral_disabled_clicked = UI::Utils::renderNeutralButton("Apply", sz, true);
    ImGui::SameLine();
    dismiss_disabled_clicked =
        UI::Utils::renderSubtleDismissButton("Cancel", sz, true);
    ImGui::End();
  });

  const float expected_start =
      win_content_right - (w_min * 3.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f);
  require(w_min >= 96.0f && w_wide > w_min && w_hidden_id == w_min,
          "computeClusterButtonWidth sizing or ##id stripping mismatch");
  require(std::abs(cursor_after_align - expected_start) < 1.5f,
          "alignRightCluster must right-align equal-width cluster");
  require(!accent_disabled_clicked && !neutral_disabled_clicked &&
              !dismiss_disabled_clicked,
          "Disabled Pattern A helper buttons must return false");
}

} // namespace

int main() {
  try {
    testMapFormatOptionsWidgetLogicAndRender();
    testNewMapPanelAndDialogFlow();
    testSelectedMapInfoAndPanel();
    testFluidMappingAndPodiumSectionParity();
    testEditTownDialogUint32Ids();
    testCanaryZonePanelRejectsDefaultName();
    testUiUtilsPatternAClusterHelpers();
    std::cout << "FormatWidgetsUiTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "FormatWidgetsUiTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
