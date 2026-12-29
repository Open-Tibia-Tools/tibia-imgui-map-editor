#pragma once

#include "Core/TextureHandle.h"
#include <cstdint>
#include <functional>

namespace MapEditor::Domain {
struct Position;
} // namespace MapEditor::Domain

namespace MapEditor::Core {

/**
 * Plain handle describing an offscreen-rendered Teleport preview texture
 * (either 15x11 Game view or Minimap view) for ImGui presentation.
 */
struct TeleportPreviewTexture {
  TextureHandle texture{};
  int width_px = 0;
  int height_px = 0;
  float uv0_x = 0.0f;
  float uv0_y = 0.0f;
  float uv1_x = 1.0f;
  float uv1_y = 1.0f;

  [[nodiscard]] bool isValid() const noexcept { return texture.isValid(); }
};

/**
 * On-demand preview texture provider callbacks wired at the Application layer
 * so UI widgets stay free of GPU render-target ownership and Rendering dependencies.
 */
struct TeleportPreviewProvider {
  std::function<TeleportPreviewTexture(const Domain::Position &dest,
                                       int width_px, int height_px)>
      acquire_game_preview;
  std::function<TeleportPreviewTexture(const Domain::Position &dest,
                                       int zoom_step, int width_px,
                                       int height_px)>
      acquire_minimap_preview;
};

} // namespace MapEditor::Core
