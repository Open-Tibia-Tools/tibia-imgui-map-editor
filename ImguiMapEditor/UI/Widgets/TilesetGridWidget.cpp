#include "UI/Widgets/TilesetGridWidget.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Core/ICanvasModeService.h"
#include "Core/UiAnimationMode.h"
#include "Domain/Tileset/Tileset.h"
#include "Domain/Tileset/TilesetEntry.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI {

TilesetGridWidget::TilesetGridWidget() = default;

TilesetGridWidget::~TilesetGridWidget() = default;

void TilesetGridWidget::initialize(
    Services::ClientDataService *clientData,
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
  tooltipCard_.reset();
  model_.invalidateDecayCache();
}

void TilesetGridWidget::bindStandaloneContext(
    Services::ClientDataService *clientData,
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
    tooltipCard_.reset();
    model_.markDirty();
  }
}

void TilesetGridWidget::setBrushRegistry(
    const Brushes::BrushRegistry *brushRegistry) {
  if (brushRegistry_ != brushRegistry) {
    brushRegistry_ = brushRegistry;
    tooltipCard_.reset();
    model_.markDirty();
  }
}

void TilesetGridWidget::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *technicalItems) {
  if (technicalItems_ != technicalItems) {
    technicalItems_ = technicalItems;
    tooltipCard_.reset();
  }
}

void TilesetGridWidget::setCurrentPaletteName(std::string paletteName) {
  if (currentPaletteName_ != paletteName) {
    currentPaletteName_ = std::move(paletteName);
    tooltipCard_.reset();
    model_.markDirty();
  }
}

void TilesetGridWidget::setCrossPaletteBrushes(
    std::span<const PaletteCrossBrushEntry> brushes, uint64_t version) {
  crossPaletteBrushes_ = brushes;
  crossPaletteVersion_ = version;
  tooltipCard_.reset();
  model_.markDirty();
}

void TilesetGridWidget::setTileset(Domain::Tileset::Tileset *tileset) {
  if (currentTileset_ != tileset) {
    currentTileset_ = tileset;
    tilesetName_ = tileset ? tileset->getName() : std::string{};
    selectedIndices_.clear();
    lastClickedIndex_ = -1;
    tooltipCard_.reset();
    lastHoveredBrush_ = nullptr;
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
  scrollToBrush_ = nullptr;
  pulseBrush_ = nullptr;
  syncedActiveBrush_ = nullptr;
  lastHoveredBrush_ = nullptr;
  selectedIndices_.clear();
  lastClickedIndex_ = -1;
  tooltipCard_.reset();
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

float TilesetGridWidget::getIconSize() const {
  return effectiveSettings().paletteIconSize;
}

bool TilesetGridWidget::hasActiveFilter() const noexcept {
  return !MapEditor::Utils::trimAsciiWhitespace(filterBuffer_).empty();
}

bool TilesetGridWidget::isGlobalFilterActive() const noexcept {
  const bool filterAll =
      localFilterAll_ ? *localFilterAll_ : effectiveSettings().paletteFilterAll;
  return filterAll && hasActiveFilter() && !crossPaletteBrushes_.empty();
}

void TilesetGridWidget::clearFilter() {
  if (filterBuffer_[0] != '\0') {
    filterBuffer_[0] = '\0';
    tooltipCard_.reset();
    model_.markDirty();
  }
}

void TilesetGridWidget::selectBrush(const std::string &brushName, bool scrollTo,
                                    bool pulse) {
  pendingSelectBrushName_ = brushName;
  pendingSelectBrush_ = nullptr;
  if (scrollTo) {
    scrollToBrushName_ = brushName;
    scrollToBrush_ = nullptr;
  }
  if (pulse) {
    pulseBrushName_ = brushName;
    pulseBrush_ = nullptr;
    pulseStartTime_ = -1.0f;
  }
}

void TilesetGridWidget::selectBrush(const Brushes::IBrush *brush, bool scrollTo,
                                    bool pulse) {
  pendingSelectBrush_ = brush;
  pendingSelectBrushName_ = brush ? brush->getName() : std::string{};
  if (scrollTo) {
    scrollToBrush_ = brush;
    scrollToBrushName_ = brush ? brush->getName() : std::string{};
  }
  if (pulse) {
    pulseBrush_ = brush;
    pulseBrushName_ = brush ? brush->getName() : std::string{};
    pulseStartTime_ = -1.0f;
  }
}

PaletteGridInputs TilesetGridWidget::buildModelInputs() const noexcept {
  const auto &settings = effectiveSettings();
  const std::string_view filterView(filterBuffer_);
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

Utils::ResolvedBrushPreview
TilesetGridWidget::getBrushPreview(const Brushes::IBrush *brush,
                                   bool isHovered) const {
  bool animate = false;
  switch (effectiveSettings().uiAnimationMode) {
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
  return Utils::ResolveBrushPreview(brush, clientData_, spriteManager_, animate,
                                    animate ? uiAnimElapsedMs_ : 0);
}

std::pair<bool, float>
TilesetGridWidget::computePulseState(const Brushes::IBrush *brush) {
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
  if (onBrushSelected_) {
    const auto *rawBrush = dynamic_cast<const Brushes::RawBrush *>(brush);
    onBrushSelected_(rawBrush ? rawBrush->getItemId() : 0u, brush->getName());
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

  if (hasActiveFilter() && !isGlobalFilterActive() && currentTileset_) {
    bool inCurrentTileset = false;
    for (const auto &entry : currentTileset_->getEntries()) {
      if (Domain::Tileset::isBrush(entry) &&
          Domain::Tileset::getBrush(entry) == activeBrush) {
        inCurrentTileset = true;
        break;
      }
    }
    if (inCurrentTileset) {
      const auto meta =
          resolveBrushDisplayMeta(activeBrush, brushRegistry_, clientData_);
      if (!matchesPaletteFilter(meta, filterBuffer_)) {
        clearFilter();
      }
    }
  }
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
  const PaletteToolbarResult res =
      toolbar_.render(settings, filterBuffer_, sizeof(filterBuffer_), idScope,
                      options);

  if (res.filterChanged || res.filterCleared) {
    tooltipCard_.reset();
    model_.markDirty();
  }
  if (res.settingsChanged) {
    tooltipCard_.reset();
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
    tooltipCard_.reset();
    lastHoveredBrush_ = nullptr;
    ImGui::TextDisabled(ICON_FA_BOX_OPEN " No tileset selected");
    return;
  }

  renderBrushGrid();
}

} // namespace MapEditor::UI
