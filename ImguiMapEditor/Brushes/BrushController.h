#pragma once
#include "Brushes/BrushDragShapes.h"
#include "Brushes/BrushPickTypes.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/DoodadSeedHistory.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Brushes/Types/TownTempleBrush.h"
#include "Brushes/Types/WaypointBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Core/CanvasToolTypes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Position.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

namespace MapEditor::Brushes {
class DoodadBrush;
class BrushRegistry;
}

namespace MapEditor::Domain {
class Item;
struct MapBrushSessionState;
}

namespace MapEditor::Services {
class ClientDataService;
class BrushSettingsService;
class ZoneToolRegistry;
namespace Preview {
class PreviewService;
class BrushPreviewFactory;
}
namespace Map::Fill {
class FillStrategyRegistry;
}
namespace Selection {
class SelectionService;
}
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

// Callback type for notifying when brush becomes active (to clear selection)
using OnBrushActivatedCallback = std::function<void()>;
using TilesMutatedCallback =
    std::function<void(const std::vector<Domain::Position> &)>;

/**
 * Controls brush selection and application.
 *
 * Supports all brush types via IBrush interface.
 * Uses BrushPreviewFactory to create preview providers.
 */
class BrushController {
public:
  BrushController() noexcept = default;
  ~BrushController();

  // Non-copyable
  BrushController(const BrushController &) = delete;
  BrushController &operator=(const BrushController &) = delete;

  /**
   * Initialize with required dependencies.
   * @param map The map to operate on
   * @param historyManager The history manager for undo/redo
   * @param clientData Client data service for item type lookup
   */
  void initialize(Domain::ChunkedMap *map,
                  Domain::History::HistoryManager *historyManager,
                  Services::ClientDataService *clientData);

  void setBrushRegistry(BrushRegistry *registry);
  [[nodiscard]] const BrushRegistry *getBrushRegistry() const {
    return registry_;
  }
  void setBrush(IBrush *brush);
  void setOnBrushActivatedCallback(OnBrushActivatedCallback callback) {
    onBrushActivated_ = std::move(callback);
  }
  void setTilesMutatedCallback(TilesMutatedCallback callback) {
    onTilesMutated_ = std::move(callback);
  }
  void clearBrush();
  bool cancelTownTempleMode();
  void resetMapScopedBrushState();
  void saveMapScopedBrushState(Domain::MapBrushSessionState &out) const;
  void restoreMapScopedBrushState(const Domain::MapBrushSessionState &state,
                                  const Domain::ChunkedMap *map);
  bool toggleSelectionTool();
  bool canRotateItemAt(const Domain::Position &pos,
                       const Domain::Item *preferredItem = nullptr) const;
  bool rotateItemAt(const Domain::Position &pos,
                    const Domain::Item *preferredItem = nullptr,
                    bool backwards = false);
  bool canSwitchDoorAt(const Domain::Position &pos,
                       const Domain::Item *preferredItem = nullptr) const;
  bool switchDoorAt(const Domain::Position &pos,
                    const Domain::Item *preferredItem = nullptr);
  bool usesPreciseMutationNotifications() const;
  std::optional<bool>
  getDoorOpenStateAt(const Domain::Position &pos,
                     const Domain::Item *preferredItem = nullptr) const;

  /** Set preview service / factory for brush preview updates. */
  void setPreviewService(Services::Preview::PreviewService *previewService);
  void setPreviewFactory(Services::Preview::BrushPreviewFactory *factory) {
    previewFactory_ = factory;
  }
  void refreshPreviewProvider();
  void invalidatePreview();
  bool hasBrush() const { return currentBrush_ != nullptr; }
  const IBrush *getCurrentBrush() const { return currentBrush_; }
  /** Resolve and activate a brush from already-painted tile content. */
  bool selectBrushFromTile(const Domain::Tile &tile,
                           BrushPickMode mode = BrushPickMode::Smart,
                           const Domain::Item *preferredItem = nullptr);
  /** Resolve brush from painted tile content without mutating selection state. */
  std::optional<ResolvedBrushSelection>
  resolveBrushFromTile(const Domain::Tile &tile,
                       BrushPickMode mode = BrushPickMode::Smart,
                       const Domain::Item *preferredItem = nullptr) const;
  [[nodiscard]] bool
  canSelectBrushFromTile(const Domain::Tile &tile,
                         BrushPickMode mode = BrushPickMode::Smart,
                         const Domain::Item *preferredItem = nullptr) const {
    return resolveBrushFromTile(tile, mode, preferredItem).has_value();
  }
  /** Resolve all GroundBrush candidates associated with a tile (ground + borders). */
  [[nodiscard]] std::vector<IBrush *>
  resolveGroundBrushesFromTile(const Domain::Tile &tile,
                               const Domain::Item *preferredItem = nullptr) const;
  /** Get the current brush item ID (for RAW brush compatibility). */
  std::optional<uint32_t> getCurrentItemId() const;

