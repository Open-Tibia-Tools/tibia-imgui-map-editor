#pragma once

#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/ISessionTabProvider.h"
#include "Core/ScopedOwnerToken.h"
#include "IO/Otbm/OtbmReader.h"
#include "Services/MapMergeService.h"
#include "UI/Dialogs/Import/ImportMapDialog.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
}
namespace Domain {
class ChunkedMap;
class ClientVersion;
}
namespace IO {
class ZoneCodecRegistry;
}
namespace Rendering {
class RenderingManager;
}
namespace Services {
class ClientDataService;
struct OtbmMapLoadResult;
class TilesetService;
}
namespace UI {
class MapPanel;
class MinimapWindow;
class PaletteWindowManager;
}

namespace Presentation {

/**
 * Coordinates ImportMapDialog -> MapOtbmLoadService -> ID-space & OOB guards ->
 * optional backup snapshot -> main-thread sidecar creature commit ->
 * MapMergeService -> full session & visual synchronization.
 */
class ImportMapController {
public:
  struct Context {
    Core::ISessionTabProvider *tab_manager = nullptr;
    Services::ClientDataService *client_data = nullptr;
    const Domain::ClientVersion *client_version = nullptr;
    const IO::ZoneCodecRegistry *zone_codecs = nullptr;
    Brushes::BrushRegistry *brush_registry = nullptr;
    Services::TilesetService *tileset_service = nullptr;
    Rendering::RenderingManager *rendering_manager = nullptr;
    UI::ImportMapDialog *dialog = nullptr;
    UI::MapPanel *map_panel = nullptr;
    UI::PaletteWindowManager *palette_window_manager = nullptr;
    UI::MinimapWindow *minimap_window = nullptr;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
    Core::UserFeedback::IOperationRunner *operation_runner = nullptr;
    std::filesystem::path backup_fallback_dir;
    size_t max_undo_tiles =
        Services::MapMergeService::MergeOptions{}.max_undo_tiles;
  };

  struct IdSpaceMismatchInfo {
    bool mismatch = false;
    bool source_is_protobuf = false;
    bool target_is_protobuf = false;
    std::string summary;
  };

  /**
   * Process dialog rendering and execute map import if confirmed.
   */
  void processResult(const Context &ctx);

  /**
   * Headless entry point executing the full import pipeline (load, format/OOB
   * guards, optional backup snapshot, merge, and session sync) for `options`.
   */
  void startImport(const Context &ctx,
                   const UI::ImportMapDialog::ImportOptions &options);

  /**
   * Cancel any queued choice callbacks (called during Application::shutdown).
   */
  void cancelPending() noexcept { feedback_owner_.cancelPending(); }

  [[nodiscard]] static IdSpaceMismatchInfo detectIdSpaceMismatch(
      const Domain::ChunkedMap &target_map,
      const Services::ClientDataService *client_data,
      const std::filesystem::path &source_path,
      const IO::OtbmResult &source_header,
      const IO::ZoneCodecRegistry *zone_codecs = nullptr);

  [[nodiscard]] static Core::UserFeedback::ChoiceRequest
  buildOutOfBoundsChoiceRequest(
      uint16_t target_width,
      uint16_t target_height,
      const Services::MapMergeService::BoundsAnalysis &bounds,
      std::function<void()> on_expand,
      std::function<void()> on_skip,
      std::function<void()> on_cancel = {});

  [[nodiscard]] static Core::UserFeedback::ChoiceRequest
  buildOverUndoBudgetChoiceRequest(
      size_t planned_tiles,
      size_t max_undo_tiles,
      std::function<void()> on_backup_and_import,
      std::function<void()> on_import_without_undo,
      std::function<void()> on_cancel = {});

  [[nodiscard]] static std::string
  formatSummaryMessage(const Services::MapMergeService::MergeResult &result);

private:
  struct PendingImport;

  void beginMergeAfterLoad(std::shared_ptr<PendingImport> pending);
  void continueAfterFormatGuard(std::shared_ptr<PendingImport> pending);
  void continueAfterBoundsDecision(std::shared_ptr<PendingImport> pending,
                                   bool expand_to_fit);
  void executeImport(const std::shared_ptr<PendingImport> &pending,
                     bool expand_to_fit, bool create_backup_snapshot);
  void launchMergeTask(const std::shared_ptr<PendingImport> &pending,
                       bool expand_to_fit);
  void finalizeImportResult(
      const std::shared_ptr<PendingImport> &pending,
      const Services::MapMergeService::MergeResult &merge_result,
      Core::UserFeedback::JobState final_state);

  Core::ScopedOwner feedback_owner_;
};

} // namespace Presentation
} // namespace MapEditor
