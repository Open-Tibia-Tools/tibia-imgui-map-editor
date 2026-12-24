#include "BrushController.h"
#include "BrushRegistry.h"
#include "Domain/Item.h"
#include "Services/BrushSettingsService.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/ClientDataService.h"
#include "Services/Map/Fill/FillStrategyRegistry.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/DoodadBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Types/GroundBrush.h"
#include "Types/CreatureBrush.h"
#include "Types/DoodadBrush.h"
#include "Types/DoodadPlacementPlanner.h"
#include "Types/WallBrush.h"
#include "Types/DoorBrush.h"
#include "Types/RawBrush.h"
#include <cmath>
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {



BrushController::~BrushController() noexcept {
  if (brushSettingsService_ && settingsListenerId_ != 0) {
    brushSettingsService_->removeSettingsChangedListener(settingsListenerId_);
    settingsListenerId_ = 0;
  }
}

void BrushController::initialize(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *historyManager,
    Services::ClientDataService *clientData) {
  map_ = map;
  historyManager_ = historyManager;
  clientData_ = clientData;
  cancelWallPushPullStroke();
  cancelBucketMode();
  eraserBrush_.setBrushRegistry(registry_);
  eraserBrush_.setSettingsService(brushSettingsService_);
  spdlog::debug("[BrushController] Initialized with map, history manager, and "
                "client data");
}

void BrushController::setBrushRegistry(BrushRegistry *registry) {
  registry_ = registry;
  doodadSeedHistories_.clear();
  doodadSeedRegistryClearEpoch_ = registry_ ? registry_->getClearEpoch() : 0;
  lastBrushSelection_.reset();
  townTempleReturnSelection_.reset();
  lastBrushRegistryClearEpoch_ = doodadSeedRegistryClearEpoch_;
  if (!registry_) {
    normalDoorBrush_.reset();
    normalAltDoorBrush_.reset();
    lockedDoorBrush_.reset();
    questDoorBrush_.reset();
    magicDoorBrush_.reset();
    archwayBrush_.reset();
    windowBrush_.reset();
    hatchWindowBrush_.reset();
    return;
  }

  registry_->registerExternalBrush(&spawnBrush_);
  registry_->registerExternalBrush(&pzBrush_);
  registry_->registerExternalBrush(&noPvpBrush_);
  registry_->registerExternalBrush(&noLogoutBrush_);
  registry_->registerExternalBrush(&pvpZoneBrush_);
  registry_->registerExternalBrush(&eraserBrush_);
  registry_->registerExternalBrush(&houseBrush_);
  registry_->registerExternalBrush(&houseExitBrush_);
  registry_->registerExternalBrush(&waypointBrush_);
  registry_->registerExternalBrush(&townTempleBrush_);
  registry_->registerExternalBrush(&zoneBrush_);
  registry_->registerExternalBrush(&optionalBorderBrush_);
  optionalBorderBrush_.setBrushRegistry(registry_);
  eraserBrush_.setBrushRegistry(registry_);

  normalDoorBrush_ = std::make_unique<DoorBrush>("Normal Door", 0,
                                                  DoorType::Normal, *registry_);
  normalAltDoorBrush_ = std::make_unique<DoorBrush>(
      "Normal Alt Door", 0, DoorType::NormalAlt, *registry_);
  lockedDoorBrush_ = std::make_unique<DoorBrush>("Locked Door", 0,
                                                  DoorType::Locked, *registry_);
  questDoorBrush_ = std::make_unique<DoorBrush>("Quest Door", 0,
                                                 DoorType::Quest, *registry_);
  magicDoorBrush_ = std::make_unique<DoorBrush>("Magic Door", 0,
                                                 DoorType::Magic, *registry_);
  archwayBrush_ = std::make_unique<DoorBrush>("Archway", 0,
                                               DoorType::Archway, *registry_);
  windowBrush_ = std::make_unique<DoorBrush>("Window", 0,
                                              DoorType::Window, *registry_);
  hatchWindowBrush_ = std::make_unique<DoorBrush>("Hatch Window", 0,
                                                   DoorType::HatchWindow,
                                                   *registry_);
  registry_->registerExternalBrush(normalDoorBrush_.get());
  registry_->registerExternalBrush(normalAltDoorBrush_.get());
  registry_->registerExternalBrush(lockedDoorBrush_.get());
  registry_->registerExternalBrush(questDoorBrush_.get());
  registry_->registerExternalBrush(magicDoorBrush_.get());
  registry_->registerExternalBrush(archwayBrush_.get());
  registry_->registerExternalBrush(windowBrush_.get());
  registry_->registerExternalBrush(hatchWindowBrush_.get());
}

void BrushController::setBrush(IBrush *brush) {
  if (!brush) {
    clearBrush();
    return;
  }
  resetBorderArtStrokeState();
  cancelWallPushPullStroke();

  if (currentBrush_ == &townTempleBrush_ && brush != &townTempleBrush_) {
    townTempleBrush_.cancelPendingPick();
    townTempleReturnSelection_.reset();
  }

  if (brush == &townTempleBrush_ && currentBrush_ != &townTempleBrush_) {
    townTempleReturnSelection_ =
        currentBrush_ ? std::optional(captureCurrentSelection()) : std::nullopt;
  }

  currentBrush_ = brush;
  currentBrushName_ = brush->getName();
  if (auto *creatureBrush = dynamic_cast<CreatureBrush *>(currentBrush_)) {
    creatureBrush->setSettingsService(brushSettingsService_);
  }
  variation_ = static_cast<int>(currentBrush_->getVariation());
  if (currentBrush_->supportsUnboundedVariation()) {
    variation_ = std::max(0, variation_);
  } else {
    const auto maxVar = static_cast<int>(currentBrush_->getMaxVariation());
    if (variation_ < 0 || variation_ >= maxVar) {
      variation_ = 0;
    }
  }
  currentBrush_->setVariation(static_cast<size_t>(variation_));
  if (currentBrush_ != &townTempleBrush_) {
    lastBrushSelection_ = captureCurrentSelection();
    lastBrushRegistryClearEpoch_ = registry_ ? registry_->getClearEpoch() : 0;
  }
  if (brush == &townTempleBrush_) {
    bucketHoldActive_ = false;
    activeTool_ = Core::CanvasBaseTool::Paint;
    lastPaintOrBucketTool_ = Core::CanvasBaseTool::Paint;
  } else {
    if (bucketHoldActive_ &&
        bucketHoldReturnTool_ == Core::CanvasBaseTool::Select) {
      bucketHoldReturnTool_ = Core::CanvasBaseTool::Paint;
      lastPaintOrBucketTool_ = Core::CanvasBaseTool::Paint;
    }
    if (activeTool_ == Core::CanvasBaseTool::Select) {
      activeTool_ = Core::CanvasBaseTool::Paint;
      lastPaintOrBucketTool_ = Core::CanvasBaseTool::Paint;
    }
  }

  refreshPreviewProvider();

  if (onBrushActivated_ && !suppressBrushActivatedCallback_) {
    onBrushActivated_();
  }

  spdlog::info("[BrushController] Set brush: {}", brush->getName());
}

void BrushController::setPreviewService(Services::Preview::PreviewService *previewService) {
  previewService_ = previewService;
}

void BrushController::setBrushSettingsService(Services::BrushSettingsService *service) {
  if (brushSettingsService_ && settingsListenerId_ != 0) {
    brushSettingsService_->removeSettingsChangedListener(settingsListenerId_);
    settingsListenerId_ = 0;
  }
  brushSettingsService_ = service;
  spawnBrush_.setSettingsService(service);
  eraserBrush_.setSettingsService(service);
  if (auto *creatureBrush = dynamic_cast<CreatureBrush *>(currentBrush_)) {
    creatureBrush->setSettingsService(service);
  }
  if (brushSettingsService_) {
    settingsListenerId_ =
        brushSettingsService_->addSettingsChangedListener([this]() {
          refreshActiveWallPushPullPreview();
          if (previewService_) {
            previewService_->invalidate();
          }
        });
  }
}

void BrushController::invalidatePreview() {
  if (previewService_) {
    previewService_->invalidate();
  }
}

DoodadSeedHistory &BrushController::seedHistoryFor(const DoodadBrush *brush) {
  const uint64_t epoch = registry_ ? registry_->getClearEpoch() : 0;
  if (epoch != doodadSeedRegistryClearEpoch_) {
    doodadSeedHistories_.clear();
    doodadSeedRegistryClearEpoch_ = epoch;
  }
  return doodadSeedHistories_[brush];
}

void BrushController::refreshPreviewProvider() {
  if (!previewService_) {
    return;
  }

  if (!currentBrush_) {
    previewService_->clearPreview();
    return;
  }

  if (activeTool_ == Core::CanvasBaseTool::Bucket) {
    if (previewService_) {
      previewService_->clearPreview();
    }
    return;
  }

  if (!previewFactory_) {
    previewService_->clearPreview();
    spdlog::warn("[BrushController] No preview factory available");
    return;
  }

  auto provider = previewFactory_->createProvider(
      currentBrush_, brushSettingsService_, map_, registry_, clientData_);
  if (provider) {
    if (auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_)) {
      auto &hist = seedHistoryFor(doodadBrush);
      const size_t currentVar = static_cast<size_t>(std::max(0, variation_));
      hist.ensureInitialized(1337u, currentVar);
      if (hist.current().variation != currentVar) {
        hist.push({.nonce = hist.current().nonce, .variation = currentVar});
      }
      if (auto *doodadProvider =
              dynamic_cast<Services::Preview::DoodadBrushPreviewProvider *>(
                  provider.get())) {
        doodadProvider->setSeedState(hist.current().nonce, currentVar);
      }
    }
    previewService_->setProvider(std::move(provider));
  } else {
    previewService_->clearPreview();
  }
}

