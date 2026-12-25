#pragma once

#include "Core/CanvasToolTypes.h"
#include <cstdint>

namespace MapEditor::Brushes {
enum class BrushPickMode : uint8_t;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
struct MapBrushSessionState;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Core {

/**
 * Narrow interface for canvas tool/mode coordination.
 * Lives in Core/ so UI/, Brushes/, and Controllers/ never depend on Application/.
 */
class ICanvasModeService {
protected:
  struct ModeMutationKey {
  private:
    friend class ICanvasModeService;
    ModeMutationKey() noexcept = default;
  };

  [[nodiscard]] static ModeMutationKey makeModeMutationKey() noexcept {
    return ModeMutationKey{};
  }

public:
  using BrushModeKey = ModeMutationKey;

  virtual ~ICanvasModeService() = default;

  virtual bool activateBrush(const Brushes::IBrush *brush,
                             BrushActivationReason reason) = 0;
  virtual bool selectBrushFromTile(const Domain::Tile &tile,
                                   Brushes::BrushPickMode mode,
                                   const Domain::Item *preferredItem,
                                   BrushActivationReason reason) = 0;
  virtual bool setBaseTool(CanvasBaseTool tool) = 0;
  virtual bool toggleSelectionTool() = 0;
  virtual bool toggleBucketMode(bool ignoreCtrlUntilReleased = false) = 0;
  virtual bool beginBucketHold() = 0;
  virtual void endBucketHold() = 0;
  virtual void cancelBucketMode() = 0;
  virtual bool cancelTownTempleMode() = 0;
  virtual void forgetSelectedBrush() = 0;
  virtual void resetMapScopedBrushState() = 0;
  virtual void restoreMapScopedBrushState(
      const Domain::MapBrushSessionState &state,
      const Domain::ChunkedMap *map) = 0;

  virtual bool cancelPasteIfActive() = 0;

  [[nodiscard]] virtual RightClickTransition
  handleCanvasRightClick(bool hasNonEmptySelection,
                         bool clickedInsideSelection) = 0;

  virtual void toggleMagicWand() noexcept = 0;
  virtual bool cancelMagicWandToggle() noexcept = 0;
  virtual void onMagicWandSelectionApplied() = 0;
  [[nodiscard]] virtual bool isMagicWandToggled() const noexcept = 0;
  [[nodiscard]] virtual bool isMagicWandSuspended() const noexcept = 0;

  [[nodiscard]] virtual bool hasCancelableOverride() const noexcept = 0;
  virtual bool unwindEscapeLayer(bool hasActiveGesture) = 0;

  [[nodiscard]] virtual ActiveCanvasToolState
  resolveState(const CanvasFrameInput &input) const noexcept = 0;

  virtual void onTabSwitched() = 0;
};

} // namespace MapEditor::Core
