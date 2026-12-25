#include "UI/Widgets/PaletteToolbar.h"

#include "UI/Core/Theme.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>

namespace MapEditor::UI {
namespace {

using Services::PaletteSortDirection;
using Services::PaletteSortKey;
using Services::PaletteViewMode;

struct SpacingPreset {
  int px;
  const char *label;
};

constexpr std::array<SpacingPreset, 3> kSpacingPresets{{
    {2, "Compact (2 px)"},
    {4, "Normal (4 px)"},
    {6, "Relaxed (6 px)"},
}};

void renderSortPopupItems(Services::AppSettings &settings,
                          PaletteSortDirection dir,
                          PaletteToolbarResult &result) {
  const bool idChecked = (settings.paletteSortKey == PaletteSortKey::ById &&
                          settings.paletteSortDir == dir);
  const bool nameChecked = (settings.paletteSortKey == PaletteSortKey::ByName &&
                            settings.paletteSortDir == dir);
  const bool defaultChecked =
      (settings.paletteSortKey == PaletteSortKey::Default);

  if (ImGui::MenuItem("By ID", nullptr, idChecked)) {
    if (!idChecked) {
      settings.paletteSortKey = PaletteSortKey::ById;
      settings.paletteSortDir = dir;
      result.settingsChanged = true;
    }
  }
  if (ImGui::MenuItem("By Name", nullptr, nameChecked)) {
    if (!nameChecked) {
      settings.paletteSortKey = PaletteSortKey::ByName;
      settings.paletteSortDir = dir;
      result.settingsChanged = true;
    }
  }
  if (ImGui::MenuItem("Default", nullptr, defaultChecked)) {
    if (!defaultChecked) {
      settings.paletteSortKey = PaletteSortKey::Default;
      result.settingsChanged = true;
    }
  }
}

void renderViewSizePopupItems(Services::AppSettings &settings,
                              PaletteToolbarResult &result) {
  const bool isListMode = (settings.paletteViewMode == PaletteViewMode::List);
  const int currentRoundedSize =
      static_cast<int>(std::lround(settings.paletteIconSize));

  for (const int sz : PaletteToolbar::kIconSizePresets) {
    std::array<char, 24> label{};
    const auto res =
        std::format_to_n(label.data(), label.size() - 1, "{}x{}", sz, sz);
    *res.out = '\0';
    const bool checked = (!isListMode && currentRoundedSize == sz);
    if (ImGui::MenuItem(label.data(), nullptr, checked)) {
      const bool changed =
          isListMode || std::abs(settings.paletteIconSize - static_cast<float>(sz)) > 0.1f;
      settings.paletteViewMode = PaletteViewMode::Grid;
      settings.paletteIconSize = static_cast<float>(sz);
      if (changed) {
        result.settingsChanged = true;
      }
    }
  }

  ImGui::Separator();
  if (ImGui::MenuItem(ICON_FA_LIST " List", nullptr, isListMode)) {
    if (!isListMode) {
      settings.paletteViewMode = PaletteViewMode::List;
      result.settingsChanged = true;
    }
  }
}

void renderSpacingPopupItems(Services::AppSettings &settings,
                             PaletteToolbarResult &result) {
  const int activeSpacing =
      Services::normalizePaletteGridSpacing(settings.paletteGridSpacing);
  for (const auto &preset : kSpacingPresets) {
    const bool checked = (activeSpacing == preset.px);
    if (ImGui::MenuItem(preset.label, nullptr, checked)) {
      if (settings.paletteGridSpacing != preset.px) {
        settings.paletteGridSpacing = preset.px;
        result.settingsChanged = true;
      }
    }
  }
}

} // namespace

PaletteToolbarResult PaletteToolbar::render(Services::AppSettings &settings,
                                            char *searchBuf,
                                            size_t searchBufSize,
                                            const char *idScope,
                                            const PaletteToolbarOptions &options) {
  PaletteToolbarResult result;
  ImGui::PushID(idScope ? idScope : "PaletteToolbar");

  renderActionButtonsRow(settings, result, options);
  renderSearchRow(settings, searchBuf, searchBufSize, result, options);

  ImGui::PopID();
  return result;
}

void PaletteToolbar::renderActionButtonsRow(Services::AppSettings &settings,
                                            PaletteToolbarResult &result,
                                            const PaletteToolbarOptions &options) {
  const float btnSize = ImGui::GetFrameHeight();
  constexpr float kBtnGap = 2.0f;
  const float availW = std::max(btnSize, ImGui::GetContentRegionAvail().x);
  const bool isListMode = (settings.paletteViewMode == PaletteViewMode::List);

  float rowCursorX = 0.0f;
  int buttonIndex = 0;
  auto placeNextButton = [&]() {
    if (buttonIndex > 0) {
      if (rowCursorX + kBtnGap + btnSize <= availW + 0.5f) {
        ImGui::SameLine(0.0f, kBtnGap);
        rowCursorX += kBtnGap + btnSize;
      } else {
        rowCursorX = btnSize;
      }
    } else {
      rowCursorX = btnSize;
    }
    ++buttonIndex;
  };

  // 1. Sort ascending (A-Z)
  placeNextButton();
  const bool sortAscActive =
      (settings.paletteSortKey != PaletteSortKey::Default &&
       settings.paletteSortDir == PaletteSortDirection::Ascending);
  Utils::RenderSquareMenuButton(
      "sort_asc", ICON_FA_ARROW_DOWN_A_Z, "Sort ascending (A-Z)",
      "##SortAscPopup",
      [&]() {
        renderSortPopupItems(settings, PaletteSortDirection::Ascending, result);
      },
      sortAscActive, false, SemanticColors::INFO, btnSize);

  // 2. Sort descending (Z-A)
  placeNextButton();
  const bool sortDescActive =
      (settings.paletteSortKey != PaletteSortKey::Default &&
       settings.paletteSortDir == PaletteSortDirection::Descending);
  Utils::RenderSquareMenuButton(
      "sort_desc", ICON_FA_ARROW_DOWN_Z_A, "Sort descending (Z-A)",
      "##SortDescPopup",
      [&]() {
        renderSortPopupItems(settings, PaletteSortDirection::Descending, result);
      },
      sortDescActive, false, SemanticColors::INFO, btnSize);

  // 3. Toggle labels (disabled in List mode)
  placeNextButton();
  const char *labelTooltip =
      isListMode ? "Labels are always shown in List view" : "Toggle labels";
  if (Utils::RenderSquareIconButton("toggle_labels", ICON_FA_TAG, labelTooltip,
                                    !isListMode && settings.paletteShowLabels,
                                    isListMode, SemanticColors::INFO, btnSize)) {
    settings.paletteShowLabels = !settings.paletteShowLabels;
    result.settingsChanged = true;
  }

  // 4. Tile size / View mode
  placeNextButton();
  Utils::RenderSquareMenuButton(
      "view_size", isListMode ? ICON_FA_LIST : ICON_FA_MAXIMIZE,
      "Tile size / View mode", "##ViewSizePopup",
      [&]() { renderViewSizePopupItems(settings, result); }, false, false,
      SemanticColors::INFO, btnSize);

  // 5. Brush indicator (dog-ear)
  placeNextButton();
  if (Utils::RenderSquareIconButton("dog_ear", ICON_FA_PAINTBRUSH,
                                    "Brush indicator (dog-ear)",
                                    settings.paletteShowDogEar, false,
                                    SemanticColors::INFO, btnSize)) {
    settings.paletteShowDogEar = !settings.paletteShowDogEar;
    result.settingsChanged = true;
  }

  // 6. Decay markers
  placeNextButton();
  if (Utils::RenderSquareIconButton("decay_markers", ICON_FA_HOURGLASS_HALF,
                                    "Decay markers",
                                    settings.paletteShowDecayMarkers, false,
                                    SemanticColors::INFO, btnSize)) {
    settings.paletteShowDecayMarkers = !settings.paletteShowDecayMarkers;
    result.settingsChanged = true;
  }

  // 7. Grid spacing
  placeNextButton();
  Utils::RenderSquareMenuButton(
      "grid_spacing", ICON_FA_TABLE_CELLS, "Grid spacing", "##GridSpacingPopup",
      [&]() { renderSpacingPopupItems(settings, result); }, false, false,
      SemanticColors::INFO, btnSize);

  // 8. Filter all tilesets and palettes (omitted on single-pool views like All items)
  if (options.showFilterAll) {
    placeNextButton();
    bool &filterAllFlag = options.filterAllOverride
                              ? *options.filterAllOverride
                              : settings.paletteFilterAll;
    const char *filterAllTip = options.filterAllTooltip
                                   ? options.filterAllTooltip
                                   : "Filter all tilesets and palettes";
    if (Utils::RenderSquareIconButton("filter_all", ICON_FA_FILTER,
                                      filterAllTip, filterAllFlag, false,
                                      SemanticColors::INFO, btnSize)) {
      filterAllFlag = !filterAllFlag;
      if (!options.filterAllOverride) {
        result.settingsChanged = true;
      }
      result.filterChanged = true;
    }
  }

  // 9. Optional "Show unassigned" toggle (shown only on All brushes palette)
  if (options.showUnassignedToggle) {
    placeNextButton();
    if (Utils::RenderSquareIconButton(
            "show_unassigned", ICON_FA_BOX_OPEN,
            "Show unassigned brushes (not in any XML tileset)",
            options.unassignedOnly, false, SemanticColors::INFO, btnSize)) {
      result.unassignedToggled = true;
      result.filterChanged = true;
    }
  }

  // 10. Optional "Hide empty items" toggle (shown only on All items palette)
  if (options.showHideEmptyToggle) {
    placeNextButton();
    const char *hideEmptyTip =
        options.hideEmptyItems
            ? "Hide empty placeholder items (ON - click to show empty slots)"
            : "Hide empty placeholder items (OFF - showing empty slots)";
    if (Utils::RenderSquareIconButton(
            "hide_empty_items", ICON_FA_EYE_SLASH, hideEmptyTip,
            options.hideEmptyItems, false, SemanticColors::INFO, btnSize)) {
      result.hideEmptyToggled = true;
      result.filterChanged = true;
    }
  }
}

void PaletteToolbar::renderSearchRow(Services::AppSettings &settings,
                                     char *searchBuf, size_t searchBufSize,
                                     PaletteToolbarResult &result,
                                     const PaletteToolbarOptions &options) {
  if (!searchBuf || searchBufSize <= 1) {
    return;
  }

  constexpr float kClearGap = 2.0f;
  const float clearBtnSize = ImGui::GetFrameHeight();
  const float availW = ImGui::GetContentRegionAvail().x;
  const bool hadQueryBefore = (searchBuf[0] != '\0');
  const float inputW = hadQueryBefore
                           ? std::max(16.0f, availW - clearBtnSize - kClearGap)
                           : std::max(16.0f, availW);

  if (focusSearchRequested_) {
    ImGui::SetKeyboardFocusHere();
    focusSearchRequested_ = false;
  }

  ImGui::SetNextItemWidth(inputW);
  const char *hint = options.searchHint
                         ? options.searchHint
                         : (ICON_FA_MAGNIFYING_GLASS " Search...");
  if (ImGui::InputTextWithHint("##PaletteSearch", hint, searchBuf,
                               searchBufSize)) {
    result.filterChanged = true;
  }

  const bool isActive = ImGui::IsItemActive();
  const bool isFocused = ImGui::IsItemFocused();
  const bool isDeactivated = ImGui::IsItemDeactivated();

  if ((isActive || isDeactivated) &&
      (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
       ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))) {
    result.submitFirstMatch = true;
  }

  if ((isActive || isFocused || isDeactivated) &&
      ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    if (hadQueryBefore || searchBuf[0] != '\0') {
      searchBuf[0] = '\0';
      result.filterChanged = true;
      result.filterCleared = true;
    }
    if (options.showFilterAll) {
      bool &filterAllFlag = options.filterAllOverride
                                ? *options.filterAllOverride
                                : settings.paletteFilterAll;
      if (filterAllFlag) {
        filterAllFlag = false;
        if (!options.filterAllOverride) {
          result.settingsChanged = true;
        }
        result.filterChanged = true;
      }
    }
  }

  Utils::SetTooltipOnHover(
      options.searchTooltip
          ? options.searchTooltip
          : "Filter brushes by name, ID, or wildcard (*). Press Enter to jump, Esc to clear.");

  if (hadQueryBefore && searchBuf[0] != '\0') {
    ImGui::SameLine(0.0f, kClearGap);
    if (Utils::RenderSquareIconButton("clear_search", ICON_FA_XMARK,
                                      "Clear search", false, false,
                                      SemanticColors::INFO, clearBtnSize)) {
      searchBuf[0] = '\0';
      result.filterChanged = true;
      result.filterCleared = true;
    }
  }
}

} // namespace MapEditor::UI
