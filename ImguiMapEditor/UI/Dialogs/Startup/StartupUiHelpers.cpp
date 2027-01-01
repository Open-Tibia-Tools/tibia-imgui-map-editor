#include "StartupUiHelpers.h"
#include "IO/MapFormatDetector.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/StringCopy.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

namespace {

constexpr uint32_t kOtbmVersionV5Raw = 4u;

float calcStartupTextWidth(std::string_view sv) {
  if (sv.empty()) {
    return 0.0f;
  }
  return ImGui::CalcTextSize(sv.data(), sv.data() + sv.size()).x;
}

ImVec4 blendOverColor(const ImVec4 &base, const ImVec4 &overlay, float weight) {
  const float t = std::clamp(weight, 0.0f, 1.0f);
  return ImVec4(base.x + (overlay.x - base.x) * t,
                base.y + (overlay.y - base.y) * t,
                base.z + (overlay.z - base.z) * t, 1.0f);
}

ImVec4 sampleCardSurface() {
  ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_ChildBg);
  if (bg.w < 0.99f) {
    const ImVec4 win = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    bg = blendOverColor(win, bg, bg.w);
  }
  return bg;
}

} // namespace

StartupCompatibilityFlags
computeStartupCompatibility(const SelectedMapInfo &map_info,
                            const ClientInfo &client_info) noexcept {
  StartupCompatibilityFlags flags;
  if (!map_info.valid || map_info.is_sec || client_info.version == 0) {
    return flags;
  }

  flags.compare = true;
  flags.otbm_match = client_info.otbm_matches ||
                     (client_info.otbm_version == map_info.otbm_version);

  const bool is_proto_client =
      ::MapEditor::Utils::equalsIgnoreCaseAscii(client_info.config_type, "PROTO") ||
      ::MapEditor::Utils::equalsIgnoreCaseAscii(client_info.config_type, "Protobuf");
  const bool proto_compat =
      is_proto_client && client_info.signatures_match &&
      IO::MapFormatDetector::isProtobufCompatibleOtbmHeader(
          map_info.otbm_version, map_info.items_major_version,
          map_info.items_minor_version);
  flags.major_match = proto_compat || (client_info.items_major_version == map_info.items_major_version);
  flags.minor_match = proto_compat || (client_info.items_minor_version == map_info.items_minor_version);
  return flags;
}

std::string
formatSupportedOtbmVersions(const std::vector<uint32_t> &raw_versions,
                            uint32_t fallback_raw_otbm) {
  auto to_display = [](uint32_t raw) -> uint32_t {
    return raw <= kOtbmVersionV5Raw ? (raw + 1u) : raw;
  };

  std::vector<uint32_t> display_versions;
  display_versions.reserve(raw_versions.empty() ? 1u : raw_versions.size());

  if (raw_versions.empty()) {
    display_versions.push_back(to_display(fallback_raw_otbm));
  } else {
    for (uint32_t raw : raw_versions) {
      display_versions.push_back(to_display(raw));
    }
    std::sort(display_versions.begin(), display_versions.end(),
              std::greater<uint32_t>());
    display_versions.erase(
        std::unique(display_versions.begin(), display_versions.end()),
        display_versions.end());
  }

  std::string out;
  for (size_t i = 0; i < display_versions.size(); ++i) {
    if (i > 0) {
      out += ", ";
    }
    out += std::to_string(display_versions[i]);
  }
  return out;
}

