#pragma once
#include "Brushes/Core/IBrush.h"
#include "IPreviewProvider.h"
#include <cstdint>
#include <optional>
#include <utility>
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
      const ClientDataService *clientData = nullptr);

  // IPreviewProvider interface
  bool isActive() const override;
  Domain::Position getAnchorPosition() const override;
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override;
  void updateCursorPosition(const Domain::Position &cursor) override;
  void updateModifiers(uint32_t modifiers) override;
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
    needsRegen_ = true;
  }
  void clearCustomFootprintOverride() override {
    customPositions_.clear();
    needsRegen_ = true;
  }

private:
  uint32_t itemId_;
  uint16_t subtype_;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  const ::MapEditor::Brushes::BrushRegistry *registry_ = nullptr;
  const ClientDataService *clientData_ = nullptr;
  uint32_t modifiers_ = 0;
  std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState>
      latchedAltReplace_;
  std::vector<Domain::Position> customPositions_;
  Domain::Position anchor_{0, 0, 0};
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
  mutable bool needsRegen_ = false;
  mutable uint64_t cachedSettingsRevision_ = 0;
  mutable uint32_t cachedMapRevision_ = 0;
  mutable uint64_t contentRevision_ = 1;

  // Cached settings for change detection (actual offsets, not just count)
  mutable std::vector<std::pair<int, int>> cachedOffsets_;

  void buildPreview() const;
  bool checkSettingsChanged() const;
  [[nodiscard]] bool isCursorDependent() const noexcept;
};

} // namespace Preview
} // namespace Services
} // namespace MapEditor