  /**
   * Apply the current brush at a position.
   * Uses IBrush::draw() internally.
   * @param pos Position to apply brush
   * @return true if brush was applied
   */
  bool applyBrush(const Domain::Position &pos);
  bool applyBrush(const Domain::Position &pos, uint32_t modifiers);
  void setFillStrategyRegistry(
      const Services::Map::Fill::FillStrategyRegistry *registry);
  void setSelectionService(
      const Services::Selection::SelectionService *selection);
  [[nodiscard]] Core::CanvasBaseTool getActiveTool() const noexcept {
    return activeTool_;
  }
  [[nodiscard]] bool isBucketModeActive() const noexcept {
    return activeTool_ == Core::CanvasBaseTool::Bucket;
  }
  [[nodiscard]] bool isBucketHoldActive() const noexcept {
    return bucketHoldActive_;
  }
  [[nodiscard]] bool isIgnoringBucketCtrlUntilReleased() const noexcept {
    return bucketIgnoreCtrlUntilReleased_;
  }
  [[nodiscard]] uint32_t
  resolveEffectiveBucketModifiers(uint32_t rawModifiers) noexcept;
  void setBucketCursorHint(const std::optional<Core::CanvasCursorSpec> &spec);
  void clearBucketCursorHint() noexcept;
  [[nodiscard]] bool canUseBucketForCurrentBrush() const;
  [[nodiscard]] bool canFillBrush(const IBrush *brush) const;
  [[nodiscard]] bool canRestoreLastBrush() const noexcept;
  [[nodiscard]] const IBrush *getEffectiveBrushForFill() const;
  bool setActiveTool(Core::CanvasBaseTool tool);
  bool toggleBucketMode(bool ignoreCtrlUntilReleased = false);
  bool beginBucketHold();
  void endBucketHold();
  bool confirmBucketAt(const Domain::Position &pos, uint32_t modifiers = 0,
                       bool *outCapped = nullptr,
                       std::span<const Domain::Position> explicitMask = {},
                       std::string *outCapWarning = nullptr,
                       uint16_t hoveredItemId = 0);
  void cancelBucketMode();
  bool applyFillToSelection(
      std::span<const Domain::Position> selectionPositions,
      bool *outCapped = nullptr, std::string *outSummary = nullptr);
  [[nodiscard]] bool isWallPushPullActive() const noexcept;
  [[nodiscard]] std::optional<Core::CanvasCursorSpec>
  getActiveCursorSpec() const;
  [[nodiscard]] std::optional<BrushCursorBadge> getActiveCursorBadge() const;

  /**
   * Erase at a position using current brush.
   * Uses IBrush::undraw() internally.
   * @param pos Position to erase
   * @return true if erase was performed
   */
  bool eraseBrush(const Domain::Position &pos);
  bool eraseBrush(const Domain::Position &pos, uint32_t modifiers);

  /**
   * Start a new brush stroke (for drag operations).
   * Call endStroke() when drag completes.
   */
  void beginStroke();
  void beginStroke(uint32_t modifiers);
  void beginStroke(uint32_t modifiers, bool eraseMode);

  /**
   * Add a position to the current stroke.
   */
  void continueStroke(const Domain::Position &pos);
  void updateStrokeModifiers(uint32_t modifiers);
  bool endStroke(std::optional<uint32_t> releaseModifiers = std::nullopt,
                 std::optional<bool> releaseEraseMode = std::nullopt);
  void cancelStroke();
  bool refreshCurrentBrush();
  void rerollDoodadPreview();
  [[nodiscard]] bool isSeedSteppingActive() const noexcept;
  [[nodiscard]] bool canStepPreviewSeedBack() const noexcept;
  bool stepPreviewSeed(int delta);
  void cycleBrushVariation(int delta);
  void cycleDoodadVariantInPlace(int delta);
  int getBrushVariation() const { return variation_; }
  void setBrushVariation(int variation);
  void setBrushThickness(float thickness);
  float getBrushThickness() const;

