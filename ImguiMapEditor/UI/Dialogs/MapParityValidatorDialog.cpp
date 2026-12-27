#include "UI/Dialogs/MapParityValidatorDialog.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cfloat>
#include <format>
#include <imgui.h>
#include <utility>

namespace MapEditor::UI {
namespace {

namespace SC = SemanticColors;

constexpr const char *kMainWindowTitle =
    "Map Parity Validator###MapParityValidatorDialog";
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

[[nodiscard]] const char *severityIcon(Services::ParitySeverity sev) noexcept {
  switch (sev) {
  case Services::ParitySeverity::Error:   return ICON_FA_CIRCLE_XMARK;
  case Services::ParitySeverity::Warning: return ICON_FA_TRIANGLE_EXCLAMATION;
  case Services::ParitySeverity::Info:
  default:                                return ICON_FA_CIRCLE_INFO;
  }
}

[[nodiscard]] ImVec4 severityTextColor(Services::ParitySeverity sev) {
  switch (sev) {
  case Services::ParitySeverity::Error:   return SC::DangerText();
  case Services::ParitySeverity::Warning: return SC::WarningText();
  case Services::ParitySeverity::Info:
  default:                                return SC::InfoText();
  }
}

[[nodiscard]] float alignPatternACluster3(const char *a, const char *b,
                                          const char *c, float min_w) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
  const float btn_w = std::max(
      min_w, std::max({ImGui::CalcTextSize(a).x, ImGui::CalcTextSize(b).x,
                       ImGui::CalcTextSize(c).x}) +
                 pad_x);
  const float total_w = btn_w * 3.0f + style.ItemSpacing.x * 2.0f;
  ImGui::SetCursorPosX(
      ImGui::GetCursorPosX() +
      std::max(0.0f, ImGui::GetContentRegionAvail().x - total_w));
  return btn_w;
}

[[nodiscard]] bool renderAccentButton(const char *label, const ImVec2 &size,
                                      const ImVec4 &accent, bool disabled) {
  ImGui::BeginDisabled(disabled);
  ImGui::PushStyleColor(ImGuiCol_Button, accent);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(accent));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(accent));
  ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(accent));
  const bool pressed = ImGui::Button(label, size);
  ImGui::PopStyleColor(4);
  ImGui::EndDisabled();
  return pressed;
}

[[nodiscard]] bool renderSubtleDismissButton(const char *label,
                                             const ImVec2 &size) {
  ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
  bg.w *= 0.45f;
  ImGui::PushStyleColor(ImGuiCol_Button, bg);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  const bool pressed = ImGui::Button(label, size);
  ImGui::PopStyleVar(1);
  ImGui::PopStyleColor(1);
  return pressed;
}

[[nodiscard]] bool renderFilterPill(const char *label, bool active,
                                    const ImVec4 &accent,
                                    const ImVec4 &inactive_text) {
  const ImVec4 bg = active ? accent : SC::BadgeBg(accent);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, active ? 0.0f : 1.0f);
  ImGui::PushStyleColor(ImGuiCol_Button, bg);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(bg, active ? 0.12f : 0.08f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(bg, active ? 0.12f : 0.05f));
  ImGui::PushStyleColor(ImGuiCol_Text,
                        active ? SC::AccentButtonText(accent) : inactive_text);
  const bool clicked = ImGui::Button(label);
  ImGui::PopStyleColor(4);
  ImGui::PopStyleVar(2);
  return clicked;
}

[[nodiscard]] bool matchesSeverityFilter(Services::ParitySeverity severity,
                                         ParitySeverityFilter filter) noexcept {
  switch (filter) {
  case ParitySeverityFilter::All:      return true;
  case ParitySeverityFilter::Errors:   return severity == Services::ParitySeverity::Error;
  case ParitySeverityFilter::Warnings: return severity == Services::ParitySeverity::Warning;
  case ParitySeverityFilter::Info:     return severity == Services::ParitySeverity::Info;
  }
  return true;
}

