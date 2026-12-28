#pragma once
/**
 * @file SpawnBrush.h
 * @brief Brush for placing spawn points on the map.
 */

#include "Brushes/Core/IBrush.h"
#include "Domain/Spawn.h"

namespace MapEditor::Services {
class BrushSettingsService;
}

namespace MapEditor::Brushes {

/**
 * Brush for placing spawn points directly on the map.
 *
 * Parameterized by targetKind (Monster vs Npc):
 * - On unified maps (TFS): Monster brush creates unified Monster|Npc spawns;
 *   NPC Spawn brush is hidden/inactive.
 * - On split-spawn maps (Canary/Crystal): Monster brush creates/erases ONLY
 *   Monster spawns (magenta), and NPC Spawn brush creates/erases ONLY NPC
 *   spawns (orange #FF9900), cleanly merging/stripping if sharing a center tile.
 */
class SpawnBrush : public IBrush {
public:
  static constexpr BrushType kStaticType = BrushType::Spawn;

  explicit SpawnBrush(Domain::SpawnKind targetKind = Domain::SpawnKind::Monster);
  ~SpawnBrush() override = default;

  // IBrush interface
  const std::string &getName() const override { return name_; }
  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::PointLike,
            .singleTileHistory = true,
            .supportsGeometricDrag = false,
            .canSmear = false,
            .previewKind = CanvasPreviewKind::Spawn,
            .requiresCanDrawGate = true};
  }
  [[nodiscard]] bool oneSizeFitsAll() const override { return true; }
  uint32_t getLookId() const override { return 0; } // No item preview

  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const override;
  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool drawWithRadius(Domain::ChunkedMap &map, Domain::Tile *tile,
                      const DrawContext &ctx, int radius);
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;

  // Spawn-specific
  [[nodiscard]] bool isNpcSpawn() const noexcept {
    return targetKind_ == Domain::SpawnKind::Npc;
  }
  [[nodiscard]] Domain::SpawnKind getTargetKind() const noexcept {
    return targetKind_;
  }
  void setSettingsService(Services::BrushSettingsService *service) {
    settingsService_ = service;
  }

private:
  Domain::SpawnKind targetKind_ = Domain::SpawnKind::Monster;
  std::string name_ = "Spawn";
  Services::BrushSettingsService *settingsService_ = nullptr;
};

} // namespace MapEditor::Brushes