  void adjustBrushSize(int delta);
  void stepBrushSize(int delta);
  void toggleAutoBorder();
  bool storeBrushSlot(size_t slot);
  bool recallBrushSlot(size_t slot);

  /** Check if currently in a stroke. */
  [[nodiscard]] bool isInStroke() const { return strokeActive_; }
  [[nodiscard]] bool isStrokeEraseMode() const { return strokeEraseMode_; }
  bool mapUsesSplitSpawns() const noexcept {
    return map_ && map_->getFormatProfile().usesSplitSpawns();
  }
  static constexpr int MIN_BRUSH_SIZE = 1;
  static constexpr int MAX_BRUSH_SIZE = 11;
  int getBrushSize() const { return brushSize_; }
  void setBrushSize(int size) {
    brushSize_ = std::clamp(size, MIN_BRUSH_SIZE, MAX_BRUSH_SIZE);
  }
  void setBrushSettingsService(Services::BrushSettingsService *service);
  Services::BrushSettingsService *getBrushSettingsService() const {
    return brushSettingsService_;
  }
  void activateSpawnBrush();
  SpawnBrush *getSpawnBrush() { return &spawnBrush_; }
  void activatePZBrush() { setBrush(&pzBrush_); }
  void activateNoPvpBrush() { setBrush(&noPvpBrush_); }
  void activateNoLogoutBrush() { setBrush(&noLogoutBrush_); }
  void activatePvpZoneBrush() { setBrush(&pvpZoneBrush_); }

  FlagBrush *getPZBrush() { return &pzBrush_; }
  FlagBrush *getNoPvpBrush() { return &noPvpBrush_; }
  FlagBrush *getNoLogoutBrush() { return &noLogoutBrush_; }
  FlagBrush *getPvpZoneBrush() { return &pvpZoneBrush_; }

  void activateEraserBrush() { setBrush(&eraserBrush_); }
  EraserBrush *getEraserBrush() { return &eraserBrush_; }

  void activateHouseBrush() { setBrush(&houseBrush_); }
  HouseBrush *getHouseBrush() { return &houseBrush_; }

  void activateHouseExitBrush() { setBrush(&houseExitBrush_); }
  HouseExitBrush *getHouseExitBrush() { return &houseExitBrush_; }

  void activateWaypointBrush() { setBrush(&waypointBrush_); }
  WaypointBrush *getWaypointBrush() { return &waypointBrush_; }

  void activateTownTempleBrush() { setBrush(&townTempleBrush_); }
  TownTempleBrush *getTownTempleBrush() { return &townTempleBrush_; }
  const TownTempleBrush *getTownTempleBrush() const {
    return &townTempleBrush_;
  }

  void setZoneToolRegistry(Services::ZoneToolRegistry *registry);
  void activateZoneBrush() { setBrush(&zoneBrush_); }
  ZoneBrush *getZoneBrush() { return &zoneBrush_; }
  const ZoneBrush *getZoneBrush() const { return &zoneBrush_; }

  void activateOptionalBorderBrush() { setBrush(&optionalBorderBrush_); }
  OptionalBorderBrush *getOptionalBorderBrush() {
    return &optionalBorderBrush_;
  }

  void activateNormalDoorBrush();
  void activateLockedDoorBrush();
  void activateQuestDoorBrush();
  void activateMagicDoorBrush();
  void activateArchwayBrush();
  void activateWindowBrush();
  void activateHatchWindowBrush();
  void activateNormalAltDoorBrush();

  DoorBrush *getNormalDoorBrush() { return normalDoorBrush_.get(); }
  DoorBrush *getNormalAltDoorBrush() { return normalAltDoorBrush_.get(); }
  DoorBrush *getLockedDoorBrush() { return lockedDoorBrush_.get(); }
  DoorBrush *getQuestDoorBrush() { return questDoorBrush_.get(); }
  DoorBrush *getMagicDoorBrush() { return magicDoorBrush_.get(); }
  DoorBrush *getArchwayBrush() { return archwayBrush_.get(); }
  DoorBrush *getWindowBrush() { return windowBrush_.get(); }
  DoorBrush *getHatchWindowBrush() { return hatchWindowBrush_.get(); }

  [[nodiscard]] bool isCurrentBrush(const IBrush *brush) const {
    return currentBrush_ == brush;
  }

private:
  Domain::ChunkedMap *map_ = nullptr;
  Domain::History::HistoryManager *historyManager_ = nullptr;
  Services::ClientDataService *clientData_ = nullptr;
  BrushRegistry *registry_ = nullptr;

