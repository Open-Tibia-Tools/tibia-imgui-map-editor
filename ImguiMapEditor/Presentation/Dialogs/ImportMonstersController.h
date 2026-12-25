#pragma once

#include "Domain/Position.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include <span>
#include <string>
#include <vector>

namespace MapEditor {

namespace AppLogic {
class MapTabManager;
}

namespace Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace Domain

namespace Rendering {
class RenderingManager;
}

namespace Services {
class ClientDataService;
namespace Selection {
class SelectionService;
}
} // namespace Services

namespace Presentation {

/**
 * Handles ImportMonstersDialog result processing and spawns XML import execution.
 * Core import logic is exposed via importSpawns() for headless testing.
 */
class ImportMonstersController {
public:
  struct Context {
    AppLogic::MapTabManager *tab_manager = nullptr;
    Services::ClientDataService *client_data = nullptr;
    Rendering::RenderingManager *rendering_manager = nullptr;
    UI::ImportMonstersDialog *dialog = nullptr;
  };

  struct ImportResult {
    bool success = false;
    std::string error;
    int spawns_imported = 0;
    int spawns_merged = 0;
    int spawns_skipped = 0;
    int spawns_removed = 0;
    int creatures_imported = 0;
    int creatures_skipped = 0;
    int creatures_removed = 0;
    std::vector<Domain::Position> affected_positions;

    [[nodiscard]] bool hasMutations() const noexcept {
      return !affected_positions.empty();
    }
  };

  /**
   * Execute spawns XML import into `map` inside a single HistoryManager
   * undo/redo transaction according to `options.merge_mode`.
   * Pure headless entry point (no ImGui / OpenGL required).
   */
  [[nodiscard]] static ImportResult
  importSpawns(Domain::ChunkedMap &map,
               Domain::History::HistoryManager &history,
               const UI::ImportMonstersDialog::ImportOptions &options,
               Services::ClientDataService *client_data = nullptr);

  /**
   * Prune selection entries referencing removed/replaced spawns or creatures
   * at `affected_positions` while preserving ground and item selections.
   */
  static void pruneStaleSelection(
      Services::Selection::SelectionService &selection,
      const Domain::ChunkedMap &map,
      std::span<const Domain::Position> affected_positions,
      UI::ImportMonstersDialog::MergeMode mode);

  /**
   * Format a structured, ASCII-safe toast summary message for `result`.
   */
  [[nodiscard]] static std::string
  formatSummaryMessage(const ImportResult &result,
                       UI::ImportMonstersDialog::MergeMode mode);

  /**
   * Render ImportMonstersDialog and execute import when confirmed.
   */
  void processResult(const Context &ctx);
};

} // namespace Presentation
} // namespace MapEditor
