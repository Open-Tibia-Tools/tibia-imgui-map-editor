#pragma once
#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionFilter.h"
#include "Domain/SelectionMode.h"
#include <cstdint>
#include <optional>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
struct SelectionSettings;
} // namespace Domain

namespace Services {
class ClientDataService;
struct ViewSettings;
namespace Selection {
class SelectionService;
}
} // namespace Services

namespace AppLogic {

/**
 * Operation mode for region, stack, and lasso selection actions.
 */
enum class SelectionOperationMode : uint8_t {
  Replace,
  Add,
  Subtract
};

/**
 * Floor range for selection operations.
 * start_z >= end_z (iterated descending from deeper floor up to active floor).
 */
struct FloorRange {
  int16_t start_z = 7; ///< Starting floor (higher number = deeper)
  int16_t end_z = 7;   ///< Ending floor (inclusive, active floor)
};

/**
 * Build a SelectionFilter honoring ViewSettings visibility toggles
 * (show_creatures, show_spawns; ground & items remain enabled).
 */
[[nodiscard]] Domain::Selection::SelectionFilter
buildSelectionFilter(const Services::ViewSettings *view_settings) noexcept;

/**
 * Compute floor range based on scope setting, show_all_floors toggle, and
 * FloorVisibilityMode (1:1 REDUX ComputeSelectionFloorScope):
 * - CurrentFloor: only z = current_floor
 * - AllFloors: z = 15 down to z = current_floor
 * - VisibleFloors: delegates to Rendering::FloorIterator::calculateRangeWithToggle
 */
[[nodiscard]] FloorRange getFloorRange(
    Domain::SelectionFloorScope scope, int16_t current_floor,
    bool show_all_floors = true,
    Core::FloorVisibilityMode vis_mode =
        Core::FloorVisibilityMode::ClientVisible) noexcept;

/**
 * Compute compensated X/Y tile shift when mapping a tile on current_floor
 * to target_floor (compensated_x = base_x + shift, compensated_y = base_y + shift).
 *
 * 1:1 REDUX-WX parity:
 * - Returns 0 when !compensated, scope == CurrentFloor,
 *   target_floor <= current_floor, or current_floor >= GROUND_LAYER (7).
 * - For surface floors (current_floor < 7), clamps target_floor to 7 and
 *   returns current_floor - min(target_floor, 7).
 */
[[nodiscard]] int32_t
getCompensatedFloorShift(int16_t current_floor, int16_t target_floor,
                         Domain::SelectionFloorScope scope,
                         bool compensated) noexcept;

/**
 * 1:1 REDUX FindSelectedTileUnderCursor parity:
 * When show_all_floors is enabled and there is an active selection, searches
 * visible lower floors aligned via FloorIterator::getFloorOffset for an
 * already-selected tile beneath pos (used for drag-start and right-click).
 */
[[nodiscard]] std::optional<Domain::Position> findSelectedLowerFloorTile(
    const Services::Selection::SelectionService &selection_service,
    const Domain::Position &pos, const Services::ViewSettings *view_settings);

/**
 * Returns true if any tile in the floor scope stack at pos currently has at
 * least one selected entity.
 */
[[nodiscard]] bool hasSelectionInTileStack(
    const Domain::ChunkedMap *map,
    const Services::Selection::SelectionService &selection_service,
    const Domain::Position &pos, Domain::SelectionFloorScope scope,
    bool compensated = true, bool show_all_floors = true,
    const Services::ClientDataService *client_data = nullptr,
    Core::FloorVisibilityMode vis_mode =
        Core::FloorVisibilityMode::ClientVisible);

/**
 * Select, add, or subtract all entities at pos across floors in scope.
 * Wrapped in a single SelectionService::BatchScope.
 */
void selectTileStackAcrossFloors(
    Domain::ChunkedMap *map,
    Services::Selection::SelectionService &selection_service,
    const Domain::Position &pos, Domain::SelectionFloorScope scope,
    SelectionOperationMode mode, bool compensated = true,
    bool show_all_floors = true,
    const Services::ViewSettings *view_settings = nullptr,
    const Services::ClientDataService *client_data = nullptr,
    Core::FloorVisibilityMode vis_mode =
        Core::FloorVisibilityMode::ClientVisible);

/**
 * Select, add, or subtract all entities inside [min_x..max_x] x [min_y..max_y]
 * across the floors specified by selection_settings.floor_scope.
 * Honors compensated shift, show_all_floors, floor_visibility_mode, and
 * ViewSettings visibility filters (no roof cover skipping, matching REDUX).
 */
void selectBoxRegion(Domain::ChunkedMap *map,
                     Services::Selection::SelectionService &selection_service,
                     int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y,
                     int16_t current_floor,
                     const Domain::SelectionSettings *selection_settings,
                     SelectionOperationMode mode,
                     const Services::ViewSettings *view_settings = nullptr,
                     const Services::ClientDataService *client_data = nullptr);

} // namespace AppLogic
} // namespace MapEditor