std::string ellipsizeTextToWidth(std::string_view text, float max_width,
                                 bool middle) {
  if (text.empty()) {
    return {};
  }
  if (max_width <= 0.0f) {
    return "...";
  }
  if (calcStartupTextWidth(text) <= max_width) {
    return std::string(text);
  }

  constexpr std::string_view kEllipsis = "...";
  const float ellipsis_w = calcStartupTextWidth(kEllipsis);
  if (ellipsis_w >= max_width) {
    return std::string(kEllipsis);
  }

  if (!middle) {
    size_t lo = 0;
    size_t hi = text.size();
    while (lo < hi) {
      const size_t mid = lo + (hi - lo + 1) / 2;
      const size_t safe_len =
          ::MapEditor::Utils::utf8PrevCharBoundary(text, mid);
      const float w =
          calcStartupTextWidth(text.substr(0, safe_len)) + ellipsis_w;
      if (w <= max_width) {
        if (safe_len == lo) {
          break;
        }
        lo = safe_len;
      } else {
        if (mid == 0) {
          break;
        }
        hi = mid - 1;
      }
    }
    lo = ::MapEditor::Utils::utf8PrevCharBoundary(text, lo);
    std::string out(text.substr(0, lo));
    out += kEllipsis;
    return out;
  }

  const float budget = max_width - ellipsis_w;
  const size_t half_len = text.size() / 2;
  size_t best_prefix = 0;
  size_t best_suffix = 0;

  for (size_t count = 1; count <= half_len; ++count) {
    const size_t p_end =
        ::MapEditor::Utils::utf8PrevCharBoundary(text, count);
    const size_t s_start =
        ::MapEditor::Utils::utf8NextCharBoundary(text, text.size() - count);
    if (p_end >= s_start) {
      break;
    }
    const float w = calcStartupTextWidth(text.substr(0, p_end)) +
                    calcStartupTextWidth(text.substr(s_start));
    if (w <= budget) {
      best_prefix = p_end;
      best_suffix = text.size() - s_start;
    } else {
      break;
    }
  }

  if (best_prefix == 0 && best_suffix == 0) {
    return ellipsizeTextToWidth(text, max_width, false);
  }

  std::string out;
  out.reserve(best_prefix + kEllipsis.size() + best_suffix);
  out.append(text.substr(0, best_prefix));
  out.append(kEllipsis);
  out.append(text.substr(text.size() - best_suffix));
  return out;
}

void renderStartupCardHeader(const char *title, std::string_view count_text,
                             float right_action_w,
                             const std::function<void()> &right_action) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const ImVec2 start_pos = ImGui::GetCursorPos();
  const float avail_w = ImGui::GetContentRegionAvail().x;
  const float header_h = ImGui::GetFrameHeight();
  const float line_h = ImGui::GetTextLineHeight();

  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                      ImVec2(style.ItemSpacing.x, 0.0f));

  // Title (vertically centered inside uniform header row)
  ImGui::SetCursorPos(
      ImVec2(start_pos.x, start_pos.y + (header_h - line_h) * 0.5f));
  ImGui::TextColored(SC::HeaderText(), "%s", title);

  float count_w = 0.0f;
  float count_h = line_h;
  if (!count_text.empty()) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    count_w = calcStartupTextWidth(count_text);
    count_h = ImGui::GetTextLineHeight();
  }

  const bool has_action = right_action && right_action_w > 0.0f;
  const float gap = (has_action && !count_text.empty()) ? style.ItemSpacing.x : 0.0f;
  const float right_total_w = count_w + gap + (has_action ? right_action_w : 0.0f);
  const float right_start_x =
      start_pos.x + std::max(0.0f, avail_w - right_total_w);

  if (!count_text.empty()) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::SetCursorPos(
        ImVec2(right_start_x, start_pos.y + (header_h - count_h) * 0.5f));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
    ImGui::TextUnformatted(count_text.data(),
                           count_text.data() + count_text.size());
    ImGui::PopStyleColor();
  }

  if (has_action) {
    ImGui::SetCursorPos(
        ImVec2(right_start_x + count_w + gap, start_pos.y));
    right_action();
  }

  // Reserve the exact same header height + separator rhythm across all 4 cards
  ImGui::SetCursorPos(start_pos);
  ImGui::Dummy(ImVec2(avail_w, header_h));
  ImGui::Dummy(ImVec2(0.0f, 6.0f));
  ImGui::Separator();
  ImGui::Dummy(ImVec2(0.0f, 6.0f));

  ImGui::PopStyleVar();
}

bool beginStartupInfoTable(const char *table_id) {
  const float avail_w = ImGui::GetContentRegionAvail().x;

  float label_w = 112.0f;
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float text_w = calcStartupTextWidth("Monster Spawn");
    const float icon_slot_w = std::max(18.0f, ImGui::GetFontSize() + 4.0f);
    label_w = std::max(112.0f, icon_slot_w + text_w + 10.0f);
  }
  if (avail_w > 120.0f) {
    label_w = std::min(label_w, avail_w * 0.52f);
  }

  ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4.0f, 3.0f));
  const ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit |
                                ImGuiTableFlags_NoBordersInBody |
                                ImGuiTableFlags_NoSavedSettings;
  if (!ImGui::BeginTable(table_id, 2, flags)) {
    ImGui::PopStyleVar();
    return false;
  }

  ImGui::TableSetupColumn("##Label", ImGuiTableColumnFlags_WidthFixed, label_w);
  ImGui::TableSetupColumn("##Value", ImGuiTableColumnFlags_WidthStretch);
  return true;
}

