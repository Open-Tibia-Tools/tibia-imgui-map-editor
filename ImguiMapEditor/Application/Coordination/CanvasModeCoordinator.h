#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Core/BrushModeKey.h"
#include "Core/CanvasToolTypes.h"
#include "Core/ICanvasModeService.h"
#include <functional>

namespace MapEditor::Brushes {
class BrushController;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
struct MapBrushSessionState;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::AppLogic {

class MapTabManager;

/**
 * Single authority for canvas tool/mode transitions, persistent overrides
 * (Magic Wand toggle), SelectionService clearing policy, and layered Escape
 * unwinding across BrushController and session callbacks.
 */
class CanvasModeCoordinator final : public Core::ICanvasModeService {
public:
  struct SessionModeCallbacks {
    std::function<bool()> isPasting;
    std::function<void()> cancelPaste;
    std::function<bool()> hasSelection;
    std::function<void()> clearSelection;
  };

  [[nodiscard]] static SessionModeCallbacks
  makeTabSessionCallbacks(MapTabManager &tab_manager);

  explicit CanvasModeCoordinator(
      Brushes::BrushController &brushController,
      SessionModeCallbacks sessionCallbacks = {}) noexcept;

  bool activateBrush(const Brushes::IBrush *brush,
                     Core::BrushActivationReason reason) override;
  bool activateMutableBrush(Brushes::IBrush *brush,
                            Core::BrushActivationReason reason);
  bool selectBrushFromTile(const Domain::Tile &tile,
                           Brushes::BrushPickMode mode,
                           const Domain::Item *preferredItem,
                           Core::BrushActivationReason reason) override;
  bool selectResolvedBrush(const Brushes::ResolvedBrushSelection &selection,
                           Core::BrushActivationReason reason) override;
  bool setBaseTool(Core::CanvasBaseTool tool) override;
  bool toggleSelectionTool() override;
  bool toggleBucketMode(bool ignoreCtrlUntilReleased = false) override;
  bool beginBucketHold() override;
  void endBucketHold() override;
  void cancelBucketMode() override;
  bool cancelTownTempleMode() override;
  void forgetSelectedBrush() override;
  void resetMapScopedBrushState() override;
  void restoreMapScopedBrushState(const Domain::MapBrushSessionState &state,
                                  const Domain::ChunkedMap *map) override;

  bool cancelPasteIfActive() override;

  [[nodiscard]] Core::RightClickTransition
  handleCanvasRightClick(bool hasNonEmptySelection,
                         bool clickedInsideSelection) override;

  void toggleMagicWand() noexcept override;
  bool cancelMagicWandToggle() noexcept override;
  void onMagicWandSelectionApplied() override;
  [[nodiscard]] bool isMagicWandToggled() const noexcept override {
    return magicWandToggled_;
  }
  [[nodiscard]] bool isMagicWandSuspended() const noexcept override;

  // Unified Escape cascade (strictly 1 layer per press):
  // ActiveGesture (caller) -> Paste -> TownTemplePick -> MagicWandToggle
  // -> Selection -> Bucket.
  [[nodiscard]] bool hasCancelableOverride() const noexcept override;
  bool unwindEscapeLayer(bool hasActiveGesture) override;

  [[nodiscard]] Core::ActiveCanvasToolState
  resolveState(const Core::CanvasFrameInput &input) const noexcept override;

  void onTabSwitched() override;

private:
  [[nodiscard]] static Core::BrushModeKey makeModeMutationKey() noexcept {
    return Core::BrushModeKey{};
  }
  [[nodiscard]] bool isSessionPasting() const noexcept;
  [[nodiscard]] bool hasSessionSelection() const noexcept;
  void applyPostActivationPolicy(const Brushes::IBrush *activeBrush,
                                 bool wasBucket,
                                 Core::BrushActivationReason reason);
  bool finalizeTileSelection(bool wasBucket,
                             Core::BrushActivationReason reason);

  Brushes::BrushController &brushController_;
  SessionModeCallbacks sessionCallbacks_;
  bool magicWandToggled_ = false;
};

} // namespace MapEditor::AppLogic
