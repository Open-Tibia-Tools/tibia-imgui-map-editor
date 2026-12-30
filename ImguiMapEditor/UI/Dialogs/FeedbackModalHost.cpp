#include "UI/Dialogs/FeedbackModalHost.h"

#include "Core/Config.h"
#include "IO/AtomicFile.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/FeedbackBanner.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;
using Core::UserFeedback::ButtonEmphasis;
using Core::UserFeedback::Severity;
using Services::UserFeedback::ModalKind;
using Services::UserFeedback::ModalSnapshot;

constexpr float kMinAlertWidth = 360.0f;
constexpr float kMaxAlertWidth = 620.0f;
constexpr float kMinChoiceWidth = 380.0f;
constexpr float kMaxChoiceWidth = 660.0f;
constexpr float kMaxCompactModalHeight = 520.0f;
constexpr float kMaxDetailsHeight = 200.0f;
constexpr float kMinWarningsWidth = 560.0f;
constexpr float kDefaultWarningsWidth = 680.0f;
constexpr float kDefaultWarningsHeight = 440.0f;
constexpr float kMinWarningsHeight = 320.0f;

[[nodiscard]] const char *fixedPopupIdSuffix(ModalKind kind) noexcept {
  switch (kind) {
  case ModalKind::Alert:
    return "###FeedbackAlertModal";
  case ModalKind::Choice:
    return "###FeedbackChoiceModal";
  case ModalKind::Warnings:
    return "###FeedbackWarningsModal";
  }
  return "###FeedbackAlertModal";
}

[[nodiscard]] Utils::ModalButtonEmphasis
toModalButtonEmphasis(ButtonEmphasis emphasis) noexcept {
  switch (emphasis) {
  case ButtonEmphasis::PrimaryAccent:
    return Utils::ModalButtonEmphasis::PrimaryAccent;
  case ButtonEmphasis::DestructiveAccent:
    return Utils::ModalButtonEmphasis::DestructiveAccent;
  case ButtonEmphasis::SecondaryNeutral:
    return Utils::ModalButtonEmphasis::SecondaryNeutral;
  case ButtonEmphasis::SubtleDismiss:
    return Utils::ModalButtonEmphasis::SubtleDismiss;
  }
  return Utils::ModalButtonEmphasis::SecondaryNeutral;
}

[[nodiscard]] std::string formatButtonLabel(std::string_view icon,
                                            std::string_view label,
                                            size_t index) {
  const std::string escaped =
      Utils::escapeImGuiLabel(label.empty() ? std::string_view("OK") : label);
  if (icon.empty()) {
    return std::format("{}###FeedbackOpt_{}", escaped, index);
  }
  const bool need_space = icon.back() != ' ' && escaped.front() != ' ';
  return need_space ? std::format("{} {}###FeedbackOpt_{}", icon, escaped, index)
                    : std::format("{}{}###FeedbackOpt_{}", icon, escaped, index);
}

[[nodiscard]] std::string formatAlertClipboardText(const ModalSnapshot &snap) {
  std::string out;
  if (!snap.title.empty()) {
    out += snap.title;
    out += "\n";
  }
  if (!snap.message.empty()) {
    out += snap.message;
    out += "\n";
  }
  if (!snap.details.empty()) {
    out += "\n";
    for (const std::string &line : snap.details) {
      out += line;
      out += "\n";
    }
  }
  return out;
}

[[nodiscard]] std::string
joinWarnings(const std::vector<std::string> &warnings,
             const std::vector<uint8_t> *selection_mask = nullptr) {
  std::string out;
  for (size_t i = 0; i < warnings.size(); ++i) {
    if (selection_mask != nullptr &&
        (i >= selection_mask->size() || (*selection_mask)[i] == 0u)) {
      continue;
    }
    if (!out.empty()) {
      out.push_back('\n');
    }
    out += warnings[i];
  }
  return out;
}

