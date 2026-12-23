#pragma once

#include "IPreviewProvider.h"
#include "Services/Map/WallMaterialSwap.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class WallBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
} // namespace MapEditor::Services

namespace MapEditor::Services::Preview {

class WallSwapPreviewProvider final : public IPreviewProvider {
public:
  WallSwapPreviewProvider(const Brushes::WallBrush *targetBrush,
                          Brushes::BrushRegistry *registry,
                          const Domain::ChunkedMap *map,
                          const BrushSettingsService *settings,
                          uint32_t initialSeed = 1u);

  bool isActive() const override;
  Domain::Position getAnchorPosition() const override { return anchor_; }
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override { return bounds_; }
  void updateCursorPosition(const Domain::Position &cursor) override;
  PreviewStyle getStyle() const override { return PreviewStyle::Ghost; }

  void regenerate() override {
    needsRegen_ = true;
    forceRebuild_ = true;
  }
  void invalidate() override {
    needsRegen_ = true;
    forceRebuild_ = true;
  }
  void rerollSeed() override {
    ++seed_;
    if (seed_ == 0u) {
      ++seed_;
    }
    needsRegen_ = true;
    forceRebuild_ = true;
  }
  std::optional<uint32_t> getCurrentSeed() const override { return seed_; }
  uint64_t getContentRevision() const noexcept override {
    return contentRevision_;
  }

  [[nodiscard]] const Map::WallSwapPlan &getCachedPlan() const;

private:
  void ensureBuilt() const;

  const Brushes::WallBrush *targetBrush_ = nullptr;
  Brushes::BrushRegistry *registry_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  const BrushSettingsService *settings_ = nullptr;
  uint32_t seed_ = 1u;

  Domain::Position anchor_{0, 0, 0};
  mutable bool needsRegen_ = true;
  mutable bool forceRebuild_ = true;
  mutable bool hasBuiltOnce_ = false;
  mutable bool cachedAutoBorder_ = true;
  mutable uint32_t cachedMapRevision_ = 0u;
  mutable uint64_t contentRevision_ = 1u;
  mutable Map::WallSwapPlan cachedPlan_;
  mutable std::vector<Domain::Position> componentLookup_;
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
};

} // namespace MapEditor::Services::Preview
