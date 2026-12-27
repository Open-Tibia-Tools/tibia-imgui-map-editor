#pragma once

#include "Services/Map/MapParityTypes.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace MapEditor::UI {

struct PreSaveGateSummary {
  std::string map_name;
  std::string format_summary;
  size_t error_count = 0;
  size_t warning_count = 0;
  size_t fixable_count = 0;
  std::vector<Services::ParityIssue> top_errors;
};

enum class PreSaveGateResult : uint8_t {
  None = 0,
  ReviewIssues = 1,
  SaveAnyway = 2,
  Cancel = 3,
};

/**
 * Pure ImGui modal for the Pre-Save Parity Gate warning displayed when a map
 * has critical server parity errors before saving.
 *
 * Uses Pattern A right-aligned equal-width CTA ordering:
 *   [Review Issues] [Save Anyway] [Cancel]
 */
class PreSaveParityGateModal {
public:
  PreSaveParityGateModal() = default;

  void open(PreSaveGateSummary summary);
  void close() noexcept;
  void reset() noexcept { close(); }

  [[nodiscard]] bool isOpen() const noexcept {
    return is_open_ || should_open_;
  }
  [[nodiscard]] const PreSaveGateSummary &getSummary() const noexcept {
    return summary_;
  }

  [[nodiscard]] PreSaveGateResult render();

private:
  bool should_open_ = false;
  bool is_open_ = false;
  std::string pending_close_title_;
  PreSaveGateSummary summary_;
};

} // namespace MapEditor::UI
