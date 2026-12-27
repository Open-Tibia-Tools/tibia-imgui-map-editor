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
constexpr ImGuiWindowFlags kPopupFlags =
    ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize;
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
  if (pending_close_title_ == active_popup_title_) {
    pending_close_title_.clear();
  }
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
  if (pending_close_title_ == active_popup_title_) {
    pending_close_title_.clear();
  }
  should_open_ = true;
  focus_input_ = true;
  user_edited_ = false;
  submit_attempted_ = false;
}

void RuleNameDialog::reset() noexcept {
  if (is_open_ && !active_popup_title_.empty()) {
    pending_close_title_ = active_popup_title_;
  }
  should_open_ = false;
  is_open_ = false;
  focus_input_ = false;
  user_edited_ = false;
  submit_attempted_ = false;
  old_name_.clear();
  initial_name_.clear();
  input_buf_[0] = '\0';
  active_popup_title_.clear();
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
  Utils::drainPendingPopupModalClose(pending_close_title_, kPopupFlags);

  if (!should_open_ && !is_open_) {
    return {};
  }

  Result result{};
  result.mode = mode_;
  result.old_name = old_name_;

  if (should_open_) {
    ImGui::OpenPopup(active_popup_title_.c_str());
    should_open_ = false;
    is_open_ = true;
  }

  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(kMinModalWidth, 0.0f),
                                      ImVec2(kMaxModalWidth, kMaxModalHeight));

  if (ImGui::BeginPopupModal(active_popup_title_.c_str(), nullptr, kPopupFlags)) {
    const ImGuiStyle &style = ImGui::GetStyle();
    const float max_wrap_w =
        std::max(320.0f, kMaxModalWidth - style.WindowPadding.x * 2.0f);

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
    const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
    const float frame_h = ImGui::GetFrameHeight();
    const char *confirm_label =
        (mode_ == Mode::SaveAs) ? (ICON_FA_FLOPPY_DISK " Save")
                                : (ICON_FA_PEN " Rename");
    constexpr const char *kCancelLabel = ICON_FA_XMARK " Cancel";
    const float btn_w = std::max(
        104.0f, std::max(ImGui::CalcTextSize(confirm_label).x,
                         ImGui::CalcTextSize(kCancelLabel).x) +
                    pad_x);
    const float gap = style.ItemSpacing.x;
    const float total_w = btn_w * 2.0f + gap;
    const float start_x =
        std::max(0.0f, ImGui::GetContentRegionAvail().x - total_w);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

    const auto commit = [&]() {
      result.status = Status::Confirmed;
      result.new_name.assign(trimmed);
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    };

    ImGui::BeginDisabled(!validation.ok);
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
    if (ImGui::Button(confirm_label, ImVec2(btn_w, frame_h)) && validation.ok) {
      commit();
    }
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    if (!validation.ok) {
      const char *disabled_tip =
          defer_initial_save_as_error && !trimmed.empty()
              ? "Enter a new name to save a copy"
              : (validation.error.empty() ? "Enter a valid rule set name"
                                          : validation.error.c_str());
      Utils::SetTooltipOnHover(disabled_tip,
                               ImGuiHoveredFlags_AllowWhenDisabled);
    }

    ImGui::SameLine(0.0f, gap);

    if (ImGui::Button(kCancelLabel, ImVec2(btn_w, frame_h))) {
      result.status = Status::Cancelled;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }
    Utils::SetTooltipOnHover("Cancel (Esc)");

    if (submitted && validation.ok && result.status == Status::None) {
      commit();
    } else if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
               ImGui::IsKeyPressed(ImGuiKey_Escape) &&
               result.status == Status::None) {
      result.status = Status::Cancelled;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }

    ImGui::EndPopup();
  } else if (is_open_) {
    is_open_ = false;
    result.status = Status::Cancelled;
  }

  return result;
}

} // namespace MapEditor::UI::Dialogs
