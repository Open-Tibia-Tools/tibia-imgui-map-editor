#include "BrushController.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushTileResolver.h"
#include "Brushes/TileActionOps.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Domain/ChunkedMap.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

BrushController::BrushController()
    : builtins_(std::make_unique<BuiltinBrushSet>()),
      selection_(
          *builtins_,
          BrushSelectionState::Hooks{
              .onBeforeInvalidate =
                  [this]() {
                    if (stroke_.isInStroke()) {
                      stroke_.cancelStroke();
                    } else {
                      stroke_.resetTransientModes();
                    }
                  },
              .onResetTransientModes = [this]() { stroke_.resetTransientModes(); },
              .onClearBucketHold = [this]() { bucket_.resetHoldState(); },
              .onNonTownTempleBrushSelected =
                  [this]() { bucket_.onNonTownTempleBrushSelected(selection_); },
              .onBucketStateChanged =
                  [this]() { bucket_.syncCursorBadge(selection_); },
          }),
      stroke_(*builtins_, selection_,
              [this]() { bucket_.cancelBucketMode(selection_); }) {}

BrushController::~BrushController() noexcept {
  if (auto *settings = selection_.getBrushSettingsService();
      settings && settingsListenerId_ != 0) {
    settings->removeSettingsChangedListener(settingsListenerId_);
    settingsListenerId_ = 0;
  }
}

void BrushController::initialize(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *historyManager,
    const Domain::IClientDataProvider *clientData, uint64_t sessionId) {
  map_ = map;
  historyManager_ = historyManager;
  clientData_ = clientData;
  selection_.bindContext(map, clientData);
  if (selection_.selectedBrush() == builtins_->npcSpawn() &&
      !mapUsesSplitSpawns()) {
    selection_.setBrush(builtins_->spawn());
  }
  stroke_.bindContext(map, historyManager, clientData, sessionId);
  stroke_.cancelWallPushPull();
  bucket_.cancelBucketMode(selection_);
  builtins_->syncEraserContext(selection_.getRegistry(),
                               selection_.getBrushSettingsService());
  spdlog::debug("[BrushController] Initialized with map, history manager, and "
                "client data (session={})",
                sessionId);
}

void BrushController::setBrushRegistry(BrushRegistry *registry) {
  selection_.setBrushRegistry(registry);
}

bool BrushController::mapUsesSplitSpawns() const noexcept {
  return map_ && map_->getFormatProfile().usesSplitSpawns();
}

void BrushController::setBrushSettingsService(
    IBrushSettings *service) {
  if (auto *oldSettings = selection_.getBrushSettingsService();
      oldSettings && settingsListenerId_ != 0) {
    oldSettings->removeSettingsChangedListener(settingsListenerId_);
    settingsListenerId_ = 0;
  }
  selection_.setBrushSettingsService(service);
  builtins_->setBrushSettingsService(service);
  if (service) {
    settingsListenerId_ = service->addSettingsChangedListener(
        [this]() {
          stroke_.refreshActiveWallPushPullPreview();
          selection_.invalidatePreview();
        },
        [this]() noexcept {
          settingsListenerId_ = 0;
          selection_.detachBrushSettingsService();
          builtins_->setBrushSettingsService(nullptr);
        });
  }
}

IBrush *BrushController::resolveMutableBrush(const IBrush *brush) noexcept {
  if (!brush) {
    return nullptr;
  }
  if (auto *builtin = builtins_->findMutable(brush)) {
    return builtin;
  }
  if (auto *registry = selection_.getRegistry()) {
    if (const BrushId id = registry->getBrushId(brush); id != InvalidBrushId) {
      return registry->getBrushById(id);
    }
  }
  return nullptr;
}

bool BrushController::selectBrushFromTile(const Domain::Tile &tile,
                                          BrushPickMode mode,
                                          const Domain::Item *preferredItem,
                                          const ModeKey &) {
  const auto selection = resolveBrushFromTile(tile, mode, preferredItem);
  return selection.has_value() && selection_.applyResolvedSelection(*selection);
}

bool BrushController::selectResolvedBrush(
    const ResolvedBrushSelection &selection, const ModeKey &) {
  return selection_.applyResolvedSelection(selection);
}

std::optional<ResolvedBrushSelection>
BrushController::resolveBrushFromTile(const Domain::Tile &tile,
                                      BrushPickMode mode,
                                      const Domain::Item *preferredItem) const {
  return BrushTileResolver::resolveBrushFromTile(
      {.map = map_,
       .registry = selection_.getRegistry(),
       .builtins = builtins_.get()},
      tile, mode, preferredItem);
}

BrushCandidateList BrushController::resolveBrushesFromTile(
    const Domain::Tile &tile, BrushPickMode mode,
    const Domain::Item *preferredItem) const {
  return BrushTileResolver::resolveBrushesFromTile(
      {.map = map_,
       .registry = selection_.getRegistry(),
       .builtins = builtins_.get()},
      tile, mode, preferredItem);
}

