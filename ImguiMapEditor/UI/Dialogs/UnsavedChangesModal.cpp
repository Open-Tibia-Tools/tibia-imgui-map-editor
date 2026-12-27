#include "UI/Dialogs/UnsavedChangesModal.h"

#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <utility>

namespace MapEditor {
namespace UI {

namespace {
namespace SC = SemanticColors;

constexpr ImGuiWindowFlags kModalFlags =
    ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove;
} // namespace

UnsavedChangesModal::UnsavedChangesModal(std::string popup_id)
    : popup_id_(popup_id.empty() ? std::string("###UnsavedChangesModal")
                                 : std::move(popup_id)) {}

void UnsavedChangesModal::setPopupId(std::string popup_id) {
  popup_id_ = popup_id.empty() ? std::string("###UnsavedChangesModal")
                               : std::move(popup_id);
}

std::string UnsavedChangesModal::buildPopupTitle() const {
  const std::string_view effective_title =
      title_.empty() ? std::string_view("Unsaved Changes")
                     : std::string_view(title_);
  if (popup_id_.starts_with("###")) {
    return std::format("{}{}", effective_title, popup_id_);
  }
  return std::format("{}###{}", effective_title, popup_id_);
}

void UnsavedChangesModal::show(const std::string &map_name) {
  showCustom("Unsaved Changes",
             std::format("The map \"{}\" has unsaved changes.", map_name),
             "Do you want to save before closing?");
}

void UnsavedChangesModal::showCustom(std::string_view title,
                                     std::string_view message,
                                     std::string_view detail_line) {
  title_.assign(title.empty() ? std::string_view("Unsaved Changes") : title);
  message_.assign(message);
  detail_line_.assign(detail_line);
  active_popup_title_ = buildPopupTitle();
  if (pending_close_title_ == active_popup_title_) {
    pending_close_title_.clear();
  }
  should_open_ = true;
}

void UnsavedChangesModal::reset() noexcept {
  if (is_open_ && !active_popup_title_.empty()) {
    pending_close_title_ = active_popup_title_;
  }
  should_open_ = false;
  is_open_ = false;
  message_.clear();
  detail_line_.clear();
  active_popup_title_.clear();
}

UnsavedChangesModal::Result UnsavedChangesModal::render() {
  Utils::drainPendingPopupModalClose(pending_close_title_, kModalFlags);

  if (!should_open_ && !is_open_) {
    return Result::None;
  }

  Result result = Result::None;

  if (active_popup_title_.empty()) {
    active_popup_title_ = buildPopupTitle();
  }

  if (should_open_) {
    ImGui::OpenPopup(active_popup_title_.c_str());
    should_open_ = false;
    is_open_ = true;
  }

  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

  if (ImGui::BeginPopupModal(active_popup_title_.c_str(), nullptr,
                             kModalFlags)) {
    ImGui::TextColored(SC::WarningText(), ICON_FA_TRIANGLE_EXCLAMATION);
    ImGui::SameLine();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 420.0f);
    ImGui::TextUnformatted(message_.data(), message_.data() + message_.size());
    ImGui::PopTextWrapPos();

    if (!detail_line_.empty()) {
      ImGui::Spacing();
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 440.0f);
      ImGui::TextUnformatted(detail_line_.data(),
                             detail_line_.data() + detail_line_.size());
      ImGui::PopTextWrapPos();
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Pattern A right-aligned equal-width cluster: [Save] [Discard] [Cancel]
    const ImGuiStyle &style = ImGui::GetStyle();
    const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
    constexpr const char *kSaveLabel = ICON_FA_FLOPPY_DISK " Save";
    constexpr const char *kDiscardLabel = ICON_FA_TRASH " Discard";
    constexpr const char *kCancelLabel = ICON_FA_XMARK " Cancel";
    const float max_label_w = std::max(
        ImGui::CalcTextSize(kSaveLabel).x,
        std::max(ImGui::CalcTextSize(kDiscardLabel).x,
                 ImGui::CalcTextSize(kCancelLabel).x));
    const float button_width = std::max(100.0f, max_label_w + pad_x);
    const float spacing = style.ItemSpacing.x;
    const float total_width = button_width * 3.0f + spacing * 2.0f;
    const float start_x =
        std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width);

    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

    // Primary CTA: Save
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
    if (ImGui::Button(kSaveLabel, ImVec2(button_width, 0.0f))) {
      result = Result::Save;
      if (on_save_) {
        on_save_();
      }
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }
    ImGui::PopStyleColor(4);
    Utils::SetTooltipOnHover("Save changes to disk");

    ImGui::SameLine(0.0f, spacing);

    // Destructive secondary action: Discard
    ImGui::PushStyleColor(ImGuiCol_Button, SC::DANGER);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::DANGER));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::DANGER));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::DANGER));
    if (ImGui::Button(kDiscardLabel, ImVec2(button_width, 0.0f))) {
      result = Result::Discard;
      if (on_discard_) {
        on_discard_();
      }
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }
    ImGui::PopStyleColor(4);
    Utils::SetTooltipOnHover("Discard unsaved changes");

    ImGui::SameLine(0.0f, spacing);

    // Neutral dismissal strictly last on the right: Cancel
    if (ImGui::Button(kCancelLabel, ImVec2(button_width, 0.0f))) {
      result = Result::Cancel;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }
    Utils::SetTooltipOnHover("Keep editing (Esc)");

    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      result = Result::Cancel;
      ImGui::CloseCurrentPopup();
      is_open_ = false;
    }

    ImGui::EndPopup();
  } else if (is_open_) {
    is_open_ = false;
    result = Result::Cancel;
  }

  return result;
}

} // namespace UI
} // namespace MapEditor
