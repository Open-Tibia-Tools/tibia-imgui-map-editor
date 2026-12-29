#pragma once

#include "Tests/OverlayGlTestHelpers.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Presentation/Overlays/PreviewRenderTraversal.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Tests/TestTempDir.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Map/IMapOverlayHost.h"
#include "UI/Utils/ImGuiTexture.h"

#include <SDL3/SDL_gpu.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <glm/vec2.hpp>
#include <imgui.h>
#include <imgui_impl_sdlgpu3.h>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace PreviewOverlayGlCases {

struct ScopedSdlGpuImGui {
  MapEditor::UI::ImGuiContextData imgui_context_data{};
  ImGuiContext *prev = nullptr;
  ImGuiContext *ctx = nullptr;
  OverlayGlTests::GpuHarness &gpu;
  OverlayGlTests::OffscreenTarget target;

  ScopedSdlGpuImGui(OverlayGlTests::GpuHarness &harness, int w, int h)
      : gpu(harness), target(harness.device(), w, h, 0.0f, 0.0f, 0.0f, 1.0f) {
    IMGUI_CHECKVERSION();
    prev = ImGui::GetCurrentContext();
    ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    (void)MapEditor::UI::attachImGuiContextData(&imgui_context_data);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(static_cast<float>(w), static_cast<float>(h));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DeltaTime = 1.0f / 60.0f;

    ImGui_ImplSDLGPU3_InitInfo init_info{};
    init_info.Device = gpu.device().handle();
    init_info.ColorTargetFormat = MapEditor::Rendering::GpuRenderTarget::FORMAT;
    init_info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    OverlayGlTests::requireCheck(ImGui_ImplSDLGPU3_Init(&init_info),
                                 "ImGui_ImplSDLGPU3_Init failed");
    ImGuiPlatformIO &pio = ImGui::GetPlatformIO();
    MapEditor::UI::SetSamplerCallbacks(MapEditor::UI::SamplerCallbacks{
        .set_nearest = pio.DrawCallback_SetSamplerNearest,
        .set_linear = pio.DrawCallback_SetSamplerLinear,
        .reset_render_state = pio.DrawCallback_ResetRenderState,
    });
  }

  ~ScopedSdlGpuImGui() {
    MapEditor::UI::SetSamplerCallbacks({});
    ImGui::SetCurrentContext(ctx);
    ImGui_ImplSDLGPU3_Shutdown();
    (void)MapEditor::UI::detachImGuiContextData(&imgui_context_data);
    ImGui::DestroyContext(ctx);
    ImGui::SetCurrentContext(prev);
  }

  ScopedSdlGpuImGui(const ScopedSdlGpuImGui &) = delete;
  ScopedSdlGpuImGui &operator=(const ScopedSdlGpuImGui &) = delete;

  template <typename Fn>
  std::vector<uint8_t> renderFrame(Fn &&fn) {
    gpu.runSingleFrame([&](MapEditor::Rendering::GpuFrameContext &frame,
                           SDL_GPUCommandBuffer *cmd) {
      ImGui_ImplSDLGPU3_NewFrame();
      ImGui::NewFrame();
      fn(frame);
      ImGui::Render();

      frame.setSwapchainTarget(target.target.texture(),
                               static_cast<uint32_t>(target.w),
                               static_cast<uint32_t>(target.h),
                               target.target.format());
      OverlayGlTests::requireCheck(frame.flushPendingOverlayUploads(),
                                   "flushPendingOverlayUploads failed");
      ImGui_ImplSDLGPU3_PrepareDrawData(ImGui::GetDrawData(), cmd);

      const SDL_GPUColorTargetInfo ct =
          target.target.makeClearColorTargetInfo(0.0f, 0.0f, 0.0f, 1.0f, true);
      SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr);
      OverlayGlTests::requireCheck(rp != nullptr,
                                   "SDL_BeginGPURenderPass failed");
      frame.setActiveSwapchainRenderPass(rp);
      ImGui_ImplSDLGPU3_RenderDrawData(ImGui::GetDrawData(), cmd, rp);
      frame.setActiveSwapchainRenderPass(nullptr);
      SDL_EndGPURenderPass(rp);
    });
    return target.readRgba();
  }
};