void renderDetailsListBox(const std::vector<std::string> &details,
                          float width) {
  if (details.empty()) {
    return;
  }
  const float line_h = ImGui::GetTextLineHeightWithSpacing();
  const float desired_h =
      std::min(kMaxDetailsHeight,
               std::max(line_h * 2.5f,
                        line_h * static_cast<float>(details.size()) + 14.0f));
  if (ImGui::BeginChild("##FeedbackDetailsBox", ImVec2(width, desired_h),
                        ImGuiChildFlags_Borders)) {
    if (details.size() > 64u) {
      ImGuiListClipper clipper;
      clipper.Begin(static_cast<int>(details.size()));
      while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
          const auto &line = details[static_cast<size_t>(row)];
          ImGui::PushID(row);
          ImGui::TextUnformatted(line.data(), line.data() + line.size());
          ImGui::PopID();
        }
      }
    } else {
      ImGui::PushTextWrapPos(0.0f);
      for (size_t i = 0; i < details.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextUnformatted(details[i].data(),
                               details[i].data() + details[i].size());
        ImGui::PopID();
      }
      ImGui::PopTextWrapPos();
    }
  }
  ImGui::EndChild();
}

[[nodiscard]] size_t
renderWarningsMultiSelectList(const std::vector<std::string> &warnings,
                              std::vector<uint8_t> &selected,
                              int &last_clicked, float list_h) {
  if (ImGui::BeginChild("##WarningsMultiSelectList", ImVec2(0.0f, list_h),
                        ImGuiChildFlags_Borders,
                        ImGuiWindowFlags_HorizontalScrollbar)) {
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(warnings.size()));
    while (clipper.Step()) {
      for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
        const auto idx = static_cast<size_t>(row);
        ImGui::PushID(row);
        const bool is_sel = selected[idx] != 0u;
        const float row_start_x = ImGui::GetCursorPosX();
        if (ImGui::Selectable("##warn_row", is_sel,
                              ImGuiSelectableFlags_SpanAllColumns)) {
          const ImGuiIO &io = ImGui::GetIO();
          if (io.KeyShift && last_clicked >= 0 &&
              last_clicked < static_cast<int>(selected.size())) {
            if (!io.KeyCtrl) {
              std::fill(selected.begin(), selected.end(), 0u);
            }
            const int lo = std::min(last_clicked, row);
            const int hi = std::max(last_clicked, row);
            for (int k = lo; k <= hi; ++k) {
              selected[static_cast<size_t>(k)] = 1u;
            }
          } else if (io.KeyCtrl) {
            selected[idx] = is_sel ? 0u : 1u;
            last_clicked = row;
          } else {
            std::fill(selected.begin(), selected.end(), 0u);
            selected[idx] = 1u;
            last_clicked = row;
          }
        }
        ImGui::SameLine();
        ImGui::SetCursorPosX(row_start_x);
        ImGui::TextUnformatted(warnings[idx].data(),
                               warnings[idx].data() + warnings[idx].size());
        ImGui::PopID();
      }
    }
  }
  ImGui::EndChild();

  size_t selected_count = 0u;
  for (const uint8_t flag : selected) {
    selected_count += (flag != 0u) ? 1u : 0u;
  }
  return selected_count;
}

[[nodiscard]] bool isSafeEscapePressed() noexcept {
  return !ImGui::IsWindowAppearing() &&
         ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
         !ImGui::IsAnyItemActive() &&
         ImGui::IsKeyPressed(ImGuiKey_Escape, false);
}

[[nodiscard]] ImVec2 viewportMaxModalSize(const ImGuiViewport *vp) noexcept {
  const ImVec2 work = vp ? vp->WorkSize : ImVec2(0.0f, 0.0f);
  const float max_w = (work.x > 0.0f) ? (work.x * 0.92f) : 1440.0f;
  const float max_h = (work.y > 0.0f) ? (work.y * 0.90f) : 920.0f;
  return ImVec2(max_w, max_h);
}

} // namespace

