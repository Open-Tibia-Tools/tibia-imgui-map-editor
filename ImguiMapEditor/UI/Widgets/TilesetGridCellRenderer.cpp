#include "UI/Widgets/TilesetGridCellRenderer.h"

#include "Brushes/BrushController.h"
#include "Brushes/Core/IBrush.h"
#include "Core/UiAnimationMode.h"
#include "Domain/Tileset/Tileset.h"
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

[[nodiscard]] bool isEntrySelected(const TilesetGridRenderContext &ctx,
                                   const Brushes::IBrush *brush, int flatIdx) {
  return (!ctx.model->isFilterAll() && ctx.selectedIndices &&
          ctx.selectedIndices->count(flatIdx) > 0) ||
         ctx.selectedBrush == brush ||
         (ctx.brushController && ctx.brushController->getCurrentBrush() == brush);
}

} // namespace

void TilesetGridCellRenderer::resetTooltip() noexcept { tooltipCard_.reset(); }

void TilesetGridCellRenderer::resetHoverAndTooltip() noexcept {
  tooltipCard_.reset();
  lastHoveredBrush_ = nullptr;
}

void TilesetGridCellRenderer::onListRebuilt() noexcept {
  tooltipCard_.onListRebuilt();
}

void TilesetGridCellRenderer::clearSessionPointers() noexcept {
  scrollToBrush_ = nullptr;
  scrollToBrushName_.clear();
  pulseBrush_ = nullptr;
  pulseBrushName_.clear();
  pulseStartTime_ = -1.0f;
  lastHoveredBrush_ = nullptr;
  tooltipCard_.reset();
}

void TilesetGridCellRenderer::requestScrollTo(const std::string &brushName) {
  scrollToBrushName_ = brushName;
  scrollToBrush_ = nullptr;
}

void TilesetGridCellRenderer::requestScrollTo(const Brushes::IBrush *brush) {
  scrollToBrush_ = brush;
  scrollToBrushName_ = brush ? brush->getName() : std::string{};
}

void TilesetGridCellRenderer::requestPulse(const std::string &brushName) {
  pulseBrushName_ = brushName;
  pulseBrush_ = nullptr;
  pulseStartTime_ = -1.0f;
}

void TilesetGridCellRenderer::requestPulse(const Brushes::IBrush *brush) {
  pulseBrush_ = brush;
  pulseBrushName_ = brush ? brush->getName() : std::string{};
  pulseStartTime_ = -1.0f;
}

Utils::ResolvedBrushPreview TilesetGridCellRenderer::getBrushPreview(
    const TilesetGridRenderContext &ctx, const Brushes::IBrush *brush,
    bool isHovered) const {
  bool animate = false;
  switch (ctx.settings->uiAnimationMode) {
  case UiAnimationMode::Off:
    animate = false;
    break;
  case UiAnimationMode::OnHover:
    animate = isHovered;
    break;
  case UiAnimationMode::Always:
    animate = true;
    break;
  }
  return Utils::ResolveBrushPreview(brush, ctx.clientData, ctx.spriteManager,
                                    animate, animate ? uiAnimElapsedMs_ : 0);
}

std::pair<bool, float>
TilesetGridCellRenderer::computePulseState(const Brushes::IBrush *brush) {
  bool isPulsing = (pulseBrush_ != nullptr && brush == pulseBrush_);
  if (!isPulsing && !pulseBrushName_.empty() && brush != nullptr) {
    isPulsing = (brush->getName() == pulseBrushName_);
  }
  if (!isPulsing) {
    return {false, 0.0f};
  }

  const float currentTime = static_cast<float>(ImGui::GetTime());
  if (pulseStartTime_ < 0.0f) {
    pulseStartTime_ = currentTime;
  }
  const float elapsed = currentTime - pulseStartTime_;
  if (elapsed >= PULSE_DURATION) {
    pulseBrush_ = nullptr;
    pulseBrushName_.clear();
    pulseStartTime_ = -1.0f;
    return {false, 0.0f};
  }
  const float wave = 0.5f + 0.5f * std::sin(elapsed * 8.0f);
  return {true, 0.25f + 0.75f * wave};
}