  // Unified brush pointer
  IBrush *currentBrush_ = nullptr;
  std::string currentBrushName_;

  // Callback when brush is activated
  OnBrushActivatedCallback onBrushActivated_;
  bool suppressBrushActivatedCallback_ = false;
  TilesMutatedCallback onTilesMutated_;

  // Preview service for brush preview updates
  Services::Preview::PreviewService *previewService_ = nullptr;

  // Preview factory for creating preview providers
  Services::Preview::BrushPreviewFactory *previewFactory_ = nullptr;

  // Brush size (radius) - fallback if no BrushSettingsService
  int brushSize_ = 1;

  // Brush settings service for size/shape calculations
  Services::BrushSettingsService *brushSettingsService_ = nullptr;

  // Owned spawn brush instance
  SpawnBrush spawnBrush_;

  // Flag brush instances (one per flag type)
  FlagBrush pzBrush_{Domain::TileFlag::ProtectionZone, "PZ"};
  FlagBrush noPvpBrush_{Domain::TileFlag::NoPvp, "NoPvP"};
  FlagBrush noLogoutBrush_{Domain::TileFlag::NoLogout, "NoLogout"};
  FlagBrush pvpZoneBrush_{Domain::TileFlag::PvpZone, "PvPZone"};

  // Eraser brush instance
  EraserBrush eraserBrush_;

  // House brush instance
  HouseBrush houseBrush_;
  HouseExitBrush houseExitBrush_;

  // Waypoint / TownTemple / Zone brush instances
  WaypointBrush waypointBrush_;
  TownTempleBrush townTempleBrush_;
  ZoneBrush zoneBrush_;
  OptionalBorderBrush optionalBorderBrush_;
  std::unique_ptr<DoorBrush> normalDoorBrush_;
  std::unique_ptr<DoorBrush> normalAltDoorBrush_;
  std::unique_ptr<DoorBrush> lockedDoorBrush_;
  std::unique_ptr<DoorBrush> questDoorBrush_;
  std::unique_ptr<DoorBrush> magicDoorBrush_;
  std::unique_ptr<DoorBrush> archwayBrush_;
  std::unique_ptr<DoorBrush> windowBrush_;
  std::unique_ptr<DoorBrush> hatchWindowBrush_;

  Services::Autoborder::AutoborderEngine autoborderEngine_;

  // Simple flag for stroke tracking (HistoryManager handles actual undo)
  bool strokeActive_ = false;
  bool strokeEraseMode_ = false;
  int variation_ = 0;
  uint32_t strokeModifiers_ = 0;

  std::array<std::optional<ResolvedBrushSelection>, 10> brushHotkeys_{};

  // Track positions painted in current stroke (to avoid duplicates)
  struct PositionHash {
    size_t operator()(const std::tuple<int32_t, int32_t, int16_t> &p) const {
      const uint64_t x = static_cast<uint64_t>(std::get<0>(p)) & 0xFFFFF;
      const uint64_t y = static_cast<uint64_t>(std::get<1>(p)) & 0xFFFFF;
      const uint64_t z = static_cast<uint64_t>(std::get<2>(p)) & 0xFFFF;
      return std::hash<uint64_t>()(x | (y << 20) | (z << 40));
    }
  };
  std::unordered_set<std::tuple<int32_t, int32_t, int16_t>, PositionHash>
      paintedPositions_;
  std::unordered_set<std::tuple<int32_t, int32_t, int16_t>, PositionHash>
      visitedStrokeCenters_;
  std::unordered_map<const DoodadBrush *, DoodadSeedHistory>
      doodadSeedHistories_;
  uint64_t doodadSeedRegistryClearEpoch_ = 0;
  DoodadSeedHistory &seedHistoryFor(const DoodadBrush *brush);
  void cycleDoodadBrushVariation(int delta);

  // Track last position within current stroke for line interpolation
  std::optional<Domain::Position> lastStrokePos_;

  // Helper: get all positions on line between two points (Bresenham)
  std::vector<Domain::Position>
  getLinePositions(const Domain::Position &from,
                   const Domain::Position &to) const;

  enum class BrushActionFamily : uint8_t {
    GroundLike,
    WallLike,
    DoorLike,
    DoodadLike,
    PointLike,
    SpawnRect,
    GeometricDrag,
  };
  BrushActionFamily getActionFamily() const;
  static bool isSingleTileHistoryBrush(const IBrush *brush) noexcept;