void FeedbackModalHost::resetPerModalState(const ModalSnapshot &snapshot) {
  export_dialog_owner_.cancelPending();
  alert_copied_ = false;
  selected_warnings_.assign(snapshot.details.size(), 0u);
  last_clicked_warning_ = -1;
  suppress_future_warnings_ = false;
  export_status_message_.clear();
  export_status_is_error_ = false;
}

void FeedbackModalHost::render(Services::UserFeedback::FeedbackService &service,
                               Core::IFileDialogService *file_dialog_service) {
  const std::shared_ptr<const ModalSnapshot> snapshot = service.frontModal();
  if (!snapshot) {
    Utils::drainPendingPopupModalClose(pending_close_popup_id_,
                                       ImGuiWindowFlags_NoSavedSettings);
    if (!active_popup_id_.empty()) {
      export_dialog_owner_.cancelPending();
      pending_close_popup_id_ = std::move(active_popup_id_);
      active_popup_id_.clear();
      opened_modal_id_ = 0u;
      needs_center_ = false;
      reset_scroll_ = false;
      Utils::drainPendingPopupModalClose(pending_close_popup_id_,
                                         ImGuiWindowFlags_NoSavedSettings);
    }
    return;
  }

  if (snapshot->id != opened_modal_id_) {
    const std::string safe_title = Utils::escapeImGuiLabel(
        snapshot->title.empty() ? std::string_view("Notice")
                                : std::string_view(snapshot->title));
    const std::string next_popup_id =
        std::format("{}{}", safe_title, fixedPopupIdSuffix(snapshot->kind));

    if (Utils::sameImGuiWindowId(pending_close_popup_id_, next_popup_id)) {
      pending_close_popup_id_.clear();
    }
    Utils::drainPendingPopupModalClose(pending_close_popup_id_,
                                       ImGuiWindowFlags_NoSavedSettings);

    const bool reusing_same_slot =
        !active_popup_id_.empty() &&
        Utils::sameImGuiWindowId(active_popup_id_, next_popup_id);
    if (!active_popup_id_.empty() && !reusing_same_slot) {
      pending_close_popup_id_ = std::move(active_popup_id_);
      active_popup_id_.clear();
      Utils::drainPendingPopupModalClose(pending_close_popup_id_,
                                         ImGuiWindowFlags_NoSavedSettings);
    }
    resetPerModalState(*snapshot);
    active_popup_id_ = next_popup_id;
    opened_modal_id_ = snapshot->id;
    needs_center_ = true;
    reset_scroll_ = reusing_same_slot;
    ImGui::OpenPopup(active_popup_id_.c_str());
  } else {
    if (Utils::sameImGuiWindowId(pending_close_popup_id_, active_popup_id_)) {
      pending_close_popup_id_.clear();
    }
    Utils::drainPendingPopupModalClose(pending_close_popup_id_,
                                       ImGuiWindowFlags_NoSavedSettings);
    if (!active_popup_id_.empty() &&
        !ImGui::IsPopupOpen(active_popup_id_.c_str())) {
      ImGui::OpenPopup(active_popup_id_.c_str());
    }
  }

  ResolutionAction action{};
  switch (snapshot->kind) {
  case ModalKind::Alert:
    action = renderAlertModal(*snapshot);
    break;
  case ModalKind::Choice:
    action = renderChoiceModal(*snapshot);
    break;
  case ModalKind::Warnings:
    action = renderWarningsModal(*snapshot, service, file_dialog_service);
    break;
  }

  if (action.kind == PendingResolution::None) {
    return;
  }

  const uint64_t resolved_id = snapshot->id;
  opened_modal_id_ = 0u;
  needs_center_ = false;
  active_popup_id_.clear();

  switch (action.kind) {
  case PendingResolution::AlertOk:
    (void)service.resolveFrontAlert(resolved_id);
    break;
  case PendingResolution::ChoiceOption:
    (void)service.resolveFrontChoice(action.option_index, resolved_id);
    break;
  case PendingResolution::Escape:
    (void)service.escapeFrontModal(resolved_id);
    break;
  case PendingResolution::WarningsClose:
    export_dialog_owner_.cancelPending();
    (void)service.resolveFrontWarnings(action.suppress_warnings, resolved_id);
    break;
  case PendingResolution::None:
    break;
  }
}

