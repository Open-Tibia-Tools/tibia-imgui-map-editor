#pragma once

#include "Domain/Position.h"
#include "Services/Map/GroundFloodFill.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class GroundBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class IClientDataProvider;
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Map {

struct GroundFillSeed {
  enum class Kind : uint8_t {
    None,
    GroundPatch,
    BorderOnly,
  };

  Kind kind = Kind::None;
  Domain::Position seedPos{};
  const Brushes::GroundBrush *sourceBrush = nullptr;
  uint16_t rawGroundId = 0;
  bool matchEmpty = false;
};

[[nodiscard]] const Brushes::GroundBrush *resolveGroundBrushForGroundItem(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const Domain::IClientDataProvider *clientData, const Domain::Tile &tile);

class GroundPatchMatcher {
public:
  GroundPatchMatcher(const Brushes::BrushRegistry &registry,
                     const Domain::IClientDataProvider *clientData,
                     const Brushes::GroundBrush *targetBrush,
                     uint16_t rawGroundId, bool matchEmpty);

  [[nodiscard]] bool matchesGround(const Domain::Tile *tile) const;
  [[nodiscard]] bool tileHasTargetBorder(const Domain::Tile &tile) const;
  [[nodiscard]] bool
  itemBelongsToTargetBorder(const Domain::Item &item) const;

private:
  [[nodiscard]] bool matchesLowerName(std::string_view name) const noexcept;
  [[nodiscard]] bool matchesVisual(const Domain::ItemType &def,
                                   bool allowSpriteFallback) const noexcept;

  const Brushes::BrushRegistry &registry_;
  const Domain::IClientDataProvider *clientData_ = nullptr;
  const Brushes::GroundBrush *targetBrush_ = nullptr;
  uint16_t rawGroundId_ = 0;
  bool matchEmpty_ = false;
  std::vector<uint32_t> clientIds_;
  std::vector<uint32_t> spriteIds_;
  std::vector<std::string> lowerNames_;
};

[[nodiscard]] GroundFillSeed resolveGroundFillSeed(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const Domain::IClientDataProvider *clientData, const Domain::Position &startPos,
    const Brushes::GroundBrush &activeBrush,
    const GroundFloodFillOptions *options);

[[nodiscard]] GroundFloodFillPlan planBorderOnlyFill(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const Domain::IClientDataProvider *clientData, const GroundFillSeed &seed,
    const Brushes::GroundBrush &activeBrush,
    const Brushes::DrawContext &drawCtx,
    const GroundFloodFillOptions *options, size_t max_tiles = 65536);

} // namespace MapEditor::Services::Map
