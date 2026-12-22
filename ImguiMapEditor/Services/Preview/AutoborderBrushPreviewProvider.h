#pragma once

#include "IPreviewProvider.h"
#include "Services/Autoborder/AutoborderEngine.h"

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
}

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {
class BrushSettingsService;
class ClientDataService;
}

namespace MapEditor::Services::Preview {

class AutoborderBrushPreviewProvider final : public IPreviewProvider {
public:
  AutoborderBrushPreviewProvider(
      const ::MapEditor::Brushes::IBrush *brush,
      const BrushSettingsService *brushSettings, const Domain::ChunkedMap *map,
      const ::MapEditor::Brushes::BrushRegistry *registry = nullptr,
      const ClientDataService *clientData = nullptr);

  bool isActive() const override;
  Domain::Position getAnchorPosition() const override { return anchor_; }
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override { return bounds_; }
  void updateCursorPosition(const Domain::Position &cursor) override;
  void updateModifiers(uint32_t modifiers) override;
  PreviewStyle getStyle() const override;

  void regenerate() override { needsRegen_ = true; }
  void setCustomFootprintOverride(std::vector<Domain::Position> positions) override {
    customPositions_ = std::move(positions);
    needsRegen_ = true;
  }
  void clearCustomFootprintOverride() override {
    customPositions_.clear();
    needsRegen_ = true;
  }

private:
  void buildPreview() const;
  std::vector<Domain::Position> getPlacementPositions() const;

  const ::MapEditor::Brushes::IBrush *brush_ = nullptr;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  const ::MapEditor::Brushes::BrushRegistry *registry_ = nullptr;
  const ClientDataService *clientData_ = nullptr;
  Autoborder::AutoborderEngine engine_;

  Domain::Position anchor_{0, 0, 0};
  uint32_t modifiers_ = 0;
  std::vector<Domain::Position> customPositions_;
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
  mutable bool needsRegen_ = true;
  mutable std::vector<std::pair<int, int>> cachedOffsets_;
  mutable bool cachedAutoBorder_ = true;
  mutable bool cachedPreviewBorder_ = true;
  mutable bool cachedLeaveUnique_ = true;
  mutable uint32_t cachedMapRevision_ = 0;
};

} // namespace MapEditor::Services::Preview
