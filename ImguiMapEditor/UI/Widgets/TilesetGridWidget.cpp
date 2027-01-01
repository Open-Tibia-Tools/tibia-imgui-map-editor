#include "UI/Widgets/TilesetGridWidget.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Core/ICanvasModeService.h"
#include "Domain/Tileset/Tileset.h"
#include "Services/AppSettings.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <imgui.h>
#include <string_view>
#include <utility>

namespace MapEditor::UI {

TilesetGridWidget::TilesetGridWidget() = default;

TilesetGridWidget::~TilesetGridWidget() = default;

void TilesetGridWidget::initialize(
    const Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager,
    Brushes::BrushController *brushController,
    Domain::Tileset::TilesetRegistry & /*tilesetRegistry*/,
    Services::AppSettings *appSettings,
    const Brushes::BrushRegistry *brushRegistry) {
  clientData_ = clientData;
  spriteManager_ = spriteManager;
  brushController_ = brushController;
  if (appSettings) {
    appSettings_ = appSettings;
  }
  if (brushRegistry) {
    brushRegistry_ = brushRegistry;
  }
  cellRenderer_.resetTooltip();
  model_.invalidateDecayCache();
}

void TilesetGridWidget::bindStandaloneContext(
    const Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager,
    Brushes::BrushController *brushController,
    Services::AppSettings *appSettings,
    const Brushes::BrushRegistry *brushRegistry,
    const Services::TechnicalItemRegistry *technicalItems) {
  const bool clientChanged = (clientData_ != clientData);
  const bool registryChanged = (brushRegistry_ != brushRegistry);
  clientData_ = clientData;
  spriteManager_ = spriteManager;
  brushController_ = brushController;
  if (appSettings) {
    appSettings_ = appSettings;
  }
  brushRegistry_ = brushRegistry;
  technicalItems_ = technicalItems;
  if (clientChanged) {
    model_.invalidateDecayCache();
  }
  if (clientChanged || registryChanged) {
    cellRenderer_.resetTooltip();
    model_.markDirty();
  }
}

void TilesetGridWidget::setBrushRegistry(
    const Brushes::BrushRegistry *brushRegistry) {
  if (brushRegistry_ != brushRegistry) {
    brushRegistry_ = brushRegistry;
    cellRenderer_.resetTooltip();
    model_.markDirty();
  }
}

void TilesetGridWidget::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *technicalItems) {
  if (technicalItems_ != technicalItems) {
    technicalItems_ = technicalItems;
    cellRenderer_.resetTooltip();
  }
}

void TilesetGridWidget::setCurrentPaletteName(std::string paletteName) {
  if (currentPaletteName_ != paletteName) {
    currentPaletteName_ = std::move(paletteName);
    cellRenderer_.resetTooltip();
    model_.markDirty();
  }
}

void TilesetGridWidget::setCrossPaletteBrushes(
    std::span<const PaletteCrossBrushEntry> brushes, uint64_t version) {
  crossPaletteBrushes_ = brushes;
  crossPaletteVersion_ = version;
  cellRenderer_.resetTooltip();
  model_.markDirty();
}

void TilesetGridWidget::setTileset(Domain::Tileset::Tileset *tileset) {
  if (currentTileset_ != tileset) {
    currentTileset_ = tileset;
    tilesetName_ = tileset ? tileset->getName() : std::string{};
    selectedIndices_.clear();
    lastClickedIndex_ = -1;
    cellRenderer_.resetHoverAndTooltip();
    model_.markDirty();
  }
}

void TilesetGridWidget::clearSessionPointers() {
  clientData_ = nullptr;
  spriteManager_ = nullptr;
  currentTileset_ = nullptr;
  tilesetName_.clear();
  crossPaletteBrushes_ = {};
  selectedBrush_ = nullptr;
  pendingSelectBrush_ = nullptr;
  syncedActiveBrush_ = nullptr;
  selectedIndices_.clear();
  lastClickedIndex_ = -1;
  cellRenderer_.clearSessionPointers();
  model_.invalidateDecayCache();
  model_.sync(buildModelInputs());
}

Services::AppSettings &TilesetGridWidget::effectiveSettings() noexcept {
  return appSettings_ ? *appSettings_ : fallbackSettings_;
}

const Services::AppSettings &
TilesetGridWidget::effectiveSettings() const noexcept {
  return appSettings_ ? *appSettings_ : fallbackSettings_;
}