inline std::shared_ptr<OverlayGlTests::SolidSpriteSource>
makeFluidSpriteSource() {
  auto src = std::make_shared<OverlayGlTests::SolidSpriteSource>();
  src->add(100, 90, 90, 90);    // Ground preview sprite
  src->add(200, 10, 10, 10);    // Fluid index 0 (LIQUID_NONE)
  src->add(201, 20, 20, 220);   // Fluid index 1 (LIQUID_WATER)
  src->add(202, 220, 20, 20);   // Fluid index 2 (LIQUID_BLOOD)
  src->add(203, 140, 80, 20);   // Fluid index 3
  src->add(204, 20, 200, 20);   // Fluid index 4
  src->add(205, 220, 220, 20);  // Fluid index 5
  src->add(206, 240, 240, 240); // Fluid index 6
  src->add(207, 180, 20, 200);  // Fluid index 7
  return src;
}

inline std::vector<MapEditor::Domain::ItemDefinition>
makeFluidOccluderItemDefs() {
  using namespace MapEditor::Domain;
  ItemDefinition groundDef{};
  groundDef.server_id = 100;
  groundDef.client_id = 100;
  groundDef.group = ItemGroup::Ground;
  groundDef.sprite_ids = {100};

  ItemDefinition fluidOnTop{};
  fluidOnTop.server_id = 500;
  fluidOnTop.client_id = 500;
  fluidOnTop.group = ItemGroup::Fluid;
  fluidOnTop.flags = ItemFlag::OnTop;
  fluidOnTop.pattern_x = 4;
  fluidOnTop.pattern_y = 2;
  fluidOnTop.draw_offset_x = 8;
  fluidOnTop.draw_offset_y = 8;
  fluidOnTop.sprite_ids = {200, 201, 202, 203, 204, 205, 206, 207};
  return {groundDef, fluidOnTop};
}