[[nodiscard]] bool matchesSearchFilter(const Services::ParityIssue &issue,
                                       std::string_view needle) {
  if (needle.empty()) {
    return true;
  }
  if (MapEditor::Utils::containsInsensitive(Services::parityRuleCode(issue.rule),
                                            needle) ||
      MapEditor::Utils::containsInsensitive(
          Services::parityRuleLabel(issue.rule), needle) ||
      MapEditor::Utils::containsInsensitive(issue.message, needle) ||
      MapEditor::Utils::containsInsensitive(
          Services::paritySeverityLabel(issue.severity), needle)) {
    return true;
  }
  if (issue.position.has_value()) {
    std::array<char, 48> pos_buf{};
    const auto &p = *issue.position;
    if (std::string_view(formatToBuf(pos_buf, "{},{},{}", p.x, p.y, p.z))
            .find(needle) != std::string_view::npos) {
      return true;
    }
    if (std::string_view(formatToBuf(pos_buf, "({}, {}, {})", p.x, p.y, p.z))
            .find(needle) != std::string_view::npos) {
      return true;
    }
  } else if (MapEditor::Utils::containsInsensitive("Map", needle)) {
    return true;
  }
  return false;
}

[[nodiscard]] bool compareIssues(const Services::ParityIssue &a,
                                 const Services::ParityIssue &b,
                                 int col) noexcept {
  switch (col) {
  case 0:
    return a.severity != b.severity
               ? static_cast<uint8_t>(a.severity) <
                     static_cast<uint8_t>(b.severity)
               : a.id < b.id;
  case 1: {
    const auto ca = Services::parityRuleCode(a.rule);
    const auto cb = Services::parityRuleCode(b.rule);
    if (ca != cb) {
      return ca < cb;
    }
    const auto la = Services::parityRuleLabel(a.rule);
    const auto lb = Services::parityRuleLabel(b.rule);
    return la != lb ? la < lb : a.id < b.id;
  }
  case 2:
    if (a.position.has_value() != b.position.has_value()) {
      return a.position.has_value() < b.position.has_value();
    }
    return (a.position.has_value() && *a.position != *b.position)
               ? (*a.position < *b.position)
               : (a.id < b.id);
  case 3:
    return a.message != b.message ? a.message < b.message : a.id < b.id;
  default:
    return a.id < b.id;
  }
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

void MapParityValidatorDialog::open() noexcept { is_open_ = true; }
void MapParityValidatorDialog::close() noexcept { is_open_ = false; }

void MapParityValidatorDialog::openPreSaveGate(PreSaveGateSummary summary) {
  gate_summary_ = std::move(summary);
  if (gate_pending_close_title_ == kPreSaveGateTitle) {
    gate_pending_close_title_.clear();
  }
  gate_should_open_ = true;
}

void MapParityValidatorDialog::closePreSaveGate() noexcept {
  if (gate_open_) {
    gate_pending_close_title_ = kPreSaveGateTitle;
  }
  gate_should_open_ = false;
  gate_open_ = false;
  gate_summary_ = PreSaveGateSummary{};
}

void MapParityValidatorDialog::reset() noexcept {
  closePreSaveGate();
  selected_issue_id_ = 0u;
  last_filtered_count_ = 0u;
  filtered_indices_.clear();
}

void MapParityValidatorDialog::setSearchFilter(std::string_view text) noexcept {
  (void)formatToBuf(search_buf_, "{}", text);
}

void MapParityValidatorDialog::rebuildFilteredIndices(
    const Services::ParityScanReport *report) {
  filtered_indices_.clear();
  if (!report) {
    last_filtered_count_ = 0u;
    return;
  }
  const std::string_view needle(search_buf_.data());
  filtered_indices_.reserve(report->issues.size());
  for (size_t i = 0; i < report->issues.size(); ++i) {
    const auto &issue = report->issues[i];
    if (matchesSeverityFilter(issue.severity, severity_filter_) &&
        matchesSearchFilter(issue, needle)) {
      filtered_indices_.push_back(i);
    }
  }
  sortFilteredIndices(*report);
  last_filtered_count_ = filtered_indices_.size();
}

void MapParityValidatorDialog::sortFilteredIndices(
    const Services::ParityScanReport &report) {
  std::sort(filtered_indices_.begin(), filtered_indices_.end(),
            [&](size_t ia, size_t ib) {
              const auto &a = report.issues[ia];
              const auto &b = report.issues[ib];
              return sort_ascending_ ? compareIssues(a, b, sort_column_)
                                     : compareIssues(b, a, sort_column_);
            });
}

void MapParityValidatorDialog::renderTopBar(
    const ParityValidatorViewModel &view, PendingActions &pending) {
  ImGui::AlignTextToFramePadding();
  if (view.has_map) {
    std::array<char, 256> hdr_buf{};
    ImGui::TextColored(
        SC::HeaderText(), "%s",
        formatToBuf(hdr_buf, ICON_FA_SHIELD_HALVED " {} | {}",
                    view.map_name.empty() ? std::string_view("Untitled Map")
                                          : std::string_view(view.map_name),
                    view.format_summary.empty()
                        ? std::string_view("Unknown Format")
                        : std::string_view(view.format_summary)));
  } else {
    ImGui::TextColored(SC::MutedText(),
                       ICON_FA_SHIELD_HALVED " No active map loaded.");
  }

  constexpr const char *kOverlayLabel = "Show Parity Overlay";
  const float checkbox_w = ImGui::GetFrameHeight() +
                           ImGui::GetStyle().ItemInnerSpacing.x +
                           ImGui::CalcTextSize(kOverlayLabel).x;
  if (ImGui::GetContentRegionAvail().x > checkbox_w + 16.0f) {
    ImGui::SameLine();
    const float rem = ImGui::GetContentRegionAvail().x;
    if (rem > checkbox_w) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rem - checkbox_w);
    }
  }
  bool overlay_enabled = view.show_parity_overlay;
  if (ImGui::Checkbox(kOverlayLabel, &overlay_enabled)) {
    pending.toggle_overlay = overlay_enabled;
  }
  Utils::SetTooltipOnHover(
      "Highlight tiles with parity errors and warnings on the map viewport");
}

