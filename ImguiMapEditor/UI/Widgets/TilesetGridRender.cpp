#include "UI/Widgets/TilesetGridWidget.h"

#include "Brushes/BrushController.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/Tileset/Tileset.h"
#include "Services/AppSettings.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI {

namespace {

constexpr float kListRowGap = 2.0f;

struct TilesetDragPayload {
  const Domain::Tileset::Tileset *tileset = nullptr;
  size_t sourceIndex = 0;
};

} // namespace

void TilesetGridWidget::resolvePendingSelection() {
  if (!pendingSelectBrush_ && pendingSelectBrushName_.empty()) {
    return;
  }

  selectedIndices_.clear();
  int flatIdx = 0;
  bool found = false;
  for (const auto &run : model_.getRuns()) {
    for (const auto &entry : run.entries) {
      const bool pointerMatch =
          pendingSelectBrush_ != nullptr && entry.brush == pendingSelectBrush_;
      const bool nameMatch = pendingSelectBrush_ == nullptr &&
                             entry.brush != nullptr &&
                             entry.brush->getName() == pendingSelectBrushName_;
      if (entry.brush && (pointerMatch || nameMatch)) {
        selectedIndices_.insert(flatIdx);
        selectedBrush_ = entry.brush;
        found = true;
        break;
      }
      ++flatIdx;
    }
    if (found) {
      break;
    }
  }

  pendingSelectBrush_ = nullptr;
  pendingSelectBrushName_.clear();
}

void TilesetGridWidget::handleScrollToTarget(const PaletteDisplayRun &run,
                                             int columns, float rowStride) {
  if (!scrollToBrush_ && scrollToBrushName_.empty()) {
    return;
  }

  const int safeCols = std::max(1, columns);
  for (size_t i = 0; i < run.entries.size(); ++i) {
    const auto *b = run.entries[i].brush;
    const bool pointerMatch = (scrollToBrush_ != nullptr && b == scrollToBrush_);
    const bool nameMatch = (scrollToBrush_ == nullptr && b != nullptr &&
                            !scrollToBrushName_.empty() &&
                            b->getName() == scrollToBrushName_);
    if (pointerMatch || nameMatch) {
      const int targetRow = static_cast<int>(i) / safeCols;
      const float runTopY = ImGui::GetCursorPosY();
      ImGui::SetScrollY(
          std::max(0.0f, runTopY + static_cast<float>(targetRow) * rowStride -
                             rowStride));
      scrollToBrush_ = nullptr;
      scrollToBrushName_.clear();
      break;
    }
  }
}

void TilesetGridWidget::handleEntryInteractions(
    const PaletteDisplayEntry &entry, int flatIndex, bool allowDragDrop,
    bool isSelected, bool isHovered, bool isClicked) {
  if (!entry.brush) {
    return;
  }

  if (allowDragDrop && currentTileset_) {
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
      const TilesetDragPayload dragData{
          .tileset = currentTileset_,
          .sourceIndex = entry.originalTilesetIndex,
      };
      ImGui::SetDragDropPayload("TILESET_ENTRY", &dragData, sizeof(dragData));
      ImGui::Text("Moving: %s", entry.meta.displayName.c_str());
      ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
      if (const ImGuiPayload *payload =
              ImGui::AcceptDragDropPayload("TILESET_ENTRY");
          payload &&
          payload->DataSize == static_cast<int>(sizeof(TilesetDragPayload))) {
        const auto *data =
            static_cast<const TilesetDragPayload *>(payload->Data);
        if (data->tileset == currentTileset_ &&
            data->sourceIndex != entry.originalTilesetIndex) {
          currentTileset_->moveEntry(data->sourceIndex,
                                     entry.originalTilesetIndex);
          ++tilesetRevision_;
          model_.markDirty();
          if (onTilesetModified_) {
            onTilesetModified_(*currentTileset_);
          }
        }
      }
      ImGui::EndDragDropTarget();
    }
  }

  if (isHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
      (model_.isFiltering() || model_.isFilterAll())) {
    tooltipCard_.onClick(entry.brush);
    jumpToEntry(entry);
    return;
  }

  if (!isClicked) {
    return;
  }
  tooltipCard_.onClick(entry.brush);

  const bool allowMultiSelect = !model_.isFilterAll();
  const bool ctrlHeld = allowMultiSelect && ImGui::GetIO().KeyCtrl;
  const bool shiftHeld = allowMultiSelect && ImGui::GetIO().KeyShift;
  if (ctrlHeld) {
    if (isSelected) {
      selectedIndices_.erase(flatIndex);
    } else {
      selectedIndices_.insert(flatIndex);
    }
  } else if (shiftHeld && lastClickedIndex_ >= 0) {
    const int lo = std::min(lastClickedIndex_, flatIndex);
    const int hi = std::max(lastClickedIndex_, flatIndex);
    for (int k = lo; k <= hi; ++k) {
      selectedIndices_.insert(k);
    }
  } else {
    selectedIndices_.clear();
    selectedIndices_.insert(flatIndex);
    activateBrush(entry.brush);
  }
  lastClickedIndex_ = flatIndex;
}

