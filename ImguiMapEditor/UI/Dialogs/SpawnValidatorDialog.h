#pragma once

#include "Core/ScopedOwnerToken.h"
#include "Domain/Position.h"
#include "Services/Map/SpawnValidatorService.h"
#include "Services/Map/SpawnValidatorTask.h"
#include "UI/Utils/UIUtils.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace MapEditor::Core::UserFeedback {
class IFeedbackSink;
} // namespace MapEditor::Core::UserFeedback

namespace MapEditor::Domain {
class ChunkedMap;
struct Creature;
struct Spawn;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::UI {

/**
 * Value-member friendly modal/tool window for validating spawns and creatures
 * across the active map (1:1 Redux SpawnValidatorWindow parity) with
 * non-blocking chunk-sliced scanning and inline determinate progress + [Stop].
 */
class SpawnValidatorDialog {
public:
  struct Context {
    Domain::ChunkedMap *map = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    uint64_t session_id = 0;
    bool read_only = false;
    Core::UserFeedback::IFeedbackSink *feedback_sink = nullptr;
    std::function<void(const Domain::Position &)> on_jump_to_pos;
    std::function<void(Domain::Spawn *, const Domain::Position &)> on_edit_spawn;
    std::function<void(Domain::Creature *, const std::string &,
                       const Domain::Position &)>
        on_edit_creature;
    std::function<void(std::span<const Domain::Position>)> on_tiles_mutated;
  };

  SpawnValidatorDialog() = default;

  void open(bool auto_scan = true);
  void close();
  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

  /**
   * Clear transient scan state when switching tabs or closing maps.
   */
  void detachMap();
  void detachSession(uint64_t session_id);
  void resetSessionState();

  /**
   * Start or advance the chunk-sliced spawn scan within a bounded budget.
   */
  void startScan(
      const Context &ctx,
      std::chrono::steady_clock::duration initial_budget =
          Services::SpawnValidatorTask::kDefaultStepBudget);
  void processFrame(
      std::chrono::steady_clock::duration budget =
          Services::SpawnValidatorTask::kDefaultStepBudget);
  void stopScan();
  void setAutoStepInRender(bool enabled) noexcept {
    auto_step_in_render_ = enabled;
  }

  [[nodiscard]] bool isScanning() const noexcept {
    return scan_task_.isRunning();
  }
  [[nodiscard]] Services::SpawnScanProgress getScanProgress() const noexcept {
    return scan_task_.getProgress();
  }

  void render(const Context &ctx);

private:
  struct PendingActions {
    std::optional<Domain::Position> jump_to_pos;
    std::optional<uint32_t> edit_issue_id;
    std::optional<uint32_t> fix_time_issue_id;
    std::optional<uint32_t> remove_issue_id;
    bool fix_all_filtered_times = false;
    bool remove_all_filtered = false;
    bool resort = false;
    bool rescan = false;
    bool stop_scan = false;
    bool close_requested = false;
  };

  void runScan(const Context &ctx);
  void sortIssues();
  [[nodiscard]] std::vector<const Services::SpawnIssue *>
  collectFilteredIssues() const;
  [[nodiscard]] const Services::SpawnIssue *
  findIssueById(uint32_t id) const noexcept;
  [[nodiscard]] const Services::SpawnIssue *findSelectedIssue() const noexcept;

  void editIssue(const Context &ctx, const Services::SpawnIssue &issue);
  void removeIssue(const Context &ctx, const Services::SpawnIssue &issue);
  void fixSpawntimeIssue(const Context &ctx, const Services::SpawnIssue &issue);
  void fixAllFilteredTimes(
      const Context &ctx,
      const std::vector<const Services::SpawnIssue *> &filtered);
  void requestRemoveAllFiltered(
      const Context &ctx,
      const std::vector<const Services::SpawnIssue *> &filtered);
  void executeRemoveAll(
      Domain::ChunkedMap *map, Domain::History::HistoryManager *history,
      const Services::ClientDataService *client_data, uint64_t session_id,
      const std::function<void(std::span<const Domain::Position>)>
          &on_tiles_mutated,
      Core::UserFeedback::IFeedbackSink *feedback_sink,
      const std::vector<Services::SpawnIssue> &batch);
  void applyPendingActions(const Context &ctx, const PendingActions &pending);
  void renderScanProgressBar(bool read_only, PendingActions &pending);
  void renderLeftColumn(
      const Context &ctx,
      const std::vector<const Services::SpawnIssue *> &filtered, float height,
      PendingActions &pending);
  void renderResultsTable(
      const std::vector<const Services::SpawnIssue *> &filtered, float height,
      bool read_only, PendingActions &pending);
  void renderFooter(
      const Context &ctx,
      const std::vector<const Services::SpawnIssue *> &filtered,
      PendingActions &pending);

  bool is_open_ = false;
  bool pending_auto_scan_ = false;
  bool has_scanned_ = false;
  bool scan_stopped_ = false;
  bool auto_step_in_render_ = true;
  bool stepped_this_frame_ = false;
  uint64_t session_id_ = 0;
  const Domain::ChunkedMap *last_map_ = nullptr;
  const Services::ClientDataService *last_client_data_ = nullptr;

  Services::SpawnValidationSettings settings_;
  Services::SpawnValidatorTask scan_task_;
  std::vector<Services::SpawnIssue> issues_;
  uint32_t selected_issue_id_ = 0;

  int kind_filter_ = 0; // 0 = All, 1 = Monsters, 2 = NPCs
  std::array<char, 128> search_buf_{};
  int sort_column_ = 0;
  bool sort_ascending_ = true;

  Core::ScopedOwner feedback_owner_;
  bool remove_all_confirm_pending_ = false;
  Utils::DialogEscapeGuard escape_guard_{};
};

} // namespace MapEditor::UI
