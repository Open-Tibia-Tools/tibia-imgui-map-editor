#include "UI/Dialogs/SpawnValidatorDialog.h"

#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor::UI {
namespace {

namespace SC = SemanticColors;

bool renderAccentedButton(const char *label, const ImVec2 &size,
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

} // namespace

void SpawnValidatorDialog::renderLeftColumn(
    const Context &ctx,
    const std::vector<const Services::SpawnIssue *> &filtered, float height) {
  ImGui::BeginChild("##SpawnValLeft", ImVec2(285.0f, height),
                    ImGuiChildFlags_Borders);

  ImGui::TextColored(SC::HeaderText(), ICON_FA_LIST_CHECK " Validation Rules");
  ImGui::Separator();
  ImGui::Checkbox("Invalid spawntime", &settings_.check_invalid_spawntime);
  ImGui::Checkbox("Unknown creature / kind mismatch", &settings_.check_unknown_creature);
  ImGui::Checkbox("Blocked / wall / monster in PZ", &settings_.check_blocked_tiles);
  ImGui::Checkbox("Empty / groundless tile", &settings_.check_missing_or_empty_tiles);
  ImGui::Checkbox("Spawn with 0 walkable tiles", &settings_.check_unwalkable_zone);

  if (settings_.check_invalid_spawntime) {
    const float half_w =
        std::max(72.0f, (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f);
    ImGui::SetNextItemWidth(half_w);
    if (ImGui::InputInt("##min_st", &settings_.min_spawntime, 0, 0)) {
      settings_.min_spawntime =
          std::clamp(settings_.min_spawntime, Config::Spawn::MIN_SPAWN_TIME,
                     Config::Spawn::MAX_SPAWN_TIME);
    }
    Utils::SetTooltipOnHover("Minimum valid spawntime (seconds)");
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetNextItemWidth(half_w);
    if (ImGui::InputInt("##max_st", &settings_.max_spawntime, 0, 0)) {
      settings_.max_spawntime =
          std::clamp(settings_.max_spawntime, Config::Spawn::MIN_SPAWN_TIME,
                     Config::Spawn::MAX_SPAWN_TIME);
    }
    Utils::SetTooltipOnHover("Maximum valid spawntime (seconds)");
  }

  ImGui::Spacing();
  ImGui::TextColored(SC::HeaderText(), ICON_FA_FILTER " Filter & Search");
  ImGui::Separator();
  ImGui::RadioButton("All", &kind_filter_, 0);
  ImGui::SameLine();
  ImGui::RadioButton("Monsters", &kind_filter_, 1);
  ImGui::SameLine();
  ImGui::RadioButton("NPCs", &kind_filter_, 2);

  const float frame_h = ImGui::GetFrameHeight();
  const bool has_search = search_buf_[0] != '\0';
  ImGui::SetNextItemWidth(
      has_search
          ? std::max(80.0f, ImGui::GetContentRegionAvail().x - frame_h - 4.0f)
          : -1.0f);
  ImGui::InputTextWithHint("##sv_search", "Filter name, issue, coords...",
                           search_buf_, sizeof(search_buf_));
  if (has_search) {
    ImGui::SameLine(0.0f, 4.0f);
    if (ImGui::Button(ICON_FA_XMARK "##clr_search", ImVec2(frame_h, frame_h))) {
      search_buf_[0] = '\0';
    }
    Utils::SetTooltipOnHover("Clear filter");
  }

  ImGui::Spacing();
  if (renderAccentedButton(ICON_FA_MAGNIFYING_GLASS " Scan Map",
                           ImVec2(-1.0f, 0.0f), SC::INFO, ctx.map == nullptr)) {
    runScan(ctx);
  }

  ImGui::Spacing();
  ImGui::TextColored(SC::HeaderText(), ICON_FA_WRENCH " Actions");
  ImGui::Separator();

  const Services::SpawnIssue *sel = findSelectedIssue();
  const bool has_sel = sel != nullptr;
  const bool can_edit = has_sel && !sel->is_alternative;
  const bool can_fix_time =
      has_sel && !sel->is_alternative &&
      sel->type == Services::SpawnIssueType::InvalidSpawntime;
  const float grid_w =
      std::max(80.0f, (ImGui::GetContentRegionAvail().x - 6.0f) * 0.5f);

  ImGui::BeginDisabled(!has_sel);
  if (ImGui::Button(ICON_FA_LOCATION_CROSSHAIRS " Jump", ImVec2(grid_w, 0.0f)) && sel) {
    jumpToIssue(ctx, *sel);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover("Center viewport on selected issue (Enter)",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine(0.0f, 6.0f);
  ImGui::BeginDisabled(!can_edit);
  if (ImGui::Button(ICON_FA_PEN " Edit...", ImVec2(grid_w, 0.0f)) && sel) {
    editIssue(ctx, *sel);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover(
      can_edit ? "Open properties dialog for selected spawn or creature"
               : "Select a non-alternative issue to edit properties",
      ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::BeginDisabled(!can_fix_time);
  if (ImGui::Button(ICON_FA_CLOCK " Fix Time", ImVec2(grid_w, 0.0f)) && sel) {
    fixSpawntimeIssue(ctx, *sel);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover("Clamp invalid spawntime into valid range (undoable)",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine(0.0f, 6.0f);
  ImGui::BeginDisabled(!has_sel);
  if (ImGui::Button(ICON_FA_TRASH " Remove", ImVec2(grid_w, 0.0f)) && sel) {
    removeIssue(ctx, *sel);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover("Remove selected broken entry (Delete, undoable)",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  if (renderAccentedButton(ICON_FA_TRASH_CAN " Remove All Shown...",
                           ImVec2(-1.0f, 0.0f), SC::DANGER, filtered.empty())) {
    pending_remove_all_.clear();
    pending_remove_all_.reserve(filtered.size());
    for (const auto *iss : filtered) {
      pending_remove_all_.push_back(*iss);
    }
    confirm_remove_all_.show(
        "Confirm Remove All",
        std::format(
            "Remove all {} shown spawn issue(s) from the map?\n\nThis action can be undone with Ctrl+Z.",
            pending_remove_all_.size()),
        "Remove All", true);
  }

  ImGui::Spacing();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    if (!has_scanned_) {
      ImGui::TextColored(SC::MutedText(),
                         "Ready. Configure rules and click Scan Map.");
    } else if (issues_.empty()) {
      ImGui::TextColored(SC::SuccessText(),
                         ICON_FA_CHECK " Scan complete: No issues found.");
    } else {
      const std::string status = std::format(
          "Found {} issue(s) ({} shown).", issues_.size(), filtered.size());
      ImGui::TextColored(SC::WarningText(), "%s", status.c_str());
    }
  }
  ImGui::EndChild();
}

void SpawnValidatorDialog::renderResultsTable(
    const Context &ctx,
    const std::vector<const Services::SpawnIssue *> &filtered, float height) {
  ImGui::BeginChild("##SpawnValRight", ImVec2(0.0f, height),
                    ImGuiChildFlags_Borders);

  constexpr ImGuiTableFlags kTableFlags =
      ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
      ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
      ImGuiTableFlags_Sortable | ImGuiTableFlags_SizingStretchProp;

  if (ImGui::BeginTable("##SpawnIssuesTable", 6, kTableFlags)) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 42.0f);
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, 125.0f);
    ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, 68.0f);
    ImGui::TableSetupColumn("Position", ImGuiTableColumnFlags_WidthFixed, 108.0f);
    ImGui::TableSetupColumn("Issue", ImGuiTableColumnFlags_WidthFixed, 128.0f);
    ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableHeadersRow();

    if (ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs();
        specs && specs->SpecsDirty && specs->SpecsCount > 0) {
      sort_column_ = specs->Specs[0].ColumnIndex;
      sort_ascending_ =
          (specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
      sortIssues();
      specs->SpecsDirty = false;
    }

    for (const auto *issue : filtered) {
      ImGui::PushID(static_cast<int>(issue->id));
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      const std::string id_str = std::to_string(issue->id);
      if (ImGui::Selectable(id_str.c_str(), selected_issue_id_ == issue->id,
                            ImGuiSelectableFlags_SpanAllColumns |
                                ImGuiSelectableFlags_AllowDoubleClick)) {
        selected_issue_id_ = issue->id;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          jumpToIssue(ctx, *issue);
        }
      }
      if (ImGui::BeginPopupContextItem("##IssueRowCtx")) {
        selected_issue_id_ = issue->id;
        if (ImGui::MenuItem(ICON_FA_LOCATION_CROSSHAIRS " Jump to Position")) {
          jumpToIssue(ctx, *issue);
        }
        if (!issue->is_alternative && ImGui::MenuItem(ICON_FA_PEN " Edit...")) {
          editIssue(ctx, *issue);
        }
        if (!issue->is_alternative &&
            issue->type == Services::SpawnIssueType::InvalidSpawntime &&
            ImGui::MenuItem(ICON_FA_CLOCK " Fix Spawntime")) {
          fixSpawntimeIssue(ctx, *issue);
        }
        if (ImGui::MenuItem(ICON_FA_TRASH " Remove")) {
          removeIssue(ctx, *issue);
        }
        ImGui::EndPopup();
      }
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(issue->name.c_str());
      ImGui::TableNextColumn();
      const auto kind = issue->kindLabel();
      ImGui::TextUnformatted(kind.data(), kind.data() + kind.size());
      ImGui::TableNextColumn();
      const std::string pos_str =
          std::format("{}, {}, {}", issue->pos.x, issue->pos.y, issue->pos.z);
      ImGui::TextUnformatted(pos_str.c_str());
      ImGui::TableNextColumn();
      const auto type_lbl = issue->typeLabel();
      ImGui::TextColored(SC::WarningText(), "%.*s",
                         static_cast<int>(type_lbl.size()), type_lbl.data());
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(issue->description.c_str());
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  ImGui::EndChild();
}

} // namespace MapEditor::UI
