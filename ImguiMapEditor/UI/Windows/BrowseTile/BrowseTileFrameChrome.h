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

struct StackHeaderState {
  size_t item_count = 0;
  bool can_delete = false;
};

struct StackHeaderResult {
  std::optional<TileFlagToggleRequest> toggle_flag;
  bool delete_requested = false;
};

struct ChromeRenderContext {
  const Domain::ChunkedMap *map = nullptr;
  const Domain::Tile *tile = nullptr;
  Domain::Position tile_pos{};
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  bool has_session = false;
};

struct InspectorHeaderState {
  bool can_open_properties = false;
  const char *cta_label = "Properties";
};

// Stateless Hybrid A1+A3 ("Symetryczna Rama") chrome & splitter renderer for
// BrowseTileWindow: symmetric 30px identity/action headers (zone flags + Delete
// on left, entity icon/name + Properties CTA on right) and EW/NS drag splitters.
namespace FrameChrome {

inline constexpr float kSplitterW = 5.0f;
inline constexpr float kSplitterH = 6.0f;

[[nodiscard]] StackHeaderResult
renderStackHeader(const ChromeRenderContext &ctx, const StackHeaderState &state,
                  float width, float height);

// Returns true when the header Properties/escalation button is clicked.
[[nodiscard]] bool
renderInspectorHeader(const ChromeRenderContext &ctx,
                      const Services::Properties::PropertyTarget &target,
                      const InspectorHeaderState &state, float width,
                      float height);

void renderVerticalSplitter(ImVec2 pos, float height, float total_width,
                            float min_ratio, float max_ratio, float &ratio);

void renderHorizontalSplitter(ImVec2 pos, float width, float total_height,
                              float min_ratio, float max_ratio, float &ratio);

} // namespace FrameChrome
} // namespace UI::BrowseTile
} // namespace MapEditor
