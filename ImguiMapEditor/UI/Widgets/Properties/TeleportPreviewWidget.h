#pragma once

#include "Domain/Position.h"
#include <cstdint>
#include <optional>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI::Properties {

enum class TeleportDestStatus : uint8_t {
  Unset = 0,
  OutOfBounds,
  VoidTile,
  Blocking,
  Walkable,
};

struct TeleportPreviewContext {
  const Domain::ChunkedMap *map = nullptr;
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  bool picking_active = false;
};

[[nodiscard]] TeleportDestStatus evaluateTeleportDestination(
    const Domain::ChunkedMap *map,
    const std::optional<Domain::Position> &dest) noexcept;

// FE-3: Renders a crisp 96x96 px (3x3 tiles @ 32px) mini-preview centered on
// `dest` using cached UI sprites plus a live walkability status pill.
void renderTeleportPreview(const std::optional<Domain::Position> &dest,
                           const TeleportPreviewContext &ctx);

// FE-3: Renders the compact floating viewport status banner while teleport
// eyedropper picking is active. Returns true when Cancel or Esc is triggered.
[[nodiscard]] bool renderTeleportPickBanner(bool modal_popup_open);

} // namespace UI::Properties
} // namespace MapEditor
