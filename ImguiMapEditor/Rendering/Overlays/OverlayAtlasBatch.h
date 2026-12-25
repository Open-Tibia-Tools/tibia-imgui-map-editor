#pragma once

#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GLHandle.h"
#include "Rendering/Core/Shader.h"
#include <cstddef>
#include <filesystem>
#include <glm/glm.hpp>
#include <memory>
#include <span>

namespace MapEditor::Rendering {

class AtlasManager;

/**
 * Pure OpenGL (ImGui-free) instanced sprite batch rendering directly from
 * AtlasManager (GL_TEXTURE_2D_ARRAY) using shaders/sprite_batch.{vert,frag}.
 *
 * Replaces thousands of per-sprite ImDrawList::AddImage texture switches in
 * PreviewOverlay with 1 single glDrawElementsInstanced draw call.
 */
class OverlayAtlasBatch {
public:
  OverlayAtlasBatch() = default;
  ~OverlayAtlasBatch() = default;

  OverlayAtlasBatch(const OverlayAtlasBatch &) = delete;
  OverlayAtlasBatch &operator=(const OverlayAtlasBatch &) = delete;

  void setShaderDirectory(std::filesystem::path shader_directory);

  [[nodiscard]] bool ensureInitialized();
  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

  void uploadInstances(std::span<const SpriteInstance> instances);
  void clear() noexcept { instance_count_ = 0; }
  [[nodiscard]] size_t getInstanceCount() const noexcept {
    return instance_count_;
  }

  void drawRange(const AtlasManager &atlas, const glm::mat4 &mvp,
                 const glm::ivec4 &scissor_screen_px,
                 const glm::vec2 &display_pos_px, const glm::vec2 &fb_scale,
                 const glm::ivec2 &fb_size_px, size_t first_instance,
                 size_t count,
                 const glm::vec4 &global_tint = glm::vec4(1.0f)) const;

private:
  void bindInstanceAttribs(size_t base_bytes) const;
  bool initialized_ = false;
  bool init_attempted_ = false;
  std::filesystem::path shader_directory_;
  std::unique_ptr<Shader> shader_;
  DeferredVAOHandle vao_;
  DeferredVBOHandle quad_vbo_;
  DeferredVBOHandle ebo_;
  DeferredVBOHandle instance_vbo_;
  size_t gpu_capacity_ = 0;
  size_t instance_count_ = 0;
  int u_mvp_ = -1;
  int u_tex_ = -1;
  int u_global_tint_ = -1;
};

} // namespace MapEditor::Rendering
