#pragma once

#include "Core/INotificationSink.h"
#include "Domain/Position.h"
#include "Services/Map/MapParityTypes.h"
#include "Services/Map/MapParityValidator.h"
#include "UI/Dialogs/MapParityValidatorDialog.h"
#include "UI/Dialogs/PreSaveParityGateModal.h"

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
 * Value-storable Presentation controller owning MapParityValidator,
 * MapParityValidatorDialog, and PreSaveParityGateModal.
 *
 * Resolves live map/catalog/client/history pointers on demand via
 * LiveContextProvider so client reloads, version switches, or tab mutations can
 * never dereference stale raw pointers.
 */
class MapParityValidatorController {
public:
  using SessionID = uint64_t;
  using JumpCallback = std::function<void(const Domain::Position &)>;
  using NotifyCallback =
      std::function<void(Core::NotificationLevel, std::string_view)>;
  using MapMutatedCallback =
      std::function<void(SessionID, std::span<const Domain::Position>, bool)>;
  using FocusSessionCallback = std::function<void(SessionID)>;

  struct LiveContext {
    SessionID session_id = 0;
    Domain::ChunkedMap *map = nullptr;
    std::string map_name;
    const Domain::ItemDefinitionStore *catalog = nullptr;
    uint64_t catalog_epoch = 0;
    const Domain::ClientVersion *client_version = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    Services::ViewSettings *view_settings = nullptr;
  };

  struct Callbacks {
    JumpCallback on_jump_to_pos;
    NotifyCallback on_notify;
    MapMutatedCallback on_map_mutated;
    FocusSessionCallback on_focus_session;
  };

  using LiveContextProvider = std::function<LiveContext()>;

  MapParityValidatorController() = default;

  // Startup wiring (live provider + callbacks; never caches transient pointers)
  void setLiveContextProvider(LiveContextProvider provider);
  void setCallbacks(Callbacks callbacks);

  // Session lifecycle notifications
  void onSessionChanged(SessionID active_session_id);
  void detachSession(SessionID session_id) noexcept;
  void resetSessionState() noexcept;

  // Dialog lifecycle
  void open();
  void close() noexcept;
  [[nodiscard]] bool isOpen() const noexcept { return dialog_.isOpen(); }
  [[nodiscard]] bool isPreSaveGateOpen() const noexcept {
    return pre_save_gate_modal_.isOpen();
  }

  // Scanning & reporting
  const Services::ParityScanReport &rescan();
  [[nodiscard]] const Services::ParityScanReport &
  getLastReport() const noexcept {
    return validator_.getLastReport();
  }
  [[nodiscard]] uint64_t getLastScannedMapInstanceId() const noexcept {
    return last_scanned_map_instance_id_;
  }

  // Undoable 1-click fixes
  Services::ParityFixResult fixIssue(uint32_t issue_id);
  Services::ParityFixResult fixAllSafe();

  /**
   * Pre-Save Parity Gate for the active session (resolved live):
   * - 0 errors, 0 warnings: invokes on_proceed_save() immediately.
   * - 0 errors, warnings > 0: emits warning + invokes on_proceed_save().
   * - error_count > 0: opens Pre-Save Gate modal and invokes on_proceed_save()
   *   only on SaveAnyway, or on_cancel_save() on Cancel / ReviewIssues / detach.
   */
  SaveGateOutcome
  requestSaveWithParityGate(std::function<void()> on_proceed_save,
                            std::function<void()> on_cancel_save = {});

  /**
   * Pre-Save Parity Gate for an explicit target session (active or inactive).
   * Inactive sessions are scanned without clobbering the active tab's cache.
   */
  SaveGateOutcome
  requestSaveWithParityGateFor(const LiveContext &target,
                               std::function<void()> on_proceed_save,
                               std::function<void()> on_cancel_save = {});

  /**
   * Handles a Pre-Save Gate decision (called automatically by render();
   * exposed for deterministic unit tests).
   */
  void handlePreSaveGateResult(UI::PreSaveGateResult result);

  // Per-frame render (renders validator window when open + services Pre-Save Gate)
  void render();

  // Direct value-owned collaborators
  [[nodiscard]] Services::MapParityValidator &getValidator() noexcept {
    return validator_;
  }
  [[nodiscard]] const Services::MapParityValidator &
  getValidator() const noexcept {
    return validator_;
  }
  [[nodiscard]] UI::MapParityValidatorDialog &getDialog() noexcept {
    return dialog_;
  }
  [[nodiscard]] const UI::MapParityValidatorDialog &getDialog() const noexcept {
    return dialog_;
  }
  [[nodiscard]] UI::PreSaveParityGateModal &getPreSaveGateModal() noexcept {
    return pre_save_gate_modal_;
  }
  [[nodiscard]] const UI::PreSaveParityGateModal &
  getPreSaveGateModal() const noexcept {
    return pre_save_gate_modal_;
  }

  [[nodiscard]] static std::string
  buildFormatSummary(const Domain::ChunkedMap *map,
                     const Domain::ClientVersion *client = nullptr);

private:
  [[nodiscard]] LiveContext resolveLiveContext() const;
  const Services::ParityScanReport &rescanWith(const LiveContext &live);
  void emitNotification(Core::NotificationLevel level,
                        std::string_view message) const;
  void notifyFixApplied(const LiveContext &live,
                        const Services::ParityFixResult &result,
                        std::string_view success_message);
  void cancelPendingSaveGate(bool invoke_cancel) noexcept;

  LiveContextProvider live_context_provider_;
  Callbacks callbacks_{};

  SessionID last_session_id_ = 0;
  uint64_t last_scanned_map_instance_id_ = 0;
  SessionID pending_gate_session_id_ = 0;

  Services::MapParityValidator validator_{};
  UI::MapParityValidatorDialog dialog_{};
  UI::PreSaveParityGateModal pre_save_gate_modal_{};
  std::function<void()> pending_save_callback_;
  std::function<void()> pending_cancel_callback_;
};

} // namespace Presentation
} // namespace MapEditor