void MapParityValidatorDialog::renderFilterBar(
    const ParityValidatorViewModel &view) {
  const size_t total = view.report ? view.report->issues.size() : 0u;
  const size_t errors = view.report ? view.report->error_count : 0u;
  const size_t warnings = view.report ? view.report->warning_count : 0u;
  const size_t infos = view.report ? view.report->info_count : 0u;

  std::array<char, 64> pill_buf{};
  auto pill = [&](ParitySeverityFilter f, const char *lbl, const ImVec4 &acc,
                  const ImVec4 &txt, bool same_line) {
    if (same_line) {
      ImGui::SameLine();
    }
    if (renderFilterPill(lbl, severity_filter_ == f, acc, txt)) {
      severity_filter_ = f;
    }
  };
  pill(ParitySeverityFilter::All, formatToBuf(pill_buf, "All ({})##pf_all", total),
       SC::INFO, SC::TextPrimary(), false);
  pill(ParitySeverityFilter::Errors,
       formatToBuf(pill_buf, ICON_FA_CIRCLE_XMARK " Errors ({})##pf_err", errors),
       SC::DANGER, SC::DangerText(), true);
  pill(ParitySeverityFilter::Warnings,
       formatToBuf(pill_buf, ICON_FA_TRIANGLE_EXCLAMATION " Warnings ({})##pf_warn",
                   warnings),
       SC::WARNING, SC::WarningText(), true);
  pill(ParitySeverityFilter::Info,
       formatToBuf(pill_buf, ICON_FA_CIRCLE_INFO " Info ({})##pf_info", infos),
       SC::INFO, SC::InfoText(), true);

  ImGui::SameLine(0.0f, 12.0f);
  const float frame_h = ImGui::GetFrameHeight();
  const bool has_search = search_buf_[0] != '\0';
  if (ImGui::GetContentRegionAvail().x < 180.0f) {
    ImGui::NewLine();
  }
  const float avail = ImGui::GetContentRegionAvail().x;
  ImGui::SetNextItemWidth(
      std::max(120.0f, has_search ? (avail - frame_h - 4.0f) : avail));
  ImGui::InputTextWithHint("##parity_search",
                           "Filter rule, code, location, message...",
                           search_buf_.data(), search_buf_.size());
  if (has_search) {
    ImGui::SameLine(0.0f, 4.0f);
    if (ImGui::Button(ICON_FA_XMARK "##clear_parity_search",
                      ImVec2(frame_h, frame_h))) {
      search_buf_[0] = '\0';
    }
    Utils::SetTooltipOnHover("Clear search filter");
  }

  rebuildFilteredIndices(view.report);

  if (view.has_map && view.report) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 192> stats_buf{};
    const auto &st = view.report->stats;
    ImGui::TextColored(
        SC::MutedText(), "%s",
        formatToBuf(
            stats_buf,
            "Showing {} of {} issue(s) | Chunks: {} ({} cached) | Scan: {:.2f} ms",
            filtered_indices_.size(), total, st.chunks_total, st.chunks_reused,
            st.scan_time_ms));
  }
}

