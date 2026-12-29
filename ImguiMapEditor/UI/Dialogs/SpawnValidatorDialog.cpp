#include "UI/Dialogs/SpawnValidatorDialog.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cfloat>
#include <format>
#include <imgui.h>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>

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

void renderValidationRulesControls(Services::SpawnValidationSettings &settings) {
  ImGui::TextColored(SC::HeaderText(), ICON_FA_LIST_CHECK " Validation Rules");
  ImGui::Separator();
  ImGui::Checkbox("Invalid spawntime", &settings.check_invalid_spawntime);
  ImGui::Checkbox("Unknown creature / kind mismatch",
                  &settings.check_unknown_creature);
  ImGui::Checkbox("Blocked / wall / monster in PZ",
                  &settings.check_blocked_tiles);
  ImGui::Checkbox("Empty / groundless tile",
                  &settings.check_missing_or_empty_tiles);
  ImGui::Checkbox("Spawn with 0 walkable tiles",
                  &settings.check_unwalkable_zone);

  if (settings.check_invalid_spawntime) {
    const float half_w =
        std::max(72.0f, (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f);
    ImGui::SetNextItemWidth(half_w);
    if (ImGui::InputInt("##min_st", &settings.min_spawntime, 0, 0)) {
      settings.min_spawntime =
          std::clamp(settings.min_spawntime, Config::Spawn::MIN_SPAWN_TIME,
                     Config::Spawn::MAX_SPAWN_TIME);
    }
    Utils::SetTooltipOnHover("Minimum valid spawntime (seconds)");
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetNextItemWidth(half_w);
    if (ImGui::InputInt("##max_st", &settings.max_spawntime, 0, 0)) {
      settings.max_spawntime =
          std::clamp(settings.max_spawntime, Config::Spawn::MIN_SPAWN_TIME,
                     Config::Spawn::MAX_SPAWN_TIME);
    }
    Utils::SetTooltipOnHover("Maximum valid spawntime (seconds)");
  }
}

} // namespace

void SpawnValidatorDialog::open(bool auto_scan) {
  is_open_ = true;
  pending_auto_scan_ = auto_scan;
}

void SpawnValidatorDialog::close() {
  is_open_ = false;
  pending_auto_scan_ = false;
}

void SpawnValidatorDialog::detachMap() {
  last_map_ = nullptr;
  issues_.clear();
  pending_remove_all_.clear();
  confirm_remove_all_.reset();
  selected_issue_id_ = 0;
  has_scanned_ = false;
}

void SpawnValidatorDialog::runScan(const Context &ctx) {
  last_map_ = ctx.map;
  selected_issue_id_ = 0;
  if (!ctx.map) {
    issues_.clear();
    has_scanned_ = false;
    return;
  }
  issues_ = Services::SpawnValidatorService::scanMap(*ctx.map, ctx.client_data,
                                                     settings_);
  has_scanned_ = true;
  sortIssues();
}

void SpawnValidatorDialog::sortIssues() {
  auto less = [](const Services::SpawnIssue &a, const Services::SpawnIssue &b,
                 int col) {
    switch (col) {
    case 1: return a.name != b.name ? a.name < b.name : a.id < b.id;
    case 2: return a.is_npc != b.is_npc ? a.is_npc < b.is_npc : a.id < b.id;
    case 3: return a.pos != b.pos ? a.pos < b.pos : a.id < b.id;
    case 4:
      return a.typeLabel() != b.typeLabel() ? a.typeLabel() < b.typeLabel()
                                            : a.id < b.id;
    case 5:
      return a.description != b.description ? a.description < b.description
                                            : a.id < b.id;
    default: return a.id < b.id;
    }
  };
  std::sort(issues_.begin(), issues_.end(),
            [&](const Services::SpawnIssue &a, const Services::SpawnIssue &b) {
              return sort_ascending_ ? less(a, b, sort_column_)
                                     : less(b, a, sort_column_);
            });
}

