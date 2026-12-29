#pragma once
#include "Brushes/Core/IBrush.h"
#include "Domain/ItemType.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "IPreviewProvider.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor {
namespace Brushes {
class BrushRegistry;
}
namespace Domain {
class ChunkedMap;
}
namespace Services {
class BrushSettingsService;
class ClientDataService;
} // namespace Services
} // namespace MapEditor

namespace MapEditor {
namespace Services {
namespace Preview {

/**
 * Preview provider for RAW brush (item placement).
 *
 * Generates preview tiles based on current brush settings:
 * - Uses BrushSettingsService to get brush positions
 * - Simulates Tile::addItem / rawLikeSimone / Ctrl-erase on hovered map tiles
 * - Supports regeneration when brush size/shape, map revision, or modifiers change
 */
class RawBrushPreviewProvider : public IPreviewProvider {
public:
  /**
   * Value-copied item metadata snapshot used strictly as an offline fallback
   * when `clientData` is null. Avoids retaining any raw pointer into
   * `ItemDefinitionStore` across client-data reloads.
   */
  struct PlacedItemTraits {
    bool isGround = false;
    bool isFluidContainer = false;
    bool isSplash = false;
    bool isOnTop = false;
    bool isOnBottom = false;
    int8_t alwaysOnTopOrder = 0;

    [[nodiscard]] int renderLayer() const noexcept {
      if (isGround) {
        return 0;
      }
      if (isOnTop) {
        return 3;
      }
      if (isOnBottom) {
        return 1;
      }
      return 2;
    }

    [[nodiscard]] bool isSimoneReplaceable() const noexcept {
      return !isOnTop && isOnBottom && alwaysOnTopOrder == 2;
    }

    [[nodiscard]] static PlacedItemTraits
    fromItemType(const Domain::ItemType &type) noexcept;
  };

  /**
   * Create RAW brush preview.
   * @param itemId Server ID of item to preview
   * @param subtype Optional subtype (stack count, fluid type)
   * @param brushSettings Brush settings service for size/shape (optional)
   */
  explicit RawBrushPreviewProvider(
      uint32_t itemId, uint16_t subtype = 0,
      const BrushSettingsService *brushSettings = nullptr,
      const Domain::ChunkedMap *map = nullptr,
      const ::MapEditor::Brushes::BrushRegistry *registry = nullptr,
      const ClientDataService *clientData = nullptr,
      std::optional<PlacedItemTraits> fallbackTraits = std::nullopt);

  // IPreviewProvider interface
  bool isActive() const override;
  Domain::Position getAnchorPosition() const override;
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override;
  void updateCursorPosition(const Domain::Position &cursor) override;
  void updateModifiers(uint32_t modifiers) override;
  void updateFrameContext(const PreviewFrameContext &ctx) override;
  [[nodiscard]] std::optional<PreviewFootprintMaskView>
  getFootprintMask() const override;
  [[nodiscard]] size_t getEstimatedTileCount() const override;
  [[nodiscard]] size_t getEstimatedChunkCount() const override;
  PreviewStyle getStyle() const override;
  void setLatchedAltReplace(
      std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState>
          state) override;
  uint64_t getContentRevision() const noexcept override {
    return contentRevision_;
  }

  // Regeneration support for brush size changes
  void regenerate() override;
  void setCustomFootprintOverride(std::vector<Domain::Position> positions) override {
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
  uint32_t itemId_;
  uint16_t subtype_;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  const ::MapEditor::Brushes::BrushRegistry *registry_ = nullptr;
  const ClientDataService *clientData_ = nullptr;
  std::optional<PlacedItemTraits> fallbackTraits_;
  uint32_t modifiers_ = 0;
  std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState>
      latchedAltReplace_;
  std::vector<Domain::Position> customPositions_;
  uint64_t customPositionsRev_ = 0;
  Domain::Position anchor_{0, 0, 0};
  PreviewFrameContext frameCtx_{};
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
  mutable bool needsRegen_ = false;
  mutable uint64_t cachedSettingsRevision_ = 0;
  mutable uint32_t cachedMapRevision_ = 0;
  mutable uint64_t contentRevision_ = 1;
  mutable size_t cachedOffsetCount_ = 0;

  mutable Domain::ChunkTileMask cachedFootprintMask_;
  mutable bool footprintMaskValid_ = false;
  mutable uint64_t footprintSettingsRev_ = 0;
  mutable uint64_t footprintCustomRev_ = 0;
  mutable Domain::Position footprintCustomAnchor_{0, 0, 0};

  void buildPreview() const;
  void ensureFootprintMaskBuilt() const;
  bool checkSettingsChanged() const;
  [[nodiscard]] std::optional<PlacedItemTraits>
  resolvePlacedItemTraits() const noexcept;
  [[nodiscard]] bool isCursorDependent() const noexcept;
};

} // namespace Preview
} // namespace Services
} // namespace MapEditor
