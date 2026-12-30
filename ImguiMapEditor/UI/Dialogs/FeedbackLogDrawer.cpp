#include "UI/Dialogs/FeedbackLogDrawer.h"

#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/FeedbackBanner.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <format>
#include <imgui.h>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;
using Core::UserFeedback::Severity;
using Services::UserFeedback::FeedbackLogEntry;

constexpr float kDefaultDrawerWidth = 680.0f;
constexpr float kDefaultDrawerHeight = 440.0f;
constexpr float kMinDrawerWidth = 480.0f;
constexpr float kMinDrawerHeight = 300.0f;
constexpr size_t kClippedDetailThreshold = 20u;

[[nodiscard]] std::string
formatShortTimestamp(std::chrono::system_clock::time_point tp) {
  const std::time_t raw_time = std::chrono::system_clock::to_time_t(tp);
  std::tm local_tm{};
#ifdef _WIN32
  if (localtime_s(&local_tm, &raw_time) != 0) {
    return "00:00:00";
  }
#else
  if (localtime_r(&raw_time, &local_tm) == nullptr) {
    return "00:00:00";
  }
#endif
  return std::format("{:02d}:{:02d}:{:02d}", local_tm.tm_hour, local_tm.tm_min,
                     local_tm.tm_sec);
}

[[nodiscard]] const char *severityName(Severity severity) noexcept {
  switch (severity) {
  case Severity::Info:
    return "INFO";
  case Severity::Success:
    return "OK";
  case Severity::Warning:
    return "WARN";
  case Severity::Error:
    return "ERROR";
  }
  return "INFO";
}

[[nodiscard]] std::string formatAllEntriesForClipboard(
    const std::vector<FeedbackLogEntry> &entries,
    const std::vector<std::string> &timestamps) {
  std::string out;
  out.reserve(entries.size() * 96u);
  for (size_t i = 0; i < entries.size(); ++i) {
    const FeedbackLogEntry &entry = entries[i];
    const std::string_view ts =
        (i < timestamps.size()) ? std::string_view(timestamps[i])
                                : std::string_view("00:00:00");
    const std::string_view src =
        entry.source.empty() ? std::string_view("Editor") : entry.source;
    out += std::format("[{}] [{}] [{}] {}\n", ts, severityName(entry.severity),
                       src, entry.summary);
    for (const std::string &detail : entry.details) {
      out += "  ";
      out += detail;
      out.push_back('\n');
    }
  }
  return out;
}

void renderDetailLineUnformatted(std::string_view detail) {
  ImGui::TextUnformatted("- ");
  ImGui::SameLine(0.0f, 0.0f);
  ImGui::TextUnformatted(detail.data(), detail.data() + detail.size());
}

void renderEntryDetails(const FeedbackLogEntry &entry) {
  if (entry.details.empty()) {
    return;
  }
  ImGui::Indent(20.0f);
  if (entry.details.size() > 3u) {
    const std::string node_lbl =
        std::format("Details ({} items)###LogDetails_{}", entry.details.size(),
                    entry.id);
    if (ImGui::TreeNode(node_lbl.c_str())) {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
      if (entry.details.size() > kClippedDetailThreshold) {
        const float line_h = ImGui::GetTextLineHeightWithSpacing();
        const float child_h = std::min(
            220.0f,
            std::max(line_h * 4.0f,
                     line_h * static_cast<float>(entry.details.size()) + 8.0f));
        if (ImGui::BeginChild("##ClippedLogDetails", ImVec2(0.0f, child_h),
                              ImGuiChildFlags_None,
                              ImGuiWindowFlags_HorizontalScrollbar)) {
          ImGuiListClipper clipper;
          clipper.Begin(static_cast<int>(entry.details.size()));
          while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd;
                 ++row) {
              ImGui::PushID(row);
              renderDetailLineUnformatted(
                  entry.details[static_cast<size_t>(row)]);
              ImGui::PopID();
            }
          }
        }
        ImGui::EndChild();
      } else {
        ImGui::PushTextWrapPos(0.0f);
        for (size_t i = 0; i < entry.details.size(); ++i) {
          ImGui::PushID(static_cast<int>(i));
          renderDetailLineUnformatted(entry.details[i]);
          ImGui::PopID();
        }
        ImGui::PopTextWrapPos();
      }
      ImGui::PopStyleColor(1);
      ImGui::TreePop();
    }
  } else {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
    ImGui::PushTextWrapPos(0.0f);
    for (size_t i = 0; i < entry.details.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      renderDetailLineUnformatted(entry.details[i]);
      ImGui::PopID();
    }
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor(1);
  }
  ImGui::Unindent(20.0f);
}

} // namespace