void MapParityValidatorDialog::renderResultsTable(
    const ParityValidatorViewModel &view, float height,
    PendingActions &pending) {
  ImGui::BeginChild("##ParityResultsHost", ImVec2(0.0f, height),
                    ImGuiChildFlags_Borders);

  if (!view.has_map) {
    ImGui::TextColored(SC::MutedText(), "Open a map to run parity validation.");
    ImGui::EndChild();
    return;
  }
  if (!view.report || view.report->empty()) {
    ImGui::TextColored(
        SC::SuccessText(),
        ICON_FA_CIRCLE_CHECK
        " No server parity issues detected for the active format.");
    ImGui::EndChild();
    return;
  }
  if (filtered_indices_.empty()) {
    ImGui::TextColored(
        SC::MutedText(),
        "No parity issues match the active severity or search filter.");
    ImGui::EndChild();
    return;
  }

  constexpr ImGuiTableFlags kTableFlags =
      ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
      ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
      ImGuiTableFlags_Sortable | ImGuiTableFlags_SizingStretchProp;

  if (ImGui::BeginTable("##ParityIssuesTable", 5, kTableFlags)) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Severity",
                            ImGuiTableColumnFlags_WidthFixed |
                                ImGuiTableColumnFlags_DefaultSort |
                                ImGuiTableColumnFlags_PreferSortDescending, 88.0f);
    ImGui::TableSetupColumn("Rule", ImGuiTableColumnFlags_WidthFixed, 178.0f);
    ImGui::TableSetupColumn("Location", ImGuiTableColumnFlags_WidthFixed, 118.0f);
    ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Action",
                            ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoSort,
                            72.0f);
    ImGui::TableHeadersRow();

    if (ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs();
        specs && specs->SpecsDirty && specs->SpecsCount > 0) {
      sort_column_ = specs->Specs[0].ColumnIndex;
      sort_ascending_ =
          (specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
      sortFilteredIndices(*view.report);
      specs->SpecsDirty = false;
    }

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(filtered_indices_.size()));
    std::array<char, 128> text_buf{};

    while (clipper.Step()) {
      for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
        const Services::ParityIssue &issue =
            view.report->issues[filtered_indices_[static_cast<size_t>(row)]];
        ImGui::PushID(static_cast<int>(issue.id));
        ImGui::TableNextRow();

        ImGui::TableNextColumn();
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::Selectable("##row_sel", selected_issue_id_ == issue.id,
                              ImGuiSelectableFlags_SpanAllColumns |
                                  ImGuiSelectableFlags_AllowDoubleClick)) {
          selected_issue_id_ = issue.id;
          if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
              issue.position.has_value()) {
            pending.jump_to_pos = *issue.position;
          }
        }
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextColored(
            severityTextColor(issue.severity), "%s",
            formatToBuf(text_buf, "{} {}", severityIcon(issue.severity),
                        Services::paritySeverityLabel(issue.severity)));

        ImGui::TableNextColumn();
        const char *rule_txt = formatToBuf(
            text_buf, "{} | {}", Services::parityRuleCode(issue.rule),
            Services::parityRuleLabel(issue.rule));
        ImGui::TextUnformatted(rule_txt);
        Utils::SetTooltipOnHover(rule_txt);

        ImGui::TableNextColumn();
        if (issue.position.has_value()) {
          const auto &p = *issue.position;
          if (ImGui::SmallButton(formatToBuf(
                  text_buf, ICON_FA_LOCATION_DOT " ({}, {}, {})##jump",
                  p.x, p.y, p.z))) {
            selected_issue_id_ = issue.id;
            pending.jump_to_pos = p;
          }
          Utils::SetTooltipOnHover(
              formatToBuf(text_buf, "Jump camera to ({}, {}, {})", p.x, p.y, p.z));
        } else {
          ImGui::TextColored(SC::MutedText(), "Map");
          if (issue.entity_id != 0u) {
            Utils::SetTooltipOnHover(formatToBuf(
                text_buf, "Map-level issue (Entity ID {})", issue.entity_id));
          }
        }

        ImGui::TableNextColumn();
        ImGui::TextUnformatted(issue.message.c_str());
        if (ImGui::IsItemHovered() && !issue.message.empty()) {
          ImGui::BeginTooltip();
          ImGui::PushTextWrapPos(460.0f);
          ImGui::TextUnformatted(issue.message.c_str());
          ImGui::PopTextWrapPos();
          ImGui::EndTooltip();
        }

        ImGui::TableNextColumn();
        if (issue.can_auto_fix) {
          if (ImGui::SmallButton(ICON_FA_WRENCH " Fix##fix_btn")) {
            selected_issue_id_ = issue.id;
            pending.fix_issue_id = issue.id;
          }
          Utils::SetTooltipOnHover("Apply safe undoable fix (Ctrl+Z supported)");
        } else {
          ImGui::TextColored(SC::MutedText(), "-");
        }
        ImGui::PopID();
      }
    }
    ImGui::EndTable();
  }
  ImGui::EndChild();
}

