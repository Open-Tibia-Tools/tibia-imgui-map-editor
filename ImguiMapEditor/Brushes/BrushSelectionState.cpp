#include "BrushSelectionState.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/BuiltinBrushSet.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MapBrushSessionState.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Brushes/Core/IPreviewSession.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Brushes {

BrushSelectionState::BrushSelectionState(BuiltinBrushSet &builtins,
                                         Hooks hooks) noexcept
    : builtins_(builtins), hooks_(std::move(hooks)) {}

BrushSelectionState::~BrushSelectionState() noexcept {
  assignSelectedBrush(nullptr);
  if (registry_ && registryListenerId_ != 0) {
    registry_->removeLifecycleListener(registryListenerId_);
    registryListenerId_ = 0;
  }
  builtins_.detachFromRegistry(registry_);
}

void BrushSelectionState::bindContext(
    Domain::ChunkedMap *map,
    const Domain::IClientDataProvider *clientData) noexcept {
  map_ = map;
  clientData_ = clientData;
}

void BrushSelectionState::setPreviewService(
    IPreviewSession *previewService) noexcept {
  previewService_ = previewService;
}

void BrushSelectionState::setPreviewFactory(
    IBrushPreviewFactory *factory) noexcept {
  previewFactory_ = factory;
}

void BrushSelectionState::assignSelectedBrush(IBrush *brush) noexcept {
  if (selectedBrush_ == brush) {
    if (selectedBrush_ && selectedBrush_->getType() == BrushType::Creature) {
      static_cast<CreatureBrush *>(selectedBrush_)
          ->setSettingsService(brushSettingsService_);
    }
    return;
  }
  if (selectedBrush_ && selectedBrush_->getType() == BrushType::Creature) {
    static_cast<CreatureBrush *>(selectedBrush_)->setSettingsService(nullptr);
  }
  selectedBrush_ = brush;
  if (selectedBrush_ && selectedBrush_->getType() == BrushType::Creature) {
    static_cast<CreatureBrush *>(selectedBrush_)
        ->setSettingsService(brushSettingsService_);
  }
}

void BrushSelectionState::detachBrushSettingsService() noexcept {
  if (!brushSettingsService_) {
    return;
  }
  brushSettingsService_ = nullptr;
  if (selectedBrush_ && selectedBrush_->getType() == BrushType::Creature) {
    static_cast<CreatureBrush *>(selectedBrush_)->setSettingsService(nullptr);
  }
  if (previewService_) {
    previewService_->clearPreview();
  }
}

void BrushSelectionState::setBrushSettingsService(IBrushSettings *service) {
  if (!service) {
    detachBrushSettingsService();
    return;
  }
  if (brushSettingsService_ == service) {
    return;
  }
  brushSettingsService_ = service;
  if (selectedBrush_ && selectedBrush_->getType() == BrushType::Creature) {
    static_cast<CreatureBrush *>(selectedBrush_)->setSettingsService(service);
  }
  if (isPaintMode()) {
    refreshPreviewProvider();
  }
}

bool BrushSelectionState::isBrushSelectable(
    const IBrush *brush) const noexcept {
  if (!brush || brush == builtins_.townTemple()) {
    return false;
  }
  return builtins_.owns(brush) ||
         (registry_ && registry_->getBrushId(brush) != InvalidBrushId);
}

IBrush *BrushSelectionState::resolveMutableBrush(const IBrush *brush) noexcept {
  if (!brush) {
    return nullptr;
  }
  if (auto *builtin = builtins_.findMutable(brush)) {
    return builtin;
  }
  if (registry_) {
    if (const BrushId id = registry_->getBrushId(brush); id != InvalidBrushId) {
      return registry_->getBrushById(id);
    }
  }
  return nullptr;
}

void BrushSelectionState::invalidateAll() {
  if (hooks_.onBeforeInvalidate) {
    hooks_.onBeforeInvalidate();
  }
  if (selectedBrush_ == builtins_.townTemple()) {
    builtins_.townTemple()->cancelPendingPick();
    builtins_.townTemple()->setTownId(0);
  }
  assignSelectedBrush(nullptr);
  townTempleReturnSelection_.reset();
  toolReturns_ = {};
  activeTool_ = Core::CanvasBaseTool::Select;
  if (hooks_.onClearBucketHold) {
    hooks_.onClearBucketHold();
  }
  variations_.clearSeedHistories();
  if (previewService_) {
    previewService_->clearPreview();
  }
}

