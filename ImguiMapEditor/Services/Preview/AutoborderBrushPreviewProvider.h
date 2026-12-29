#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "IPreviewProvider.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/BrushSettingsService.h"
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
}

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
}

namespace MapEditor::Services {
class BrushSettingsService;
class ClientDataService;
namespace Autoborder {
struct AutoborderExperimentalConfig;
}
}

namespace MapEditor::Services::Preview {

class AutoborderBrushPreviewProvider final : public IPreviewProvider {
public:
  AutoborderBrushPreviewProvider(
      const ::MapEditor::Brushes::IBrush *brush,
      const BrushSettingsService *brushSettings, const Domain::ChunkedMap *map,
      const ::MapEditor::Brushes::BrushRegistry *registry = nullptr,
      const ClientDataService *clientData = nullptr);

  bool isActive() const override;
  Domain::Position getAnchorPosition() const override { return anchor_; }
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override { return bounds_; }
  void updateCursorPosition(const Domain::Position &cursor) override;
  void updateModifiers(uint32_t modifiers) override;
  void updateFrameContext(const PreviewFrameContext &ctx) override;
  [[nodiscard]] std::optional<PreviewFootprintMaskView>
  getFootprintMask() const override;
  [[nodiscard]] size_t getEstimatedTileCount() const override;
  [[nodiscard]] size_t getEstimatedChunkCount() const override;
  PreviewStyle getStyle() const override;

  void regenerate() override { needsRegen_ = true; }
  void invalidate() override { needsRegen_ = true; }
  void rerollSeed() override {
    if (seedHistory_.empty()) {
      seedHistory_.push_back(0u);
      seedHistoryIndex_ = 0;
    }
    if (seedHistoryIndex_ + 1u < seedHistory_.size()) {
      seedHistory_.resize(seedHistoryIndex_ + 1u);
    }
    uint32_t nextSeed = nextSeedCounter_++;
    if (nextSeed == 0u) {
      nextSeed = nextSeedCounter_++;
    }
    seedHistory_.push_back(nextSeed);
    if (seedHistory_.size() > kMaxSeedHistory) {
      seedHistory_.erase(seedHistory_.begin());
    }
    seedHistoryIndex_ = seedHistory_.size() - 1u;
    needsRegen_ = true;
  }
  bool stepSeedHistory(int delta) override {
    if (delta < 0) {
      if (seedHistoryIndex_ == 0u) {
        return false;
      }
      --seedHistoryIndex_;
      needsRegen_ = true;
      return true;
    }
    if (delta > 0) {
      if (seedHistoryIndex_ + 1u < seedHistory_.size()) {
        ++seedHistoryIndex_;
        needsRegen_ = true;
        return true;
      }
      rerollSeed();
      return true;
    }
    return false;
  }
  bool canStepSeedBack() const noexcept override {
    return seedHistoryIndex_ > 0u;
  }
  std::optional<uint32_t> getCurrentSeed() const override {
    const uint32_t seed = currentSeedValue();
    return seed != 0u ? std::optional<uint32_t>(seed) : std::nullopt;
  }
  uint64_t getContentRevision() const noexcept override {
    return contentRevision_;
  }
  void setLatchedAltReplace(
      std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState>
          state) override;

  void
  setCustomFootprintOverride(std::vector<Domain::Position> positions) override {
    customPositions_ = std::move(positions);
    ++customPositionsRev_;
    needsRegen_ = true;
  }
  void clearCustomFootprintOverride() override {
    customPositions_.clear();
    ++customPositionsRev_;
    needsRegen_ = true;
  }

private:
  struct DiffEmitOptions {
    bool isEraseMode = false;
    bool isEraser = false;
    bool showFootprintOverlay = false;
    bool isOptBorderDraw = false;
    bool isBorderArtDraw = false;
    bool emitNullAfterReplacement = false;
    uint32_t footprintTint = 0;
  };

  void buildPreview() const;
  void ensureFootprintCacheBuilt() const;
  std::vector<Domain::Position> getPlacementPositions() const;
  Autoborder::PlacementIntent buildPlacementIntent(
      std::vector<Domain::Position> positions, bool isEraseMode,
      bool isWallAltClick,
      const Autoborder::AutoborderExperimentalConfig *expCfg) const;
  void emitPlannedDiffs(const Autoborder::TileDiffList &diffs,
                        const Autoborder::PlacementIntent &intent,
                        const std::vector<Domain::Position> &sortedFootprint,
                        std::vector<uint8_t> &emittedMask,
                        const DiffEmitOptions &options) const;
  void emitRemainingFootprint(
      const std::vector<Domain::Position> &sortedFootprint,
      const std::vector<uint8_t> &emittedMask,
      const Autoborder::PlacementIntent &intent,
      const DiffEmitOptions &options) const;
  void buildFloorBelowPreview(
      const std::vector<Domain::Position> &positions,
      const Autoborder::AutoborderExperimentalConfig *expCfg) const;
  void buildDirectDrawPreview(const Autoborder::PlacementIntent &intent,
                              bool isCtrlErase) const;
  void appendFallbackFootprintPreview(
      const std::vector<Domain::Position> &positions) const;
  static void appendTileItems(PreviewTileData &previewTile,
                              const Domain::Tile &tile);
  void appendClassifiedTileItems(PreviewTileData &previewTile,
                                 const Domain::Tile &afterTile,
                                 const Domain::Tile *beforeTile,
                                 bool inFootprint, bool isErase) const;
  void applyNoOpFootprintFallbackIfUnchanged() const;
  [[nodiscard]] uint32_t currentSeedValue() const noexcept {
    return seedHistory_.empty() ? 0u : seedHistory_[seedHistoryIndex_];
  }

  static constexpr size_t kMaxSeedHistory = 64;
  static constexpr uint32_t kEraserFootprintColor = 0x60FF4444u;
  static constexpr uint32_t kEraserSuperFootprintColor = 0x80FF2222u;
  static constexpr uint32_t kOptionalBorderColor = 0x80D7C45Au;

  const ::MapEditor::Brushes::IBrush *brush_ = nullptr;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  const ::MapEditor::Brushes::BrushRegistry *registry_ = nullptr;
  const ClientDataService *clientData_ = nullptr;
  Autoborder::AutoborderEngine engine_;
  mutable Autoborder::AutoborderScratch scratch_;
  mutable Autoborder::TileDiffList diffsScratch_;

  Domain::Position anchor_{0, 0, 0};
  uint32_t modifiers_ = 0;
  PreviewFrameContext frameCtx_{};
  std::vector<uint32_t> seedHistory_{0u};
  size_t seedHistoryIndex_ = 0;
  uint32_t nextSeedCounter_ = 1;
  std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState>
      latchedAltReplace_;
  std::vector<Domain::Position> customPositions_;
  uint64_t customPositionsRev_ = 0;
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
  mutable bool needsRegen_ = true;
  mutable uint64_t cachedSettingsRevision_ = 0;
  mutable uint32_t cachedMapRevision_ = 0;
  mutable uint64_t contentRevision_ = 1;

  mutable Domain::ChunkTileMask cachedFootprintMask_;
  mutable std::vector<Domain::Position> cachedFeatheredOffsets_;
  mutable bool footprintCacheValid_ = false;
  mutable bool cachedHasFeathering_ = false;
  mutable uint64_t fpSettingsRev_ = 0;
  mutable uint32_t fpSeed_ = 0;
  mutable uint32_t fpShapeMods_ = 0;
  mutable uint64_t fpCustomRev_ = 0;
  mutable Domain::Position fpCustomAnchor_{0, 0, 0};
};

} // namespace MapEditor::Services::Preview
