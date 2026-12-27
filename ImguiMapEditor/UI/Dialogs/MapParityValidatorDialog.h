#pragma once

#include "Domain/Position.h"
#include "Services/Map/MapParityTypes.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {

enum class ParitySeverityFilter : uint8_t {
  All = 0,
  Errors = 1,
  Warnings = 2,
  Info = 3,
};

struct ParityValidatorViewModel {
  bool has_map = false;
  std::string map_name;
  std::string format_summary;
  const Services::ParityScanReport *report = nullptr;
  bool show_parity_overlay = true;
  bool pre_save_gate_open = false;
};

struct ParityValidatorCallbacks {
  std::function<void()> on_rescan;
  std::function<void(uint32_t issue_id)> on_fix_issue;
  std::function<void()> on_fix_all_safe;
  std::function<void(const Domain::Position &)> on_jump_to_pos;
  std::function<void(bool enabled)> on_toggle_parity_overlay;
  std::function<void()> on_close;
};

/**
 * Pure ImGui view for the Map Parity Validator tool window. Holds no service or
 * map pointers; operates solely on view models and callbacks. Value-storable
 * inside MapParityValidatorController.
 */
class MapParityValidatorDialog {
public:
  MapParityValidatorDialog() = default;

  void open() noexcept;
  void close() noexcept;
  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

  /**
   * Reset transient UI state (selection and filtered indices) when switching
   * tabs or detaching from a map.
   */
  void reset() noexcept;

  void render(const ParityValidatorViewModel &view,
              const ParityValidatorCallbacks &callbacks);

  // Inspection / filter helpers
  [[nodiscard]] ParitySeverityFilter getSeverityFilter() const noexcept {
    return severity_filter_;
  }
  void setSeverityFilter(ParitySeverityFilter filter) noexcept {
    severity_filter_ = filter;
  }
  [[nodiscard]] std::string_view getSearchFilter() const noexcept {
    return search_buf_.data();
  }
  void setSearchFilter(std::string_view text) noexcept;
  [[nodiscard]] uint32_t getSelectedIssueId() const noexcept {
    return selected_issue_id_;
  }
  [[nodiscard]] size_t getLastFilteredCount() const noexcept {
    return last_filtered_count_;
  }

private:
  struct PendingActions {
    std::optional<uint32_t> fix_issue_id;
    std::optional<Domain::Position> jump_to_pos;
    bool fix_all_safe = false;
    bool rescan = false;
    bool close_requested = false;
    std::optional<bool> toggle_overlay;
  };

  void rebuildFilteredIndices(const Services::ParityScanReport *report);
  void sortFilteredIndices(const Services::ParityScanReport &report);
  void renderTopBar(const ParityValidatorViewModel &view,
                    PendingActions &pending);
  void renderFilterBar(const ParityValidatorViewModel &view);
  void renderResultsTable(const ParityValidatorViewModel &view, float height,
                          PendingActions &pending);
  void renderFooter(const ParityValidatorViewModel &view,
                    PendingActions &pending);

  bool is_open_ = false;
  ParitySeverityFilter severity_filter_ = ParitySeverityFilter::All;
  std::array<char, 128> search_buf_{};
  int sort_column_ = 0; // 0=Severity, 1=Rule, 2=Location, 3=Message
  bool sort_ascending_ = false; // Severity descending (Errors first)
  uint32_t selected_issue_id_ = 0;
  size_t last_filtered_count_ = 0;
  std::vector<size_t> filtered_indices_;
};

} // namespace MapEditor::UI
