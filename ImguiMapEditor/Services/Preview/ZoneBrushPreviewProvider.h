#pragma once
#include "Core/TileIndicatorTypes.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "IPreviewProvider.h"
#include <cstddef>
#include <cstdint>

namespace MapEditor {
namespace Brushes {
class IBrush;
class IBrushSettings;
}
namespace Domain {
class ChunkedMap;
}
} // namespace MapEditor

namespace MapEditor::Services::Preview {

/**
 * Preview provider for zone/utility brushes (Flag, Eraser, House, Waypoint,
 * TownTemple, Zone). Shows colored overlay squares and optional tile indicator.
 */
class ZoneBrushPreviewProvider : public IPreviewProvider {
public:
  explicit ZoneBrushPreviewProvider(
      uint32_t color,
      const ::MapEditor::Brushes::IBrushSettings *brushSettings,
      bool singleTileOnly = false,
      Core::TileIndicatorType indicator = Core::TileIndicatorType::None,
      const ::MapEditor::Brushes::IBrush *brush = nullptr,
      const Domain::ChunkedMap *map = nullptr);

  // IPreviewProvider interface
  bool isActive() const override;
  Domain::Position getAnchorPosition() const override;
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override;
  void updateCursorPosition(const Domain::Position &cursor) override;
  void updateFrameContext(const PreviewFrameContext &ctx) override;
  void prepare() override;
  void prepareFootprint() override;
  [[nodiscard]] std::optional<PreviewFootprintMaskView>
  getFootprintMask() const override;
  [[nodiscard]] size_t getEstimatedTileCount() const override;
  [[nodiscard]] size_t getEstimatedChunkCount() const override;
  [[nodiscard]] uint64_t getContentRevision() const noexcept override {
    return contentRevision_;
  }

  void regenerate() override;
  void setCustomFootprintOverride(std::vector<Domain::Position> positions) override;
  void clearCustomFootprintOverride() override;

private:
  uint32_t color_;
  const ::MapEditor::Brushes::IBrushSettings *brushSettings_ = nullptr;
  bool singleTileOnly_ = false;
  Core::TileIndicatorType indicator_ = Core::TileIndicatorType::None;
  const ::MapEditor::Brushes::IBrush *brush_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  bool hasCursor_ = false;
  Domain::Position anchor_{0, 0, 0};
  PreviewFrameContext frameCtx_{};
  std::vector<Domain::Position> customPositions_;
  size_t customChunkCount_ = 0;
  uint64_t customPositionsRev_ = 0;
  std::vector<PreviewTileData> tiles_;
  PreviewBounds bounds_;
  bool needsRegen_ = false;

  uint64_t cachedSettingsRevision_ = 0;
  uint32_t cachedColor_ = 0;
  uint32_t cachedMapRevision_ = 0;
  bool cachedAnchorValid_ = true;
  uint64_t contentRevision_ = 1;

  Domain::ChunkTileMask cachedRelativeMask_;
  bool relativeMaskValid_ = false;
  uint64_t relMaskSettingsRev_ = 0;
  uint64_t relMaskCustomRev_ = 0;
  Domain::Position relMaskCustomAnchor_{0, 0, 0};

  Domain::ChunkTileMask scratchWorldMask_;
  Domain::ChunkTileMask worldValidMask_;
  Domain::ChunkTileMask worldInvalidMask_;
  bool occSplitValid_ = false;
  Domain::Position occSplitAnchor_{0, 0, 0};
  uint64_t occSplitRelGen_ = 0;
  uint32_t occSplitMapRev_ = 0;

  enum class ValidityMode : uint8_t {
    AllValid = 0,
    AllInvalid = 1,
    PerTileGround = 2,
    PerTileBrush = 3,
  };

  [[nodiscard]] uint32_t resolveActiveColor() const;
  [[nodiscard]] ValidityMode resolveValidityMode() const;
  void ensureRelativeMaskBuilt();
  void ensureOccupancySplitBuilt();
  void buildPreview();
  bool checkSettingsChanged() const;
};

} // namespace MapEditor::Services::Preview
