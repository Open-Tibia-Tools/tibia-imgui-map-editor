#pragma once
#include "IPreviewProvider.h"

namespace MapEditor::Brushes {
class CreatureBrush;
}

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Services {
class BrushSettingsService;
} // namespace MapEditor::Services

namespace MapEditor::Services::Preview {

/**
 * Preview provider for Creature brush placement.
 *
 * Generates preview tiles showing creature names at brush positions:
 * - Uses BrushSettingsService to get brush positions
 * - Each position gets the creature name for the preview overlay
 * - Supports regeneration when brush size/shape changes
 */
class CreaturePreviewProvider : public IPreviewProvider {
public:
  /**
   * Create creature brush preview.
   * @param creatureName Name of creature to preview
   * @param brushSettings Brush settings service for size/shape (optional)
   */
  explicit CreaturePreviewProvider(
      const std::string &creatureName,
      const BrushSettingsService *brushSettings = nullptr,
      uint8_t direction = 2,
      const Brushes::CreatureBrush *brush = nullptr,
      const Domain::ChunkedMap *map = nullptr);

  // IPreviewProvider interface
  bool isActive() const override;
  Domain::Position getAnchorPosition() const override;
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override;
  void updateCursorPosition(const Domain::Position &cursor) override;
  void updateModifiers(uint32_t modifiers) override;
  [[nodiscard]] uint64_t getContentRevision() const noexcept override {
    return contentRevision_;
  }

  // Regeneration support for brush size/direction changes
  void regenerate() override;
  void invalidate() override;

private:
  std::string creatureName_;
  const BrushSettingsService *brushSettings_ = nullptr;
  const Brushes::CreatureBrush *brush_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  uint8_t direction_ = 2;
  mutable uint8_t lastDirection_ = 2;
  uint32_t modifiers_ = 0;
  mutable uint32_t lastMapRevision_ = 0;
  mutable uint64_t lastSettingsRevision_ = 0;
  Domain::Position anchor_{0, 0, 0};
  bool hasCursor_ = false;
  mutable std::vector<PreviewTileData> tiles_;
  mutable PreviewBounds bounds_;
  mutable bool needsRegen_ = false;
  mutable uint64_t contentRevision_ = 1;

  void buildPreview() const;
  bool checkSettingsChanged() const;
};

} // namespace MapEditor::Services::Preview
