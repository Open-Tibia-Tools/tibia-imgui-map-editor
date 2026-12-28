#pragma once

#include "Core/CreatureHudLayout.h"
#include "Domain/Position.h"
#include <array>
#include <cstdint>
#include <imgui.h>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Domain {
class Chunk;
class ChunkedMap;
struct Creature;
class ICoordinateTransformer;
class ITileOverrideProvider;
struct Outfit;
class Tile;
} // namespace Domain
namespace Services {
class ClientDataService;
struct ViewSettings;
} // namespace Services
} // namespace MapEditor

namespace MapEditor::Presentation {

/**
 * Renders REDUX-WX / Tibia client-style creature HUD elements on the active
 * floor using a zero-allocation visible-chunk scan and 4-pass batched
 * ImDrawList submission:
 * - Outlined #00BC00 creature name (8-way 1px #000000 outline)
 * - 31x4 black / 29x2 #00BC00 health bar anchored above the creature
 * - Bottom-right monster spawn timer ("90s") for non-NPC creatures
 */
class CreatureHudOverlay {
public:
  struct SpriteDisplacement {
    int x = 0;
    int y = 0;

    constexpr bool operator==(const SpriteDisplacement &) const noexcept =
        default;
  };

  CreatureHudOverlay();

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Domain::ChunkedMap *map,
              const Services::ClientDataService *client_data,
              const Services::ViewSettings &view_settings, int16_t floor,
              const Domain::ITileOverrideProvider *tile_overrides = nullptr);

  // Pure metadata helpers (exposed for unit tests & clean WS1 integration)
  [[nodiscard]] static Domain::Outfit
  resolveDisplayOutfit(const Domain::Creature &creature,
                       const Services::ClientDataService *client_data);

  [[nodiscard]] static SpriteDisplacement
  resolveSpriteDisplacement(const Domain::Outfit &outfit,
                            const Services::ClientDataService *client_data);

  [[nodiscard]] static float
  computeTileElevationPx(const Domain::Tile &tile,
                         const Services::ClientDataService *client_data);

  [[nodiscard]] static bool
  resolveEffectiveIsNpc(const Domain::Creature &creature,
                        const Services::ClientDataService *client_data);

private:
  struct NameEntry {
    const char *text_begin = nullptr;
    const char *text_end = nullptr;
    float text_x = 0.0f;
    float text_y = 0.0f;
    Core::CreatureHud::Rect bar_bg{};
    Core::CreatureHud::Rect bar_fill{};
  };

  struct TimerEntry {
    std::array<char, 16> text_buf{};
    uint8_t text_len = 0;
    float text_x = 0.0f;
    float text_y = 0.0f;
  };

  struct CollectBounds {
    int32_t start_x = 0;
    int32_t end_x = 0;
    int32_t start_y = 0;
    int32_t end_y = 0;
    float vp_left = 0.0f;
    float vp_top = 0.0f;
    float vp_right = 0.0f;
    float vp_bottom = 0.0f;
    int16_t floor = 7;
    float zoom = 1.0f;
    bool show_names = true;
    bool show_timers = true;
  };

  void emitTileCreatures(const Domain::Tile &tile, const Domain::Position &pos,
                         const Domain::ICoordinateTransformer &camera,
                         const Services::ClientDataService *client_data,
                         const CollectBounds &bounds, ImFont *font,
                         float font_size, float font_ascent, float ui_scale);

  void collectVisibleEntries(
      const Domain::ICoordinateTransformer &camera,
      const Services::ClientDataService *client_data,
      const CollectBounds &bounds, ImFont *font, float font_size,
      float font_ascent, float ui_scale,
      const Domain::ITileOverrideProvider *tile_overrides);

  void submitBatchedDrawCalls(ImDrawList *draw_list, ImFont *font,
                              float font_size, float outline_px, float vp_left,
                              float vp_top, float vp_right,
                              float vp_bottom) const;

  // Pre-allocated scratch buffers reused every frame (zero heap allocations)
  std::vector<Domain::Chunk *> chunk_buffer_;
  std::vector<std::pair<int32_t, int32_t>> override_chunks_;
  std::vector<Domain::Position> override_positions_;
  std::vector<NameEntry> visible_names_;
  std::vector<TimerEntry> visible_timers_;
};

} // namespace MapEditor::Presentation