  bool paintRecordedPosition(const Domain::Position &pos, uint32_t modifiers,
                             bool specialAction = false);
  bool paintRecordedPositions(
      std::span<const Domain::Position> positions, uint32_t modifiers,
      bool specialAction = false,
      std::optional<Domain::Position> anchorPos = std::nullopt);
  void eraseRecordedPosition(const Domain::Position &pos);
  bool eraseRecordedPositions(std::span<const Domain::Position> positions);
  void populateStrokeScope(
      Services::Autoborder::PlacementIntent &intent) const;
  [[nodiscard]] bool applyStructureProtectionFilter(
      Services::Autoborder::PlacementIntent &intent) const;
  void applyWallLikeBatch(std::vector<Domain::Position> batch,
                          const Domain::Position &anchor, bool protectWalls,
                          bool protectMountains, uint32_t previewSeed);
  [[nodiscard]] uint32_t buildDirectDrawSeed(
      const Services::Autoborder::PlacementIntent &intent) const noexcept;
  bool applyDirectDrawBatch(Services::Autoborder::PlacementIntent &intent);
  bool applyDirectEraseTile(const Domain::Position &pos, const DrawContext &ctx,
                            std::vector<Domain::Position> &outDirty);
  [[nodiscard]] std::vector<Domain::Position>
  getBrushPositionsForCenter(const Domain::Position &center) const;
  [[nodiscard]] std::vector<Domain::Position>
  getPaintedStrokePositions() const;
  void paintExpandedCenter(const Domain::Position &center, uint32_t modifiers);
  void eraseExpandedCenter(const Domain::Position &center);
  void continueGroundLikeStroke(const Domain::Position &pos);
  [[nodiscard]] bool
  isBorderArtActive(uint32_t modifiers, bool eraseMode,
                    bool ignoreGeometricDrag = false) const noexcept;
  [[nodiscard]] bool isSmartAutoFeatherActive(uint32_t modifiers,
                                              bool eraseMode) const noexcept;
  void paintBorderArtClick(const Domain::Position &center, uint32_t modifiers);
  void continueBorderArtStroke(const Domain::Position &pos);
  void continueSmartAutoFeatherStroke(const Domain::Position &pos);
  void resetBorderArtStrokeState();
  void maybeRerollFeatheringSeed(bool eraseMode, uint32_t modifiers);
  void continueWallLikeStroke(const Domain::Position &pos);
  void continueDoorLikeStroke(const Domain::Position &pos);
  void continueDoodadLikeStroke(const Domain::Position &pos);
  void continuePointLikeStroke(const Domain::Position &pos);
  void continueSpawnRectStroke(const Domain::Position &pos);
  bool finishSpawnRectStroke();
  void continueGeometricDragStroke(const Domain::Position &pos);
  bool finishGeometricDragStroke();
  void paintDoodadRecordedPosition(const Domain::Position &pos,
                                   uint32_t modifiers);
  void eraseDoodadRecordedPosition(const Domain::Position &pos,
                                   uint32_t modifiers);

  // Paint tile using current brush
  DrawContext createDrawContext(uint32_t modifiers,
                                bool specialAction = false) const;
  void paintTileDirect(const Domain::Position &pos, uint32_t modifiers,
                       bool specialAction = false);
  void notifyTilesMutated(const std::vector<Domain::Position> &positions) const;
  void recordSpecialBrushBefore(const Domain::Position &pos, bool eraseMode);
  void finishSpecialBrushAfter(bool mutated);
  void resetStrokeState();
  [[nodiscard]] ResolvedBrushSelection captureCurrentSelection() const;
  bool applyResolvedSelection(const ResolvedBrushSelection &selection);
  bool restoreLastBrush();
  DoorBrush *getDoorBrushForType(DoorType type) const;
  std::optional<ResolvedBrushSelection> lastBrushSelection_;
  std::optional<ResolvedBrushSelection> townTempleReturnSelection_;
  uint64_t lastBrushRegistryClearEpoch_ = 0;
  uint64_t settingsListenerId_ = 0;

