#pragma once

#include "Rendering/Core/Framebuffer.h"
#include "Rendering/Core/GLHandle.h"
#include "Rendering/Core/Shader.h"
#include <memory>

namespace MapEditor::Rendering {

/**
 * Owns the offscreen FBO, premultiplied fade shader, and full-screen quad
 * used for uniform per-floor alpha compositing in In-Game Preview.
 *
 * GL state contract: beginLayer()/bindLayer() bind GL_FRAMEBUFFER (draw + read)
 * and composite() enables GL_BLEND with premultiplied Porter-Duff blend funcs.
 * Callers must guard/restore GL state at frame boundaries.
 */
class FloorFadeCompositor {
public:
  FloorFadeCompositor() = default;
  ~FloorFadeCompositor() = default;
  FloorFadeCompositor(const FloorFadeCompositor &) = delete;
  FloorFadeCompositor &operator=(const FloorFadeCompositor &) = delete;

  // Lazily initializes GPU resources, resizes the offscreen FBO to (width, height),
  // binds it as draw target, and clears to transparent black (0, 0, 0, 0).
  // Returns false without leaving the offscreen FBO bound on failure.
  [[nodiscard]] bool beginLayer(int width, int height);

  // Re-binds the offscreen FBO as the active draw target.
  void bindLayer();

  // Composites the offscreen floor texture onto the currently bound draw FBO
  // using premultiplied Porter-Duff over blending scaled by uniform `alpha`.
  void composite(float alpha);

private:
  [[nodiscard]] bool ensureInitialized();

  Framebuffer fbo_;
  std::unique_ptr<Shader> shader_;
  DeferredVAOHandle vao_;
  DeferredVBOHandle vbo_;
  bool init_failed_ = false;
};

} // namespace MapEditor::Rendering