void TilesetGridWidget::renderGridRun(
    const PaletteDisplayRun &run, size_t runIdx, size_t flatOffset,
    const PaletteSlotColors &slotColors, const Services::AppSettings &settings,
    const PaletteDisplayEntry *&hoveredEntryOut) {
  if (run.entries.empty()) {
    return;
  }

  const float iconSize =
      std::clamp(settings.paletteIconSize,
                 Services::AppSettings::MIN_PALETTE_ICON_SIZE,
                 Services::AppSettings::MAX_PALETTE_ICON_SIZE);
  const bool showLabels = settings.paletteShowLabels;
  const int spacing =
      Services::normalizePaletteGridSpacing(settings.paletteGridSpacing);
  const float cellW = paletteGridCellWidth(iconSize);
  const float cellH = paletteGridCellHeight(iconSize, showLabels);
  const float rowStride = cellH + static_cast<float>(spacing);
  const int availW =
      std::max(1, static_cast<int>(std::floor(ImGui::GetContentRegionAvail().x)));
  const JustifiedGridLayout layout = computeJustifiedGridColumns(
      availW, static_cast<int>(std::lround(cellW)), spacing);
  const int columns = layout.columns;

  handleScrollToTarget(run, columns, rowStride);

  const bool allowDragDrop = model_.canDragReorder();
  const int totalItems = static_cast<int>(run.entries.size());
  const int totalRows = (totalItems + columns - 1) / columns;
  const float runStartX = ImGui::GetCursorPosX();
  ImDrawList *dl = ImGui::GetWindowDrawList();

  ImGui::PushID(static_cast<int>(runIdx));
  ImGui::PushStyleVar(
      ImGuiStyleVar_ItemSpacing,
      ImVec2(static_cast<float>(spacing), static_cast<float>(spacing)));

  ImGuiListClipper clipper;
  clipper.Begin(totalRows, rowStride);
  while (clipper.Step()) {
    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
      const float rowCursorY = ImGui::GetCursorPosY();
      const int rStart = row * columns;
      const int rEnd = std::min(rStart + columns, totalItems);
      for (int i = rStart; i < rEnd; ++i) {
        const int col = i - rStart;
        const auto &entry = run.entries[static_cast<size_t>(i)];
        const auto *brush = entry.brush;
        if (!brush) {
          continue;
        }

        ImGui::SetCursorPos(ImVec2(
            runStartX + static_cast<float>(justifiedColumnX(layout, col)),
            rowCursorY));

        ImGui::PushID(i);
        const ImVec2 cellMin = ImGui::GetCursorScreenPos();
        const ImVec2 cellMax(cellMin.x + cellW, cellMin.y + cellH);

        const bool wasHovered = (brush == lastHoveredBrush_);
        const auto preview = getBrushPreview(brush, wasHovered);

        ImGui::InvisibleButton("##slot", ImVec2(cellW, cellH));
        const bool isHovered = ImGui::IsItemHovered();
        const bool isClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        if (isHovered) {
          hoveredEntryOut = &entry;
        }

        const int flatIdx = static_cast<int>(flatOffset + static_cast<size_t>(i));
        const bool isSelected =
            (!model_.isFilterAll() && selectedIndices_.count(flatIdx) > 0) ||
            selectedBrush_ == brush ||
            (brushController_ && brushController_->getCurrentBrush() == brush);

        const auto [isPulsing, pulseAlpha] = computePulseState(brush);
        const PaletteGridSlotRenderSpec spec{
            .cellMin = cellMin,
            .cellMax = cellMax,
            .iconSize = iconSize,
            .preview = &preview,
            .label = entry.meta.displayName,
            .dogEarCategory = entry.meta.dogEarCategory,
            .indicator = Utils::resolveBrushIndicator(brush, clientData_, technicalItems_),
            .showLabels = showLabels,
            .showDogEar = settings.paletteShowDogEar,
            .showDecayBadge = settings.paletteShowDecayMarkers && entry.hasDecay,
            .selected = isSelected,
            .hovered = isHovered,
            .pulseAlpha = isPulsing ? pulseAlpha : 0.0f,
        };
        renderGridSlot(dl, spec, slotColors);

        handleEntryInteractions(entry, flatIdx, allowDragDrop, isSelected,
                                isHovered, isClicked);
        ImGui::PopID();
      }
    }
  }

  ImGui::PopStyleVar();
  ImGui::PopID();
}

