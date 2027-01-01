#pragma once

#include "Core/CanvasToolTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>

struct ImDrawList;

namespace MapEditor::Rendering {
class OverlaySpriteCache;
}

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::UI {
class IMapOverlayHost;
class MapViewCamera;
} // namespace MapEditor::UI

namespace MapEditor::UI::Tools {

void applyCanvasCursor(ImDrawList *drawList, const glm::vec2 &mousePos,
                       const MapViewCamera &camera,
                       IMapOverlayHost *overlayHost,
                       const std::optional<Core::CanvasCursorSpec> &spec,
                       bool showIconChip,
                       const Services::ClientDataService *clientData = nullptr,
                       Rendering::OverlaySpriteCache *spriteCache = nullptr,
                       uint16_t previewItemId = 0);

} // namespace MapEditor::UI::Tools
