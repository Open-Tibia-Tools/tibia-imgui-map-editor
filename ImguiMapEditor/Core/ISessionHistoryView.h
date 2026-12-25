#pragma once

#include <string>

namespace MapEditor {

namespace Domain::History {
class HistoryManager;
}

namespace Services::Selection {
class SelectionService;
}

namespace Core {

/**
 * Narrow role interface for per-session selection access and undo/redo history.
 */
class ISessionHistoryView {
public:
  virtual ~ISessionHistoryView() = default;

  // Selection access & operations
  [[nodiscard]] virtual Services::Selection::SelectionService &
  getSelectionService() = 0;
  [[nodiscard]] virtual const Services::Selection::SelectionService &
  getSelectionService() const = 0;
  virtual void clearSelection() = 0;
  virtual void deleteSelection() = 0;

  // Undo/Redo & history
  [[nodiscard]] virtual bool canUndo() const = 0;
  [[nodiscard]] virtual bool canRedo() const = 0;
  virtual std::string undo() = 0;
  virtual std::string redo() = 0;
  [[nodiscard]] virtual Domain::History::HistoryManager &
  getHistoryManager() = 0;

protected:
  ISessionHistoryView() = default;
  ISessionHistoryView(const ISessionHistoryView &) = default;
  ISessionHistoryView &operator=(const ISessionHistoryView &) = default;
  ISessionHistoryView(ISessionHistoryView &&) = default;
  ISessionHistoryView &operator=(ISessionHistoryView &&) = default;
};

} // namespace Core
} // namespace MapEditor