inline void testPreviewOverlayDrawLayer3FluidAndKindStrictCreature(
    OverlayGlTests::GpuHarness &gpu) {
  using namespace MapEditor;
  using OverlayGlTests::requireCheck;

  ScopedSdlGpuImGui imgui(gpu, 512, 512);

  auto src = makeFluidSpriteSource();
  src->add(300, 250, 40, 40);  // Colliding Monster outfit sprite
  src->add(301, 40, 250, 120); // Colliding NPC outfit sprite

  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems(makeFluidOccluderItemDefs());

  TestHarness::ScopedTempDir tmp("tme_preview_draw_parity");
  const auto monXml = tmp.path / "monsters.xml";
  const auto npcXml = tmp.path / "npcs.xml";
  {
    std::ofstream out(monXml, std::ios::binary);
    out << R"(<monsters><monster name="Armenius" looktype="10"/></monsters>)";
  }
  {
    std::ofstream out(npcXml, std::ios::binary);
    out << R"(<npcs><npc name="Armenius" looktype="20"/></npcs>)";
  }
  requireCheck(cd.loadCreatureData(monXml) && cd.loadCreatureData(npcXml),
               "Failed to load colliding creature XMLs");

  auto makeOutfit = [](uint16_t id, uint32_t spriteId) {
    IO::ClientItem o{};
    o.id = id;
    o.width = 1;
    o.height = 1;
    o.layers = 1;
    o.pattern_x = 4;
    o.pattern_y = 1;
    o.pattern_z = 1;
    o.frames = 1;
    o.sprite_ids = {spriteId, spriteId, spriteId, spriteId};
    return o;
  };
  cd.registerOutfitData(makeOutfit(10, 300));
  cd.registerOutfitData(makeOutfit(20, 301));

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  auto *occTile = map.getOrCreateTile({6, 6, 7});
  auto fluidItem = std::make_unique<Domain::Item>(500, Domain::LIQUID_BLOOD);
  fluidItem->setType(cd.getItemTypeByServerId(500));
  occTile->addItemDirect(std::move(fluidItem));

  Rendering::OverlaySpriteCache spriteCache(src, &gpu.device());
  const auto noneTexId = UI::toImTextureId(
      spriteCache.getTextureOrPlaceholder(200).textureHandle());
  const auto bloodTexId = UI::toImTextureId(
      spriteCache.getTextureOrPlaceholder(202).textureHandle());
  const auto monTexId = UI::toImTextureId(
      spriteCache.getTextureOrPlaceholder(300).textureHandle());
  const auto npcTexId = UI::toImTextureId(
      spriteCache.getTextureOrPlaceholder(301).textureHandle());
  requireCheck(noneTexId != bloodTexId && monTexId != npcTexId,
               "Precondition: distinct sprites must allocate distinct GPU texture IDs");

  Presentation::PreviewOverlay overlay;
  std::vector<Services::Preview::PreviewTileData> tiles;
  Services::Preview::PreviewTileData prevTile(0, 0, 0);
  prevTile.addItem(100);
  tiles.push_back(std::move(prevTile));

  bool sawBloodTex = false;
  bool sawNoneTex = false;
  (void)imgui.renderFrame([&](Rendering::GpuFrameContext &) {
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(512.0f, 512.0f));
    ImGui::Begin("PreviewDrawFluidTest", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const int cmdStart =
        (dl->CmdBuffer.Size > 0 && dl->CmdBuffer.back().ElemCount == 0u)
            ? dl->CmdBuffer.Size - 1
            : dl->CmdBuffer.Size;
    overlay.render(Presentation::PreviewRenderRequest{
        .drawList = dl,
        .clientData = &cd,
        .spriteManager = nullptr,
        .spriteCache = &spriteCache,
        .tiles = &tiles,
        .anchorWorldPos = {5, 5, 7},
        .cameraPos = glm::vec2(5.0f, 5.0f),
        .viewportPos = glm::vec2(0.0f, 0.0f),
        .viewportSize = glm::vec2(512.0f, 512.0f),
        .zoom = 1.0f,
        .style = Services::Preview::PreviewStyle::Ghost,
        .map = &map,
        .currentFloor = 7,
        .previewRevision = 1u,
        .providerId = 1u,
    });
    for (int i = cmdStart; i < dl->CmdBuffer.Size; ++i) {
      const ImDrawCmd &cmd = dl->CmdBuffer[i];
      if (cmd.UserCallback != nullptr || cmd.ElemCount == 0u) {
        continue;
      }
      const ImTextureID tid = cmd.GetTexID();
      if (tid == bloodTexId) sawBloodTex = true;
      if (tid == noneTexId) sawNoneTex = true;
    }
    ImGui::End();
  });
  requireCheck(
      sawBloodTex && !sawNoneTex,
      "PreviewOverlay Layer-3 OnTop fluid occluder must honor explicit_subtype (LIQUID_BLOOD)");

  Services::SpriteManager spriteMgr(src, true);
  spriteMgr.setGpuDevice(&gpu.device());
  requireCheck(spriteMgr.initializeAsync(1),
               "SpriteManager::initializeAsync failed");

  auto runCreatureFallback = [&](bool isNpc, uint64_t rev, bool &outSawNpc,
                                 bool &outSawMon) {
    std::vector<Services::Preview::PreviewTileData> cTiles;
    Services::Preview::PreviewTileData cPrev(0, 0, 0);
    cPrev.creature_name = "Armenius";
    cPrev.creature_is_npc = isNpc;
    cPrev.creature_direction = 2;
    cTiles.push_back(std::move(cPrev));

    outSawNpc = false;
    outSawMon = false;
    (void)imgui.renderFrame([&](Rendering::GpuFrameContext &) {
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
      ImGui::SetNextWindowSize(ImVec2(512.0f, 512.0f));
      ImGui::Begin("PreviewDrawCreatureKindTest", nullptr,
                   ImGuiWindowFlags_NoDecoration |
                       ImGuiWindowFlags_NoBackground);
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const int cmdStart =
          (dl->CmdBuffer.Size > 0 && dl->CmdBuffer.back().ElemCount == 0u)
              ? dl->CmdBuffer.Size - 1
              : dl->CmdBuffer.Size;
      overlay.render(Presentation::PreviewRenderRequest{
          .drawList = dl,
          .clientData = &cd,
          .spriteManager = &spriteMgr,
          .spriteCache = &spriteCache,
          .tiles = &cTiles,
          .anchorWorldPos = {15, 15, 7},
          .cameraPos = glm::vec2(15.0f, 15.0f),
          .viewportPos = glm::vec2(0.0f, 0.0f),
          .viewportSize = glm::vec2(512.0f, 512.0f),
          .zoom = 1.0f,
          .style = Services::Preview::PreviewStyle::Ghost,
          .map = &map,
          .currentFloor = 7,
          .previewRevision = rev,
          .providerId = isNpc ? 2u : 3u,
      });
      for (int i = cmdStart; i < dl->CmdBuffer.Size; ++i) {
        const ImDrawCmd &cmd = dl->CmdBuffer[i];
        if (cmd.UserCallback != nullptr || cmd.ElemCount == 0u) {
          continue;
        }
        const ImTextureID tid = cmd.GetTexID();
        if (tid == npcTexId) outSawNpc = true;
        if (tid == monTexId) outSawMon = true;
      }
      ImGui::End();
    });
  };

  bool sawNpcTex = false;
  bool sawMonTex = false;
  runCreatureFallback(true, 2u, sawNpcTex, sawMonTex);
  requireCheck(sawNpcTex && !sawMonTex,
               "PreviewOverlay creature fallback (is_npc=true) must use NPC outfit sprite");
  runCreatureFallback(false, 3u, sawNpcTex, sawMonTex);
  requireCheck(sawMonTex && !sawNpcTex,
               "PreviewOverlay creature fallback (is_npc=false) must use Monster outfit sprite");

  overlay.shutdownGpu();
  spriteMgr.shutdownGpu();
  spriteCache.clearCache();
  std::cout << "[PASS] PreviewOverlayGlCases::testPreviewOverlayDrawLayer3FluidAndKindStrictCreature\n";
}

