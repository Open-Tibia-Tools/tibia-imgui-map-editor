#pragma once
#include "Core/Config.h"
#include "IPreviewProvider.h"

namespace MapEditor::Brushes {
class IBrushSettings;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Preview {

/**
 * Preview provider for Spawn brush placement.
 *
 * Generates preview tile showing spawn radius area:
 * - Uses BrushSettingsService to get spawn radius
 * - Evaluates live placement validity when map is supplied
 */
class SpawnPreviewProvider : public IPreviewProvider {
public:
  /**
   * Create spawn brush preview.
   * @param brushSettings Brush settings service for spawn radius
   * @param map Optional map for live invalid-tile detection (occupied spawn)
   */
  explicit SpawnPreviewProvider(
      const ::MapEditor::Brushes::IBrushSettings *brushSettings = nullptr,
      const Domain::ChunkedMap *map = nullptr, bool isNpcSpawn = false);

  // IPreviewProvider interface
  bool isActive() const override;
  Domain::Position getAnchorPosition() const override;
  const std::vector<PreviewTileData> &getTiles() const override;
  PreviewBounds getBounds() const override;
  void updateCursorPosition(const Domain::Position &cursor) override;
  void prepare() override;
  PreviewStyle getStyle() const override { return PreviewStyle::Outline; }

  // Regeneration support
  void regenerate() override;

  void setSpawnDragOverride(const Domain::Position &center,
                            int radius) override;
  void clearSpawnDragOverride() override;

private:
  const ::MapEditor::Brushes::IBrushSettings *brushSettings_ = nullptr;
  const Domain::ChunkedMap *map_ = nullptr;
  bool isNpcSpawn_ = false;
  Domain::Position anchor_{0, 0, 0};
  bool hasDragOverride_ = false;
  Domain::Position dragCenter_{0, 0, 0};
  int dragRadius_ = Config::Spawn::DEFAULT_RADIUS;
  std::vector<PreviewTileData> tiles_;
  PreviewBounds bounds_;
  bool needsRegen_ = true;

  // Cached radius & validity for change detection
  int cachedRadius_ = Config::Spawn::DEFAULT_RADIUS;
  bool cachedInvalid_ = false;

  [[nodiscard]] bool isInvalidAt(const Domain::Position &pos) const;
  void buildSquarePreview();
};

} // namespace MapEditor::Services::Preview
