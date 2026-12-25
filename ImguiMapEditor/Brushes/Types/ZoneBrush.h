#pragma once

#include "Brushes/Core/IBrush.h"
#include <cstdint>
#include <string>

namespace MapEditor::Services {
class ZoneToolRegistry;
}

namespace MapEditor::Brushes {

/**
 * Brush delegating draw/undraw to Services::ZoneToolRegistry for the active
 * map's pluggable zone system (Canary / TFS / custom).
 */
class ZoneBrush : public IBrush {
public:
  static constexpr BrushType kStaticType = BrushType::Zone;

  ZoneBrush() = default;
  ~ZoneBrush() override = default;

  [[nodiscard]] const std::string &getName() const override { return name_; }
  [[nodiscard]] BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::GroundLike,
            .singleTileHistory = true,
            .supportsGeometricDrag = true,
            .canSmear = true,
            .previewKind = CanvasPreviewKind::Zone,
            .mapScoped = true,
            .allowsVoidUndraw = true};
  }
  [[nodiscard]] uint32_t getLookId() const override { return 0; }
  [[nodiscard]] bool isDraggable() const override { return true; }

  [[nodiscard]] bool
  hasVoidUndrawTarget(const Domain::ChunkedMap &map,
                      const Domain::Position &pos) const noexcept override;
  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const override;
  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool applyToTile(Domain::ChunkedMap &map, Domain::Tile *tile,
                   const DrawContext &ctx) const;
  bool eraseFromTile(Domain::ChunkedMap &map, Domain::Tile *tile) const;

  void setZoneToolRegistry(Services::ZoneToolRegistry *registry) noexcept {
    toolRegistry_ = registry;
  }
  void setZoneId(uint16_t zoneId, std::string label = {});
  [[nodiscard]] uint16_t getZoneId() const noexcept { return activeZoneId_; }

private:
  Services::ZoneToolRegistry *toolRegistry_ = nullptr;
  uint16_t activeZoneId_ = 0;
  std::string name_ = "Zone";
};

} // namespace MapEditor::Brushes