void BrushSelectionState::handleBeforeBrushDestroyed(const IBrush *brush) {
  if (!brush) {
    return;
  }
  variations_.onBrushDestroyed(brush);
  if (townTempleReturnSelection_.has_value() &&
      townTempleReturnSelection_->brush == brush) {
    townTempleReturnSelection_.reset();
    toolReturns_.townTempleReturnTool = Core::CanvasBaseTool::Paint;
  }
  if (selectedBrush_ == brush) {
    if (hooks_.onBeforeInvalidate) {
      hooks_.onBeforeInvalidate();
    }
    assignSelectedBrush(nullptr);
    activeTool_ = Core::CanvasBaseTool::Select;
    toolReturns_.lastBrushTool = Core::CanvasBaseTool::Paint;
    toolReturns_.bucketHoldReturnTool = Core::CanvasBaseTool::Paint;
    if (hooks_.onClearBucketHold) {
      hooks_.onClearBucketHold();
    }
    if (previewService_) {
      previewService_->clearPreview();
    }
  }
}

void BrushSelectionState::handleRegistryCleared() { invalidateAll(); }

void BrushSelectionState::handleBeforeRegistryDestroyed() {
  invalidateAll();
  registryListenerId_ = 0;
  registry_ = nullptr;
  builtins_.onRegistryDestroyed();
}

void BrushSelectionState::setBrushRegistry(BrushRegistry *registry) {
  invalidateAll();

  if (registry_ && registryListenerId_ != 0) {
    registry_->removeLifecycleListener(registryListenerId_);
    registryListenerId_ = 0;
  }
  builtins_.bindRegistry(registry_, registry);
  registry_ = registry;
  if (!registry_) {
    return;
  }

  registryListenerId_ = registry_->addLifecycleListener({
      .onBeforeBrushDestroyed =
          [this](const IBrush *brush) { handleBeforeBrushDestroyed(brush); },
      .onRegistryCleared = [this]() { handleRegistryCleared(); },
      .onBeforeRegistryDestroyed =
          [this]() { handleBeforeRegistryDestroyed(); },
  });
}

IBrush *BrushSelectionState::activeBrush() const noexcept {
  return activeTool_ == Core::CanvasBaseTool::Select ? nullptr : selectedBrush_;
}

std::optional<uint32_t> BrushSelectionState::getCurrentItemId() const {
  if (const IBrush *active = activeBrush();
      active && active->getType() == BrushType::Raw) {
    return static_cast<const RawBrush *>(active)->getItemId();
  }
  return std::nullopt;
}

void BrushSelectionState::setBrush(IBrush *brush) {
  if (!brush) {
    forgetSelectedBrush();
    return;
  }
  if (hooks_.onResetTransientModes) {
    hooks_.onResetTransientModes();
  }

  auto *townTemple = builtins_.townTemple();
  if (selectedBrush_ == townTemple && brush != townTemple) {
    townTemple->cancelPendingPick();
    townTempleReturnSelection_.reset();
  }
  if (brush == townTemple && selectedBrush_ != townTemple) {
    townTempleReturnSelection_ =
        selectedBrush_ ? std::optional(captureSelectedBrushState())
                       : std::nullopt;
    toolReturns_.townTempleReturnTool = activeTool_;
  }

  assignSelectedBrush(brush);
  variations_.onBrushSelected(selectedBrush_);

  if (brush == townTemple) {
    if (hooks_.onClearBucketHold) {
      hooks_.onClearBucketHold();
    }
    activeTool_ = Core::CanvasBaseTool::Paint;
    toolReturns_.lastBrushTool = Core::CanvasBaseTool::Paint;
    toolReturns_.bucketHoldReturnTool = Core::CanvasBaseTool::Paint;
  } else {
    if (hooks_.onNonTownTempleBrushSelected) {
      hooks_.onNonTownTempleBrushSelected();
    }
    if (activeTool_ == Core::CanvasBaseTool::Select) {
      activeTool_ = Core::CanvasBaseTool::Paint;
      toolReturns_.lastBrushTool = Core::CanvasBaseTool::Paint;
    }
  }

  refreshPreviewProvider();
  spdlog::info("[BrushSelectionState] Set brush: {}", brush->getName());
}

void BrushSelectionState::switchToSelectTool() {
  if (hooks_.onResetTransientModes) {
    hooks_.onResetTransientModes();
  }
  auto *townTemple = builtins_.townTemple();
  if (selectedBrush_ == townTemple) {
    townTemple->cancelPendingPick();
    townTemple->setTownId(0);
    auto returnSel = std::move(townTempleReturnSelection_);
    townTempleReturnSelection_.reset();
    toolReturns_.townTempleReturnTool = Core::CanvasBaseTool::Paint;
    if (returnSel.has_value() && returnSel->brush != townTemple) {
      restoreSelectedBrushOnly(*returnSel);
    } else {
      assignSelectedBrush(nullptr);
    }
  }

  toolReturns_.bucketHoldReturnTool = Core::CanvasBaseTool::Paint;
  if (hooks_.onClearBucketHold) {
    hooks_.onClearBucketHold();
  }
  activeTool_ = Core::CanvasBaseTool::Select;
  if (previewService_) {
    previewService_->clearPreview();
  }
}