void TilesetGridCellRenderer::handleScrollToTarget(const PaletteDisplayRun &run,
                                                   int columns,
                                                   float rowStride) {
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

bool TilesetGridCellRenderer::shouldAutoExpandSection(
    const PaletteDisplayRun &run) const noexcept {
  if (!scrollToBrush_ && scrollToBrushName_.empty()) {
    return false;
  }
  const auto it = collapsedSections_.find(run.separatorEntryIndex);
  if (it == collapsedSections_.end() || !it->second) {
    return false;
  }
  for (const auto &entry : run.entries) {
    if ((scrollToBrush_ && entry.brush == scrollToBrush_) ||
        (!scrollToBrush_ && entry.brush &&
         entry.brush->getName() == scrollToBrushName_)) {
      return true;
    }
  }
  return false;
}

void TilesetGridCellRenderer::handleEntryInteractions(
    const TilesetGridRenderContext &ctx, const PaletteDisplayEntry &entry,
    int flatIndex, const EntryInteractionState &state,
    TilesetGridInteraction &interactionOut) {
  if (!entry.brush) {
    return;
  }

  if (ctx.allowDragDrop && ctx.currentTileset) {
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
      const TilesetDragPayload dragData{
          .tileset = ctx.currentTileset,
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
        if (data->tileset == ctx.currentTileset &&
            data->sourceIndex != entry.originalTilesetIndex) {
          interactionOut.reorderMove = TilesetGridReorderMove{
              .sourceIndex = data->sourceIndex,
              .targetIndex = entry.originalTilesetIndex,
          };
        }
      }
      ImGui::EndDragDropTarget();
    }
  }

  if (state.isHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
      (ctx.model->isFiltering() || ctx.model->isFilterAll())) {
    tooltipCard_.onClick(entry.brush);
    interactionOut.doubleClickedEntry = &entry;
    return;
  }

  if (!state.isClicked) {
    return;
  }
  tooltipCard_.onClick(entry.brush);

  const bool allowMultiSelect = !ctx.model->isFilterAll();
  interactionOut.clickedEntry = &entry;
  interactionOut.clickedFlatIndex = flatIndex;
  interactionOut.clickedWasSelected = state.isSelected;
  interactionOut.ctrlHeld = allowMultiSelect && ImGui::GetIO().KeyCtrl;
  interactionOut.shiftHeld = allowMultiSelect && ImGui::GetIO().KeyShift;
}

void TilesetGridCellRenderer::renderGridRun(
    const TilesetGridRenderContext &ctx, const PaletteDisplayRun &run,
    size_t runIdx, size_t flatOffset, const PaletteSlotColors &slotColors,
    const PaletteDisplayEntry *&hoveredEntryOut,
    TilesetGridInteraction &interactionOut) {
  if (run.entries.empty()) {
    return;
  }

  const Services::AppSettings &settings = *ctx.settings;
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
        const auto preview = getBrushPreview(ctx, brush, wasHovered);

        ImGui::InvisibleButton("##slot", ImVec2(cellW, cellH));
        const bool isHovered = ImGui::IsItemHovered();
        const bool isClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        if (isHovered) {
          hoveredEntryOut = &entry;
        }

        const int flatIdx =
            static_cast<int>(flatOffset + static_cast<size_t>(i));
        const bool isSelected = isEntrySelected(ctx, brush, flatIdx);
        const auto [isPulsing, pulseAlpha] = computePulseState(brush);
        const PaletteGridSlotRenderSpec spec{
            .cellMin = cellMin,
            .cellMax = cellMax,
            .iconSize = iconSize,
            .preview = &preview,
            .label = entry.meta.displayName,
            .dogEarCategory = entry.meta.dogEarCategory,
            .indicator = Utils::resolveBrushIndicator(brush, ctx.clientData,
                                                      ctx.technicalItems),
            .showLabels = showLabels,
            .showDogEar = settings.paletteShowDogEar,
            .showDecayBadge =
                settings.paletteShowDecayMarkers && entry.hasDecay,
            .selected = isSelected,
            .hovered = isHovered,
            .pulseAlpha = isPulsing ? pulseAlpha : 0.0f,
        };
        renderGridSlot(dl, spec, slotColors);

        handleEntryInteractions(ctx, entry, flatIdx,
                                {.isSelected = isSelected,
                                 .isHovered = isHovered,
                                 .isClicked = isClicked},
                                interactionOut);
        ImGui::PopID();
      }
    }
  }

  ImGui::PopStyleVar();
  ImGui::PopID();
}

void TilesetGridCellRenderer::renderListRun(
    const TilesetGridRenderContext &ctx, const PaletteDisplayRun &run,
    size_t runIdx, size_t flatOffset, const PaletteSlotColors &slotColors,
    const PaletteDisplayEntry *&hoveredEntryOut,
    TilesetGridInteraction &interactionOut) {
  if (run.entries.empty()) {
    return;
  }

  const Services::AppSettings &settings = *ctx.settings;
  const float rowH = paletteListRowHeight();
  const float rowStride = rowH + kListRowGap;
  const float marginX = static_cast<float>(
      Services::normalizePaletteGridSpacing(settings.paletteGridSpacing));
  const float availW = std::max(16.0f, ImGui::GetContentRegionAvail().x);
  const float rowW = std::max(16.0f, availW - 2.0f * marginX);

  handleScrollToTarget(run, 1, rowStride);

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
      const auto preview = getBrushPreview(ctx, brush, wasHovered);

      ImGui::InvisibleButton("##row", ImVec2(rowW, rowH));
      const bool isHovered = ImGui::IsItemHovered();
      const bool isClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
      if (isHovered) {
        hoveredEntryOut = &entry;
      }

      const int flatIdx =
          static_cast<int>(flatOffset + static_cast<size_t>(i));
      const bool isSelected = isEntrySelected(ctx, brush, flatIdx);
      const auto [isPulsing, pulseAlpha] = computePulseState(brush);
      const PaletteListRowRenderSpec spec{
          .rowMin = rowMin,
          .rowMax = rowMax,
          .preview = &preview,
          .displayName = entry.meta.displayName,
          .serverId = entry.meta.serverId,
          .dogEarCategory = entry.meta.dogEarCategory,
          .indicator = Utils::resolveBrushIndicator(brush, ctx.clientData,
                                                    ctx.technicalItems),
          .showDogEar = settings.paletteShowDogEar,
          .showDecayBadge = settings.paletteShowDecayMarkers && entry.hasDecay,
          .selected = isSelected,
          .hovered = isHovered,
          .pulseAlpha = isPulsing ? pulseAlpha : 0.0f,
      };
      renderListRow(dl, spec, slotColors);

      handleEntryInteractions(ctx, entry, flatIdx,
                              {.isSelected = isSelected,
                               .isHovered = isHovered,
                               .isClicked = isClicked},
                              interactionOut);
      ImGui::PopID();
    }
  }

  ImGui::PopStyleVar();
  ImGui::PopID();
}

