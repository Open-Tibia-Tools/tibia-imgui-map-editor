#include "Presentation/Overlays/TooltipBubbleRenderer.h"
#include "Core/Config.h"
#include "Rendering/Core/GLOffset.h"
#include "Rendering/Resources/ShaderLoader.h"
#include <array>
#include <cstddef>
#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <limits>
#include <spdlog/spdlog.h>
#include <type_traits>

namespace MapEditor::Presentation {

namespace {

static_assert(std::is_standard_layout_v<BubbleInstance>,
              "BubbleInstance must be standard-layout for offsetof");
static_assert(sizeof(BubbleInstance) == 13u * sizeof(float),
              "BubbleInstance must remain tightly packed (13 floats)");

constexpr GLsizeiptr kInstanceBufferBytes = static_cast<GLsizeiptr>(
    TooltipBubbleRenderer::MAX_BUBBLES * sizeof(BubbleInstance));

constexpr size_t kInitialArenaReserveBytes =
    TooltipBubbleRenderer::MAX_BUBBLES * 32u;

} // namespace

TooltipBubbleRenderer::TooltipBubbleRenderer() {
  pending_bubbles_.reserve(MAX_BUBBLES);
  instances_.reserve(MAX_BUBBLES);
  text_arena_.reserve(kInitialArenaReserveBytes);
}

TooltipBubbleRenderer::~TooltipBubbleRenderer() = default;

bool TooltipBubbleRenderer::initialize(
    const std::filesystem::path &shader_directory) {
  if (initialized_) {
    return true;
  }

  shader_ = Rendering::ShaderLoader::load("tooltip_bubble", shader_directory);
  if (!shader_ || !shader_->isValid()) {
    spdlog::error("TooltipBubbleRenderer: Failed to load shader: {}",
                  shader_ ? shader_->getError() : "file not found");
    shader_.reset();
    return false;
  }

  vao_.create();
  quad_vbo_.create();
  instance_vbo_.create();
  if (!vao_.isValid() || !quad_vbo_.isValid() || !instance_vbo_.isValid()) {
    spdlog::error("TooltipBubbleRenderer: Failed to create OpenGL buffers");
    shader_.reset();
    return false;
  }

  glBindVertexArray(vao_.get());

  // Unit quad vertices (position only)
  static constexpr std::array<float, 12> kQuadVertices = {
      0.0f, 0.0f, // top-left
      1.0f, 0.0f, // top-right
      1.0f, 1.0f, // bottom-right
      0.0f, 0.0f, // top-left
      1.0f, 1.0f, // bottom-right
      0.0f, 1.0f  // bottom-left
  };

  // Upload quad geometry (static)
  glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_.get());
  glBufferData(GL_ARRAY_BUFFER,
               static_cast<GLsizeiptr>(kQuadVertices.size() * sizeof(float)),
               kQuadVertices.data(), GL_STATIC_DRAW);

  // Location 0: position (vec2)
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE,
                        static_cast<GLsizei>(2u * sizeof(float)),
                        Rendering::glByteOffset(0));
  glEnableVertexAttribArray(0);

  // Allocate instance buffer
  glBindBuffer(GL_ARRAY_BUFFER, instance_vbo_.get());
  glBufferData(GL_ARRAY_BUFFER, kInstanceBufferBytes, nullptr, GL_DYNAMIC_DRAW);

  constexpr auto kStride = static_cast<GLsizei>(sizeof(BubbleInstance));

  // Location 1: rect (vec4) - x, y, w, h
  glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, kStride,
                        Rendering::glByteOffset(offsetof(BubbleInstance, x)));
  glEnableVertexAttribArray(1);
  glVertexAttribDivisor(1, 1);

  // Location 2: background color (vec4)
  glVertexAttribPointer(
      2, 4, GL_FLOAT, GL_FALSE, kStride,
      Rendering::glByteOffset(offsetof(BubbleInstance, bg_r)));
  glEnableVertexAttribArray(2);
  glVertexAttribDivisor(2, 1);

  // Location 3: border color (vec4)
  glVertexAttribPointer(
      3, 4, GL_FLOAT, GL_FALSE, kStride,
      Rendering::glByteOffset(offsetof(BubbleInstance, border_r)));
  glEnableVertexAttribArray(3);
  glVertexAttribDivisor(3, 1);

  // Location 4: rounding (float)
  glVertexAttribPointer(
      4, 1, GL_FLOAT, GL_FALSE, kStride,
      Rendering::glByteOffset(offsetof(BubbleInstance, rounding)));
  glEnableVertexAttribArray(4);
  glVertexAttribDivisor(4, 1);

  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  u_mvp_ = glGetUniformLocation(shader_->id(), "uMVP");
  initialized_ = true;
  spdlog::info("TooltipBubbleRenderer initialized");
  return true;
}

void TooltipBubbleRenderer::begin(const glm::mat4 &projection, float scale) {
  projection_ = projection;
  current_scale_ = scale;
  pending_bubbles_.clear();
  instances_.clear();
  text_arena_.clear();
  in_batch_ = true;
}