void TilesetGridWidget::renderListRun(
    const PaletteDisplayRun &run, size_t runIdx, size_t flatOffset,
    const PaletteSlotColors &slotColors, const Services::AppSettings &settings,
    const PaletteDisplayEntry *&hoveredEntryOut) {
  if (run.entries.empty()) {
    return;
  }

  const float rowH = paletteListRowHeight();
  const float rowStride = rowH + kListRowGap;
  const float marginX = static_cast<float>(
      Services::normalizePaletteGridSpacing(settings.paletteGridSpacing));
  const float availW = std::max(16.0f, ImGui::GetContentRegionAvail().x);
  const float rowW = std::max(16.0f, availW - 2.0f * marginX);

  handleScrollToTarget(run, 1, rowStride);

  const bool allowDragDrop = model_.canDragReorder();
  const int totalItems = static_cast<int>(run.entries.size());
  const float runStartX = ImGui::GetCursorPosX();
  ImDrawList *dl = ImGui::GetWindowDrawList();

  ImGui::PushID(static_cast<int>(runIdx));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                      ImVec2(marginX, kListRowGap));

  ImGuiListClipper clipper;
  clipper.Begin(totalItems, rowStride);
  while (clipper.Step()) {
    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
      const auto &entry = run.entries[static_cast<size_t>(i)];
      const auto *brush = entry.brush;
      if (!brush) {
        continue;
      }

      ImGui::SetCursorPosX(runStartX + marginX);
      ImGui::PushID(i);

      const ImVec2 rowMin = ImGui::GetCursorScreenPos();
      const ImVec2 rowMax(rowMin.x + rowW, rowMin.y + rowH);
      const bool wasHovered = (brush == lastHoveredBrush_);
      const auto preview = getBrushPreview(brush, wasHovered);

      ImGui::InvisibleButton("##row", ImVec2(rowW, rowH));
      const bool isHovered = ImGui::IsItemHovered();
      const bool isClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
      if (isHovered) {
        hoveredEntryOut = &entry;
      }

      const int flatIdx = static_cast<int>(flatOffset + static_cast<size_t>(i));
      const bool isSelected =
          (!model_.isFilterAll() && selectedIndices_.count(flatIdx) > 0) ||
          selectedBrush_ == brush ||
          (brushController_ && brushController_->getCurrentBrush() == brush);

      const auto [isPulsing, pulseAlpha] = computePulseState(brush);
      const PaletteListRowRenderSpec spec{
          .rowMin = rowMin,
          .rowMax = rowMax,
          .preview = &preview,
          .displayName = entry.meta.displayName,
          .serverId = entry.meta.serverId,
          .dogEarCategory = entry.meta.dogEarCategory,
          .indicator = Utils::resolveBrushIndicator(brush, clientData_, technicalItems_),
          .showDogEar = settings.paletteShowDogEar,
          .showDecayBadge = settings.paletteShowDecayMarkers && entry.hasDecay,
          .selected = isSelected,
          .hovered = isHovered,
          .pulseAlpha = isPulsing ? pulseAlpha : 0.0f,
      };
      renderListRow(dl, spec, slotColors);

      handleEntryInteractions(entry, flatIdx, allowDragDrop, isSelected,
                              isHovered, isClicked);
      ImGui::PopID();
    }
  }

  ImGui::PopStyleVar();
  ImGui::PopID();
}