bool TilesetGridWidget::hasActiveFilter() const noexcept {
  return !MapEditor::Utils::trimAsciiWhitespace(filterBuffer_.data()).empty();
}

bool TilesetGridWidget::isGlobalFilterActive() const noexcept {
  const bool filterAll =
      localFilterAll_ ? *localFilterAll_ : effectiveSettings().paletteFilterAll;
  return filterAll && hasActiveFilter() && !crossPaletteBrushes_.empty();
}

void TilesetGridWidget::clearFilter() {
  if (filterBuffer_[0] != '\0') {
    filterBuffer_[0] = '\0';
    cellRenderer_.resetTooltip();
    model_.markDirty();
  }
}

void TilesetGridWidget::selectBrush(const std::string &brushName, bool scrollTo,
                                    bool pulse) {
  pendingSelectBrushName_ = brushName;
  pendingSelectBrush_ = nullptr;
  if (scrollTo) {
    cellRenderer_.requestScrollTo(brushName);
  }
  if (pulse) {
    cellRenderer_.requestPulse(brushName);
  }
}

void TilesetGridWidget::selectBrush(const Brushes::IBrush *brush, bool scrollTo,
                                    bool pulse) {
  pendingSelectBrush_ = brush;
  pendingSelectBrushName_ = brush ? brush->getName() : std::string{};
  if (scrollTo) {
    cellRenderer_.requestScrollTo(brush);
  }
  if (pulse) {
    cellRenderer_.requestPulse(brush);
  }
}

PaletteGridInputs TilesetGridWidget::buildModelInputs() const noexcept {
  const auto &settings = effectiveSettings();
  const std::string_view filterView(filterBuffer_.data());
  const bool filterAll =
      localFilterAll_ ? *localFilterAll_ : settings.paletteFilterAll;
  const bool globalSearch =
      filterAll && !MapEditor::Utils::trimAsciiWhitespace(filterView).empty() &&
      !crossPaletteBrushes_.empty();

  return PaletteGridInputs{
      .tileset = currentTileset_,
      .currentPaletteName = currentPaletteName_,
      .filterText = filterView,
      .filterAll = globalSearch,
      .sortKey = settings.paletteSortKey,
      .sortDir = settings.paletteSortDir,
      .showDecayMarkers = settings.paletteShowDecayMarkers,
      .crossPaletteBrushes = crossPaletteBrushes_,
      .crossPaletteVersion = crossPaletteVersion_,
      .tilesetRevision = tilesetRevision_,
      .brushRegistry = brushRegistry_,
      .clientData = clientData_,
  };
}

void TilesetGridWidget::activateBrush(const Brushes::IBrush *brush) {
  if (!brush) {
    return;
  }
  selectedBrush_ = brush;
  syncedActiveBrush_ = brush;
  if (modeCoordinator_) {
    modeCoordinator_->activateBrush(brush,
                                    Core::BrushActivationReason::UserPick);
  }
}

void TilesetGridWidget::jumpToEntry(const PaletteDisplayEntry &entry) {
  if (!entry.brush) {
    return;
  }
  activateBrush(entry.brush);
  if (onJumpToBrush_) {
    onJumpToBrush_(entry.sourcePalette, entry.sourceTileset, entry.brush);
  } else if (onBrushDoubleClicked_) {
    onBrushDoubleClicked_(entry.sourceTileset, entry.brush->getName());
  }
}

void TilesetGridWidget::syncActiveBrushSelection() {
  if (!brushController_) {
    return;
  }
  const auto *activeBrush = brushController_->getCurrentBrush();
  if (activeBrush == syncedActiveBrush_) {
    return;
  }
  syncedActiveBrush_ = activeBrush;
  if (!activeBrush) {
    selectedBrush_ = nullptr;
    selectedIndices_.clear();
    return;
  }

  selectedBrush_ = activeBrush;
  selectBrush(activeBrush, false, false);

  if (hasActiveFilter() && !isGlobalFilterActive() && currentTileset_ &&
      brushRegistry_) {
    const Core::BrushId activeBrushId = brushRegistry_->getBrushId(activeBrush);
    if (activeBrushId != Core::InvalidBrushId &&
        currentTileset_->containsBrushId(activeBrushId)) {
      const auto meta =
          resolveBrushDisplayMeta(activeBrush, brushRegistry_, clientData_);
      if (!matchesPaletteFilter(meta, filterBuffer_.data())) {
        clearFilter();
      }
    }
  }
}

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

