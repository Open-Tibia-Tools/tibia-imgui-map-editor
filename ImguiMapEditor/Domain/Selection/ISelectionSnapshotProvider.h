#pragma once
#include "SelectionSnapshot.h"

namespace MapEditor::Domain::Selection {

/**
 * Minimal selection snapshot interface used by Domain::History so undo/redo
 * can capture and restore selection state without depending on Services.
 */
class ISelectionSnapshotProvider {
public:
  virtual ~ISelectionSnapshotProvider() = default;
  [[nodiscard]] virtual SelectionSnapshot createSnapshot() const = 0;
  virtual void restoreSnapshot(const SelectionSnapshot &snapshot) = 0;
};

} // namespace MapEditor::Domain::Selection