void TilesetGridWidget::renderBrushGrid() {
  if (!tilesetRegistry_) {
    tooltipCard_.reset();
    lastHoveredBrush_ = nullptr;
    ImGui::TextDisabled(ICON_FA_TRIANGLE_EXCLAMATION
                        " Registry not initialized");
    return;
  }

  const bool globalSearch = isGlobalFilterActive();
  if (!globalSearch && !currentTileset_) {
    tooltipCard_.reset();
    lastHoveredBrush_ = nullptr;
    ImGui::TextDisabled(ICON_FA_TRIANGLE_EXCLAMATION " Tileset not found");
    return;
  }

  syncActiveBrushSelection();
  uiAnimElapsedMs_ = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();

  const Services::AppSettings &settings = effectiveSettings();
  const int spacing =
      Services::normalizePaletteGridSpacing(settings.paletteGridSpacing);

  if (model_.sync(buildModelInputs())) {
    tooltipCard_.onListRebuilt();
  }
  resolvePendingSelection();

  const PaletteSlotColors slotColors = resolvePaletteSlotColors();
  const PaletteDisplayEntry *hoveredEntryThisFrame = nullptr;
  bool wheelScrolled = false;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                      ImVec2(0.0f, static_cast<float>(spacing)));
  if (ImGui::BeginChild("BrushGrid", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
    const ImGuiIO &io = ImGui::GetIO();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
        (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f)) {
      tooltipCard_.onWheel();
      wheelScrolled = true;
    }
    if (model_.isEmpty()) {
      ImGui::Indent(8.0f);
      ImGui::Spacing();
      if (model_.isFiltering()) {
        ImGui::TextDisabled(ICON_FA_FILTER_CIRCLE_XMARK
                            " No brushes match filter");
      } else {
        ImGui::TextDisabled(ICON_FA_BOX_OPEN " No brushes in this tileset");
      }
      ImGui::Unindent(8.0f);
    } else {
      const bool isListMode =
          (settings.paletteViewMode == Services::PaletteViewMode::List);
      const auto &runs = model_.getRuns();

      size_t flatOffset = 0;
      for (size_t runIdx = 0; runIdx < runs.size(); ++runIdx) {
        const auto &run = runs[runIdx];
        const size_t currentRunOffset = flatOffset;
        flatOffset += run.entries.size();
        bool sectionOpen = true;
        if (run.hasSeparator) {
          // Auto-expand collapsed section if a jump target lives inside it.
          if ((scrollToBrush_ || !scrollToBrushName_.empty()) &&
              collapsedSections_[run.separatorEntryIndex]) {
            for (const auto &entry : run.entries) {
              if ((scrollToBrush_ && entry.brush == scrollToBrush_) ||
                  (!scrollToBrush_ && entry.brush &&
                   entry.brush->getName() == scrollToBrushName_)) {
                ImGui::SetNextItemOpen(true, ImGuiCond_Always);
                break;
              }
            }
          }

          ImGui::PushID(static_cast<int>(run.separatorEntryIndex + 100000u));
          const char *title =
              run.separatorTitle.empty() ? "---" : run.separatorTitle.c_str();
          sectionOpen =
              ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen);
          collapsedSections_[run.separatorEntryIndex] = !sectionOpen;
          ImGui::PopID();
        }

        if (!sectionOpen) {
          continue;
        }

        if (isListMode) {
          renderListRun(run, runIdx, currentRunOffset, slotColors, settings,
                        hoveredEntryThisFrame);
        } else {
          renderGridRun(run, runIdx, currentRunOffset, slotColors, settings,
                        hoveredEntryThisFrame);
        }
      }
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();

  const Brushes::IBrush *hoveredBrush =
      (!wheelScrolled && hoveredEntryThisFrame) ? hoveredEntryThisFrame->brush
                                                : nullptr;
  lastHoveredBrush_ = hoveredBrush;

  if (settings.paletteTooltipEnabled) {
    const double nowSeconds = ImGui::GetTime();
    if (tooltipCard_.updateHover(hoveredBrush, nowSeconds,
                                 settings.paletteTooltipDelayMs) &&
        hoveredEntryThisFrame != nullptr) {
      const bool showSourceContext =
          model_.isFiltering() || model_.isFilterAll();
      const PaletteTooltipRenderParams tipParams{
          .brush = hoveredEntryThisFrame->brush,
          .brushRegistry = brushRegistry_,
          .clientData = clientData_,
          .technicalItems = technicalItems_,
          .spriteManager = spriteManager_,
          .uiAnimationMode = settings.uiAnimationMode,
          .tileSize = settings.paletteTooltipTileSize,
          .elapsedMs = uiAnimElapsedMs_,
          .nowSeconds = nowSeconds,
          .isLightTheme = slotColors.isLightTheme,
          .sourcePalette = showSourceContext
                               ? std::string_view(
                                     hoveredEntryThisFrame->sourcePalette)
                               : std::string_view{},
          .sourceTileset = showSourceContext
                               ? std::string_view(
                                     hoveredEntryThisFrame->sourceTileset)
                               : std::string_view{},
          .showJumpHint = showSourceContext,
      };
      tooltipCard_.renderTooltip(tipParams);
    }
  } else {
    tooltipCard_.reset();
  }
}

} // namespace MapEditor::UI