  // Brush resolution helper methods
  std::optional<ResolvedBrushSelection>
  makeSelection(const IBrush *brush, BrushPickMode selectionMode,
                std::string displayName = {}) const;
  std::optional<ResolvedBrushSelection>
  selectFlagBrush(Domain::TileFlag flag) const;
  std::optional<ResolvedBrushSelection>
  selectBrushById(BrushId brushId, BrushPickMode selectionMode) const;
  std::optional<ResolvedBrushSelection>
  selectPreferredBrushByType(BrushType type, BrushPickMode selectionMode,
                             const Domain::Item *preferredItem,
                             bool collectionOnly = false) const;
  std::optional<ResolvedBrushSelection>
  selectDoorBrush(const Domain::Tile &tile,
                  const Domain::Item *preferredItem) const;
  std::optional<ResolvedBrushSelection>
  selectBorderBrush(const Domain::Tile &tile,
                    const Domain::Item *preferredItem) const;
  std::optional<ResolvedBrushSelection>
  selectGroundBrush(const Domain::Tile &tile) const;
  std::optional<ResolvedBrushSelection>
  selectRawBrush(const Domain::Tile &tile,
                 const Domain::Item *preferredItem) const;
  std::optional<ResolvedBrushSelection>
  selectHouseExitBrush(const Domain::Tile &tile) const;
  std::optional<ResolvedBrushSelection>
  selectWaypointBrush(const Domain::Tile &tile) const;
  std::optional<ResolvedBrushSelection>
  selectOptionalBorderBrush(const Domain::Tile &tile) const;
  std::optional<ResolvedBrushSelection>
  selectCollectionBrush(const Domain::Tile &tile,
                        const Domain::Item *preferredItem) const;
  std::optional<ResolvedBrushSelection>
  selectSpecificMode(const Domain::Tile &tile, BrushPickMode pickMode,
                     const Domain::Item *preferredItem) const;

  // Alt-replace state for GroundBrush (per-stroke)
  mutable DrawContext::AltGroundReplaceState altReplaceState_;
  struct BorderArtStrokeState;
  struct BorderArtStrokeDeleter {
    void operator()(BorderArtStrokeState *ptr) const noexcept;
  };
  std::unique_ptr<BorderArtStrokeState, BorderArtStrokeDeleter>
      borderArtStroke_;
  struct WallHollowStrokeState;
  struct WallHollowStrokeDeleter {
    void operator()(WallHollowStrokeState *ptr) const noexcept;
  };
  std::unique_ptr<WallHollowStrokeState, WallHollowStrokeDeleter>
      wallHollowStroke_;
  void resetWallHollowStrokeState();
  bool continueWallHollowUnionStroke(
      const std::vector<Domain::Position> &linePositions,
      const Domain::Position &pos);
  struct WallUxState;
  struct WallUxDeleter {
    void operator()(WallUxState *ptr) const noexcept;
  };
  mutable std::unique_ptr<WallUxState, WallUxDeleter> wallUx_;
  WallUxState &ensureWallUxState() const;
  bool beginWallPushPullCandidate(uint32_t modifiers, bool eraseMode);
  void continueWallPushPullStroke(const Domain::Position &pos);
  bool finishWallPushPullStroke();
  void cancelWallPushPullStroke();
  void refreshActiveWallPushPullPreview();
  const Services::Map::Fill::FillStrategyRegistry &ensureFillRegistry() const;
  bool restoreLastBrushForTool(Core::CanvasBaseTool targetTool);
  Core::CanvasBaseTool activeTool_ = Core::CanvasBaseTool::Select;
  Core::CanvasBaseTool lastPaintOrBucketTool_ = Core::CanvasBaseTool::Paint;
  bool bucketHoldActive_ = false;
  bool bucketIgnoreCtrlUntilReleased_ = false;
  Core::CanvasBaseTool bucketHoldReturnTool_ = Core::CanvasBaseTool::Paint;
  const Services::Map::Fill::FillStrategyRegistry *fillRegistry_ = nullptr;
  struct FillRegistryDeleter {
    void operator()(Services::Map::Fill::FillStrategyRegistry *ptr) const noexcept;
  };
  mutable std::unique_ptr<Services::Map::Fill::FillStrategyRegistry,
                          FillRegistryDeleter>
      ownedFillRegistry_;
  const Services::Selection::SelectionService *selectionService_ = nullptr;
  std::optional<Core::CanvasCursorSpec> bucketCursorSpec_;
  std::optional<Domain::Position> spawnDragStart_;
  std::optional<Domain::Position> spawnDragCurrent_;
  bool geometricDragActive_ = false;
  std::optional<Domain::Position> geometricDragStart_;
  std::optional<Domain::Position> geometricDragCurrent_;
};

} // namespace MapEditor::Brushes
