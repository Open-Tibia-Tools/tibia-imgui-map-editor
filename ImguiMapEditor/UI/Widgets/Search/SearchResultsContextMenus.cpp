#include "UI/Widgets/Search/SearchResultsContextMenus.h"

#include <array>
#include <format>
#include <iterator>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include "Core/FlatHashMap.h"
#include "Services/Search/SearchSelectionOps.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI::Widgets::Search {
namespace {

using Domain::Search::GroupKeyKind;
using Domain::Search::SearchResultEntry;
using Domain::Search::SearchResultGroup;
using Domain::Search::SearchSessionState;
using Services::Search::SearchResultProjector;

template <typename Fn>
void forEachGroupEntryInScope(const SearchSessionState &state,
                              const SearchResultProjector &projector,
                              size_t group_index, Fn &&fn) {
  if (group_index >= state.groups.size()) {
    return;
  }
  const SearchResultGroup &group = state.groups[group_index];
  if (!projector.isFilterActive()) {
    for (const SearchResultEntry &entry : group.entries) {
      if (!fn(entry)) {
        return;
      }
    }
    return;
  }
  for (const auto &ref : projector.filteredEntries()) {
    if (ref.group_index == group_index &&
        ref.entry_index < group.entries.size()) {
      if (!fn(group.entries[ref.entry_index])) {
        return;
      }
    }
  }
}

void copyPositionsToClipboard(std::span<const Domain::Position> positions) {
  std::string text;
  text.reserve(positions.size() * 20u);
  for (size_t i = 0; i < positions.size(); ++i) {
    if (i > 0) {
      text.push_back('\n');
    }
    const Domain::Position &pos = positions[i];
    std::format_to(std::back_inserter(text), "{}, {}, {}", pos.x, pos.y, pos.z);
  }
  ImGui::SetClipboardText(text.c_str());
}

void collectGroupTilePositions(const SearchSessionState &state,
                               const SearchResultProjector &projector,
                               size_t group_index,
                               std::vector<Domain::Position> &out_positions) {
  out_positions.clear();
  if (group_index >= state.groups.size()) {
    return;
  }
  const size_t approx = projector.isFilterActive()
                            ? projector.filteredMatchCountForGroup(group_index)
                            : state.groups[group_index].entries.size();
  Core::FlatHashSet<uint64_t> seen;
  seen.reserve(approx);
  out_positions.reserve(approx);

  forEachGroupEntryInScope(
      state, projector, group_index, [&](const SearchResultEntry &entry) {
        if (seen.insert(entry.position.pack())) {
          out_positions.push_back(entry.position);
        }
        return true;
      });
}

void collectGroupClearTargets(
    const SearchSessionState &state, const SearchResultProjector &projector,
    size_t group_index,
    std::vector<std::pair<Domain::Position, uint64_t>> &out_targets) {
  out_targets.clear();
  if (group_index >= state.groups.size()) {
    return;
  }
  const size_t approx = projector.isFilterActive()
                            ? projector.filteredMatchCountForGroup(group_index)
                            : state.groups[group_index].entries.size();
  out_targets.reserve(approx);

  forEachGroupEntryInScope(
      state, projector, group_index, [&](const SearchResultEntry &entry) {
        if (Services::Search::canClearEntryProperties(entry)) {
          out_targets.emplace_back(entry.position, entry.entity_instance_id);
        }
        return true;
      });
}

[[nodiscard]] bool
hasValidTeleportDestination(const SearchResultEntry &entry) noexcept {
  if (!entry.teleport_destination.has_value()) {
    return false;
  }
  const Domain::Position &dest = *entry.teleport_destination;
  return dest.x != 0 || dest.y != 0 || dest.z != 0;
}

void renderMultiSelectionContextMenu(
    const SearchSessionState &state, const SearchResultProjector &projector,
    Panels::SearchResultsPanelAction &action) {
  std::vector<Domain::Position> positions;
  Services::Search::collectSelectedPositions(state, projector.rows(),
                                             positions);
  std::vector<std::pair<Domain::Position, uint64_t>> clear_targets;
  Services::Search::collectSelectedClearTargets(state, projector.rows(),
                                                clear_targets);

  const size_t tile_count = positions.size();
  const std::string select_label =
      std::format(ICON_FA_OBJECT_GROUP " Select {} {} on Map", tile_count,
                  tile_count == 1 ? "Tile" : "Tiles");
  if (ImGui::MenuItem(select_label.c_str(), nullptr, false, tile_count > 0u)) {
    action = Panels::SelectMultipleTilesAction{
        .positions = std::move(positions)};
  }

  const std::string copy_label =
      std::format(ICON_FA_COPY " Copy {} {}", tile_count,
                  tile_count == 1 ? "Position" : "Positions");
  if (ImGui::MenuItem(copy_label.c_str(), nullptr, false, tile_count > 0u)) {
    copyPositionsToClipboard(positions);
    action = Panels::CopyBatchPositionsAction{.count = positions.size()};
  }

  ImGui::Separator();

  const size_t clear_count = clear_targets.size();
  const std::string clear_label =
      std::format(ICON_FA_ERASER " Clear Item Properties ({} {})...",
                  clear_count, clear_count == 1 ? "item" : "items");
  if (ImGui::MenuItem(clear_label.c_str(), nullptr, false, clear_count > 0u)) {
    action = Panels::ClearGroupPropertiesAction{
        .targets = std::move(clear_targets),
        .group_title = "Selected Items",
        .is_multi_selection = true};
  }
  if (clear_count == 0u) {
    Utils::SetTooltipOnHover("Only available for live map item instances",
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }
}

} // namespace

void renderGroupContextMenu(const char *popup_id,
                            const SearchSessionState &state,
                            const SearchResultProjector &projector,
                            int32_t group_index,
                            Panels::SearchResultsPanelAction &action) {
  if (!popup_id || !ImGui::BeginPopup(popup_id)) {
    return;
  }

  const bool valid_group =
      group_index >= 0 &&
      static_cast<size_t>(group_index) < state.groups.size();
  if (!valid_group) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }

