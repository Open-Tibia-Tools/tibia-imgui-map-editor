#include "UI/Dialogs/SpawnValidatorDialog.h"

#include "Core/Config.h"
#include "Core/Feedback/FeedbackHelpers.h"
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
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor::UI {
namespace {

namespace SC = SemanticColors;
constexpr std::string_view kBusyDisableTip =
    "Unavailable while a background operation is running";

void renderValidationRulesControls(Services::SpawnValidationSettings &settings,
                                   bool read_only) {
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
    Utils::SetActionTooltip(!read_only, "Minimum valid spawntime (seconds)",
                            kBusyDisableTip);
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetNextItemWidth(half_w);
    if (ImGui::InputInt("##max_st", &settings.max_spawntime, 0, 0)) {
      settings.max_spawntime =
          std::clamp(settings.max_spawntime, Config::Spawn::MIN_SPAWN_TIME,
                     Config::Spawn::MAX_SPAWN_TIME);
    }
    Utils::SetActionTooltip(!read_only, "Maximum valid spawntime (seconds)",
                            kBusyDisableTip);
  }
}

} // namespace

void SpawnValidatorDialog::open(bool auto_scan) {
  is_open_ = true;
  pending_auto_scan_ = auto_scan;
  escape_guard_.reset();
}

void SpawnValidatorDialog::close() {
  scan_task_.reset();
  feedback_owner_.cancelPending();
  remove_all_confirm_pending_ = false;
  is_open_ = false;
  pending_auto_scan_ = false;
  stepped_this_frame_ = false;
  escape_guard_.reset();
}

void SpawnValidatorDialog::detachMap() {
  scan_task_.reset();
  session_id_ = 0;
  last_map_ = nullptr;
  last_client_data_ = nullptr;
  issues_.clear();
  feedback_owner_.cancelPending();
  remove_all_confirm_pending_ = false;
  selected_issue_id_ = 0;
  has_scanned_ = false;
  scan_stopped_ = false;
  stepped_this_frame_ = false;
}

void SpawnValidatorDialog::detachSession(uint64_t session_id) {
  if (session_id != 0u && session_id_ == session_id) {
    detachMap();
  }
}

void SpawnValidatorDialog::resetSessionState() {
  detachMap();
  is_open_ = false;
  pending_auto_scan_ = false;
}

void SpawnValidatorDialog::startScan(
    const Context &ctx, std::chrono::steady_clock::duration initial_budget) {
  session_id_ = ctx.session_id;
  last_map_ = ctx.map;
  last_client_data_ = ctx.client_data;
  selected_issue_id_ = 0;
  scan_stopped_ = false;
  if (!ctx.map) {
    scan_task_.reset();
    issues_.clear();
    has_scanned_ = false;
    return;
  }
  issues_.clear();
  scan_task_.start(*ctx.map, ctx.client_data, settings_);
  processFrame(initial_budget);
}

void SpawnValidatorDialog::processFrame(
    std::chrono::steady_clock::duration budget) {
  if (!scan_task_.isRunning()) {
    return;
  }
  stepped_this_frame_ = true;
  if (scan_task_.step(budget)) {
    issues_ = scan_task_.takeIssues();
    has_scanned_ = true;
    scan_stopped_ = false;
    sortIssues();
  } else {
    issues_ = scan_task_.getIssues();
    sortIssues();
  }
}

void SpawnValidatorDialog::stopScan() {
  if (!scan_task_.isRunning()) {
    return;
  }
  issues_ = scan_task_.getIssues();
  scan_task_.cancel();
  has_scanned_ = true;
  scan_stopped_ = true;
  sortIssues();
}

void SpawnValidatorDialog::runScan(const Context &ctx) { startScan(ctx); }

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
SpawnValidatorDialog::findIssueById(uint32_t id) const noexcept {
  if (id == 0)
    return nullptr;
  for (const auto &issue : issues_) {
    if (issue.id == id)
      return &issue;
  }
  return nullptr;
}

const Services::SpawnIssue *
SpawnValidatorDialog::findSelectedIssue() const noexcept {
  return findIssueById(selected_issue_id_);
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
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback_sink, Core::UserFeedback::Severity::Success,
        "SpawnValidator",
        std::format("Fixed spawntime on {} creature(s).", fixed));
    runScan(ctx);
  }
}

