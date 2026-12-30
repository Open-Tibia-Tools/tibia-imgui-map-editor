#include "UI/Dialogs/Replace/SavedRulesPanel.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/Replace/ReplaceGridSlotVisuals.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;
constexpr float kMinCardHeight = 56.0f;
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

  // Follow newly activated rule sets; keep user's single-click selection valid.
  if (ctx.active_rule_set_name != last_active_rule_set_name_) {
    last_active_rule_set_name_.assign(ctx.active_rule_set_name);
    if (containsName(ctx.saved_rule_names, ctx.active_rule_set_name)) {
      selected_name_.assign(ctx.active_rule_set_name);
    }
  }
  if (!containsName(ctx.saved_rule_names, selected_name_)) {
    if (containsName(ctx.saved_rule_names, ctx.active_rule_set_name)) {
      selected_name_.assign(ctx.active_rule_set_name);
    } else {
      selected_name_.clear();
    }
  }

  const bool has_rules =
      (ctx.rule_model != nullptr && ctx.rule_model->getRuleCount() > 0u);
  const std::string_view action_target =
      !selected_name_.empty() ? std::string_view(selected_name_)
                              : ctx.active_rule_set_name;
  const bool has_target = containsName(ctx.saved_rule_names, action_target);

  const float frame_h = ImGui::GetFrameHeight();
  constexpr float kGap = 2.0f;

  if (Utils::RenderSquareIconButton(
          "save_rules", ICON_FA_FLOPPY_DISK,
          has_rules ? "Save active rule set (Ctrl+S)"
                    : "Add at least one rule before saving",
          false, !has_rules, SC::INFO, frame_h)) {
    actions_out.push_back(SaveActiveRuleSetAction{});
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton(
          "save_rules_as", ICON_FA_FILE_CIRCLE_PLUS,
          has_rules ? "Save as new rule set (Ctrl+Shift+S)"
                    : "Add at least one rule before saving",
          false, !has_rules, SC::INFO, frame_h)) {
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
      const float title_h = ImGui::GetTextLineHeight();
      float sub_h = title_h;
      {
        Typography::ScopedFont sub_font(Typography::Role::Small);
        sub_h = ImGui::GetTextLineHeight();
      }
      constexpr float kPadY = 8.0f;
      constexpr float kLineGap = 4.0f;
      const float text_block_h = title_h + kLineGap + sub_h;
      const float card_h =
          std::max(kMinCardHeight, std::ceil(text_block_h + kPadY * 2.0f));

      for (size_t i = 0u; i < ctx.saved_rule_names.size(); ++i) {
        const std::string &name = ctx.saved_rule_names[i];
        const bool is_active =
            (!ctx.active_rule_set_name.empty() &&
             name == ctx.active_rule_set_name);
        const bool is_selected = (name == selected_name_);
        const bool can_load = !(is_active && !ctx.rules_dirty);

        ImGui::PushID(static_cast<int>(i));
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 c_min(std::floor(pos.x), std::floor(pos.y));
        const ImVec2 c_max(std::floor(pos.x + avail_w),
                           std::floor(pos.y + card_h));

        ImGui::InvisibleButton("##saved_rule_card", ImVec2(avail_w, card_h));
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
          selected_name_ = name;
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          selected_name_ = name;
          if (can_load) {
            actions_out.push_back(LoadRuleSetAction{name});
          }
        }

        if (ImGui::BeginPopupContextItem("##saved_rule_ctx")) {
          selected_name_ = name;
          if (ImGui::MenuItem(ICON_FA_FOLDER_OPEN " Load", nullptr, false,
                              can_load)) {
            actions_out.push_back(LoadRuleSetAction{name});
          }
          Utils::SetActionTooltip(
              can_load, "Load this saved rule set",
              "This rule set is already active with no unsaved changes");
          ImGui::Separator();
          if (ImGui::MenuItem(ICON_FA_PEN " Rename")) {
            actions_out.push_back(OpenRenameDialogAction{name});
          }
          if (ImGui::MenuItem(ICON_FA_TRASH " Delete")) {
            actions_out.push_back(DeleteRuleSetRequestedAction{name});
          }
          ImGui::EndPopup();
        }

        // Resolve semantic state colors across all 16 themes
        ImVec4 accent_bg = SC::INFO;
        ImVec4 strip_col = SC::InfoText();
        ImVec4 status_text_col = SC::BadgeMutedText();
        const char *status_label = "Double-click to load";
        if (is_active) {
          if (ctx.rules_dirty) {
            accent_bg = SC::WARNING;
            strip_col = SC::WarningText();
            status_text_col = SC::WarningText();
            status_label = "Unsaved changes";
          } else if (ctx.rules_just_saved) {
            accent_bg = SC::SAVED;
            strip_col = SC::SuccessText();
            status_text_col = SC::SuccessText();
            status_label = "Saved";
          } else {
            accent_bg = SC::INFO;
            strip_col = SC::InfoText();
            status_text_col = SC::InfoText();
            status_label = "Active";
          }
        }

        const ImVec4 bg_col =
            is_active
                ? SC::BadgeBg(accent_bg)
                : (hovered ? SC::FieldTint(SC::INFO, 0.14f)
                           : (is_selected
                                  ? SC::FieldTint(SC::INFO, 0.10f)
                                  : SC::FieldTint(SC::MUTED,
                                                  light_theme ? 0.06f : 0.08f)));
        const ImVec4 border_col =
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
                    kCardRounding, 0,
                    is_active ? 2.0f : (is_selected ? 1.5f : 1.0f));

        const float text_x = c_min.x + (is_active ? kStripWidth + 8.0f : 10.0f);
        const float text_right = c_max.x - 8.0f;
        const float max_text_w = std::max(16.0f, text_right - text_x);
        const float title_y =
            std::floor(c_min.y + std::max(kPadY, (card_h - text_block_h) * 0.5f));
        const float sub_y = std::floor(title_y + title_h + kLineGap);

        bool name_ellipsized = false;
        dl->PushClipRect(ImVec2(text_x, c_min.y + 4.0f),
                         ImVec2(text_right, c_max.y - 4.0f), true);
        {
          Typography::ScopedFont title_font(
              Typography::Role::Body,
              is_active ? Typography::Weight::Bold : Typography::Weight::Regular);
          std::array<char, 160> name_buf{};
          const std::string_view shown_name = ellipsizeUtf8Line(
              name, max_text_w, name_buf.data(), name_buf.size());
          name_ellipsized = (shown_name.data() == name_buf.data());
          dl->AddText(ImVec2(std::floor(text_x), title_y),
                      ImGui::ColorConvertFloat4ToU32(SC::TextPrimary()),
                      shown_name.data(), shown_name.data() + shown_name.size());
        }
        {
          Typography::ScopedFont sub_font(Typography::Role::Small);
          std::array<char, 64> sub_buf{};
          const std::string_view shown_sub = ellipsizeUtf8Line(
              status_label, max_text_w, sub_buf.data(), sub_buf.size());
          dl->AddText(ImVec2(std::floor(text_x), sub_y),
                      ImGui::ColorConvertFloat4ToU32(status_text_col),
                      shown_sub.data(), shown_sub.data() + shown_sub.size());
        }
        dl->PopClipRect();

        if (hovered && name_ellipsized &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
          if (ImGui::BeginTooltip()) {
            ImGui::TextUnformatted(name.data(), name.data() + name.size());
            ImGui::EndTooltip();
          }
        }

        ImGui::PopID();
      }
    }
  }
  ImGui::EndChild();
}

} // namespace MapEditor::UI::Dialogs
