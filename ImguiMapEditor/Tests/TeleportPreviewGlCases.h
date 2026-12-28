#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Passes/TeleportPreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ViewSettings.h"
#include <array>
#include <cstdint>
#include <glad/glad.h>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace TeleportPreviewGlCases {

template <typename SyntheticSourceT, typename RequireFn, typename SampleFn>
void runTeleportGamePreviewGlTests(RequireFn &&require,
                                   SampleFn &&sampleTopDown) {
  using namespace MapEditor;

  auto src = std::make_shared<SyntheticSourceT>();
  src->add(10, 210, 210, 210); // light gray ground
  src->add(11, 240, 35, 35);   // bright red center tile
  src->add(12, 35, 220, 45);   // bright green streamed sprite (not preloaded initially)

  Services::SpriteManager sm(src, true);
  require(sm.initializeAsync(1), "TeleportPreviewGL: initializeAsync failed");
  require(sm.preloadSprite(10) != nullptr, "TeleportPreviewGL: preload(10) failed");
  require(sm.preloadSprite(11) != nullptr, "TeleportPreviewGL: preload(11) failed");
  sm.syncLUTWithAtlas();

  Domain::ItemType gray_g{}, red_g{}, green_g{};
  gray_g.server_id = 100;
  gray_g.client_id = 100;
  gray_g.group = Domain::ItemGroup::Ground;
  gray_g.flags = Domain::ItemFlag::FullTile;
  gray_g.sprite_ids = {10};

  red_g.server_id = 101;
  red_g.client_id = 101;
  red_g.group = Domain::ItemGroup::Ground;
  red_g.flags = Domain::ItemFlag::FullTile;
  red_g.sprite_ids = {11};

  green_g.server_id = 102;
  green_g.client_id = 102;
  green_g.group = Domain::ItemGroup::Ground;
  green_g.flags = Domain::ItemFlag::FullTile;
  green_g.sprite_ids = {12};

  Domain::ChunkedMap map;
  for (int y = 90; y <= 112; ++y) {
    for (int x = 90; x <= 112; ++x) {
      map.getOrCreateTile(x, y, 7)->emplaceGround(100, &gray_g);
    }
  }
  map.getTile(100, 100, 7)->emplaceGround(101, &red_g, 1, true);

  Rendering::SpriteBatch batch;
  require(batch.initialize(), "TeleportPreviewGL: SpriteBatch init failed");
  Rendering::TeleportPreviewRenderer tp_renderer(batch, sm, nullptr);

  Services::ViewSettings vs{};
  vs.animate_items = false;
  vs.animate_creatures = false;
  vs.map_lighting_enabled = false;
  const Rendering::AnimationTicks ticks{};

  // 1. Exact 480x352 15x11 render + exact center col=7, row=5 alignment
  const auto tex1 = tp_renderer.renderGamePreview(1u, map, {100, 100, 7}, vs,
                                                  ticks, 480, 352);
  require(tex1.isValid() && tex1.width_px == 480 && tex1.height_px == 352 &&
              tex1.uv0_x == 0.0f && tex1.uv0_y == 1.0f &&
              tex1.uv1_x == 1.0f && tex1.uv1_y == 0.0f &&
              !tp_renderer.hadMissingSpritesOnLastGameRender() &&
              tp_renderer.getGameRenderCount() == 1u,
          "TeleportPreviewGL: 480x352 Game preview render failed");

  std::vector<uint8_t> rgba(480u * 352u * 4u);
  glBindTexture(GL_TEXTURE_2D, tex1.texture.asUint32());
  glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  glBindTexture(GL_TEXTURE_2D, 0);

  const auto center_px = sampleTopDown(rgba, 480, 352, 7 * 32 + 16, 5 * 32 + 16);
  const auto east_px = sampleTopDown(rgba, 480, 352, 8 * 32 + 16, 5 * 32 + 16);
  require(center_px[0] > 210 && center_px[1] < 60 && center_px[2] < 60,
          "TeleportPreviewGL: center tile (col 7, row 5) must match red destination tile");
  require(east_px[0] > 180 && east_px[1] > 180 && east_px[2] > 180,
          "TeleportPreviewGL: adjacent tile (col 8, row 5) must match gray ground");

  // 2. Cache hit when key unchanged; cache miss after invalidateForSession
  const auto tex2 = tp_renderer.renderGamePreview(1u, map, {100, 100, 7}, vs,
                                                  ticks, 480, 352);
  require(tex2.texture == tex1.texture &&
              tp_renderer.getGameRenderCount() == 1u,
          "TeleportPreviewGL: identical frame must hit cache with 0 extra GPU renders");

  tp_renderer.invalidateForSession(1u);
  (void)tp_renderer.renderGamePreview(1u, map, {100, 100, 7}, vs, ticks, 480, 352);
  require(tp_renderer.getGameRenderCount() == 2u,
          "TeleportPreviewGL: invalidateForSession must force re-render");

  // 3. Async missing sprite MUST NOT freeze cache until sprite arrives
  map.getTile(100, 100, 7)->emplaceGround(102, &green_g, 1, true);
  map.markChanged();
  (void)tp_renderer.renderGamePreview(1u, map, {100, 100, 7}, vs, ticks, 480, 352);
  require(tp_renderer.hadMissingSpritesOnLastGameRender() &&
              tp_renderer.getGameRenderCount() == 3u,
          "TeleportPreviewGL: unloaded sprite must set hadMissingSpritesOnLastGameRender");

  (void)tp_renderer.renderGamePreview(1u, map, {100, 100, 7}, vs, ticks, 480, 352);
  require(tp_renderer.getGameRenderCount() == 4u,
          "TeleportPreviewGL: cache must NOT freeze while sprites are missing");

  require(sm.preloadSprite(12) != nullptr, "TeleportPreviewGL: preload(12) failed");
  sm.syncLUTWithAtlas();
  const auto tex_green =
      tp_renderer.renderGamePreview(1u, map, {100, 100, 7}, vs, ticks, 480, 352);
  require(!tp_renderer.hadMissingSpritesOnLastGameRender() &&
              tp_renderer.getGameRenderCount() == 5u,
          "TeleportPreviewGL: once sprite arrives, missing flag clears");
  glBindTexture(GL_TEXTURE_2D, tex_green.texture.asUint32());
  glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  glBindTexture(GL_TEXTURE_2D, 0);
  const auto green_px = sampleTopDown(rgba, 480, 352, 7 * 32 + 16, 5 * 32 + 16);
  require(green_px[1] > 190 && green_px[0] < 60,
          "TeleportPreviewGL: streamed green sprite must render cleanly on center tile");

  (void)tp_renderer.renderGamePreview(1u, map, {100, 100, 7}, vs, ticks, 480, 352);
  require(tp_renderer.getGameRenderCount() == 5u,
          "TeleportPreviewGL: cache must freeze once all sprites are loaded");

  tp_renderer.releaseGpuResources();
  require(glGetError() == GL_NO_ERROR, "TeleportPreviewGL: GL error");
  std::cout << "[PASS] TeleportPreviewRenderer 15x11 Game FBO, center alignment, caching & async retry\n";
}

} // namespace TeleportPreviewGlCases
