#pragma once

#include "Core/ScopedOwnerToken.h"
#include "Domain/Position.h"
#include "IO/Spawns/ISpawnCodec.h"
#include "Services/CreatureImportService.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace MapEditor {

namespace Core {
class ISessionTabProvider;
namespace UserFeedback {
class IFeedbackSink;
class IOperationRunner;
}
}

namespace Brushes {
class BrushRegistry;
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
class TilesetService;
namespace Selection {
class SelectionService;
}
} // namespace Services

namespace Presentation {

/**
 * Handles ImportMonstersDialog result processing for both OT/RME monster/NPC
 * definition XML import and map spawns XML import.
 * Core import logic is exposed via static headless entry points for testing.
 */
class ImportMonstersController {
public:
  struct Context {
    Core::ISessionTabProvider *tab_manager = nullptr;
    Services::ClientDataService *client_data = nullptr;
    Rendering::RenderingManager *rendering_manager = nullptr;
    UI::ImportMonstersDialog *dialog = nullptr;
    Brushes::BrushRegistry *brush_registry = nullptr;
    Services::TilesetService *tileset_service = nullptr;
    std::function<void()> on_catalog_mutated{};
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
    Core::UserFeedback::IOperationRunner *operation_runner = nullptr;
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
    std::vector<std::string> warnings;

    [[nodiscard]] bool hasMutations() const noexcept {
      return !affected_positions.empty();
    }
  };

  /**
   * Wire brush/tileset registries and palette-refresh callback for OT/RME
   * creature definition import (optional; may also be supplied in Context).
   */
  void setDefinitionImportServices(
      Brushes::BrushRegistry *brush_registry,
      Services::TilesetService *tileset_service,
      std::function<void()> on_catalog_mutated = {});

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

  [[nodiscard]] static ImportResult
  applyParsedSpawns(Domain::ChunkedMap &map,
                    Domain::History::HistoryManager &history,
                    const IO::ParsedSpawnFile &parsed,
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
   * Format a structured, ASCII-safe status summary message for spawn import.
   */
  [[nodiscard]] static std::string
  formatSummaryMessage(const ImportResult &result,
                       UI::ImportMonstersDialog::MergeMode mode);

  /**
   * Format a structured, ASCII-safe status summary message for definition import.
   */
  [[nodiscard]] static std::string
  formatDefinitionSummaryMessage(const Services::CreatureImportResult &result);

  /**
   * Render ImportMonstersDialog and execute import when confirmed.
   */
  void processResult(const Context &ctx);
  void startImport(const Context &ctx,
                   const UI::ImportMonstersDialog::ImportOptions &options);
  void cancelPending() noexcept { async_owner_.cancelPending(); }

private:
  void processDefinitionImport(
      const Context &ctx,
      const UI::ImportMonstersDialog::ImportOptions &options);
  void commitDefinitionImport(
      const Context &ctx,
      const UI::ImportMonstersDialog::ImportOptions &options,
      IO::OtCreatureXmlResult parsed);
  void processSpawnImport(
      const Context &ctx,
      const UI::ImportMonstersDialog::ImportOptions &options);
  void commitSpawnImport(const Context &ctx, uint64_t session_id,
                         const UI::ImportMonstersDialog::ImportOptions &options,
                         const IO::ParsedSpawnFile &parsed);

  Brushes::BrushRegistry *brush_registry_ = nullptr;
  Services::TilesetService *tileset_service_ = nullptr;
  std::function<void()> on_catalog_mutated_;
  Core::ScopedOwner async_owner_;
};

} // namespace Presentation
} // namespace MapEditor
