#include "UI/Windows/PaletteWindowManager.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/Palette/Palette.h"
#include "Domain/Tileset/TilesetEntry.h"
#include "Domain/Tileset/TilesetRegistry.h"
#include "Services/AppSettings.h"
#include "UI/Helpers/AllBrushesModel.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Windows/PaletteWindow.h"
#include "UI/Windows/Palettes/HardcodedPaletteFactory.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <spdlog/spdlog.h>

namespace MapEditor::UI {

PaletteWindowManager::PaletteWindowManager() = default;
PaletteWindowManager::~PaletteWindowManager() = default;

HardcodedPaletteContext PaletteWindowManager::buildHardcodedContext() const {
  return HardcodedPaletteContext{
      .map = map_,
      .history = history_,
      .clientData = clientData_,
      .spriteManager = spriteManager_,
      .brushController = brushController_,
      .modeCoordinator = modeCoordinator_,
      .brushRegistry = sessionUnbound_ ? nullptr : brushRegistry_,
      .appSettings = appSettings_,
      .technicalItems = technicalItems_,
      .zonePanelRegistry = zonePanelRegistry_,
      .feedbackSink = feedbackSink_,
      .assignedTilesetBrushes = &assignedTilesetBrushes_,
      .assignedTilesetBrushesVersion = crossPaletteVersion_,
      .onSettingsChanged = onSettingsChanged_,
      .onNavigateToPosition = onNavigateToPosition_,
      .onActiveHouseChanged = onActiveHouseChanged_,
      .onActiveZoneChanged = onActiveZoneChanged_,
      .onMapModified = onMapModified_,
      .onInvalidateMapRender = onInvalidateMapRender_,
  };
}

void PaletteWindowManager::pushContextToWindows() {
  const auto hc = buildHardcodedContext();
  for (auto &window : windows_) {
    window->setHardcodedContext(hc);
  }
}

void PaletteWindowManager::initialize(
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
  tilesetRegistry_ = &tilesetRegistry;
  paletteRegistry_ = &paletteRegistry;
  if (appSettings) appSettings_ = appSettings;
  if (brushRegistry) brushRegistry_ = brushRegistry;
  sessionUnbound_ = false;

  rebuildCrossPaletteIndex();

  for (auto &window : windows_) {
    configureWindow(*window);
    window->initialize(clientData_, spriteManager_, brushController_,
                       *tilesetRegistry_, *paletteRegistry_, appSettings_,
                       brushRegistry_);
  }
  pushContextToWindows();
}

void PaletteWindowManager::setAppSettings(
    Services::AppSettings *appSettings,
    std::function<void()> onSettingsChanged) {
  appSettings_ = appSettings;
  if (onSettingsChanged) {
    onSettingsChanged_ = std::move(onSettingsChanged);
  }
  for (auto &window : windows_) {
    window->setOnSettingsChanged(onSettingsChanged_);
  }
  pushContextToWindows();
}

void PaletteWindowManager::setBrushRegistry(
    Brushes::BrushRegistry *brushRegistry) {
  brushRegistry_ = brushRegistry;
  for (auto &window : windows_) {
    window->setBrushRegistry(brushRegistry_);
  }
  pushContextToWindows();
}

void PaletteWindowManager::setModeCoordinator(
    Core::ICanvasModeService *modeCoordinator) {
  modeCoordinator_ = modeCoordinator;
  for (auto &window : windows_) {
    window->setModeCoordinator(modeCoordinator_);
  }
  pushContextToWindows();
}

void PaletteWindowManager::setTechnicalItemRegistry(
    const Services::TechnicalItemRegistry *techItems) {
  technicalItems_ = techItems;
  for (auto &window : windows_) {
    window->setTechnicalItemRegistry(techItems);
  }
  pushContextToWindows();
}

void PaletteWindowManager::setZonePanelRegistry(ZonePanelRegistry *zonePanels) {
  zonePanelRegistry_ = zonePanels;
  pushContextToWindows();
}

void PaletteWindowManager::setFeedbackSink(
    Core::UserFeedback::IFeedbackSink *feedbackSink) {
  feedbackSink_ = feedbackSink;
  pushContextToWindows();
}

void PaletteWindowManager::setMapSession(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history) {
  const bool mapChanged = (map_ != map);
  map_ = map;
  history_ = history;
  if (mapChanged) {
    for (auto &window : windows_) {
      window->notifyMapSessionChanged();
    }
  }
  pushContextToWindows();
}

void PaletteWindowManager::saveMapSessionState(
    Domain::MapBrushSessionState &out) const {
  for (const auto &w : windows_) {
    if (!w->isVisible()) w->saveMapSessionState(out);
  }
  for (const auto &w : windows_) {
    if (w->isVisible()) w->saveInactiveHardcodedStates(out);
  }
  const PaletteWindow *visibleMru = nullptr;
  for (const auto &w : windows_) {
    if (!w->isVisible()) continue;
    if (w->getInstanceId() == activeWindowId_) { visibleMru = w.get(); continue; }
    w->saveActiveHardcodedState(out);
  }
  if (visibleMru) visibleMru->saveActiveHardcodedState(out);
}

void PaletteWindowManager::restoreMapSessionState(
    const Domain::MapBrushSessionState &state) {
  for (auto &window : windows_) {
    window->restoreMapSessionState(state, map_);
  }
}

void PaletteWindowManager::setNavigationCallback(
    std::function<void(const Domain::Position &)> cb) {
  onNavigateToPosition_ = std::move(cb);
  pushContextToWindows();
}

void PaletteWindowManager::setActiveHouseChangedCallback(
    std::function<void(uint32_t)> cb) {
  onActiveHouseChanged_ = std::move(cb);
  pushContextToWindows();
}

void PaletteWindowManager::setActiveZoneChangedCallback(
    std::function<void(uint16_t)> cb) {
  onActiveZoneChanged_ = std::move(cb);
  pushContextToWindows();
}

void PaletteWindowManager::setMapModifiedCallback(std::function<void()> cb) {
  onMapModified_ = std::move(cb);
  pushContextToWindows();
}

void PaletteWindowManager::setInvalidateMapRenderCallback(
    std::function<void()> cb) {
  onInvalidateMapRender_ = std::move(cb);
  pushContextToWindows();
}

void PaletteWindowManager::persistSettings() const {
  if (onSettingsChanged_) {
    onSettingsChanged_();
  }
}

void PaletteWindowManager::refreshAfterCatalogMutation() {
  if (sessionUnbound_) {
    return;
  }
  rebuildCrossPaletteIndex();
  const auto hc = buildHardcodedContext();
  for (auto &window : windows_) {
    window->setCrossPaletteBrushes(crossPaletteBrushes_, crossPaletteVersion_);
    window->setHardcodedContext(hc);
    window->refreshDynamicTilesetList();
  }
}

void PaletteWindowManager::unbindSession() {
  map_ = nullptr;
  history_ = nullptr;
  clientData_ = nullptr;
  spriteManager_ = nullptr;
  pendingJump_.reset();
  sessionUnbound_ = true;
  crossPaletteBrushes_.clear();
  assignedTilesetBrushes_.clear();
  ++crossPaletteVersion_;
  pushContextToWindows();
  for (auto &window : windows_) {
    window->setCrossPaletteBrushes({}, crossPaletteVersion_);
    window->clearSessionPointers();
  }
}

void PaletteWindowManager::rebuildCrossPaletteIndex() {
  crossPaletteBrushes_.clear();
  assignedTilesetBrushes_.clear();

  if (paletteRegistry_ && brushRegistry_) {
    for (const auto *palette : paletteRegistry_->getAllPalettes()) {
      if (!palette) continue;
      const std::string &paletteName = palette->getName();
      for (const auto *tileset : palette->getTilesets()) {
        if (!tileset) continue;
        const std::string &tilesetName = tileset->getName();
        for (const auto &entry : tileset->getEntries()) {
          if (!Domain::Tileset::isBrush(entry)) continue;
          if (auto *brush = brushRegistry_->getBrushById(
                  Domain::Tileset::getBrushId(entry))) {
            assignedTilesetBrushes_.insert(brush);
            crossPaletteBrushes_.push_back(PaletteCrossBrushEntry{
                .brush = brush,
                .paletteName = paletteName,
                .tilesetName = tilesetName,
            });
          }
        }
      }
    }
  }

  if (tilesetRegistry_ && brushRegistry_) {
    for (const auto &tileset : tilesetRegistry_->getAllTilesets()) {
      if (!tileset) continue;
      for (const auto &entry : tileset->getEntries()) {
        if (!Domain::Tileset::isBrush(entry)) continue;
        if (const auto *brush = brushRegistry_->getBrushById(
                Domain::Tileset::getBrushId(entry))) {
          assignedTilesetBrushes_.insert(brush);
        }
      }
    }
  }

  ++crossPaletteVersion_;
}

void PaletteWindowManager::configureWindow(PaletteWindow &window) {
  window.setBrushRegistry(brushRegistry_);
  window.setModeCoordinator(modeCoordinator_);
  window.setTechnicalItemRegistry(technicalItems_);
  window.setOnSettingsChanged(onSettingsChanged_);
  window.setCrossPaletteBrushes(crossPaletteBrushes_, crossPaletteVersion_);
  window.setHardcodedContext(buildHardcodedContext());
  window.setOnJumpToBrush([this](const std::string &paletteName,
                                 const std::string &tilesetName,
                                 const Brushes::IBrush *brush) {
    jumpToBrush(paletteName, tilesetName, brush);
  });
}

PaletteWindow *
PaletteWindowManager::createWindowInternal(std::string_view initialPalette) {
  const uint32_t id = nextWindowId_++;
  auto window =
      std::make_unique<PaletteWindow>(id, std::string(initialPalette));
  if (tilesetRegistry_ && paletteRegistry_) {
    window->initialize(clientData_, spriteManager_, brushController_,
                       *tilesetRegistry_, *paletteRegistry_, appSettings_,
                       brushRegistry_);
  }
  configureWindow(*window);
  PaletteWindow *ptr = window.get();
  windows_.push_back(std::move(window));
  activeWindowId_ = id;
  spdlog::debug("[PaletteWindowManager] Created PaletteWindow #{} ({})", id,
                initialPalette);
  return ptr;
}

PaletteWindow *PaletteWindowManager::findWindowById(uint32_t id) const {
  for (const auto &w : windows_) {
    if (w->getInstanceId() == id) {
      return w.get();
    }
  }
  return nullptr;
}

PaletteWindow *PaletteWindowManager::findVisibleShowing(
    std::string_view paletteNameOrId) const {
  for (const auto &w : windows_) {
    if (w->isVisible() && w->isShowingPalette(paletteNameOrId)) {
      return w.get();
    }
  }
  return nullptr;
}

uint32_t
PaletteWindowManager::createNewPaletteWindow(std::string_view initialPalette) {
  std::string chosen(initialPalette);
  if (chosen.empty() && paletteRegistry_) {
    const auto &names = paletteRegistry_->getPaletteNames();
    if (!names.empty()) {
      chosen = names.front();
    }
  }
  auto *w = createWindowInternal(chosen);
  w->setVisible(true);
  w->requestFocus();
  return w->getInstanceId();
}

void PaletteWindowManager::showOrFocusPalette(
    std::string_view paletteNameOrId) {
  if (paletteNameOrId.starts_with(kHardcodedPalettePrefix)) {
    const auto sub = paletteNameOrId.substr(kHardcodedPalettePrefix.size());
    if (!isHardcodedPaletteAvailable(sub)) {
      return;
    }
  }

  if (auto *already = findVisibleShowing(paletteNameOrId)) {
    already->requestFocus();
    activeWindowId_ = already->getInstanceId();
    return;
  }

  if (auto *mru = findWindowById(activeWindowId_); mru && mru->isVisible()) {
    if (mru->selectPaletteByIdOrName(paletteNameOrId)) {
      mru->requestFocus();
      return;
    }
  }

  for (const auto &w : windows_) {
    if (w->isVisible()) {
      if (w->selectPaletteByIdOrName(paletteNameOrId)) {
        activeWindowId_ = w->getInstanceId();
        w->requestFocus();
        return;
      }
    }
  }

  for (const auto &w : windows_) {
    if (!w->isVisible()) {
      w->setVisible(true);
      w->selectPaletteByIdOrName(paletteNameOrId);
      activeWindowId_ = w->getInstanceId();
      w->requestFocus();
      return;
    }
  }

  createNewPaletteWindow(paletteNameOrId);
}

void PaletteWindowManager::toggleShowPalettes() {
  if (arePalettesVisible()) {
    for (auto &w : windows_) {
      w->setVisible(false);
    }
    return;
  }
  if (windows_.empty()) {
    createNewPaletteWindow();
    return;
  }
  for (auto &w : windows_) {
    w->setVisible(true);
  }
  if (auto *mru = findWindowById(activeWindowId_)) {
    mru->requestFocus();
  }
}

bool PaletteWindowManager::arePalettesVisible() const {
  for (const auto &w : windows_) {
    if (w->isVisible()) {
      return true;
    }
  }
  return false;
}

bool PaletteWindowManager::isHardcodedPaletteAvailable(
    std::string_view hardcodedId) const noexcept {
  return isHardcodedPaletteAvailableForMap(hardcodedId, map_);
}

bool PaletteWindowManager::isPaletteWindowVisible(
    const std::string &paletteName) const {
  return findVisibleShowing(paletteName) != nullptr;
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
        if (targetTileset.empty()) targetTileset = entry.tilesetName;
        break;
      }
    }
    if (targetPalette.empty() && !sessionUnbound_ &&
        brush->getType() == Brushes::BrushType::Raw) {
      targetPalette = std::string(kHardcodedPalettePrefix) + "all_items";
    }
    if (targetPalette.empty() && !sessionUnbound_ && isUsableXmlBrush(brush) &&
        brushRegistry_) {
      const auto namedBrushes = brushRegistry_->getNamedBrushes();
      if (std::find(namedBrushes.begin(), namedBrushes.end(), brush) !=
          namedBrushes.end()) {
        targetPalette = std::string(kHardcodedPalettePrefix) + "all_brushes";
      }
    }
  }
  if (targetPalette.empty()) return;

  showOrFocusPalette(targetPalette);
  if (auto *w = findVisibleShowing(targetPalette)) {
    w->jumpToBrush(targetTileset, brush);
  }
}