void BrushController::clearBrush() {
  resetBorderArtStrokeState();
  cancelWallPushPullStroke();
  if (currentBrush_ == &townTempleBrush_) {
    townTempleBrush_.cancelPendingPick();
    townTempleReturnSelection_.reset();
  }

  if (currentBrush_ && currentBrush_ != &townTempleBrush_) {
    lastBrushSelection_ = captureCurrentSelection();
    lastBrushRegistryClearEpoch_ = registry_ ? registry_->getClearEpoch() : 0;
  }

  bucketHoldActive_ = false;
  bucketIgnoreCtrlUntilReleased_ = false;
  bucketCursorSpec_.reset();
  activeTool_ = Core::CanvasBaseTool::Select;
  currentBrush_ = nullptr;
  currentBrushName_.clear();

  if (previewService_) {
    previewService_->clearPreview();
  }

  spdlog::debug("[BrushController] Brush cleared");
}

bool BrushController::restoreLastBrush() {
  if (!canRestoreLastBrush()) {
    lastBrushSelection_.reset();
    return false;
  }
  return applyResolvedSelection(*lastBrushSelection_);
}

bool BrushController::restoreLastBrushForTool(Core::CanvasBaseTool targetTool) {
  if (!canRestoreLastBrush()) {
    lastBrushSelection_.reset();
    return false;
  }
  if (targetTool == Core::CanvasBaseTool::Bucket) {
    if (lastBrushSelection_->brush == &townTempleBrush_) {
      return false;
    }
    const auto prevTool = activeTool_;
    activeTool_ = Core::CanvasBaseTool::Bucket;
    if (!applyResolvedSelection(*lastBrushSelection_)) {
      activeTool_ = prevTool;
      return false;
    }
    return true;
  }
  return applyResolvedSelection(*lastBrushSelection_);
}

