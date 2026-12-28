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
  using NotifyCallback =
      std::function<void(Core::NotificationLevel, std::string_view)>;
  using MapMutatedCallback =
      std::function<void(SessionID, std::span<const Domain::Position>, bool)>;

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
    NotifyCallback on_notify;
    MapMutatedCallback on_map_mutated;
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

  // Per-frame render (renders Map Diagnostics window only when open)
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

  LiveContextProvider live_context_provider_;
  Callbacks callbacks_{};

  SessionID last_session_id_ = 0;
  uint64_t last_scanned_map_instance_id_ = 0;

  Services::MapParityValidator validator_{};
  UI::MapParityValidatorDialog dialog_{};
};

} // namespace Presentation
} // namespace MapEditor
