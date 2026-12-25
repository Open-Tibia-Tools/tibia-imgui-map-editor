#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Domain/SelectionSettings.h"
#include <concepts>
#include <glm/vec2.hpp>
#include <span>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
}

namespace Services {
class ClientDataService;
struct ViewSettings;

namespace Selection {

class SelectionService;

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
   * Process lasso selection against explicit map + selection service.
   */
  static void process(Domain::ChunkedMap *map,
                      SelectionService &selection_service,
                      const Domain::ICoordinateTransformer &camera,
                      const Domain::SelectionSettings *selection_settings,
                      std::span<const glm::vec2> polygon_points,
                      SelectionMode mode,
                      const Services::ViewSettings *view_settings = nullptr,
                      const Services::ClientDataService *client_data = nullptr);

  /**
   * Process lasso selection via narrow document + history views.
   * When view_settings or client_data are nullptr, falls back to document values.
   */
  static void process(Core::IMapDocumentView *document,
                      Core::ISessionHistoryView *history,
                      const Domain::ICoordinateTransformer &camera,
                      const Domain::SelectionSettings *selection_settings,
                      std::span<const glm::vec2> polygon_points,
                      SelectionMode mode,
                      const Services::ViewSettings *view_settings = nullptr,
                      const Services::ClientDataService *client_data = nullptr);

  template <typename Session>
    requires std::derived_from<Session, Core::IMapDocumentView> &&
             std::derived_from<Session, Core::ISessionHistoryView>
  static void process(Session *session,
                      const Domain::ICoordinateTransformer &camera,
                      const Domain::SelectionSettings *selection_settings,
                      std::span<const glm::vec2> polygon_points,
                      SelectionMode mode,
                      const Services::ViewSettings *view_settings = nullptr,
                      const Services::ClientDataService *client_data = nullptr) {
    process(static_cast<Core::IMapDocumentView *>(session),
            static_cast<Core::ISessionHistoryView *>(session), camera,
            selection_settings, polygon_points, mode, view_settings,
            client_data);
  }

private:
  [[nodiscard]] static bool
  isPointInPolygon(const glm::vec2 &point,
                   std::span<const glm::vec2> polygon) noexcept;

  [[nodiscard]] static bool
  doesTileIntersectPolygon(const glm::vec2 &tile_tl, float tile_size,
                           std::span<const glm::vec2> polygon) noexcept;
};

} // namespace Selection
} // namespace Services
} // namespace MapEditor
