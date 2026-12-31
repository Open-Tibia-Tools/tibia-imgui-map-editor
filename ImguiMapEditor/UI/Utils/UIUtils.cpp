#include "UI/Utils/UIUtils.h"

#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "Utils/StringCopy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <imgui.h>

namespace MapEditor::UI::Utils {

namespace {

struct PatternAFooterLayout {
  float button_width = 0.0f;
  float spacing = 0.0f;
  float cluster_width = 0.0f;
  float min_modal_width = 0.0f;
};

[[nodiscard]] PatternAFooterLayout
measurePatternAFooter(std::span<const ModalButtonSpec> buttons,
                      float min_button_width, float spacing) {
  PatternAFooterLayout layout{};
  if (buttons.empty()) {
    return layout;
  }
  const ImGuiStyle &style = ImGui::GetStyle();
  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  float max_text_w = 0.0f;
  for (const auto &btn : buttons) {
    if (btn.label && btn.label[0] != '\0') {
      max_text_w = std::max(max_text_w,
                            ImGui::CalcTextSize(btn.label, nullptr, true).x);
    }
  }
  layout.button_width = std::ceil(std::max(min_button_width, max_text_w + pad_x));
  layout.spacing = (spacing >= 0.0f) ? spacing : style.ItemSpacing.x;
  layout.cluster_width =
      layout.button_width * static_cast<float>(buttons.size()) +
      layout.spacing * static_cast<float>(buttons.size() - 1u);
  layout.min_modal_width =
      std::ceil(layout.cluster_width + style.WindowPadding.x * 2.0f +
                style.WindowBorderSize * 2.0f + 4.0f);
  return layout;
}

[[nodiscard]] bool renderPatternAButton(const ModalButtonSpec &btn,
                                        ImVec2 size) {
  switch (btn.emphasis) {
  case ModalButtonEmphasis::PrimaryAccent:
    return renderAccentButton(btn.label, SemanticColors::INFO, size,
                              btn.disabled);
  case ModalButtonEmphasis::DestructiveAccent:
    return renderAccentButton(btn.label, SemanticColors::DANGER, size,
                              btn.disabled);
  case ModalButtonEmphasis::WarningAccent:
    return renderAccentButton(btn.label, SemanticColors::WARNING, size,
                              btn.disabled);
  case ModalButtonEmphasis::SubtleDismiss:
    return renderSubtleDismissButton(btn.label, size, btn.disabled);
  case ModalButtonEmphasis::SecondaryNeutral:
  default:
    return renderNeutralButton(btn.label, size, btn.disabled);
  }
}

} // namespace

float computeClusterButtonWidth(std::initializer_list<const char *> labels,
                                float min_width, float extra_pad) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float pad_x = style.FramePadding.x * 2.0f + extra_pad;
  float max_text_width = 0.0f;
  for (const char *label : labels) {
    if (label && label[0] != '\0') {
      max_text_width =
          std::max(max_text_width, ImGui::CalcTextSize(label, nullptr, true).x);
    }
  }
  return std::max(min_width, max_text_width + pad_x);
}

void alignRightCluster(size_t button_count, float button_width, float spacing) {
  if (button_count == 0u) {
    return;
  }
  const float gap =
      (spacing >= 0.0f) ? spacing : ImGui::GetStyle().ItemSpacing.x;
  const float total_width =
      button_width * static_cast<float>(button_count) +
      gap * static_cast<float>(button_count - 1u);
  const float start_x =
      std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width);
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);
}

bool renderAccentButton(const char *label, const ImVec4 &accent, ImVec2 size,
                        bool disabled) {
  namespace SC = SemanticColors;
  if (disabled) {
    ImGui::BeginDisabled(true);
  }
  ImGui::PushStyleColor(ImGuiCol_Button, accent);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(accent));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(accent));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(accent));
  const bool clicked = ImGui::Button(label ? label : "", size);
  ImGui::PopStyleColor(4);
  if (disabled) {
    ImGui::EndDisabled();
  }
  return clicked && !disabled;
}

bool renderNeutralButton(const char *label, ImVec2 size, bool disabled) {
  if (disabled) {
    ImGui::BeginDisabled(true);
  }
  const bool clicked = ImGui::Button(label ? label : "", size);
  if (disabled) {
    ImGui::EndDisabled();
  }
  return clicked && !disabled;
}

bool renderSubtleDismissButton(const char *label, ImVec2 size, bool disabled) {
  if (disabled) {
    ImGui::BeginDisabled(true);
  }
  ImVec4 dismiss_bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
  dismiss_bg.w *= 0.45f;
  ImGui::PushStyleColor(ImGuiCol_Button, dismiss_bg);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  const bool clicked = ImGui::Button(label ? label : "", size);
  ImGui::PopStyleVar(1);
  ImGui::PopStyleColor(1);
  if (disabled) {
    ImGui::EndDisabled();
  }
  return clicked && !disabled;
}

