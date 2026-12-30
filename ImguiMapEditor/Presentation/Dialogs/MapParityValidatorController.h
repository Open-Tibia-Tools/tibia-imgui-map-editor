#pragma once

#include "Domain/Position.h"
#include "Services/Map/MapParityTypes.h"
#include "Services/Map/MapParityValidator.h"
#include "UI/Dialogs/MapParityValidatorDialog.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace MapEditor {
namespace Core::UserFeedback {
class IFeedbackSink;
} // namespace Core::UserFeedback
namespace Domain {
class ChunkedMap;
class ClientVersion;
class ItemDefinitionStore;
namespace History {
class HistoryManager;
} // namespace History
} // namespace Domain

namespace Presentation {

/**
 * Value-storable Presentation controller owning MapParityValidator and
 * MapParityValidatorDialog (exposed solely under Map -> Map Diagnostics...).
 *
 * Resolves live map/catalog/client/history pointers on demand via
 * LiveContextProvider so client reloads, version switches, or tab mutations can
 * never dereference stale raw pointers. Never runs background scans while closed.
 */
class MapParityValidatorController {
public:
  using SessionID = uint64_t;
  using JumpCallback = std::function<void(const Domain::Position &)>;
  using MapMutatedCallback =
      std::function<void(SessionID, std::span<const Domain::Position>, bool)>;

  static constexpr std::chrono::milliseconds kDefaultFrameBudget{12};

  struct LiveContext {
    SessionID session_id = 0;
    Domain::ChunkedMap *map = nullptr;
    std::string map_name;
    const Domain::ItemDefinitionStore *catalog = nullptr;
    uint64_t catalog_epoch = 0;
    const Domain::ClientVersion *client_version = nullptr;
    Domain::History::HistoryManager *history = nullptr;
  };

  struct Callbacks {
    JumpCallback on_jump_to_pos;
    MapMutatedCallback on_map_mutated;
  };

  using LiveContextProvider = std::function<LiveContext()>;

  MapParityValidatorController() = default;

  // Startup wiring (live provider + callbacks; never caches transient pointers)
  void setLiveContextProvider(LiveContextProvider provider);
  void setCallbacks(Callbacks callbacks);
  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *sink) noexcept {
    feedback_sink_ = sink;
  }

  // Session lifecycle notifications
  void onSessionChanged(SessionID active_session_id);
  void detachSession(SessionID session_id) noexcept;
  void resetSessionState() noexcept;

  // Dialog lifecycle
  void open();
  void close() noexcept;
  [[nodiscard]] bool isOpen() const noexcept { return dialog_.isOpen(); }

  // Per-frame incremental scan progression (called from Application::update)
  void processFrame(
      std::chrono::steady_clock::duration budget = kDefaultFrameBudget);

  // Scanning & reporting
  void startRescan(
      std::chrono::steady_clock::duration initial_budget = kDefaultFrameBudget);
  void stopScan() noexcept;
  [[nodiscard]] bool isScanning() const noexcept {
    return validator_.isScanning();
  }
  [[nodiscard]] Services::ParityScanProgress getScanProgress() const noexcept {
    return validator_.getScanProgress();
  }

  const Services::ParityScanReport &rescan();
  [[nodiscard]] const Services::ParityScanReport &
  getLastReport() const noexcept {
    return validator_.getLastReport();
  }

  // Undoable 1-click fixes
  Services::ParityFixResult fixIssue(uint32_t issue_id);
  Services::ParityFixResult fixAllSafe();

  // Per-frame render (renders Map Diagnostics window only when open)
  void render();

  // Direct value-owned collaborators
  [[nodiscard]] UI::MapParityValidatorDialog &getDialog() noexcept {
    return dialog_;
  }
  [[nodiscard]] const UI::MapParityValidatorDialog &getDialog() const noexcept {
    return dialog_;
  }

  [[nodiscard]] static std::string
  buildFormatSummary(const Domain::ChunkedMap *map,
                     const Domain::ClientVersion *client = nullptr);

private:
  [[nodiscard]] LiveContext resolveLiveContext() const;
  const Services::ParityScanReport &
  startRescanWith(const LiveContext &live,
                  std::chrono::steady_clock::duration initial_budget);
  const Services::ParityScanReport &rescanSyncWith(const LiveContext &live);
  void notifyFixApplied(const LiveContext &live,
                        const Services::ParityFixResult &result,
                        std::string_view success_message);

  LiveContextProvider live_context_provider_;
  Callbacks callbacks_{};
  Core::UserFeedback::IFeedbackSink *feedback_sink_ = nullptr;

  SessionID last_session_id_ = 0;
  uint64_t active_map_instance_id_ = 0;
  uint64_t last_scanned_map_instance_id_ = 0;
  uint64_t scanning_map_instance_id_ = 0;
  uint64_t stopped_map_instance_id_ = 0;
  uint64_t scanning_catalog_epoch_ = 0;
  bool stepped_this_frame_ = false;

  Services::MapParityValidator validator_{};
  UI::MapParityValidatorDialog dialog_{};
};

} // namespace Presentation
} // namespace MapEditor
