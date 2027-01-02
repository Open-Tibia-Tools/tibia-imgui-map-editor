#pragma once

#include "Brushes/Core/BrushBase.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Domain/Position.h"
#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <unordered_set>
#include <vector>

namespace MapEditor::Brushes {

class BrushRegistry;

/**
 * Table brush.
 *
 * Mirrors `CarpetBrush`: paints a single "alone" item, then re-aligns the
 * 3x3 area based on the 8-neighbour bitmask of owned tiles. The lookup is
 * delegated to `TableLookupService`; item selection and ownership
 * bookkeeping are shared with `CarpetBrush` via
 * `Brushes::Helpers::AlignedBrushHelpers`.
 */
class TableBrush : public BrushBase {
public:
  static constexpr BrushType kStaticType = BrushType::Table;
  static constexpr size_t kTableAlignCount = 7;

  TableBrush(std::string name, uint32_t lookId, BrushRegistry &registry);
  ~TableBrush() override;

  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::WallLike,
            .singleTileHistory = false,
            .supportsGeometricDrag = true,
            .canSmear = true,
            .previewKind = CanvasPreviewKind::Autoborder};
  }
  bool needsBorderUpdate() const override { return true; }
  bool needBorders() const override { return true; }

  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile, bool autoBorder);
  bool ownsItem(const Domain::Item *item) const override;
  void collectOwnedItemIds(std::vector<uint16_t> &out) const override;

  void addAlignedItem(TableAlign align, uint16_t itemId, uint32_t chance);
  uint16_t getPreviewItemId() const override;

  bool placeAloneTile(Domain::Tile &tile, const DrawContext &ctx) const;
  bool eraseFromTile(Domain::Tile &tile) const;
  [[nodiscard]] std::optional<TableAlign>
  findAlignForItem(uint16_t itemId) const noexcept;
  void rebuildAround(Domain::ChunkedMap &map, Domain::Position center,
                     std::mt19937 *rng = nullptr,
                     const DrawContext *ctx = nullptr) const;
  void rebuildTile(Domain::ChunkedMap &map, const Domain::Position &pos,
                   std::mt19937 *rng = nullptr,
                   const DrawContext *ctx = nullptr) const;

  [[nodiscard]] const std::vector<std::pair<uint16_t, uint32_t>> &
  getItemsForAlign(TableAlign align) const noexcept {
    static const std::vector<std::pair<uint16_t, uint32_t>> kEmpty;
    const auto idx = static_cast<size_t>(align);
    return idx < kTableAlignCount ? itemsByAlign_[idx] : kEmpty;
  }
  [[nodiscard]] const std::array<std::vector<std::pair<uint16_t, uint32_t>>,
                                 kTableAlignCount> &
  getItemsByAlign() const noexcept {
    return itemsByAlign_;
  }

private:
  uint16_t selectItem(TableAlign align, std::mt19937 *rng = nullptr) const;
  uint16_t selectItemWithFallback(TableAlign align,
                                  std::mt19937 *rng = nullptr) const;
  bool tileHasBrush(const Domain::Tile *tile) const;

  BrushRegistry &registry_;
  std::array<std::vector<std::pair<uint16_t, uint32_t>>, kTableAlignCount>
      itemsByAlign_{};
  std::unordered_set<uint16_t> ownedItemIds_;
};

} // namespace MapEditor::Brushes
