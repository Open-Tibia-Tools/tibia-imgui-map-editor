#pragma once

#include "Brushes/BrushBucketController.h"
#include "Brushes/BrushDragShapes.h"
#include "Brushes/BrushPickTypes.h"
#include "Brushes/BrushSelectionState.h"
#include "Brushes/BrushStrokeSession.h"
#include "Brushes/BuiltinBrushSet.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/TileActionOps.h"
#include "Core/BrushModeKey.h"
#include "Core/CanvasToolTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MapEditor::Domain {
class IClientDataProvider;
class Item;
class ZoneToolRegistry;
struct MapBrushSessionState;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
namespace Selection {
class SelectionService;
}
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class BrushRegistry;
class IBrushPreviewFactory;
class IPreviewSession;

using TilesMutatedCallback =
    std::function<void(const std::vector<Domain::Position> &)>;
using SessionTilesMutatedCallback =
    std::function<void(uint64_t sessionId, const std::vector<Domain::Position> &)>;
using SessionStrokeCommittedCallback = std::function<void(uint64_t sessionId)>;

/**
 * Lean facade coordinating brush selection, tile resolution, active strokes,
 * bucket fills, tile actions, and built-in brushes across 6 collaborators.
 */
class BrushController {
public:
  using ModeKey = Core::BrushModeKey;

  BrushController();
  ~BrushController() noexcept;

  BrushController(const BrushController &) = delete;
  BrushController &operator=(const BrushController &) = delete;

  // === Initialization & Dependencies ===

  void initialize(Domain::ChunkedMap *map,
                  Domain::History::HistoryManager *historyManager,
                  Domain::IClientDataProvider *clientData,
                  uint64_t sessionId = 0);
  [[nodiscard]] uint64_t boundSessionId() const noexcept {
    return stroke_.boundSessionId();
  }
  void setBrushRegistry(BrushRegistry *registry);
  [[nodiscard]] const BrushRegistry *getBrushRegistry() const noexcept {
    return selection_.getRegistry();
  }
  [[nodiscard]] const BuiltinBrushSet *getBuiltinBrushSet() const noexcept {
    return builtins_.get();
  }
  void setTilesMutatedCallback(TilesMutatedCallback callback) {
    stroke_.setTilesMutatedCallback(std::move(callback));
  }
  void setSessionTilesMutatedCallback(SessionTilesMutatedCallback callback) {
    if (!callback) {
      stroke_.setTilesMutatedCallback(nullptr);
      return;
    }
    stroke_.setTilesMutatedCallback(
        [this, cb = std::move(callback)](
            const std::vector<Domain::Position> &positions) {
          cb(stroke_.boundSessionId(), positions);
        });
  }
  void setTilesVisualRollbackCallback(TilesMutatedCallback callback) {
    stroke_.setTilesVisualRollbackCallback(std::move(callback));
  }
  void setSessionTilesVisualRollbackCallback(
      SessionTilesMutatedCallback callback) {
    if (!callback) {
      stroke_.setTilesVisualRollbackCallback(nullptr);
      return;
    }
    stroke_.setTilesVisualRollbackCallback(
        [this, cb = std::move(callback)](
            const std::vector<Domain::Position> &positions) {
          cb(stroke_.boundSessionId(), positions);
        });
  }
  void setSessionStrokeCommittedCallback(
      SessionStrokeCommittedCallback callback) {
    if (!callback) {
      stroke_.setStrokeCommittedCallback(nullptr);
      return;
    }
    stroke_.setStrokeCommittedCallback(
        [this, cb = std::move(callback)]() { cb(stroke_.boundSessionId()); });
  }
  void setPreviewService(IPreviewSession *previewService) {
    selection_.setPreviewService(previewService);
  }
  void setPreviewFactory(IBrushPreviewFactory *factory) {
    selection_.setPreviewFactory(factory);
  }
  void setBrushSettingsService(IBrushSettings *service);
  [[nodiscard]] IBrushSettings *
  getBrushSettingsService() const noexcept {
    return selection_.getBrushSettingsService();
  }
  void setZoneToolRegistry(Domain::ZoneToolRegistry *registry) {
    builtins_->setZoneToolRegistry(registry);
  }
  void setSelectionService(
      const Services::Selection::SelectionService *selection) {
    bucket_.setSelectionService(selection);
  }

