#pragma once

#include <cstddef>

namespace MapEditor::Domain::History {

/**
 * Configuration for the history/undo-redo system.
 */
struct HistoryConfig {
  // Maximum number of history entries
  size_t max_entries = 500;

  // Maximum memory usage in bytes (256 MB default)
  size_t max_memory_bytes = 256u * 1024u * 1024u;
};

} // namespace MapEditor::Domain::History