void BrushSelectionState::forgetSelectedBrush() {
  switchToSelectTool();
  assignSelectedBrush(nullptr);
  townTempleReturnSelection_.reset();
  toolReturns_ = {};
}

bool BrushSelectionState::setActiveTool(Core::CanvasBaseTool tool,
                                        bool inStroke) {
  if (inStroke) {
    return false;
  }
  toolReturns_.bucketHoldReturnTool = Core::CanvasBaseTool::Paint;
  if (hooks_.onClearBucketHold) {
    hooks_.onClearBucketHold();
  }
  if (tool == Core::CanvasBaseTool::Select) {
    if (activeTool_ != Core::CanvasBaseTool::Select) {
      switchToSelectTool();
    }
    return true;
  }

  if (tool == Core::CanvasBaseTool::Paint) {
    if (!selectedBrush_) {
      return false;
    }
    if (hooks_.onResetTransientModes) {
      hooks_.onResetTransientModes();
    }
    activeTool_ = Core::CanvasBaseTool::Paint;
    toolReturns_.lastBrushTool = Core::CanvasBaseTool::Paint;
    refreshPreviewProvider();
    return true;
  }

  if (!selectedBrush_ || selectedBrush_ == builtins_.townTemple()) {
    return false;
  }
  if (hooks_.onResetTransientModes) {
    hooks_.onResetTransientModes();
  }
  activeTool_ = Core::CanvasBaseTool::Bucket;
  toolReturns_.lastBrushTool = Core::CanvasBaseTool::Bucket;
  if (hooks_.onBucketStateChanged) {
    hooks_.onBucketStateChanged();
  }
  if (previewService_) {
    previewService_->clearPreview();
  }
  return true;
}

bool BrushSelectionState::toggleSelectionTool(bool inStroke) {
  if (activeTool_ != Core::CanvasBaseTool::Select) {
    switchToSelectTool();
    return true;
  }
  if (!selectedBrush_) {
    return false;
  }
  const auto targetTool =
      (toolReturns_.lastBrushTool == Core::CanvasBaseTool::Bucket &&
       selectedBrush_ != builtins_.townTemple())
          ? Core::CanvasBaseTool::Bucket
          : Core::CanvasBaseTool::Paint;
  return setActiveTool(targetTool, inStroke);
}

void BrushSelectionState::setToolStateDirect(
    Core::CanvasBaseTool activeTool, BucketAccessKey,
    std::optional<Core::CanvasBaseTool> lastBrushTool) noexcept {
  activeTool_ = activeTool;
  if (lastBrushTool.has_value()) {
    toolReturns_.lastBrushTool = *lastBrushTool;
  }
}

void BrushSelectionState::restoreTownTempleReturn(
    std::optional<ResolvedBrushSelection> returnSel,
    Core::CanvasBaseTool returnTool) {
  auto *townTemple = builtins_.townTemple();
  if (!returnSel.has_value() || returnSel->brush == townTemple) {
    forgetSelectedBrush();
    return;
  }

  restoreSelectedBrushOnly(*returnSel);
  if (!selectedBrush_) {
    forgetSelectedBrush();
    return;
  }

  if (hooks_.onResetTransientModes) {
    hooks_.onResetTransientModes();
  }
  toolReturns_.bucketHoldReturnTool = Core::CanvasBaseTool::Paint;
  if (hooks_.onClearBucketHold) {
    hooks_.onClearBucketHold();
  }

  if (returnTool == Core::CanvasBaseTool::Select) {
    activeTool_ = Core::CanvasBaseTool::Select;
    if (previewService_) {
      previewService_->clearPreview();
    }
    return;
  }

  variations_.onBrushSelected(selectedBrush_);
  if (returnTool == Core::CanvasBaseTool::Bucket) {
    activeTool_ = Core::CanvasBaseTool::Bucket;
    toolReturns_.lastBrushTool = Core::CanvasBaseTool::Bucket;
    if (hooks_.onBucketStateChanged) {
      hooks_.onBucketStateChanged();
    }
    if (previewService_) {
      previewService_->clearPreview();
    }
    return;
  }

  activeTool_ = Core::CanvasBaseTool::Paint;
  toolReturns_.lastBrushTool = Core::CanvasBaseTool::Paint;
  refreshPreviewProvider();
}

