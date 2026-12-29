#pragma once
#include "Core/Config.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Rendering/Overlays/OverlayCollector.h"
#include "Services/ViewSettings.h"
#include <imgui.h>

namespace MapEditor {
namespace Rendering {

/**
 * Renders spawn radius borders and creature-count badges on the map overlay.
 * Creature names, health bars, and spawn timers are handled by
 * Presentation::CreatureHudOverlay; Classic spawn selection highlights are
 * rendered by SelectionOverlay and Modern ones by CommittedSelectionOverlay.
 */
class SpawnLabelOverlay {
public:
  SpawnLabelOverlay() = default;

  /**
   * Optimized rendering using pre-collected spawn overlay entries.
   * Uses spawn_radii from collector for proper border rendering.
   */
  void renderFromCollector(ImDrawList *draw_list,
                           const Domain::ICoordinateTransformer &camera,
                           const OverlayCollector *collector,
                           const Services::ViewSettings &settings,
                           bool show_spawns);

  /**
   * Set LOD mode to enable/disable simplified rendering.
   */
  void setLODMode(bool enabled) noexcept { is_lod_active_ = enabled; }

private:
  bool is_lod_active_ = false;

  /**
   * Render solid border around spawn radius area.
   */
  void renderRadiusBorder(ImDrawList *draw_list,
                          const Domain::ICoordinateTransformer &camera,
                          const Domain::Position &spawn_pos, int radius,
                          int creature_count = 0, bool is_npc = false,
                          bool inset_for_dual = false);

  static constexpr float TILE_SIZE = Config::Rendering::TILE_SIZE;
};

} // namespace Rendering
} // namespace MapEditor
