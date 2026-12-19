#include "UI/Windows/PaletteWindowManager.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetEntry.h"
#include "Services/AppSettings.h"
#include "UI/Windows/PaletteWindow.h"

#include <spdlog/spdlog.h>

namespace MapEditor::UI {

PaletteWindowManager::PaletteWindowManager() = default;
PaletteWindowManager::~PaletteWindowManager() = default;

void PaletteWindowManager::initialize(
    Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager,
    Brushes::BrushController *brushController,
    Domain::Tileset::TilesetRegistry &tilesetRegistry,
    Domain::Palette::PaletteRegistry &paletteRegistry,
    Services::AppSettings *appSettings,
    const Brushes::BrushRegistry *brushRegistry) {
  clientData_ = clientData;
  spriteManager_ = spriteManager;
  brushController_ = brushController;
  tilesetRegistry_ = &tilesetRegistry;
  paletteRegistry_ = &paletteRegistry;
  if (appSettings) {
    appSettings_ = appSettings;
  }
  if (brushRegistry) {
    brushRegistry_ = brushRegistry;
  }

  rebuildCrossPaletteIndex();

  for (auto &[name, window] : paletteWindows_) {
    configureWindow(*window);
    window->initialize(clientData_, spriteManager_, brushController_,
                       *tilesetRegistry_, *paletteRegistry_, appSettings_,
                       brushRegistry_);
  }
}

void PaletteWindowManager::setAppSettings(
    Services::AppSettings *appSettings,
    std::function<void()> onSettingsChanged) {
  appSettings_ = appSettings;
  if (onSettingsChanged) {
    onSettingsChanged_ = std::move(onSettingsChanged);
  }
  for (auto &[name, window] : paletteWindows_) {
    window->setOnSettingsChanged(onSettingsChanged_);
  }
}

void PaletteWindowManager::setBrushRegistry(
    const Brushes::BrushRegistry *brushRegistry) {
  brushRegistry_ = brushRegistry;
  for (auto &[name, window] : paletteWindows_) {
    window->setBrushRegistry(brushRegistry_);
  }
}

void PaletteWindowManager::persistSettings() const {
  if (onSettingsChanged_) {
    onSettingsChanged_();
  }
}

void PaletteWindowManager::unbindSession() {
  clientData_ = nullptr;
  spriteManager_ = nullptr;
  pendingJump_.reset();
  crossPaletteBrushes_.clear();
  ++crossPaletteVersion_;
  for (auto &[name, window] : paletteWindows_) {
    window->setCrossPaletteBrushes({}, crossPaletteVersion_);
    window->clearSessionPointers();
  }
}

void PaletteWindowManager::rebuildCrossPaletteIndex() {
  crossPaletteBrushes_.clear();
  if (!paletteRegistry_) {
    ++crossPaletteVersion_;
    return;
  }

  for (const auto *palette : paletteRegistry_->getAllPalettes()) {
    if (!palette) {
      continue;
    }
    const std::string &paletteName = palette->getName();
    for (const auto *tileset : palette->getTilesets()) {
      if (!tileset) {
        continue;
      }
      const std::string &tilesetName = tileset->getName();
      for (const auto &entry : tileset->getEntries()) {
        if (!Domain::Tileset::isBrush(entry)) {
          continue;
        }
        if (auto *brush = Domain::Tileset::getBrush(entry)) {
          crossPaletteBrushes_.push_back(PaletteCrossBrushEntry{
              .brush = brush,
              .paletteName = paletteName,
              .tilesetName = tilesetName,
          });
        }
      }
    }
  }
  ++crossPaletteVersion_;
}

void PaletteWindowManager::configureWindow(PaletteWindow &window) {
  window.setBrushRegistry(brushRegistry_);
  window.setOnSettingsChanged(onSettingsChanged_);
  window.setCrossPaletteBrushes(crossPaletteBrushes_, crossPaletteVersion_);
  window.setOnJumpToBrush([this](const std::string &paletteName,
                                 const std::string &tilesetName,
                                 const Brushes::IBrush *brush) {
    jumpToBrush(paletteName, tilesetName, brush);
  });
}

void PaletteWindowManager::createPaletteWindow(const std::string &paletteName) {
  auto window = std::make_unique<PaletteWindow>(paletteName);
  configureWindow(*window);

  if (clientData_ && spriteManager_ && brushController_ && tilesetRegistry_ &&
      paletteRegistry_) {
    window->initialize(clientData_, spriteManager_, brushController_,
                       *tilesetRegistry_, *paletteRegistry_, appSettings_,
                       brushRegistry_);
  }

  paletteWindows_[paletteName] = std::move(window);
  spdlog::debug("[PaletteWindowManager] Created window for palette: {}",
                paletteName);
}

void PaletteWindowManager::openPaletteWindow(const std::string &paletteName) {
  auto it = paletteWindows_.find(paletteName);
  if (it == paletteWindows_.end()) {
    createPaletteWindow(paletteName);
    it = paletteWindows_.find(paletteName);
  }

  if (it != paletteWindows_.end()) {
    it->second->setVisible(true);
  }
}

void PaletteWindowManager::togglePaletteWindow(const std::string &paletteName) {
  auto it = paletteWindows_.find(paletteName);
  if (it == paletteWindows_.end()) {
    createPaletteWindow(paletteName);
    it = paletteWindows_.find(paletteName);
    if (it != paletteWindows_.end()) {
      it->second->setVisible(true);
    }
  } else {
    it->second->toggleVisible();
  }
}

bool PaletteWindowManager::isPaletteWindowVisible(
    const std::string &paletteName) const {
  const auto it = paletteWindows_.find(paletteName);
  return it != paletteWindows_.end() && it->second->isVisible();
}

void PaletteWindowManager::jumpToBrush(const std::string &paletteName,
                                       const std::string &tilesetName,
                                       const Brushes::IBrush *brush) {
  if (renderingWindows_) {
    pendingJump_ = PendingJump{
        .paletteName = paletteName,
        .tilesetName = tilesetName,
        .brush = brush,
    };
    return;
  }
  executeJumpToBrush(paletteName, tilesetName, brush);
}

void PaletteWindowManager::executeJumpToBrush(const std::string &paletteName,
                                              const std::string &tilesetName,
                                              const Brushes::IBrush *brush) {
  std::string targetPalette = paletteName;
  std::string targetTileset = tilesetName;

  if (targetPalette.empty() && brush != nullptr) {
    for (const auto &entry : crossPaletteBrushes_) {
      if (entry.brush == brush) {
        targetPalette = entry.paletteName;
        if (targetTileset.empty()) {
          targetTileset = entry.tilesetName;
        }
        break;
      }
    }
  }
  if (targetPalette.empty()) {
    return;
  }

  openPaletteWindow(targetPalette);
  if (const auto it = paletteWindows_.find(targetPalette);
      it != paletteWindows_.end()) {
    it->second->jumpToBrush(targetTileset, brush);
  }
}

void PaletteWindowManager::renderAllWindows() {
  renderingWindows_ = true;
  for (auto &[name, window] : paletteWindows_) {
    window->render();
  }
  renderingWindows_ = false;

  if (pendingJump_.has_value()) {
    const PendingJump jump = std::move(*pendingJump_);
    pendingJump_.reset();
    executeJumpToBrush(jump.paletteName, jump.tilesetName, jump.brush);
  }
}

void PaletteWindowManager::saveState() {
  if (!appSettings_) {
    return;
  }

  std::string openPalettes;
  for (const auto &[name, window] : paletteWindows_) {
    if (window->isVisible()) {
      if (!openPalettes.empty()) {
        openPalettes += ",";
      }
      openPalettes += name;
    }
  }

  appSettings_->openPaletteNames = openPalettes;
  spdlog::debug("[PaletteWindowManager] Saved state: {}", openPalettes);
}

void PaletteWindowManager::restoreState() {
  if (!appSettings_) {
    return;
  }

  const std::string &openPalettes = appSettings_->openPaletteNames;
  if (openPalettes.empty()) {
    return;
  }

  spdlog::debug("[PaletteWindowManager] Restoring state: {}", openPalettes);

  size_t pos = 0;
  size_t prevPos = 0;
  while ((pos = openPalettes.find(',', prevPos)) != std::string::npos) {
    const std::string name = openPalettes.substr(prevPos, pos - prevPos);
    if (!name.empty()) {
      openPaletteWindow(name);
    }
    prevPos = pos + 1;
  }
  if (prevPos < openPalettes.size()) {
    const std::string name = openPalettes.substr(prevPos);
    if (!name.empty()) {
      openPaletteWindow(name);
    }
  }
}

} // namespace MapEditor::UI
