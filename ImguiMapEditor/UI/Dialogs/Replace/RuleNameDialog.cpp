#include "UI/Dialogs/Replace/RuleNameDialog.h"

#include "Domain/Replace/ReplaceTypes.h"
#include "IO/ReplaceRulesTomlCodec.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstring>
#include <format>
#include <imgui.h>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
constexpr ImGuiWindowFlags kPopupFlags = Utils::kWorkDialogWindowFlags |
                                         ImGuiWindowFlags_AlwaysAutoResize |
                                         ImGuiWindowFlags_NoResize;
constexpr float kMinModalWidth = 380.0f;
constexpr float kMaxModalWidth = 520.0f;
constexpr float kMaxModalHeight = 340.0f;

void copyIntoBuffer(std::string_view src, char *dst, size_t cap) noexcept {
  if (!dst || cap == 0u) {
    return;
  }
  const size_t n = std::min(src.size(), cap - 1u);
  if (n > 0u) {
    std::memcpy(dst, src.data(), n);
  }
  dst[n] = '\0';
}

[[nodiscard]] Services::Replace::RuleSetNameValidation
fallbackValidateName(std::string_view raw) {
  const std::string_view trimmed = MapEditor::Utils::trimAsciiWhitespace(raw);
  if (trimmed.empty()) {
    return {.ok = false, .error = "Rule set name cannot be empty."};
  }
  if (trimmed.size() > Domain::Replace::kMaxRuleSetNameLength) {
    return {.ok = false,
            .error = std::format("Name cannot exceed {} characters.",
                                 Domain::Replace::kMaxRuleSetNameLength)};
  }
  if (!IO::ReplaceRulesTomlCodec::isValidRuleSetName(trimmed)) {
    return {.ok = false,
            .error = "Use only letters, digits, spaces, '-' or '_'."};
  }
  return {.ok = true, .error = {}};
}

} // namespace

void RuleNameDialog::openSaveAs(std::string_view initial_name) {
  mode_ = Mode::SaveAs;
  old_name_.clear();
  initial_name_.assign(MapEditor::Utils::trimAsciiWhitespace(initial_name));
  copyIntoBuffer(initial_name, input_buf_.data(), input_buf_.size());
  active_popup_title_ = "Save Rule Set As###RuleNameDialog";
  escape_guard_.reset();
  should_open_ = true;
  focus_input_ = true;
  user_edited_ = false;
  submit_attempted_ = false;
}

void RuleNameDialog::openRename(std::string_view existing_name) {
  mode_ = Mode::Rename;
  old_name_.assign(existing_name);
  initial_name_.assign(MapEditor::Utils::trimAsciiWhitespace(existing_name));
  copyIntoBuffer(existing_name, input_buf_.data(), input_buf_.size());
  active_popup_title_ = "Rename Rule Set###RuleNameDialog";
  escape_guard_.reset();
  should_open_ = true;
  focus_input_ = true;
  user_edited_ = false;
  submit_attempted_ = false;
}

void RuleNameDialog::reset() noexcept {
  should_open_ = false;
  is_open_ = false;
  focus_input_ = false;
  user_edited_ = false;
  submit_attempted_ = false;
  old_name_.clear();
  initial_name_.clear();
  input_buf_[0] = '\0';
  active_popup_title_.clear();
  escape_guard_.reset();
}

Services::Replace::RuleSetNameValidation
RuleNameDialog::validateCurrent(const NameValidator &validator) const {
  const std::string_view candidate =
      MapEditor::Utils::trimAsciiWhitespace(input_buf_.data());
  const std::optional<std::string_view> ignore =
      (mode_ == Mode::Rename && !old_name_.empty())
          ? std::optional<std::string_view>{old_name_}
          : std::nullopt;
  if (validator) {
    return validator(candidate, ignore);
  }
  return fallbackValidateName(candidate);
}