void BrushSelectionState::finishTownTempleIfCompleted() {
  auto *townTemple = builtins_.townTemple();
  if (activeBrush() != townTemple) {
    return;
  }
  bool shouldRestore = false;
  if (townTemple->consumeCompletion(shouldRestore) && shouldRestore) {
    auto returnSel = std::move(townTempleReturnSelection_);
    const auto returnTool = toolReturns_.townTempleReturnTool;
    townTempleReturnSelection_.reset();
    toolReturns_.townTempleReturnTool = Core::CanvasBaseTool::Paint;
    restoreTownTempleReturn(std::move(returnSel), returnTool);
  }
}

bool BrushSelectionState::cancelTownTempleMode() {
  auto *townTemple = builtins_.townTemple();
  if (activeBrush() != townTemple) {
    return false;
  }
  auto returnSel = std::move(townTempleReturnSelection_);
  const auto returnTool = toolReturns_.townTempleReturnTool;
  townTempleReturnSelection_.reset();
  toolReturns_.townTempleReturnTool = Core::CanvasBaseTool::Paint;
  townTemple->cancelPendingPick();
  townTemple->setTownId(0);
  restoreTownTempleReturn(std::move(returnSel), returnTool);
  return true;
}

void BrushSelectionState::resetMapScopedBrushState() {
  if (hooks_.onResetTransientModes) {
    hooks_.onResetTransientModes();
  }
  const bool wasMapScoped =
      selectedBrush_ != nullptr && selectedBrush_->getTraits().mapScoped;
  builtins_.resetMapScopedValues();
  townTempleReturnSelection_.reset();
  toolReturns_.townTempleReturnTool = Core::CanvasBaseTool::Paint;

  if (wasMapScoped) {
    forgetSelectedBrush();
    return;
  }
  refreshPreviewProvider();
}

void BrushSelectionState::saveMapScopedBrushState(
    Domain::MapBrushSessionState &out) const {
  builtins_.saveMapScopedState(activeBrush(), map_, out);
}

void BrushSelectionState::restoreMapScopedBrushState(
    const Domain::MapBrushSessionState &state, const Domain::ChunkedMap *map) {
  const bool wasMapScoped =
      selectedBrush_ != nullptr && selectedBrush_->getTraits().mapScoped;
  const bool keepNonMapScopedBrush = (activeBrush() != nullptr && !wasMapScoped);

  resetMapScopedBrushState();
  IBrush *restoredBrush = builtins_.restoreMapScopedValues(state, map);
  if (!keepNonMapScopedBrush && restoredBrush) {
    setBrush(restoredBrush);
  }
}

void BrushSelectionState::applyBuiltinSelectionProperties(
    IBrush *brush, const ResolvedBrushSelection &selection) {
  if (brush == builtins_.house() && selection.houseId.has_value()) {
    builtins_.house()->setHouseId(*selection.houseId);
  }
  if (brush == builtins_.houseExit() && selection.houseExitHouseId.has_value()) {
    builtins_.houseExit()->setHouseId(*selection.houseExitHouseId);
  }
  if (brush == builtins_.waypoint() && selection.waypointName.has_value()) {
    builtins_.waypoint()->setWaypointName(*selection.waypointName);
  }
  if (brush == builtins_.zone() && selection.zoneId.has_value()) {
    builtins_.zone()->setZoneId(*selection.zoneId);
  }
}

ResolvedBrushSelection BrushSelectionState::captureSelectedBrushState() const {
  ResolvedBrushSelection sel;
  sel.brush = selectedBrush_;
  sel.displayName = selectedBrush_ ? selectedBrush_->getName() : std::string{};
  sel.variation = variations_.getVariation();
  if (!selectedBrush_) {
    return sel;
  }
  if (selectedBrush_->getType() == BrushType::Raw) {
    sel.rawItemId = static_cast<const RawBrush *>(selectedBrush_)->getItemId();
  }
  if (selectedBrush_->getType() == BrushType::Creature) {
    sel.creatureIsNpc =
        static_cast<const CreatureBrush *>(selectedBrush_)->isNpc();
  }
  if (selectedBrush_ == builtins_.house()) {
    sel.houseId = builtins_.house()->getHouseId();
  }
  if (selectedBrush_ == builtins_.houseExit()) {
    sel.houseExitHouseId = builtins_.houseExit()->getHouseId();
  }
  if (selectedBrush_ == builtins_.waypoint()) {
    sel.waypointName = builtins_.waypoint()->getWaypointName();
  }
  if (selectedBrush_ == builtins_.zone()) {
    sel.zoneId = builtins_.zone()->getZoneId();
  }
  return sel;
}

