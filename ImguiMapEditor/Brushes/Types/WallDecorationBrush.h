#pragma once

#include "WallBrush.h"

namespace MapEditor::Brushes {

/* Wall decoration brush that reuses wall loading and placement behavior. */
class WallDecorationBrush final : public WallBrush {
public:
  using WallBrush::WallBrush;

  BrushType getType() const override { return BrushType::WallDecoration; }
  uint16_t getPreviewItemId() const override;
  bool applyToTile(Domain::Tile &tile, const DrawContext &ctx) const;
  bool removeFromTile(Domain::Tile &tile) const;
  void draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  void undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  void undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;
};

} // namespace MapEditor::Brushes
