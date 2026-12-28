#pragma once

#include "Rendering/Core/GLHandle.h"
#include "Rendering/Core/Shader.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <memory>

namespace MapEditor::Rendering {

struct SilhouetteDrawParams {
  glm::vec4 quad_screen_px{0.0f};      // x0, y0, x1, y1 in ImGui top-left px
  glm::vec2 display_pos_px{0.0f};      // ImGui draw_data->DisplayPos
  glm::vec2 display_size_px{1.0f};     // ImGui draw_data->DisplaySize
  glm::vec2 fb_scale{1.0f};            // ImGui draw_data->FramebufferScale
  glm::ivec2 fb_size_px{1, 1};         // framebuffer size in physical px
  glm::ivec4 scissor_screen_px{0};     // x0, y0, x1, y1 in ImGui top-left px
  glm::vec2 mask_origin_screen_px{0.0f};
  glm::vec2 mask_world_min_px{0.0f};
  float zoom = 1.0f;
  float step_world_px = 1.0f;
  glm::vec4 wash_color{0.0f};
  glm::vec4 hatch_color{0.0f};
  float hatch_period_world_px = 4.0f;
  float hatch_width_px = 1.0f;
  glm::vec4 halo_color{0.0f, 0.0f, 0.0f, 0.76f};
  glm::vec4 core_color{0.45f, 0.92f, 1.0f, 0.96f};
  float halo_width_px = 3.0f;
  float core_width_px = 1.6f;
  int max_search_radius = 4; // clamped [1, 8]; default 4 preserves Magic Wand/Bucket cost
};

/**
 * Pure OpenGL (ImGui-free) shared pipeline for packed GL_R8 sprite silhouettes.
 * Owns a single compiled silhouette_overlay Shader, unit-quad VAO/VBO, and
 * uniform locations; renders any caller-owned SilhouetteMaskTexture in 1 quad
 * draw call (wash + analytic world-locked 45-deg hatch + halo + core).
 *
 * Safely returns false from ensureInitialized() in headless environments
 * without an OpenGL context.
 */
class SilhouetteOverlayRenderer {
public:
  SilhouetteOverlayRenderer() = default;
  ~SilhouetteOverlayRenderer() = default;

  SilhouetteOverlayRenderer(const SilhouetteOverlayRenderer &) = delete;
  SilhouetteOverlayRenderer &
  operator=(const SilhouetteOverlayRenderer &) = delete;

  void setShaderDirectory(std::filesystem::path shader_directory);

  [[nodiscard]] bool ensureInitialized();
  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

  void draw(const SilhouetteMaskTexture &mask,
            const SilhouetteDrawParams &params) const;

private:
  bool initialized_ = false;
  bool init_attempted_ = false;
  std::filesystem::path shader_directory_;
  std::unique_ptr<Shader> shader_;
  DeferredVAOHandle vao_;
  DeferredVBOHandle vbo_;
  // Cached uniform locations
  int u_quad_ = -1;
  int u_vp_size_ = -1;
  int u_disp_pos_ = -1;
  int u_mask_origin_ = -1;
  int u_cell_px_ = -1;
  int u_step_px_ = -1;
  int u_mask_tex_ = -1;
  int u_mask_size_ = -1;
  int u_zoom_ = -1;
  int u_mask_world_min_ = -1;
  int u_wash_ = -1;
  int u_hatch_ = -1;
  int u_hatch_period_ = -1;
  int u_hatch_width_ = -1;
  int u_halo_ = -1;
  int u_core_ = -1;
  int u_halo_width_ = -1;
  int u_core_width_ = -1;
  int u_search_radius_ = -1;
  int u_max_search_radius_ = -1;
};

} // namespace MapEditor::Rendering
