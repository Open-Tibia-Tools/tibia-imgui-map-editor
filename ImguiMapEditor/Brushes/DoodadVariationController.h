#pragma once

#include "Brushes/Types/DoodadSeedHistory.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>

namespace MapEditor::Brushes {

class BrushRegistry;
class DoodadBrush;
class IBrush;
class IBrushSettings;
class IPreviewSession;

/**
 * Owns active brush variation index, per-DoodadBrush seed history, and
 * variation / thickness / brush-size operations.
 */
class DoodadVariationController {
public:
  DoodadVariationController() noexcept = default;

  [[nodiscard]] int getVariation() const noexcept { return variation_; }
  void setVariationValue(int variation) noexcept { variation_ = variation; }

  void onBrushSelected(IBrush *brush);
  void onBrushDestroyed(const IBrush *brush);
  void clearSeedHistories() noexcept { seedHistories_.clear(); }

  [[nodiscard]] std::optional<std::pair<uint32_t, size_t>>
  prepareSeedState(IBrush *selectedBrush);

  void rerollDoodadPreview(IBrush *activeBrush, BrushRegistry *registry,
                           const IBrushSettings *settings,
                           IPreviewSession *previewService);
  void cycleBrushVariation(IBrush *activeBrush, int delta,
                           BrushRegistry *registry,
                           const IBrushSettings *settings,
                           IPreviewSession *previewService);
  void cycleDoodadVariantInPlace(
      IBrush *activeBrush, int delta,
      const IBrushSettings *settings,
      IPreviewSession *previewService);
  void setBrushVariation(IBrush *activeBrush, int variation,
                         IPreviewSession *previewService);

  void setBrushThickness(IBrush *activeBrush, float thickness,
                         IBrushSettings *settings,
                         IPreviewSession *previewService);
  [[nodiscard]] float
  getBrushThickness(const IBrush *activeBrush,
                    const IBrushSettings *settings) const;
  void adjustBrushSize(const IBrush *activeBrush, int delta,
                       IBrushSettings *settings) const;
  void stepBrushSize(const IBrush *activeBrush, int delta,
                     IBrushSettings *settings) const;
  void toggleAutoBorder(IBrushSettings *settings) const;

private:
  DoodadSeedHistory &seedHistoryFor(const DoodadBrush *brush);
  void cycleDoodadBrushVariation(
      DoodadBrush *doodadBrush, int delta, BrushRegistry *registry,
      const IBrushSettings *settings,
      IPreviewSession *previewService);

  int variation_ = 0;
  std::unordered_map<const DoodadBrush *, DoodadSeedHistory> seedHistories_;
};

} // namespace MapEditor::Brushes