void PaletteWindowManager::renderAllWindows(bool registries_busy) {
  if (registries_busy) {
    for (auto &window : windows_) {
      if (!window || !window->isVisible()) {
        continue;
      }
      ImGui::SetNextWindowSize(ImVec2(350, 450), ImGuiCond_FirstUseEver);
      const uint32_t id = window->getInstanceId();
      const std::string active_id = window->getActivePaletteId();
      const std::string label =
          (active_id.empty() || active_id.starts_with(kHardcodedPalettePrefix))
              ? std::string("Palette")
              : Utils::escapeImGuiLabel(active_id);
      // Match PaletteWindowRenderer::formatWindowTitle's stable ### ID so
      // ImGui keeps dock nodes mounted without reading cleared registries.
      const std::string title =
          id > 1 ? std::format("{} {} ({})###PaletteWindow_{}",
                               ICON_FA_PALETTE, label, id, id)
                 : std::format("{} {}###PaletteWindow_1",
                               ICON_FA_PALETTE, label);
      bool window_open = true;
      ImGui::Begin(title.c_str(), &window_open);
      ImGui::End();
    }
    return;
  }

  renderingWindows_ = true;
  for (auto &window : windows_) {
    window->render();
    if (window->consumeWasFocused()) {
      activeWindowId_ = window->getInstanceId();
    }
  }
  renderingWindows_ = false;

  if (pendingJump_.has_value()) {
    const PendingJump jump = std::move(*pendingJump_);
    pendingJump_.reset();
    executeJumpToBrush(jump.paletteName, jump.tilesetName, jump.brush);
  }
}