void TilesetGridCellRenderer::renderTooltipIfVisible(
    const TilesetGridRenderContext &ctx, const PaletteSlotColors &slotColors,
    const PaletteDisplayEntry *hoveredEntry, bool wheelScrolled) {
  const Brushes::IBrush *hoveredBrush =
      (!wheelScrolled && hoveredEntry) ? hoveredEntry->brush : nullptr;
  lastHoveredBrush_ = hoveredBrush;

  const Services::AppSettings &settings = *ctx.settings;
  if (!settings.paletteTooltipEnabled) {
    tooltipCard_.reset();
    return;
  }

  const double nowSeconds = ImGui::GetTime();
  if (!tooltipCard_.updateHoverTarget(hoveredBrush, 0, nowSeconds,
                                      settings.paletteTooltipDelayMs) ||
      hoveredEntry == nullptr) {
    return;
  }

  const bool showSourceContext =
      ctx.model->isFiltering() || ctx.model->isFilterAll();
  const PaletteTooltipRenderParams tipParams{
      .brush = hoveredEntry->brush,
      .brushRegistry = ctx.brushRegistry,
      .clientData = ctx.clientData,
      .technicalItems = ctx.technicalItems,
      .spriteManager = ctx.spriteManager,
      .uiAnimationMode = settings.uiAnimationMode,
      .tileSize = settings.paletteTooltipTileSize,
      .elapsedMs = uiAnimElapsedMs_,
      .nowSeconds = nowSeconds,
      .isLightTheme = slotColors.isLightTheme,
      .sourcePalette = showSourceContext
                           ? std::string_view(hoveredEntry->sourcePalette)
                           : std::string_view{},
      .sourceTileset = showSourceContext
                           ? std::string_view(hoveredEntry->sourceTileset)
                           : std::string_view{},
      .showJumpHint = showSourceContext,
  };
  tooltipCard_.renderTooltip(tipParams);
}

TilesetGridInteraction
TilesetGridCellRenderer::render(const TilesetGridRenderContext &ctx) {
  TilesetGridInteraction interaction{};
  if (!ctx.model || !ctx.settings) {
    return interaction;
  }

  uiAnimElapsedMs_ = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();

  const Services::AppSettings &settings = *ctx.settings;
  const int spacing =
      Services::normalizePaletteGridSpacing(settings.paletteGridSpacing);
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
    if (ctx.model->isEmpty()) {
      ImGui::Indent(8.0f);
      ImGui::Spacing();
      if (ctx.model->isFiltering()) {
        ImGui::TextDisabled(ICON_FA_FILTER_CIRCLE_XMARK
                            " No brushes match filter");
      } else {
        ImGui::TextDisabled(ICON_FA_BOX_OPEN " No brushes in this tileset");
      }
      ImGui::Unindent(8.0f);
    } else {
      const bool isListMode =
          (settings.paletteViewMode == Services::PaletteViewMode::List);
      const auto &runs = ctx.model->getRuns();

      size_t flatOffset = 0;
      for (size_t runIdx = 0; runIdx < runs.size(); ++runIdx) {
        const auto &run = runs[runIdx];
        const size_t currentRunOffset = flatOffset;
        flatOffset += run.entries.size();
        bool sectionOpen = true;
        if (run.hasSeparator) {
          if (shouldAutoExpandSection(run)) {
            ImGui::SetNextItemOpen(true, ImGuiCond_Always);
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
          renderListRun(ctx, run, runIdx, currentRunOffset, slotColors,
                        hoveredEntryThisFrame, interaction);
        } else {
          renderGridRun(ctx, run, runIdx, currentRunOffset, slotColors,
                        hoveredEntryThisFrame, interaction);
        }
      }
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();

  renderTooltipIfVisible(ctx, slotColors, hoveredEntryThisFrame, wheelScrolled);
  return interaction;
}

} // namespace MapEditor::UI
