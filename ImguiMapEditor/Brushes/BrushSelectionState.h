#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Brushes/DoodadVariationController.h"
#include "Core/CanvasToolTypes.h"
#include <cstdint>
#include <functional>
#include <optional>

namespace MapEditor::Domain {
class ChunkedMap;
struct MapBrushSessionState;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
class ClientDataService;
namespace Preview {
class BrushPreviewFactory;
class PreviewService;
} // namespace Preview
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class BrushRegistry;
class BuiltinBrushSet;
class IBrush;

/**
 * Owns active brush selection, base tool state, TownTemple return stack,
 * preview provider sync, and BrushRegistry push-invalidation subscription.
 */
class BrushSelectionState {
public:
  struct BucketAccessKey {
  private:
    friend class BrushBucketController;
    BucketAccessKey() noexcept = default;
  };

  struct Hooks {
    std::function<void()> onBeforeInvalidate;
    std::function<void()> onResetTransientModes;
    std::function<void()> onClearBucketHold;
    std::function<void()> onNonTownTempleBrushSelected;
    std::function<void()> onBucketStateChanged;
  };

  struct ToolReturnState {
    Core::CanvasBaseTool lastBrushTool = Core::CanvasBaseTool::Paint;
    Core::CanvasBaseTool townTempleReturnTool = Core::CanvasBaseTool::Paint;
    Core::CanvasBaseTool bucketHoldReturnTool = Core::CanvasBaseTool::Paint;
  };

  BrushSelectionState(BuiltinBrushSet &builtins, Hooks hooks = {}) noexcept;
  ~BrushSelectionState() noexcept;

  BrushSelectionState(const BrushSelectionState &) = delete;
  BrushSelectionState &operator=(const BrushSelectionState &) = delete;

  void bindContext(Domain::ChunkedMap *map,
                   Services::ClientDataService *clientData) noexcept;
  void setBrushRegistry(BrushRegistry *registry);
  void setPreviewService(
      Services::Preview::PreviewService *previewService) noexcept;
  void setPreviewFactory(
      Services::Preview::BrushPreviewFactory *factory) noexcept;
  void setBrushSettingsService(Services::BrushSettingsService *service) noexcept;

  [[nodiscard]] BrushRegistry *getRegistry() const noexcept { return registry_; }
  [[nodiscard]] Services::Preview::PreviewService *
  getPreviewService() const noexcept {
    return previewService_;
  }
  [[nodiscard]] Services::BrushSettingsService *
  getBrushSettingsService() const noexcept {
    return brushSettingsService_;
  }

  [[nodiscard]] IBrush *activeBrush() const noexcept;
  [[nodiscard]] IBrush *selectedBrush() const noexcept { return selectedBrush_; }
  [[nodiscard]] const IBrush *getCurrentBrush() const noexcept {
    return activeBrush();
  }
  [[nodiscard]] const IBrush *getSelectedBrush() const noexcept {
    return selectedBrush_;
  }
  [[nodiscard]] const IBrush *getActivePaintBrush() const noexcept {
    return isPaintMode() ? selectedBrush_ : nullptr;
  }
  [[nodiscard]] const IBrush *getActiveBucketBrush() const noexcept {
    return isBucketMode() ? selectedBrush_ : nullptr;
  }
  [[nodiscard]] Core::CanvasBaseTool getActiveTool() const noexcept {
    return activeTool_;
  }
  [[nodiscard]] Core::CanvasBaseTool getLastBrushTool() const noexcept {
    return toolReturns_.lastBrushTool;
  }
  [[nodiscard]] Core::CanvasBaseTool
  getBucketHoldReturnTool(BucketAccessKey) const noexcept {
    return toolReturns_.bucketHoldReturnTool;
  }
  void setBucketHoldReturnTool(Core::CanvasBaseTool tool,
                               BucketAccessKey) noexcept {
    toolReturns_.bucketHoldReturnTool = tool;
  }
  [[nodiscard]] bool isSelectMode() const noexcept {
    return activeTool_ == Core::CanvasBaseTool::Select;
  }
  [[nodiscard]] bool isPaintMode() const noexcept {
    return activeTool_ == Core::CanvasBaseTool::Paint &&
           selectedBrush_ != nullptr;
  }
  [[nodiscard]] bool isBucketMode() const noexcept {
    return activeTool_ == Core::CanvasBaseTool::Bucket &&
           selectedBrush_ != nullptr;
  }
  [[nodiscard]] std::optional<uint32_t> getCurrentItemId() const;
  [[nodiscard]] int getVariation() const noexcept {
    return variations_.getVariation();
  }

  void setBrush(IBrush *brush);
  void switchToSelectTool();
  void forgetSelectedBrush();
  bool setActiveTool(Core::CanvasBaseTool tool, bool inStroke);
  bool toggleSelectionTool(bool inStroke);
  void setToolStateDirect(Core::CanvasBaseTool activeTool, BucketAccessKey,
                          std::optional<Core::CanvasBaseTool> lastBrushTool =
                              std::nullopt) noexcept;

  void finishTownTempleIfCompleted();
  bool cancelTownTempleMode();
  void resetMapScopedBrushState();
  void saveMapScopedBrushState(Domain::MapBrushSessionState &out) const;
  void restoreMapScopedBrushState(const Domain::MapBrushSessionState &state,
                                  const Domain::ChunkedMap *map);

  [[nodiscard]] ResolvedBrushSelection captureSelectedBrushState() const;
  bool applyResolvedSelection(const ResolvedBrushSelection &selection);
  void restoreSelectedBrushOnly(const ResolvedBrushSelection &selection);

  void refreshPreviewProvider();
  void invalidatePreview();
  void rerollDoodadPreview();
  void cycleBrushVariation(int delta);
  void cycleDoodadVariantInPlace(int delta);
  void setBrushVariation(int variation);
  void setBrushThickness(float thickness);
  [[nodiscard]] float getBrushThickness() const;
  void adjustBrushSize(int delta);
  void stepBrushSize(int delta);
  void toggleAutoBorder();

private:
  [[nodiscard]] bool isBrushSelectable(const IBrush *brush) const noexcept;
  void invalidateAll();
  void handleBeforeBrushDestroyed(const IBrush *brush);
  void handleRegistryCleared();
  void handleBeforeRegistryDestroyed();
  void restoreTownTempleReturn(std::optional<ResolvedBrushSelection> returnSel,
                               Core::CanvasBaseTool returnTool);
  void applyBuiltinSelectionProperties(IBrush *brush,
                                       const ResolvedBrushSelection &selection);

  BuiltinBrushSet &builtins_;
  Hooks hooks_;
  Domain::ChunkedMap *map_ = nullptr;
  Services::ClientDataService *clientData_ = nullptr;
  BrushRegistry *registry_ = nullptr;
  Services::Preview::PreviewService *previewService_ = nullptr;
  Services::Preview::BrushPreviewFactory *previewFactory_ = nullptr;
  Services::BrushSettingsService *brushSettingsService_ = nullptr;

  IBrush *selectedBrush_ = nullptr;
  Core::CanvasBaseTool activeTool_ = Core::CanvasBaseTool::Select;
  ToolReturnState toolReturns_{};
  std::optional<ResolvedBrushSelection> townTempleReturnSelection_;
  DoodadVariationController variations_;
  uint64_t registryListenerId_ = 0;
};

} // namespace MapEditor::Brushes
