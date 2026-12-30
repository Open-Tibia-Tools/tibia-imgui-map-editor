#pragma once

#include "Services/Replace/ReplaceRulesStore.h"
#include "UI/Utils/UIUtils.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor::UI::Dialogs {

/**
 * Modal dialog for "Save Rule Set As" and "Rename Rule Set".
 * Enforces shared name validation (<= 64 chars, allowed characters, collision
 * check) and CTA-First Pattern A footer: [Save]/[Rename] [Cancel].
 */
class RuleNameDialog {
public:
  enum class Mode : uint8_t {
    SaveAs = 0,
    Rename = 1,
  };

  enum class Status : uint8_t {
    None = 0,
    Confirmed = 1,
    Cancelled = 2,
  };

  struct Result {
    Status status = Status::None;
    Mode mode = Mode::SaveAs;
    std::string old_name;
    std::string new_name;
  };

  using NameValidator = std::function<Services::Replace::RuleSetNameValidation(
      std::string_view candidate,
      std::optional<std::string_view> ignore_existing)>;

  RuleNameDialog() = default;
  ~RuleNameDialog() = default;

  void openSaveAs(std::string_view initial_name = {});
  void openRename(std::string_view existing_name);
  void reset() noexcept;

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] Mode getMode() const noexcept { return mode_; }

  [[nodiscard]] Result render(const NameValidator &validator = {});

private:
  [[nodiscard]] Services::Replace::RuleSetNameValidation
  validateCurrent(const NameValidator &validator) const;

  bool should_open_ = false;
  bool is_open_ = false;
  bool focus_input_ = false;
  bool user_edited_ = false;
  bool submit_attempted_ = false;
  Mode mode_ = Mode::SaveAs;
  std::string old_name_;
  std::string initial_name_;
  std::array<char, 128> input_buf_{};
  std::string active_popup_title_;
  Utils::DialogEscapeGuard escape_guard_{};
};

} // namespace MapEditor::UI::Dialogs