FeedbackModalHost::ResolutionAction
FeedbackModalHost::renderAlertModal(const ModalSnapshot &snapshot) {
  ResolutionAction action{};
  Typography::ScopedFont body_font(Typography::Role::Body);
  const ImGuiStyle &style = ImGui::GetStyle();
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  const float dpi = std::max(1.0f, style.FontScaleDpi);
  const ImVec2 vp_max = viewportMaxModalSize(vp);

  const bool show_copy = snapshot.allow_copy &&
                         (!snapshot.message.empty() || !snapshot.details.empty());
  const std::string copy_lbl = std::string(ICON_FA_COPY) + " Copy Details";
  const std::string ok_lbl = formatButtonLabel(
      ICON_FA_CHECK, snapshot.ok_label.empty() ? "OK" : snapshot.ok_label, 0u);

  std::array<Utils::ModalButtonSpec, 2> footer_buttons{};
  size_t button_count = 0u;
  if (show_copy) {
    footer_buttons[button_count++] = Utils::ModalButtonSpec{
        .label = copy_lbl.c_str(),
        .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral,
        .enabled_tooltip = "Copy alert message and diagnostics to clipboard",
    };
  }
  footer_buttons[button_count++] = Utils::ModalButtonSpec{
      .label = ok_lbl.c_str(),
      .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
  };
  const std::span<const Utils::ModalButtonSpec> footer_span(
      footer_buttons.data(), button_count);

  const float footer_min_w =
      Utils::computePatternAFooterMinWidth(footer_span, Config::UI::MODAL_BUTTON_W);
  const float min_w =
      std::min(vp_max.x, std::max(kMinAlertWidth * dpi, footer_min_w));
  const float max_w =
      std::max(min_w, std::min(vp_max.x, std::max(kMaxAlertWidth * dpi, min_w + 40.0f)));
  const float max_h = std::min(vp_max.y, kMaxCompactModalHeight * dpi);

  const ImGuiCond pos_cond = needs_center_ ? ImGuiCond_Always : ImGuiCond_Appearing;
  ImGui::SetNextWindowPos(vp->GetCenter(), pos_cond, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(min_w, 0.0f), ImVec2(max_w, max_h));
  if (reset_scroll_) {
    ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
    reset_scroll_ = false;
  }

  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize |
                                      ImGuiWindowFlags_NoSavedSettings;
  if (ImGui::BeginPopupModal(active_popup_id_.c_str(), nullptr, kFlags)) {
    needs_center_ = false;
    const float pad_x2 = style.WindowPadding.x * 2.0f;
    const float min_inner_w = std::max(220.0f, min_w - pad_x2);
    const float max_inner_w = std::max(min_inner_w, max_w - pad_x2);

    const char *icon = Widgets::severityIcon(snapshot.severity);
    const float icon_w = ImGui::CalcTextSize(icon).x;
    const float msg_single_w =
        icon_w + style.ItemSpacing.x +
        ImGui::CalcTextSize(snapshot.message.data(),
                            snapshot.message.data() + snapshot.message.size())
            .x +
        8.0f;
    float details_natural_w = 0.0f;
    for (const std::string &line : snapshot.details) {
      const float line_w =
          ImGui::CalcTextSize(line.data(), line.data() + line.size()).x +
          style.WindowPadding.x * 2.0f + style.ScrollbarSize + 16.0f;
      details_natural_w = std::max(details_natural_w, line_w);
      if (details_natural_w >= max_inner_w) {
        details_natural_w = max_inner_w;
        break;
      }
    }
    const float inner_w = std::clamp(
        std::max({min_inner_w, msg_single_w, details_natural_w}), min_inner_w,
        max_inner_w);
    const float text_w =
        std::max(160.0f, inner_w - icon_w - style.ItemSpacing.x);

    ImGui::TextColored(Widgets::severityTextColor(snapshot.severity), "%s",
                       icon);
    ImGui::SameLine();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + text_w);
    ImGui::TextUnformatted(snapshot.message.data(),
                           snapshot.message.data() + snapshot.message.size());
    ImGui::PopTextWrapPos();

    if (!snapshot.details.empty()) {
      ImGui::Spacing();
      renderDetailsListBox(snapshot.details, inner_w);
    }

    if (alert_copied_) {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(SC::SuccessText(), "%s Copied details to clipboard.",
                         ICON_FA_CHECK);
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const int clicked = Utils::renderPatternAFooter(
        footer_span, nullptr, Config::UI::MODAL_BUTTON_W);
    const bool ok_item_focused = ImGui::IsItemFocused();
    const bool copy_clicked = show_copy && (clicked == 0);
    const bool ok_clicked = show_copy ? (clicked == 1) : (clicked == 0);

    if (copy_clicked) {
      const std::string text = formatAlertClipboardText(snapshot);
      ImGui::SetClipboardText(text.c_str());
      alert_copied_ = true;
    }
    if (ok_clicked) {
      action.kind = PendingResolution::AlertOk;
      ImGui::CloseCurrentPopup();
    }

    if (action.kind == PendingResolution::None &&
        !ImGui::IsWindowAppearing() &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive()) {
      const bool esc_pressed = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
      const bool enter_pressed =
          !copy_clicked && (!ImGui::IsAnyItemFocused() || ok_item_focused) &&
          (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
           ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
      if (esc_pressed || enter_pressed) {
        action.kind = PendingResolution::AlertOk;
        ImGui::CloseCurrentPopup();
      }
    }

    ImGui::EndPopup();
  }
  return action;
}

FeedbackModalHost::ResolutionAction
FeedbackModalHost::renderChoiceModal(const ModalSnapshot &snapshot) {
  ResolutionAction action{};
  Typography::ScopedFont body_font(Typography::Role::Body);
  const ImGuiStyle &style = ImGui::GetStyle();
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  const float dpi = std::max(1.0f, style.FontScaleDpi);
  const ImVec2 vp_max = viewportMaxModalSize(vp);

  std::vector<std::string> option_labels;
  std::vector<Utils::ModalButtonSpec> footer_buttons;
  const size_t opt_count = std::max<size_t>(1u, snapshot.options.size());
  option_labels.reserve(opt_count);
  footer_buttons.reserve(opt_count);

  if (snapshot.options.empty()) {
    option_labels.push_back(formatButtonLabel(ICON_FA_XMARK, "Close", 0u));
    footer_buttons.push_back(Utils::ModalButtonSpec{
        .label = option_labels[0].c_str(),
        .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
    });
  } else {
    for (size_t i = 0; i < snapshot.options.size(); ++i) {
      option_labels.push_back(formatButtonLabel(snapshot.options[i].icon,
                                                snapshot.options[i].label, i));
    }
    for (size_t i = 0; i < snapshot.options.size(); ++i) {
      footer_buttons.push_back(Utils::ModalButtonSpec{
          .label = option_labels[i].c_str(),
          .emphasis = toModalButtonEmphasis(snapshot.options[i].emphasis),
          .enabled_tooltip = snapshot.options[i].tooltip,
      });
    }
  }

  const float footer_min_w = Utils::computePatternAFooterMinWidth(
      footer_buttons, Config::UI::MODAL_BUTTON_W);
  const float min_w =
      std::min(vp_max.x, std::max(kMinChoiceWidth * dpi, footer_min_w));
  const float max_w = std::max(
      min_w,
      std::min(vp_max.x, std::max(kMaxChoiceWidth * dpi, min_w + 40.0f)));
  const float max_h = std::min(vp_max.y, kMaxCompactModalHeight * dpi);

  const ImGuiCond pos_cond = needs_center_ ? ImGuiCond_Always : ImGuiCond_Appearing;
  ImGui::SetNextWindowPos(vp->GetCenter(), pos_cond, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(min_w, 0.0f), ImVec2(max_w, max_h));
  if (reset_scroll_) {
    ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
    reset_scroll_ = false;
  }

  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize |
                                      ImGuiWindowFlags_NoSavedSettings;
  if (ImGui::BeginPopupModal(active_popup_id_.c_str(), nullptr, kFlags)) {
    needs_center_ = false;
    const float inner_w =
        std::max(220.0f, std::max(ImGui::GetContentRegionAvail().x,
                                  min_w - style.WindowPadding.x * 2.0f));
    if (!snapshot.subtitle.empty()) {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(SC::MutedText(), "%s", snapshot.subtitle.c_str());
      ImGui::Spacing();
    }

    const char *icon = Widgets::severityIcon(snapshot.severity);
    const float icon_w = ImGui::CalcTextSize(icon).x;
    const float text_w =
        std::max(160.0f, inner_w - icon_w - style.ItemSpacing.x);

    ImGui::TextColored(Widgets::severityTextColor(snapshot.severity), "%s",
                       icon);
    ImGui::SameLine();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + text_w);
    ImGui::TextUnformatted(snapshot.message.data(),
                           snapshot.message.data() + snapshot.message.size());
    ImGui::PopTextWrapPos();

    if (!snapshot.details.empty()) {
      ImGui::Spacing();
      renderDetailsListBox(snapshot.details, inner_w);
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const int clicked = Utils::renderPatternAFooter(
        footer_buttons, nullptr, Config::UI::MODAL_BUTTON_W);
    if (clicked >= 0) {
      if (snapshot.options.empty()) {
        action.kind = PendingResolution::Escape;
      } else {
        action.kind = PendingResolution::ChoiceOption;
        action.option_index = static_cast<size_t>(clicked);
      }
      ImGui::CloseCurrentPopup();
    }

    if (action.kind == PendingResolution::None && isSafeEscapePressed()) {
      action.kind = PendingResolution::Escape;
      ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
  }
  return action;
}

FeedbackModalHost::ResolutionAction FeedbackModalHost::renderWarningsModal(
    const ModalSnapshot &snapshot,
    Services::UserFeedback::FeedbackService &service,
    Core::IFileDialogService *file_dialog_service) {
  ResolutionAction action{};
  Typography::ScopedFont body_font(Typography::Role::Body);
  const ImGuiStyle &style = ImGui::GetStyle();
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  const float dpi = std::max(1.0f, style.FontScaleDpi);
  const ImVec2 vp_max = viewportMaxModalSize(vp);

  constexpr const char *kCopySelLabel = ICON_FA_COPY " Copy Selected";
  constexpr const char *kCopyAllLabel = ICON_FA_COPY " Copy All";
  constexpr const char *kExportLabel = ICON_FA_FILE_EXPORT " Export...";
  constexpr const char *kCloseLabel = ICON_FA_XMARK " Close";

  const std::array<Utils::ModalButtonSpec, 4> measure_buttons{{
      {.label = kCopySelLabel, .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral},
      {.label = kCopyAllLabel, .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral},
      {.label = kExportLabel, .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral},
      {.label = kCloseLabel, .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss},
  }};
  const float footer_min_w =
      Utils::computePatternAFooterMinWidth(measure_buttons, 108.0f);
  const float max_w = std::max(320.0f, std::min(1440.0f * dpi, vp_max.x));
  const float max_h = std::max(260.0f, std::min(920.0f * dpi, vp_max.y));
  const float min_w =
      std::min(max_w, std::max(kMinWarningsWidth * dpi, footer_min_w));
  const float min_h = std::min(max_h, kMinWarningsHeight * dpi);
  const float init_w = std::clamp(std::max(kDefaultWarningsWidth * dpi, min_w),
                                  min_w, max_w);
  const float init_h =
      std::clamp(kDefaultWarningsHeight * dpi, min_h, max_h);

  const ImGuiCond pos_cond = needs_center_ ? ImGuiCond_Always : ImGuiCond_Appearing;
  ImGui::SetNextWindowPos(vp->GetCenter(), pos_cond, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(init_w, init_h), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(min_w, min_h),
                                      ImVec2(max_w, max_h));
  if (reset_scroll_) {
    ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
    reset_scroll_ = false;
  }

  const bool was_open_before_begin = ImGui::IsPopupOpen(active_popup_id_.c_str());
  bool keep_open = true;
  if (ImGui::BeginPopupModal(active_popup_id_.c_str(), &keep_open,
                             ImGuiWindowFlags_NoSavedSettings)) {
    needs_center_ = false;
    if (selected_warnings_.size() != snapshot.details.size()) {
      selected_warnings_.assign(snapshot.details.size(), 0u);
      last_clicked_warning_ = -1;
    }

    const std::string header_text =
        snapshot.message.empty()
            ? std::format("{} warning{} reported.", snapshot.details.size(),
                          snapshot.details.size() == 1u ? "" : "s")
            : snapshot.message;

    ImGui::TextColored(SC::WarningText(), "%s", ICON_FA_TRIANGLE_EXCLAMATION);
    ImGui::SameLine();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(header_text.data(),
                           header_text.data() + header_text.size());
    ImGui::PopTextWrapPos();

    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(
          SC::MutedText(),
          "Click to select, Ctrl+Click to toggle, Shift+Click for range, Ctrl+C to copy");
    }

    if (!export_status_message_.empty()) {
      ImGui::Spacing();
      (void)Widgets::renderFeedbackBanner(Widgets::FeedbackBannerOptions{
          .severity = export_status_is_error_ ? Severity::Error
                                              : Severity::Success,
          .message = export_status_message_,
          .id = "##WarningsExportBanner",
      });
    }

    ImGui::Spacing();

    const float frame_h = ImGui::GetFrameHeight();
    const float checkbox_reserve =
        snapshot.respect_suppress_preference
            ? (frame_h + style.ItemSpacing.y * 2.0f)
            : 0.0f;
    const float footer_reserve =
        checkbox_reserve + frame_h + style.ItemSpacing.y * 4.0f + 4.0f;
    const float list_h =
        std::max(120.0f, ImGui::GetContentRegionAvail().y - footer_reserve);

    size_t selected_count = renderWarningsMultiSelectList(
        snapshot.details, selected_warnings_, last_clicked_warning_, list_h);

    // Keyboard shortcuts: Ctrl+A selects all, Ctrl+C copies selected (or all).
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive()) {
      const ImGuiIO &io = ImGui::GetIO();
      if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A)) {
        std::fill(selected_warnings_.begin(), selected_warnings_.end(), 1u);
        selected_count = selected_warnings_.size();
      }
      if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C)) {
        const std::string text =
            (selected_count > 0u)
                ? joinWarnings(snapshot.details, &selected_warnings_)
                : joinWarnings(snapshot.details);
        ImGui::SetClipboardText(text.c_str());
      }
    }

    if (snapshot.respect_suppress_preference) {
      ImGui::Spacing();
      ImGui::Checkbox(
          "Don't show this dialog again (log warnings to load-warnings.log)",
          &suppress_future_warnings_);
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const bool copy_sel_disabled = (selected_count == 0u);
    const bool export_disabled = (file_dialog_service == nullptr);
    const std::array<Utils::ModalButtonSpec, 4> footer_buttons{{
        {
            .label = kCopySelLabel,
            .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral,
            .disabled = copy_sel_disabled,
            .enabled_tooltip = "Copy selected warnings to clipboard (Ctrl+C)",
            .disabled_tooltip = "Select one or more warnings to copy",
        },
        {
            .label = kCopyAllLabel,
            .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral,
            .enabled_tooltip = "Copy all warnings to clipboard",
        },
        {
            .label = kExportLabel,
            .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral,
            .disabled = export_disabled,
            .enabled_tooltip = "Export warnings to a log or text file",
            .disabled_tooltip = "File dialog service unavailable",
        },
        {
            .label = kCloseLabel,
            .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
            .enabled_tooltip = "Close warnings dialog (Esc)",
        },
    }};
    const int clicked =
        Utils::renderPatternAFooter(footer_buttons, nullptr, 108.0f);

    if (clicked == 0) {
      const std::string text =
          joinWarnings(snapshot.details, &selected_warnings_);
      ImGui::SetClipboardText(text.c_str());
    } else if (clicked == 1) {
      const std::string text = joinWarnings(snapshot.details);
      ImGui::SetClipboardText(text.c_str());
    } else if (clicked == 2 && file_dialog_service != nullptr) {
      startWarningsExport(snapshot, service, *file_dialog_service);
    } else if (clicked == 3 || isSafeEscapePressed()) {
      action.kind = PendingResolution::WarningsClose;
      action.suppress_warnings = suppress_future_warnings_;
      ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
  } else if (was_open_before_begin && !keep_open) {
    // Dear ImGui closes the popup inside BeginPopupModal when titlebar X sets
    // keep_open=false, returning false immediately; resolve outside the if-body.
    action.kind = PendingResolution::WarningsClose;
    action.suppress_warnings = suppress_future_warnings_;
  }
  return action;
}

