#include "UI/Windows/PaletteWindow.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Core/ICanvasModeService.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetEntry.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "IO/TilesetXmlWriter.h"
#include "UI/Windows/Palettes/HardcodedPaletteFactory.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <format>
#include <spdlog/spdlog.h>

namespace MapEditor::UI {

PaletteWindow::PaletteWindow(uint32_t instanceId,
                             const std::string &initialPalette)
    : instanceId_(instanceId), initialSelection_(initialPalette) {
  hardcodedPalettes_ = createHardcodedPalettes();
  if (initialSelection_.starts_with(kHardcodedPalettePrefix)) {
    activeHardcodedId_ =
        initialSelection_.substr(kHardcodedPalettePrefix.size());
  } else if (!initialSelection_.empty()) {
    activeDynamicName_ = initialSelection_;
    gridWidget_.setCurrentPaletteName(activeDynamicName_);
  }
}

PaletteWindow::~PaletteWindow() = default;

void PaletteWindow::initialize(
    Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager,
    Brushes::BrushController *brushController,
    Domain::Tileset::TilesetRegistry &tilesetRegistry,
    Domain::Palette::PaletteRegistry &paletteRegistry,
    Services::AppSettings *appSettings,
    Brushes::BrushRegistry *brushRegistry) {
  clientData_ = clientData;
  spriteManager_ = spriteManager;
  brushController_ = brushController;
  if (appSettings) appSettings_ = appSettings;
  if (brushRegistry) brushRegistry_ = brushRegistry;
  tilesetRegistry_ = &tilesetRegistry;
  paletteRegistry_ = &paletteRegistry;

  hardcodedCtx_.clientData = clientData_;
  hardcodedCtx_.spriteManager = spriteManager_;
  hardcodedCtx_.brushController = brushController_;
  hardcodedCtx_.modeCoordinator = modeCoordinator_;
  hardcodedCtx_.brushRegistry = brushRegistry_;
  hardcodedCtx_.appSettings = appSettings_;
  hardcodedCtx_.technicalItems = technicalItems_;

  gridWidget_.setModeCoordinator(modeCoordinator_);
  gridWidget_.setTechnicalItemRegistry(technicalItems_);
  gridWidget_.initialize(clientData_, spriteManager_, brushController_,
                         *tilesetRegistry_, appSettings_, brushRegistry_);

  gridWidget_.setOnBrushDoubleClicked(
      [this](const std::string &tilesetName, const std::string &brushName) {
        handleJumpToTileset(tilesetName, brushName);
      });

  auto *tilesetReg = tilesetRegistry_;
  gridWidget_.setOnTilesetModified(
      [this, tilesetReg](const Domain::Tileset::Tileset &tileset) {
        if (!tilesetReg) return;
        auto *resolved =
            tilesetReg->getTilesetBySourceFile(tileset.getSourceFile());
        if (!resolved || resolved->getSourceFile().empty()) return;
        if (IO::TilesetXmlWriter::write(resolved->getSourceFile(), *resolved,
                                        brushRegistry_)) {
          resolved->clearDirty();
        } else {
          spdlog::error("[PaletteWindow] Failed to save tileset '{}'",
                        resolved->getName());
        }
      });

  initialized_ = true;
  sessionUnbound_ = false;
  ensureValidSelection();
}

void PaletteWindow::setBrushRegistry(Brushes::BrushRegistry *brushRegistry) {
  brushRegistry_ = brushRegistry;
  hardcodedCtx_.brushRegistry = sessionUnbound_ ? nullptr : brushRegistry;
  gridWidget_.setBrushRegistry(brushRegistry);
}

void PaletteWindow::setModeCoordinator(
    Core::ICanvasModeService *modeCoordinator) {
  modeCoordinator_ = modeCoordinator;
  hardcodedCtx_.modeCoordinator = modeCoordinator;
  gridWidget_.setModeCoordinator(modeCoordinator);
}

void PaletteWindow::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *techItems) {
  technicalItems_ = techItems;
  hardcodedCtx_.technicalItems = techItems;
  gridWidget_.setTechnicalItemRegistry(techItems);
}

