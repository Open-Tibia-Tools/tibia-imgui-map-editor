#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class SpriteManager;
} // namespace MapEditor::Services

namespace MapEditor::UI::Dialogs {

/**
 * Modal editor for per-target replacement probabilities of a single rule row.
 * Uses CTA-First Pattern A footer: [Apply] [Distribute Evenly] [Cancel].
 */
class RuleChanceDialog {
public:
  enum class Status : uint8_t {
    None = 0,
    Applied = 1,
    Cancelled = 2,
  };

  struct Result {
    Status status = Status::None;
    size_t row = 0u;
    std::vector<int32_t> probabilities;
  };

  RuleChanceDialog() = default;
  ~RuleChanceDialog() = default;

  void open(size_t row, const Domain::Replace::RuleGroup &group);
  void reset() noexcept;

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

  [[nodiscard]] Result
  render(const Domain::ItemDefinitionStore *item_store,
         Services::SpriteManager *sprite_manager);

private:
  [[nodiscard]] int32_t sumOfOthers(size_t exclude_idx) const noexcept;
  [[nodiscard]] int32_t totalProbability() const noexcept;
  void distributeEvenly();

  bool should_open_ = false;
  bool is_open_ = false;
  size_t row_ = 0u;
  std::vector<uint16_t> target_ids_;
  std::vector<int32_t> probabilities_;
  std::string pending_close_title_;
};

} // namespace MapEditor::UI::Dialogs
