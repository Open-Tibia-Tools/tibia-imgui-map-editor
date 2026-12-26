#include "UI/Dialogs/Replace/SavedRulesPanel.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
constexpr float kCardHeight = 56.0f;
constexpr float kStripWidth = 5.0f;
constexpr float kCardRounding = 4.0f;

[[nodiscard]] bool containsName(std::span<const std::string> names,
                                std::string_view target) noexcept {
  if (target.empty()) {
    return false;
  }
  return std::ranges::any_of(
      names, [target](const std::string &n) { return n == target; });
}

} // namespace

void SavedRulesPanel::render(const ReplaceDialogRenderContext &ctx,
                             ReplaceActionList &actions_out) {
  {
    Typography::ScopedFont hdr_font(Typography::Role::Body,
                                    Typography::Weight::Bold);
    ImGui::TextColored(SC::HeaderText(), "SAVED RULES");
  }

  // Keep selected card valid; default to active rule set when available
  if (!containsName(ctx.saved_rule_names, selected_name_)) {
    if (containsName(ctx.saved_rule_names, ctx.active_rule_set_name)) {
      selected_name_.assign(ctx.active_rule_set_name);
    } else {
      selected_name_.clear();
    }
  } else if (!ctx.active_rule_set_name.empty() && selected_name_.empty()) {
    selected_name_.assign(ctx.active_rule_set_name);
  }

  const bool has_rules =
      (ctx.rule_model != nullptr && ctx.rule_model->getRuleCount() > 0u);
  const std::string_view action_target =
      !selected_name_.empty() ? std::string_view(selected_name_)
                              : ctx.active_rule_set_name;
  const bool has_target = containsName(ctx.saved_rule_names, action_target);

  const float frame_h = ImGui::GetFrameHeight();
  constexpr float kGap = 2.0f;

  if (Utils::RenderSquareIconButton("save_rules", ICON_FA_FLOPPY_DISK,
                                    "Save active rule set (Ctrl+S)", false,
                                    !has_rules, SC::INFO, frame_h)) {
    actions_out.push_back(SaveActiveRuleSetAction{});
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton("save_rules_as", ICON_FA_FILE_CIRCLE_PLUS,
                                    "Save as new rule set (Ctrl+Shift+S)", false,
                                    !has_rules, SC::INFO, frame_h)) {
    actions_out.push_back(OpenSaveAsDialogAction{});
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton(
          "rename_rule_set", ICON_FA_PEN,
          has_target ? "Rename selected rule set"
                     : "Select a saved rule set to rename",
          false, !has_target, SC::INFO, frame_h)) {
    actions_out.push_back(OpenRenameDialogAction{std::string(action_target)});
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton(
          "delete_rule_set", ICON_FA_TRASH,
          has_target ? "Delete selected rule set"
                     : "Select a saved rule set to delete",
          false, !has_target, SC::DANGER, frame_h)) {
    actions_out.push_back(
        DeleteRuleSetRequestedAction{std::string(action_target)});
  }

  ImGui::Spacing();

  if (ImGui::BeginChild("##SavedRulesScroll", ImVec2(0.0f, 0.0f),
                        ImGuiChildFlags_Borders)) {
    if (ctx.saved_rule_names.empty()) {
      ImGui::Spacing();
      ImGui::Indent(8.0f);
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::PushTextWrapPos(
          std::max(100.0f, ImGui::GetContentRegionAvail().x - 8.0f));
      ImGui::TextColored(SC::MutedText(), "No saved rule sets yet.");
      ImGui::TextColored(SC::MutedText(),
                         "Use Save As to store reusable replacement rules.");
      ImGui::PopTextWrapPos();
      ImGui::Unindent(8.0f);
    } else {
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const float avail_w = std::max(80.0f, ImGui::GetContentRegionAvail().x);
      const bool light_theme = SC::IsLightTheme();

      for (size_t i = 0u; i < ctx.saved_rule_names.size(); ++i) {
        const std::string &name = ctx.saved_rule_names[i];
        const bool is_active =
            (!ctx.active_rule_set_name.empty() &&
             name == ctx.active_rule_set_name);
        const bool is_selected = (name == selected_name_);

        ImGui::PushID(static_cast<int>(i));
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 c_min(std::floor(pos.x), std::floor(pos.y));
        const ImVec2 c_max(std::floor(pos.x + avail_w),
                           std::floor(pos.y + kCardHeight));

        ImGui::InvisibleButton("##saved_rule_card",
                               ImVec2(avail_w, kCardHeight));
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
          selected_name_ = name;
          actions_out.push_back(LoadRuleSetAction{name});
        }

        if (ImGui::BeginPopupContextItem("##saved_rule_ctx")) {
          selected_name_ = name;
          if (ImGui::MenuItem(ICON_FA_PEN " Edit Name")) {
            actions_out.push_back(OpenRenameDialogAction{name});
          }
          if (ImGui::MenuItem(ICON_FA_TRASH " Delete")) {
            actions_out.push_back(DeleteRuleSetRequestedAction{name});
          }
          ImGui::EndPopup();
        }

        // Resolve semantic state colors across all 16 themes
        ImVec4 strip_col = SC::INFO;
        ImVec4 status_text_col = SC::MutedText();
        const char *status_label = "Click to load";
        if (is_active) {
          if (ctx.rules_dirty) {
            strip_col = SC::WARNING;
            status_text_col = SC::WarningText();
            status_label = "Unsaved changes";
          } else if (ctx.rules_just_saved) {
            strip_col = SC::SAVED;
            status_text_col = SC::SuccessText();
            status_label = "Saved";
          } else {
            strip_col = SC::INFO;
            status_text_col = SC::InfoText();
            status_label = "Active";
          }
        }

        ImVec4 bg_col = is_active
                            ? SC::BadgeBg(strip_col)
                            : (hovered ? SC::FieldTint(SC::INFO, 0.14f)
                                       : SC::FieldTint(SC::MUTED,
                                                       light_theme ? 0.06f
                                                                   : 0.08f));
        ImVec4 border_col =
            is_active ? strip_col
                      : (is_selected || hovered
                             ? SC::InfoText()
                             : ImGui::GetStyleColorVec4(ImGuiCol_Border));

        dl->AddRectFilled(c_min, c_max, ImGui::ColorConvertFloat4ToU32(bg_col),
                          kCardRounding);
        if (is_active) {
          dl->AddRectFilled(
              c_min, ImVec2(c_min.x + kStripWidth, c_max.y),
              ImGui::ColorConvertFloat4ToU32(strip_col), kCardRounding,
              ImDrawFlags_RoundCornersLeft);
        }
        dl->AddRect(c_min, c_max, ImGui::ColorConvertFloat4ToU32(border_col),
                    kCardRounding, 0, is_active ? 2.0f : 1.0f);

        const float text_x = c_min.x + (is_active ? kStripWidth + 8.0f : 10.0f);
        const float text_right = c_max.x - 8.0f;
        dl->PushClipRect(ImVec2(text_x, c_min.y + 4.0f),
                         ImVec2(text_right, c_max.y - 4.0f), true);
        {
          Typography::ScopedFont title_font(
              Typography::Role::Body,
              is_active ? Typography::Weight::Bold : Typography::Weight::Regular);
          dl->AddText(ImVec2(std::floor(text_x), std::floor(c_min.y + 10.0f)),
                      ImGui::ColorConvertFloat4ToU32(SC::TextPrimary()),
                      name.data(), name.data() + name.size());
        }
        {
          Typography::ScopedFont sub_font(Typography::Role::Small);
          dl->AddText(ImVec2(std::floor(text_x), std::floor(c_min.y + 32.0f)),
                      ImGui::ColorConvertFloat4ToU32(status_text_col),
                      status_label);
        }
        dl->PopClipRect();

        ImGui::PopID();
      }
    }
  }
  ImGui::EndChild();
}

} // namespace MapEditor::UI::Dialogs