bool BrushSelectionState::applyResolvedSelection(
    const ResolvedBrushSelection &selection) {
  if (selection.rawItemId.has_value()) {
    if (!registry_) {
      return false;
    }
    if (auto *rawBrush = registry_->getOrCreateRAWBrush(*selection.rawItemId)) {
      variations_.setVariationValue(0);
      rawBrush->setVariation(0);
      setBrush(rawBrush);
      return true;
    }
  }
  if (!selection.brush) {
    return false;
  }
  IBrush *mutableBrush = resolveMutableBrush(selection.brush);
  if (!mutableBrush) {
    return false;
  }
  applyBuiltinSelectionProperties(mutableBrush, selection);
  const int var = std::max(0, selection.variation);
  variations_.setVariationValue(var);
  mutableBrush->setVariation(static_cast<size_t>(var));
  setBrush(mutableBrush);
  return true;
}

void BrushSelectionState::restoreSelectedBrushOnly(
    const ResolvedBrushSelection &selection) {
  IBrush *restored = nullptr;
  auto *townTemple = builtins_.townTemple();
  if (selection.rawItemId.has_value() && registry_) {
    restored = registry_->getOrCreateRAWBrush(*selection.rawItemId);
  } else if (isBrushSelectable(selection.brush)) {
    restored = resolveMutableBrush(selection.brush);
  } else if (registry_ && !selection.displayName.empty()) {
    if (selection.creatureIsNpc.has_value()) {
      restored = registry_->getBrushForCreature(selection.displayName,
                                                *selection.creatureIsNpc);
    } else if (auto *byName = registry_->getBrush(selection.displayName);
               byName && byName != townTemple) {
      restored = byName;
    }
  }
  if (!restored) {
    assignSelectedBrush(nullptr);
    return;
  }
  applyBuiltinSelectionProperties(restored, selection);
  assignSelectedBrush(restored);
  const int var = std::max(0, selection.variation);
  variations_.setVariationValue(var);
  restored->setVariation(static_cast<size_t>(var));
}

void BrushSelectionState::refreshPreviewProvider() {
  if (!previewService_) {
    return;
  }
  if (!isPaintMode()) {
    previewService_->clearPreview();
    return;
  }
  if (!previewFactory_) {
    previewService_->clearPreview();
    spdlog::warn("[BrushSelectionState] No preview factory available");
    return;
  }
  const BrushPreviewRequest request{
      .brush = selectedBrush_,
      .settings = brushSettingsService_,
      .map = map_,
      .registry = registry_,
      .clientData = clientData_,
      .doodadSeedState = variations_.prepareSeedState(selectedBrush_),
  };
  if (!previewFactory_->installPreview(*previewService_, request)) {
    previewService_->clearPreview();
  }
}

void BrushSelectionState::invalidatePreview() {
  if (previewService_) {
    previewService_->invalidate();
  }
}

void BrushSelectionState::rerollDoodadPreview() {
  variations_.rerollDoodadPreview(activeBrush(), registry_,
                                  brushSettingsService_, previewService_);
}

void BrushSelectionState::cycleBrushVariation(int delta) {
  variations_.cycleBrushVariation(activeBrush(), delta, registry_,
                                  brushSettingsService_, previewService_);
}

void BrushSelectionState::cycleDoodadVariantInPlace(int delta) {
  variations_.cycleDoodadVariantInPlace(activeBrush(), delta,
                                        brushSettingsService_, previewService_);
}

void BrushSelectionState::setBrushVariation(int variation) {
  variations_.setBrushVariation(activeBrush(), variation, previewService_);
}

void BrushSelectionState::setBrushThickness(float thickness) {
  variations_.setBrushThickness(activeBrush(), thickness, brushSettingsService_,
                                previewService_);
}

float BrushSelectionState::getBrushThickness() const {
  return variations_.getBrushThickness(activeBrush(), brushSettingsService_);
}

void BrushSelectionState::adjustBrushSize(int delta) {
  variations_.adjustBrushSize(activeBrush(), delta, brushSettingsService_);
}

void BrushSelectionState::stepBrushSize(int delta) {
  variations_.stepBrushSize(activeBrush(), delta, brushSettingsService_);
}

void BrushSelectionState::toggleAutoBorder() {
  variations_.toggleAutoBorder(brushSettingsService_);
}

} // namespace MapEditor::Brushes
