#pragma once

#include "Services/AppSettings.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Utils/ToolbarButtons.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>
#include <string_view>
#include <utility>

namespace MapEditor::UI::Dialogs {

/**
 * Shared toolbar state for ReplaceLibraryPanel and SmartSuggestionsPanel grids.
 */
struct ReplaceGridToolbarState {
  Services::PaletteSortKey sort_key = Services::PaletteSortKey::Default;
  Services::PaletteSortDirection sort_dir =
      Services::PaletteSortDirection::Ascending;
  int tile_size = 32;
  int grid_spacing = 4;
  bool show_labels = false;
  bool show_brush_indicator = true;
  bool show_similarity_scores = true;
  std::array<char, 128> filter_buf{};

  [[nodiscard]] std::string_view filterText() const noexcept {
    return std::string_view(filter_buf.data());
  }

  void clearFilter() noexcept { filter_buf[0] = '\0'; }
};

/**
 * Renders the compact square icon-only toolbar (optional Sort Asc/Desc, Labels,
 * Size, Brush Indicator, Grid Spacing, optional Similarity Score %, and Search).
 * Returns true if any view/filter state changed.
 */
inline bool renderReplaceGridToolbar(const char *id_prefix,
                                     ReplaceGridToolbarState &state,
                                     bool show_score_toggle,
                                     bool *view_prefs_changed_out = nullptr,
                                     bool show_sort_buttons = true) {
  namespace SC = SemanticColors;
  constexpr std::array<int, 5> kTileSizePresets{32, 48, 64, 96, 128};
  constexpr std::array<std::pair<int, const char *>, 3> kSpacingPresets{{
      {2, "Compact (2px)"},
      {4, "Normal (4px)"},
      {6, "Relaxed (6px)"},
  }};

  bool changed = false;
  bool prefs_changed = false;
  const float btn_sz = ImGui::GetFrameHeight();
  constexpr float kGap = 2.0f;

  ImGui::PushID(id_prefix ? id_prefix : "grid_toolbar");

  auto renderSortMenu = [&](Services::PaletteSortDirection dir) {
    constexpr std::array<std::pair<const char *, Services::PaletteSortKey>, 3>
        kItems{{
            {"Default", Services::PaletteSortKey::Default},
            {"By ID", Services::PaletteSortKey::ById},
            {"By Name", Services::PaletteSortKey::ByName},
        }};
    for (const auto &[label, key] : kItems) {
      const bool checked =
          (key == Services::PaletteSortKey::Default)
              ? (state.sort_key == Services::PaletteSortKey::Default)
              : (state.sort_key == key && state.sort_dir == dir);
      if (ImGui::MenuItem(label, nullptr, checked)) {
        state.sort_key = key;
        if (key != Services::PaletteSortKey::Default) {
          state.sort_dir = dir;
        }
        changed = true;
      }
    }
  };

  if (show_sort_buttons) {
    const bool has_sort = (state.sort_key != Services::PaletteSortKey::Default);
    Utils::RenderSquareMenuButton(
        "sort_asc", ICON_FA_ARROW_DOWN_A_Z, "Sort ascending (A-Z)",
        "##SortAscPopup",
        [&]() { renderSortMenu(Services::PaletteSortDirection::Ascending); },
        has_sort && state.sort_dir == Services::PaletteSortDirection::Ascending,
        false, SC::INFO, btn_sz);
    ImGui::SameLine(0.0f, kGap);
    Utils::RenderSquareMenuButton(
        "sort_desc", ICON_FA_ARROW_DOWN_Z_A, "Sort descending (Z-A)",
        "##SortDescPopup",
        [&]() { renderSortMenu(Services::PaletteSortDirection::Descending); },
        has_sort &&
            state.sort_dir == Services::PaletteSortDirection::Descending,
        false, SC::INFO, btn_sz);
    ImGui::SameLine(0.0f, kGap);
  }
  if (Utils::RenderSquareIconButton("toggle_labels", ICON_FA_TAG,
                                    "Toggle item labels", state.show_labels,
                                    false, SC::INFO, btn_sz)) {
    state.show_labels = !state.show_labels;
    changed = prefs_changed = true;
  }
  ImGui::SameLine(0.0f, kGap);
  Utils::RenderSquareMenuButton(
      "tile_size", ICON_FA_MAXIMIZE, "Tile size", "##TileSizePopup",
      [&]() {
        const int cur = normalizeReplaceTileSize(state.tile_size);
        for (const int sz : kTileSizePresets) {
          std::array<char, 24> buf{};
          *std::format_to_n(buf.data(), buf.size() - 1u, "{}x{}", sz, sz).out =
              '\0';
          if (ImGui::MenuItem(buf.data(), nullptr, cur == sz)) {
            state.tile_size = sz;
            changed = prefs_changed = true;
          }
        }
      },
      false, false, SC::INFO, btn_sz);
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton("brush_indicator", ICON_FA_PAINTBRUSH,
                                    "Toggle brush indicator (dog-ear)",
                                    state.show_brush_indicator, false, SC::INFO,
                                    btn_sz)) {
    state.show_brush_indicator = !state.show_brush_indicator;
    changed = prefs_changed = true;
  }
  ImGui::SameLine(0.0f, kGap);
  Utils::RenderSquareMenuButton(
      "grid_spacing", ICON_FA_TABLE_CELLS, "Grid spacing", "##GridSpacingPopup",
      [&]() {
        const int cur =
            Services::normalizePaletteGridSpacing(state.grid_spacing);
        for (const auto &[px, label] : kSpacingPresets) {
          if (ImGui::MenuItem(label, nullptr, cur == px)) {
            state.grid_spacing = px;
            changed = prefs_changed = true;
          }
        }
      },
      false, false, SC::INFO, btn_sz);
  if (show_score_toggle) {
    ImGui::SameLine(0.0f, kGap);
    if (Utils::RenderSquareIconButton(
            "score_chips", ICON_FA_PERCENT,
            "Toggle similarity percentage captions below tiles",
            state.show_similarity_scores, false, SC::INFO, btn_sz)) {
      state.show_similarity_scores = !state.show_similarity_scores;
      changed = prefs_changed = true;
    }
  }

  const bool has_filter = (state.filter_buf[0] != '\0');
  ImGui::SetNextItemWidth(
      std::max(40.0f, ImGui::GetContentRegionAvail().x - btn_sz - kGap));
  if (ImGui::InputTextWithHint("##FilterInput", "Search name, SID, CID...",
                               state.filter_buf.data(),
                               state.filter_buf.size())) {
    changed = true;
  }
  if (ImGui::IsItemActive() && has_filter &&
      ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    state.clearFilter();
    changed = true;
  }
  ImGui::SameLine(0.0f, kGap);
  if (Utils::RenderSquareIconButton("clear_filter", ICON_FA_XMARK,
                                    "Clear search filter", false, !has_filter,
                                    SC::INFO, btn_sz)) {
    state.clearFilter();
    changed = true;
  }
  ImGui::PopID();

  if (prefs_changed && view_prefs_changed_out) {
    *view_prefs_changed_out = true;
  }
  return changed;
}

} // namespace MapEditor::UI::Dialogs