void PaletteWindowManager::saveState() {
  if (!appSettings_) return;
  std::string openPalettes;
  for (const auto &window : windows_) {
    if (!window->isVisible()) continue;
    const std::string id = window->getActivePaletteId();
    if (id.empty()) continue;
    if (!openPalettes.empty()) openPalettes += ",";
    openPalettes += id;
  }
  appSettings_->openPaletteNames = openPalettes;
  spdlog::debug("[PaletteWindowManager] Saved state: {}", openPalettes);
}

void PaletteWindowManager::restoreState() {
  if (!appSettings_) return;
  if (stateRestored_ || !windows_.empty()) {
    return;
  }
  stateRestored_ = true;

  const std::string &openPalettes = appSettings_->openPaletteNames;
  if (openPalettes.empty()) {
    createNewPaletteWindow();
    return;
  }

  spdlog::debug("[PaletteWindowManager] Restoring state: {}", openPalettes);
  size_t pos = 0;
  size_t prevPos = 0;
  bool anyOpened = false;
  while (prevPos <= openPalettes.size()) {
    pos = openPalettes.find(',', prevPos);
    const std::string name =
        (pos == std::string::npos)
            ? openPalettes.substr(prevPos)
            : openPalettes.substr(prevPos, pos - prevPos);
    if (!name.empty()) {
      auto *w = createWindowInternal(name);
      w->setVisible(true);
      anyOpened = true;
    }
    if (pos == std::string::npos) break;
    prevPos = pos + 1;
  }
  if (!anyOpened) {
    createNewPaletteWindow();
  }
}

} // namespace MapEditor::UI
