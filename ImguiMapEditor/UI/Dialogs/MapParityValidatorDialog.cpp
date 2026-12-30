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
    "Map Diagnostics###MapParityValidatorDialog";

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

[[nodiscard]] bool renderFilterPill(const char *label, bool active,
                                    const ImVec4 &accent,
                                    const ImVec4 &inactive_text) {
  const ImVec4 bg = active ? accent : SC::BadgeBg(accent);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, active ? 0.0f : 1.0f);
  ImGui::PushStyleColor(ImGuiCol_Button, bg);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                        SC::Lighten(bg, active ? 0.12f : 0.08f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                        SC::Darken(bg, active ? 0.12f : 0.05f));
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
  case 3: {
    const int cmp = a.message.compare(b.message);
    return cmp != 0 ? cmp < 0 : a.id < b.id;
  }
  default:
    return a.id < b.id;
  }
}

} // namespace

void MapParityValidatorDialog::open() noexcept {
  is_open_ = true;
  escape_guard_.reset();
}
void MapParityValidatorDialog::close() noexcept {
  is_open_ = false;
  escape_guard_.reset();
}

void MapParityValidatorDialog::reset() noexcept {
  escape_guard_.reset();
  selected_issue_id_ = 0u;
  filtered_indices_.clear();
  filter_dirty_ = true;
  cached_report_ptr_ = nullptr;
  cached_report_data_ = nullptr;
  cached_report_revision_ = 0u;
  cached_report_size_ = 0u;
  cached_error_count_ = 0u;
  cached_warning_count_ = 0u;
  cached_info_count_ = 0u;
  cached_search_text_.clear();
}

void MapParityValidatorDialog::syncFilteredIndices(
    const Services::ParityScanReport *report) {
  if (!report) {
    if (filter_dirty_ || cached_report_ptr_ != nullptr ||
        !filtered_indices_.empty()) {
      filtered_indices_.clear();
      cached_report_ptr_ = nullptr;
      cached_report_data_ = nullptr;
      cached_report_revision_ = 0u;
      cached_report_size_ = 0u;
      cached_error_count_ = 0u;
      cached_warning_count_ = 0u;
      cached_info_count_ = 0u;
      filter_dirty_ = false;
    }
    return;
  }

  const std::string_view current_search(search_buf_.data());
  const bool report_changed =
      (report != cached_report_ptr_) ||
      (report->revision != cached_report_revision_) ||
      (report->issues.size() != cached_report_size_) ||
      (report->issues.data() != cached_report_data_) ||
      (report->error_count != cached_error_count_) ||
      (report->warning_count != cached_warning_count_) ||
      (report->info_count != cached_info_count_);

  const bool filter_changed =
      filter_dirty_ || report_changed ||
      (severity_filter_ != cached_severity_filter_) ||
      (current_search != cached_search_text_);

  if (filter_changed) {
    rebuildFilteredIndices(report);
    cached_report_ptr_ = report;
    cached_report_data_ = report->issues.data();
    cached_report_revision_ = report->revision;
    cached_report_size_ = report->issues.size();
    cached_error_count_ = report->error_count;
    cached_warning_count_ = report->warning_count;
    cached_info_count_ = report->info_count;
    cached_severity_filter_ = severity_filter_;
    cached_search_text_.assign(current_search.data(), current_search.size());
    cached_sort_column_ = sort_column_;
    cached_sort_ascending_ = sort_ascending_;
    filter_dirty_ = false;
    return;
  }

  if (sort_column_ != cached_sort_column_ ||
      sort_ascending_ != cached_sort_ascending_) {
    sortFilteredIndices(*report);
    cached_sort_column_ = sort_column_;
    cached_sort_ascending_ = sort_ascending_;
  }
}