bool BrushController::toggleSelectionTool() {
  if (hasBrush() || activeTool_ != Core::CanvasBaseTool::Select) {
    clearBrush();
    return true;
  }

  const auto resumeTool = lastPaintOrBucketTool_;
  if (!restoreLastBrushForTool(resumeTool)) {
    return false;
  }
  if (resumeTool == Core::CanvasBaseTool::Bucket) {
    setActiveTool(Core::CanvasBaseTool::Bucket);
  }
  return true;
}

void BrushController::activateSpawnBrush() {
  setBrush(&spawnBrush_);
  spdlog::info("[BrushController] Spawn brush activated");
}

void BrushController::setZoneToolRegistry(Services::ZoneToolRegistry *registry) {
  zoneBrush_.setZoneToolRegistry(registry);
}

std::optional<uint32_t> BrushController::getCurrentItemId() const {
  if (auto *rawBrush = dynamic_cast<RawBrush *>(currentBrush_)) {
    return rawBrush->getItemId();
  }
  return std::nullopt;
}

bool BrushController::selectBrushFromTile(const Domain::Tile &tile,
                                          BrushPickMode mode,
                                          const Domain::Item *preferredItem) {
  const auto selection = resolveBrushFromTile(tile, mode, preferredItem);
  return selection.has_value() && applyResolvedSelection(*selection);
}