void MapParityValidatorDialog::renderFooter(
    const ParityValidatorViewModel &view, PendingActions &pending) {
  const size_t fixable = view.report ? view.report->fixable_count : 0u;
  std::array<char, 64> fix_all_buf{};
  const char *fix_lbl = formatToBuf(
      fix_all_buf, ICON_FA_WAND_MAGIC_SPARKLES " Fix All Safe ({})", fixable);
  constexpr const char *kRescanLabel = ICON_FA_ARROWS_ROTATE " Rescan";
  constexpr const char *kCloseLabel = ICON_FA_XMARK " Close";

  // Pattern A right-aligned equal-width cluster: [Fix All Safe (N)] [Rescan] [Close]
  const float btn_w =
      alignPatternACluster3(fix_lbl, kRescanLabel, kCloseLabel, 115.0f);
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const bool fix_disabled = (!view.has_map || fixable == 0u);
  if (renderAccentButton(fix_lbl, ImVec2(btn_w, 0.0f), SC::INFO, fix_disabled)) {
    pending.fix_all_safe = true;
  }
  Utils::SetTooltipOnHover(
      fix_disabled
          ? "No auto-fixable parity issues in current scan"
          : "Apply all safe undoable parity fixes in one undo step (Ctrl+Z)",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine(0.0f, spacing);
  ImGui::BeginDisabled(!view.has_map);
  if (ImGui::Button(kRescanLabel, ImVec2(btn_w, 0.0f))) {
    pending.rescan = true;
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover("Rescan active map for server parity issues",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine(0.0f, spacing);
  if (renderSubtleDismissButton(kCloseLabel, ImVec2(btn_w, 0.0f))) {
    pending.close_requested = true;
  }
  Utils::SetTooltipOnHover("Close validator window (Esc)");
}

void MapParityValidatorDialog::render(
    const ParityValidatorViewModel &view,
    const ParityValidatorCallbacks &callbacks) {
  if (!is_open_) {
    return;
  }

  ImGui::SetNextWindowSize(ImVec2(920.0f, 540.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints(ImVec2(680.0f, 380.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  PendingActions pending{};
  bool open_flag = is_open_;
  if (ImGui::Begin(kMainWindowTitle, &open_flag,
                   ImGuiWindowFlags_NoCollapse)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::GetIO().WantTextInput && !isPreSaveGateOpen() &&
        ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      open_flag = false;
    }

    renderTopBar(view, pending);
    ImGui::Spacing();
    renderFilterBar(view);
    ImGui::Spacing();

    const float footer_h =
        ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f;
    const float body_h =
        std::max(140.0f, ImGui::GetContentRegionAvail().y - footer_h);
    renderResultsTable(view, body_h, pending);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(view, pending);
  }
  ImGui::End();

  if (!open_flag) {
    pending.close_requested = true;
  }
  if (pending.toggle_overlay.has_value() && callbacks.on_toggle_parity_overlay) {
    callbacks.on_toggle_parity_overlay(*pending.toggle_overlay);
  }
  if (pending.jump_to_pos.has_value() && callbacks.on_jump_to_pos) {
    callbacks.on_jump_to_pos(*pending.jump_to_pos);
  }
  if (pending.fix_issue_id.has_value() && callbacks.on_fix_issue) {
    callbacks.on_fix_issue(*pending.fix_issue_id);
  }
  if (pending.fix_all_safe && callbacks.on_fix_all_safe) {
    callbacks.on_fix_all_safe();
  }
  if (pending.rescan && callbacks.on_rescan) {
    callbacks.on_rescan();
  }
  if (pending.close_requested) {
    close();
    if (callbacks.on_close) {
      callbacks.on_close();
    }
  }
}

PreSaveGateResult MapParityValidatorDialog::renderPreSaveGateModal() {
  Utils::drainPendingPopupModalClose(gate_pending_close_title_,
                                     kGateModalFlags);
  if (!gate_should_open_ && !gate_open_) {
    return PreSaveGateResult::None;
  }
  if (gate_should_open_) {
    ImGui::OpenPopup(kPreSaveGateTitle);
    gate_should_open_ = false;
    gate_open_ = true;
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
          gate_summary_.error_count, gate_summary_.warning_count,
          gate_summary_.map_name.empty() ? std::string_view("this map")
                                         : std::string_view(gate_summary_.map_name),
          gate_summary_.format_summary.empty()
              ? std::string_view("Active Format")
              : std::string_view(gate_summary_.format_summary)));
      ImGui::TextColored(
          SC::MutedText(),
          "Saving with critical errors may cause the target server to reject or "
          "corrupt this map on load.");
      ImGui::PopTextWrapPos();

      renderPreSaveErrorPreview(gate_summary_);

      if (gate_summary_.fixable_count > 0u) {
        Typography::ScopedFont small_font(Typography::Role::Small);
        ImGui::TextColored(
            SC::InfoText(), "%s",
            formatToBuf(buf,
                        ICON_FA_WAND_MAGIC_SPARKLES
                        " Tip: {} issue(s) can be auto-fixed in Map Parity Validator.",
                        gate_summary_.fixable_count));
      }

      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      // Pattern A right-aligned equal-width cluster: [Review Issues] [Save Anyway] [Cancel]
      constexpr const char *kReviewLabel = ICON_FA_LIST_CHECK " Review Issues";
      constexpr const char *kSaveLabel = ICON_FA_FLOPPY_DISK " Save Anyway";
      constexpr const char *kCancelLabel = ICON_FA_XMARK " Cancel";

      const float btn_w =
          alignPatternACluster3(kReviewLabel, kSaveLabel, kCancelLabel, 124.0f);
      const float spacing = ImGui::GetStyle().ItemSpacing.x;
      auto closeWith = [&](PreSaveGateResult r) {
        result = r;
        ImGui::CloseCurrentPopup();
        gate_open_ = false;
      };

      if (renderAccentButton(kReviewLabel, ImVec2(btn_w, 0.0f), SC::INFO, false)) {
        closeWith(PreSaveGateResult::ReviewIssues);
      }
      Utils::SetTooltipOnHover(
          "Abort save and open Map Parity Validator to review and fix issues");

      ImGui::SameLine(0.0f, spacing);
      if (renderAccentButton(kSaveLabel, ImVec2(btn_w, 0.0f), SC::WARNING, false)) {
        closeWith(PreSaveGateResult::SaveAnyway);
      }
      Utils::SetTooltipOnHover(
          "Proceed with saving the map despite critical parity errors");

      ImGui::SameLine(0.0f, spacing);
      if (renderSubtleDismissButton(kCancelLabel, ImVec2(btn_w, 0.0f))) {
        closeWith(PreSaveGateResult::Cancel);
      }
      Utils::SetTooltipOnHover("Cancel save (Esc)");

      if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        closeWith(PreSaveGateResult::Cancel);
      }
    }
    ImGui::EndPopup();
  } else if (gate_open_) {
    gate_open_ = false;
    result = PreSaveGateResult::Cancel;
  }
  return result;
}

} // namespace MapEditor::UI
