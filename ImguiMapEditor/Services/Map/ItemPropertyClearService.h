#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "Domain/Position.h"

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services::Map {

/**
 * Result of clearing custom script/text/container properties on one or more
 * live map items.
 */
struct ItemPropertyClearResult {
  size_t items_cleared = 0;
  std::vector<Domain::Position> mutated_positions;
};

/**
 * Pure read-only pre-inspection summary for a set of (position, entity_id)
 * clear targets, accounting for deduplication and nested parent+child targets
 * so clearable_items matches clearBatchItemProperties().items_cleared 1:1.
 */
struct ClearablePropertiesSummary {
  size_t clearable_items = 0;
  size_t affected_tiles = 0;
  size_t non_empty_containers = 0;
  size_t items_with_aid = 0;
  size_t items_with_uid = 0;
  size_t items_with_text_or_desc = 0;
  size_t live_items_found = 0;
};

/**
 * Returns true if the item has any clearable properties:
 * non-zero action_id or unique_id, non-empty text or description,
 * non-empty container_items, or stale OTBM v4 generic attributes
 * ("aid", "uid", "text", "desc").
 */
[[nodiscard]] bool hasClearableItemProperties(const Domain::Item &item) noexcept;

/**
 * Inspects candidate (pos, entity_instance_id) targets against the live map
 * without mutating map state or creating history entries. Deduplicates targets
 * per tile and skips descendants whose ancestor container is also targeted so
 * clean/stale targets report clearable_items == 0 and clear counts stay exact.
 */
[[nodiscard]] ClearablePropertiesSummary inspectClearableItemProperties(
    const Domain::ChunkedMap &map,
    std::span<const std::pair<Domain::Position, uint64_t>> targets) noexcept;

/**
 * Clears action_id, unique_id, text, description, container_items, and stale
 * OTBM v4 generic attributes ("aid", "uid", "text", "desc") on a single live
 * item located by ABA-safe entity_instance_id (checking ground, stack, and
 * nested containers up to depth 64).
 *
 * Preserves server_id, instance_id, count, charges, teleport_destination,
 * opaque_attributes, and invalid_otbm_data. Returns items_cleared == 0 without
 * creating a no-op HistoryManager entry if the item is missing or already clean.
 */
[[nodiscard]] ItemPropertyClearResult clearSingleItemProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t entity_instance_id);

/**
 * Batch-clears clearable properties across multiple (pos, entity_instance_id)
 * targets in a SINGLE atomic HistoryManager operation so one Ctrl+Z undoes the
 * entire batch cleanly.
 *
 * Groups and deduplicates tiles, skips clean or missing items, and clears
 * top-down so targeted ancestors subsume targeted descendants safely without
 * dangling pointers or double-counting.
 */
[[nodiscard]] ItemPropertyClearResult clearBatchItemProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    std::span<const std::pair<Domain::Position, uint64_t>> targets,
    std::string_view operation_label = "Clear Group Item Properties");

} // namespace MapEditor::Services::Map