void PaletteWindow::setHardcodedContext(const HardcodedPaletteContext &ctx) {
  hardcodedCtx_ = ctx;
  if (!hardcodedCtx_.clientData) hardcodedCtx_.clientData = clientData_;
  if (!hardcodedCtx_.spriteManager) hardcodedCtx_.spriteManager = spriteManager_;
  if (!hardcodedCtx_.brushController) hardcodedCtx_.brushController = brushController_;
  if (!hardcodedCtx_.modeCoordinator) hardcodedCtx_.modeCoordinator = modeCoordinator_;
  else {
    modeCoordinator_ = hardcodedCtx_.modeCoordinator;
    gridWidget_.setModeCoordinator(modeCoordinator_);
  }
  if (!hardcodedCtx_.brushRegistry && !sessionUnbound_) {
    hardcodedCtx_.brushRegistry = brushRegistry_;
  }
  if (!hardcodedCtx_.appSettings) hardcodedCtx_.appSettings = appSettings_;
  if (!hardcodedCtx_.technicalItems) hardcodedCtx_.technicalItems = technicalItems_;
  ensureValidSelection();
}

void PaletteWindow::setOnSettingsChanged(std::function<void()> callback) {
  hardcodedCtx_.onSettingsChanged = callback;
  gridWidget_.setOnSettingsChanged(std::move(callback));
}

void PaletteWindow::setOnJumpToBrush(BrushJumpCallback callback) {
  gridWidget_.setOnJumpToBrush(std::move(callback));
}

void PaletteWindow::setCrossPaletteBrushes(
    std::span<const PaletteCrossBrushEntry> brushes, uint64_t version) {
  gridWidget_.setCrossPaletteBrushes(brushes, version);
}

void PaletteWindow::clearSessionPointers() {
  sessionUnbound_ = true;
  clientData_ = nullptr;
  spriteManager_ = nullptr;
  palette_ = nullptr;
  hardcodedCtx_.map = nullptr;
  hardcodedCtx_.history = nullptr;
  hardcodedCtx_.clientData = nullptr;
  hardcodedCtx_.spriteManager = nullptr;
  hardcodedCtx_.brushRegistry = nullptr;
  for (auto &hp : hardcodedPalettes_) {
    hp->onSessionUnbound();
  }
  tilesetNames_.clear();
  selectedTilesetIndex_ = 0;
  syncedActiveBrush_ = nullptr;
  gridWidget_.setCrossPaletteBrushes({}, 0);
  gridWidget_.setTileset(nullptr);
  gridWidget_.clearSessionPointers();
}

bool PaletteWindow::selectDynamicPalette(const std::string &paletteName) {
  if (!paletteRegistry_) {
    activeDynamicName_ = paletteName;
    activeHardcodedId_.clear();
    return false;
  }
  auto *pal = paletteRegistry_->getPalette(paletteName);
  if (!pal) {
    return false;
  }
  activeHardcodedId_.clear();
  activeDynamicName_ = paletteName;
  palette_ = pal;
  gridWidget_.setCurrentPaletteName(paletteName);
  refreshTilesetList();
  return true;
}

bool PaletteWindow::selectHardcodedPalette(std::string_view hardcodedId) {
  auto *hp = findHardcoded(hardcodedId);
  if (!hp || !hp->isAvailable(hardcodedCtx_)) {
    return false;
  }
  activeDynamicName_.clear();
  palette_ = nullptr;
  activeHardcodedId_ = std::string(hardcodedId);
  hp->onActivated(hardcodedCtx_);
  return true;
}

bool PaletteWindow::selectPaletteByIdOrName(std::string_view nameOrId) {
  if (nameOrId.starts_with(kHardcodedPalettePrefix)) {
    return selectHardcodedPalette(
        nameOrId.substr(kHardcodedPalettePrefix.size()));
  }
  if (findHardcoded(nameOrId) != nullptr &&
      (!paletteRegistry_ || !paletteRegistry_->getPalette(std::string(nameOrId)))) {
    return selectHardcodedPalette(nameOrId);
  }
  return selectDynamicPalette(std::string(nameOrId));
}