inline void testPreviewOverlayAtlasLayer3FluidOccluder(
    OverlayGlTests::GpuHarness &gpu) {
  using namespace MapEditor;
  using OverlayGlTests::requireCheck;
  using OverlayGlTests::sampleTopDownRgba;

  ScopedSdlGpuImGui imgui(gpu, 128, 128);

  auto src = makeFluidSpriteSource();
  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems(makeFluidOccluderItemDefs());

  Services::SpriteManager spriteMgr(src, true);
  spriteMgr.setGpuDevice(&gpu.device());
  requireCheck(spriteMgr.initializeAsync(1) &&
                   spriteMgr.preloadSprite(100) != nullptr &&
                   spriteMgr.preloadSprite(200) != nullptr &&
                   spriteMgr.preloadSprite(202) != nullptr,
               "Failed to preload fluid occluder sprites into SpriteManager atlas");
  spriteMgr.syncLUTWithAtlas();

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  auto *occTile = map.getOrCreateTile({6, 6, 7});
  auto fluidItem = std::make_unique<Domain::Item>(500, Domain::LIQUID_BLOOD);
  fluidItem->setType(cd.getItemTypeByServerId(500));
  occTile->addItemDirect(std::move(fluidItem));

  Rendering::OverlaySpriteCache spriteCache(src, &gpu.device());
  Presentation::PreviewOverlay overlay;
  requireCheck(
      overlay.initializeGpu(gpu.device(), gpu.pipelines, &gpu.staging),
      "PreviewOverlay::initializeGpu failed");

  std::vector<Services::Preview::PreviewTileData> tiles;
  Services::Preview::PreviewTileData prevTile(0, 0, 0);
  prevTile.addItem(100);
  tiles.push_back(std::move(prevTile));

  // Issue two GPU atlas preview renders in the SAME ImGui frame via ImGui_ImplSDLGPU3
  const auto px = imgui.renderFrame([&](Rendering::GpuFrameContext &frame) {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    overlay.render(Presentation::PreviewRenderRequest{
        .drawList = dl,
        .clientData = &cd,
        .spriteManager = &spriteMgr,
        .spriteCache = &spriteCache,
        .tiles = &tiles,
        .anchorWorldPos = {5, 5, 7},
        .cameraPos = glm::vec2(5.0f, 5.0f),
        .viewportPos = glm::vec2(0.0f, 0.0f),
        .viewportSize = glm::vec2(128.0f, 128.0f),
        .zoom = 1.0f,
        .style = Services::Preview::PreviewStyle::Ghost,
        .map = &map,
        .currentFloor = 7,
        .previewRevision = 10u,
        .providerId = 4u,
        .gpuFrameContext = &frame,
    });
    overlay.render(Presentation::PreviewRenderRequest{
        .drawList = dl,
        .clientData = &cd,
        .spriteManager = &spriteMgr,
        .spriteCache = &spriteCache,
        .tiles = &tiles,
        .anchorWorldPos = {5, 5, 7},
        .cameraPos = glm::vec2(7.0f, 5.0f),
        .viewportPos = glm::vec2(0.0f, 0.0f),
        .viewportSize = glm::vec2(128.0f, 128.0f),
        .zoom = 1.0f,
        .style = Services::Preview::PreviewStyle::Ghost,
        .map = &map,
        .currentFloor = 7,
        .previewRevision = 10u,
        .providerId = 4u,
        .gpuFrameContext = &frame,
    });
  });

  // Top-down SDL_GPU readback: tile (5,5) at [64..96, 64..96], SE occluder at [88..96, 88..96]
  const auto occ1 = sampleTopDownRgba(px, 128, 128, 92, 92);
  requireCheck(
      occ1[0] > 180u && occ1[1] < 50u && occ1[2] < 50u,
      "Atlas Layer-3 OnTop fluid occluder must render LIQUID_BLOOD (red), got " +
          std::to_string(occ1[0]) + "," + std::to_string(occ1[1]) + "," +
          std::to_string(occ1[2]));
  const auto occ2 = sampleTopDownRgba(px, 128, 128, 28, 92);
  requireCheck(
      occ2[0] > 180u && occ2[1] < 50u && occ2[2] < 50u,
      "Second PreviewOverlay::render in same ImGui frame must keep intact callback payload");

  // Also verify via Presentation::OverlayManager::renderPreviewOverlay
  Presentation::OverlayManager overlayMgr;
  const auto pxMgr = imgui.renderFrame([&](Rendering::GpuFrameContext &frame) {
    overlayMgr.setGpuContext(&gpu.device(), &gpu.pipelines, &gpu.staging,
                             &frame);
    overlayMgr.renderPreviewOverlay(UI::PreviewOverlayRequest{
        .drawList = ImGui::GetBackgroundDrawList(),
        .clientData = &cd,
        .spriteManager = &spriteMgr,
        .spriteCache = &spriteCache,
        .tiles = &tiles,
        .anchorWorldPos = {5, 5, 7},
        .cameraPos = glm::vec2(5.0f, 5.0f),
        .viewportPos = glm::vec2(0.0f, 0.0f),
        .viewportSize = glm::vec2(128.0f, 128.0f),
        .zoom = 1.0f,
        .style = Services::Preview::PreviewStyle::Ghost,
        .map = &map,
        .currentFloor = 7,
        .previewRevision = 12u,
        .providerId = 4u,
    });
  });
  const auto occMgr = sampleTopDownRgba(pxMgr, 128, 128, 92, 92);
  requireCheck(occMgr[0] > 180u && occMgr[1] < 50u && occMgr[2] < 50u,
               "OverlayManager::renderPreviewOverlay must render LIQUID_BLOOD via SDL_GPU");

  overlayMgr.releaseGpuResources();
  overlay.shutdownGpu();
  spriteMgr.shutdownGpu();
  spriteCache.clearCache();
  std::cout << "[PASS] PreviewOverlayGlCases::testPreviewOverlayAtlasLayer3FluidOccluder\n";
}

