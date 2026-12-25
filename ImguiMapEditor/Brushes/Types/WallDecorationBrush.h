#pragma once

#include "WallBrush.h"

namespace MapEditor::Brushes {

/* Wall decoration brush that reuses wall loading and placement behavior. */
class WallDecorationBrush final : public WallBrush {
public:
  static constexpr BrushType kStaticType = BrushType::WallDecoration;

  using WallBrush::WallBrush;

  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::WallLike,
            .singleTileHistory = true,
            .supportsGeometricDrag = false,
            .canSmear = true,
            .previewKind = CanvasPreviewKind::Autoborder};
  }
  uint16_t getPreviewItemId() const override;
  bool applyToTile(Domain::Tile &tile, const DrawContext &ctx) const;
  bool removeFromTile(Domain::Tile &tile) const;
  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;
};

} // namespace MapEditor::Brushes