void TilesetGridWidget::applyInteraction(
    const TilesetGridInteraction &interaction) {
  if (interaction.reorderMove.has_value() && currentTileset_) {
    currentTileset_->moveEntry(interaction.reorderMove->sourceIndex,
                               interaction.reorderMove->targetIndex);
    ++tilesetRevision_;
    model_.markDirty();
    if (onTilesetModified_) {
      onTilesetModified_(*currentTileset_);
    }
  }

  if (interaction.doubleClickedEntry && interaction.doubleClickedEntry->brush) {
    jumpToEntry(*interaction.doubleClickedEntry);
    return;
  }

  if (!interaction.clickedEntry || !interaction.clickedEntry->brush) {
    return;
  }

  const int flatIndex = interaction.clickedFlatIndex;
  if (interaction.ctrlHeld) {
    if (interaction.clickedWasSelected) {
      selectedIndices_.erase(flatIndex);
    } else {
      selectedIndices_.insert(flatIndex);
    }
  } else if (interaction.shiftHeld && lastClickedIndex_ >= 0) {
    const int lo = std::min(lastClickedIndex_, flatIndex);
    const int hi = std::max(lastClickedIndex_, flatIndex);
    for (int k = lo; k <= hi; ++k) {
      selectedIndices_.insert(k);
    }
  } else {
    selectedIndices_.clear();
    selectedIndices_.insert(flatIndex);
    activateBrush(interaction.clickedEntry->brush);
  }
  lastClickedIndex_ = flatIndex;
}

void TilesetGridWidget::renderBrushGrid() {
  const bool globalSearch = isGlobalFilterActive();
  if (!globalSearch && !currentTileset_) {
    cellRenderer_.resetHoverAndTooltip();
    ImGui::TextDisabled(ICON_FA_TRIANGLE_EXCLAMATION " Tileset not found");
    return;
  }

  syncActiveBrushSelection();

  if (model_.sync(buildModelInputs())) {
    cellRenderer_.onListRebuilt();
  }
  resolvePendingSelection();

  const Services::AppSettings &settings = effectiveSettings();
  const TilesetGridRenderContext renderCtx{
      .model = &model_,
      .currentTileset = currentTileset_,
      .brushRegistry = brushRegistry_,
      .clientData = clientData_,
      .technicalItems = technicalItems_,
      .spriteManager = spriteManager_,
      .brushController = brushController_,
      .settings = &settings,
      .selectedBrush = selectedBrush_,
      .selectedIndices = &selectedIndices_,
      .allowDragDrop = !readOnly_ && model_.canDragReorder(),
  };
  const TilesetGridInteraction interaction = cellRenderer_.render(renderCtx);
  applyInteraction(interaction);
}

void TilesetGridWidget::render() {
  if (tilesetName_.empty() && !isGlobalFilterActive()) {
    ImGui::TextDisabled(ICON_FA_BOX_OPEN " No tileset selected");
    return;
  }

  renderControlsOnly(true);
  ImGui::Separator();
  renderGridOnly();
}

void TilesetGridWidget::renderControlsOnly(bool /*vertical*/) {
  (void)renderControlsWithOptions(PaletteToolbarOptions{}, "PaletteToolbar");
}

PaletteToolbarResult TilesetGridWidget::renderControlsWithOptions(
    const PaletteToolbarOptions &options, const char *idScope) {
  Services::AppSettings &settings = effectiveSettings();
  const PaletteToolbarResult res = toolbar_.render(
      settings, filterBuffer_.data(), filterBuffer_.size(), idScope, options);

  if (res.filterChanged || res.filterCleared) {
    cellRenderer_.resetTooltip();
    model_.markDirty();
  }
  if (res.settingsChanged) {
    cellRenderer_.resetTooltip();
    model_.markDirty();
    if (onSettingsChanged_) {
      onSettingsChanged_();
    }
  }
  if (res.submitFirstMatch) {
    model_.sync(buildModelInputs());
    if (const PaletteDisplayEntry *first = model_.firstEntry()) {
      jumpToEntry(*first);
    }
  }
  return res;
}

void TilesetGridWidget::renderGridOnly() {
  if (tilesetName_.empty() && !isGlobalFilterActive()) {
    cellRenderer_.resetHoverAndTooltip();
    ImGui::TextDisabled(ICON_FA_BOX_OPEN " No tileset selected");
    return;
  }

  renderBrushGrid();
}

} // namespace MapEditor::UI