inline void testCoveredCellClipEpsilonQuadParity() {
  using namespace MapEditor;
  using OverlayGlTests::requireCheck;

  constexpr float kTs = Config::Rendering::TILE_SIZE;
  requireCheck(
      Presentation::computeCoveredCellClipEpsilonScreenPx(0.0f) == 0.0f &&
          Presentation::computeCoveredCellClipEpsilonScreenPx(-8.0f) == 0.0f &&
          Presentation::computeCoveredCellClipEpsilonWorldPx(kTs, 0.0f) ==
              0.0f &&
          Presentation::computeCoveredCellClipEpsilonWorldPx(kTs, -2.0f) ==
              0.0f,
      "Clip epsilon helpers must return 0 for non-positive tile size or zoom");

  Services::Preview::PreviewOcclusionScratch scratch;
  scratch.ensureTableCapacities(1u, 4u);
  scratch.upsertCoveredCell(5, 5, 7, 10, 5);
  const Domain::Position occPos{6, 6, 7};

  struct ClippedQuad {
    float rx0 = 0.0f, ry0 = 0.0f, rx1 = 0.0f, ry1 = 0.0f;
    float fu0 = 0.0f, fv0 = 0.0f, fu1 = 0.0f, fv1 = 0.0f;
  };
  auto collectQuads = [&](float drawX, float drawY, float w, float h,
                          const glm::vec2 &anchor, float cellSize, float eps) {
    std::vector<ClippedQuad> out;
    Presentation::forEachCoveredCellClip(
        drawX, drawY, w, h, anchor, cellSize, eps, false, occPos, scratch,
        [&](float rx0, float ry0, float rx1, float ry1, float fu0, float fv0,
            float fu1, float fv1) {
          out.push_back({rx0, ry0, rx1, ry1, fu0, fv0, fu1, fv1});
        });
    return out;
  };

  for (const float zoom : {0.1f, 0.25f, 1.0f, 2.0f, 4.0f}) {
    const float screenEps =
        Presentation::computeCoveredCellClipEpsilonScreenPx(kTs * zoom);
    const float worldEps =
        Presentation::computeCoveredCellClipEpsilonWorldPx(kTs, zoom);
    requireCheck(std::fabs(worldEps * zoom - screenEps) < 1e-5f,
                 "Atlas worldEps * zoom must equal Tile screenEps at zoom=" +
                     std::to_string(zoom));
  }

  constexpr std::array<float, 3> kOverhangsWorld = {8.0f, 1.0f, 0.25f};
  for (const float zoom : {0.25f, 1.0f, 2.0f, 4.0f}) {
    const float screenEps =
        Presentation::computeCoveredCellClipEpsilonScreenPx(kTs * zoom);
    const float worldEps =
        Presentation::computeCoveredCellClipEpsilonWorldPx(kTs, zoom);
    const glm::vec2 worldAnchor(32.0f, 32.0f);
    const glm::vec2 screenAnchor = worldAnchor * zoom;

    for (const float overhang : kOverhangsWorld) {
      const auto worldQuads = collectQuads(
          worldAnchor.x - overhang, worldAnchor.y - overhang, kTs, kTs,
          worldAnchor, kTs, worldEps);
      const auto screenQuads = collectQuads(
          screenAnchor.x - overhang * zoom, screenAnchor.y - overhang * zoom,
          kTs * zoom, kTs * zoom, screenAnchor, kTs * zoom, screenEps);
      requireCheck(worldQuads.size() == screenQuads.size(),
                   "Atlas and Tile clipped-quad counts diverged at zoom=" +
                       std::to_string(zoom));
      for (size_t i = 0; i < worldQuads.size(); ++i) {
        const auto &wq = worldQuads[i];
        const auto &sq = screenQuads[i];
        requireCheck(std::fabs(wq.rx0 * zoom - sq.rx0) < 1e-4f &&
                         std::fabs(wq.ry0 * zoom - sq.ry0) < 1e-4f &&
                         std::fabs(wq.rx1 * zoom - sq.rx1) < 1e-4f &&
                         std::fabs(wq.ry1 * zoom - sq.ry1) < 1e-4f &&
                         std::fabs(wq.fu0 - sq.fu0) < 1e-5f &&
                         std::fabs(wq.fv0 - sq.fv0) < 1e-5f &&
                         std::fabs(wq.fu1 - sq.fu1) < 1e-5f &&
                         std::fabs(wq.fv1 - sq.fv1) < 1e-5f,
                     "Atlas and Tile clipped-quad bounds/UVs diverged");
      }
      if (overhang == 1.0f && zoom == 0.25f) {
        requireCheck(worldQuads.empty(),
                     "1 world px overhang must be clipped out at zoom=0.25");
      }
      if (overhang == 0.25f && zoom == 4.0f) {
        requireCheck(worldQuads.size() == 1u,
                     "0.25 world px overhang must be emitted at zoom=4.0");
      }
    }
  }
  std::cout << "[PASS] PreviewOverlayGlCases::testCoveredCellClipEpsilonQuadParity\n";
}

