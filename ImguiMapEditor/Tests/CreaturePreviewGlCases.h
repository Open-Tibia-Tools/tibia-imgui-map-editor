#pragma once

#include "Tests/OverlayGlTestHelpers.h"

#include "Brushes/Core/IBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/CreaturePreviewProvider.h"
#include "Services/Preview/PreviewInternalHelpers.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Map/IMapOverlayHost.h"
#include "UI/Utils/ImGuiTexture.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/vec2.hpp>
#include <imgui.h>
#include <imgui_impl_sdlgpu3.h>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace CreaturePreviewGlCases {

struct EmittedImGuiQuad {
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;
  ImTextureID texId = 0;
  ImU32 col = 0;
};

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

inline std::vector<EmittedImGuiQuad>
collectEmittedQuads(const ImDrawList *dl, int idxStart) {
  std::vector<EmittedImGuiQuad> quads;
  if (!dl) {
    return quads;
  }
  const unsigned int minIdx = static_cast<unsigned int>(std::max(0, idxStart));
  for (int i = 0; i < dl->CmdBuffer.Size; ++i) {
    const ImDrawCmd &cmd = dl->CmdBuffer[i];
    if (cmd.UserCallback != nullptr || cmd.ElemCount == 0u) {
      continue;
    }
    const unsigned int cmdEnd = cmd.IdxOffset + cmd.ElemCount;
    if (cmdEnd <= minIdx) {
      continue;
    }
    const unsigned int startOff = std::max(cmd.IdxOffset, minIdx);
    const ImTextureID tid = cmd.GetTexID();
    for (unsigned int off = startOff; off + 5u < cmdEnd; off += 6u) {
      float minX = 1e9f;
      float minY = 1e9f;
      float maxX = -1e9f;
      float maxY = -1e9f;
      ImU32 col = 0;
      for (unsigned int j = 0; j < 6u; ++j) {
        const ImDrawIdx idx = dl->IdxBuffer[static_cast<int>(off + j)];
        const ImDrawVert &v =
            dl->VtxBuffer[static_cast<int>(cmd.VtxOffset + idx)];
        minX = std::min(minX, v.pos.x);
        minY = std::min(minY, v.pos.y);
        maxX = std::max(maxX, v.pos.x);
        maxY = std::max(maxY, v.pos.y);
        if (j == 0u) {
          col = v.col;
        }
      }
      quads.push_back({minX, minY, maxX, maxY, tid, col});
    }
  }
  return quads;
}

inline const EmittedImGuiQuad *
findQuadByTex(const std::vector<EmittedImGuiQuad> &quads, ImTextureID tid) {
  for (const auto &q : quads) {
    if (q.texId == tid) {
      return &q;
    }
  }
  return nullptr;
}