void TooltipBubbleRenderer::addBubble(float screen_x, float screen_y,
                                      float tile_size, std::string_view text,
                                      bool is_waypoint) {
  if (!in_batch_ || pending_bubbles_.size() >= MAX_BUBBLES) {
    return;
  }

  constexpr size_t kMaxArenaBytes = std::numeric_limits<uint32_t>::max();
  if (text.size() > kMaxArenaBytes ||
      text_arena_.size() > kMaxArenaBytes - text.size()) {
    return;
  }

  const float scale = current_scale_;
  const float max_text_width = Config::Tooltip::MAX_WIDTH_BASE * scale;

  const char *text_begin = text.empty() ? "" : text.data();
  const char *text_end = text_begin + text.size();
  const ImVec2 text_size =
      ImGui::CalcTextSize(text_begin, text_end, false, max_text_width);

  const ImVec2 padding(4.0f * scale, 2.0f * scale);
  const float bubble_width = text_size.x + padding.x * 2.0f;
  const float bubble_height = text_size.y + padding.y * 2.0f;

  const float pointer_size = 5.0f * scale;
  const float center_x = screen_x + tile_size * 0.5f;
  const float bubble_left = center_x - bubble_width * 0.5f;
  const float bubble_bottom = screen_y - pointer_size;
  const float bubble_top = bubble_bottom - bubble_height;

  BubbleInstance inst{};
  inst.x = bubble_left;
  inst.y = bubble_top;
  inst.w = bubble_width;
  inst.h = bubble_height;

  if (is_waypoint) {
    // Green for waypoints
    inst.bg_r = 0.0f;
    inst.bg_g = 0.78f;
    inst.bg_b = 0.0f;
    inst.bg_a = 0.86f;
    inst.border_r = 0.0f;
    inst.border_g = 0.0f;
    inst.border_b = 0.0f;
    inst.border_a = 0.78f;
  } else {
    // Parchment yellow for regular tooltips
    inst.bg_r = 0.93f;
    inst.bg_g = 0.91f;
    inst.bg_b = 0.67f;
    inst.bg_a = 0.86f;
    inst.border_r = 0.0f;
    inst.border_g = 0.0f;
    inst.border_b = 0.0f;
    inst.border_a = 0.78f;
  }

  inst.rounding = 2.0f * scale;

  const auto text_offset = static_cast<uint32_t>(text_arena_.size());
  const auto text_length = static_cast<uint32_t>(text.size());
  text_arena_.append(text);

  pending_bubbles_.push_back(PendingBubble{
      .text_offset = text_offset,
      .text_length = text_length,
      .text_x = bubble_left + padding.x,
      .text_y = bubble_top + padding.y,
      .max_text_width = max_text_width,
  });
  instances_.push_back(inst);
}

void TooltipBubbleRenderer::endBubbles() {
  if (!in_batch_) {
    return;
  }
  in_batch_ = false;

  if (!initialized_ || !shader_ || instances_.empty()) {
    return;
  }

  // Orphan the dynamic VBO before uploading to prevent implicit GPU pipeline
  // sync stalls when the previous frame is still reading from the buffer.
  const auto upload_bytes =
      static_cast<GLsizeiptr>(instances_.size() * sizeof(BubbleInstance));
  glBindBuffer(GL_ARRAY_BUFFER, instance_vbo_.get());
  glBufferData(GL_ARRAY_BUFFER, kInstanceBufferBytes, nullptr, GL_DYNAMIC_DRAW);
  glBufferSubData(GL_ARRAY_BUFFER, 0, upload_bytes, instances_.data());

  // Apply explicit 2D overlay state without synchronous glIsEnabled /
  // glGetIntegerv queries. Callers inside an ImDrawList callback follow with
  // ImDrawCallback_ResetRenderState; FBO callers expect scissor/depth/cull off
  // and Porter-Duff source-over blending.
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                      GL_ONE_MINUS_SRC_ALPHA);

  shader_->use();
  if (u_mvp_ >= 0) {
    glUniformMatrix4fv(u_mvp_, 1, GL_FALSE, glm::value_ptr(projection_));
  }

  glBindVertexArray(vao_.get());
  glDrawArraysInstanced(GL_TRIANGLES, 0, 6,
                        static_cast<GLsizei>(instances_.size()));
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  shader_->unbind();
}

void TooltipBubbleRenderer::renderText(ImDrawList *draw_list) const {
  if (!draw_list) {
    return;
  }

  const ImU32 text_color = IM_COL32(0, 0, 0, 255);
  const char *arena_data = text_arena_.data();

  for (const auto &bubble : pending_bubbles_) {
    if (bubble.text_length == 0u) {
      continue;
    }
    const char *text_begin = arena_data + bubble.text_offset;
    const char *text_end = text_begin + bubble.text_length;
    draw_list->AddText(nullptr, 0.0f, ImVec2(bubble.text_x, bubble.text_y),
                       text_color, text_begin, text_end, bubble.max_text_width);
  }
}

} // namespace MapEditor::Presentation
