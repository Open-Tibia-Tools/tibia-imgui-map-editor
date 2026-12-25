#pragma once
#include "Core/Config.h"
#include "Rendering/Core/GLHandle.h"
#include "Rendering/Core/Shader.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct ImDrawList;

namespace MapEditor::Presentation {

/**
 * Per-bubble instance data for instanced rendering.
 * Contains position, size, colors, and shape parameters.
 */
struct BubbleInstance {
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
  float bg_r = 0.0f;
  float bg_g = 0.0f;
  float bg_b = 0.0f;
  float bg_a = 0.0f;
  float border_r = 0.0f;
  float border_g = 0.0f;
  float border_b = 0.0f;
  float border_a = 0.0f;
  float rounding = 0.0f;
};

/**
 * Pending bubble text placement referencing a contiguous slice in text_arena_.
 * Bubble shapes are rendered via OpenGL instancing, text via ImDrawList.
 */
struct PendingBubble {
  uint32_t text_offset = 0;
  uint32_t text_length = 0;
  float text_x = 0.0f;
  float text_y = 0.0f;
  float max_text_width = 0.0f;
};

/**
 * High-performance batched tooltip bubble renderer using OpenGL instancing.
 *
 * HYBRID APPROACH:
 * - Bubble backgrounds: OpenGL instanced quads with SDF shader
 * - Text: ImDrawList (text rendering leverages ImGui font atlas)
 *
 * Usage:
 *   renderer.begin(projection, scale);
 *   for each tooltip:
 *       renderer.addBubble(x, y, tile_size, text, is_waypoint);
 *   renderer.endBubbles();  // Issues OpenGL draw call for all bubbles
 *   renderer.renderText(draw_list);  // Renders text via ImGui
 */
class TooltipBubbleRenderer {
public:
  static constexpr size_t MAX_BUBBLES = Config::Tooltip::MAX_BUBBLES;

  TooltipBubbleRenderer();
  ~TooltipBubbleRenderer();

  // Non-copyable
  TooltipBubbleRenderer(const TooltipBubbleRenderer &) = delete;
  TooltipBubbleRenderer &operator=(const TooltipBubbleRenderer &) = delete;

  /**
   * Initialize GPU resources (shader, VAO, VBOs) from an explicit shader
   * directory. Must be called once before use.
   * @param shader_directory Directory containing tooltip_bubble.{vert,frag}
   * @return true if successful
   */
  [[nodiscard]] bool initialize(const std::filesystem::path &shader_directory);

  /**
   * Begin a new batch of bubbles.
   * @param projection Orthographic projection matrix
   * @param scale Current font scale for text sizing
   */
  void begin(const glm::mat4 &projection, float scale);

  /**
   * Add a bubble to the batch.
   * @param screen_x, screen_y Top-left position of the tile in screen coords
   * @param tile_size Size of the tile in pixels (TILE_SIZE * zoom)
   * @param text Text content to display (copied into reused text_arena_)
   * @param is_waypoint If true, uses green color scheme
   */
  void addBubble(float screen_x, float screen_y, float tile_size,
                 std::string_view text, bool is_waypoint);

  /**
   * Render all bubble backgrounds via OpenGL.
   * Call this before renderText(). Sets explicit 2D overlay GL state without
   * synchronous glIsEnabled/glGetIntegerv queries; callers inside an
   * ImDrawList callback should emit ImDrawCallback_ResetRenderState afterward.
   */
  void endBubbles();

  /**
   * Render text for all bubbles via ImDrawList.
   * Call this after endBubbles().
   */
  void renderText(ImDrawList *draw_list) const;

  /**
   * Check if renderer is initialized and ready.
   */
  [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }

  /**
   * Get number of bubbles queued in the current/last batch.
   */
  [[nodiscard]] size_t getBubbleCount() const noexcept {
    return pending_bubbles_.size();
  }

private:
  std::unique_ptr<Rendering::Shader> shader_;

  // OpenGL resources (RAII managed)
  Rendering::DeferredVAOHandle vao_;
  Rendering::DeferredVBOHandle quad_vbo_;     // Unit quad vertices (static)
  Rendering::DeferredVBOHandle instance_vbo_; // Instance data (dynamic)
  int u_mvp_ = -1;

  std::vector<PendingBubble> pending_bubbles_;
  std::vector<BubbleInstance> instances_;
  std::string text_arena_;

  glm::mat4 projection_{1.0f};
  float current_scale_ = 1.0f;
  bool initialized_ = false;
  bool in_batch_ = false;
};

} // namespace MapEditor::Presentation
