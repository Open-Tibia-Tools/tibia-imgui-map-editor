#pragma once

#include "Core/CreatureHudLayout.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Position.h"
#include <cstdint>
#include <functional>
#include <imgui.h>
#include <vector>

namespace MapEditor {

namespace Domain {
class Chunk;
class ChunkedMap;
} // namespace Domain

namespace Rendering {
struct FramebufferCrop;
} // namespace Rendering

namespace Services {
class ClientDataService;
struct ViewSettings;
} // namespace Services

namespace UI {

/**
 * Renders all ImGui HUD overlays inside the In-Game Preview viewport:
 * 1. Visible map creatures (monsters & NPCs) on the preview's current floor:
 *    Tibia / REDUX-WX style bold outlined #00BC00 name + 31x4 / 29x2 health bar
 *    with NO spawn timers, using zero-allocation chunk scanning and 4-pass
 *    batched ImDrawList submission.
 * 2. Local explorer player nameplate and HP / Mana bars on top.
 */
class IngamePreviewHud {
public:
  using TileCoveredFn = std::function<bool(const Domain::Position &)>;

  struct ViewportRect {
    float min_x = 0.0f;
    float min_y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
  };

  IngamePreviewHud();

  void renderMapCreatures(
      ImDrawList *draw_list, const Domain::ChunkedMap &map,
      const Services::ClientDataService *client_data,
      const Services::ViewSettings &view_settings,
      const Domain::Position &cam_pos, const Rendering::FramebufferCrop &crop,
      const ViewportRect &viewport,
      const TileCoveredFn &is_tile_covered = {});

  void renderLocalPlayer(
      ImDrawList *draw_list, const Domain::PreviewPlayerState &player,
      const Services::ClientDataService *client_data,
      const Rendering::FramebufferCrop &crop, const ViewportRect &viewport,
      const TileCoveredFn &is_tile_covered = {}) const;

private:
  struct NameEntry {
    const char *text_begin = nullptr;
    const char *text_end = nullptr;
    float text_x = 0.0f;
    float text_y = 0.0f;
    Core::CreatureHud::Rect bar_bg{};
    Core::CreatureHud::Rect bar_fill{};
    ImU32 fill_color = 0;
  };

  struct CollectParams {
    int32_t start_x = 0;
    int32_t end_x = 0;
    int32_t start_y = 0;
    int32_t end_y = 0;
    Domain::Position cam_pos{};
    float scale_x = 1.0f;
    float scale_y = 1.0f;
    float src_x_px = 0.0f;
    float src_y_px = 0.0f;
    int virtual_center_x = 8;
    int virtual_center_y = 6;
    ViewportRect viewport{};
  };

  void collectVisibleCreatures(const Services::ClientDataService *client_data,
                               const TileCoveredFn &is_tile_covered,
                               const CollectParams &params, ImFont *font,
                               float font_size, float font_ascent,
                               float ui_scale);

  void submitBatchedCreatures(ImDrawList *draw_list, ImFont *font,
                              float font_size, float outline_px,
                              const ViewportRect &viewport) const;

  // Pre-allocated scratch buffers reused every frame (zero heap allocations).
  std::vector<Domain::Chunk *> chunk_buffer_;
  std::vector<NameEntry> visible_creatures_;
};

} // namespace UI
} // namespace MapEditor