std::vector<const Services::SpawnIssue *>
SpawnValidatorDialog::collectFilteredIssues() const {
  std::vector<const Services::SpawnIssue *> filtered;
  filtered.reserve(issues_.size());
  const std::string_view needle(search_buf_.data());
  for (const auto &issue : issues_) {
    if ((kind_filter_ == 1 && issue.is_npc) ||
        (kind_filter_ == 2 && !issue.is_npc)) {
      continue;
    }
    if (!needle.empty()) {
      const std::string pos_str =
          std::format("{},{},{}", issue.pos.x, issue.pos.y, issue.pos.z);
      if (!MapEditor::Utils::containsInsensitive(issue.name, needle) &&
          !MapEditor::Utils::containsInsensitive(issue.typeLabel(), needle) &&
          !MapEditor::Utils::containsInsensitive(issue.description, needle) &&
          pos_str.find(needle) == std::string::npos) {
        continue;
      }
    }
    filtered.push_back(&issue);
  }
  return filtered;
}

const Services::SpawnIssue *
SpawnValidatorDialog::findSelectedIssue() const noexcept {
  if (selected_issue_id_ == 0) {
    return nullptr;
  }
  for (const auto &issue : issues_) {
    if (issue.id == selected_issue_id_) {
      return &issue;
    }
  }
  return nullptr;
}

void SpawnValidatorDialog::jumpToIssue(const Context &ctx,
                                       const Services::SpawnIssue &issue) const {
  if (ctx.on_jump_to_pos) {
    ctx.on_jump_to_pos(issue.pos);
  }
}

void SpawnValidatorDialog::editIssue(const Context &ctx,
                                     const Services::SpawnIssue &issue) {
  if (!ctx.map) {
    return;
  }
  if (issue.type == Services::SpawnIssueType::UnwalkableZone) {
    Domain::Tile *tile = ctx.map->getTile(issue.spawn_center);
    if (tile && tile->hasSpawn() && ctx.on_edit_spawn) {
      ctx.on_edit_spawn(tile->getSpawn(), issue.spawn_center);
    }
    return;
  }
  if (issue.is_alternative) {
    return;
  }
  Domain::Tile *tile = ctx.map->getTile(issue.pos);
  if (tile && ctx.on_edit_creature) {
    if (Domain::Creature *c = tile->getCreatureByKind(issue.is_npc)) {
      ctx.on_edit_creature(c, c->name, issue.pos);
    }
  }
}

void SpawnValidatorDialog::removeIssue(const Context &ctx,
                                       const Services::SpawnIssue &issue) {
  if (!ctx.map) {
    return;
  }
  std::vector<Domain::Position> affected;
  if (Services::SpawnValidatorService::removeIssue(*ctx.map, ctx.history, issue,
                                                   &affected)) {
    if (ctx.on_tiles_mutated && !affected.empty()) {
      ctx.on_tiles_mutated(affected);
    }
    runScan(ctx);
  }
}

void SpawnValidatorDialog::fixSpawntimeIssue(
    const Context &ctx, const Services::SpawnIssue &issue) {
  if (!ctx.map) {
    return;
  }
  const int32_t lo = std::min(settings_.min_spawntime, settings_.max_spawntime);
  const int32_t hi = std::max(settings_.min_spawntime, settings_.max_spawntime);
  std::vector<Domain::Position> affected;
  if (Services::SpawnValidatorService::fixSpawntimeIssue(
          *ctx.map, ctx.history, issue, std::clamp(issue.spawntime, lo, hi),
          &affected)) {
    if (ctx.on_tiles_mutated && !affected.empty()) {
      ctx.on_tiles_mutated(affected);
    }
    runScan(ctx);
  }
}

void SpawnValidatorDialog::fixAllFilteredTimes(
    const Context &ctx,
    const std::vector<const Services::SpawnIssue *> &filtered) {
  if (!ctx.map || filtered.empty()) {
    return;
  }
  std::vector<Services::SpawnIssue> batch;
  for (const auto *iss : filtered) {
    if (iss->type == Services::SpawnIssueType::InvalidSpawntime &&
        !iss->is_alternative) {
      batch.push_back(*iss);
    }
  }
  std::vector<Domain::Position> affected;
  const size_t fixed = Services::SpawnValidatorService::fixAllSpawntimeIssues(
      *ctx.map, ctx.history, batch, settings_.min_spawntime,
      settings_.max_spawntime, &affected);
  if (fixed > 0) {
    if (ctx.on_tiles_mutated && !affected.empty()) {
      ctx.on_tiles_mutated(affected);
    }
    spdlog::info("Fixed spawntime on {} creature(s).", fixed);
    runScan(ctx);
  }
}

void SpawnValidatorDialog::renderLeftColumn(
    const Context &ctx,
    const std::vector<const Services::SpawnIssue *> &filtered, float height) {
  ImGui::BeginChild("##SpawnValLeft", ImVec2(285.0f, height),
                    ImGuiChildFlags_Borders);

  renderValidationRulesControls(settings_);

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
                           search_buf_.data(), search_buf_.size());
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