std::vector<const IBrush *> BrushController::resolveGroundBrushesFromTile(
    const Domain::Tile &tile, const Domain::Item *preferredItem) const {
  return BrushTileResolver::resolveGroundBrushesFromTile(
      selection_.getRegistry(), tile, preferredItem);
}

bool BrushController::canRotateItemAt(const Domain::Position &pos,
                                      const Domain::Item *preferredItem) const {
  return TileActionOps::canRotateItemAt(makeTileActionContext(), pos,
                                        preferredItem);
}

bool BrushController::rotateItemAt(const Domain::Position &pos,
                                   const Domain::Item *preferredItem,
                                   bool backwards) {
  return TileActionOps::rotateItemAt(makeTileActionContext(), pos,
                                     preferredItem, backwards);
}

bool BrushController::rotateCreatureAt(const Domain::Position &pos,
                                       bool backwards) {
  return TileActionOps::rotateCreatureAt(makeTileActionContext(), pos,
                                         backwards);
}

bool BrushController::canSwitchDoorAt(const Domain::Position &pos,
                                      const Domain::Item *preferredItem) const {
  return TileActionOps::canSwitchDoorAt(makeTileActionContext(), pos,
                                        preferredItem);
}

bool BrushController::switchDoorAt(const Domain::Position &pos,
                                   const Domain::Item *preferredItem) {
  return TileActionOps::switchDoorAt(makeTileActionContext(), pos,
                                     preferredItem);
}

std::optional<bool>
BrushController::getDoorOpenStateAt(const Domain::Position &pos,
                                    const Domain::Item *preferredItem) const {
  return TileActionOps::getDoorOpenStateAt(makeTileActionContext(), pos,
                                           preferredItem);
}

bool BrushController::enterBucketMode(const ModeKey &,
                                      bool ignoreCtrlUntilReleased) {
  return bucket_.enterBucketMode(
      selection_, *builtins_, stroke_.isInStroke(), map_,
      ignoreCtrlUntilReleased, [this]() { stroke_.cancelWallPushPull(); });
}

bool BrushController::beginBucketHold(const ModeKey &) {
  return bucket_.beginHold(selection_, *builtins_, stroke_.isInStroke(), map_,
                           [this]() { stroke_.cancelWallPushPull(); });
}

BucketFillResult BrushController::confirmBucketAt(
    const Domain::Position &pos, uint32_t modifiers,
    std::span<const Domain::Position> explicitMask, uint16_t hoveredItemId) {
  return bucket_.confirmBucketAt(makeBucketExecContext(), selection_, pos,
                                 modifiers, explicitMask, hoveredItemId);
}

BucketFillResult BrushController::applyFillToSelection(
    std::span<const Domain::Position> selectionPositions) {
  return bucket_.applyFillToSelection(makeBucketExecContext(), selection_,
                                      *builtins_, selectionPositions);
}

std::optional<Core::CanvasCursorSpec>
BrushController::getActiveCursorSpec() const {
  if (auto bucketSpec = bucket_.getActiveCursorSpec(selection_)) {
    return bucketSpec;
  }
  if (stroke_.isWallPushPullActive()) {
    if (const auto badge = stroke_.getActiveCursorBadge()) {
      return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Move,
                                    .badgeText = badge->text,
                                    .badgeAccentArgb = badge->accentColorArgb};
    }
  }
  if (stroke_.isGeometricDragActive()) {
    if (const auto badge = stroke_.getActiveCursorBadge()) {
      return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Crosshair,
                                    .badgeText = badge->text,
                                    .badgeAccentArgb = badge->accentColorArgb};
    }
  }
  if (isPaintMode()) {
    return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Crosshair};
  }
  return std::nullopt;
}

std::optional<BrushCursorBadge> BrushController::getActiveCursorBadge() const {
  if (isBucketMode()) {
    if (const auto spec = bucket_.getActiveCursorSpec(selection_);
        spec.has_value() && !spec->badgeText.empty()) {
      return BrushCursorBadge{.text = spec->badgeText,
                              .accentColorArgb = spec->badgeAccentArgb};
    }
    return std::nullopt;
  }
  return stroke_.getActiveCursorBadge();
}

BrushBucketController::ExecutionContext
BrushController::makeBucketExecContext() {
  return {.map = map_,
          .history = historyManager_,
          .registry = selection_.getRegistry(),
          .settings = selection_.getBrushSettingsService(),
          .clientData = clientData_,
          .autoborderEngine = &stroke_.getAutoborderEngine(),
          .previewService = selection_.getPreviewService(),
          .onTilesMutated = &stroke_.getTilesMutatedCallback()};
}

TileActionOps::Context BrushController::makeTileActionContext() const {
  return {.map = map_,
          .history = historyManager_,
          .registry = selection_.getRegistry(),
          .clientData = clientData_,
          .settings = selection_.getBrushSettingsService(),
          .onTilesMutated = &stroke_.getTilesMutatedCallback()};
}

} // namespace MapEditor::Brushes