RuleNameDialog::Result RuleNameDialog::render(const NameValidator &validator) {
  if (!should_open_ && !is_open_) {
    return {};
  }

  Result result{};
  result.mode = mode_;
  result.old_name = old_name_;

  const bool just_opened = should_open_;
  if (should_open_) {
    should_open_ = false;
    is_open_ = true;
  }

  const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
  Utils::prepareCenteredDialogWindow(ImVec2(0.0f, 0.0f), just_opened,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(
      ImVec2(kMinModalWidth * dpi, 0.0f),
      ImVec2(kMaxModalWidth * dpi, kMaxModalHeight * dpi));

  if (ImGui::Begin(active_popup_title_.c_str(), nullptr, kPopupFlags)) {
    const ImGuiStyle &style = ImGui::GetStyle();
    const float max_wrap_w =
        std::max(320.0f * dpi, kMaxModalWidth * dpi - style.WindowPadding.x * 2.0f);

    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + max_wrap_w);
    if (mode_ == Mode::SaveAs) {
      ImGui::TextUnformatted("Enter a name for the saved rule set:");
    } else {
      std::array<char, 160> prompt{};
      const auto pr = std::format_to_n(prompt.data(), prompt.size() - 1u,
                                       "Rename rule set \"{}\" to:", old_name_);
      *pr.out = '\0';
      ImGui::TextUnformatted(prompt.data(), pr.out);
    }
    ImGui::PopTextWrapPos();

    ImGui::Spacing();
    if (focus_input_) {
      ImGui::SetKeyboardFocusHere();
      focus_input_ = false;
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool submitted = ImGui::InputTextWithHint(
        "##RuleSetNameInput", "e.g. Forest Cleanup", input_buf_.data(),
        input_buf_.size(),
        ImGuiInputTextFlags_EnterReturnsTrue |
            ImGuiInputTextFlags_AutoSelectAll);
    if (ImGui::IsItemEdited()) {
      user_edited_ = true;
    }

    const std::string_view trimmed =
        MapEditor::Utils::trimAsciiWhitespace(input_buf_.data());
    if (trimmed != initial_name_) {
      user_edited_ = true;
    }
    const auto validation = validateCurrent(validator);
    if (submitted && !validation.ok) {
      submit_attempted_ = true;
    }

    const bool defer_initial_save_as_error =
        (mode_ == Mode::SaveAs) && !user_edited_ && !submit_attempted_ &&
        !validation.ok;

    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      std::array<char, 48> len_buf{};
      *std::format_to_n(len_buf.data(), len_buf.size() - 1u, "{} / {} chars",
                        trimmed.size(), Domain::Replace::kMaxRuleSetNameLength)
           .out = '\0';
      ImGui::TextColored(
          trimmed.size() > Domain::Replace::kMaxRuleSetNameLength
              ? SC::DangerText()
              : SC::MutedText(),
          "%s", len_buf.data());

      if (defer_initial_save_as_error) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + max_wrap_w);
        if (!trimmed.empty()) {
          ImGui::TextColored(SC::InfoText(),
                             "Enter a new name to save a copy.");
        } else {
          ImGui::TextColored(SC::MutedText(),
                             "Enter a name to save this rule set.");
        }
        ImGui::PopTextWrapPos();
      } else if (!validation.ok && !validation.error.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + max_wrap_w);
        ImGui::TextColored(SC::DangerText(), "%s", validation.error.c_str());
        ImGui::PopTextWrapPos();
      }
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Pattern A right-aligned equal-width cluster: [Save]/[Rename] [Cancel]
    const char *confirm_label =
        (mode_ == Mode::SaveAs) ? (ICON_FA_FLOPPY_DISK " Save")
                                : (ICON_FA_PEN " Rename");
    const std::string_view disabled_tip =
        defer_initial_save_as_error && !trimmed.empty()
            ? std::string_view("Enter a new name to save a copy")
            : (validation.error.empty()
                   ? std::string_view("Enter a valid rule set name")
                   : std::string_view(validation.error));
    const std::array<Utils::ModalButtonSpec, 2> footer_buttons{{
        {
            .label = confirm_label,
            .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
            .disabled = !validation.ok,
            .enabled_tooltip = (mode_ == Mode::SaveAs)
                                   ? "Save rule set (Enter)"
                                   : "Rename rule set (Enter)",
            .disabled_tooltip = disabled_tip,
        },
        {
            .label = ICON_FA_XMARK " Cancel",
            .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
            .enabled_tooltip = "Cancel (Esc)",
        },
    }};

    const auto commit = [&]() {
      result.status = Status::Confirmed;
      result.new_name.assign(trimmed);
      is_open_ = false;
      escape_guard_.reset();
    };

    const int clicked =
        Utils::renderPatternAFooter(footer_buttons, nullptr, 104.0f);
    if (clicked == 0 && validation.ok) {
      commit();
    } else if (clicked == 1) {
      result.status = Status::Cancelled;
      is_open_ = false;
      escape_guard_.reset();
    }

    const bool popup_blocking =
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const bool esc_cancel = escape_guard_.consumeEscapeIfSafe();
    if (!ImGui::IsWindowAppearing() && !popup_blocking && submitted &&
        validation.ok && result.status == Status::None) {
      commit();
    } else if (esc_cancel && result.status == Status::None) {
      result.status = Status::Cancelled;
      is_open_ = false;
      escape_guard_.reset();
    }
  }
  ImGui::End();

  return result;
}

} // namespace MapEditor::UI::Dialogs