void renderStartupInfoRow(const char *icon, const char *label,
                          std::string_view value, const ImVec4 &value_color,
                          bool wrap_value) {
  const float body_h = ImGui::GetTextLineHeight();

  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  {
    const float cell_start_y = ImGui::GetCursorPosY();
    const float col_start_x = ImGui::GetCursorPosX();

    Typography::ScopedFont small_font(Typography::Role::Small);
    const float small_h = ImGui::GetTextLineHeight();
    const float icon_slot_w = std::max(18.0f, ImGui::GetFontSize() + 4.0f);
    const float row_y =
        cell_start_y + std::max(0.0f, (body_h - small_h) * 0.5f);

    ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
    if (icon && icon[0] != '\0') {
      ImGui::SetCursorPos(ImVec2(col_start_x, row_y));
      ImGui::TextUnformatted(icon);
    }
    ImGui::SetCursorPos(ImVec2(col_start_x + icon_slot_w, row_y));
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();

    // Advance row baseline safely for ImGui bounds checking
    ImGui::SetCursorPos(ImVec2(col_start_x, cell_start_y));
    ImGui::Dummy(ImVec2(0.0f, body_h));
  }

  ImGui::TableSetColumnIndex(1);
  if (wrap_value) {
    ImGui::PushStyleColor(ImGuiCol_Text, value_color);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(value.data(), value.data() + value.size());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
  } else {
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const std::string display = ellipsizeTextToWidth(value, avail_w, true);
    const bool truncated = (display != value);

    ImGui::PushStyleColor(ImGuiCol_Text, value_color);
    ImGui::TextUnformatted(display.data(), display.data() + display.size());
    ImGui::PopStyleColor();

    if (truncated && ImGui::IsItemHovered()) {
      ImGui::BeginTooltip();
      ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
      ImGui::TextUnformatted(value.data(), value.data() + value.size());
      ImGui::PopTextWrapPos();
      ImGui::EndTooltip();
    }
  }
}

void renderStartupInfoSeparator() {
  ImGui::TableNextRow();
  ImGui::TableSetColumnIndex(0);
  const float y = std::floor(ImGui::GetCursorScreenPos().y + 5.5f) + 0.5f;
  ImGui::Dummy(ImVec2(0.0f, 11.0f));
  ImGui::TableSetColumnIndex(1);
  ImGui::Dummy(ImVec2(0.0f, 11.0f));

  const float win_x = ImGui::GetWindowPos().x;
  const float min_x = win_x + ImGui::GetWindowContentRegionMin().x;
  const float max_x = win_x + ImGui::GetWindowContentRegionMax().x;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddLine(ImVec2(min_x, y), ImVec2(max_x, y),
              ImGui::GetColorU32(ImGuiCol_Border), 1.0f);
}

void endStartupInfoTable() {
  ImGui::EndTable();
  ImGui::PopStyleVar();
}

