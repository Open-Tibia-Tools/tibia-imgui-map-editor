#pragma once

#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/ISessionTabProvider.h"
#include "Core/ScopedOwnerToken.h"
#include "Services/Map/UnreachableTilesService.h"
#include <cstdint>
#include <filesystem>
#include <vector>

namespace MapEditor {

namespace Domain {
class ClientVersion;
struct Position;
} // namespace Domain

namespace IO {
class ZoneCodecRegistry;
} // namespace IO

namespace Rendering {
class RenderingManager;
} // namespace Rendering

namespace Services {
class ClientDataService;
} // namespace Services

namespace UI {
class MinimapWindow;
class RemoveUnreachableTilesDialog;
} // namespace UI

namespace Presentation {

/**
 * Coordinates the Map -> Remove unreachable tiles... dialog flow:
 * 1. Captures settings from `UI::RemoveUnreachableTilesDialog` bound to a
 *    specific `SessionID`.
 * 2. Runs cancellable read-only Track B analysis
 *    (`UnreachableTilesService::createFindTask`).
 * 3. Prompts for destructive confirmation via `IFeedbackSink::requestChoice`.
 * 4. Optionally writes a timestamped snapshot via
 *    `MapBackupService::createSnapshot` on Track A (prompting on failure).
 * 5. Runs cancellable, undoable Track B removal
 *    (`UnreachableTilesService::createRemoveTask`), updates session/search/
 *    uniqueness/render/minimap state, and reports results via `IFeedbackSink`.
 */
class RemoveUnreachableTilesController {
public:
  struct Context {
    Core::ISessionTabProvider *tab_manager = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    const Domain::ClientVersion *client_version = nullptr;
    const IO::ZoneCodecRegistry *zone_codecs = nullptr;
    Rendering::RenderingManager *rendering_manager = nullptr;
    UI::MinimapWindow *minimap_window = nullptr;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
    Core::UserFeedback::IOperationRunner *operation_runner = nullptr;
  };

  void open(UI::RemoveUnreachableTilesDialog &dialog,
            uint64_t session_id) noexcept;
  void cancelDialog(UI::RemoveUnreachableTilesDialog *dialog = nullptr) noexcept;
  void cancelDialogIfSession(
      uint64_t session_id,
      UI::RemoveUnreachableTilesDialog *dialog = nullptr) noexcept;
  void cancelPending() noexcept;

  void processFrame(UI::RemoveUnreachableTilesDialog &dialog,
                    const Context &ctx, bool read_only = false);

private:
  enum class BackupOutcome : uint8_t {
    NotRequested = 0,
    Created,
    SkippedUnnamed,
    FailedProceeded,
  };

  [[nodiscard]] static std::string
  formatCompletionSummary(uint64_t tiles_removed, BackupOutcome backup_outcome,
                          const std::filesystem::path &backup_path);

  void startAnalysis(uint64_t session_id,
                     const Services::UnreachableTilesSettings &settings,
                     const Context &ctx);
  void startBackupOrRemoval(
      uint64_t session_id, const Services::UnreachableTilesSettings &settings,
      std::vector<Domain::Position> positions_to_remove, const Context &ctx);
  void startBackup(uint64_t session_id,
                   const std::filesystem::path &source_path,
                   std::vector<Domain::Position> positions_to_remove,
                   const Context &ctx);
  void startRemoval(uint64_t session_id,
                    std::vector<Domain::Position> positions_to_remove,
                    BackupOutcome backup_outcome,
                    const std::filesystem::path &backup_path,
                    const Context &ctx);

  Core::ScopedOwner owner_;
  uint64_t pending_session_id_ = 0u;
  UI::RemoveUnreachableTilesDialog *active_dialog_ = nullptr;
};

} // namespace Presentation
} // namespace MapEditor