void SpawnValidatorDialog::requestRemoveAllFiltered(
    const Context &ctx,
    const std::vector<const Services::SpawnIssue *> &filtered) {
  if (!ctx.map || !ctx.feedback_sink || filtered.empty()) {
    return;
  }
  std::vector<Services::SpawnIssue> batch;
  batch.reserve(filtered.size());
  for (const auto *iss : filtered) {
    batch.push_back(*iss);
  }
  feedback_owner_.cancelPending();
  remove_all_confirm_pending_ = true;

  Core::UserFeedback::requestConfirmChoice(
      *ctx.feedback_sink,
      Core::UserFeedback::ConfirmChoiceSpec{
          .severity = Core::UserFeedback::Severity::Warning,
          .title = "Confirm Remove All",
          .message = std::format(
              "Remove all {} shown spawn issue(s) from the map?\n\n"
              "This action can be undone with Ctrl+Z.",
              batch.size()),
          .source = "SpawnValidator",
          .scope_session_id =
              ctx.session_id != 0u ? std::optional<uint64_t>(ctx.session_id)
                                   : std::nullopt,
          .owner_token = feedback_owner_.token(),
          .confirm_label = "Remove All",
          .confirm_icon = ICON_FA_TRASH_CAN,
          .confirm_emphasis =
              Core::UserFeedback::ButtonEmphasis::DestructiveAccent,
          .on_confirm =
              [this, map = ctx.map, history = ctx.history,
               client_data = ctx.client_data, session_id = ctx.session_id,
               on_tiles_mutated = ctx.on_tiles_mutated,
               feedback_sink = ctx.feedback_sink,
               batch = std::move(batch)]() {
                remove_all_confirm_pending_ = false;
                executeRemoveAll(map, history, client_data, session_id,
                                 on_tiles_mutated, feedback_sink, batch);
              },
          .cancel_icon = ICON_FA_XMARK,
          .on_cancel = [this]() { remove_all_confirm_pending_ = false; },
      });
}

void SpawnValidatorDialog::executeRemoveAll(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history,
    const Services::ClientDataService *client_data, uint64_t session_id,
    const std::function<void(std::span<const Domain::Position>)>
        &on_tiles_mutated,
    Core::UserFeedback::IFeedbackSink *feedback_sink,
    const std::vector<Services::SpawnIssue> &batch) {
  if (!map || map != last_map_ || client_data != last_client_data_ ||
      session_id != session_id_ || batch.empty()) {
    return;
  }
  std::vector<Domain::Position> affected;
  const size_t removed = Services::SpawnValidatorService::removeIssues(
      *map, history, batch, &affected);
  if (removed > 0) {
    if (on_tiles_mutated && !affected.empty()) {
      on_tiles_mutated(affected);
    }
    Core::UserFeedback::postStatusOrLog(
        feedback_sink, Core::UserFeedback::Severity::Success, "SpawnValidator",
        std::format("Removed {} broken spawn entry(ies).", removed));
    runScan(Context{.map = map,
                    .client_data = client_data,
                    .session_id = session_id});
  }
}

void SpawnValidatorDialog::applyPendingActions(const Context &ctx,
                                               const PendingActions &pending) {
  if (pending.close_requested) {
    close();
    return;
  }
  if (pending.stop_scan)
    stopScan();
  if (pending.resort && !pending.stop_scan)
    sortIssues();
  if (pending.jump_to_pos.has_value() && ctx.on_jump_to_pos)
    ctx.on_jump_to_pos(*pending.jump_to_pos);
  if (pending.edit_issue_id.has_value()) {
    if (const Services::SpawnIssue *iss = findIssueById(*pending.edit_issue_id)) {
      const Services::SpawnIssue target = *iss;
      editIssue(ctx, target);
    }
  } else if (pending.fix_time_issue_id.has_value()) {
    if (const Services::SpawnIssue *iss = findIssueById(*pending.fix_time_issue_id)) {
      const Services::SpawnIssue target = *iss;
      fixSpawntimeIssue(ctx, target);
    }
  } else if (pending.remove_issue_id.has_value()) {
    if (const Services::SpawnIssue *iss = findIssueById(*pending.remove_issue_id)) {
      const Services::SpawnIssue target = *iss;
      removeIssue(ctx, target);
    }
  } else if (pending.fix_all_filtered_times) {
    fixAllFilteredTimes(ctx, collectFilteredIssues());
  } else if (pending.remove_all_filtered) {
    requestRemoveAllFiltered(ctx, collectFilteredIssues());
  } else if (pending.rescan) {
    runScan(ctx);
  }
}

