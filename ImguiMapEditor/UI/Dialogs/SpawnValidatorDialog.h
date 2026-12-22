#pragma once

#include "Domain/Position.h"
#include "Services/Map/SpawnValidatorService.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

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
 * across the active map (1:1 Redux SpawnValidatorWindow parity).
 */
class SpawnValidatorDialog {
public:
  struct Context {
    Domain::ChunkedMap *map = nullptr;
    Domain::History::HistoryManager *history = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    std::function<void(const Domain::Position &)> on_jump_to_pos;
    std::function<void(Domain::Spawn *, const Domain::Position &)> on_edit_spawn;
    std::function<void(Domain::Creature *, const std::string &,
                       const Domain::Position &)>
        on_edit_creature;
    std::function<void(std::span<const Domain::Position>)> on_tiles_mutated;
    std::function<void(int, const std::string &)> on_notify;
  };

  SpawnValidatorDialog() = default;

  void open(bool auto_scan = true);
  void close();
  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

  /**
   * Clear transient scan state when switching tabs or closing maps.
   */
  void detachMap();

  void render(const Context &ctx);

private:
  void runScan(const Context &ctx);
  void sortIssues();
  [[nodiscard]] std::vector<const Services::SpawnIssue *>
  collectFilteredIssues() const;
  [[nodiscard]] const Services::SpawnIssue *findSelectedIssue() const noexcept;

  void jumpToIssue(const Context &ctx, const Services::SpawnIssue &issue) const;
  void editIssue(const Context &ctx, const Services::SpawnIssue &issue);
  void removeIssue(const Context &ctx, const Services::SpawnIssue &issue);
  void fixSpawntimeIssue(const Context &ctx, const Services::SpawnIssue &issue);
  void fixAllFilteredTimes(
      const Context &ctx,
      const std::vector<const Services::SpawnIssue *> &filtered);
  void renderLeftColumn(
      const Context &ctx,
      const std::vector<const Services::SpawnIssue *> &filtered,
      float height);
  void renderResultsTable(
      const Context &ctx,
      const std::vector<const Services::SpawnIssue *> &filtered,
      float height);
  void renderFooter(
      const Context &ctx,
      const std::vector<const Services::SpawnIssue *> &filtered);

  bool is_open_ = false;
  bool pending_auto_scan_ = false;
  bool has_scanned_ = false;
  const Domain::ChunkedMap *last_map_ = nullptr;

  Services::SpawnValidationSettings settings_;
  std::vector<Services::SpawnIssue> issues_;
  uint32_t selected_issue_id_ = 0;

  int kind_filter_ = 0; // 0 = All, 1 = Monsters, 2 = NPCs
  char search_buf_[128] = {};
  int sort_column_ = 0;
  bool sort_ascending_ = true;

  ConfirmationDialog confirm_remove_all_;
  std::vector<Services::SpawnIssue> pending_remove_all_;
};

} // namespace MapEditor::UI
