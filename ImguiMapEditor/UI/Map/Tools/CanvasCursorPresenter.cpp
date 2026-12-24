#include "CanvasCursorPresenter.h"

#include "Domain/ItemType.h"
#include "Presentation/Overlays/SelectionOverlay.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Services/ClientDataService.h"
#include "UI/Map/MapViewCamera.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace MapEditor::UI::Tools {

void applyCanvasCursor(ImDrawList *drawList, const glm::vec2 &mousePos,
                       const MapViewCamera &camera,
                       Rendering::SelectionOverlay *selectionOverlay,
                       const std::optional<Core::CanvasCursorSpec> &spec,
                       bool showIconChip,
                       Services::ClientDataService *clientData,
                       Rendering::OverlaySpriteCache *spriteCache,
                       uint16_t previewItemId) {
  if (!spec.has_value()) {
    return;
  }

  switch (spec->kind) {
  case Core::CanvasCursorKind::Hand:
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    break;
  case Core::CanvasCursorKind::Move:
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    break;
  case Core::CanvasCursorKind::NotAllowed:
    ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
    break;
  case Core::CanvasCursorKind::Arrow:
  case Core::CanvasCursorKind::Crosshair:
  case Core::CanvasCursorKind::Bucket:
  case Core::CanvasCursorKind::Lasso:
  default:
    ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
    break;
  }

  if (!drawList) {
    return;
  }

  const bool hasIcon =
      showIconChip && spec->iconGlyph && spec->iconGlyph[0] != '\0';

  if (selectionOverlay && (!spec->badgeText.empty() || hasIcon)) {
    ImTextureID swatchTex = 0;
    if (!spec->badgeText.empty() && previewItemId != 0 && clientData &&
        spriteCache) {
      if (const auto *itemType =
              clientData->getItemTypeByServerId(previewItemId);
          itemType && !itemType->sprite_ids.empty() &&
          itemType->sprite_ids.front() != 0) {
        if (auto *tex =
                spriteCache->tryGetTexture(itemType->sprite_ids.front())) {
          swatchTex = static_cast<ImTextureID>(tex->id());
        }
      }
    }
    selectionOverlay->renderCursorBadge(
        drawList, mousePos, camera, spec->badgeText, spec->badgeAccentArgb,
        hasIcon ? spec->iconGlyph : nullptr, swatchTex);
  }
}

} // namespace MapEditor::UI::Tools
