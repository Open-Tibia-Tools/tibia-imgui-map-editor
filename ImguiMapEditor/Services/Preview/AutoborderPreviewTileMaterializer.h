#pragma once

#include "Domain/Position.h"
#include "PreviewTypes.h"
#include "Services/Autoborder/TileDiff.h"
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
class ClientDataService;
namespace Autoborder {
struct AutoborderExperimentalConfig;
struct PlacementIntent;
} // namespace Autoborder
} // namespace MapEditor::Services

namespace MapEditor::Services::Preview {

struct PreviewOutput {
  std::vector<PreviewTileData> &tiles;
  PreviewBounds &bounds;
};

class AutoborderPreviewTileMaterializer {
public:
  struct DiffEmitOptions {
    bool isEraseMode = false;
    bool isEraser = false;
    bool showFootprintOverlay = false;
    bool isOptBorderDraw = false;
    bool isBorderArtDraw = false;
    bool emitNullAfterReplacement = false;
    bool allowEmptyFallback = false;
    uint32_t footprintTint = 0;
  };

  struct FloorBelowRequest {
    std::span<const Domain::Position> positions;
    Domain::Position anchor{0, 0, 0};
    uint32_t modifiers = 0;
    uint32_t seed = 0;
    const Autoborder::AutoborderExperimentalConfig *expCfg = nullptr;
  };

  AutoborderPreviewTileMaterializer(
      const ::MapEditor::Brushes::IBrush *brush,
      const BrushSettingsService *brushSettings,
      const Domain::ChunkedMap *map,
      const ::MapEditor::Brushes::BrushRegistry *registry,
      const ClientDataService *clientData) noexcept;

  void materializePlannedDiffs(
      const Autoborder::TileDiffList &diffs,
      const Autoborder::PlacementIntent &intent,
      std::span<const Domain::Position> sortedFootprint,
      const Domain::Position &anchor, uint32_t modifiers,
      const DiffEmitOptions &options, PreviewOutput out);

  void materializeFloorBelow(const FloorBelowRequest &request,
                             PreviewOutput out) const;

  void materializeEraserFootprint(
      std::span<const Domain::Position> positions,
      const Domain::Position &anchor, uint32_t eraserTint,
      PreviewOutput out) const;

private:
  struct TileClassifyMode {
    bool inFootprint = false;
    bool isErase = false;
  };

  void emitPlannedDiffs(const Autoborder::TileDiffList &diffs,
                        const Autoborder::PlacementIntent &intent,
                        std::span<const Domain::Position> sortedFootprint,
                        const Domain::Position &anchor,
                        const DiffEmitOptions &options, PreviewOutput out);

  void emitRemainingFootprint(
      std::span<const Domain::Position> sortedFootprint,
      const Autoborder::PlacementIntent &intent,
      const Domain::Position &anchor, const DiffEmitOptions &options,
      PreviewOutput out) const;

  void appendClassifiedTileItems(PreviewTileData &previewTile,
                                 const Domain::Tile &afterTile,
                                 const Domain::Tile *beforeTile,
                                 TileClassifyMode mode) const;

  void applyNoOpFootprintFallbackIfUnchanged(
      std::vector<PreviewTileData> &tiles,
      const Domain::Position &anchor) const;

  void promoteNoOpFootprintTile(PreviewTileData &pt,
                                const Domain::Tile &beforeTile) const;

  void appendFallbackFootprint(std::span<const Domain::Position> positions,
                               const Domain::Position &anchor,
                               uint32_t modifiers, PreviewOutput out) const;

  const ::MapEditor::Brushes::IBrush *brush_ = nullptr;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  const ::MapEditor::Brushes::BrushRegistry *registry_ = nullptr;
  const ClientDataService *clientData_ = nullptr;
  std::vector<uint8_t> emittedMaskScratch_;
};

} // namespace MapEditor::Services::Preview
