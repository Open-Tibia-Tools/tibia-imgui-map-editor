#pragma once

#include "Domain/Position.h"
#include "Rendering/Core/Texture.h"
#include <cstdint>
#include <optional>
#include <vector>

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

enum class TeleportPreviewTab : uint8_t {
  Game = 0,
  Minimap = 1,
};

/**
 * Per-window cached state for TeleportPreviewWidget's Game/Minimap tabs.
 * Owns a single RAII OpenGL texture updated only when (map, dest, revision,
 * zoom) changes, with automatic headless-safe fallback when GL is unavailable.
 */
struct TeleportPreviewState {
  TeleportPreviewTab active_tab = TeleportPreviewTab::Game;
  std::optional<TeleportPreviewTab> requested_tab;
  int minimap_zoom_step = 1; // 0 = 240x176, 1 = 120x88 (default), 2 = 60x44

  const Domain::ChunkedMap *cached_map = nullptr;
  const Services::ClientDataService *cached_client_data = nullptr;
  uint32_t cached_map_revision = 0;
  std::optional<Domain::Position> cached_dest;
  int cached_span_w = 0;
  int cached_span_h = 0;
  bool cache_valid = false;

  std::vector<uint8_t> rgba_pixels;
  Rendering::Texture minimap_texture;

  void reset() noexcept {
    active_tab = TeleportPreviewTab::Game;
    requested_tab = TeleportPreviewTab::Game;
    minimap_zoom_step = 1;
    cache_valid = false;
  }

  void selectTab(TeleportPreviewTab tab) noexcept {
    active_tab = tab;
    requested_tab = tab;
  }

  void invalidateCache() noexcept { cache_valid = false; }
};

struct TeleportPreviewContext {
  const Domain::ChunkedMap *map = nullptr;
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  TeleportPreviewState *state = nullptr;
  bool picking_active = false;
  bool compact = false; // false: 15x11 + Game/Minimap tabs; true: 5x5 Game only
};

struct TeleportActionButtonsResult {
  bool pick_on_map = false;
  bool go_to_destination = false;
};

[[nodiscard]] TeleportDestStatus evaluateTeleportDestination(
    const Domain::ChunkedMap *map,
    const std::optional<Domain::Position> &dest) noexcept;

// Renders the interactive 15x11 Game/Minimap tabbed preview (or compact 5x5
// Game preview in BrowseTileWindow) centered on `dest`. Clicking any in-bounds
// tile returns that tile's Position so callers can recenter `dest` immediately.
[[nodiscard]] std::optional<Domain::Position>
renderTeleportPreview(const std::optional<Domain::Position> &dest,
                      const TeleportPreviewContext &ctx);

// Renders the 2 dedicated full-width action buttons directly below the 15x11
// Teleport preview: [Pick from map] and [Go to destination].
[[nodiscard]] TeleportActionButtonsResult
renderTeleportActionButtons(bool picking_active, bool can_go_to,
                            const char *go_to_disabled_tooltip);

// Renders the compact floating viewport status banner while teleport map
// picking is active. Returns true when Cancel or Esc is triggered.
[[nodiscard]] bool renderTeleportPickBanner(bool modal_popup_open);

} // namespace UI::Properties
} // namespace MapEditor