void SpawnValidatorDialog::renderFooter(
    const Context &ctx,
    const std::vector<const Services::SpawnIssue *> &filtered) {
  size_t fixable_times = 0;
  for (const auto *iss : filtered) {
    if (iss->type == Services::SpawnIssueType::InvalidSpawntime &&
        !iss->is_alternative) {
      ++fixable_times;
    }
  }
  const char *fix_lbl = ICON_FA_CLOCK " Fix All Times";
  const char *rescan_lbl = ICON_FA_ARROWS_ROTATE " Rescan";
  const char *close_lbl = ICON_FA_XMARK " Close";
  const ImGuiStyle &style = ImGui::GetStyle();
  const float btn_w = std::max(
      110.0f, std::max({ImGui::CalcTextSize(fix_lbl).x,
                        ImGui::CalcTextSize(rescan_lbl).x,
                        ImGui::CalcTextSize(close_lbl).x}) +
                  style.FramePadding.x * 2.0f + 16.0f);
  const float total_w = btn_w * 3.0f + style.ItemSpacing.x * 2.0f;
  ImGui::SetCursorPosX(
      ImGui::GetCursorPosX() +
      std::max(0.0f, ImGui::GetContentRegionAvail().x - total_w));

  // Pattern A: progressive positive actions left-to-right, Close strictly rightmost
  ImGui::BeginDisabled(fixable_times == 0 || ctx.map == nullptr);
  if (ImGui::Button(fix_lbl, ImVec2(btn_w, 0.0f))) {
    fixAllFilteredTimes(ctx, filtered);
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover("Clamp all shown invalid spawntimes into valid range",
                           ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::SameLine();
  ImGui::BeginDisabled(ctx.map == nullptr);
  if (ImGui::Button(rescan_lbl, ImVec2(btn_w, 0.0f))) {
    runScan(ctx);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button(close_lbl, ImVec2(btn_w, 0.0f))) {
    close();
  }
}

void SpawnValidatorDialog::render(const Context &ctx) {
  if (!is_open_) {
    return;
  }
  if (ctx.map != last_map_) {
    detachMap();
    if (ctx.map) {
      pending_auto_scan_ = true;
    }
  }
  if (pending_auto_scan_) {
    pending_auto_scan_ = false;
    runScan(ctx);
  }

  ImGui::SetNextWindowSize(ImVec2(940.0f, 580.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints(ImVec2(720.0f, 440.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  bool open_flag = is_open_;
  if (ImGui::Begin("Spawn Validator###SpawnValidatorDialog", &open_flag,
                   ImGuiWindowFlags_NoCollapse)) {
    const auto filtered = collectFilteredIssues();

    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::GetIO().WantTextInput && !confirm_remove_all_.isOpen()) {
      if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        open_flag = false;
      } else if (const Services::SpawnIssue *sel = findSelectedIssue()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
            ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
          jumpToIssue(ctx, *sel);
        } else if (ImGui::IsKeyPressed(ImGuiKey_Delete)) {
          removeIssue(ctx, *sel);
        }
      }
    }

    const float footer_h =
        ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f;
    const float body_h =
        std::max(140.0f, ImGui::GetContentRegionAvail().y - footer_h);

    renderLeftColumn(ctx, filtered, body_h);
    ImGui::SameLine();
    renderResultsTable(ctx, filtered, body_h);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(ctx, filtered);
  }
  ImGui::End();

  if (confirm_remove_all_.render() == ConfirmationDialog::Result::Confirmed &&
      ctx.map && !pending_remove_all_.empty()) {
    std::vector<Domain::Position> affected;
    const size_t removed = Services::SpawnValidatorService::removeIssues(
        *ctx.map, ctx.history, pending_remove_all_, &affected);
    pending_remove_all_.clear();
    if (removed > 0) {
      if (ctx.on_tiles_mutated && !affected.empty()) {
        ctx.on_tiles_mutated(affected);
      }
      spdlog::info("Removed {} broken spawn entry(ies).", removed);
      runScan(ctx);
    }
  } else if (!confirm_remove_all_.isOpen() && !pending_remove_all_.empty()) {
    pending_remove_all_.clear();
  }

  if (!open_flag) {
    close();
  }
}

} // namespace MapEditor::UI
