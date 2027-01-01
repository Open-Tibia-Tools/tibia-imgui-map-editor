#pragma once

#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/Position.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
class ClientVersion;
class Tile;
namespace History {
class HistoryManager;
} // namespace History
} // namespace Domain

namespace IO {
class ZoneCodecRegistry;
} // namespace IO

namespace Services {

class ClientDataService;
namespace Selection {
class SelectionService;
} // namespace Selection

enum class UnreachableFloorScope : uint8_t {
  All = 0,         // Floors 0 - 15
  SurfaceOnly,     // Floors 0 - 7
  UndergroundOnly, // Floors 8 - 15
};

struct UnreachableTilesSettings {
  static constexpr int32_t kStandardViewportWidth = 15;
  static constexpr int32_t kStandardViewportHeight = 11;
  static constexpr int32_t kDefaultCustomViewportWidth = 26;
  static constexpr int32_t kDefaultCustomViewportHeight = 11;
  static constexpr int32_t kMinViewportDimension = 5;
  static constexpr int32_t kMaxViewportDimension = 100;
  static constexpr int32_t kMinSafetyMargin = 0;
  static constexpr int32_t kMaxSafetyMargin = 10;
  static constexpr int32_t kDefaultSafetyMargin = 2;

  int32_t viewport_width = kStandardViewportWidth;
  int32_t viewport_height = kStandardViewportHeight;
  int32_t safety_margin = kDefaultSafetyMargin;
  UnreachableFloorScope floor_scope = UnreachableFloorScope::All;
  bool multi_floor = true;
  bool create_backup = true;
};

struct UnreachableTilesAnalysisResult {
  uint64_t total_tiles_checked = 0;
  uint64_t walkable_viewpoints = 0;
  uint64_t non_walkable_checked = 0;
  std::vector<Domain::Position> positions_to_remove;
};

struct UnreachableTilesRemoveResult {
  uint64_t total_tiles_checked = 0;
  uint64_t unreachable_tiles_found = 0;
  uint64_t tiles_removed = 0;
  bool backup_created = false;
  bool backup_skipped_unnamed = false;
  std::filesystem::path backup_path;
  std::string error_message;
  std::vector<Domain::Position> affected_positions;
};

struct FindUnreachableTilesRequest {
  const Domain::ChunkedMap *map = nullptr;
  const ClientDataService *client_data = nullptr;
  UnreachableTilesSettings settings{};
  std::shared_ptr<UnreachableTilesAnalysisResult> result;
};

struct RemoveUnreachableTilesRequest {
  Domain::ChunkedMap *map = nullptr;
  Domain::History::HistoryManager *history = nullptr;
  Selection::SelectionService *selection = nullptr;
  const ClientDataService *client_data = nullptr;
  std::vector<Domain::Position> positions_to_remove;
  std::shared_ptr<UnreachableTilesRemoveResult> result;
  std::function<void(std::span<const Domain::Position>)>
      on_positions_invalidated;
};

/**
 * ImGui-free service porting RME Redux `EditorOperations::UnreachableCleaner`.
 *
 * Identifies non-empty tiles that cannot be seen from any walkable player
 * viewpoint within `(viewport_width / 2 + safety_margin,
 * viewport_height / 2 + safety_margin)` (with surface isometric floor
 * projection via `Core::FloorIterator::getFloorOffset` and underground +/-2
 * floor window when `multi_floor` is enabled). Walkable tiles are never
 * removed.
 *
 * Analysis is strictly read-only and cancellable. Removal records every
 * deleted tile, house membership update, and zone entry in `HistoryManager`
 * for full undo/redo and rollback-on-cancel parity, and deselects removed
 * tiles on commit so selection never dangles.
 */
class UnreachableTilesService {
public:
  /**
   * Returns true if `tile` qualifies as a walkable player viewpoint matching
   * RME Redux `UnreachableCleaner::IsWalkable`:
   * - non-null, non-empty tile with ground
   * - ground is an actual `ItemGroup::Ground` + `ItemFlag::FullTile` item,
   *   neither unpassable, pathfinder-blocking, nor a trash holder
   * - no stacked item is unpassable, pathfinder-blocking, a wall, or a trash
   *   holder.
   */
  [[nodiscard]] static bool
  isWalkableViewpoint(const Domain::Tile *tile,
                      const ClientDataService *client_data = nullptr) noexcept;

  [[nodiscard]] static std::unique_ptr<Core::Jobs::ITimeSlicedTask>
  createFindTask(FindUnreachableTilesRequest request);

  [[nodiscard]] static std::unique_ptr<Core::Jobs::ITimeSlicedTask>
  createRemoveTask(RemoveUnreachableTilesRequest request);

  [[nodiscard]] static UnreachableTilesAnalysisResult
  findUnreachableTiles(const Domain::ChunkedMap &map,
                       const UnreachableTilesSettings &settings,
                       const ClientDataService *client_data = nullptr,
                       std::function<void(int)> on_progress = nullptr);

  [[nodiscard]] static UnreachableTilesRemoveResult
  removeUnreachableTiles(Domain::ChunkedMap &map,
                         Domain::History::HistoryManager &history,
                         Selection::SelectionService *selection,
                         std::vector<Domain::Position> positions_to_remove,
                         const ClientDataService *client_data = nullptr,
                         std::function<void(int)> on_progress = nullptr);

  [[nodiscard]] static UnreachableTilesRemoveResult cleanUnreachableTiles(
      Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
      Selection::SelectionService *selection,
      const UnreachableTilesSettings &settings,
      const ClientDataService *client_data = nullptr,
      const Domain::ClientVersion *client_version = nullptr,
      const IO::ZoneCodecRegistry *zone_codecs = nullptr,
      const std::filesystem::path &source_path = {},
      std::function<void(int)> on_progress = nullptr);
};

} // namespace Services
} // namespace MapEditor
