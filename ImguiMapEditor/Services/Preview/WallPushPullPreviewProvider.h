#pragma once

#include "Brushes/Core/IPreviewSession.h"
#include "IPreviewProvider.h"
#include "Services/Map/WallPushPull.h"
#include <cstdint>
#include <vector>

namespace MapEditor::Services::Preview {

class WallPushPullPreviewProvider final : public IPreviewProvider {
public:
  WallPushPullPreviewProvider() = default;

  void setPlan(const Map::WallPushPullPlan &plan);
  void setSnapshot(
      const ::MapEditor::Brushes::WallPushPullPreviewSnapshot &snapshot);
  bool applyWallPushPullPlan(const Map::WallPushPullPlan &plan) override {
    setPlan(plan);
    return true;
  }
  bool applyWallPushPullSnapshot(
      const ::MapEditor::Brushes::WallPushPullPreviewSnapshot &snapshot)
      override {
    setSnapshot(snapshot);
    return true;
  }

  bool isActive() const override { return active_; }
  Domain::Position getAnchorPosition() const override { return anchor_; }
  const std::vector<PreviewTileData> &getTiles() const override {
    return tiles_;
  }
  PreviewBounds getBounds() const override { return bounds_; }
  void updateCursorPosition(const Domain::Position & /*cursor*/) override {}
  PreviewStyle getStyle() const override { return PreviewStyle::Ghost; }
  uint64_t getContentRevision() const noexcept override {
    return contentRevision_;
  }

private:
  bool active_ = false;
  Domain::Position anchor_{0, 0, 0};
  std::vector<PreviewTileData> tiles_;
  PreviewBounds bounds_;
  uint64_t contentRevision_ = 1u;
};

} // namespace MapEditor::Services::Preview