inline void testPreviewOverlayAtlasMultiZoomClipParity(
    OverlayGlTests::GpuHarness &gpu) {
  using namespace MapEditor;
  using OverlayGlTests::requireCheck;
  using OverlayGlTests::sampleTopDownRgba;

  ScopedSdlGpuImGui imgui(gpu, 256, 256);

  auto src = makeFluidSpriteSource();
  Services::ClientDataService cd;
  Domain::ItemDefinition groundDef{};
  groundDef.server_id = 100;
  groundDef.client_id = 100;
  groundDef.group = Domain::ItemGroup::Ground;
  groundDef.sprite_ids = {100};

  Domain::ItemDefinition occDef{};
  occDef.server_id = 501;
  occDef.client_id = 501;
  occDef.group = Domain::ItemGroup::None;
  occDef.draw_offset_x = 2;
  occDef.draw_offset_y = 2;
  occDef.sprite_ids = {202};
  cd.getMutableItemDefinitionStore().setItems({groundDef, occDef});

  Services::SpriteManager spriteMgr(src, true);
  spriteMgr.setGpuDevice(&gpu.device());
  requireCheck(spriteMgr.initializeAsync(1) &&
                   spriteMgr.preloadSprite(100) != nullptr &&
                   spriteMgr.preloadSprite(202) != nullptr,
               "Failed to preload sprites for multi-zoom parity test");
  spriteMgr.syncLUTWithAtlas();

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  auto occItem = std::make_unique<Domain::Item>(501);
  occItem->setType(cd.getItemTypeByServerId(501));
  map.getOrCreateTile({6, 6, 7})->addItemDirect(std::move(occItem));

  Rendering::OverlaySpriteCache spriteCache(src, &gpu.device());
  Presentation::PreviewOverlay overlay;
  requireCheck(
      overlay.initializeGpu(gpu.device(), gpu.pipelines, &gpu.staging),
      "PreviewOverlay::initializeGpu failed");
  std::vector<Services::Preview::PreviewTileData> tiles;
  Services::Preview::PreviewTileData prevTile(0, 0, 0);
  prevTile.addItem(100);
  tiles.push_back(std::move(prevTile));

  auto renderAndSample = [&](float zoom, glm::vec2 camPos, int sx, int sy) {
    const auto px = imgui.renderFrame([&](Rendering::GpuFrameContext &frame) {
      overlay.render(Presentation::PreviewRenderRequest{
          .drawList = ImGui::GetBackgroundDrawList(),
          .clientData = &cd,
          .spriteManager = &spriteMgr,
          .spriteCache = &spriteCache,
          .tiles = &tiles,
          .anchorWorldPos = {5, 5, 7},
          .cameraPos = camPos,
          .viewportPos = glm::vec2(0.0f, 0.0f),
          .viewportSize = glm::vec2(256.0f, 256.0f),
          .zoom = zoom,
          .style = Services::Preview::PreviewStyle::Ghost,
          .map = &map,
          .currentFloor = 7,
          .previewRevision = 20u,
          .providerId = 5u,
          .gpuFrameContext = &frame,
      });
    });
    return sampleTopDownRgba(px, 256, 256, sx, sy);
  };

  const auto p4 = renderAndSample(4.0f, glm::vec2(5.0f, 5.0f), 252, 252);
  requireCheck(p4[0] > 180u && p4[1] < 50u && p4[2] < 50u,
               "Atlas occluder must render red at zoom=4.0");
  const auto p025 =
      renderAndSample(0.25f, glm::vec2(5.03125f, 5.03125f), 135, 135);
  requireCheck(p025[0] < 120u && p025[2] > 30u && p025[2] >= p025[0],
               "Atlas 2-world-px sliver (0.5 screen px) must be excluded at zoom=0.25");
  const auto p1 = renderAndSample(1.0f, glm::vec2(5.0f, 5.0f), 159, 159);
  requireCheck(p1[0] > 180u && p1[1] < 50u && p1[2] < 50u,
               "Atlas occluder must re-appear red when zooming back to zoom=1.0");
  const auto p2 = renderAndSample(2.0f, glm::vec2(5.0f, 5.0f), 190, 190);
  requireCheck(p2[0] > 180u && p2[1] < 50u && p2[2] < 50u,
               "Atlas occluder must render red at zoom=2.0");

  overlay.shutdownGpu();
  spriteMgr.shutdownGpu();
  spriteCache.clearCache();
  std::cout << "[PASS] PreviewOverlayGlCases::testPreviewOverlayAtlasMultiZoomClipParity\n";
}

inline void runAll(OverlayGlTests::GpuHarness &gpu) {
  testPreviewOverlayDrawLayer3FluidAndKindStrictCreature(gpu);
  testPreviewOverlayAtlasLayer3FluidOccluder(gpu);
  testCoveredCellClipEpsilonQuadParity();
  testPreviewOverlayAtlasMultiZoomClipParity(gpu);
}

} // namespace PreviewOverlayGlCases
