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
  bool compact = false; // false: 7x7 (224px); true: 5x5 (160px)
};

[[nodiscard]] TeleportDestStatus evaluateTeleportDestination(
    const Domain::ChunkedMap *map,
    const std::optional<Domain::Position> &dest) noexcept;

// FE-3: Renders an interactive 7x7 (224x224 px) or compact 5x5 (160x160 px)
// mini-preview centered on `dest` using cached UI sprites plus native status
// metadata. Clicking any in-bounds preview tile returns that tile's Position
// so callers can recenter `dest` immediately.
[[nodiscard]] std::optional<Domain::Position>
renderTeleportPreview(const std::optional<Domain::Position> &dest,
                      const TeleportPreviewContext &ctx);

// FE-3: Renders the compact floating viewport status banner while teleport
// eyedropper picking is active. Returns true when Cancel or Esc is triggered.
[[nodiscard]] bool renderTeleportPickBanner(bool modal_popup_open);

} // namespace UI::Properties
} // namespace MapEditor
