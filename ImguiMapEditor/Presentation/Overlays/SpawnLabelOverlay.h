#pragma once
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Services/ViewSettings.h"
#include <glm/glm.hpp>
#include <imgui.h>

namespace MapEditor {
namespace Rendering {

class ISelectionDataProvider;

/**
 * Renders spawn selection highlights, spawn radius borders, and creature-count
 * badges on the map overlay. Creature names, health bars, and spawn timers are
 * handled by Presentation::CreatureHudOverlay.
 */
class SpawnLabelOverlay {
public:
  SpawnLabelOverlay() = default;

  /**
   * Optimized rendering using pre-collected spawn overlay entries.
   * Uses spawn_radii from collector for proper border rendering.
   */
  void renderFromCollector(ImDrawList *draw_list,
                           const OverlayCollector *collector,
                           Domain::ChunkedMap *map,
                           const Services::ViewSettings &settings,
                           bool show_spawns, const glm::vec2 &camera_pos,
                           const glm::vec2 &viewport_pos,
                           const glm::vec2 &viewport_size, int floor,
                           float zoom);

  /**
   * Set LOD mode to enable/disable simplified rendering.
   */
  void setLODMode(bool enabled) { is_lod_active_ = enabled; }

  void setSelectionProvider(const ISelectionDataProvider *provider) {
    selection_provider_ = provider;
  }

  /**
   * Controls whether the legacy Classic yellow spawn selection rectangle is
   * rendered. Disabled in Modern mode where CommittedSelectionOverlay owns
   * selected spawn highlights.
   */
  void setClassicSelectionShade(bool enabled) noexcept {
    classic_selection_shade_ = enabled;
  }
  [[nodiscard]] bool isClassicSelectionShadeEnabled() const noexcept {
    return classic_selection_shade_;
  }

private:
  bool is_lod_active_ = false;
  bool classic_selection_shade_ = true;
  const ISelectionDataProvider *selection_provider_ = nullptr;

  /**
   * Render solid border around spawn radius area.
   */
  void renderRadiusBorder(ImDrawList *draw_list,
                          const Domain::Position &spawn_pos, int radius,
                          const glm::vec2 &camera_pos,
                          const glm::vec2 &viewport_pos,
                          const glm::vec2 &viewport_size, float zoom,
                          int creature_count = 0, bool is_npc = false,
                          bool inset_for_dual = false);

  static constexpr float TILE_SIZE = Config::Rendering::TILE_SIZE;
};

} // namespace Rendering
} // namespace MapEditor