void SpawnValidatorDialog::renderScanProgressBar(bool read_only,
                                                 PendingActions &pending) {
  const auto progress = scan_task_.getProgress();
  const float frame_h = ImGui::GetFrameHeight();
  constexpr float kGap = 6.0f;
  constexpr const char *kStopLabel = ICON_FA_STOP " Stop";
  const float stop_w = ImGui::CalcTextSize(kStopLabel).x + ImGui::GetStyle().FramePadding.x * 2.0f + 16.0f;
  const float bar_w = std::max(120.0f, ImGui::GetContentRegionAvail().x - stop_w - kGap);
  const float frac = std::clamp(progress.fraction(), 0.0f, 1.0f);
  const int pct = static_cast<int>(frac * 100.0f + 0.5f);
  const std::string overlay = std::format("Scanning spawns... {} / {} chunks ({}%) | {} issue(s)",
                                          progress.chunks_scanned, progress.chunks_total, pct, progress.issues_found);
  ImGui::ProgressBar(frac, ImVec2(bar_w, frame_h), overlay.c_str());
  ImGui::SameLine(0.0f, kGap);
  if (Utils::renderAccentButton(kStopLabel, SC::DANGER, ImVec2(stop_w, frame_h)))
    pending.stop_scan = true;
  Utils::SetActionTooltip(!read_only, "Stop active spawn validation scan", kBusyDisableTip);
}

