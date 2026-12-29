#pragma once

#include "Domain/Position.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "PreviewTypes.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace MapEditor::Brushes {
class GroundBrush;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
namespace Autoborder {
struct AutoborderExperimentalConfig;
} // namespace Autoborder
} // namespace MapEditor::Services

namespace MapEditor::Services::Preview {

struct PlacementResolveRequest {
  Domain::Position anchor{0, 0, 0};
  uint32_t modifiers = 0;
  uint32_t seed = 0;
  bool isWallAltClick = false;
  bool borderArtActive = false;
  bool floorBelowActive = false;
  const PreviewFrameContext *frameCtx = nullptr;
};

struct ResolvedPlacementPositions {
  std::vector<Domain::Position> positions;
  bool preFeathered = false;
  bool clippedToEmpty = false;
};

class AutoborderPreviewFootprintCache {
public:
  AutoborderPreviewFootprintCache(const ::MapEditor::Brushes::IBrush *brush,
                                  const BrushSettingsService *brushSettings,
                                  const Domain::ChunkedMap *map) noexcept;

  void setCustomPositions(std::vector<Domain::Position> positions);
  void clearCustomPositions();
  [[nodiscard]] bool hasCustomPositions() const noexcept {
    return !customPositions_.empty();
  }

  void ensureBuilt(const Domain::Position &anchor, uint32_t modifiers,
                   uint32_t seed);

  [[nodiscard]] std::optional<PreviewFootprintMaskView>
  buildMaskView(const Domain::Position &anchor, uint32_t modifiers) const;

  [[nodiscard]] PreviewBounds getMaskBounds() const noexcept;

  [[nodiscard]] size_t estimateTileCount(uint32_t modifiers) const;
  [[nodiscard]] size_t
  estimateChunkCount(const Domain::Position &anchor) const;

  [[nodiscard]] ResolvedPlacementPositions
  resolvePlacementPositions(const PlacementResolveRequest &request);

  [[nodiscard]] static std::vector<Domain::Position>
  buildSortedFootprintPositions(const Domain::ChunkedMap &map,
                                std::span<const Domain::Position> positions,
                                const ::MapEditor::Brushes::GroundBrush *groundBrush,
                                bool borderArtErase);

private:
  [[nodiscard]] std::vector<Domain::Position>
  buildPlacementPositions(const Domain::Position &anchor) const;
  [[nodiscard]] std::vector<Domain::Position> buildLocalBasePositions() const;
  void populateBorderArtMask(
      bool isEraseMode, uint32_t seed,
      const Autoborder::AutoborderExperimentalConfig &expCfg);
  void populateWallMask();
  void populateFeatheredMask(
      uint32_t seed, const Autoborder::AutoborderExperimentalConfig &expCfg);

  const ::MapEditor::Brushes::IBrush *brush_ = nullptr;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;

  std::vector<Domain::Position> customPositions_;
  size_t customChunkCount_ = 0;
  uint64_t customPositionsRev_ = 0;

  Domain::ChunkTileMask cachedFootprintMask_;
  std::vector<Domain::Position> cachedFeatheredOffsets_;
  bool footprintCacheValid_ = false;
  bool cachedHasFeathering_ = false;
  uint64_t fpSettingsRev_ = 0;
  uint32_t fpSeed_ = 0;
  uint32_t fpShapeMods_ = 0;
  uint64_t fpCustomRev_ = 0;
  Domain::Position fpCustomAnchor_{0, 0, 0};
};

} // namespace MapEditor::Services::Preview