std::string PaletteWindow::getActivePaletteId() const {
  if (!activeHardcodedId_.empty()) {
    return std::string(kHardcodedPalettePrefix) + activeHardcodedId_;
  }
  return activeDynamicName_;
}

bool PaletteWindow::isShowingPalette(std::string_view nameOrId) const {
  if (nameOrId.starts_with(kHardcodedPalettePrefix)) {
    return activeHardcodedId_ ==
           nameOrId.substr(kHardcodedPalettePrefix.size());
  }
  if (!activeHardcodedId_.empty()) {
    return activeHardcodedId_ == nameOrId;
  }
  return activeDynamicName_ == nameOrId;
}

bool PaletteWindow::consumeWasFocused() noexcept {
  const bool was = wasFocusedThisFrame_;
  wasFocusedThisFrame_ = false;
  return was;
}

IHardcodedPalette *PaletteWindow::findHardcoded(std::string_view id) const {
  for (const auto &hp : hardcodedPalettes_) {
    if (hp->id() == id) {
      return hp.get();
    }
  }
  return nullptr;
}

void PaletteWindow::ensureValidSelection() {
  if (!activeHardcodedId_.empty()) {
    if (auto *hp = findHardcoded(activeHardcodedId_);
        hp && hp->isAvailable(hardcodedCtx_)) {
      return;
    }
    activeHardcodedId_.clear();
  }
  if (!paletteRegistry_) {
    if (!activeDynamicName_.empty()) {
      return;
    }
    selectHardcodedPalette("all_items");
    return;
  }
  if (!activeDynamicName_.empty()) {
    if (auto *pal = paletteRegistry_->getPalette(activeDynamicName_)) {
      palette_ = pal;
      gridWidget_.setCurrentPaletteName(activeDynamicName_);
      refreshTilesetList();
      return;
    }
  }
  const auto &names = paletteRegistry_->getPaletteNames();
  if (!names.empty()) {
    selectDynamicPalette(names.front());
    return;
  }
  selectHardcodedPalette("all_items");
}

void PaletteWindow::refreshDynamicTilesetList() {
  if (!activeHardcodedId_.empty() || activeDynamicName_.empty() ||
      !paletteRegistry_) {
    return;
  }
  palette_ = paletteRegistry_->getPalette(activeDynamicName_);
  if (!palette_) {
    tilesetNames_.clear();
    selectedTilesetIndex_ = 0;
    gridWidget_.setTileset(nullptr);
    gridWidget_.bumpTilesetRevision();
    return;
  }

  std::string prevSelectedName;
  if (selectedTilesetIndex_ >= 0 &&
      static_cast<size_t>(selectedTilesetIndex_) < tilesetNames_.size()) {
    prevSelectedName = tilesetNames_[static_cast<size_t>(selectedTilesetIndex_)];
  }

  tilesetNames_ = palette_->getTilesetNames();
  if (tilesetNames_.empty()) {
    selectedTilesetIndex_ = 0;
    gridWidget_.setTileset(nullptr);
    gridWidget_.bumpTilesetRevision();
    return;
  }

  size_t nextIdx = std::min(
      static_cast<size_t>(std::max(0, selectedTilesetIndex_)),
      tilesetNames_.size() - 1);
  if (!prevSelectedName.empty()) {
    for (size_t i = 0; i < tilesetNames_.size(); ++i) {
      if (tilesetNames_[i] == prevSelectedName) {
        nextIdx = i;
        break;
      }
    }
  }
  selectTileset(nextIdx);
  gridWidget_.bumpTilesetRevision();
}

void PaletteWindow::refreshTilesetList() {
  tilesetNames_.clear();
  if (!palette_) {
    gridWidget_.setTileset(nullptr);
    return;
  }
  tilesetNames_ = palette_->getTilesetNames();
  if (!tilesetNames_.empty()) {
    const size_t idx = std::min(
        static_cast<size_t>(std::max(0, selectedTilesetIndex_)),
        tilesetNames_.size() - 1);
    selectTileset(idx);
  } else {
    selectedTilesetIndex_ = 0;
    gridWidget_.setTileset(nullptr);
  }
}

