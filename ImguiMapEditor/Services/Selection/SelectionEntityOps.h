#pragma once
#include "Domain/Position.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Selection/SelectionFilter.h"
#include <cstdint>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class IClientDataProvider;
class Item;
class Tile;
namespace Selection {
class SelectionBucket;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::Services::Selection {

/**
 * Dedicated collaborator encapsulating map/tile/item-stack entity selection
 * operations (region sweeps, tile entity extraction, BORDER_IS_GROUND grouping,
 * and tile item-stack index shifting) over a SelectionBucket.
 */
class SelectionEntityOps {
public:
  struct MutationResult {
    std::vector<Domain::Selection::SelectionEntry> added;
    std::vector<Domain::Selection::SelectionEntry> removed;
    bool state_changed = false;
  };

  explicit SelectionEntityOps(
      Domain::Selection::SelectionBucket &bucket) noexcept
      : bucket_(bucket) {}

  // === Entry Construction ===

  [[nodiscard]] static Domain::Selection::SelectionEntry
  makeGroundEntry(const Domain::Position &pos, const Domain::Item *ground);
  [[nodiscard]] static Domain::Selection::SelectionEntry
  makeItemEntry(const Domain::Position &pos, uint32_t stack_index,
                const Domain::Item *item);
  [[nodiscard]] static Domain::Selection::SelectionEntry
  makeCreatureEntry(const Domain::Position &pos);
  [[nodiscard]] static Domain::Selection::SelectionEntry
  makeSpawnEntry(const Domain::Position &pos);

  // === BORDER_IS_GROUND ===

  [[nodiscard]] static bool
  isBorderLayerItem(const Domain::Item *item,
                    const ClientDataService *client_data = nullptr) noexcept;
  [[nodiscard]] static bool
  isBorderLayerItem(const Domain::Item *item,
                    const Domain::IClientDataProvider *client_data) noexcept;

  [[nodiscard]] MutationResult
  addGroundAndBorders(const Domain::Tile &tile,
                      const ClientDataService *client_data,
                      bool collect_events);

  [[nodiscard]] MutationResult
  removeGroundAndBorders(const Domain::ChunkedMap *map,
                         const Domain::Position &pos,
                         const ClientDataService *client_data,
                         bool collect_events);

  [[nodiscard]] bool hasAnyGroundOrBorderSelected(
      const Domain::ChunkedMap *map, const Domain::Position &pos,
      const ClientDataService *client_data) const noexcept;

  // === Tile & Region Entity Extraction ===

  [[nodiscard]] MutationResult
  addTileEntities(const Domain::Tile &tile,
                  const Domain::Selection::SelectionFilter &filter,
                  bool collect_events);

  [[nodiscard]] MutationResult
  selectRegion(Domain::ChunkedMap &map, int32_t min_x, int32_t min_y,
               int32_t max_x, int32_t max_y, int16_t z,
               const Domain::Selection::SelectionFilter &filter,
               bool collect_events);

  // === Tile Item Stack Integrity ===

  [[nodiscard]] MutationResult
  onTileItemRemoved(const Domain::Position &pos, uint32_t removed_index);

  [[nodiscard]] MutationResult
  onTileItemMoved(const Domain::Position &pos, uint32_t from_index,
                  uint32_t to_index);

private:
  Domain::Selection::SelectionBucket &bucket_;
};

} // namespace MapEditor::Services::Selection