void SpawnValidatorDialog::renderLeftColumn(
    const Context &ctx,
    const std::vector<const Services::SpawnIssue *> &filtered, float height,
    PendingActions &pending) {
  ImGui::BeginChild("##SpawnValLeft", ImVec2(285.0f, height),
                    ImGuiChildFlags_Borders);
  renderValidationRulesControls(settings_, ctx.read_only);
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
    Utils::SetActionTooltip(!ctx.read_only, "Clear filter", kBusyDisableTip);
  }
  const bool scanning = scan_task_.isRunning();
  const bool can_scan = ctx.map != nullptr && !scanning;
  ImGui::Spacing();
  if (Utils::renderAccentButton(ICON_FA_MAGNIFYING_GLASS " Scan Map", SC::INFO, ImVec2(-1.0f, 0.0f), !can_scan))
    pending.rescan = true;
  Utils::SetActionTooltip(!ctx.read_only && can_scan, "Scan active map for spawn and creature issues",
                          ctx.read_only ? kBusyDisableTip
                          : !ctx.map    ? "Load a map to scan for spawn issues"
                                        : "Spawn scan is currently running");
  ImGui::Spacing();
  ImGui::TextColored(SC::HeaderText(), ICON_FA_WRENCH " Actions");
  ImGui::Separator();
  const Services::SpawnIssue *sel = findSelectedIssue();
  const bool has_sel = sel != nullptr;
  const bool can_edit = has_sel && !sel->is_alternative;
  const bool can_fix_time = can_edit && sel->type == Services::SpawnIssueType::InvalidSpawntime;
  const float grid_w = std::max(80.0f, (ImGui::GetContentRegionAvail().x - 6.0f) * 0.5f);
  ImGui::BeginDisabled(!has_sel);
  if (ImGui::Button(ICON_FA_LOCATION_CROSSHAIRS " Jump", ImVec2(grid_w, 0.0f)) && sel)
    pending.jump_to_pos = sel->pos;
  ImGui::EndDisabled();
  Utils::SetActionTooltip(!ctx.read_only && has_sel, "Center viewport on selected issue (Enter)",
                          ctx.read_only ? kBusyDisableTip : "Select an issue in the table to jump to its position");
  ImGui::SameLine(0.0f, 6.0f);
  ImGui::BeginDisabled(!can_edit);
  if (ImGui::Button(ICON_FA_PEN " Edit...", ImVec2(grid_w, 0.0f)) && sel)
    pending.edit_issue_id = sel->id;
  ImGui::EndDisabled();
  Utils::SetActionTooltip(!ctx.read_only && can_edit, "Open properties dialog for selected spawn or creature",
                          ctx.read_only ? kBusyDisableTip
                          : !has_sel    ? "Select an issue in the table to edit"
                                        : "Alternative creature entries cannot be edited directly");
  ImGui::BeginDisabled(!can_fix_time);
  if (ImGui::Button(ICON_FA_CLOCK " Fix Time", ImVec2(grid_w, 0.0f)) && sel)
    pending.fix_time_issue_id = sel->id;
  ImGui::EndDisabled();
  Utils::SetActionTooltip(!ctx.read_only && can_fix_time, "Clamp invalid spawntime into valid range (undoable)",
                          ctx.read_only         ? kBusyDisableTip
                          : !has_sel            ? "Select an invalid spawntime issue to fix"
                          : sel->is_alternative ? "Alternative creature entries cannot be fixed individually"
                                                : "Selected issue is not an invalid spawntime");
  ImGui::SameLine(0.0f, 6.0f);
  ImGui::BeginDisabled(!has_sel);
  if (ImGui::Button(ICON_FA_TRASH " Remove", ImVec2(grid_w, 0.0f)) && sel)
    pending.remove_issue_id = sel->id;
  ImGui::EndDisabled();
  Utils::SetActionTooltip(!ctx.read_only && has_sel, "Remove selected broken entry (Delete, undoable)",
                          ctx.read_only ? kBusyDisableTip : "Select an issue in the table to remove");
  const bool can_remove_all = ctx.map != nullptr && !filtered.empty() && !scanning;
  if (Utils::renderAccentButton(ICON_FA_TRASH_CAN " Remove All Shown...", SC::DANGER, ImVec2(-1.0f, 0.0f), !can_remove_all))
    pending.remove_all_filtered = true;
  Utils::SetActionTooltip(!ctx.read_only && can_remove_all, "Remove all shown issues (confirmation required, undoable)",
                          ctx.read_only ? kBusyDisableTip
                          : !ctx.map    ? "Load a map first"
                          : scanning    ? "Wait for scan to finish or click Stop"
                                        : "No shown issues to remove");
  ImGui::Spacing();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    if (scanning) {
      const auto p = scan_task_.getProgress();
      const std::string status = std::format(
          "Scanning... {} / {} chunks ({} issue(s))", p.chunks_scanned,
          p.chunks_total, p.issues_found);
      ImGui::TextColored(SC::InfoText(), "%s", status.c_str());
    } else if (!has_scanned_) {
      ImGui::TextColored(SC::MutedText(),
                         "Ready. Configure rules and click Scan Map.");
    } else if (scan_stopped_) {
      const std::string status =
          std::format("Scan stopped ({} issue(s) found).", issues_.size());
      ImGui::TextColored(SC::WarningText(), "%s", status.c_str());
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
    const std::vector<const Services::SpawnIssue *> &filtered, float height,
    bool read_only, PendingActions &pending) {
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
    if (!read_only) {
      if (ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs();
          specs && specs->SpecsDirty && specs->SpecsCount > 0) {
        sort_column_ = specs->Specs[0].ColumnIndex;
        sort_ascending_ =
            (specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
        pending.resort = true;
        specs->SpecsDirty = false;
      }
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
          pending.jump_to_pos = issue->pos;
        }
      }
      if (ImGui::BeginPopupContextItem("##IssueRowCtx")) {
        selected_issue_id_ = issue->id;
        if (ImGui::MenuItem(ICON_FA_LOCATION_CROSSHAIRS " Jump to Position")) {
          pending.jump_to_pos = issue->pos;
        }
        if (!issue->is_alternative && ImGui::MenuItem(ICON_FA_PEN " Edit...")) {
          pending.edit_issue_id = issue->id;
        }
        if (!issue->is_alternative &&
            issue->type == Services::SpawnIssueType::InvalidSpawntime &&
            ImGui::MenuItem(ICON_FA_CLOCK " Fix Spawntime")) {
          pending.fix_time_issue_id = issue->id;
        }
        if (ImGui::MenuItem(ICON_FA_TRASH " Remove")) {
          pending.remove_issue_id = issue->id;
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
    const std::vector<const Services::SpawnIssue *> &filtered,
    PendingActions &pending) {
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
  const float btn_w =
      Utils::computeClusterButtonWidth({fix_lbl, rescan_lbl, close_lbl}, 110.0f);
  const ImVec2 btn_size(btn_w, ImGui::GetFrameHeight());
  Utils::alignRightCluster(3u, btn_w);
  // Pattern A: accent primary CTA left, neutral utility middle, subtle Close right
  const bool scanning = scan_task_.isRunning();
  const bool can_fix_all = fixable_times > 0 && ctx.map != nullptr && !scanning;
  if (Utils::renderAccentButton(fix_lbl, SC::INFO, btn_size, !can_fix_all))
    pending.fix_all_filtered_times = true;
  Utils::SetActionTooltip(!ctx.read_only && can_fix_all, "Clamp all shown invalid spawntimes into valid range (undoable)",
                          ctx.read_only ? kBusyDisableTip
                          : !ctx.map    ? "Load a map first"
                          : scanning    ? "Wait for scan to finish or click Stop"
                                        : "No fixable invalid spawntime issues shown");
  ImGui::SameLine();
  const bool can_rescan = ctx.map != nullptr && !scanning;
  if (Utils::renderNeutralButton(rescan_lbl, btn_size, !can_rescan))
    pending.rescan = true;
  Utils::SetActionTooltip(!ctx.read_only && can_rescan, "Rescan active map for spawn issues",
                          ctx.read_only ? kBusyDisableTip
                          : !ctx.map    ? "Load a map first"
                                        : "Spawn scan is currently running");
  ImGui::SameLine();
  if (Utils::renderSubtleDismissButton(close_lbl, btn_size))
    pending.close_requested = true;
  Utils::SetActionTooltip(!ctx.read_only, "Close Spawn Validator (Esc)", kBusyDisableTip);
}

void SpawnValidatorDialog::render(const Context &ctx) {
  if (!is_open_) {
    stepped_this_frame_ = false;
    return;
  }
  if (!ctx.read_only) {
    if (ctx.map != last_map_ || ctx.session_id != session_id_ ||
        ctx.client_data != last_client_data_) {
      detachMap();
      if (ctx.map) {
        pending_auto_scan_ = true;
      }
    }
    if (pending_auto_scan_) {
      pending_auto_scan_ = false;
      runScan(ctx);
    } else if (auto_step_in_render_ && !stepped_this_frame_ &&
               scan_task_.isRunning()) {
      processFrame(Services::SpawnValidatorTask::kDefaultStepBudget);
    }
  }
  stepped_this_frame_ = false;
  ImGui::SetNextWindowSize(ImVec2(940.0f, 580.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints(ImVec2(720.0f, 440.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));
  PendingActions pending{};
  bool open_flag = is_open_;
  if (ImGui::Begin("Spawn Validator###SpawnValidatorDialog", &open_flag,
                   ImGuiWindowFlags_NoCollapse)) {
    const auto filtered = collectFilteredIssues();
    if (!ctx.read_only && !ImGui::IsWindowAppearing() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::GetIO().WantTextInput && !remove_all_confirm_pending_) {
      if (const Services::SpawnIssue *sel = findSelectedIssue()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
            ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
          pending.jump_to_pos = sel->pos;
        } else if (ImGui::IsKeyPressed(ImGuiKey_Delete)) {
          pending.remove_issue_id = sel->id;
        }
      }
    }
    ImGui::BeginDisabled(ctx.read_only);
    if (scan_task_.isRunning()) {
      renderScanProgressBar(ctx.read_only, pending);
      ImGui::Spacing();
    }
    const float footer_h = ImGui::GetFrameHeightWithSpacing() +
                           ImGui::GetStyle().ItemSpacing.y * 2.0f;
    const float body_h =
        std::max(140.0f, ImGui::GetContentRegionAvail().y - footer_h);
    renderLeftColumn(ctx, filtered, body_h, pending);
    ImGui::SameLine();
    renderResultsTable(filtered, body_h, ctx.read_only, pending);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    renderFooter(ctx, filtered, pending);
    ImGui::EndDisabled();
    if (!ctx.read_only &&
        escape_guard_.consumeEscapeIfSafe(remove_all_confirm_pending_)) {
      open_flag = false;
    }
  }
  ImGui::End();
  if (!ctx.read_only) {
    if (!open_flag) {
      pending.close_requested = true;
    }
    applyPendingActions(ctx, pending);
  }
}

} // namespace MapEditor::UI
