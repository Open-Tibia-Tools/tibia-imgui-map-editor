#pragma once

#include "Brushes/Types/DoodadBrush.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "IPreviewProvider.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Brushes {
class IBrushSettings;
}

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services::Preview {

class DoodadBrushPreviewProvider : public IPreviewProvider {
public:
  DoodadBrushPreviewProvider(
      const ::MapEditor::Brushes::DoodadBrush &brush,
      const ::MapEditor::Brushes::IBrushSettings *brushSettings = nullptr,
      const Domain::ChunkedMap *map = nullptr);

  bool isActive() const override;
  Domain::Position getAnchorPosition() const override;
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override;
  PreviewStyle getStyle() const override;
  void updateCursorPosition(const Domain::Position &cursor) override;
  void updateModifiers(uint32_t modifiers) override;
  void updateFrameContext(const PreviewFrameContext &ctx) override;
  void prepare() override;
  void prepareFootprint() override;
  [[nodiscard]] std::optional<PreviewFootprintMaskView>
  getFootprintMask() const override;
  [[nodiscard]] size_t getEstimatedTileCount() const override;
  [[nodiscard]] size_t getEstimatedChunkCount() const override;
  void regenerate() override;
  void invalidate() override;
  std::optional<uint32_t> getCurrentSeed() const override;
  [[nodiscard]] uint64_t getContentRevision() const noexcept override {
    return contentRevision_;
  }

  bool applySeedState(uint32_t nonce, size_t variation) override {
    setSeedState(nonce, variation);
    return true;
  }

  void setSeedState(uint32_t nonce, size_t variation);

private:
  struct StampKey {
    uint32_t seed = 0;
    size_t variation = 0;
    float thickness = -1.0f;
    int32_t thicknessNum = -1;
    int32_t thicknessDen = -1;
    bool useCustomThickness = false;
    float customThicknessMod = -1.0f;
    uint64_t settingsRev = 0;
    bool ctrlErase = false;

    [[nodiscard]] bool operator==(const StampKey &) const noexcept = default;
  };

  [[nodiscard]] StampKey makeCurrentStampKey() const;
  bool checkSettingsChanged() const;
  void ensureStampAndMaskCached();
  void buildPreview();
  void buildErasePreview();
  uint32_t buildStableSeed() const;

  const ::MapEditor::Brushes::DoodadBrush &brush_;
  const ::MapEditor::Brushes::IBrushSettings *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  Domain::Position anchor_{0, 0, 0};
  PreviewFrameContext frameCtx_{};
  std::vector<PreviewTileData> tiles_;
  PreviewBounds bounds_;
  bool needsRegen_ = true;
  uint32_t previewNonce_ = 1337u;
  uint32_t currentSeed_ = 0;
  StampKey lastPreviewKey_{};
  uint32_t lastMapRevision_ = 0;
  uint32_t modifiers_ = 0;
  bool lastForcePlace_ = false;
  bool lastEraseLike_ = false;
  bool lastLeaveUnique_ = true;
  uint64_t contentRevision_ = 1;

  ::MapEditor::Brushes::DoodadBrush::DoodadLayout cachedRawStamp_;
  Domain::ChunkTileMask cachedFootprintMask_;
  bool stampCacheValid_ = false;
  StampKey cachedStampKey_{};
};

} // namespace MapEditor::Services::Preview
