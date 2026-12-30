#pragma once

#include "Tests/GpuOffscreenContext.h"
#include "Tests/OffscreenImGuiHarness.h"

#include <IconsFontAwesome6.h>
#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Core/Config.h"
#include "Domain/ClientVersion.h"
#include "Domain/MapInstance.h"
#include "Domain/SelectionSettings.h"
#include "IO/Otbm/OtbmReader.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MenuBar.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/TechnicalItemRegistry.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Map/MapPanel.h"
#include "UI/Panels/BrushSettingsPanel.h"
#include "UI/Ribbon/Panels/BrushesPanel.h"
#include "UI/Ribbon/Panels/EditPanel.h"
#include "UI/Ribbon/Panels/FilePanel.h"
#include "UI/Ribbon/Panels/PalettesPanel.h"
#include "UI/Ribbon/Panels/SelectionPanel.h"
#include "UI/Ribbon/Panels/ThemePanel.h"
#include "UI/Ribbon/Panels/ViewPanel.h"
#include "UI/Ribbon/RibbonController.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"

#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace VisualProof {

inline Domain::Position findDenseCenterZ7(const Domain::ChunkedMap &map) {
  Domain::Position center(1000, 1000, 7);
  size_t best_score = 0;
  map.forEachChunk([&](const Domain::Chunk *c, int16_t z) {
    if (z != 7 || !c) return;
    size_t score = 0; int32_t sx = 0, sy = 0, cnt = 0;
    c->forEachTile([&](const Domain::Tile *t) {
      if (t && (t->hasGround() || !t->getItems().empty())) {
        score += 1u + t->getItems().size();
        sx += t->getPosition().x; sy += t->getPosition().y; ++cnt;
      }
    });
    if (score > best_score && cnt > 0) { best_score = score; center = {sx / cnt, sy / cnt, 7}; }
  });
  if (best_score == 0 && !map.getTowns().empty()) center = map.getTowns().front().temple_position;
  return center;
}

inline void buildCaptureDockLayout(const AppLogic::EditorSession &session) {
  ImGuiContext &g = *GImGui;
  ImGuiID dock_id = 0;
  for (int n = 0; n < g.DockContext.Nodes.Data.Size; ++n) {
    auto *node = static_cast<ImGuiDockNode *>(g.DockContext.Nodes.Data[n].val_p);
    if (node && node->IsDockSpace() && node->HostWindow) { dock_id = node->ID; break; }
  }
  if (dock_id == 0) return;
  ImGuiID top_id = 0, body_id = 0, left_id = 0, mid_id = 0, right_id = 0, rtop_id = 0, rbot_id = 0;
  ImGui::DockBuilderRemoveNode(dock_id);
  ImGui::DockBuilderAddNode(dock_id, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dock_id, ImVec2(static_cast<float>(kCaptureWidth), static_cast<float>(kCaptureHeight)));
  ImGui::DockBuilderSplitNode(dock_id, ImGuiDir_Up, 0.09f, &top_id, &body_id);
  ImGui::DockBuilderSplitNode(body_id, ImGuiDir_Left, 0.17f, &left_id, &mid_id);
  ImGui::DockBuilderSplitNode(mid_id, ImGuiDir_Right, 0.22f, &right_id, &mid_id);
  ImGui::DockBuilderSplitNode(right_id, ImGuiDir_Up, 0.45f, &rtop_id, &rbot_id);
  for (const char *w : {"File###RibbonFile", "Edit###RibbonEdit", "View###RibbonView",
                        "Theme###RibbonTheme", "Selection###RibbonSelection",
                        "Brushes###RibbonBrushes", "Palettes"})
    ImGui::DockBuilderDockWindow(w, top_id);
  ImGui::DockBuilderDockWindow("###PaletteWindow_1", left_id);
  ImGui::DockBuilderDockWindow(ICON_FA_MAP " Minimap###MinimapWindow", rtop_id);
  ImGui::DockBuilderDockWindow("Brush settings###BrushSettings", rbot_id);
  const std::string map_win = session.getDisplayName() + "###MapSession" + std::to_string(session.getID());
  ImGui::DockBuilderDockWindow(map_win.c_str(), mid_id);
  ImGui::DockBuilderFinish(dock_id);
}

