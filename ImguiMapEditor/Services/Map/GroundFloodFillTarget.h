#pragma once

#include "Brushes/Enums/BrushEnums.h"
#include "Domain/Position.h"
#include "Services/Map/GroundFloodFill.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class GroundBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
}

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

[[nodiscard]] bool namesEqualCI(std::string_view a,
                                std::string_view b) noexcept;

[[nodiscard]] const Domain::ItemType *
lookupFillItemType(const Domain::Item *item,
                   const ClientDataService *clientData) noexcept;

[[nodiscard]] bool
isGroundBorderCandidate(const Domain::Item *item,
                        const Brushes::BrushRegistry &registry,
                        const ClientDataService *clientData);

[[nodiscard]] const Brushes::GroundBrush *resolveGroundBrushForGroundItem(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const ClientDataService *clientData, const Domain::Tile &tile);

class GroundPatchMatcher {
public:
  GroundPatchMatcher(const Brushes::BrushRegistry &registry,
                     const ClientDataService *clientData,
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
  const ClientDataService *clientData_ = nullptr;
  const Brushes::GroundBrush *targetBrush_ = nullptr;
  uint16_t rawGroundId_ = 0;
  bool matchEmpty_ = false;
  std::vector<uint32_t> clientIds_;
  std::vector<uint32_t> spriteIds_;
  std::vector<std::string> lowerNames_;
};

[[nodiscard]] GroundFillSeed resolveGroundFillSeed(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const ClientDataService *clientData, const Domain::Position &startPos,
    const Brushes::GroundBrush &activeBrush,
    const GroundFloodFillOptions *options);

[[nodiscard]] std::vector<Domain::Position> collectGroundFloodFillForSeed(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const GroundFillSeed &seed, const Domain::Position &radiusOrigin,
    size_t max_tiles, bool *outCapped,
    const GroundFloodFillOptions *options);

[[nodiscard]] GroundFloodFillPlan planBorderOnlyFill(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const ClientDataService *clientData, const GroundFillSeed &seed,
    const Brushes::GroundBrush &activeBrush,
    const Brushes::DrawContext &drawCtx,
    const GroundFloodFillOptions *options, size_t max_tiles = 65536);

} // namespace MapEditor::Services::Map
