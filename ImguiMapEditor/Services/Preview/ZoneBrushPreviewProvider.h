#pragma once
#include "Core/TileIndicatorTypes.h"
#include "IPreviewProvider.h"
#include <cstdint>

namespace MapEditor {
namespace Brushes {
class IBrush;
}
namespace Domain {
class ChunkedMap;
}
namespace Services {
class BrushSettingsService;
} // namespace Services
} // namespace MapEditor

namespace MapEditor::Services::Preview {

/**
 * Preview provider for zone/utility brushes (Flag, Eraser, House, Waypoint,
 * TownTemple, Zone). Shows colored overlay squares and optional tile indicator.
 */
class ZoneBrushPreviewProvider : public IPreviewProvider {
public:
  explicit ZoneBrushPreviewProvider(
      uint32_t color, const BrushSettingsService *brushSettings,
      bool singleTileOnly = false,
      Core::TileIndicatorType indicator = Core::TileIndicatorType::None,
      const Brushes::IBrush *brush = nullptr,
      const Domain::ChunkedMap *map = nullptr);

  // IPreviewProvider interface
  bool isActive() const override;
  Domain::Position getAnchorPosition() const override;
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override;
  void updateCursorPosition(const Domain::Position &cursor) override;
  [[nodiscard]] uint64_t getContentRevision() const noexcept override {
    return contentRevision_;
  }

  void regenerate() override;
  void setCustomFootprintOverride(std::vector<Domain::Position> positions) override {
    customPositions_ = std::move(positions);
    needsRegen_ = true;
  }
  void clearCustomFootprintOverride() override {
    customPositions_.clear();
    needsRegen_ = true;
  }

private:
  uint32_t color_;
  const BrushSettingsService *brushSettings_ = nullptr;
  bool singleTileOnly_ = false;
  Core::TileIndicatorType indicator_ = Core::TileIndicatorType::None;
  const Brushes::IBrush *brush_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  bool hasCursor_ = false;
  Domain::Position anchor_{0, 0, 0};
  std::vector<Domain::Position> customPositions_;
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
  mutable bool needsRegen_ = false;

  mutable uint64_t cachedSettingsRevision_ = 0;
  mutable uint32_t cachedColor_ = 0;
  mutable uint32_t cachedMapRevision_ = 0;
  mutable bool cachedAnchorValid_ = true;
  mutable uint64_t contentRevision_ = 1;

  [[nodiscard]] uint32_t resolveActiveColor() const;
  void buildPreview() const;
  bool checkSettingsChanged() const;
};

} // namespace MapEditor::Services::Preview
