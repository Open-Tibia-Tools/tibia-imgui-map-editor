#pragma once

#include <cstddef>
#include <imgui.h>
#include <type_traits>

namespace MapEditor::UI::Utils {

/**
 * Type- and size-checked wrapper around ImGui::AcceptDragDropPayload.
 * Returns nullptr if no payload is accepted, payload->Data is null, or
 * payload->DataSize != sizeof(T). Optionally reports payload->IsDelivery().
 */
template <typename T>
  requires std::is_trivially_copyable_v<T>
[[nodiscard]] const T *acceptTypedPayload(
    const char *type, ImGuiDragDropFlags flags = 0,
    bool *out_is_delivery = nullptr) noexcept {
  const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(type, flags);
  if (!payload || !payload->Data || payload->DataSize < 0 ||
      static_cast<size_t>(payload->DataSize) != sizeof(T)) {
    if (out_is_delivery) {
      *out_is_delivery = false;
    }
    return nullptr;
  }
  if (out_is_delivery) {
    *out_is_delivery = payload->IsDelivery();
  }
  return static_cast<const T *>(payload->Data);
}

/**
 * Type- and size-checked wrapper around ImGui::GetDragDropPayload.
 */
template <typename T>
  requires std::is_trivially_copyable_v<T>
[[nodiscard]] const T *getActiveTypedPayload(const char *type) noexcept {
  const ImGuiPayload *payload = ImGui::GetDragDropPayload();
  if (!payload || !payload->IsDataType(type) || !payload->Data ||
      payload->DataSize < 0 ||
      static_cast<size_t>(payload->DataSize) != sizeof(T)) {
    return nullptr;
  }
  return static_cast<const T *>(payload->Data);
}

} // namespace MapEditor::UI::Utils