bool BrushController::applyResolvedSelection(
    const ResolvedBrushSelection &selection) {
  if (selection.rawItemId.has_value()) {
    if (!registry_) {
      return false;
    }

    if (auto *rawBrush = registry_->getOrCreateRAWBrush(*selection.rawItemId)) {
      variation_ = 0;
      rawBrush->setVariation(0);
      setBrush(rawBrush);
      return true;
    }
  }

  if (!selection.brush) {
    return false;
  }

  if (selection.brush == &houseBrush_ && selection.houseId.has_value()) {
    houseBrush_.setHouseId(*selection.houseId);
  }

  if (selection.brush == &houseExitBrush_ &&
      selection.houseExitHouseId.has_value()) {
    houseExitBrush_.setHouseId(*selection.houseExitHouseId);
  }

  if (selection.brush == &waypointBrush_ && selection.waypointName.has_value()) {
    waypointBrush_.setWaypointName(*selection.waypointName);
  }

  if (selection.brush == &zoneBrush_ && selection.zoneId.has_value()) {
    zoneBrush_.setZoneId(*selection.zoneId);
  }

  variation_ = std::max(0, selection.variation);
  if (selection.brush) {
    selection.brush->setVariation(static_cast<size_t>(variation_));
  }

  setBrush(selection.brush);
  return true;
}

ResolvedBrushSelection BrushController::captureCurrentSelection() const {
  ResolvedBrushSelection selection;
  selection.brush = currentBrush_;
  selection.displayName = currentBrush_ ? currentBrush_->getName() : std::string{};
  selection.variation = variation_;

  if (!currentBrush_) {
    return selection;
  }

  if (const auto *rawBrush = dynamic_cast<const RawBrush *>(currentBrush_)) {
    selection.rawItemId = rawBrush->getItemId();
  }

  if (currentBrush_ == &houseBrush_) {
    selection.houseId = houseBrush_.getHouseId();
  }

  if (currentBrush_ == &houseExitBrush_) {
    selection.houseExitHouseId = houseExitBrush_.getHouseId();
  }

  if (currentBrush_ == &waypointBrush_) {
    selection.waypointName = waypointBrush_.getWaypointName();
  }

  if (currentBrush_ == &zoneBrush_) {
    selection.zoneId = zoneBrush_.getZoneId();
  }

  return selection;
}

} // namespace MapEditor::Brushes
