#pragma once

#include "Core/INotificationSink.h"
#include "Domain/Position.h"
#include "Services/Map/MapParityTypes.h"
#include "Services/Map/MapParityValidator.h"
#include "UI/Dialogs/MapParityValidatorDialog.h"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace MapEditor {
namespace Domain {
class ChunkedMap;
class ClientVersion;
class ItemDefinitionStore;
namespace History {
class HistoryManager;
} // namespace History
} // namespace Domain

namespace Services {
class ClientDataService;
struct ViewSettings;
} // namespace Services

namespace Presentation {

enum class SaveGateOutcome : uint8_t {
  NoActiveMap = 0,
  ProceededImmediately = 1,
  ProceededWithWarnings = 2,
  BlockedForReview = 3,
};

/**
 * Value-storable Presentation controller coordinating MapParityValidator,
 * MapParityValidatorDialog, ViewSettings overlay toggle, undoable fixes, and
 * the Pre-Save Parity Gate workflow.
 *
 * Designed for direct value ownership inside Application::DialogContainer.
 * Application wiring binds the active session via bindContext() / detachSession()
 * and exposes getValidator() to OverlayManager::setParityValidator().
 */
class MapParityValidatorController {
public:
  using SessionID = uint64_t;
  using JumpCallback = std::function<void(const Domain::Position &)>;
  using NotifyCallback =
      std::function<void(Core::NotificationLevel, std::string_view)>;
  using MapMutatedCallback =
      std::function<void(std::span<const Domain::Position>, bool)>;

  struct Context {
    SessionID session_id = 0;
    Domain::ChunkedMap *map = nullptr;
    std::string map_name;
    const Services::ClientDataService *client_data = nullptr;
    const Domain::ItemDefinitionStore *catalog = nullptr;
    uint64_t catalog_epoch = 0;
    const Domain::ClientVersion *client_version = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    Services::ViewSettings *view_settings = nullptr;
    UI::MapParityValidatorDialog *dialog = nullptr;
    Services::MapParityValidator *validator = nullptr;
    JumpCallback on_jump_to_pos;
    NotifyCallback on_notify;
    MapMutatedCallback on_map_mutated;
    bool use_toast_fallback = true;
  };

  MapParityValidatorController() = default;

  // Context binding (safe across tab switches, reloads, and closes)
  void bindContext(Context ctx);
  void detachSession(SessionID session_id) noexcept;
  void clearContext() noexcept;

  // Dialog lifecycle
  void open();
  void close() noexcept;
  [[nodiscard]] bool isOpen() const noexcept;
  [[nodiscard]] bool isPreSaveGateOpen() const noexcept;

  // Scanning & reporting
  const Services::ParityScanReport &rescan();
  [[nodiscard]] const Services::ParityScanReport &
  getLastReport() const noexcept;

  // Undoable 1-click fixes
  Services::ParityFixResult fixIssue(uint32_t issue_id);
  Services::ParityFixResult fixAllSafe();

  /**
   * Pre-Save Parity Gate:
   * - 0 errors, 0 warnings: invokes on_proceed_save() immediately.
   * - 0 errors, warnings > 0: invokes on_proceed_save() + warning notification.
   * - error_count > 0: opens Pre-Save Gate modal ([Review Issues] /
   *   [Save Anyway] / [Cancel]) and defers save until user chooses Save Anyway.
   */
  SaveGateOutcome
  requestSaveWithParityGate(std::function<void()> on_proceed_save);

  /**
   * Handles a Pre-Save Gate decision (called automatically by render();
   * exposed for deterministic unit tests).
   */
  void handlePreSaveGateResult(UI::PreSaveGateResult result);

  // Per-frame render (renders dialog when open + always services Pre-Save Gate)
  void render();

  // Underlying validator & dialog accessors (e.g. OverlayManager wiring)
  [[nodiscard]] Services::MapParityValidator &getValidator() noexcept;
  [[nodiscard]] const Services::MapParityValidator &
  getValidator() const noexcept;
  [[nodiscard]] UI::MapParityValidatorDialog &getDialog() noexcept;
  [[nodiscard]] const UI::MapParityValidatorDialog &getDialog() const noexcept;

  [[nodiscard]] static std::string
  buildFormatSummary(const Domain::ChunkedMap *map,
                     const Domain::ClientVersion *client = nullptr);

private:
  [[nodiscard]] const Domain::ItemDefinitionStore *
  resolveCatalog() const noexcept;
  [[nodiscard]] uint64_t resolveCatalogEpoch() const noexcept;
  void emitNotification(Core::NotificationLevel level,
                        std::string_view message) const;
  void notifyFixApplied(const Services::ParityFixResult &result,
                        std::string_view success_message);
  void cancelPendingSaveGate() noexcept;

  Context ctx_{};
  SessionID bound_session_id_ = 0;
  Services::MapParityValidator owned_validator_{};
  UI::MapParityValidatorDialog owned_dialog_{};
  std::function<void()> pending_save_callback_;
};

} // namespace Presentation
} // namespace MapEditor
