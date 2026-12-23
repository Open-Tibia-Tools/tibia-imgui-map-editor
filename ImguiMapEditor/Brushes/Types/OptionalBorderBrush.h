#pragma once

#include "Brushes/Core/BrushBase.h"

namespace MapEditor::Brushes {

class OptionalBorderBrush : public BrushBase {
public:
  OptionalBorderBrush();

  BrushType getType() const override { return BrushType::OptionalBorder; }

  bool canDraw(const Domain::ChunkedMap &map,
               const Domain::Position &pos) const override;
  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos,
                             bool forcePlace) const;
  [[nodiscard]] static bool canApplyToTile(const BrushRegistry &registry,
                                           const Domain::ChunkedMap &map,
                                           const Domain::Position &pos,
                                           bool forcePlace);
  bool applyToTile(Domain::Tile &tile, BrushId ownerBrushId) const;
  bool removeFromTile(Domain::Tile &tile) const;
  void draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  void undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  void undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;

  void setBrushRegistry(const BrushRegistry *registry) { registry_ = registry; }
  [[nodiscard]] const BrushRegistry *getBrushRegistry() const noexcept {
    return registry_;
  }

private:
  const BrushRegistry *registry_ = nullptr;
};

} // namespace MapEditor::Brushes