  // === Selection & Mode Control (Coordinator-gated via ModeKey) ===

  [[nodiscard]] IBrush *resolveMutableBrush(const IBrush *brush) noexcept;
  void setBrush(IBrush *brush, const ModeKey &) { selection_.setBrush(brush); }
  void switchToSelectTool(const ModeKey &) { selection_.switchToSelectTool(); }
  void forgetSelectedBrush(const ModeKey &) { selection_.forgetSelectedBrush(); }
  bool cancelTownTempleMode(const ModeKey &) {
    return selection_.cancelTownTempleMode();
  }
  void resetMapScopedBrushState(const ModeKey &) {
    bucket_.cancelBucketMode(selection_);
    selection_.resetMapScopedBrushState();
  }
  void saveMapScopedBrushState(Domain::MapBrushSessionState &out) const {
    selection_.saveMapScopedBrushState(out);
  }
  void restoreMapScopedBrushState(const Domain::MapBrushSessionState &state,
                                  const Domain::ChunkedMap *map,
                                  const ModeKey &) {
    bucket_.cancelBucketMode(selection_);
    selection_.restoreMapScopedBrushState(state, map);
  }
  bool setActiveTool(Core::CanvasBaseTool tool, const ModeKey &) {
    return selection_.setActiveTool(tool, stroke_.isInStroke());
  }
  bool toggleSelectionTool(const ModeKey &) {
    return selection_.toggleSelectionTool(stroke_.isInStroke());
  }

  void refreshPreviewProvider() { selection_.refreshPreviewProvider(); }
  void invalidatePreview() { selection_.invalidatePreview(); }

  [[nodiscard]] bool hasBrush() const noexcept {
    return selection_.getCurrentBrush() != nullptr;
  }
  [[nodiscard]] const IBrush *getCurrentBrush() const noexcept {
    return selection_.getCurrentBrush();
  }
  [[nodiscard]] const IBrush *getSelectedBrush() const noexcept {
    return selection_.getSelectedBrush();
  }
  [[nodiscard]] const IBrush *getActivePaintBrush() const noexcept {
    return selection_.getActivePaintBrush();
  }
  [[nodiscard]] const IBrush *getActiveBucketBrush() const noexcept {
    return selection_.getActiveBucketBrush();
  }
  [[nodiscard]] bool isCurrentBrush(const IBrush *brush) const noexcept {
    return getCurrentBrush() == brush;
  }
  [[nodiscard]] Core::CanvasBaseTool getActiveTool() const noexcept {
    return selection_.getActiveTool();
  }
  [[nodiscard]] bool isSelectMode() const noexcept {
    return selection_.isSelectMode();
  }
  [[nodiscard]] bool isPaintMode() const noexcept {
    return selection_.isPaintMode();
  }
  [[nodiscard]] bool isBucketMode() const noexcept {
    return selection_.isBucketMode();
  }
  [[nodiscard]] std::optional<uint32_t> getCurrentItemId() const {
    return selection_.getCurrentItemId();
  }

  // === Tile-to-Brush Resolution ===

  bool selectBrushFromTile(const Domain::Tile &tile, BrushPickMode mode,
                           const Domain::Item *preferredItem,
                           const ModeKey &);
  bool selectResolvedBrush(const ResolvedBrushSelection &selection,
                           const ModeKey &);
  [[nodiscard]] std::optional<ResolvedBrushSelection>
  resolveBrushFromTile(const Domain::Tile &tile,
                       BrushPickMode mode = BrushPickMode::Smart,
                       const Domain::Item *preferredItem = nullptr) const;
  [[nodiscard]] BrushCandidateList
  resolveBrushesFromTile(const Domain::Tile &tile, BrushPickMode mode,
                         const Domain::Item *preferredItem = nullptr) const;
  [[nodiscard]] std::vector<IBrush *> resolveGroundBrushesFromTile(
      const Domain::Tile &tile,
      const Domain::Item *preferredItem = nullptr) const;

  // === Tile Actions (Rotate / Switch Door) ===

