#pragma once

#include "Brushes/Core/IBrush.h"
#include "IPreviewProvider.h"
#include "Services/Autoborder/AutoborderEngine.h"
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
      std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState> state) override;

  void setCustomFootprintOverride(std::vector<Domain::Position> positions) override {
    customPositions_ = std::move(positions);
    needsRegen_ = true;
  }
  void clearCustomFootprintOverride() override {
    customPositions_.clear();
    needsRegen_ = true;
  }

private:
  void buildPreview() const;
  std::vector<Domain::Position> getPlacementPositions() const;
  void buildFloorBelowPreview(
      const std::vector<Domain::Position> &positions,
      const Autoborder::AutoborderExperimentalConfig *expCfg) const;
  void buildDirectDrawPreview(const Autoborder::PlacementIntent &intent,
                              bool isCtrlErase) const;
  void appendFallbackFootprintPreview(
      const std::vector<Domain::Position> &positions, bool isErase) const;
  [[nodiscard]] uint32_t currentSeedValue() const noexcept {
    return seedHistory_.empty() ? 0u : seedHistory_[seedHistoryIndex_];
  }
  [[nodiscard]] static uint32_t hashExperimentalConfig(
      const Autoborder::AutoborderExperimentalConfig &cfg) noexcept;

  static constexpr size_t kMaxSeedHistory = 64;

  const ::MapEditor::Brushes::IBrush *brush_ = nullptr;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  const ::MapEditor::Brushes::BrushRegistry *registry_ = nullptr;
  const ClientDataService *clientData_ = nullptr;
  Autoborder::AutoborderEngine engine_;

  Domain::Position anchor_{0, 0, 0};
  uint32_t modifiers_ = 0;
  std::vector<uint32_t> seedHistory_{0u};
  size_t seedHistoryIndex_ = 0;
  uint32_t nextSeedCounter_ = 1;
  std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState> latchedAltReplace_;
  std::vector<Domain::Position> customPositions_;
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
  mutable bool needsRegen_ = true;
  mutable BrushShape cachedShape_ = BrushShape::Square;
  mutable int cachedSizeX_ = 1;
  mutable int cachedSizeY_ = 1;
  mutable bool cachedExact_ = true;
  mutable bool cachedAspectLocked_ = true;
  mutable bool cachedAutoBorder_ = true;
  mutable bool cachedAlwaysApplyOptionalBorder_ = false;
  mutable bool cachedProtectWalls_ = false;
  mutable bool cachedProtectMountains_ = false;
  mutable bool cachedPreviewBorder_ = true;
  mutable bool cachedLeaveUnique_ = true;
  mutable bool cachedDrawOnFloorBelow_ = false;
  mutable int cachedFloorBelowOffsetX_ = -1;
  mutable int cachedFloorBelowOffsetY_ = -1;
  mutable uint32_t cachedMapRevision_ = 0;
  mutable uint32_t cachedExpConfigHash_ = 0;
  mutable uint64_t contentRevision_ = 1;
};

} // namespace MapEditor::Services::Preview
