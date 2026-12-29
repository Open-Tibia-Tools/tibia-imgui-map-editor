#pragma once

#include "Brushes/Types/DoodadBrush.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "IPreviewProvider.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {
class BrushSettingsService;
}

namespace MapEditor::Services::Preview {

class DoodadBrushPreviewProvider : public IPreviewProvider {
public:
  DoodadBrushPreviewProvider(const Brushes::DoodadBrush &brush,
                             const BrushSettingsService *brushSettings = nullptr,
                             const Domain::ChunkedMap *map = nullptr);

  bool isActive() const override;
  Domain::Position getAnchorPosition() const override;
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override;
  PreviewStyle getStyle() const override;
  void updateCursorPosition(const Domain::Position &cursor) override;
  void updateModifiers(uint32_t modifiers) override;
  void updateFrameContext(const PreviewFrameContext &ctx) override;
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
  void ensureStampAndMaskCached() const;
  void buildPreview() const;
  void buildErasePreview() const;
  uint32_t buildStableSeed() const;

  const Brushes::DoodadBrush &brush_;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  Domain::Position anchor_{0, 0, 0};
  PreviewFrameContext frameCtx_{};
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
  mutable bool needsRegen_ = true;
  mutable uint32_t previewNonce_ = 1337u;
  mutable uint32_t currentSeed_ = 0;
  mutable StampKey lastPreviewKey_{};
  mutable uint32_t lastMapRevision_ = 0;
  uint32_t modifiers_ = 0;
  mutable bool lastForcePlace_ = false;
  mutable bool lastEraseLike_ = false;
  mutable bool lastLeaveUnique_ = true;
  mutable uint64_t contentRevision_ = 1;

  mutable Brushes::DoodadBrush::DoodadLayout cachedRawStamp_;
  mutable Domain::ChunkTileMask cachedFootprintMask_;
  mutable bool stampCacheValid_ = false;
  mutable StampKey cachedStampKey_{};
};

} // namespace MapEditor::Services::Preview
