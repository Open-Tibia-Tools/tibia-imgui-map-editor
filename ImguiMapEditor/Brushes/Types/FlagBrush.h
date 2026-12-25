#pragma once
#include "Brushes/Core/IBrush.h"
#include "Domain/Tile.h"

namespace MapEditor::Brushes {

/**
 * Brush for setting zone flags (PZ, NoPvp, NoLogout, etc) on tiles.
 *
 * Each FlagBrush instance handles one specific flag type.
 * Create multiple instances for different flag types.
 */
class FlagBrush : public IBrush {
public:
  static constexpr BrushType kStaticType = BrushType::Flag;

  /**
   * Create a flag brush for the specified flag type.
   * @param flag The TileFlag to set/clear
   * @param name Display name for the brush
   */
  explicit FlagBrush(Domain::TileFlag flag, const std::string &name);
  ~FlagBrush() override = default;

  // IBrush interface
  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const override;
  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool applyToTile(Domain::ChunkedMap &map, Domain::Tile *tile,
                   const DrawContext &ctx) const;
  bool eraseFromTile(Domain::ChunkedMap &map, Domain::Tile *tile) const;

  const std::string &getName() const override { return name_; }
  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::GroundLike,
            .singleTileHistory = true,
            .supportsGeometricDrag = true,
            .canSmear = true,
            .previewKind = CanvasPreviewKind::Flag,
            .requiresCanDrawGate = true};
  }
  uint32_t getLookId() const override { return 0; }
  [[nodiscard]] Domain::TileFlag getFlag() const noexcept { return flag_; }

private:
  Domain::TileFlag flag_;
  std::string name_;
};

} // namespace MapEditor::Brushes