  const size_t gi = static_cast<size_t>(group_index);
  const SearchResultGroup &group = state.groups[gi];
  const bool is_item_group = (group.key_kind == GroupKeyKind::ServerItemId);

  bool has_entries = false;
  bool has_clearable_instance = false;
  forEachGroupEntryInScope(
      state, projector, gi, [&](const SearchResultEntry &entry) {
        has_entries = true;
        if (is_item_group && Services::Search::canClearEntryProperties(entry)) {
          has_clearable_instance = true;
          return false;
        }
        return is_item_group;
      });

  if (ImGui::MenuItem(ICON_FA_OBJECT_GROUP " Select All Tiles in Group",
                      nullptr, false, has_entries)) {
    std::vector<Domain::Position> positions;
    collectGroupTilePositions(state, projector, gi, positions);
    if (!positions.empty()) {
      action = Panels::SelectMultipleTilesAction{
          .positions = std::move(positions)};
    }
  }

  if (ImGui::MenuItem(ICON_FA_COPY " Copy All Positions in Group", nullptr,
                      false, has_entries)) {
    std::vector<Domain::Position> positions;
    collectGroupTilePositions(state, projector, gi, positions);
    if (!positions.empty()) {
      copyPositionsToClipboard(positions);
      action = Panels::CopyBatchPositionsAction{.count = positions.size()};
    }
  }

  ImGui::Separator();

  const bool can_clear_group = is_item_group && has_clearable_instance;
  if (ImGui::MenuItem(ICON_FA_ERASER " Clear Item Properties in Group...",
                      nullptr, false, can_clear_group)) {
    std::vector<std::pair<Domain::Position, uint64_t>> targets;
    collectGroupClearTargets(state, projector, gi, targets);
    if (!targets.empty()) {
      action = Panels::ClearGroupPropertiesAction{
          .targets = std::move(targets),
          .group_title = group.title,
          .is_multi_selection = false};
    }
  }
  if (!can_clear_group) {
    Utils::SetTooltipOnHover(
        "Only available for item groups with live map instances",
        ImGuiHoveredFlags_AllowWhenDisabled);
  }

  ImGui::EndPopup();
}

