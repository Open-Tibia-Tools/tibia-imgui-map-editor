#pragma once
#include "SelectionBucket.h"
#include <vector>

namespace MapEditor::Domain::Selection {

/**
 * Memento pattern: captures complete pointer-free selection state for undo/redo.
 * Immutable once created.
 *
 * Design notes:
 * - Stores value-semantic SelectionEntry structs keyed strictly by canonical
 *   EntityId (position, EntityType, stack_index) + cached server item_id.
 * - Contains zero raw pointers, so restored snapshots remain valid across
 *   HistoryEntry::applySnapshots() tile reconstructions without pointer rebinding.
 */
class SelectionSnapshot {
public:
  SelectionSnapshot() = default;

  /**
   * Capture the current state of a SelectionBucket.
   */
  static SelectionSnapshot capture(const SelectionBucket &bucket) {
    SelectionSnapshot snapshot;
    snapshot.entries_ = bucket.getAllEntries();
    return snapshot;
  }

  /**
   * Restore a SelectionBucket from this snapshot.
   */
  SelectionBucket restore() const {
    SelectionBucket bucket;
    for (const auto &entry : entries_) {
      bucket.add(entry);
    }
    return bucket;
  }

  [[nodiscard]] size_t size() const noexcept { return entries_.size(); }
  [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }
  [[nodiscard]] const std::vector<SelectionEntry> &getEntries() const noexcept {
    return entries_;
  }

private:
  std::vector<SelectionEntry> entries_;
};

} // namespace MapEditor::Domain::Selection