std::string escapeImGuiLabel(std::string_view text) {
  const bool has_double_hash = (text.find("##") != std::string_view::npos);
  const bool trailing_hash = (!text.empty() && text.back() == '#');
  if (!has_double_hash && !trailing_hash) {
    return std::string(text);
  }
  std::string out;
  out.reserve(text.size() + 5u);
  for (size_t i = 0; i < text.size(); ++i) {
    if (i > 0u && text[i] == '#' && text[i - 1u] == '#') {
      out.push_back(' ');
    }
    out.push_back(text[i]);
  }
  if (trailing_hash) {
    out.push_back(' ');
  }
  return out;
}

float computePatternAFooterMinWidth(std::span<const ModalButtonSpec> buttons,
                                    float min_button_width, float spacing) {
  return measurePatternAFooter(buttons, min_button_width, spacing)
      .min_modal_width;
}

int renderPatternAFooter(std::span<const ModalButtonSpec> buttons,
                         float *out_min_width, float min_button_width,
                         float spacing) {
  if (buttons.empty()) {
    if (out_min_width != nullptr) {
      *out_min_width = 0.0f;
    }
    return -1;
  }

  const PatternAFooterLayout layout =
      measurePatternAFooter(buttons, min_button_width, spacing);
  if (out_min_width != nullptr) {
    *out_min_width = layout.min_modal_width;
  }

  alignRightCluster(buttons.size(), layout.button_width, layout.spacing);
  const ImVec2 btn_size(layout.button_width, ImGui::GetFrameHeight());

  int clicked_index = -1;
  for (size_t i = 0; i < buttons.size(); ++i) {
    if (i > 0u) {
      ImGui::SameLine(0.0f, layout.spacing);
    }
    const auto &btn = buttons[i];
    if (renderPatternAButton(btn, btn_size) && clicked_index < 0) {
      clicked_index = static_cast<int>(i);
    }
    SetActionTooltip(!btn.disabled, btn.enabled_tooltip, btn.disabled_tooltip);
  }
  return clicked_index;
}

const char *severityIcon(Core::UserFeedback::Severity severity) noexcept {
  using Core::UserFeedback::Severity;
  switch (severity) {
  case Severity::Info:
    return ICON_FA_CIRCLE_INFO;
  case Severity::Success:
    return ICON_FA_CIRCLE_CHECK;
  case Severity::Warning:
    return ICON_FA_TRIANGLE_EXCLAMATION;
  case Severity::Error:
    return ICON_FA_CIRCLE_EXCLAMATION;
  }
  return ICON_FA_CIRCLE_INFO;
}

ImVec4 severityTextColor(Core::UserFeedback::Severity severity) {
  using Core::UserFeedback::Severity;
  namespace SC = SemanticColors;
  switch (severity) {
  case Severity::Info:
    return SC::InfoText();
  case Severity::Success:
    return SC::SuccessText();
  case Severity::Warning:
    return SC::WarningText();
  case Severity::Error:
    return SC::DangerText();
  }
  return SC::InfoText();
}

bool renderInlineNotice(Core::UserFeedback::Severity severity,
                        std::string_view message, std::string_view title,
                        std::string_view action_label,
                        std::string_view action_tooltip) {
  if (message.empty() && title.empty()) {
    return false;
  }
  const ImVec4 col = severityTextColor(severity);
  ImGui::TextColored(col, "%s", severityIcon(severity));
  ImGui::SameLine();
  if (!title.empty()) {
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextUnformatted(title.data(), title.data() + title.size());
    ImGui::PopStyleColor();
    if (!message.empty()) {
      ImGui::SameLine();
      ImGui::TextUnformatted("-");
      ImGui::SameLine();
    }
  }
  bool clicked = false;
  if (!message.empty()) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextUnformatted(message.data(), message.data() + message.size());
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
  }
  if (!action_label.empty()) {
    ImGui::SameLine();
    std::array<char, 64> label_buf{};
    ::MapEditor::Utils::copyTruncate(label_buf, action_label);
    clicked = ImGui::SmallButton(label_buf.data());
    if (!action_tooltip.empty()) {
      SetTooltipOnHover(action_tooltip);
    }
  }
  return clicked;
}

OkCancelFooterResult renderOkCancelFooter(const OkCancelFooterOptions &opts) {
  OkCancelFooterResult result{};

  const char *ok_label = opts.ok_label ? opts.ok_label : ICON_FA_CHECK " OK";
  const char *cancel_label = opts.cancel_label ? opts.cancel_label : "Cancel";
  const float button_width = computeClusterButtonWidth(
      {ok_label, cancel_label}, Config::UI::MODAL_BUTTON_W);
  const ImVec2 button_size(button_width, ImGui::GetFrameHeight());

  alignRightCluster(2u, button_width);

  result.ok_clicked = renderAccentButton(ok_label, SemanticColors::INFO,
                                         button_size, opts.ok_disabled);
  if (opts.ok_tooltip && opts.ok_tooltip[0] != '\0') {
    SetTooltipOnHover(opts.ok_tooltip, ImGuiHoveredFlags_AllowWhenDisabled);
  }

  ImGui::SameLine();

  result.cancel_clicked = renderSubtleDismissButton(cancel_label, button_size);
  if (opts.cancel_tooltip && opts.cancel_tooltip[0] != '\0') {
    SetTooltipOnHover(opts.cancel_tooltip);
  }

  return result;
}

} // namespace MapEditor::UI::Utils