void FeedbackModalHost::startWarningsExport(
    const ModalSnapshot &snapshot,
    Services::UserFeedback::FeedbackService &service,
    Core::IFileDialogService &file_dialog_service) {
  std::string content;
  content.reserve(snapshot.title.size() + snapshot.details.size() * 64u + 32u);
  content += snapshot.title;
  content += "\n";
  for (const std::string &line : snapshot.details) {
    content += line;
    content += "\n";
  }

  Core::SaveFileDialogOptions opts{};
  opts.filters = {{"Log / Text Files", "log;txt"}, {"All Files", "*"}};
  opts.default_filename = "load-warnings.log";

  const Core::FileDialogOwnerToken owner = export_dialog_owner_.token();
  const uint64_t exported_modal_id = snapshot.id;
  Services::UserFeedback::FeedbackService *service_ptr = &service;
  file_dialog_service.showSaveFileDialog(
      opts, owner,
      [this, owner, exported_modal_id, service_ptr,
       export_text = std::move(content)](const Core::FileDialogResult &res) {
        if (!owner.isAlive() || opened_modal_id_ != exported_modal_id) {
          return;
        }
        if (res.outcome == Core::FileDialogOutcome::Cancelled) {
          return;
        }
        if (res.outcome == Core::FileDialogOutcome::Error || !res.isSelected()) {
          export_status_is_error_ = true;
          export_status_message_ =
              res.error.empty() ? "Failed to open export file dialog."
                                : res.error;
          return;
        }
        const auto write_res =
            IO::writeFileAtomically(res.firstPath(), export_text, false);
        if (!write_res.ok) {
          export_status_is_error_ = true;
          export_status_message_ =
              std::format("Failed to export warnings: {}", write_res.error);
          return;
        }
        export_status_is_error_ = false;
        const std::string file_utf8 =
            MapEditor::Utils::fromUtf8Path(res.firstPath().filename());
        export_status_message_ =
            std::format("Exported warnings to '{}'.", file_utf8);
        if (service_ptr) {
          service_ptr->postStatus(Core::UserFeedback::StatusNotice{
              .severity = Severity::Success,
              .summary = std::format("Exported warnings to {}", file_utf8),
              .source = "LoadWarnings",
          });
        }
      });
}

} // namespace MapEditor::UI
