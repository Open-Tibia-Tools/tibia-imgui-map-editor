#pragma once

#include "Tests/OverlayGlTestHelpers.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"

#include <glm/vec2.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace PreviewOverlayGlCases {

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

  // Layer-3 OnTop fluid container whose draw_offset=(8,8) at (6,6,7) overlaps (5,5,7).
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
    const std::filesystem::path &shadersDir) {
  using namespace MapEditor;
  using OverlayGlTests::requireCheck;

  TestHarness::ScopedHeadlessImGui imgui;

  auto src = makeFluidSpriteSource();
  src->add(300, 250, 40, 40);  // Colliding Monster outfit sprite
  src->add(301, 40, 250, 120); // Colliding NPC outfit sprite

  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems(makeFluidOccluderItemDefs());

  // Register colliding Monster & NPC "Armenius" with distinct lookTypes/sprites.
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
               "Failed to load colliding creature XMLs for PreviewOverlayDraw test");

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

  Rendering::OverlaySpriteCache spriteCache(src);
  const auto noneTexId = static_cast<ImTextureID>(
      static_cast<uintptr_t>(spriteCache.getTextureOrPlaceholder(200).id()));
  const auto bloodTexId = static_cast<ImTextureID>(
      static_cast<uintptr_t>(spriteCache.getTextureOrPlaceholder(202).id()));
  const auto monTexId = static_cast<ImTextureID>(
      static_cast<uintptr_t>(spriteCache.getTextureOrPlaceholder(300).id()));
  const auto npcTexId = static_cast<ImTextureID>(
      static_cast<uintptr_t>(spriteCache.getTextureOrPlaceholder(301).id()));
  requireCheck(noneTexId != bloodTexId && monTexId != npcTexId,
               "Precondition: distinct sprites must allocate distinct GL texture IDs");

  // 1) Layer-3 OnTop fluid occluder must render BLOOD sprite (explicit_subtype), not LIQUID_NONE.
  Presentation::PreviewOverlay overlay;
  overlay.setShaderDirectory(shadersDir);
  std::vector<Services::Preview::PreviewTileData> tiles;
  Services::Preview::PreviewTileData prevTile(0, 0, 0);
  prevTile.addItem(100);
  tiles.push_back(std::move(prevTile));

  bool sawBloodTex = false;
  bool sawNoneTex = false;
  TestHarness::runImGuiFrame([&] {
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(512.0f, 512.0f));
    ImGui::Begin("PreviewDrawFluidTest");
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
      if (tid == bloodTexId) {
        sawBloodTex = true;
      }
      if (tid == noneTexId) {
        sawNoneTex = true;
      }
    }
    ImGui::End();
  });
  requireCheck(
      sawBloodTex && !sawNoneTex,
      "PreviewOverlayDraw Layer-3 OnTop fluid occluder must honor explicit_subtype (LIQUID_BLOOD, not LIQUID_NONE)");

  // 2) Kind-strict creature_is_npc outfit fallback in PreviewOverlayAtlas/Draw.
  Services::SpriteManager spriteMgr(src, true);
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
    TestHarness::runImGuiFrame([&] {
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
      ImGui::SetNextWindowSize(ImVec2(512.0f, 512.0f));
      ImGui::Begin("PreviewDrawCreatureKindTest");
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
        if (tid == npcTexId) {
          outSawNpc = true;
        }
        if (tid == monTexId) {
          outSawMon = true;
        }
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
  requireCheck(glGetError() == GL_NO_ERROR,
               "GL error in PreviewOverlayDraw Layer-3 fluid & creature_is_npc test");
}

inline void testPreviewOverlayAtlasLayer3FluidOccluder(
    const std::filesystem::path &shadersDir) {
  using namespace MapEditor;
  using OverlayGlTests::OffscreenFbo;
  using OverlayGlTests::requireCheck;

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(128.0f, 128.0f));

  auto src = makeFluidSpriteSource();
  Services::ClientDataService cd;
  cd.getMutableItemDefinitionStore().setItems(makeFluidOccluderItemDefs());

  Services::SpriteManager spriteMgr(src, true);
  requireCheck(spriteMgr.initializeAsync(1),
               "SpriteManager::initializeAsync failed");
  requireCheck(spriteMgr.preloadSprite(100) != nullptr &&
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

  Rendering::OverlaySpriteCache spriteCache(src);
  Presentation::PreviewOverlay overlay;
  overlay.setShaderDirectory(shadersDir);

  std::vector<Services::Preview::PreviewTileData> tiles;
  Services::Preview::PreviewTileData prevTile(0, 0, 0);
  prevTile.addItem(100);
  tiles.push_back(std::move(prevTile));

  // Issue two atlas preview renders in the SAME ImGui frame to simultaneously
  // verify Layer-3 explicit_subtype fluid occlusion on the GPU atlas path and
  // deque-backed ImDrawList callback payload stability across multiple calls.
  TestHarness::runImGuiFrame([&] {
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
    });
  });

  OffscreenFbo fbo(128, 128);
  fbo.clear(0.0f, 0.0f, 0.0f, 1.0f);
  ImDrawData *dd = ImGui::GetDrawData();
  requireCheck(dd != nullptr, "Expected ImDrawData after ImGui::Render()");
  size_t atlasCallbacks = 0;
  for (int i = 0; i < dd->CmdListsCount; ++i) {
    const ImDrawList *cmdList = dd->CmdLists[i];
    for (int j = 0; j < cmdList->CmdBuffer.Size; ++j) {
      const ImDrawCmd &cmd = cmdList->CmdBuffer[j];
      if (cmd.UserCallback != nullptr &&
          cmd.UserCallback != ImDrawCallback_ResetRenderState) {
        cmd.UserCallback(cmdList, &cmd);
        ++atlasCallbacks;
      }
    }
  }
  requireCheck(atlasCallbacks >= 2u,
               "Expected >= 2 GPU atlas callbacks for two PreviewOverlay::render calls");
  requireCheck(glGetError() == GL_NO_ERROR,
               "GL error after executing PreviewOverlayAtlasRenderer callbacks");

  const auto px = fbo.readRgba();
  auto sampleTop = [&](int x, int y_top) {
    const int y_gl = 127 - y_top;
    const size_t idx = (static_cast<size_t>(y_gl) * 128u + x) * 4u;
    return std::array<uint8_t, 4>{px[idx], px[idx + 1], px[idx + 2],
                                  px[idx + 3]};
  };
  // Call 1 places tile (5,5) at [64..96, 64..96]; SE fluid occluder overlaps [88..96, 88..96].
  const auto occ1 = sampleTop(92, 92);
  requireCheck(
      occ1[0] > 180u && occ1[1] < 50u && occ1[2] < 50u,
      "Atlas Layer-3 OnTop fluid occluder must render LIQUID_BLOOD (red), got " +
          std::to_string(occ1[0]) + "," + std::to_string(occ1[1]) + "," +
          std::to_string(occ1[2]));
  // Call 2 shifts camera +2 tiles right -> tile (5,5) at [0..32, 64..96], occluder at [24..32, 88..96].
  const auto occ2 = sampleTop(28, 92);
  requireCheck(
      occ2[0] > 180u && occ2[1] < 50u && occ2[2] < 50u,
      "Second PreviewOverlay::render in same ImGui frame must keep intact callback payload");
}

inline void runAll(const std::filesystem::path &shadersDir) {
  testPreviewOverlayDrawLayer3FluidAndKindStrictCreature(shadersDir);
  testPreviewOverlayAtlasLayer3FluidOccluder(shadersDir);
}

} // namespace PreviewOverlayGlCases