void FeedbackLogDrawer::open() noexcept {
  should_open_ = true;
  is_open_ = true;
  escape_guard_.reset();
}

void FeedbackLogDrawer::close() noexcept {
  should_open_ = false;
  is_open_ = false;
  escape_guard_.reset();
}

void FeedbackLogDrawer::syncCachedLog(
    const Services::UserFeedback::FeedbackService &service) {
  if (cached_service_ != &service) {
    cached_service_ = &service;
    cached_log_version_ = 0u;
  }
  if (!service.syncLogSnapshot(cached_log_version_, cached_entries_)) {
    return;
  }
  cached_timestamps_.clear();
  cached_timestamps_.reserve(cached_entries_.size());
  cached_warning_count_ = 0u;
  cached_error_count_ = 0u;
  for (const FeedbackLogEntry &entry : cached_entries_) {
    cached_timestamps_.push_back(formatShortTimestamp(entry.timestamp));
    if (entry.severity == Severity::Warning) {
      ++cached_warning_count_;
    } else if (entry.severity == Severity::Error) {
      ++cached_error_count_;
    }
  }
}

void FeedbackLogDrawer::render(
    Services::UserFeedback::FeedbackService &service) {
  if (!should_open_ && !is_open_) {
    return;
  }

  const bool focus_on_open = should_open_;
  if (should_open_) {
    should_open_ = false;
    is_open_ = true;
    service.markLogRead();
  }

  Typography::ScopedFont body_font(Typography::Role::Body);
  const ImGuiStyle &style = ImGui::GetStyle();
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  const float dpi = std::max(1.0f, style.FontScaleDpi);
  const ImVec2 work = vp->WorkSize;
  const float max_w =
      (work.x > 0.0f) ? std::min(1440.0f * dpi, work.x * 0.94f) : 1440.0f;
  const float max_h =
      (work.y > 0.0f) ? std::min(920.0f * dpi, work.y * 0.92f) : 920.0f;

  constexpr const char *kCopyLbl = ICON_FA_COPY " Copy All";
  constexpr const char *kClearLbl = ICON_FA_TRASH_CAN " Clear";
  constexpr const char *kCloseLbl = ICON_FA_XMARK " Close";

  const std::array<Utils::ModalButtonSpec, 3> measure_buttons{{
      {.label = kCopyLbl, .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral},
      {.label = kClearLbl, .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral},
      {.label = kCloseLbl, .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss},
  }};
  const float footer_min_w = Utils::computePatternAFooterMinWidth(
      measure_buttons, Config::UI::MODAL_BUTTON_W);
  const float min_w =
      std::min(max_w, std::max(kMinDrawerWidth * dpi, footer_min_w));
  const float min_h = std::min(max_h, kMinDrawerHeight * dpi);
  const float init_w = std::clamp(std::max(kDefaultDrawerWidth * dpi, min_w),
                                  min_w, max_w);
  const float init_h = std::clamp(kDefaultDrawerHeight * dpi, min_h, max_h);

  Utils::prepareCenteredDialogWindow(ImVec2(init_w, init_h), focus_on_open,
                                     ImGuiCond_Appearing, ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(min_w, min_h),
                                      ImVec2(max_w, max_h));

  bool keep_open = true;
  if (ImGui::Begin(kPopupId, &keep_open, Utils::kWorkDialogWindowFlags)) {
    if (service.unreadWarningCount() > 0u) {
      service.markLogRead();
    }
    syncCachedLog(service);

    const std::string stats =
        std::format("{} entries | {} warnings | {} errors",
                    cached_entries_.size(), cached_warning_count_,
                    cached_error_count_);
    constexpr const char *kFilterLbl = "Warnings & errors only";
    const float stats_w = ImGui::CalcTextSize(stats.c_str()).x;
    const float checkbox_w =
        ImGui::GetFrameHeight() + style.ItemInnerSpacing.x +
        ImGui::CalcTextSize(kFilterLbl).x;
    const float avail_header_w = ImGui::GetContentRegionAvail().x;

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(SC::MutedText(), "%s", stats.c_str());
    if (stats_w + style.ItemSpacing.x + checkbox_w <= avail_header_w) {
      ImGui::SameLine();
    }
    ImGui::Checkbox(kFilterLbl, &warnings_and_errors_only_);

    ImGui::Spacing();

    const float frame_h = ImGui::GetFrameHeight();
    const float footer_reserve = frame_h + style.ItemSpacing.y * 3.0f + 6.0f;
    const float list_h =
        std::max(120.0f, ImGui::GetContentRegionAvail().y - footer_reserve);

    if (ImGui::BeginChild("##FeedbackLogScroll", ImVec2(0.0f, list_h),
                          ImGuiChildFlags_Borders)) {
      bool any_rendered = false;
      for (size_t rev = cached_entries_.size(); rev > 0u; --rev) {
        const size_t idx = rev - 1u;
        const FeedbackLogEntry &entry = cached_entries_[idx];
        if (warnings_and_errors_only_ && entry.severity != Severity::Warning &&
            entry.severity != Severity::Error) {
          continue;
        }
        any_rendered = true;
        ImGui::PushID(static_cast<int>(entry.id));

        const std::string_view ts =
            (idx < cached_timestamps_.size())
                ? std::string_view(cached_timestamps_[idx])
                : std::string_view("00:00:00");
        const std::string_view src =
            entry.source.empty() ? std::string_view("Editor") : entry.source;
        const char *icon = Widgets::severityIcon(entry.severity);
        const ImVec4 sev_col = Widgets::severityTextColor(entry.severity);

        ImGui::TextColored(sev_col, "%s", icon);
        ImGui::SameLine();
        {
          Typography::ScopedFont small_font(Typography::Role::Small);
          ImGui::TextColored(SC::MutedText(), "[%.*s] [%.*s]",
                             static_cast<int>(ts.size()), ts.data(),
                             static_cast<int>(src.size()), src.data());
        }
        ImGui::SameLine();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(entry.summary.data(),
                               entry.summary.data() + entry.summary.size());
        ImGui::PopTextWrapPos();

        renderEntryDetails(entry);

        ImGui::Separator();
        ImGui::PopID();
      }

      if (!any_rendered) {
        ImGui::TextColored(SC::MutedText(),
                           "No session warnings or notices recorded.");
      }
    }
    ImGui::EndChild();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const bool is_empty = cached_entries_.empty();
    const std::array<Utils::ModalButtonSpec, 3> footer_buttons{{
        {
            .label = kCopyLbl,
            .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral,
            .disabled = is_empty,
            .enabled_tooltip = "Copy all session log entries",
            .disabled_tooltip = "No log entries to copy",
        },
        {
            .label = kClearLbl,
            .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral,
            .disabled = is_empty,
            .enabled_tooltip = "Clear all recorded session entries",
            .disabled_tooltip = "Session log is already empty",
        },
        {
            .label = kCloseLbl,
            .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
            .enabled_tooltip = "Close log drawer (Esc)",
        },
    }};
    const int clicked = Utils::renderPatternAFooter(
        footer_buttons, nullptr, Config::UI::MODAL_BUTTON_W);
    if (clicked == 0) {
      const std::string text =
          formatAllEntriesForClipboard(cached_entries_, cached_timestamps_);
      ImGui::SetClipboardText(text.c_str());
    } else if (clicked == 1) {
      service.clearLog();
      syncCachedLog(service);
    } else if (clicked == 2 || escape_guard_.consumeEscapeIfSafe()) {
      is_open_ = false;
      escape_guard_.reset();
    }
  }
  ImGui::End();

  if (is_open_ && !keep_open &&
      !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
    is_open_ = false;
    escape_guard_.reset();
  }
}

} // namespace MapEditor::UI