inline void testPreviewOverlayLookItemMultiTileAndMultiLayer(
    OverlayGlTests::GpuHarness &gpu) {
  using namespace MapEditor;
  using OverlayGlTests::requireCheck;
  using OverlayGlTests::sampleTopDownRgba;

  ScopedSdlGpuImGui imgui(gpu, 512, 512);

  auto src = std::make_shared<OverlayGlTests::SolidSpriteSource>();
  for (uint32_t sid = 400; sid <= 407; ++sid) {
    src->add(sid, static_cast<uint8_t>(40 + (sid - 400) * 25), 120, 200);
  }
  src->add(411, 20, 200, 80);
  src->add(412, 40, 200, 100);
  src->add(413, 60, 200, 120);
  src->add(420, 200, 40, 40);
  src->add(421, 40, 40, 220);
  src->add(425, 180, 180, 40);
  src->add(426, 40, 180, 180);
  src->add(430, 120, 100, 80);
  src->add(440, 100, 200, 50); // Mount
  src->add(441, 220, 120, 50); // Mounted rider (z=1)
  src->add(442, 50, 50, 220);  // Unmounted rider (z=0)

  Services::ClientDataService cd;
  std::vector<Domain::ItemDefinition> defs;
  {
    Domain::ItemDefinition d{};
    d.server_id = 1551;
    d.client_id = 1551;
    d.width = 2;
    d.height = 2;
    d.layers = 2;
    d.draw_offset_x = 8;
    d.draw_offset_y = 8;
    d.sprite_ids = {400, 401, 402, 403, 404, 405, 406, 407};
    defs.push_back(std::move(d));
  }
  {
    Domain::ItemDefinition d{};
    d.server_id = 1552;
    d.client_id = 1552;
    d.width = 2;
    d.height = 2;
    d.layers = 1;
    d.sprite_ids = {0, 411, 412, 413};
    defs.push_back(std::move(d));
  }
  {
    Domain::ItemDefinition d{};
    d.server_id = 1553;
    d.client_id = 1553;
    d.frames = 2;
    d.has_animation_data = true;
    d.animation_mode = 1;
    d.frame_durations = {{500u, 500u}, {500u, 500u}};
    d.total_duration = 1000u;
    d.sprite_ids = {420, 421};
    defs.push_back(std::move(d));
  }
  {
    Domain::ItemDefinition d{};
    d.server_id = 1554;
    d.client_id = 1554;
    d.pattern_x = 2;
    d.sprite_ids = {425, 426};
    defs.push_back(std::move(d));
  }
  {
    Domain::ItemDefinition d{};
    d.server_id = 600;
    d.client_id = 600;
    d.flags = Domain::ItemFlag::HasElevation;
    d.elevation = 8;
    d.sprite_ids = {430};
    defs.push_back(std::move(d));
  }
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  {
    IO::ClientItem rider{};
    rider.id = 30;
    rider.width = 1;
    rider.height = 1;
    rider.layers = 1;
    rider.pattern_x = 4;
    rider.pattern_y = 1;
    rider.pattern_z = 2;
    rider.frames = 1;
    rider.has_offset = true;
    rider.offset_x = 12;
    rider.offset_y = 6;
    rider.sprite_ids = {442, 442, 442, 442, 441, 441, 441, 441};
    cd.registerOutfitData(rider);

    IO::ClientItem mount{};
    mount.id = 31;
    mount.width = 1;
    mount.height = 1;
    mount.layers = 1;
    mount.pattern_x = 4;
    mount.pattern_y = 1;
    mount.pattern_z = 1;
    mount.frames = 1;
    mount.has_offset = true;
    mount.offset_x = 8;
    mount.offset_y = 8;
    mount.sprite_ids = {440, 440, 440, 440};
    cd.registerOutfitData(mount);
  }

  Rendering::OverlaySpriteCache spriteCache(src, &gpu.device());
  auto texIdFor = [&](uint32_t sid) {
    return UI::toImTextureId(
        spriteCache.getTextureOrPlaceholder(sid).textureHandle());
  };

  Services::SpriteManager spriteMgr(src, true);
  spriteMgr.setGpuDevice(&gpu.device());
  requireCheck(spriteMgr.initializeAsync(1),
               "SpriteManager::initializeAsync failed");
  for (uint32_t sid : {400u, 401u, 402u, 403u, 404u, 405u, 406u, 407u, 411u,
                       412u, 413u, 420u, 421u, 425u, 426u, 430u, 440u, 441u,
                       442u}) {
    requireCheck(spriteMgr.preloadSprite(sid) != nullptr,
                 "preloadSprite failed in CreaturePreviewGlCases");
  }
  spriteMgr.syncLUTWithAtlas();

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  Presentation::PreviewOverlay overlay;

  auto renderPreviewQuads =
      [&](const std::vector<Services::Preview::PreviewTileData> &tiles,
          Services::SpriteManager *sm, float zoom, uint64_t rev,
          const Rendering::AnimationTicks *ticks = nullptr,
          bool animateItems = false, bool animateCreatures = false) {
        std::vector<EmittedImGuiQuad> out;
        (void)imgui.renderFrame([&](Rendering::GpuFrameContext &) {
          ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
          ImGui::SetNextWindowSize(ImVec2(512.0f, 512.0f));
          ImGui::Begin("CreaturePreviewGlTest", nullptr,
                       ImGuiWindowFlags_NoDecoration |
                           ImGuiWindowFlags_NoBackground);
          ImDrawList *dl = ImGui::GetWindowDrawList();
          const int idxStart = dl->IdxBuffer.Size;
          overlay.render(Presentation::PreviewRenderRequest{
              .drawList = dl,
              .clientData = &cd,
              .spriteManager = sm,
              .spriteCache = &spriteCache,
              .tiles = &tiles,
              .anchorWorldPos = {5, 5, 7},
              .cameraPos = glm::vec2(5.0f, 5.0f),
              .viewportPos = glm::vec2(0.0f, 0.0f),
              .viewportSize = glm::vec2(512.0f, 512.0f),
              .zoom = zoom,
              .style = Services::Preview::PreviewStyle::Ghost,
              .map = &map,
              .animTicks = ticks,
              .animateItems = animateItems,
              .animateCreatures = animateCreatures,
              .currentFloor = 7,
              .previewRevision = rev,
              .providerId = 10u,
          });
          out = collectEmittedQuads(dl, idxStart);
          ImGui::End();
        });
        return out;
      };

  // 1) 2x2 x 2-layer lookItem (1551, draw_offset=(8,8)) on BOTH CPU (sm=nullptr) and SpriteManager paths.
  {
    Services::Preview::PreviewTileData t(0, 0, 0);
    t.creature_name = "Shredderthrower";
    t.creature_outfit = Domain::Outfit{.lookItem = 1551};
    const std::vector<Services::Preview::PreviewTileData> tiles{t};

    auto verifyPillar = [&](Services::SpriteManager *sm, uint64_t rev,
                            const char *label) {
      const auto quads = renderPreviewQuads(tiles, sm, 1.0f, rev);
      for (uint32_t layer = 0; layer < 2u; ++layer) {
        for (uint32_t cy = 0; cy < 2u; ++cy) {
          for (uint32_t cx = 0; cx < 2u; ++cx) {
            const uint32_t sid = 400u + layer * 4u + cy * 2u + cx;
            const auto *q = findQuadByTex(quads, texIdFor(sid));
            requireCheck(q != nullptr,
                         std::string(label) + ": missing lookItem sprite " +
                             std::to_string(sid));
            const float expX0 = 256.0f - 8.0f - static_cast<float>(cx) * 32.0f;
            const float expY0 = 256.0f - 8.0f - static_cast<float>(cy) * 32.0f;
            requireCheck(std::fabs(q->x0 - expX0) < 0.01f &&
                             std::fabs(q->y0 - expY0) < 0.01f &&
                             std::fabs((q->x1 - q->x0) - 32.0f) < 0.01f &&
                             std::fabs((q->y1 - q->y0) - 32.0f) < 0.01f,
                         std::string(label) + ": misaligned lookItem quad " +
                             std::to_string(sid));
          }
        }
      }
    };
    verifyPillar(nullptr, 1u, "CPU fallback");
    verifyPillar(&spriteMgr, 2u, "SpriteManager dims");
  }

  // 2) Sparse (0,0)==0 lookItem (1552)
  {
    Services::Preview::PreviewTileData t(0, 0, 0);
    t.creature_name = "SparsePillar";
    t.creature_outfit = Domain::Outfit{.lookItem = 1552};
    const auto quads = renderPreviewQuads({t}, nullptr, 1.0f, 3u);
    const auto *q10 = findQuadByTex(quads, texIdFor(411));
    const auto *q01 = findQuadByTex(quads, texIdFor(412));
    const auto *q11 = findQuadByTex(quads, texIdFor(413));
    requireCheck(q10 && q01 && q11,
                 "Sparse (0,0)==0 lookItem must emit all 3 non-zero sub-tiles");
    requireCheck(q10->x0 == 224.0f && q10->y0 == 256.0f &&
                     q01->x0 == 256.0f && q01->y0 == 224.0f &&
                     q11->x0 == 224.0f && q11->y0 == 224.0f,
                 "Sparse (0,0)==0 lookItem sub-tiles must preserve 32px stride");
  }

  // 3) Fractional zoom seam-free edge snapping (1.3333x on 2x2 lookItem).
  {
    Services::Preview::PreviewTileData t(0, 0, 0);
    t.creature_name = "Shredderthrower";
    t.creature_outfit = Domain::Outfit{.lookItem = 1551};
    const auto quads = renderPreviewQuads({t}, nullptr, 1.3333f, 4u);
    const auto *q00 = findQuadByTex(quads, texIdFor(400));
    const auto *q10 = findQuadByTex(quads, texIdFor(401));
    const auto *q01 = findQuadByTex(quads, texIdFor(402));
    requireCheck(q00 && q10 && q01,
                 "Fractional zoom 2x2 lookItem missing sub-tile quads");
    requireCheck(q10->x1 == q00->x0 && q01->y1 == q00->y0,
                 "Fractional zoom 2x2 lookItem must have zero seams between cells");
  }

  // 4) Animated lookItem gated by animateItems + global_ms & map-pattern lookup.
  {
    Services::Preview::PreviewTileData animT(0, 0, 0);
    animT.creature_name = "AnimLookItem";
    animT.creature_outfit = Domain::Outfit{.lookItem = 1553};
    Rendering::AnimationTicks ticks{};
    ticks.global_ms = 600;
    ticks.creature_ms = 600;

    const auto qItemAnim =
        renderPreviewQuads({animT}, &spriteMgr, 1.0f, 5u, &ticks, true, false);
    requireCheck(findQuadByTex(qItemAnim, texIdFor(421)) != nullptr &&
                     findQuadByTex(qItemAnim, texIdFor(420)) == nullptr,
                 "Animated lookItem must advance frame using animateItems + global_ms");

    const auto qCreatureOnly =
        renderPreviewQuads({animT}, &spriteMgr, 1.0f, 6u, &ticks, false, true);
    requireCheck(findQuadByTex(qCreatureOnly, texIdFor(420)) != nullptr &&
                     findQuadByTex(qCreatureOnly, texIdFor(421)) == nullptr,
                 "Animated lookItem must stay on frame 0 when animateItems is false");

    Services::Preview::PreviewTileData patT(0, 0, 0);
    patT.creature_name = "PatternLookItem";
    patT.creature_outfit = Domain::Outfit{.lookItem = 1554};
    const auto qPat = renderPreviewQuads({patT}, &spriteMgr, 1.0f, 7u);
    requireCheck(findQuadByTex(qPat, texIdFor(426)) != nullptr &&
                     findQuadByTex(qPat, texIdFor(425)) == nullptr,
                 "lookItem at world x=5 (pattern_x=2) must use calculateMapPattern (pat_x=1)");
  }

  // 5) Underlying map tile elevation shifts creature-only preview by (-8,-8).
  {
    auto *tile = map.getOrCreateTile({5, 5, 7});
    auto parcel = std::make_unique<Domain::Item>(600);
    parcel->setType(cd.getItemTypeByServerId(600));
    tile->addItemDirect(std::move(parcel));
    map.markChanged();

    Services::Preview::PreviewTileData t(0, 0, 0);
    t.creature_name = "Shredderthrower";
    t.creature_outfit = Domain::Outfit{.lookItem = 1551};
    for (auto *sm : std::array<Services::SpriteManager *, 2>{nullptr, &spriteMgr}) {
      const auto quads = renderPreviewQuads({t}, sm, 1.0f, sm ? 9u : 8u);
      const auto *q00 = findQuadByTex(quads, texIdFor(400));
      requireCheck(q00 != nullptr,
                   "Elevated lookItem preview missing cell (0,0)");
      requireCheck(std::fabs(q00->x0 - 240.0f) < 0.01f &&
                       std::fabs(q00->y0 - 240.0f) < 0.01f,
                   "Underlying map tile elevation (8px) must shift creature preview by (-8,-8)");
    }
    tile->removeItem(0);
    map.markChanged();
  }

  // 6) Mounted lookType offset parity + OverlayManager GPU atlas render + GpuReadback.
  {
    Services::Preview::PreviewTileData t(0, 0, 0);
    t.creature_name = "MountedHero";
    Domain::Outfit o{};
    o.lookType = 30;
    o.lookMount = 31;
    t.creature_outfit = o;
    const auto quads = renderPreviewQuads({t}, &spriteMgr, 1.0f, 10u);
    const auto *qMount = findQuadByTex(quads, texIdFor(440));
    const auto *qRider = findQuadByTex(quads, texIdFor(441));
    requireCheck(qMount && qRider && findQuadByTex(quads, texIdFor(442)) == nullptr,
                 "Mounted creature must render mount (440) and mounted rider (z=1, 441)");
    requireCheck(std::fabs(qMount->x0 - 240.0f) < 0.01f &&
                     std::fabs(qMount->y0 - 240.0f) < 0.01f &&
                     std::fabs(qRider->x0 - 248.0f) < 0.01f &&
                     std::fabs(qRider->y0 - 248.0f) < 0.01f,
                 "Mounted preview quad positions must match CreatureRenderer (-2*mount, -mount)");

    // Render mounted creature through OverlayManager (GPU context wired) + GpuReadback
    Presentation::OverlayManager overlayMgr;
    std::vector<Services::Preview::PreviewTileData> tiles{t};
    const auto px = imgui.renderFrame([&](Rendering::GpuFrameContext &frame) {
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
          .viewportSize = glm::vec2(512.0f, 512.0f),
          .zoom = 1.0f,
          .style = Services::Preview::PreviewStyle::Ghost,
          .map = &map,
          .currentFloor = 7,
          .previewRevision = 11u,
          .providerId = 10u,
      });
    });
    const auto pMount = sampleTopDownRgba(px, 512, 512, 242, 242);
    const auto pRider = sampleTopDownRgba(px, 512, 512, 260, 260);
    requireCheck(pMount[1] > pMount[0] && pRider[0] > pRider[2],
                 "OverlayManager mounted preview GPU readback mismatch");
    overlayMgr.releaseGpuResources();
  }

  overlay.shutdownGpu();
  spriteMgr.shutdownGpu();
  spriteCache.clearCache();
  std::cout << "[PASS] CreaturePreviewGlCases::testPreviewOverlayLookItemMultiTileAndMultiLayer\n";
}