  [[nodiscard]] bool
  canRotateItemAt(const Domain::Position &pos,
                  const Domain::Item *preferredItem = nullptr) const;
  bool rotateItemAt(const Domain::Position &pos,
                    const Domain::Item *preferredItem = nullptr,
                    bool backwards = false);
  bool rotateCreatureAt(const Domain::Position &pos, bool backwards = false);
  [[nodiscard]] bool
  canSwitchDoorAt(const Domain::Position &pos,
                  const Domain::Item *preferredItem = nullptr) const;
  bool switchDoorAt(const Domain::Position &pos,
                    const Domain::Item *preferredItem = nullptr);
  [[nodiscard]] std::optional<bool>
  getDoorOpenStateAt(const Domain::Position &pos,
                     const Domain::Item *preferredItem = nullptr) const;

  // === Bucket Mode & Flood Fill ===

  [[nodiscard]] bool isBucketHoldActive() const noexcept {
    return bucket_.isHoldActive();
  }
  [[nodiscard]] uint32_t
  resolveEffectiveBucketModifiers(uint32_t rawModifiers) noexcept {
    return bucket_.resolveEffectiveModifiers(rawModifiers);
  }
  void setBucketCursorHint(const std::optional<Core::CanvasCursorSpec> &spec) {
    bucket_.setCursorHint(spec);
  }
  void clearBucketCursorHint() noexcept { bucket_.clearCursorHint(); }
  [[nodiscard]] std::string_view getBucketCursorBadge() const noexcept {
    return bucket_.getBucketCursorBadge();
  }
  [[nodiscard]] bool canUseBucketForCurrentBrush() const {
    return bucket_.canFillBrush(selection_.getSelectedBrush());
  }
  [[nodiscard]] bool canFillBrush(const IBrush *brush) const {
    return bucket_.canFillBrush(brush);
  }
  [[nodiscard]] const IBrush *getEffectiveBrushForFill() const {
    return bucket_.getEffectiveBrushForFill(selection_, *builtins_,
                                            selection_.getRegistry());
  }
  bool enterBucketMode(const ModeKey &, bool ignoreCtrlUntilReleased = false);
  bool beginBucketHold(const ModeKey &);
  void endBucketHold(const ModeKey &) { bucket_.endHold(selection_); }
  void cancelBucketMode(const ModeKey &) { bucket_.cancelBucketMode(selection_); }
  [[nodiscard]] BucketFillResult
  confirmBucketAt(const Domain::Position &pos, uint32_t modifiers = 0,
                  std::span<const Domain::Position> explicitMask = {},
                  uint16_t hoveredItemId = 0);
  [[nodiscard]] BucketFillResult
  applyFillToSelection(std::span<const Domain::Position> selectionPositions);

  // === Painting, Erasing & Strokes ===

  bool applyBrush(const Domain::Position &pos, uint32_t modifiers = 0) {
    return stroke_.applyBrush(pos, modifiers);
  }
  bool eraseBrush(const Domain::Position &pos, uint32_t modifiers = 0) {
    return stroke_.eraseBrush(pos, modifiers);
  }
  void beginStroke(uint32_t modifiers = 0, bool eraseMode = false) {
    stroke_.beginStroke(modifiers, eraseMode);
  }
  void continueStroke(const Domain::Position &pos) {
    stroke_.continueStroke(pos);
  }
  void updateStrokeModifiers(uint32_t modifiers) {
    stroke_.updateStrokeModifiers(modifiers);
  }
  bool endStroke(std::optional<bool> releaseEraseMode = std::nullopt) {
    return stroke_.endStroke(releaseEraseMode);
  }
  void cancelStroke() { stroke_.cancelStroke(); }
  [[nodiscard]] bool isInStroke() const noexcept { return stroke_.isInStroke(); }
  [[nodiscard]] bool isStrokeEraseMode() const noexcept {
    return stroke_.isStrokeEraseMode();
  }
  [[nodiscard]] bool isWallPushPullActive() const noexcept {
    return stroke_.isWallPushPullActive();
  }
  [[nodiscard]] bool isGeometricDragActive() const noexcept {
    return stroke_.isGeometricDragActive();
  }
  [[nodiscard]] uint32_t getLatchedStrokeModifiers() const noexcept {
    return stroke_.getLatchedStrokeModifiers();
  }
  [[nodiscard]] bool usesPreciseMutationNotifications() const noexcept {
    return hasBrush() && static_cast<bool>(stroke_.getTilesMutatedCallback());
  }
  [[nodiscard]] bool mapUsesSplitSpawns() const noexcept {
    return map_ && map_->getFormatProfile().usesSplitSpawns();
  }

