#pragma once

#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstddef>
#include <cstdint>
#include <imgui.h>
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

namespace UI::BrowseTile {

struct TileFlagToggleRequest {
  Domain::TileFlag flag = Domain::TileFlag::None;
  const char *label = nullptr;
};

enum class StackFooterAction : uint8_t {
  None = 0,
  MoveUp,
  MoveDown,
  Delete,
};

enum class InspectorFooterAction : uint8_t {
  None = 0,
  PickTeleport,
  GoToTeleport,
};

struct ChromeRenderContext {
  const Domain::ChunkedMap *map = nullptr;
  const Domain::Tile *tile = nullptr;
  Domain::Position tile_pos{};
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  bool has_session = false;
};

struct StackFooterState {
  bool can_move_up = false;
  bool can_move_down = false;
  bool can_delete = false;
  bool is_item = false;
  bool is_ground = false;
};

struct InspectorHeaderState {
  bool can_open_properties = false;
  const char *cta_label = "Properties";
};

struct InspectorFooterState {
  bool is_teleport = false;
  bool can_pick_teleport = false;
  std::optional<Domain::Position> teleport_dest;
};

// Stateless Hybrid A1+A3 ("Symetryczna Rama") chrome & splitter renderer for
// BrowseTileWindow: symmetric 30px identity/action headers, symmetric 32px
// footers (coords + House in left footer, Teleport actions/metadata in right
// footer), and EW/NS drag splitters.
namespace FrameChrome {

inline constexpr float kSplitterW = 5.0f;
inline constexpr float kSplitterH = 6.0f;

[[nodiscard]] std::optional<TileFlagToggleRequest>
renderStackHeader(const ChromeRenderContext &ctx, size_t item_count,
                  float width, float height);

[[nodiscard]] StackFooterAction
renderStackFooter(const ChromeRenderContext &ctx, const StackFooterState &state,
                  float width, float height);

// Returns true when the header Properties/escalation button is clicked.
[[nodiscard]] bool
renderInspectorHeader(const ChromeRenderContext &ctx,
                      const Services::Properties::PropertyTarget &target,
                      const InspectorHeaderState &state, float width,
                      float height);

[[nodiscard]] InspectorFooterAction
renderInspectorFooter(const ChromeRenderContext &ctx,
                      const Services::Properties::PropertyTarget &target,
                      const InspectorFooterState &state, float width,
                      float height);

void renderVerticalSplitter(ImVec2 pos, float height, float total_width,
                            float min_ratio, float max_ratio, float &ratio);

void renderHorizontalSplitter(ImVec2 pos, float width, float total_height,
                              float min_ratio, float max_ratio, float &ratio);

} // namespace FrameChrome
} // namespace UI::BrowseTile
} // namespace MapEditor
