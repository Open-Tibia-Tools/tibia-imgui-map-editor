#pragma once

#include "Brushes/Types/DoodadSeedHistory.h"
#include <unordered_map>

namespace MapEditor::Services {
class BrushSettingsService;
namespace Preview {
class IPreviewProvider;
class PreviewService;
} // namespace Preview
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class BrushRegistry;
class DoodadBrush;
class IBrush;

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

  void syncPreviewProvider(IBrush *selectedBrush,
                           Services::Preview::IPreviewProvider *provider);

  void rerollDoodadPreview(IBrush *activeBrush, BrushRegistry *registry,
                           const Services::BrushSettingsService *settings,
                           Services::Preview::PreviewService *previewService);
  void cycleBrushVariation(IBrush *activeBrush, int delta,
                           BrushRegistry *registry,
                           const Services::BrushSettingsService *settings,
                           Services::Preview::PreviewService *previewService);
  void cycleDoodadVariantInPlace(
      IBrush *activeBrush, int delta,
      const Services::BrushSettingsService *settings,
      Services::Preview::PreviewService *previewService);
  void setBrushVariation(IBrush *activeBrush, int variation,
                         Services::Preview::PreviewService *previewService);

  void setBrushThickness(IBrush *activeBrush, float thickness,
                         Services::BrushSettingsService *settings,
                         Services::Preview::PreviewService *previewService);
  [[nodiscard]] float
  getBrushThickness(const IBrush *activeBrush,
                    const Services::BrushSettingsService *settings) const;
  void adjustBrushSize(const IBrush *activeBrush, int delta,
                       Services::BrushSettingsService *settings) const;
  void stepBrushSize(const IBrush *activeBrush, int delta,
                     Services::BrushSettingsService *settings) const;
  void toggleAutoBorder(Services::BrushSettingsService *settings) const;

private:
  DoodadSeedHistory &seedHistoryFor(const DoodadBrush *brush);
  void cycleDoodadBrushVariation(
      DoodadBrush *doodadBrush, int delta, BrushRegistry *registry,
      const Services::BrushSettingsService *settings,
      Services::Preview::PreviewService *previewService);

  int variation_ = 0;
  std::unordered_map<const DoodadBrush *, DoodadSeedHistory> seedHistories_;
};

} // namespace MapEditor::Brushes
