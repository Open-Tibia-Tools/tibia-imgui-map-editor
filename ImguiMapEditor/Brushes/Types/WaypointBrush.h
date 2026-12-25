#pragma once
#include "Brushes/Core/IBrush.h"
#include <string>

namespace MapEditor::Brushes {

/**
 * Brush for placing named waypoints on tiles.
 *
 * Waypoints are named navigation points used for NPC routes, etc.
 */
class WaypointBrush : public IBrush {
public:
  static constexpr BrushType kStaticType = BrushType::Waypoint;

  WaypointBrush();
  ~WaypointBrush() override = default;

  // IBrush interface
  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const override;
  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;

  const std::string &getName() const override { return name_; }
  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::PointLike,
            .singleTileHistory = true,
            .supportsGeometricDrag = false,
            .canSmear = false,
            .previewKind = CanvasPreviewKind::Waypoint,
            .mapScoped = true,
            .allowsVoidUndraw = true,
            .requiresCanDrawGate = true};
  }
  [[nodiscard]] bool
  hasVoidUndrawTarget(const Domain::ChunkedMap &map,
                      const Domain::Position &pos) const noexcept override;
  uint32_t getLookId() const override { return 0; }
  bool isDraggable() const override { return false; }
  [[nodiscard]] bool oneSizeFitsAll() const override { return true; }

  // Waypoint name configuration
  void setWaypointName(std::string name) { waypointName_ = std::move(name); }
  const std::string &getWaypointName() const { return waypointName_; }

private:
  std::string name_ = "Waypoint";
  std::string waypointName_; // Name for the waypoint to place
};

} // namespace MapEditor::Brushes
