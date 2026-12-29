#pragma once

#include "Core/SlotStyle.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <imgui.h>
#include <type_traits>

namespace MapEditor::UI {

struct SamplerCallbacks {
  ImDrawCallback set_nearest = nullptr;
  ImDrawCallback reset_render_state = nullptr;
};

/**
 * Single typed, magic-and-version-tagged root context attached to
 * ImGui::GetIO().UserData. Owned as a value member by Application (and
 * ScopedHeadlessImGui in tests) so per-ImGuiContext UI state propagates
 * without singletons or static globals.
 */
struct ImGuiContextData {
  static constexpr uint64_t kMagic = 0x544D455549435458ULL; // "TMEUICTX"
  static constexpr uint32_t kVersion = 1u;
  static constexpr float kDefaultTypographyBaseSize = 15.0f;

  uint64_t magic = kMagic;
  uint32_t version = kVersion;
  Core::SlotStyle slot_style = Core::SlotStyle::Rounded;
  float typography_base_size = kDefaultTypographyBaseSize;
  ImFont *typography_bold_font = nullptr;
  SamplerCallbacks sampler_callbacks{};
};

static_assert(std::is_standard_layout_v<ImGuiContextData>,
              "ImGuiContextData must remain standard-layout for tag checks");
static_assert(offsetof(ImGuiContextData, magic) == 0u,
              "ImGuiContextData::magic must reside at offset 0");

namespace detail {

[[nodiscard]] inline bool
hasValidImGuiContextDataTag(const void *raw) noexcept {
  if (raw == nullptr) {
    return false;
  }
  const auto *bytes = static_cast<const std::byte *>(raw);
  uint64_t magic = 0u;
  std::memcpy(&magic, bytes, sizeof(magic));
  if (magic != ImGuiContextData::kMagic) {
    return false;
  }
  uint32_t version = 0u;
  std::memcpy(&version, bytes + offsetof(ImGuiContextData, version),
              sizeof(version));
  return version == ImGuiContextData::kVersion;
}

} // namespace detail

[[nodiscard]] inline ImGuiContextData *tryGetImGuiContextData() noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return nullptr;
  }
  void *raw = ImGui::GetIO().UserData;
  if (!detail::hasValidImGuiContextDataTag(raw)) {
    return nullptr;
  }
  return static_cast<ImGuiContextData *>(raw);
}

inline bool attachImGuiContextData(ImGuiContextData *data) noexcept {
  if (ImGui::GetCurrentContext() == nullptr || data == nullptr) {
    return false;
  }
  ImGuiIO &io = ImGui::GetIO();
  if (io.UserData != nullptr && io.UserData != data &&
      !detail::hasValidImGuiContextDataTag(io.UserData)) {
    // Guard against overwriting a foreign ImGuiIO::UserData owner.
    return false;
  }
  data->magic = ImGuiContextData::kMagic;
  data->version = ImGuiContextData::kVersion;
  io.UserData = data;
  return true;
}

inline bool detachImGuiContextData(ImGuiContextData *data = nullptr) noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return false;
  }
  ImGuiIO &io = ImGui::GetIO();
  if (data != nullptr) {
    if (io.UserData == data) {
      io.UserData = nullptr;
      return true;
    }
    return false;
  }
  if (detail::hasValidImGuiContextDataTag(io.UserData)) {
    io.UserData = nullptr;
    return true;
  }
  return false;
}

} // namespace MapEditor::UI
