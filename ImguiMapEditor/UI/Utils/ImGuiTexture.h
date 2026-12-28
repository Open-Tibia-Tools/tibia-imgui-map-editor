#pragma once

#include "Core/TextureHandle.h"
#include <cstdint>
#include <imgui.h>

namespace MapEditor::UI {

[[nodiscard]] constexpr ImTextureID
toImTextureId(Core::TextureHandle handle) noexcept {
  return static_cast<ImTextureID>(handle.raw);
}

[[nodiscard]] constexpr ImTextureID toImTextureId(uint64_t raw) noexcept {
  return static_cast<ImTextureID>(raw);
}

[[nodiscard]] inline ImTextureID toImTextureId(const void *ptr) noexcept {
  return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(ptr));
}

struct SamplerCallbacks {
  ImDrawCallback set_nearest = nullptr;
  ImDrawCallback set_linear = nullptr;
  ImDrawCallback reset_render_state = nullptr;
};

namespace detail {
[[nodiscard]] inline SamplerCallbacks &samplerCallbacksStorage() noexcept {
  static SamplerCallbacks callbacks{};
  return callbacks;
}
} // namespace detail

inline void SetSamplerCallbacks(const SamplerCallbacks &callbacks) noexcept {
  detail::samplerCallbacksStorage() = callbacks;
}

[[nodiscard]] inline const SamplerCallbacks &GetSamplerCallbacks() noexcept {
  return detail::samplerCallbacksStorage();
}

inline void DrawCallback_SetSamplerNearest(const ImDrawList *parent_list,
                                           const ImDrawCmd *cmd) {
  if (const auto cb = detail::samplerCallbacksStorage().set_nearest) {
    cb(parent_list, cmd);
  }
}

inline void DrawCallback_SetSamplerLinear(const ImDrawList *parent_list,
                                          const ImDrawCmd *cmd) {
  if (const auto cb = detail::samplerCallbacksStorage().set_linear) {
    cb(parent_list, cmd);
  }
}

inline void DrawCallback_ResetRenderState(const ImDrawList *parent_list,
                                          const ImDrawCmd *cmd) {
  if (const auto cb = detail::samplerCallbacksStorage().reset_render_state) {
    cb(parent_list, cmd);
  }
}

inline void addImageNearest(ImDrawList *dl, Core::TextureHandle handle,
                            const ImVec2 &p_min, const ImVec2 &p_max,
                            const ImVec2 &uv_min = ImVec2(0.0f, 0.0f),
                            const ImVec2 &uv_max = ImVec2(1.0f, 1.0f),
                            ImU32 col = IM_COL32_WHITE) {
  if (!dl || !handle.isValid()) {
    return;
  }
  const auto &cbs = detail::samplerCallbacksStorage();
  if (cbs.set_nearest != nullptr) {
    dl->AddCallback(DrawCallback_SetSamplerNearest, nullptr);
  }
  dl->AddImage(toImTextureId(handle), p_min, p_max, uv_min, uv_max, col);
  if (cbs.set_nearest != nullptr) {
    dl->AddCallback(cbs.reset_render_state ? DrawCallback_ResetRenderState
                                           : ImDrawCallback_ResetRenderState,
                    nullptr);
  }
}

inline void imageNearest(Core::TextureHandle handle, const ImVec2 &size,
                         const ImVec2 &uv0 = ImVec2(0.0f, 0.0f),
                         const ImVec2 &uv1 = ImVec2(1.0f, 1.0f)) {
  if (!handle.isValid()) {
    return;
  }
  const auto &cbs = detail::samplerCallbacksStorage();
  ImDrawList *dl =
      (cbs.set_nearest != nullptr) ? ImGui::GetWindowDrawList() : nullptr;
  if (dl != nullptr) {
    dl->AddCallback(DrawCallback_SetSamplerNearest, nullptr);
  }
  ImGui::Image(toImTextureId(handle), size, uv0, uv1);
  if (dl != nullptr) {
    dl->AddCallback(cbs.reset_render_state ? DrawCallback_ResetRenderState
                                           : ImDrawCallback_ResetRenderState,
                    nullptr);
  }
}

} // namespace MapEditor::UI
