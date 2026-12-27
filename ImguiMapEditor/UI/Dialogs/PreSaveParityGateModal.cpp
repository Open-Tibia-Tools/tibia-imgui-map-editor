#include "UI/Dialogs/PreSaveParityGateModal.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>
#include <string_view>
#include <utility>

namespace MapEditor::UI {
namespace {

namespace SC = SemanticColors;

constexpr const char *kPreSaveGateTitle =
    "Parity Errors Detected###MapParityPreSaveGateModal";
constexpr ImGuiWindowFlags kGateModalFlags =
    ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove;

template <size_t N, typename... Args>
[[nodiscard]] const char *formatToBuf(std::array<char, N> &buf,
                                      std::format_string<Args...> fmt_str,
                                      Args &&...args) {
  const auto res = std::format_to_n(buf.data(), N - 1, fmt_str,
                                    std::forward<Args>(args)...);
  *res.out = '\0';
  return buf.data();
}

void renderPreSaveErrorPreview(const PreSaveGateSummary &summary) {
  if (summary.top_errors.empty()) {
    return;
  }
  ImGui::Spacing();
  const float preview_h = std::min(
      150.0f, 26.0f * static_cast<float>(summary.top_errors.size() + 1u));
  if (ImGui::BeginChild("##GateErrorsPreview", ImVec2(520.0f, preview_h),
                        ImGuiChildFlags_Borders)) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 96> buf{};
    int idx = 0;
    for (const auto &err : summary.top_errors) {
      ImGui::PushID(idx++);
      const char *prefix =
          err.position.has_value()
              ? formatToBuf(buf, "[{}] ({},{},{})",
                            Services::parityRuleCode(err.rule), err.position->x,
                            err.position->y, err.position->z)
              : formatToBuf(buf, "[{}] Map",
                            Services::parityRuleCode(err.rule));
      ImGui::TextColored(SC::DangerText(), "%s", prefix);
      ImGui::SameLine();
      ImGui::TextUnformatted(err.message.c_str());
      ImGui::PopID();
    }
    if (summary.error_count > summary.top_errors.size()) {
      ImGui::TextColored(
          SC::MutedText(), "%s",
          formatToBuf(buf, "... and {} more error(s).",
                      summary.error_count - summary.top_errors.size()));
    }
  }
  ImGui::EndChild();
}

} // namespace

void PreSaveParityGateModal::open(PreSaveGateSummary summary) {
  summary_ = std::move(summary);
  if (pending_close_title_ == kPreSaveGateTitle) {
    pending_close_title_.clear();
  }
  should_open_ = true;
}

void PreSaveParityGateModal::close() noexcept {
  if (is_open_) {
    pending_close_title_ = kPreSaveGateTitle;
  }
  should_open_ = false;
  is_open_ = false;
  summary_ = PreSaveGateSummary{};
}

PreSaveGateResult PreSaveParityGateModal::render() {
  Utils::drainPendingPopupModalClose(pending_close_title_, kGateModalFlags);
  if (!should_open_ && !is_open_) {
    return PreSaveGateResult::None;
  }
  if (should_open_) {
    ImGui::OpenPopup(kPreSaveGateTitle);
    should_open_ = false;
    is_open_ = true;
  }

  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  PreSaveGateResult result = PreSaveGateResult::None;
  if (ImGui::BeginPopupModal(kPreSaveGateTitle, nullptr, kGateModalFlags)) {
    {
      Typography::ScopedFont title_font(Typography::Role::Title,
                                        Typography::Weight::Bold);
      ImGui::TextColored(SC::DangerText(),
                         ICON_FA_TRIANGLE_EXCLAMATION
                         " Critical Server Parity Errors Detected");
    }
    {
      Typography::ScopedFont body_font(Typography::Role::Body);
      ImGui::Spacing();
      std::array<char, 256> buf{};
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 500.0f);
      ImGui::TextUnformatted(formatToBuf(
          buf, "Found {} error(s) and {} warning(s) for {} ({}).",
          summary_.error_count, summary_.warning_count,
          summary_.map_name.empty() ? std::string_view("this map")
                                    : std::string_view(summary_.map_name),
          summary_.format_summary.empty()
              ? std::string_view("Active Format")
              : std::string_view(summary_.format_summary)));
      ImGui::TextColored(
          SC::MutedText(),
          "Saving with critical errors may cause the target server to reject or "
          "corrupt this map on load.");
      ImGui::PopTextWrapPos();

      renderPreSaveErrorPreview(summary_);

      if (summary_.fixable_count > 0u) {
        Typography::ScopedFont small_font(Typography::Role::Small);
        ImGui::TextColored(
            SC::InfoText(), "%s",
            formatToBuf(buf,
                        ICON_FA_WAND_MAGIC_SPARKLES
                        " Tip: {} issue(s) can be auto-fixed in Map Parity Validator.",
                        summary_.fixable_count));
      }

      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      // Pattern A right-aligned equal-width cluster: [Review Issues] [Save Anyway] [Cancel]
      constexpr const char *kReviewLabel = ICON_FA_LIST_CHECK " Review Issues";
      constexpr const char *kSaveLabel = ICON_FA_FLOPPY_DISK " Save Anyway";
      constexpr const char *kCancelLabel = ICON_FA_XMARK " Cancel";

      const float btn_w = Utils::computeClusterButtonWidth(
          {kReviewLabel, kSaveLabel, kCancelLabel}, 124.0f);
      const ImVec2 btn_size(btn_w, ImGui::GetFrameHeight());
      Utils::alignRightCluster(3u, btn_w);

      auto closeWith = [&](PreSaveGateResult r) {
        result = r;
        ImGui::CloseCurrentPopup();
        is_open_ = false;
      };

      if (Utils::renderAccentButton(kReviewLabel, SC::INFO, btn_size)) {
        closeWith(PreSaveGateResult::ReviewIssues);
      }
      Utils::SetTooltipOnHover(
          "Abort save and open Map Parity Validator to review and fix issues");

      ImGui::SameLine();
      if (Utils::renderAccentButton(kSaveLabel, SC::WARNING, btn_size)) {
        closeWith(PreSaveGateResult::SaveAnyway);
      }
      Utils::SetTooltipOnHover(
          "Proceed with saving the map despite critical parity errors");

      ImGui::SameLine();
      if (Utils::renderSubtleDismissButton(kCancelLabel, btn_size)) {
        closeWith(PreSaveGateResult::Cancel);
      }
      Utils::SetTooltipOnHover("Cancel save (Esc)");

      if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        closeWith(PreSaveGateResult::Cancel);
      }
    }
    ImGui::EndPopup();
  } else if (is_open_) {
    is_open_ = false;
    result = PreSaveGateResult::Cancel;
  }
  return result;
}

} // namespace MapEditor::UI
