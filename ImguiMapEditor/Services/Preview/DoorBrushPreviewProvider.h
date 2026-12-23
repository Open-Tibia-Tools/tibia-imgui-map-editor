#pragma once

#include "IPreviewProvider.h"
#include <cstdint>
#include <vector>

namespace MapEditor::Brushes {
class DoorBrush;
}

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {
class BrushSettingsService;
}

namespace MapEditor::Services::Preview {

class DoorBrushPreviewProvider final : public IPreviewProvider {
public:
  DoorBrushPreviewProvider(const ::MapEditor::Brushes::DoorBrush *brush,
                           const BrushSettingsService *brushSettings,
                           const Domain::ChunkedMap *map);

  bool isActive() const override;
  Domain::Position getAnchorPosition() const override { return anchor_; }
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override { return bounds_; }
  void updateCursorPosition(const Domain::Position &cursor) override;
  void updateModifiers(uint32_t modifiers) override;
  PreviewStyle getStyle() const override;
  void regenerate() override { needsRegen_ = true; }

private:
  void buildPreview() const;

  const ::MapEditor::Brushes::DoorBrush *brush_ = nullptr;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;

  Domain::Position anchor_{0, 0, 0};
  uint32_t modifiers_ = 0;
  mutable bool cachedLockDoors_ = false;
  mutable uint64_t cachedMapRevision_ = 0;
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
  mutable bool needsRegen_ = true;
};

} // namespace MapEditor::Services::Preview