void MapParityValidatorDialog::rebuildFilteredIndices(
    const Services::ParityScanReport *report) {
  filtered_indices_.clear();
  if (!report) {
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
    const ParityValidatorViewModel &view) {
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
}

void MapParityValidatorDialog::renderScanProgressBar(
    const Services::ParityScanProgress &progress, PendingActions &pending) {
  const float frame_h = ImGui::GetFrameHeight();
  constexpr float kGap = 6.0f;
  constexpr const char *kStopLabel = ICON_FA_STOP " Stop";
  const float stop_w = ImGui::CalcTextSize(kStopLabel).x +
                       ImGui::GetStyle().FramePadding.x * 2.0f + 16.0f;
  const float bar_w =
      std::max(120.0f, ImGui::GetContentRegionAvail().x - stop_w - kGap);

  const float frac = std::clamp(progress.fraction(), 0.0f, 1.0f);
  const int pct = static_cast<int>(frac * 100.0f + 0.5f);
  std::array<char, 128> overlay{};
  (void)formatToBuf(overlay, "Scanning chunks... {} / {} ({}%) | {} issue(s)",
                    progress.chunks_scanned, progress.chunks_total, pct,
                    progress.issues_found);

  ImGui::ProgressBar(frac, ImVec2(bar_w, frame_h), overlay.data());
  ImGui::SameLine(0.0f, kGap);
  if (Utils::renderAccentButton(kStopLabel, SC::DANGER,
                                ImVec2(stop_w, frame_h))) {
    pending.stop_scan = true;
  }
  Utils::SetTooltipOnHover("Stop active parity scan");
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

  syncFilteredIndices(view.report);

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
    if (view.scan_progress.active) {
      ImGui::TextColored(
          SC::MutedText(),
          ICON_FA_SPINNER " Scanning map chunks for server parity issues...");
    } else {
      ImGui::TextColored(
          SC::SuccessText(),
          ICON_FA_CIRCLE_CHECK
          " No server parity issues detected for the active format.");
    }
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
                                ImGuiTableColumnFlags_PreferSortDescending,
                            88.0f);
    ImGui::TableSetupColumn("Rule", ImGuiTableColumnFlags_WidthFixed, 178.0f);
    ImGui::TableSetupColumn("Location", ImGuiTableColumnFlags_WidthFixed,
                            118.0f);
    ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch,
                            1.0f);
    ImGui::TableSetupColumn("Action",
                            ImGuiTableColumnFlags_WidthFixed |
                                ImGuiTableColumnFlags_NoSort,
                            72.0f);
    ImGui::TableHeadersRow();

    if (ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs();
        specs && specs->SpecsDirty && specs->SpecsCount > 0) {
      const int next_col = specs->Specs[0].ColumnIndex;
      const bool next_asc =
          (specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
      if (next_col != sort_column_ || next_asc != sort_ascending_) {
        sort_column_ = next_col;
        sort_ascending_ = next_asc;
        sortFilteredIndices(*view.report);
        cached_sort_column_ = sort_column_;
        cached_sort_ascending_ = sort_ascending_;
      }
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
                  text_buf, ICON_FA_LOCATION_DOT " ({}, {}, {})##jump", p.x,
                  p.y, p.z))) {
            selected_issue_id_ = issue.id;
            pending.jump_to_pos = p;
          }
          Utils::SetTooltipOnHover(formatToBuf(
              text_buf, "Jump camera to ({}, {}, {})", p.x, p.y, p.z));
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
          Utils::SetTooltipOnHover(
              "Apply safe undoable fix (Ctrl+Z supported)");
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
  const float btn_w = Utils::computeClusterButtonWidth(
      {fix_lbl, kRescanLabel, kCloseLabel}, 115.0f);
  const ImVec2 btn_size(btn_w, ImGui::GetFrameHeight());
  Utils::alignRightCluster(3u, btn_w);

  const bool scanning = view.scan_progress.active;
  const bool fix_enabled = view.has_map && !scanning && fixable > 0u;
  const std::string_view fix_disabled_tip =
      !view.has_map
          ? std::string_view("No active map loaded")
          : (scanning ? std::string_view("Wait for parity scan to complete or click Stop")
                      : std::string_view("No auto-fixable parity issues in current scan"));
  if (Utils::renderAccentButton(fix_lbl, SC::INFO, btn_size, !fix_enabled)) {
    pending.fix_all_safe = true;
  }
  Utils::SetActionTooltip(
      fix_enabled,
      "Apply all safe undoable parity fixes in one undo step (Ctrl+Z)",
      fix_disabled_tip);

  ImGui::SameLine();
  const bool rescan_enabled = view.has_map && !scanning;
  if (Utils::renderNeutralButton(kRescanLabel, btn_size, !rescan_enabled)) {
    pending.rescan = true;
  }
  Utils::SetActionTooltip(
      rescan_enabled, "Rescan active map for server parity issues",
      scanning ? "Parity scan is currently running" : "No active map loaded");

  ImGui::SameLine();
  if (Utils::renderSubtleDismissButton(kCloseLabel, btn_size)) {
    pending.close_requested = true;
  }
  Utils::SetActionTooltip(true, "Close validator window (Esc)", {});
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

    renderTopBar(view);
    if (view.scan_progress.active) {
      ImGui::Spacing();
      renderScanProgressBar(view.scan_progress, pending);
    }
    ImGui::Spacing();
    renderFilterBar(view);
    ImGui::Spacing();

    const float footer_h = ImGui::GetFrameHeightWithSpacing() +
                           ImGui::GetStyle().ItemSpacing.y * 2.0f;
    const float body_h =
        std::max(140.0f, ImGui::GetContentRegionAvail().y - footer_h);
    renderResultsTable(view, body_h, pending);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(view, pending);
    if (escape_guard_.consumeEscapeIfSafe()) {
      open_flag = false;
    }
  }
  ImGui::End();

  if (!open_flag) {
    pending.close_requested = true;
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
  if (pending.stop_scan && callbacks.on_stop_scan) {
    callbacks.on_stop_scan();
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

} // namespace MapEditor::UI
