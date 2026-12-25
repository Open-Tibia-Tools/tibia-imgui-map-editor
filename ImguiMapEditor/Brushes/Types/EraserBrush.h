#pragma once
#include "Brushes/Core/IBrush.h"

namespace MapEditor::Services {
class BrushSettingsService;
}

namespace MapEditor::Brushes {

class BrushRegistry;

/**
 * RME-parity eraser brush:
 * - draw() (left-click): removes stacked items (preserving registered brush
 *   borders and special/unique items when leave-unique is enabled). Keeps ground.
 * - undraw() (Ctrl+left-click super-undraw): also removes plain brush borders
 *   and plain ground (preserving special/unique items and ground when
 *   leave-unique is enabled).
 * - Never touches tile flags, houses, house exits, waypoints, creatures,
 *   spawns, or IZoneStore data.
 */
class EraserBrush : public IBrush {
public:
  static constexpr BrushType kStaticType = BrushType::Eraser;

  EraserBrush() noexcept;
  ~EraserBrush() override = default;

  void setBrushRegistry(const BrushRegistry *registry) { registry_ = registry; }
  void setSettingsService(const Services::BrushSettingsService *settings) {
    settings_ = settings;
  }

  bool applyErase(Domain::Tile &tile, const DrawContext &ctx,
                  bool superUndraw) const;

  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;

  const std::string &getName() const override { return name_; }
  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::GroundLike,
            .singleTileHistory = false,
            .supportsGeometricDrag = true,
            .canSmear = true,
            .previewKind = CanvasPreviewKind::Eraser};
  }
  uint32_t getLookId() const override { return 0; }
  [[nodiscard]] bool needBorders() const override { return true; }

private:
  std::string name_ = "Eraser";
  const BrushRegistry *registry_ = nullptr;
  const Services::BrushSettingsService *settings_ = nullptr;
};

} // namespace MapEditor::Brushes
