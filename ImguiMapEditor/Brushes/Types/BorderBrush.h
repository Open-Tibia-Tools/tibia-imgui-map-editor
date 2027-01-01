#pragma once

#include "Brushes/Core/BrushBase.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Domain/Position.h"
#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

class BrushRegistry;

/**
 * Standalone Border brush auto-generated from `<border id="...">` templates in
 * `borders.xml`.
 *
 * Independent of `CarpetBrush` (inherits directly from `BrushBase`), sharing
 * only stateless alignment helpers (`AlignedBrushHelpers`,
 * `CarpetLookupService`). Supports:
 *   - Default add/stack mode: places alongside foreign borders without wiping
 *     other border IDs, carpets, or ground items.
 *   - Alt replace mode: removes other border items on the painted tile while
 *     leaving ground and carpets untouched.
 *   - Ctrl erase mode: removes only items owned by this border template ID.
 *   - Optional 180-degree edge inversion (`Invert border edges`) for sea/water
 *     and acid border templates.
 */
class BorderBrush final : public BrushBase {
public:
  static constexpr BrushType kStaticType = BrushType::Border;
  static constexpr size_t kEdgeTypeCount = 14;

  BorderBrush(uint32_t borderId, BrushRegistry &registry);
  ~BorderBrush() override;

  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::WallLike,
            .singleTileHistory = false,
            .supportsGeometricDrag = true,
            .canSmear = true,
            .previewKind = CanvasPreviewKind::Autoborder,
            .supportsStructureProtection = true};
  }
  bool needsBorderUpdate() const override { return true; }
  bool needBorders() const override { return true; }

  [[nodiscard]] uint32_t getBorderId() const noexcept { return borderId_; }

  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;
  bool ownsItem(const Domain::Item *item) const override;
  void collectOwnedItemIds(std::vector<uint16_t> &out) const override;

  void addAlignedItem(EdgeType align, uint16_t itemId, uint32_t chance);
  void setFirstInsertedItemId(uint16_t itemId) noexcept;
  uint16_t getPreviewItemId() const override;

  [[nodiscard]] std::optional<EdgeType>
  findEdgeForItem(uint16_t itemId) const noexcept;

  [[nodiscard]] static bool
  isInvertEdgesActive(const DrawContext &ctx) noexcept;
  [[nodiscard]] static bool isReplaceMode(const DrawContext &ctx) noexcept;

  bool placeTile(Domain::Tile &tile, const DrawContext &ctx) const;
  bool eraseFromTile(Domain::Tile &tile) const;
  /**
   * Return true iff `pos` is a hollow interior tile surrounded by border
   * presence. `sortedVirtualPresence` MUST be sorted in ascending
   * `Domain::Position` order (deduplicated) for binary search.
   */
  [[nodiscard]] bool isHollowAt(
      const Domain::ChunkedMap &map, const Domain::Position &pos,
      std::span<const Domain::Position> sortedVirtualPresence = {}) const;
  void expandStraightRunAffected(const Domain::ChunkedMap &map,
                                 std::vector<Domain::Position> &affected) const;
  void rebuildAround(Domain::ChunkedMap &map, const Domain::Position &center,
                     const DrawContext *ctx = nullptr) const;
  void rebuildTile(Domain::ChunkedMap &map, const Domain::Position &pos,
                   std::mt19937 *rng = nullptr,
                   const DrawContext *ctx = nullptr) const;
  /**
   * Plan all tiles in `positions` against the pre-mutation state and apply
   * simultaneously so hollow interior checks see consistent neighbors.
   * `sortedVirtualPresence` MUST be sorted in ascending `Domain::Position`
   * order (deduplicated) for binary search.
   */
  using WorldTileSeedFn = uint32_t (*)(uint32_t, const Domain::Position &) noexcept;
  void rebuildTilesSimultaneous(
      Domain::ChunkedMap &map, std::span<const Domain::Position> positions,
      std::mt19937 *rng = nullptr, const DrawContext *ctx = nullptr,
      std::span<const Domain::Position> sortedVirtualPresence = {},
      WorldTileSeedFn tileSeedFn = nullptr, uint32_t worldSeedBase = 0u) const;

  [[nodiscard]] const std::array<std::vector<std::pair<uint16_t, uint32_t>>,
                                 kEdgeTypeCount> &
  getItemsByEdge() const noexcept {
    return itemsByEdge_;
  }

private:
  struct PlannedItem {
    uint16_t itemId = 0;
    EdgeType alignment = EdgeType::S;
  };

  [[nodiscard]] static EdgeType invertEdge(EdgeType edge) noexcept;
  [[nodiscard]] static bool
  isHollowInteriorMask(TileNeighbor neighborMask) noexcept;

  [[nodiscard]] std::vector<PlannedItem>
  planTile(const Domain::ChunkedMap &map, const Domain::Position &pos,
           std::mt19937 *rng = nullptr, const DrawContext *ctx = nullptr,
           std::span<const Domain::Position> sortedVirtualPresence = {}) const;
  void applyTilePlan(Domain::Tile &tile,
                     const std::vector<PlannedItem> &plan) const;

  uint16_t selectItem(EdgeType align, std::mt19937 *rng = nullptr) const;
  uint16_t selectSeedItem(const DrawContext *ctx,
                          std::mt19937 *rng = nullptr) const;
  bool tileHasBrush(const Domain::Tile *tile) const;
  [[nodiscard]] bool hasPresenceAt(
      const Domain::ChunkedMap &map, const Domain::Position &pos,
      std::span<const Domain::Position> sortedVirtualPresence) const;
  [[nodiscard]] TileNeighbor computeNeighborMask(
      const Domain::ChunkedMap &map, const Domain::Position &pos,
      std::span<const Domain::Position> sortedVirtualPresence) const;

  uint32_t borderId_ = 0;
  uint16_t firstInsertedItemId_ = 0;
  BrushRegistry &registry_;
  std::array<std::vector<std::pair<uint16_t, uint32_t>>, kEdgeTypeCount>
      itemsByEdge_{};
  std::unordered_map<uint16_t, EdgeType> itemToEdge_;
};

/**
 * Expand straight-run affected positions for `primaryBrush` and optionally any
 * foreign `BorderBrush` instances present on `seedPositions`, merging and
 * deduplicating into `affected`. Safe if `seedPositions` aliases `affected`.
 */
void expandBorderStraightRunsForTiles(
    const Domain::ChunkedMap &map, const BrushRegistry *registry,
    std::span<const Domain::Position> seedPositions,
    const BorderBrush *primaryBrush, bool includeForeignOnSeeds,
    std::vector<Domain::Position> &affected);

} // namespace MapEditor::Brushes