inline void captureFullUiAtDpiScales(GpuOffscreenContext &gpu, const fs::path &data_1098_dir,
                                     const fs::path &out_dir, const fs::path &shader_dir) {
  const fs::path otbm_path = data_1098_dir / "thais.otbm";
  const fs::path ver_data = findDataRoot() / "1098";

  Domain::ClientVersion cv;
  cv.setVersion(1098); cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setOtbVersion(57); cv.setOtbMajor(3); cv.setClientPath(data_1098_dir);
  cv.setDataDirectory("1098"); cv.setExtended(true);
  cv.setFrameDurations(true); cv.setFrameGroups(true); cv.setTransparent(false);

  Services::ClientDataService client_data;
  auto cd_res = client_data.load(data_1098_dir, data_1098_dir / "items.otb", cv,
                                 Domain::ItemDataSource::OTB, nullptr, true);
  if (!cd_res.success) throw std::runtime_error("1098 client load failed: " + cd_res.error);

  Brushes::BrushSystem brush_system;
  auto &brush_reg = brush_system.getRegistry();
  brush_reg.setClientDataService(&client_data);
  Services::TilesetService tileset_svc(brush_reg);
  tileset_svc.setClientDataService(&client_data);
  if (fs::is_directory(ver_data)) {
    (void)tileset_svc.loadMaterials(ver_data, [&](const MapEditor::Brushes::Xml::MaterialsLoadReport &rep) {
      if (!rep.loaded_items && fs::exists(ver_data / "items.xml")) (void)client_data.loadItemData(ver_data / "items.xml");
    });
    if (client_data.getCreatures().empty() && fs::exists(ver_data / "creatures.xml"))
      (void)client_data.loadCreatureData(ver_data / "creatures.xml");
  }
  for (const auto &c : client_data.getCreatures())
    if (c) (void)brush_reg.upsertCreatureBrush(c->name, c->outfit, c->is_npc);
  (void)tileset_svc.resolveAllPlaceholders();

  auto otbm_res = IO::OtbmReader::read(otbm_path, &client_data.getItemDefinitionStore());
  if (!otbm_res.success || !otbm_res.map)
    throw std::runtime_error("thais.otbm load failed: " + otbm_res.error);
  const Domain::Position center = findDenseCenterZ7(*otbm_res.map);

  gpu.shutdownDevice();
  {
    Rendering::RenderingManager rend_mgr;
    rend_mgr.setShaderDirectory(shader_dir);
    Services::TechnicalItemRegistry tech_items;
    rend_mgr.setTechnicalItemRegistry(&tech_items);
    if (!rend_mgr.initializeGpu(nullptr, Rendering::GpuDevice::Options{
            .debug_mode = gpu.debug_mode_, .driver_name = gpu.requested_driver_}))
      throw std::runtime_error("RenderingManager::initializeGpu failed in UI capture");
    auto *gpu_device = rend_mgr.getGpuDevice();
    auto *pipelines = rend_mgr.getPipelineCache();
    auto *staging = rend_mgr.getStagingRing();
    auto *frame_ctx = rend_mgr.getFrameContext();

    Services::SpriteManager sprite_mgr(client_data.getSpriteSource(), false);
    sprite_mgr.setGpuDevice(gpu_device);
    sprite_mgr.initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
    (void)sprite_mgr.getAtlasManager().getWhitePixel();
    (void)sprite_mgr.getInvalidItemPlaceholder();
    sprite_mgr.syncLUTWithAtlas();

    ScopedImGuiSdl imgui(gpu.window(), *gpu_device);
    Services::ViewSettings vs;
    vs.show_minimap_window = true; vs.show_brush_settings = true; vs.show_all_floors = true;
    vs.show_grid = true; vs.zoom = 1.0f; vs.current_floor = center.z;
    Domain::SelectionSettings sel_settings; Services::AppSettings app_settings; Services::HotkeyRegistry hotkey_reg;

    auto map_renderer = rend_mgr.createRenderer(&client_data, &sprite_mgr);
    map_renderer->setViewSettings(&vs); rend_mgr.setRenderer(std::move(map_renderer), &sprite_mgr);

    AppLogic::MapTabManager tab_mgr; tab_mgr.setClientData(&client_data); tab_mgr.setRenderingManager(&rend_mgr);
    auto *session = tab_mgr.getSession(tab_mgr.openMap(std::move(otbm_res.map), otbm_path));

    UI::MapPanel map_panel(std::make_unique<Presentation::OverlayManager>());
    map_panel.setViewSettings(vs); map_panel.setSelectionSettings(&sel_settings);
    map_panel.setHighlightSettings(&app_settings.highlight); map_panel.setBrushController(&brush_system.getController());
    map_panel.setTechnicalItemRegistry(&tech_items); map_panel.setEditorSession(session); map_panel.setCameraCenter(center);

    UI::MinimapWindow minimap; minimap.setViewSettings(&vs); minimap.setMap(session->getMap(), &client_data);
    UI::IngameBoxWindow ingame_box; UI::IconTextureCache icon_cache;
    icon_cache.loadAll(Utils::fromUtf8Path(findAssetsPngDir()), gpu_device);
    UI::Panels::BrushSettingsPanel brush_panel(&brush_system.getSettingsService(), &brush_system.getController(), &brush_reg, &icon_cache);

    UI::PaletteWindowManager palette_mgr;
    palette_mgr.initialize(&client_data, &sprite_mgr, &brush_system.getController(),
                           tileset_svc.getTilesetRegistry(), tileset_svc.getPaletteRegistry(), &app_settings, &brush_reg);
    palette_mgr.setMapSession(session->getMap(), &session->getHistoryManager());
    palette_mgr.showOrFocusPalette("Terrain");

    Presentation::MenuBar menu_bar(vs, sel_settings, &map_panel, &tab_mgr);
    menu_bar.setAppSettings(&app_settings); menu_bar.setBrushSettingsService(&brush_system.getSettingsService());
    menu_bar.setHotkeyRegistry(&hotkey_reg); menu_bar.setPaletteDependencies(&palette_mgr, &tileset_svc.getPaletteRegistry());
    if (const Services::StoragePaths sp; !sp.findBundledMenuBarToml().empty()) (void)menu_bar.loadBundledMenuBar(sp);

    UI::Ribbon::RibbonController ribbon;
    ribbon.AddPanel(std::make_unique<UI::Ribbon::FilePanel>());
    ribbon.AddPanel(std::make_unique<UI::Ribbon::EditPanel>(&tab_mgr));
    ribbon.AddPanel(std::make_unique<UI::Ribbon::ViewPanel>(vs, &map_panel, &sel_settings));
    ribbon.AddPanel(std::make_unique<UI::Ribbon::ThemePanel>());
    ribbon.AddPanel(std::make_unique<UI::Ribbon::SelectionPanel>(sel_settings, &tab_mgr, &vs));
    ribbon.AddPanel(std::make_unique<UI::Ribbon::BrushesPanel>(&brush_system.getController(), &palette_mgr, &hotkey_reg));
    ribbon.AddPanel(std::make_unique<UI::Ribbon::PalettesPanel>(&palette_mgr, tileset_svc.getPaletteRegistry(), &app_settings));

    Presentation::MainWindow main_win(vs, map_panel, ingame_box, menu_bar, &tab_mgr);
    main_win.setBrushController(&brush_system.getController()); main_win.setSelectionSettings(&sel_settings);
    main_win.setTechnicalItemRegistry(&tech_items); main_win.setBrushRegistry(&brush_reg);

    const Rendering::AnimationTicks ticks = Rendering::AnimationTicks::calculate(5000, 5000);
    Rendering::GpuRenderTarget target(gpu_device->handle());
    target.setClearColorHint(0.08f, 0.08f, 0.09f, 1.0f);
    if (!target.resize(kCaptureWidth, kCaptureHeight)) throw std::runtime_error("UI capture GpuRenderTarget::resize failed");
    bool dock_built = false;

    auto renderOneUiFrame = [&]() {
      imgui.beginFrame(*gpu_device, *staging, *frame_ctx, target);
      map_panel.setGpuContext(gpu_device, pipelines, staging, frame_ctx);
      minimap.setGpuContext(gpu_device, pipelines, staging, frame_ctx);
      UI::setActiveSlotStyle(app_settings.slotStyle);
      (void)main_win.renderEditor(session->getMap(), &rend_mgr, &ticks);
      if (!dock_built) { dock_built = true; buildCaptureDockLayout(*session); }
      ribbon.Render();
      const auto cam_p = map_panel.getCameraPosition(); const auto vp_s = map_panel.getViewportSize();
      minimap.syncWithCamera(cam_p.x, cam_p.y, map_panel.getCurrentFloor(), vp_s.x / 32.0f, vp_s.y / 32.0f);
      minimap.render(&vs.show_minimap_window); palette_mgr.renderAllWindows(); brush_panel.render(&vs.show_brush_settings);
      return imgui.endAndReadTopDown(*gpu_device, *staging, *frame_ctx, target);
    };

    for (const auto &[scale, filename] : std::array<std::pair<float, const char *>, 3>{
             {{1.0f, "08a_ui_100.png"}, {1.5f, "08b_ui_150.png"}, {2.0f, "08c_ui_200.png"}}}) {
      imgui.applyDpiScale(scale);
      for (int f = 0; f < 8; ++f) {
        (void)renderOneUiFrame();
        for (int d = 0, idle = 0; d < 40; ++d) {
          if ((idle = (sprite_mgr.processAsyncLoads() == 0) ? (idle + 1) : 0) >= 8) break;
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      }
      saveTopDownPng(out_dir / filename, renderOneUiFrame(), kCaptureWidth, kCaptureHeight);
      std::cout << "[CAPTURED] " << filename << " (DPI=" << scale << "x)\n";
    }

    target.reset(); map_panel.setEditorSession(nullptr); map_panel.releaseGpuResources();
    palette_mgr.unbindSession(); minimap.releaseGpuResources(); icon_cache.clear();
    (void)tab_mgr.extractAllSessions(); rend_mgr.release(); sprite_mgr.shutdownGpu();
  }
  gpu.initializeDevice();
}

} // namespace VisualProof
