#pragma once

#include "Brushes/Types/DoodadBrush.h"
#include <optional>
#include <random>
#include <vector>

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::Brushes {

[[nodiscard]] bool tileIsBlockingForDoodad(const Domain::Tile *tile);
[[nodiscard]] bool isNonDecoWallBrushItem(const BrushRegistry &registry,
                                          uint16_t serverId);

class DoodadPlacementPlanner {
public:
  struct Request {
    const DoodadBrush &brush;
    Domain::Position center;
    const Services::BrushSettingsService *brushSettings = nullptr;
    size_t preferredVariation = 0;
    const Domain::ChunkedMap *map = nullptr;
    bool forcePlace = false;
    std::optional<uint32_t> seed;
    const Services::ClientDataService *clientData = nullptr;
  };

  struct RawStampEvaluation {
    DoodadBrush::DoodadLayout rawStamp;
    std::vector<std::optional<DoodadBrush::PlacementSkipReason>> tileSkips;
  };

  struct ScatterVariantSelection {
    size_t altIndex = 0;
    std::optional<size_t> lockedVariantIndex;
  };

  [[nodiscard]] static size_t
  getScatterVariantCount(const DoodadBrush &brush) noexcept;
  [[nodiscard]] static ScatterVariantSelection
  resolveScatterVariant(const DoodadBrush &brush, size_t variation) noexcept;

  static DoodadBrush::DoodadLayout generateRawStamp(
      const DoodadBrush &brush,
      const Services::BrushSettingsService *brushSettings,
      size_t preferredVariation,
      std::optional<uint32_t> seed);

  static RawStampEvaluation evaluateRawStamp(
      const Request &request,
      const DoodadBrush::DoodadLayout &rawStamp);

  static DoodadBrush::DoodadLayout build(const Request &request);
  static DoodadBrush::PlacementPlan buildPlan(const Request &request);
  static uint32_t
  buildSeed(const DoodadBrush &brush, const Domain::Position &center,
            const Services::BrushSettingsService *brushSettings,
            size_t preferredVariation, bool forcePlace);

private:
  static std::vector<DoodadRedoBorderTouch>
  buildRedoTouches(const Request &request,
                   const DoodadBrush::DoodadLayout &layout);
  static std::vector<Domain::Position>
  buildAffectedPositions(const Request &request,
                         const DoodadBrush::DoodadLayout &layout,
                         const std::vector<DoodadRedoBorderTouch> &redoTouches);
};

} // namespace MapEditor::Brushes
