#pragma once
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Domain/SelectionSettings.h"
#include <glm/vec2.hpp>
#include <span>

namespace MapEditor {

namespace Services {
class ClientDataService;
struct ViewSettings;
} // namespace Services

namespace AppLogic {
class EditorSession;
}

namespace Application {
namespace Selection {

/**
 * Handles the business logic for Lasso Selection.
 * Projects tiles per-floor with exact parallax, tests full tile-polygon
 * overlap (center, 4 corners, vertices inside tile, edge intersections),
 * respects floor scope & ViewSettings toggles, and emits a
 * single SelectionService::BatchScope notification.
 */
class LassoSelectionProcessor {
public:
  enum class SelectionMode {
    Replace, // Clear existing and select new
    Add,     // Add new to existing (Union)
    Subtract // Remove new from existing (Difference)
  };

  /**
   * Process lasso selection for screen-space polygon_points.
   * When view_settings or client_data are nullptr, falls back to session values.
   */
  static void process(AppLogic::EditorSession *session,
                      const Domain::ICoordinateTransformer &camera,
                      const Domain::SelectionSettings *selection_settings,
                      std::span<const glm::vec2> polygon_points,
                      SelectionMode mode,
                      const Services::ViewSettings *view_settings = nullptr,
                      const Services::ClientDataService *client_data = nullptr);

private:
  [[nodiscard]] static bool
  isPointInPolygon(const glm::vec2 &point,
                   std::span<const glm::vec2> polygon) noexcept;

  [[nodiscard]] static bool
  doesTileIntersectPolygon(const glm::vec2 &tile_tl, float tile_size,
                           std::span<const glm::vec2> polygon) noexcept;
};

} // namespace Selection
} // namespace Application
} // namespace MapEditor
