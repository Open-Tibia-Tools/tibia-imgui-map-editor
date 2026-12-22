#include "UI/Dialogs/SpawnValidatorDialog.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <format>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI {
namespace {

std::string toLowerAscii(std::string_view input) {
  std::string out(input);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return out;
}

bool containsIgnoreCase(std::string_view hay, const std::string &needle_lower) {
  return needle_lower.empty() ||
         toLowerAscii(hay).find(needle_lower) != std::string::npos;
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
  const std::string needle = toLowerAscii(search_buf_);
  for (const auto &issue : issues_) {
    if ((kind_filter_ == 1 && issue.is_npc) ||
        (kind_filter_ == 2 && !issue.is_npc)) {
      continue;
    }
    if (!needle.empty()) {
      const std::string pos_str =
          std::format("{},{},{}", issue.pos.x, issue.pos.y, issue.pos.z);
      if (!containsIgnoreCase(issue.name, needle) &&
          !containsIgnoreCase(issue.typeLabel(), needle) &&
          !containsIgnoreCase(issue.description, needle) &&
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
  if (tile && tile->hasCreature() && ctx.on_edit_creature) {
    Domain::Creature *c = tile->getCreature();
    ctx.on_edit_creature(c, c->name, issue.pos);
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
    if (ctx.on_notify) {
      ctx.on_notify(1, std::format("Fixed spawntime on {} creature(s).", fixed));
    }
    runScan(ctx);
  }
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
      if (ctx.on_notify) {
        ctx.on_notify(1, std::format("Removed {} broken spawn entry(ies).", removed));
      }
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
