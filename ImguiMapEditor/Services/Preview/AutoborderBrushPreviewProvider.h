#pragma once

#include "AutoborderPreviewFootprintCache.h"
#include "AutoborderPreviewTileMaterializer.h"
#include "Brushes/Core/IBrush.h"
#include "IPreviewProvider.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
class ClientDataService;
namespace Autoborder {
struct AutoborderExperimentalConfig;
} // namespace Autoborder
} // namespace MapEditor::Services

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
  void prepare() override;
  void prepareFootprint() override;
  [[nodiscard]] std::optional<PreviewFootprintMaskView>
  getFootprintMask() const override;
  [[nodiscard]] size_t getEstimatedTileCount() const override;
  [[nodiscard]] size_t getEstimatedChunkCount() const override;
  PreviewStyle getStyle() const override;

  void regenerate() override { needsRegen_ = true; }
  void invalidate() override { needsRegen_ = true; }
  void rerollSeed() override;
  bool stepSeedHistory(int delta) override;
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
  setCustomFootprintOverride(std::vector<Domain::Position> positions) override;
  void clearCustomFootprintOverride() override;

private:
  struct PreviewBuildMode {
    ::MapEditor::Brushes::BrushType brushType =
        ::MapEditor::Brushes::BrushType::Raw;
    const Autoborder::AutoborderExperimentalConfig *expCfg = nullptr;
    bool isEraser = false;
    bool isCtrl = false;
    bool isAlt = false;
    bool isShift = false;
    bool isEraseMode = false;
    bool isWallAltClick = false;
    bool drawOnFloorBelow = false;
    bool floorBelowActive = false;
    bool previewBorder = true;
    bool borderArtActive = false;
    bool isTableAltReplace = false;
    uint32_t eraserTint = 0;
  };

  void buildPreview();
  [[nodiscard]] PreviewBuildMode resolveBuildMode() const;
  void planAndMaterializePreview(const PreviewBuildMode &mode,
                                 std::vector<Domain::Position> positions,
                                 bool preFeathered);
  [[nodiscard]] Autoborder::PlacementIntent
  buildPlacementIntent(std::vector<Domain::Position> positions,
                       const PreviewBuildMode &mode) const;
  [[nodiscard]] uint32_t currentSeedValue() const noexcept {
    return seedHistory_.empty() ? 0u : seedHistory_[seedHistoryIndex_];
  }

  static constexpr size_t kMaxSeedHistory = 64;

  const ::MapEditor::Brushes::IBrush *brush_ = nullptr;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  const ::MapEditor::Brushes::BrushRegistry *registry_ = nullptr;
  const ClientDataService *clientData_ = nullptr;
  Autoborder::AutoborderEngine engine_;
  Autoborder::AutoborderScratch scratch_;
  Autoborder::TileDiffList diffsScratch_;
  AutoborderPreviewFootprintCache footprintCache_;
  AutoborderPreviewTileMaterializer materializer_;

  Domain::Position anchor_{0, 0, 0};
  uint32_t modifiers_ = 0;
  PreviewFrameContext frameCtx_{};
  std::vector<uint32_t> seedHistory_{0u};
  size_t seedHistoryIndex_ = 0;
  uint32_t nextSeedCounter_ = 1;
  std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState>
      latchedAltReplace_;
  std::vector<PreviewTileData> tiles_;
  PreviewBounds bounds_;
  bool needsRegen_ = true;
  uint64_t cachedSettingsRevision_ = 0;
  uint32_t cachedMapRevision_ = 0;
  uint64_t contentRevision_ = 1;
};

} // namespace MapEditor::Services::Preview