inline void testPreviewOverlayCreatureCtrlEraseNoOpaqueMask(
    OverlayGlTests::GpuHarness &gpu) {
  using namespace MapEditor;
  using OverlayGlTests::requireCheck;
  using OverlayGlTests::sampleTopDownRgba;

  ScopedSdlGpuImGui imgui(gpu, 512, 512);

  auto src = std::make_shared<OverlayGlTests::SolidSpriteSource>();
  src->add(100, 90, 90, 90);
  src->add(500, 200, 120, 60);
  src->add(501, 200, 140, 60);
  src->add(502, 200, 160, 60);
  src->add(503, 200, 180, 60);

  Services::ClientDataService cd;
  Domain::ItemDefinition groundDef{};
  groundDef.server_id = 100;
  groundDef.client_id = 100;
  groundDef.group = Domain::ItemGroup::Ground;
  groundDef.sprite_ids = {100};

  Domain::ItemDefinition pillarDef{};
  pillarDef.server_id = 1551;
  pillarDef.client_id = 1551;
  pillarDef.width = 2;
  pillarDef.height = 2;
  pillarDef.sprite_ids = {500, 501, 502, 503};
  cd.getMutableItemDefinitionStore().setItems({groundDef, pillarDef});

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  const Domain::Position pos{5, 5, 7};
  auto *tile = map.getOrCreateTile(pos);
  tile->emplaceGround(100, cd.getItemTypeByServerId(100));
  auto cr = std::make_unique<Domain::Creature>("Shredderthrower", 60, 2, false);
  cr->outfit.lookType = 0;
  cr->outfit.lookItem = 1551;
  tile->setCreature(std::move(cr));

  Services::Preview::CreaturePreviewProvider provider("Rat", nullptr, 2,
                                                      nullptr, &map);
  provider.updateCursorPosition(pos);
  provider.updateModifiers(Brushes::Modifiers::Ctrl);

  Rendering::OverlaySpriteCache spriteCache(src, &gpu.device());
  Presentation::OverlayManager overlayMgr;

  auto renderCtrlQuads = [&](uint64_t rev, std::vector<uint8_t> &outPixels) {
    std::vector<EmittedImGuiQuad> out;
    const auto &tiles = provider.getTiles();
    outPixels = imgui.renderFrame([&](Rendering::GpuFrameContext &frame) {
      overlayMgr.setGpuContext(&gpu.device(), &gpu.pipelines, &gpu.staging,
                               &frame);
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
      ImGui::SetNextWindowSize(ImVec2(512.0f, 512.0f));
      ImGui::Begin("CreatureCtrlEraseGlTest", nullptr,
                   ImGuiWindowFlags_NoDecoration |
                       ImGuiWindowFlags_NoBackground);
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const int idxStart = dl->IdxBuffer.Size;
      overlayMgr.renderPreviewOverlay(UI::PreviewOverlayRequest{
          .drawList = dl,
          .clientData = &cd,
          .spriteManager = nullptr,
          .spriteCache = &spriteCache,
          .tiles = &tiles,
          .anchorWorldPos = pos,
          .cameraPos = glm::vec2(5.0f, 5.0f),
          .viewportPos = glm::vec2(0.0f, 0.0f),
          .viewportSize = glm::vec2(512.0f, 512.0f),
          .zoom = 1.0f,
          .style = Services::Preview::PreviewStyle::Ghost,
          .map = &map,
          .currentFloor = 7,
          .previewRevision = rev,
          .providerId = 11u,
      });
      out = collectEmittedQuads(dl, idxStart);
      ImGui::End();
    });
    return out;
  };

  const ImU32 kOpaqueMaskCol = static_cast<ImU32>(Config::Colors::MAP_BACKGROUND);

  std::vector<uint8_t> occPx;
  const auto occQuads = renderCtrlQuads(1u, occPx);
  bool sawOpaqueMask = false;
  bool sawTranslucentRedWash = false;
  for (const auto &q : occQuads) {
    if (q.col == kOpaqueMaskCol) {
      sawOpaqueMask = true;
    }
    const uint32_t r = (q.col >> IM_COL32_R_SHIFT) & 0xFFu;
    const uint32_t a = (q.col >> IM_COL32_A_SHIFT) & 0xFFu;
    if (q.col == IM_COL32(255, 48, 48, 110) && a < 255u && r > 200u) {
      sawTranslucentRedWash = true;
    }
  }
  int doomedSubTiles = 0;
  for (uint32_t sid = 500; sid <= 503; ++sid) {
    const auto tid = UI::toImTextureId(
        spriteCache.getTextureOrPlaceholder(sid).textureHandle());
    const auto *q = findQuadByTex(occQuads, tid);
    if (q && q->col == Presentation::kPreviewInvalidTileTint) {
      ++doomedSubTiles;
    }
  }
  requireCheck(!sawOpaqueMask,
               "Creature Ctrl-erase must never emit opaque MAP_BACKGROUND mask rect");
  requireCheck(sawTranslucentRedWash,
               "Creature Ctrl-erase over creature must emit translucent red wash");
  requireCheck(doomedSubTiles == 4,
               "Creature Ctrl-erase over 2x2 creature must highlight all 4 doomed sub-tiles in red tint");
  const auto pOcc = sampleTopDownRgba(occPx, 512, 512, 272, 272);
  requireCheck(pOcc[0] > 40u,
               "Creature Ctrl-erase GPU readback expected visible red wash");

  tile->removeCreature();
  map.markChanged();
  std::vector<uint8_t> emptyPx;
  const auto emptyQuads = renderCtrlQuads(2u, emptyPx);
  bool sawEmptyOpaque = false;
  bool sawEmptyWash = false;
  int emptyCreatureQuads = 0;
  for (const auto &q : emptyQuads) {
    if (q.col == kOpaqueMaskCol) {
      sawEmptyOpaque = true;
    }
    if (q.col == IM_COL32(255, 68, 68, 85)) {
      sawEmptyWash = true;
    }
    if (q.col == Presentation::kPreviewInvalidTileTint) {
      ++emptyCreatureQuads;
    }
  }
  requireCheck(!sawEmptyOpaque && sawEmptyWash && emptyCreatureQuads == 0,
               "Creature Ctrl-erase over empty tile must render translucent footprint wash only");

  overlayMgr.releaseGpuResources();
  spriteCache.clearCache();
  std::cout << "[PASS] CreaturePreviewGlCases::testPreviewOverlayCreatureCtrlEraseNoOpaqueMask\n";
}

inline void runAll(OverlayGlTests::GpuHarness &gpu) {
  testPreviewOverlayLookItemMultiTileAndMultiLayer(gpu);
  testPreviewOverlayCreatureCtrlEraseNoOpaqueMask(gpu);
}

} // namespace CreaturePreviewGlCases