  // === Cursor, Variations, Seed & Brush Settings ===

  [[nodiscard]] std::optional<Core::CanvasCursorSpec>
  getActiveCursorSpec() const;
  [[nodiscard]] std::optional<BrushCursorBadge> getActiveCursorBadge() const;

  void rerollDoodadPreview() { selection_.rerollDoodadPreview(); }
  [[nodiscard]] bool isSeedSteppingActive() const noexcept {
    return stroke_.isSeedSteppingActive();
  }
  [[nodiscard]] bool canStepPreviewSeedBack() const noexcept {
    return stroke_.canStepPreviewSeedBack();
  }
  bool stepPreviewSeed(int delta) { return stroke_.stepPreviewSeed(delta); }
  void cycleBrushVariation(int delta) { selection_.cycleBrushVariation(delta); }
  void cycleDoodadVariantInPlace(int delta) {
    selection_.cycleDoodadVariantInPlace(delta);
  }
  void setBrushVariation(int variation) {
    selection_.setBrushVariation(variation);
  }
  void setBrushThickness(float thickness) {
    selection_.setBrushThickness(thickness);
  }
  [[nodiscard]] float getBrushThickness() const {
    return selection_.getBrushThickness();
  }
  void adjustBrushSize(int delta) { selection_.adjustBrushSize(delta); }
  void stepBrushSize(int delta) { selection_.stepBrushSize(delta); }
  void toggleAutoBorder() { selection_.toggleAutoBorder(); }

  // === Built-in Brush Accessors ===

  SpawnBrush *getSpawnBrush() { return builtins_->spawn(); }
  SpawnBrush *getNpcSpawnBrush() { return builtins_->npcSpawn(); }
  FlagBrush *getPZBrush() { return builtins_->pz(); }
  FlagBrush *getNoPvpBrush() { return builtins_->noPvp(); }
  FlagBrush *getNoLogoutBrush() { return builtins_->noLogout(); }
  FlagBrush *getPvpZoneBrush() { return builtins_->pvpZone(); }
  EraserBrush *getEraserBrush() { return builtins_->eraser(); }
  HouseBrush *getHouseBrush() { return builtins_->house(); }
  HouseExitBrush *getHouseExitBrush() { return builtins_->houseExit(); }
  WaypointBrush *getWaypointBrush() { return builtins_->waypoint(); }
  TownTempleBrush *getTownTempleBrush() { return builtins_->townTemple(); }
  const TownTempleBrush *getTownTempleBrush() const {
    return builtins_->townTemple();
  }
  ZoneBrush *getZoneBrush() { return builtins_->zone(); }
  const ZoneBrush *getZoneBrush() const { return builtins_->zone(); }
  OptionalBorderBrush *getOptionalBorderBrush() {
    return builtins_->optionalBorder();
  }
  DoorBrush *getNormalDoorBrush() { return builtins_->normalDoor(); }
  DoorBrush *getNormalAltDoorBrush() { return builtins_->normalAltDoor(); }
  DoorBrush *getLockedDoorBrush() { return builtins_->lockedDoor(); }
  DoorBrush *getQuestDoorBrush() { return builtins_->questDoor(); }
  DoorBrush *getMagicDoorBrush() { return builtins_->magicDoor(); }
  DoorBrush *getArchwayBrush() { return builtins_->archway(); }
  DoorBrush *getWindowBrush() { return builtins_->window(); }
  DoorBrush *getHatchWindowBrush() { return builtins_->hatchWindow(); }

private:
  [[nodiscard]] BrushBucketController::ExecutionContext makeBucketExecContext();
  [[nodiscard]] TileActionOps::Context makeTileActionContext() const;

  Domain::ChunkedMap *map_ = nullptr;
  Domain::History::HistoryManager *historyManager_ = nullptr;
  Domain::IClientDataProvider *clientData_ = nullptr;
  uint64_t settingsListenerId_ = 0;

  std::unique_ptr<BuiltinBrushSet> builtins_;
  BrushSelectionState selection_;
  BrushBucketController bucket_;
  BrushStrokeSession stroke_;
};

} // namespace MapEditor::Brushes