void renderChildContextMenu(const char *popup_id,
                            const SearchSessionState &state,
                            const SearchResultProjector &projector,
                            int32_t group_index, int32_t entry_index,
                            Panels::SearchResultsPanelAction &action) {
  if (!popup_id || !ImGui::BeginPopup(popup_id)) {
    return;
  }

  const size_t visible_selected =
      Services::Search::countVisibleSelectedEntries(state, projector.rows());
  if (visible_selected > 1u) {
    renderMultiSelectionContextMenu(state, projector, action);
    ImGui::EndPopup();
    return;
  }

  const bool valid_target =
      group_index >= 0 && entry_index >= 0 &&
      static_cast<size_t>(group_index) < state.groups.size() &&
      static_cast<size_t>(entry_index) <
          state.groups[static_cast<size_t>(group_index)].entries.size();
  if (!valid_target) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }

  const SearchResultGroup &group =
      state.groups[static_cast<size_t>(group_index)];
  const SearchResultEntry &entry =
      group.entries[static_cast<size_t>(entry_index)];

  if (ImGui::MenuItem(ICON_FA_LOCATION_CROSSHAIRS " Jump to Position")) {
    action = Panels::JumpToEntryAction{
        .position = entry.position,
        .item_id = entry.item_id,
        .entity_instance_id = entry.entity_instance_id,
        .kind = entry.kind,
        .is_removed = entry.is_removed};
  }

  if (hasValidTeleportDestination(entry)) {
    if (ImGui::MenuItem(ICON_FA_LOCATION_ARROW
                        " Jump to Teleport Destination")) {
      action = Panels::JumpToPositionAction{
          .position = *entry.teleport_destination};
    }
  }

  if (ImGui::MenuItem(ICON_FA_OBJECT_GROUP " Select Tile on Map")) {
    action = Panels::SelectTileAction{.position = entry.position};
  }

  if (ImGui::MenuItem(ICON_FA_COPY " Copy Position")) {
    std::array<char, 48> pos_buf{};
    const auto res = std::format_to_n(pos_buf.data(), pos_buf.size() - 1,
                                      "{}, {}, {}", entry.position.x,
                                      entry.position.y, entry.position.z);
    *res.out = '\0';
    ImGui::SetClipboardText(pos_buf.data());
    action = Panels::CopyPositionAction{.position = entry.position};
  }

  ImGui::Separator();

  const bool can_props = !entry.is_removed && entry.entity_instance_id != 0 &&
                         !entry.usesMissingGroundBadge();
  if (ImGui::MenuItem(ICON_FA_SLIDERS " Open Properties...", nullptr, false,
                      can_props)) {
    action = Panels::OpenPropertiesAction{
        .position = entry.position,
        .entity_instance_id = entry.entity_instance_id,
        .kind = entry.kind,
        .item_id = entry.item_id,
        .is_in_container = entry.is_in_container};
  }
  if (!can_props) {
    Utils::SetTooltipOnHover(
        entry.is_removed ? "Target was removed from map"
                         : "Properties unavailable for empty or synthetic tiles",
        ImGuiHoveredFlags_AllowWhenDisabled);
  }

  const bool has_creature = entry.isCreature() && !entry.creature_name.empty();
  const bool has_item = !entry.isCreature() && entry.item_id > 0;
  const bool can_palette =
      !entry.usesMissingGroundBadge() && (has_creature || has_item);
  if (ImGui::MenuItem(ICON_FA_PALETTE " Select Brush in Palette", nullptr,
                      false, can_palette)) {
    action = has_creature
                 ? Panels::SelectInPaletteAction{.key = entry.creature_name,
                                                 .is_npc = entry.is_npc}
                 : Panels::SelectInPaletteAction{.key = entry.item_id,
                                                 .is_npc = false};
  }
  if (!can_palette) {
    Utils::SetTooltipOnHover("No item or creature brush for this tile",
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }

  ImGui::Separator();

  const bool can_clear = Services::Search::canClearEntryProperties(entry);
  if (ImGui::MenuItem(ICON_FA_ERASER " Clear Item Properties...", nullptr,
                      false, can_clear)) {
    action = Panels::ClearItemPropertiesAction{
        .position = entry.position,
        .entity_instance_id = entry.entity_instance_id,
        .item_id = entry.item_id,
        .item_name = group.title};
  }
  if (!can_clear) {
    Utils::SetTooltipOnHover("Only available for live map item instances",
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }

  ImGui::EndPopup();
}

} // namespace MapEditor::UI::Widgets::Search