StartupListCardResult
renderStartupListCard(const StartupListCardSpec &spec) {
  StartupListCardResult result;
  const ImGuiStyle &style = ImGui::GetStyle();
  const bool is_light = SC::IsLightTheme();

  const float body_h = ImGui::GetTextLineHeight();
  float small_h = body_h;
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    small_h = ImGui::GetTextLineHeight();
  }
  const float pad_x = 12.0f;
  const float pad_y = 7.0f;
  const float line_gap = 3.0f;
  const float card_h = std::ceil(pad_y * 2.0f + body_h + line_gap + small_h);
  const float avail_w = ImGui::GetContentRegionAvail().x;

  ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0, 0, 0, 0));

  const ImGuiSelectableFlags flags =
      spec.allow_double_click ? ImGuiSelectableFlags_AllowDoubleClick
                              : ImGuiSelectableFlags_None;
  const bool pressed =
      ImGui::Selectable(spec.id, spec.selected, flags, ImVec2(avail_w, card_h));
  const bool hovered = ImGui::IsItemHovered();
  const ImVec2 rect_min = ImGui::GetItemRectMin();
  const ImVec2 rect_max = ImGui::GetItemRectMax();

  ImGui::PopStyleColor(3);

  if (pressed) {
    result.clicked = true;
    if (spec.allow_double_click && ImGui::IsMouseDoubleClicked(0)) {
      result.double_clicked = true;
    }
  }

  if (hovered && !spec.tooltip_text.empty()) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
    ImGui::TextUnformatted(spec.tooltip_text.data(),
                           spec.tooltip_text.data() + spec.tooltip_text.size());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec4 surface = sampleCardSurface();

  if (spec.selected) {
    const float weight = is_light ? 0.16f : 0.30f;
    const ImVec4 fill = blendOverColor(surface, SC::INFO, weight);
    dl->AddRectFilled(rect_min, rect_max, ImGui::ColorConvertFloat4ToU32(fill),
                      8.0f);
    dl->AddRectFilled(
        ImVec2(rect_min.x + 3.0f, rect_min.y + 6.0f),
        ImVec2(rect_min.x + 6.5f, rect_max.y - 6.0f),
        ImGui::ColorConvertFloat4ToU32(SC::INFO), 2.0f);
  } else if (hovered) {
    ImVec4 hover_col = ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered);
    hover_col.w *= 0.45f;
    dl->AddRectFilled(rect_min, rect_max,
                      ImGui::ColorConvertFloat4ToU32(hover_col), 8.0f);
  }

  const float content_alpha = spec.muted ? (style.Alpha * 0.72f) : style.Alpha;
  auto apply_alpha = [content_alpha](ImVec4 col) -> ImU32 {
    col.w *= content_alpha;
    return ImGui::ColorConvertFloat4ToU32(col);
  };

  const float icon_w = (spec.icon && spec.icon[0] != '\0') ? std::max(16.0f, ImGui::CalcTextSize(spec.icon).x) : 0.0f;
  const float icon_x = rect_min.x + pad_x;
  if (icon_w > 0.0f) {
    dl->AddText(ImVec2(icon_x, rect_min.y + (card_h - ImGui::GetTextLineHeight()) * 0.5f),
                apply_alpha(spec.icon_color), spec.icon);
  }

  const float text_x = icon_x + icon_w + (icon_w > 0.0f ? 10.0f : 0.0f);
  const float right_pad = 10.0f;
  const float base_text_w = std::max(24.0f, (rect_max.x - right_pad) - text_x);

  float badge_reserved_w = 0.0f;
  if (!spec.badge_text.empty()) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const ImVec2 badge_sz = ImGui::CalcTextSize(spec.badge_text.data(), spec.badge_text.data() + spec.badge_text.size());
    const float b_pad_x = 6.0f, b_pad_y = 2.0f;
    const float b_w = badge_sz.x + b_pad_x * 2.0f;
    const float b_h = badge_sz.y + b_pad_y * 2.0f;
    const float b_x = rect_max.x - right_pad - b_w;
    const float b_y = rect_min.y + pad_y - 1.0f;
    dl->AddRectFilled(ImVec2(b_x, b_y), ImVec2(b_x + b_w, b_y + b_h), ImGui::ColorConvertFloat4ToU32(spec.badge_bg_color), 4.0f);
    dl->AddText(ImVec2(b_x + b_pad_x, b_y + b_pad_y), ImGui::ColorConvertFloat4ToU32(SC::AccentButtonText(spec.badge_bg_color)),
                spec.badge_text.data(), spec.badge_text.data() + spec.badge_text.size());
    badge_reserved_w = b_w + 6.0f;
  }

  const std::string primary_disp = ellipsizeTextToWidth(spec.primary_text, std::max(24.0f, base_text_w - badge_reserved_w), true);
  dl->AddText(ImVec2(text_x, rect_min.y + pad_y), apply_alpha(SC::TextPrimary()),
              primary_disp.data(), primary_disp.data() + primary_disp.size());

  if (!spec.secondary_text.empty()) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const std::string sec_disp = ellipsizeTextToWidth(spec.secondary_text, base_text_w, true);
    dl->AddText(ImVec2(text_x, rect_min.y + pad_y + body_h + line_gap), apply_alpha(spec.secondary_color),
                sec_disp.data(), sec_disp.data() + sec_disp.size());
  }

  return result;
}

} // namespace UI
} // namespace MapEditor