void PaletteWindow::selectTileset(size_t index) {
  if (index >= tilesetNames_.size()) return;
  selectedTilesetIndex_ = static_cast<int>(index);
  gridWidget_.setTileset(getTilesetAt(index));
}

void PaletteWindow::handleJumpToTileset(const std::string &tilesetName,
                                         const std::string &brushName) {
  gridWidget_.clearFilter();
  for (size_t i = 0; i < tilesetNames_.size(); ++i) {
    if (tilesetNames_[i] == tilesetName) {
      selectTileset(i);
      break;
    }
  }
  gridWidget_.selectBrush(brushName, true, true);
  focusRequested_ = true;
}

void PaletteWindow::jumpToBrush(const std::string &tilesetName,
                                const Brushes::IBrush *brush) {
  auto activateIfNeeded = [this](const Brushes::IBrush *target) {
    if (!target || !modeCoordinator_) {
      return;
    }
    const bool needsActivation =
        !brushController_ ||
        brushController_->getCurrentBrush() != target ||
        modeCoordinator_->isMagicWandToggled();
    if (needsActivation) {
      modeCoordinator_->activateBrush(target,
                                      Core::BrushActivationReason::UserPick);
    }
  };

  if (!activeHardcodedId_.empty()) {
    if (auto *hp = findHardcoded(activeHardcodedId_);
        hp && brush && hp->jumpToBrush(hardcodedCtx_, brush)) {
      syncedActiveBrush_ = brush;
      activateIfNeeded(brush);
      focusRequested_ = true;
    }
    return;
  }

  gridWidget_.clearFilter();
  bool switched = false;
  if (!tilesetName.empty()) {
    for (size_t i = 0; i < tilesetNames_.size(); ++i) {
      if (tilesetNames_[i] == tilesetName) {
        selectTileset(i);
        switched = true;
        break;
      }
    }
  }
  if (!switched && brush) {
    if (const auto index = findTilesetIndexForBrush(brush)) {
      selectTileset(*index);
    }
  }
  if (brush) {
    syncedActiveBrush_ = brush;
    activateIfNeeded(brush);
    gridWidget_.selectBrush(brush, true, true);
  }
  focusRequested_ = true;
}

Domain::Tileset::Tileset *PaletteWindow::getTilesetAt(size_t index) const {
  return palette_ ? palette_->getTilesetAt(index) : nullptr;
}

std::string PaletteWindow::getTilesetDisplayLabel(size_t index) const {
  if (index >= tilesetNames_.size()) return {};
  const auto &name = tilesetNames_[index];
  if (std::count(tilesetNames_.begin(), tilesetNames_.end(), name) <= 1) {
    return std::format("{}##tileset_{}", name, index);
  }
  const auto *ts = getTilesetAt(index);
  const auto stem = (ts && !ts->getSourceFile().empty())
                        ? MapEditor::Utils::fromUtf8Path(
                              ts->getSourceFile().stem())
                        : std::format("{}", index);
  return std::format("{} [{}]##tileset_{}", name, stem, index);
}

std::optional<size_t>
PaletteWindow::findTilesetIndexForBrush(const Brushes::IBrush *brush) const {
  if (!brush || !palette_ || !brushRegistry_) return std::nullopt;
  const Core::BrushId brushId = brushRegistry_->getBrushId(brush);
  if (brushId == Core::InvalidBrushId) return std::nullopt;
  const auto &tilesets = palette_->getTilesets();
  for (size_t i = 0; i < tilesets.size(); ++i) {
    const auto *ts = tilesets[i];
    if (ts && ts->containsBrushId(brushId)) {
      return i;
    }
  }
  return std::nullopt;
}

void PaletteWindow::syncActiveBrushSelection() {
  if (!brushController_) return;
  const auto *activeBrush = brushController_->getCurrentBrush();
  if (activeBrush == syncedActiveBrush_) return;
  syncedActiveBrush_ = activeBrush;
  if (!activeBrush || gridWidget_.isGlobalFilterActive()) return;
  if (const auto idx = findTilesetIndexForBrush(activeBrush)) {
    selectTileset(*idx);
  }
  gridWidget_.selectBrush(activeBrush, false, false);
}

} // namespace MapEditor::UI
