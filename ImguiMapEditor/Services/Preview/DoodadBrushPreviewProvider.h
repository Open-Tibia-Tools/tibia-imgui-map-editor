#pragma once

#include "IPreviewProvider.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Brushes {
class DoodadBrush;
}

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
  bool checkSettingsChanged() const;
  void buildPreview() const;
  void buildErasePreview() const;
  uint32_t buildStableSeed() const;

  const Brushes::DoodadBrush &brush_;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  Domain::Position anchor_{0, 0, 0};
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
  mutable bool needsRegen_ = true;
  mutable uint32_t previewNonce_ = 1337u;
  mutable uint32_t currentSeed_ = 0;
  mutable size_t lastVariation_ = 0;
  mutable float lastThickness_ = -1.0f;
  mutable int32_t lastThicknessNum_ = -1;
  mutable int32_t lastThicknessDen_ = -1;
  mutable bool lastUseCustomThickness_ = false;
  mutable float lastCustomThicknessMod_ = -1.0f;
  mutable uint32_t lastMapRevision_ = 0;
  mutable uint64_t cachedSettingsRevision_ = 0;
  uint32_t modifiers_ = 0;
  mutable bool lastForcePlace_ = false;
  mutable bool lastCtrlErase_ = false;
  mutable bool lastEraseLike_ = false;
  mutable bool lastLeaveUnique_ = true;
  mutable uint64_t contentRevision_ = 1;
};

} // namespace MapEditor::Services::Preview
